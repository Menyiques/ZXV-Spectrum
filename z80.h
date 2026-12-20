/* z80.h -- Zilog Z80 CPU emulator public interface
 *
 * Timing model
 * ------------
 * The core keeps a T-state clock in Z80.cyc and advances it machine cycle by
 * machine cycle (opcode fetch 4T, memory read/write 3T, I/O 4T, plus the
 * internal T-states of each instruction, in the same order as the real chip).
 *
 * Every bus callback is invoked at the START of its machine cycle, i.e. with
 * Z80.cyc holding the T-state at which that cycle begins.  A machine that
 * needs wait states (ULA contention, slow peripherals...) simply adds them
 * to Z80.cyc inside the callback; the core then adds the nominal length of
 * the cycle on top.  Machines without wait states can ignore Z80.cyc.
 */
#ifndef Z80_H
#define Z80_H

#include <stdint.h>

/* --- Flag bit positions -------------------------------------------------- */
#define F_C  0x01   /* Carry */
#define F_N  0x02   /* Add/Subtract */
#define F_PV 0x04   /* Parity / Overflow */
#define F_X  0x08   /* Undocumented bit 3 */
#define F_H  0x10   /* Half-carry */
#define F_Y  0x20   /* Undocumented bit 5 */
#define F_Z  0x40   /* Zero */
#define F_S  0x80   /* Sign */

/* --- Memory / I/O bus callbacks ------------------------------------------ */
typedef struct {
    uint8_t (*mem_read) (void *ctx, uint16_t addr);
    void    (*mem_write)(void *ctx, uint16_t addr, uint8_t val);
    uint8_t (*io_read)  (void *ctx, uint16_t port);
    void    (*io_write) (void *ctx, uint16_t port, uint8_t val);
    /* Optional debug hook: called before each instruction with current PC.
     * Set to NULL to disable.  ctx2 is a separate context pointer so the
     * debugger does not conflict with the machine ctx. */
    void    (*pre_exec) (void *ctx2, uint16_t pc);
    void    *ctx;
    void    *ctx2;       /* debugger context (Debugger*) */
    int      extra_ts;   /* obsolete (kept for source compatibility): wait
                          * states are now added directly to Z80.cyc.       */
    /* Si pre_exec pone este flag a 1, z80_step aborta sin ejecutar la
     * instruccion (PC no avanza). Util para que el debugger pause ANTES
     * de ejecutar la instruccion en el breakpoint. */
    int      abort_exec;
    /* Optional: 'n' internal T-states during which 'addr' is on the address
     * bus but MREQ is not active (the 48K/128K ULA still stalls the CPU if
     * that address is in contended memory).  The callback must advance
     * Z80.cyc by n plus any wait states.  NULL = the core just adds n.     */
    void    (*mem_idle) (void *ctx, uint16_t addr, int n);
} Z80Bus;

/* --- CPU state ------------------------------------------------------------- */
typedef struct {
    /* Main registers */
    uint8_t  A, F, B, C, D, E, H, L;
    /* Alternate registers */
    uint8_t  A_, F_, B_, C_, D_, E_, H_, L_;
    /* Index registers (stored as 16-bit) */
    uint16_t IX, IY;
    /* Special registers */
    uint16_t SP, PC;
    uint8_t  I, R;
    /* Interrupt control */
    int      IFF1, IFF2;
    int      IM;         /* interrupt mode 0/1/2 */
    int      halted;
    int      ei_delay;   /* EI delay: interrupt blocked for 1 instruction */
    /* Bus */
    Z80Bus   bus;
    /* T-state clock (see "Timing model" above).  Owned by the machine: it may
     * set it to any value between instructions (e.g. position in the frame). */
    int      cyc;
    /* Set by LD A,I / LD A,R until the next instruction: an interrupt accepted
     * right after them resets P/V (NMOS Z80 quirk).                          */
    int      ld_a_ir;
    /* Hidden registers that leak into the undocumented flags (X = bit 3,
     * Y = bit 5):
     *   MEMPTR (a.k.a. WZ): internal temporary register.  Its high byte
     *     becomes X/Y of BIT n,(HL), and the ports/addresses it holds are
     *     what the real chip leaves there after jumps, calls, indexed
     *     accesses, 16-bit loads, I/O...
     *   Q: the F register as written by the previous instruction, or 0 if
     *     that instruction did not write F.  SCF and CCF take X/Y from it.
     * Both are 0 after a reset. */
    uint16_t MEMPTR;
    uint8_t  Q;
    uint8_t  fw;         /* internal: the instruction being run writes F    */
} Z80;

/* --- Public API ------------------------------------------------------------ */
void z80_init (Z80 *z, Z80Bus bus);
void z80_reset(Z80 *z);
int  z80_step (Z80 *z);         /* execute one instruction, return T-states
                                 * (0 if the debug hook aborted it)          */
int  z80_int  (Z80 *z);         /* maskable interrupt request: returns the
                                 * T-states used (13 / 19), or 0 if it was
                                 * not accepted (DI, or right after EI)      */
int  z80_nmi  (Z80 *z);         /* non-maskable interrupt, returns T-states  */

#endif /* Z80_H */
