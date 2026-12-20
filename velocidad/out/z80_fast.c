#include <stdint.h>
extern uint8_t zmem[65536];
#include "z80.h"
void z80f_reset(Z80 *z);
#define ZRD(a) (zmem[(uint16_t)(a)])
#define ZWR(a, v) do { uint16_t a_ = (a); if (a_ >= 0x4000) zmem[a_] = (v); } while (0)
/* z80.c — Zilog Z80 CPU emulator
 *
 * Timing is accurate at machine-cycle level: every opcode fetch, memory
 * access, I/O access and internal T-state is accounted for in z->cyc at the
 * moment it happens and in the order the real chip does it (see z80.h).
 * That lets the host machine apply bus contention / raster effects with
 * T-state precision.
 *
 * Address put on the bus during internal T-states follows the usual
 * "contended memory" breakdown of the Z80 (pc:4, ir:1, hl:3, hl:1, ...).
 */
#include "z80.h"
#include <string.h>

/* ── Bus helpers ─────────────────────────────────────────────────────────
   Each helper runs one machine cycle and advances z->cyc by its nominal
   length.  The callbacks see z->cyc at the START of the cycle and may add
   wait states to it.                                                      */
static inline uint8_t  MR  (Z80 *z, uint16_t a)            { uint8_t v = ZRD(a); z->cyc += 3; return v; }
static inline void     MW  (Z80 *z, uint16_t a, uint8_t v) { ZWR(a, v); z->cyc += 3; }
static inline uint8_t  PIN (Z80 *z, uint16_t p)            { uint8_t v = z->bus.io_read(z->bus.ctx, p); z->cyc += 4; return v; }
static inline void     POUT(Z80 *z, uint16_t p, uint8_t v) { z->bus.io_write(z->bus.ctx, p, v); z->cyc += 4; }
/* n internal T-states with address 'a' on the bus (no MREQ) */
static inline void     IDLE(Z80 *z, uint16_t a, int n)
{
    if (z->bus.mem_idle) z->bus.mem_idle(z->bus.ctx, a, n);
    else                 z->cyc += n;
}

static inline void     INC_R(Z80 *z) { z->R = (z->R & 0x80) | ((z->R + 1) & 0x7F); }
/* M1 cycle: opcode fetch (4T) + refresh */
static inline uint8_t  FETCH(Z80 *z) {
    uint8_t v = ZRD(z->PC++);
    z->cyc += 4;
    INC_R(z);
    return v;
}
static inline uint8_t  READ8 (Z80 *z) { return MR(z, z->PC++); }
static inline uint16_t READ16(Z80 *z) { uint16_t lo = READ8(z); return lo | ((uint16_t)READ8(z) << 8); }
/* Stack: the Z80 pushes the high byte first (at SP-1), then the low byte */
static inline void     PUSH16(Z80 *z, uint16_t v) {
    z->SP--; MW(z, z->SP, v >> 8);
    z->SP--; MW(z, z->SP, v & 0xFF);
}
static inline uint16_t POP16 (Z80 *z) {
    uint16_t lo = MR(z, z->SP); z->SP++;
    uint16_t hi = MR(z, z->SP); z->SP++;
    return lo | (hi << 8);
}

#define BC(z)     ((uint16_t)(((z)->B << 8) | (z)->C))
#define DE(z)     ((uint16_t)(((z)->D << 8) | (z)->E))
#define HL(z)     ((uint16_t)(((z)->H << 8) | (z)->L))
/* Address bus contents during the internal T-states that follow an M1 */
#define IRADDR(z) ((uint16_t)(((z)->I << 8) | (z)->R))

/* ── Flags ───────────────────────────────────────────────────────────────── */
static const uint8_t parity_tab[256] = {
#define P2(n) n,n^1,n^1,n
#define P4(n) P2(n),P2(n^1)
#define P8(n) P4(n),P4(n^1)
    /* values 0x00-0x7F: 8 x P8 = 128 entries */
    P8(1),P8(0),P8(0),P8(1), P8(0),P8(1),P8(1),P8(0),
    /* values 0x80-0xFF: complement of first half (adding bit 7 flips parity) */
    P8(0),P8(1),P8(1),P8(0), P8(1),P8(0),P8(0),P8(1)
#undef P2
#undef P4
#undef P8
};
static inline uint8_t SZxy(uint8_t v){ return (v?0:F_Z)|(v&F_S)|(v&(F_X|F_Y)); }
static inline uint8_t SZP (uint8_t v){ return SZxy(v)|(parity_tab[v]?F_PV:0); }

/* ── Condition codes ─────────────────────────────────────────────────────── */
static inline int eval_cc(Z80 *z, int cc) {
    switch(cc&7){
        case 0: return !(z->F&F_Z); case 1: return  (z->F&F_Z);
        case 2: return !(z->F&F_C); case 3: return  (z->F&F_C);
        case 4: return !(z->F&F_PV);case 5: return  (z->F&F_PV);
        case 6: return !(z->F&F_S); case 7: return  (z->F&F_S);
    }
    return 0;
}

/* ── 8-bit register access ───────────────────────────────────────────────
   r: 0=B 1=C 2=D 3=E 4=H 5=L 7=A   (6 = memory operand, handled by callers)
   pfx: 0=normal, 1=DD/IX, 2=FD/IY  (regx_*: H/L become IXh/IXl/IYh/IYl)    */
static inline uint8_t reg_get(Z80 *z, int r) {
    switch(r){ case 0:return z->B; case 1:return z->C; case 2:return z->D;
               case 3:return z->E; case 4:return z->H; case 5:return z->L;
               case 7:return z->A; }
    return 0;
}
static inline void reg_set(Z80 *z, int r, uint8_t v) {
    switch(r){ case 0:z->B=v;break; case 1:z->C=v;break; case 2:z->D=v;break;
               case 3:z->E=v;break; case 4:z->H=v;break; case 5:z->L=v;break;
               case 7:z->A=v;break; }
}
static inline uint8_t regx_get(Z80 *z, int r, int pfx) {
    if (pfx && r==4) return pfx==1 ? (z->IX>>8)&0xFF : (z->IY>>8)&0xFF;
    if (pfx && r==5) return pfx==1 ?  z->IX    &0xFF :  z->IY    &0xFF;
    return reg_get(z, r);
}
static inline void regx_set(Z80 *z, int r, uint8_t v, int pfx) {
    if (pfx && r==4){ if(pfx==1)z->IX=(z->IX&0x00FF)|(v<<8); else z->IY=(z->IY&0x00FF)|(v<<8); return; }
    if (pfx && r==5){ if(pfx==1)z->IX=(z->IX&0xFF00)|v;       else z->IY=(z->IY&0xFF00)|v;       return; }
    reg_set(z, r, v);
}
/* Effective address of (IX+d)/(IY+d): reads d (3T) and spends the 5 internal
   T-states of the address calculation (PC, pointing at d, stays on the bus). */
static inline uint16_t idx_ea(Z80 *z, int pfx) {
    int8_t d = (int8_t)MR(z, z->PC);
    IDLE(z, z->PC, 5);
    z->PC++;
    uint16_t ea = (uint16_t)((pfx==1 ? z->IX : z->IY) + d);
    z->MEMPTR = ea;                       /* every (IX+d)/(IY+d) access leaves its address in MEMPTR */
    return ea;
}

/* 16-bit pairs: 0=BC 1=DE 2=HL/IX/IY 3=SP */
static inline uint16_t RREG(Z80 *z, int p, int pfx) {
    switch(p){
        case 0: return ((uint16_t)z->B<<8)|z->C;
        case 1: return ((uint16_t)z->D<<8)|z->E;
        case 2: return pfx==1?z->IX:pfx==2?z->IY:((uint16_t)z->H<<8)|z->L;
        case 3: return z->SP;
    }
    return 0;
}
static inline void WREG(Z80 *z, int p, uint16_t v, int pfx) {
    switch(p){
        case 0: z->B=v>>8; z->C=v&0xFF; break;
        case 1: z->D=v>>8; z->E=v&0xFF; break;
        case 2: if(pfx==1)z->IX=v; else if(pfx==2)z->IY=v; else{z->H=v>>8;z->L=v&0xFF;} break;
        case 3: z->SP=v; break;
    }
}
/* For PUSH/POP: pair 3 = AF */
static inline uint16_t RREG2(Z80 *z, int p) {
    switch(p){ case 0:return((uint16_t)z->B<<8)|z->C; case 1:return((uint16_t)z->D<<8)|z->E;
               case 2:return((uint16_t)z->H<<8)|z->L; case 3:return((uint16_t)z->A<<8)|z->F; }
    return 0;
}
static inline void WREG2(Z80 *z, int p, uint16_t v) {
    switch(p){ case 0:z->B=v>>8;z->C=v&0xFF;break; case 1:z->D=v>>8;z->E=v&0xFF;break;
               case 2:z->H=v>>8;z->L=v&0xFF;break; case 3:z->A=v>>8;z->F=v&0xFF;break; }
}

/* ── ALU ─────────────────────────────────────────────────────────────────── */
static inline uint8_t alu_add(Z80 *z, uint8_t a, uint8_t b, int cy){
    uint16_t r=(uint16_t)a+b+cy; uint8_t v=r&0xFF;
    z->F=SZxy(v);
    if(r>0xFF)                      z->F|=F_C;
    if((a^b^r)&0x10)                z->F|=F_H;
    if((~(a^b)&(a^r))&0x80)        z->F|=F_PV;
    return v;
}
static inline uint8_t alu_sub(Z80 *z, uint8_t a, uint8_t b, int cy){
    uint16_t r=(uint16_t)a-b-cy; uint8_t v=r&0xFF;
    z->F=SZxy(v)|F_N;
    if(r>0xFF)                      z->F|=F_C;
    if((a^b^r)&0x10)                z->F|=F_H;
    if(((a^b)&(a^r))&0x80)         z->F|=F_PV;
    return v;
}
static inline void alu_cp(Z80 *z, uint8_t b){
    uint8_t sa=z->A; alu_sub(z,z->A,b,0);
    z->F=(z->F&~(F_X|F_Y))|(b&(F_X|F_Y)); z->A=sa;
}
static inline uint8_t alu_and(Z80 *z,uint8_t b){ uint8_t v=z->A&b; z->F=SZP(v)|F_H; return v; }
static inline uint8_t alu_xor(Z80 *z,uint8_t b){ uint8_t v=z->A^b; z->F=SZP(v);     return v; }
static inline uint8_t alu_or (Z80 *z,uint8_t b){ uint8_t v=z->A|b; z->F=SZP(v);     return v; }

static inline void alu_op(Z80 *z, int op, uint8_t v){
    switch(op){
        case 0:z->A=alu_add(z,z->A,v,0);break;
        case 1:z->A=alu_add(z,z->A,v,z->F&F_C);break;
        case 2:z->A=alu_sub(z,z->A,v,0);break;
        case 3:z->A=alu_sub(z,z->A,v,z->F&F_C);break;
        case 4:z->A=alu_and(z,v);break;
        case 5:z->A=alu_xor(z,v);break;
        case 6:z->A=alu_or (z,v);break;
        case 7:alu_cp(z,v);break;
    }
}

static inline uint8_t inc8(Z80 *z, uint8_t v){
    uint8_t r=v+1; z->F=(z->F&F_C)|SZxy(r);
    if((v&0x0F)==0x0F){ z->F|=F_H; } if(v==0x7F){ z->F|=F_PV; } return r;
}
static inline uint8_t dec8(Z80 *z, uint8_t v){
    uint8_t r=v-1; z->F=(z->F&F_C)|SZxy(r)|F_N;
    if((v&0x0F)==0x00){ z->F|=F_H; } if(v==0x80){ z->F|=F_PV; } return r;
}

static inline uint16_t add16(Z80 *z, uint16_t hl, uint16_t rr){
    uint32_t r=(uint32_t)hl+rr;
    z->MEMPTR=(uint16_t)(hl+1);
    z->F=(z->F&(F_S|F_Z|F_PV));
    if(r>0xFFFF)            z->F|=F_C;
    if((hl^rr^r)&0x1000)   z->F|=F_H;
    z->F|=(uint8_t)((r>>8)&(F_X|F_Y));
    return (uint16_t)r;
}
static inline uint16_t adc16(Z80 *z, uint16_t hl, uint16_t rr){
    uint32_t r=(uint32_t)hl+rr+(z->F&F_C); uint16_t v=(uint16_t)r;
    z->MEMPTR=(uint16_t)(hl+1);
    z->F=0;
    if(r>0xFFFF)                    z->F|=F_C;
    if((hl^rr^r)&0x1000)           z->F|=F_H;
    if((~(hl^rr)&(hl^r))&0x8000)  z->F|=F_PV;
    if(!v)                          z->F|=F_Z;
    if(v&0x8000)                    z->F|=F_S;
    z->F|=(uint8_t)((v>>8)&(F_X|F_Y));
    return v;
}
static inline uint16_t sbc16(Z80 *z, uint16_t hl, uint16_t rr){
    uint8_t  cy_in = z->F & F_C;
    uint32_t r=(uint32_t)hl-rr-cy_in; uint16_t v=(uint16_t)r;
    z->MEMPTR=(uint16_t)(hl+1);
    z->F=F_N;
    if(r>0xFFFF)                    z->F|=F_C;
    /* H: borrow from bit 12 – compare lower 12-bit halves explicitly so
       the 32-bit wrap-around of r does not corrupt the test.            */
    if((uint32_t)(hl&0x0FFF) < (uint32_t)(rr&0x0FFF)+(uint32_t)cy_in)
                                    z->F|=F_H;
    if(((hl^rr)&(hl^r))&0x8000)   z->F|=F_PV;
    if(!v)                          z->F|=F_Z;
    if(v&0x8000)                    z->F|=F_S;
    z->F|=(uint8_t)((v>>8)&(F_X|F_Y));
    return v;
}

/* ── Rotations ───────────────────────────────────────────────────────────── */
static inline uint8_t rlc8(Z80*z,uint8_t v){uint8_t c=v>>7; v=(v<<1)|c; z->F=SZP(v)|c; return v;}
static inline uint8_t rrc8(Z80*z,uint8_t v){uint8_t c=v&1;  v=(v>>1)|(c<<7); z->F=SZP(v)|c; return v;}
static inline uint8_t rl8 (Z80*z,uint8_t v){uint8_t c=v>>7; v=(v<<1)|(z->F&F_C); z->F=SZP(v)|c; return v;}
static inline uint8_t rr8 (Z80*z,uint8_t v){uint8_t c=v&1;  v=(v>>1)|((z->F&F_C)<<7); z->F=SZP(v)|c; return v;}
static inline uint8_t sla8(Z80*z,uint8_t v){uint8_t c=v>>7; v<<=1;        z->F=SZP(v)|c; return v;}
static inline uint8_t sra8(Z80*z,uint8_t v){uint8_t c=v&1;  v=(v>>1)|(v&0x80); z->F=SZP(v)|c; return v;}
static inline uint8_t sll8(Z80*z,uint8_t v){uint8_t c=v>>7; v=(v<<1)|1;   z->F=SZP(v)|c; return v;}
static inline uint8_t srl8(Z80*z,uint8_t v){uint8_t c=v&1;  v>>=1;        z->F=SZP(v)|c; return v;}

/* ── CB prefix ───────────────────────────────────────────────────────────
   Timing (after the CB fetch already done by the caller):
     CB r        : pc+1:4                                   =  8
     BIT (HL)    : pc+1:4, hl:3, hl:1                       = 12
     op  (HL)    : pc+1:4, hl:3, hl:1, hl(w):3              = 15
     DD CB d op  : pc+2:3, pc+3:3, pc+3:1 x2, ea:3, ea:1    = 20 (BIT)
                   ... + ea(w):3                            = 23            */
static void exec_cb(Z80 *z, int pfx) {
    uint8_t  op, val;
    uint16_t ea = 0;

    if (pfx) {
        int8_t d = (int8_t)MR(z, z->PC++);
        op = MR(z, z->PC);            /* not an M1 cycle: R is not incremented */
        IDLE(z, z->PC, 2);
        z->PC++;
        ea  = (uint16_t)((pfx==1 ? z->IX : z->IY) + d);
        z->MEMPTR = ea;
        val = MR(z, ea);
        IDLE(z, ea, 1);
    } else {
        op = FETCH(z);
        if ((op & 7) == 6) { ea = HL(z); val = MR(z, ea); IDLE(z, ea, 1); }
        else               { val = reg_get(z, op & 7); }
    }
    int x=op>>6, y=(op>>3)&7, r=op&7;
    z->fw = (x != 2 && x != 3);          /* rotates, shifts and BIT write F; RES/SET do not */

    if (x==1) { /* BIT */
        uint8_t b=val&(1<<y);
        z->F=(z->F&F_C)|F_H|(b?0:(F_Z|F_PV))|(b&F_S);
        /* X/Y: from the tested byte itself for BIT n,r; from the high byte
           of MEMPTR for BIT n,(HL) and BIT n,(IX+d) (which holds the
           effective address) – NOT from the isolated bit.                  */
        if (r==6 || pfx) z->F |= (uint8_t)((z->MEMPTR>>8)&(F_X|F_Y));
        else             z->F |= (val&(F_X|F_Y));
        return;
    }
    uint8_t res=val;
    switch(x){
        case 0: switch(y){ case 0:res=rlc8(z,val);break; case 1:res=rrc8(z,val);break;
                            case 2:res=rl8 (z,val);break; case 3:res=rr8 (z,val);break;
                            case 4:res=sla8(z,val);break; case 5:res=sra8(z,val);break;
                            case 6:res=sll8(z,val);break; case 7:res=srl8(z,val);break; } break;
        case 2: res=val&~(1<<y); break;
        case 3: res=val| (1<<y); break;
    }
    if (pfx)        { MW(z,ea,res); if(r!=6) reg_set(z,r,res); }
    else if (r==6)  { MW(z,ea,res); }
    else            { reg_set(z,r,res); }
}

/* Flags of INIR/INDR/OTIR/OTDR when they repeat (B != 0 after the decrement),
 * as measured on real chips: the usual flags are corrected in the extra 5 T
 * of the repeat.  X/Y come from the high byte of PC (already moved back to
 * the start of the instruction); P/V and H are adjusted depending on the
 * carry and on the byte transferred.                                        */
static void block_io_repeat_flags(Z80 *z, uint8_t data) {
    uint8_t f = z->F, b = z->B;
    f = (uint8_t)((f & ~(F_X|F_Y)) | ((z->PC >> 8) & (F_X|F_Y)));
    if (f & F_C) {
        if (data & 0x80) {
            if (parity_tab[(b - 1) & 7] ^ 1) f ^= F_PV;
            f = (uint8_t)((f & ~F_H) | (((b & 0x0F) == 0x00) ? F_H : 0));
        } else {
            if (parity_tab[(b + 1) & 7] ^ 1) f ^= F_PV;
            f = (uint8_t)((f & ~F_H) | (((b & 0x0F) == 0x0F) ? F_H : 0));
        }
    } else {
        if (parity_tab[b & 7] ^ 1) f ^= F_PV;
    }
    z->F = f;
}

/* ── ED prefix ───────────────────────────────────────────────────────────── */
static void exec_ed(Z80 *z) {
    uint8_t op=FETCH(z);
    uint16_t hl,de,bc;

    if ((op & 0xC0) == 0x40) {
        int y=(op>>3)&7, p=(op>>4)&3;
        switch (op & 7) {
        case 0: { /* IN r,(C)            pc:4,pc+1:4,I/O */
            z->MEMPTR=(uint16_t)(BC(z)+1);
            uint8_t v=PIN(z,BC(z));
            if (y!=6) reg_set(z,y,v);
            z->F=SZP(v)|(z->F&F_C);
            z->fw=1;
            return; }
        case 1:   /* OUT (C),r           pc:4,pc+1:4,I/O */
            z->MEMPTR=(uint16_t)(BC(z)+1);
            POUT(z,BC(z), y==6 ? 0 : reg_get(z,y));
            return;
        case 2: { /* SBC/ADC HL,rr       pc:4,pc+1:4,ir:1 x7 */
            IDLE(z,IRADDR(z),7);
            z->fw=1;
            hl=HL(z);
            hl=(op&8) ? adc16(z,hl,RREG(z,p,0)) : sbc16(z,hl,RREG(z,p,0));
            z->H=hl>>8; z->L=hl&0xFF;
            return; }
        case 3: { /* LD (nn),rr / LD rr,(nn)   pc:4,pc+1:4,pc+2:3,pc+3:3,nn:3,nn+1:3 */
            uint16_t a=READ16(z);
            z->MEMPTR=(uint16_t)(a+1);
            if (op&8) { uint16_t lo=MR(z,a); uint16_t hi=MR(z,(uint16_t)(a+1)); WREG(z,p,lo|(hi<<8),0); }
            else      { uint16_t v=RREG(z,p,0); MW(z,a,v&0xFF); MW(z,(uint16_t)(a+1),v>>8); }
            return; }
        case 4: { /* NEG (all variants) */
            uint8_t t=z->A; z->A=alu_sub(z,0,t,0);
            z->fw=1;
            return; }
        case 5:   /* RETN / RETI         pc:4,pc+1:4,sp:3,sp+1:3 */
            z->IFF1=z->IFF2; z->PC=POP16(z);
            z->MEMPTR=z->PC;
            return;
        case 6: { /* IM 0/1/2 */
            static const uint8_t im_tab[8]={0,0,1,2,0,0,1,2};
            z->IM=im_tab[y];
            return; }
        case 7:
            switch (y) {
            case 0: IDLE(z,IRADDR(z),1); z->I=z->A; return;           /* LD I,A */
            case 1: IDLE(z,IRADDR(z),1); z->R=z->A; return;           /* LD R,A */
            case 2: IDLE(z,IRADDR(z),1); z->A=z->I;                   /* LD A,I */
                    z->F=(z->F&F_C)|SZxy(z->A)|(z->IFF2?F_PV:0); z->ld_a_ir=1; z->fw=1; return;
            case 3: IDLE(z,IRADDR(z),1); z->A=z->R;                   /* LD A,R */
                    z->F=(z->F&F_C)|SZxy(z->A)|(z->IFF2?F_PV:0); z->ld_a_ir=1; z->fw=1; return;
            case 4: { /* RRD             pc:4,pc+1:4,hl:3,hl:1 x4,hl(w):3 */
                hl=HL(z); uint8_t m=MR(z,hl); IDLE(z,hl,4);
                z->MEMPTR=(uint16_t)(hl+1);
                MW(z,hl,(uint8_t)(((z->A&0x0F)<<4)|(m>>4))); z->A=(z->A&0xF0)|(m&0x0F);
                z->F=(z->F&F_C)|SZP(z->A); z->fw=1; return; }
            case 5: { /* RLD */
                hl=HL(z); uint8_t m=MR(z,hl); IDLE(z,hl,4);
                z->MEMPTR=(uint16_t)(hl+1);
                MW(z,hl,(uint8_t)((m<<4)|(z->A&0x0F))); z->A=(z->A&0xF0)|(m>>4);
                z->F=(z->F&F_C)|SZP(z->A); z->fw=1; return; }
            default: return;                                          /* NOP */
            }
        }
        return;
    }

    if ((op & 0xE4) == 0xA0) {       /* block instructions: A0-A3 A8-AB B0-B3 B8-BB */
        int dec=op&0x08, rep=op&0x10;
        int16_t step = dec ? -1 : 1;
        hl=HL(z); de=DE(z); bc=BC(z);
        z->fw=1;
        switch (op & 3) {
        case 0: { /* LDI/LDD/LDIR/LDDR   pc:4,pc+1:4,hl:3,de:3,de:1 x2,[de:1 x5] */
            uint8_t v=MR(z,hl); MW(z,de,v); IDLE(z,de,2);
            bc--;
            { uint8_t n=z->A+v;
              z->F=(z->F&(F_S|F_Z|F_C))|(bc?F_PV:0)|(n&F_X)|((n&0x02)<<4); }
            if (rep && bc) {
                IDLE(z,de,5); z->PC-=2;
                /* while repeating, X/Y come from the high byte of PC */
                z->F=(z->F&~(F_X|F_Y))|((z->PC>>8)&(F_X|F_Y));
                z->MEMPTR=(uint16_t)(z->PC+1);
            }
            hl+=step; de+=step;
            z->H=hl>>8;z->L=hl&0xFF;z->D=de>>8;z->E=de&0xFF;z->B=bc>>8;z->C=bc&0xFF;
            return; }
        case 1: { /* CPI/CPD/CPIR/CPDR   pc:4,pc+1:4,hl:3,hl:1 x5,[hl:1 x5] */
            uint8_t v=MR(z,hl), r=z->A-v; IDLE(z,hl,5);
            bc--;
            { uint8_t hf=(z->A^v^r)&F_H;
              z->F=(z->F&F_C)|F_N|(r?0:F_Z)|(r&F_S)|hf|(bc?F_PV:0);
              uint8_t n=r-(hf?1:0);
              z->F|=(n&F_X)|((n&0x02)<<4); }
            if (rep && bc && r) {
                IDLE(z,hl,5); z->PC-=2;
                z->F=(z->F&~(F_X|F_Y))|((z->PC>>8)&(F_X|F_Y));
                z->MEMPTR=(uint16_t)(z->PC+1);
            } else {
                z->MEMPTR=(uint16_t)(z->MEMPTR+step);
            }
            hl+=step;
            z->H=hl>>8;z->L=hl&0xFF;z->B=bc>>8;z->C=bc&0xFF;
            return; }
        case 2: { /* INI/IND/INIR/INDR   pc:4,pc+1:4,ir:1,I/O,hl:3,[hl:1 x5] */
            IDLE(z,IRADDR(z),1);
            z->MEMPTR=(uint16_t)(bc+step);              /* BC before B is decremented */
            uint8_t v=PIN(z,bc); MW(z,hl,v);
            z->B--;
            { unsigned k=(unsigned)v+(uint8_t)(z->C+step);
              z->F=((v&0x80)?F_N:0)|((k>0xFF)?(F_H|F_C):0)
                  |(parity_tab[(k&7)^z->B]?F_PV:0)|SZxy(z->B); }
            if (rep && z->B) { IDLE(z,hl,5); z->PC-=2; block_io_repeat_flags(z,v); z->MEMPTR=(uint16_t)(z->PC+1); }
            hl+=step;
            z->H=hl>>8;z->L=hl&0xFF;
            return; }
        case 3: { /* OUTI/OUTD/OTIR/OTDR pc:4,pc+1:4,ir:1,hl:3,I/O,[bc:1 x5] */
            IDLE(z,IRADDR(z),1);
            uint8_t v=MR(z,hl);
            z->B--;
            z->MEMPTR=(uint16_t)(BC(z)+step);           /* BC after B is decremented */
            POUT(z,BC(z),v);
            hl+=step;
            z->H=hl>>8;z->L=hl&0xFF;
            { unsigned k=(unsigned)v+z->L;
              z->F=((v&0x80)?F_N:0)|((k>0xFF)?(F_H|F_C):0)
                  |(parity_tab[(k&7)^z->B]?F_PV:0)|SZxy(z->B); }
            if (rep && z->B) { IDLE(z,BC(z),5); z->PC-=2; block_io_repeat_flags(z,v); z->MEMPTR=(uint16_t)(z->PC+1); }
            return; }
        }
    }
    /* anything else: 8T NOP */
}

/* Does this (unprefixed) opcode write the F register?  That decides what the
 * hidden Q register holds after it (see z80.h).  CB and ED instructions set
 * z->fw themselves.                                                         */
static int main_writes_f(uint8_t op) {
    if (op >= 0x80 && op <= 0xBF) return 1;                 /* ALU A,r / A,(HL) */
    switch (op & 0xC7) {
        case 0x04: case 0x05: case 0xC6: return 1;          /* INC r, DEC r, ALU A,n */
    }
    switch (op) {
        case 0x07: case 0x0F: case 0x17: case 0x1F:         /* RLCA RRCA RLA RRA */
        case 0x27: case 0x2F: case 0x37: case 0x3F:         /* DAA CPL SCF CCF */
        case 0x09: case 0x19: case 0x29: case 0x39:         /* ADD HL,rr */
            return 1;
    }
    return 0;
}

/* ── Main opcode decoder ─────────────────────────────────────────────────── */
static void exec_main(Z80 *z) {
    int     pfx = 0;
    uint8_t op  = FETCH(z);

    /* DD/FD prefixes: each one is a 4T M1 cycle and only the last counts.
       A (pathological) endless run of prefixes is cut every few bytes so the
       caller always regains control: the prefix just fetched is "un-fetched"
       and will start the next z80f_step.                                    */
    for (int guard = 0; op == 0xDD || op == 0xFD; guard++) {
        if (guard >= 8) {
            z->PC--; z->cyc -= 4;
            z->R = (z->R & 0x80) | ((z->R - 1) & 0x7F);
            return;
        }
        pfx = (op == 0xDD) ? 1 : 2;
        op  = FETCH(z);
    }

    int y=(op>>3)&7, p=(op>>4)&3;
    z->fw = (uint8_t)main_writes_f(op);

    /* ── LD r,r' / HALT (0x40-0x7F) ── */
    if (op >= 0x40 && op <= 0x7F) {
        if (op == 0x76) { z->halted=1; z->PC--; return; } /* HALT */
        int dst=y, src=op&7;
        if (pfx && (src==6 || dst==6)) {
            /* LD r,(IX+d) / LD (IX+d),r   pc:4,pc+1:4,pc+2:3,pc+2:1 x5,ea:3
               The register operand is the plain H/L: no IXh/IXl substitution
               when (IX/IY+d) is the other operand.                          */
            uint16_t ea=idx_ea(z,pfx);
            if (dst==6) MW(z,ea,reg_get(z,src));
            else        reg_set(z,dst,MR(z,ea));
            return;
        }
        if      (src==6) reg_set(z,dst,MR(z,HL(z)));
        else if (dst==6) MW(z,HL(z),reg_get(z,src));
        else             regx_set(z,dst,regx_get(z,src,pfx),pfx);
        return;
    }

    /* ── ALU A,r (0x80-0xBF) ── */
    if (op >= 0x80 && op <= 0xBF) {
        int src=op&7;
        uint8_t v;
        if (src==6) v=MR(z, pfx ? idx_ea(z,pfx) : HL(z));
        else        v=regx_get(z,src,pfx);
        alu_op(z,y,v);
        return;
    }

    switch(op){
    /* ── NOP ── */
    case 0x00: return;

    /* ── LD r,n ── */
    case 0x06:case 0x0E:case 0x16:case 0x1E:case 0x26:case 0x2E:case 0x36:case 0x3E:
        if (y==6) {
            if (pfx) {  /* LD (IX+d),n   pc:4,pc+1:4,pc+2:3,pc+3:3,pc+3:1 x2,ea:3 */
                int8_t  d=(int8_t)MR(z,z->PC++);
                uint8_t n=MR(z,z->PC);
                IDLE(z,z->PC,2);
                z->PC++;
                uint16_t ea=(uint16_t)((pfx==1?z->IX:z->IY)+d);
                z->MEMPTR=ea;
                MW(z,ea,n);
            } else {    /* LD (HL),n     pc:4,pc+1:3,hl:3 */
                uint8_t n=READ8(z);
                MW(z,HL(z),n);
            }
        } else {
            regx_set(z,y,READ8(z),pfx);
        }
        return;

    /* ── LD rr,nn ── */
    case 0x01:case 0x11:case 0x21:case 0x31:
        WREG(z,p,READ16(z),pfx); return;

    /* ── INC/DEC rr          pc:4,ir:1 x2 ── */
    case 0x03:case 0x13:case 0x23:case 0x33:
        IDLE(z,IRADDR(z),2); WREG(z,p,RREG(z,p,pfx)+1,pfx); return;
    case 0x0B:case 0x1B:case 0x2B:case 0x3B:
        IDLE(z,IRADDR(z),2); WREG(z,p,RREG(z,p,pfx)-1,pfx); return;

    /* ── INC r / DEC r       (HL): pc:4,hl:3,hl:1,hl(w):3 ── */
    case 0x04:case 0x0C:case 0x14:case 0x1C:case 0x24:case 0x2C:case 0x34:case 0x3C:
    case 0x05:case 0x0D:case 0x15:case 0x1D:case 0x25:case 0x2D:case 0x35:case 0x3D:
    {
        int is_dec = op & 1;
        if (y==6) {
            uint16_t ea = pfx ? idx_ea(z,pfx) : HL(z);
            uint8_t  v  = MR(z,ea);
            IDLE(z,ea,1);
            MW(z,ea, is_dec ? dec8(z,v) : inc8(z,v));
        } else {
            uint8_t v=regx_get(z,y,pfx);
            regx_set(z,y, is_dec ? dec8(z,v) : inc8(z,v), pfx);
        }
        return;
    }

    /* ── ADD HL,rr           pc:4,ir:1 x7 ── */
    case 0x09:case 0x19:case 0x29:case 0x39:
    { IDLE(z,IRADDR(z),7);
      uint16_t hl=RREG(z,2,pfx); WREG(z,2,add16(z,hl,RREG(z,p,pfx)),pfx); return; }

    /* ── LD (rr),A / LD A,(rr) ── */
    /* MEMPTR after a store through BC/DE or an absolute address: low byte =
       address+1, high byte = A.  After a load: address+1.                    */
    case 0x02: { uint16_t a=BC(z); z->MEMPTR=(uint16_t)(((a+1)&0xFF)|(z->A<<8)); MW(z,a,z->A); return; }
    case 0x12: { uint16_t a=DE(z); z->MEMPTR=(uint16_t)(((a+1)&0xFF)|(z->A<<8)); MW(z,a,z->A); return; }
    case 0x0A: { uint16_t a=BC(z); z->MEMPTR=(uint16_t)(a+1); z->A=MR(z,a); return; }
    case 0x1A: { uint16_t a=DE(z); z->MEMPTR=(uint16_t)(a+1); z->A=MR(z,a); return; }

    /* ── LD (nn),HL/IX/IY / LD HL/IX/IY,(nn) ── */
    case 0x22:{ uint16_t a=READ16(z); uint16_t hl=RREG(z,2,pfx);
                z->MEMPTR=(uint16_t)(a+1);
                MW(z,a,hl&0xFF); MW(z,(uint16_t)(a+1),hl>>8); return; }
    case 0x2A:{ uint16_t a=READ16(z);
                z->MEMPTR=(uint16_t)(a+1);
                uint16_t lo=MR(z,a); uint16_t hi=MR(z,(uint16_t)(a+1));
                WREG(z,2,lo|(hi<<8),pfx); return; }
    case 0x32:{ uint16_t a=READ16(z); z->MEMPTR=(uint16_t)(((a+1)&0xFF)|(z->A<<8)); MW(z,a,z->A); return; }
    case 0x3A:{ uint16_t a=READ16(z); z->MEMPTR=(uint16_t)(a+1); z->A=MR(z,a); return; }

    /* ── RLCA/RRCA/RLA/RRA ── */
    case 0x07:{ uint8_t c=z->A>>7; z->A=(z->A<<1)|c;
                z->F=(z->F&(F_S|F_Z|F_PV))|c|(z->A&(F_X|F_Y)); return; }
    case 0x0F:{ uint8_t c=z->A&1;  z->A=(z->A>>1)|(c<<7);
                z->F=(z->F&(F_S|F_Z|F_PV))|c|(z->A&(F_X|F_Y)); return; }
    case 0x17:{ uint8_t c=z->A>>7; z->A=(z->A<<1)|(z->F&F_C);
                z->F=(z->F&(F_S|F_Z|F_PV))|c|(z->A&(F_X|F_Y)); return; }
    case 0x1F:{ uint8_t c=z->A&1;  z->A=(z->A>>1)|((z->F&F_C)<<7);
                z->F=(z->F&(F_S|F_Z|F_PV))|c|(z->A&(F_X|F_Y)); return; }

    /* ── DAA ──
       The low/high nibble corrections depend on H/C *or* on the digit being
       out of range, for additions and subtractions alike.                   */
    case 0x27:{
        uint8_t a=z->A, f=z->F, corr=0, cy=f&F_C;
        if ((f&F_H) || (a&0x0F)>9) corr=0x06;
        if (cy || a>0x99)          corr|=0x60;
        if (a>0x99)                cy=F_C;
        z->A=(f&F_N) ? (uint8_t)(a-corr) : (uint8_t)(a+corr);
        z->F=(f&F_N)|SZP(z->A)|cy|((a^z->A)&F_H);
        return; }

    /* ── CPL ── */
    case 0x2F: z->A=~z->A; z->F=(z->F&(F_S|F_Z|F_PV|F_C))|F_H|F_N|(z->A&(F_X|F_Y)); return;

    /* ── SCF / CCF ──
       X/Y = ((Q ^ F) | A): if the previous instruction wrote F (Q = F) they
       come from A alone; if it did not (Q = 0) they are A | F.  (This is the
       behaviour of Zilog chips; NEC/ST variants differ.)                    */
    case 0x37: { uint8_t fo=z->F; z->F=(fo&(F_S|F_Z|F_PV))|F_C|(((z->Q^fo)|z->A)&(F_X|F_Y)); return; }
    case 0x3F:{ uint8_t fo=z->F,oc=fo&F_C;
                z->F=(fo&(F_S|F_Z|F_PV))|(oc?0:F_C)|(oc?F_H:0)|(((z->Q^fo)|z->A)&(F_X|F_Y)); return; }

    /* ── EX AF,AF' / EXX / EX DE,HL / EX (SP),HL ── */
    case 0x08:{ uint8_t ta=z->A,tf=z->F; z->A=z->A_;z->F=z->F_;z->A_=ta;z->F_=tf; return; }
    case 0xD9:{ uint8_t tb=z->B,tc=z->C,td=z->D,te=z->E,th=z->H,tl=z->L;
                z->B=z->B_;z->C=z->C_;z->D=z->D_;z->E=z->E_;z->H=z->H_;z->L=z->L_;
                z->B_=tb;z->C_=tc;z->D_=td;z->E_=te;z->H_=th;z->L_=tl; return; }
    case 0xEB:{ uint8_t td=z->D,te=z->E; z->D=z->H;z->E=z->L;z->H=td;z->L=te; return; }
    /* EX (SP),HL            pc:4,sp:3,sp+1:3,sp+1:1,sp+1(w):3,sp(w):3,sp:1 x2 */
    case 0xE3:{ uint16_t sp=z->SP, sp1=(uint16_t)(sp+1); uint16_t hl=RREG(z,2,pfx);
                uint16_t lo=MR(z,sp); uint16_t hi=MR(z,sp1);
                IDLE(z,sp1,1);
                MW(z,sp1,hl>>8); MW(z,sp,hl&0xFF);
                IDLE(z,sp,2);
                z->MEMPTR=(uint16_t)(lo|(hi<<8));
                WREG(z,2,lo|(hi<<8),pfx); return; }

    /* ── DJNZ                pc:4,ir:1,pc+1:3,[pc+1:1 x5] ──
       MEMPTR = the jump target whenever a jump is taken (JR, DJNZ, JP, CALL,
       RET, RST...).                                                         */
    case 0x10:{ IDLE(z,IRADDR(z),1);
                int8_t d=(int8_t)MR(z,z->PC);
                z->B--;
                if(z->B){ IDLE(z,z->PC,5); z->PC+=(int16_t)d; z->PC++; z->MEMPTR=z->PC; }
                else z->PC++;
                return; }

    /* ── JR / JR cc          pc:4,pc+1:3,[pc+1:1 x5] ── */
    case 0x18:{ int8_t d=(int8_t)MR(z,z->PC); IDLE(z,z->PC,5); z->PC+=(int16_t)d; z->PC++; z->MEMPTR=z->PC; return; }
    case 0x20:case 0x28:case 0x30:case 0x38:
    { int8_t d=(int8_t)MR(z,z->PC);
      if(eval_cc(z,y-4)){ IDLE(z,z->PC,5); z->PC+=(int16_t)d; z->PC++; z->MEMPTR=z->PC; }
      else z->PC++;
      return; }

    /* ── JP ── (JP (HL) leaves MEMPTR alone; JP cc,nn sets it taken or not) */
    case 0xC3:{ uint16_t nn=READ16(z); z->PC=nn; z->MEMPTR=nn; return; }
    case 0xE9: z->PC=RREG(z,2,pfx); return;
    case 0xC2:case 0xCA:case 0xD2:case 0xDA:case 0xE2:case 0xEA:case 0xF2:case 0xFA:
    { uint16_t nn=READ16(z); z->MEMPTR=nn; if(eval_cc(z,y)) z->PC=nn; return; }

    /* ── CALL / RET          CALL: pc:4,pc+1:3,pc+2:3,[pc+2:1,sp-1:3,sp-2:3] ── */
    case 0xCD:
    case 0xC4:case 0xCC:case 0xD4:case 0xDC:case 0xE4:case 0xEC:case 0xF4:case 0xFC:
    { uint16_t lo=MR(z,z->PC++); uint16_t hi=MR(z,z->PC);
      z->MEMPTR=(uint16_t)(lo|(hi<<8));            /* taken or not */
      if(op==0xCD || eval_cc(z,y)){
          IDLE(z,z->PC,1); z->PC++;
          PUSH16(z,z->PC); z->PC=lo|(hi<<8);
      } else z->PC++;
      return; }
    case 0xC9: z->PC=POP16(z); z->MEMPTR=z->PC; return;
    /* RET cc                pc:4,ir:1,[sp:3,sp+1:3] */
    case 0xC0:case 0xC8:case 0xD0:case 0xD8:case 0xE0:case 0xE8:case 0xF0:case 0xF8:
        IDLE(z,IRADDR(z),1);
        if(eval_cc(z,y)) { z->PC=POP16(z); z->MEMPTR=z->PC; }
        return;

    /* ── RST                 pc:4,ir:1,sp-1:3,sp-2:3 ── */
    case 0xC7:case 0xCF:case 0xD7:case 0xDF:case 0xE7:case 0xEF:case 0xF7:case 0xFF:
        IDLE(z,IRADDR(z),1);
        PUSH16(z,z->PC); z->PC=(uint16_t)(op&0x38); z->MEMPTR=z->PC; return;

    /* ── PUSH / POP          PUSH: pc:4,ir:1,sp-1:3,sp-2:3 ── */
    case 0xC1:case 0xD1:case 0xE1:case 0xF1:
    { uint16_t v=POP16(z);
      if(p==2&&pfx){if(pfx==1)z->IX=v;else z->IY=v;}else WREG2(z,p,v); return; }
    case 0xC5:case 0xD5:case 0xE5:case 0xF5:
    { uint16_t v=(p==2&&pfx)?(pfx==1?z->IX:z->IY):RREG2(z,p);
      IDLE(z,IRADDR(z),1);
      PUSH16(z,v); return; }

    /* ── ALU A,n ── */
    case 0xC6:case 0xCE:case 0xD6:case 0xDE:case 0xE6:case 0xEE:case 0xF6:case 0xFE:
        alu_op(z,y,READ8(z)); return;

    /* ── IN/OUT              pc:4,pc+1:3,I/O ── */
    case 0xDB:{ uint8_t n=READ8(z); uint16_t port=(uint16_t)((z->A<<8)|n);
                z->MEMPTR=(uint16_t)(port+1);
                z->A=PIN(z,port); return; }
    case 0xD3:{ uint8_t n=READ8(z);
                z->MEMPTR=(uint16_t)(((n+1)&0xFF)|(z->A<<8));
                POUT(z,(uint16_t)((z->A<<8)|n),z->A); return; }

    /* ── LD SP,HL/IX/IY      pc:4,ir:1 x2 ── */
    case 0xF9: IDLE(z,IRADDR(z),2); z->SP=RREG(z,2,pfx); return;

    /* ── DI / EI ── */
    case 0xF3: z->IFF1=z->IFF2=0; return;
    case 0xFB: z->IFF1=z->IFF2=1; z->ei_delay=1; return;

    /* ── Prefixes ── */
    case 0xCB: exec_cb(z,pfx); return;
    case 0xED: exec_ed(z);     return;   /* DD/FD before ED is ignored */

    default: return;
    }
}

/* ═══════════════════════════════════════════════════════════════════════════
   Public API
   ═══════════════════════════════════════════════════════════════════════════ */
void z80f_init(Z80 *z, Z80Bus bus) {
    memset(z, 0, sizeof(*z));
    z->bus = bus;
    z80f_reset(z);
}

void z80f_reset(Z80 *z) {
    z->PC=0; z->SP=0xFFFF;
    z->A=0xFF; z->F=0xFF;
    z->IFF1=z->IFF2=0;
    z->IM=0; z->halted=0; z->ei_delay=0;
    z->I=0; z->R=0;
    z->ld_a_ir=0;
    z->MEMPTR=0; z->Q=0; z->fw=0;
}

int z80f_step(Z80 *z) {
    if (z->bus.pre_exec) {
        z->bus.pre_exec(z->bus.ctx2, z->PC);
        if (z->bus.abort_exec) {
            z->bus.abort_exec = 0;
            return 0;   /* no ejecutar; PC no avanza */
        }
    }
    int start = z->cyc;
    if (z->ei_delay > 0) z->ei_delay--;
    z->ld_a_ir = 0;
    z->fw = 0;
    if (z->halted) {
        /* A halted CPU keeps running M1 cycles (NOPs) on the byte that follows
           the HALT; PC is kept pointing at the HALT itself.                  */
        (void)ZRD((uint16_t)(z->PC + 1));
        z->cyc += 4;
        INC_R(z);
    } else {
        exec_main(z);
    }
    /* Q for the next instruction: F as written by this one, or 0 */
    z->Q = z->fw ? z->F : 0;
    return z->cyc - start;
}

/* Maskable interrupt request.
   Acknowledge cycle: 7T (M1 with two automatic wait states), then the return
   address is pushed (3T + 3T).  IM 2 adds two reads for the vector (3T + 3T).
   Total: 13T in IM 0/1, 19T in IM 2.                                         */
int z80f_int(Z80 *z) {
    if (!z->IFF1 || z->ei_delay > 0) return 0;
    int start = z->cyc;
    if (z->halted) { z->halted = 0; z->PC++; }   /* resume after the HALT */
    if (z->ld_a_ir) { z->F &= ~F_PV; z->ld_a_ir = 0; }
    z->IFF1 = z->IFF2 = 0;
    INC_R(z);
    z->cyc += 7;
    PUSH16(z, z->PC);
    if (z->IM == 2) {
        uint16_t vec = (uint16_t)((z->I << 8) | 0xFF);
        uint16_t lo  = MR(z, vec);
        uint16_t hi  = MR(z, (uint16_t)(vec + 1));
        z->PC = lo | (hi << 8);
    } else {
        z->PC = 0x0038;      /* IM 1, and IM 0 with 0xFF (RST 38h) on the bus */
    }
    z->MEMPTR = z->PC;
    z->Q = 0;                /* accepting an interrupt writes no flags */
    return z->cyc - start;
}

/* Non-maskable interrupt: 5T M1 + push (3T + 3T) = 11T.  IFF2 keeps the
   previous state of IFF1 so RETN can restore it.                            */
int z80f_nmi(Z80 *z) {
    int start = z->cyc;
    if (z->halted) { z->halted = 0; z->PC++; }
    z->IFF1 = 0;
    INC_R(z);
    z->cyc += 5;
    PUSH16(z, z->PC);
    z->PC = 0x0066;
    z->MEMPTR = z->PC;
    z->Q = 0;
    return z->cyc - start;
}
