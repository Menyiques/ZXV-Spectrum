/*
 * spectrum.c - Un Spectrum 48K y 128K como programa nativo de ZX-V (fase 4).
 *
 * El Z80 es el núcleo de ZXC (z80.c, exacto al ciclo de máquina) con la
 * memoria en línea (build.sh hace z80_fast.c), paginada de 16 en 16 KB.
 * Las ROM del Spectrum no van con el programa: se leen de 48.rom y 128.rom
 * (32 KB: la del editor y la del BASIC de 48K) en la carpeta desde la que
 * se arranca; basta con una de las dos.
 *
 * - 50 imágenes por segundo (69.888 T cada una en el 48K, 70.908 en el
 *   128K), con time_us de ZX-V.
 * - 128K: los 8 bancos de RAM (en la VRAM oculta de ZX-V), el puerto 0x7FFD
 *   (banco en 0xC000, ROM, pantalla sombra del banco 7 y bloqueo) y el AY.
 * - Pantalla: bitmap y atributos al modo 0 de ZX-V (256x192, 4 bpp), con
 *   el parpadeo (FLASH) y el borde (de un color por imagen).
 * - Teclado: la matriz del Spectrum que ya da ZX-V (KEYROWS); el mando 1
 *   como Kempston (sus 5 bits bajos son los mismos).
 * - Ficheros: .z80 (versiones 1, 2 y 3, de 48K y 128K), .sna (48K y 128K)
 *   y .tap, este con una trampa en LD-BYTES de la ROM (carga al instante)
 *   y LOAD "" tecleado solo (en el 128K, Enter en el menú: Tape Loader).
 * - Sonido: el beeper (bit 4 del puerto 0xFE) por canales de muestras de
 *   ZX-V, 960 muestras por imagen con los niveles intermedios; el AY, por
 *   el AY de ZX-V con la hora de cada escritura.
 * - Teclas: F1 el selector de ficheros, F5 reiniciar, F10 volver al BASIC;
 *   en el selector, F2 cambia entre 48K y 128K.
 *
 * Aún no: contención de la ULA, TZX.
 */
#include <stdint.h>
#include "zxv.h"
#include "zxv_api.h"
#include "z80.h"

void z80f_init(Z80 *z, Z80Bus bus);
void z80f_reset(Z80 *z);
int  z80f_step(Z80 *z);
int  z80f_int(Z80 *z);

void *memset(void *d, int c, uint32_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, uint32_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }

#define REG8(a)  (*(volatile uint8_t *)(uintptr_t)(a))
#define REG16(a) (*(volatile uint16_t *)(uintptr_t)(a))

/* ------------------------------------------------------------------ */
/* La memoria                                                           */
/*                                                                      */
/* zmap[p] es lo que se ve en 0x4000 * p, ya restado: la dirección a    */
/* está en zmap[a >> 14][a] (así lo lee z80_fast.c). La ROM no se       */
/* escribe (z80_fast.c mira a >= 0x4000).                               */

ZXV_VRAM0_DATA static uint8_t ram_lo[4][16384];  /* bancos 0-3 */
ZXV_VRAM1_DATA static uint8_t ram_hi[4][16384];  /* bancos 4-7 */
static uint8_t rom48_buf[16384], rom128[32768];
static uint8_t *rom48;                           /* 48.rom, o la 2.ª mitad de 128.rom */
static int have48, have128;
uint8_t *zmap[4];

static uint8_t *bank(int n) { return n < 4 ? ram_lo[n] : ram_hi[n - 4]; }
static uint8_t rd(uint16_t a) { return zmap[a >> 14][a]; }
static void wr(uint16_t a, uint8_t v) { if (a >= 0x4000) zmap[a >> 14][a] = v; }

/* ------------------------------------------------------------------ */
/* La máquina                                                           */

static Z80 z;
static int is128;                    /* el modelo: 0 el 48K, 1 el 128K   */
static int frame_t = 69888;          /* T por imagen                     */
static uint8_t p7ffd;                /* lo último escrito en 0x7FFD      */
static uint8_t border, last_out;
static uint8_t keyrows[8];           /* 0 = pulsada, como el Spectrum    */
static uint8_t autokeys[8];          /* lo que se teclea solo (1 = pulsada) */
static uint32_t frames;

static void map_update(void)
{
    zmap[0] = is128 ? rom128 + ((p7ffd & 0x10) ? 0x4000 : 0) : rom48;
    zmap[1] = bank(5) - 0x4000;
    zmap[2] = bank(2) - 0x8000;
    zmap[3] = bank(is128 ? p7ffd & 7 : 0) - 0xC000;
}

/* La ROM del BASIC de 48K, la que tiene LD-BYTES y la letra */
static const uint8_t *rom_basic(void) { return is128 ? rom128 + 0x4000 : rom48; }

/* ------------------------------------------------------------------ */
/* Sonido: el beeper por un canal de muestras de ZX-V (spec 5.6)        */
/*                                                                      */
/* Cada imagen del Spectrum son 20 ms: 960 muestras de 48 kHz. Durante  */
/* la imagen se apuntan los T-estados en que cambia el bit 4 del puerto */
/* 0xFE; al acabar, cada muestra es la parte de su tiempo (unos 73 T)   */
/* con el altavoz arriba, así que los cambios muy rápidos (los efectos  */
/* que juegan con la anchura del pulso) salen como niveles intermedios. */
/* Las muestras se suben a un anillo de 0,5 s en la memoria de sonido,  */
/* que los canales 8-11 tocan en bucle a 48 kHz desde snd_t0 (us de     */
/* ZX-V): dos a cada lado, para que suene como el beeper de ZX-V.       */
/* La muestra wpos del anillo suena en snd_t0 + wpos / 48 ms: se escribe*/
/* unos 30 ms por delante (la imagen se emula de golpe tras el VBLANK y */
/* las 5 de cada 6 VBLANK la adelantan hasta 13 ms). Si se sale del     */
/* margen (al empezar, tras el selector, si va lento), vuelve a empezar.*/
/*                                                                      */
/* El AY (128K) va al primer AY de ZX-V, que es el mismo (1,7734 MHz),  */
/* por la cola con marca de tiempo: cada escritura a la hora de su      */
/* T-estado en la misma escala que el anillo.                           */

#define SND_CH     8                             /* los canales 8-11 */
#define SND_VOL    54                            /* 4 x 54: el volumen del beeper de ZX-V */
#define SND_SLOT   255                           /* su entrada en la tabla */
#define SND_RING   24000u                        /* 0,5 s: 25 imágenes */
#define SND_FRAME  960u                          /* muestras por imagen */
#define SND_LEAD   1440u                         /* 30 ms por delante */
#define SND_AMP    127                           /* el altavoz arriba */
#define SND_MAXCHG 8192

static uint32_t chg[SND_MAXCHG];                 /* T-estados de los cambios */
static int nchg, snd_now, snd_lv0;               /* nivel ahora y al empezar la imagen */
static int8_t snd_buf[2][SND_FRAME] __attribute__((aligned(4)));
static int snd_bi, snd_on;
static uint32_t snd_t0, snd_wpos;
static uint8_t ay_reg[16], ay_sel;
static const uint8_t ay_mask[16] = { 0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
                                     0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF };

static void snd_reg(uint32_t t, int r, int v)
{
    for (int c = SND_CH; c < SND_CH + 4; c++) zxv_ay_event(t, (int)ZXV_SMP_REG(c, r), v);
}

static void snd_upload(uint32_t dst, const void *src, uint32_t len)
{
    while (REG8(ZXV_S_SMP_UPLOAD) == 1) {}       /* la anterior aún no ha acabado */
    *(volatile uint32_t *)(uintptr_t)ZXV_S_SMP_SRC = (uint32_t)(uintptr_t)src;
    *(volatile uint32_t *)(uintptr_t)ZXV_S_SMP_DST = dst;
    *(volatile uint32_t *)(uintptr_t)ZXV_S_SMP_LEN = len;
    __asm__ volatile ("fence w, w" ::: "memory");
    REG8(ZXV_S_SMP_UPLOAD) = 1;
}

static void snd_init(void)
{
    static uint32_t e[3] = { 0 | (uint32_t)ZXV_SMP_PCM8 << 24, SND_RING, 0 };   /* en bucle */
    snd_upload(ZXV_SMP_TABLE + SND_SLOT * ZXV_SMP_SLOT_SIZE, e, sizeof e);
    while (REG8(ZXV_S_SMP_UPLOAD) == 1) {}
    for (int c = 0; c < 4; c++) zxv_smp_prepare(SND_CH + c, SND_SLOT, 0x10000u, SND_VOL, c < 2 ? 0 : 255);
}

/* La hora (para zxv_ay_event) del T-estado cyc de la imagen en curso */
static uint32_t snd_time(int cyc)
{
    return snd_t0 + snd_wpos / 48u * 1000u + (uint32_t)cyc * 20000u / (uint32_t)frame_t - ZXV_BEEP_LATENCY_US;
}

static void snd_beeper(int level)
{
    if (level == snd_now) return;
    snd_now = level;
    if (nchg < SND_MAXCHG) chg[nchg++] = (uint32_t)z.cyc;
}

static void ay_write(uint8_t v)
{
    if (ay_sel > 15) return;
    ay_reg[ay_sel] = v & ay_mask[ay_sel];
    if (ay_sel < 14 && snd_on) zxv_ay_event(snd_time(z.cyc), ay_sel, ay_reg[ay_sel]);
}

/* El AY callado ya (los volúmenes a 0), sin tocar lo que el Spectrum cree */
static void ay_mute(void)
{
    zxv_ay_write(8, 0); zxv_ay_write(9, 0); zxv_ay_write(10, 0);
}

/* Al empezar cada imagen: si hace falta, el canal vuelve a empezar */
static void snd_frame_start(void)
{
    uint32_t now = zxv_time_us();
    if (snd_on) {
        int32_t dt = (int32_t)(now - snd_t0);    /* antes de empezar, negativo */
        int32_t d = (int32_t)snd_wpos - (int32_t)(((int64_t)dt * 6) / 125);
        if (d >= (int32_t)(SND_LEAD / 2) && d <= (int32_t)(SND_RING - 3 * SND_FRAME)) return;
        snd_reg(now, ZXV_SMP_CTRL, ZXV_SMP_STOP | ZXV_SMP_NOINTERP);
    }
    snd_on = 1;
    snd_wpos = 0;
    snd_t0 = now + SND_LEAD * 125u / 6u;         /* la muestra 0 suena aquí */
    snd_reg(snd_t0 - ZXV_BEEP_LATENCY_US, ZXV_SMP_CTRL, ZXV_SMP_KEY | ZXV_SMP_NOINTERP);
    if (is128)                                   /* el AY, como lo dejó el Spectrum */
        for (int r = 0; r < 14; r++) zxv_ay_event(snd_t0 - ZXV_BEEP_LATENCY_US, r, ay_reg[r]);
}

/* Al acabar: las 960 muestras de la imagen, al anillo. En unidades de  */
/* T / 960, la muestra i va de i * frame_t a (i + 1) * frame_t.         */
static void snd_frame_end(void)
{
    int8_t *o = snd_buf[snd_bi];
    int lv = snd_lv0, k = 0;
    uint32_t pos = 0, ft = (uint32_t)frame_t;
    for (uint32_t i = 0; i < SND_FRAME; i++) {
        uint32_t end = (i + 1) * ft, acc = 0;
        while (k < nchg && chg[k] * SND_FRAME < end) {
            uint32_t t = chg[k++] * SND_FRAME;
            if (lv) acc += t - pos;
            pos = t; lv ^= 1;
        }
        if (lv) acc += end - pos;
        pos = end;
        o[i] = (int8_t)(acc * SND_AMP / ft);
    }
    nchg = 0;
    snd_lv0 = snd_now;                           /* con los cambios pasado el final */
    if (snd_on) {
        snd_upload(snd_wpos % SND_RING, o, SND_FRAME);
        snd_bi ^= 1;
        snd_wpos += SND_FRAME;
        if (snd_wpos >= 2 * SND_RING) { snd_wpos -= SND_RING; snd_t0 += 500000u; }
    }
}

/* Silencio ya (al reiniciar, al ir al selector) */
static void snd_silence(void)
{
    if (snd_on) snd_reg(zxv_time_us(), ZXV_SMP_CTRL, ZXV_SMP_STOP | ZXV_SMP_NOINTERP);
    ay_mute();
    snd_on = 0;
    nchg = 0;
    snd_now = snd_lv0 = 0;
}

/* ------------------------------------------------------------------ */
/* Entrada y salida                                                     */

static uint8_t io_read(void *c, uint16_t p)
{
    (void)c;
    if (!(p & 1)) {                              /* la ULA: teclado y EAR */
        uint8_t v = 0x1F;
        for (int r = 0; r < 8; r++)
            if (!(p & (0x100u << r))) v &= (uint8_t)(keyrows[r] & ~autokeys[r]);
        /* issue 3: sin cinta, EAR sigue a lo último escrito en el bit 4 */
        return (uint8_t)(v | 0xA0 | ((last_out & 0x10) ? 0x40 : 0));
    }
    if (is128 && (p & 0xC002) == 0xC000)         /* AY: el registro elegido */
        return ay_sel < 16 ? ay_reg[ay_sel] : 0xFF;
    if (!(p & 0xE0)) {                           /* Kempston (puerto 0x1F) */
        uint16_t j = REG16(ZXV_I_JOY0);
        return (j & 0x8000u) ? (uint8_t)(j & 0x1F) : 0;
    }
    return 0xFF;
}

static void io_write(void *c, uint16_t p, uint8_t v)
{
    (void)c;
    if (!(p & 1)) { border = v & 7; last_out = v; snd_beeper((v >> 4) & 1); }
    if (!is128) return;
    if (!(p & 0x8002)) {                         /* 0x7FFD: paginación */
        if (!(p7ffd & 0x20)) { p7ffd = v; map_update(); }
    } else if ((p & 0xC002) == 0xC000) ay_sel = v; /* 0xFFFD: elegir registro */
    else if ((p & 0xC002) == 0x8000) ay_write(v);  /* 0xBFFD: escribirlo */
}

static uint8_t mem_read(void *c, uint16_t a) { (void)c; return rd(a); }
static void mem_write(void *c, uint16_t a, uint8_t v) { (void)c; wr(a, v); }

static void machine_reset(void)
{
    Z80Bus bus = { mem_read, mem_write, io_read, io_write, 0, 0, 0, 0, 0, 0 };
    for (int b = 0; b < 8; b++) memset(bank(b), 0, 16384);
    p7ffd = 0;
    frame_t = is128 ? 70908 : 69888;
    map_update();
    z80f_init(&z, bus);
    z80f_reset(&z);
    border = 7; last_out = 0;
    memset(ay_reg, 0, sizeof ay_reg); ay_sel = 0;
    snd_silence();
}

/* El modelo: 1 el 128K (si hay 128.rom), 0 el 48K (si hay alguna ROM) */
static int set_model(int m)
{
    if (m && !have128) return 0;
    is128 = m;
    machine_reset();
    return 1;
}

/* ------------------------------------------------------------------ */
/* Cinta (.tap): trampa en LD-BYTES (0x0556)                            */

static int tap = -1;                 /* fichero abierto, o -1 */

static int tap_read(void *buf, uint32_t n) { return zxv_file_read(tap, buf, n) == (int)n; }

static void tap_trap(void)
{
    uint8_t hdr[3];
    int ok = 0, tries;
    /* A = el byte de bandera que se espera; DE = longitud; IX = destino;
       acarreo = LOAD (si no, VERIFY: se da por bueno). */
    for (tries = 0; tries < 2; tries++) {
        if (tap_read(hdr, 3)) break;
        zxv_file_seek(tap, 0, ZXV_SEEK_SET);     /* al final, vuelta al principio */
    }
    if (tries < 2) {
        uint32_t len = hdr[0] | (uint32_t)hdr[1] << 8;   /* bandera + datos + suma */
        uint32_t data = len >= 2 ? len - 2 : 0, want = (uint32_t)(z.D << 8 | z.E), done = 0;
        if (hdr[2] == z.A && len >= 2) {
            uint8_t buf[256];
            int load = z.F & F_C;
            while (done < data && done < want) {
                uint32_t n = data - done;
                if (n > want - done) n = want - done;
                if (n > sizeof buf) n = sizeof buf;
                if (!tap_read(buf, n)) break;
                for (uint32_t i = 0; i < n; i++)
                    if (load) wr((uint16_t)(z.IX + done + i), buf[i]);
                done += n;
            }
            ok = done == want;
            z.IX = (uint16_t)(z.IX + done);
            want -= done;
            z.D = (uint8_t)(want >> 8); z.E = (uint8_t)want;
            zxv_file_seek(tap, (int32_t)(data - done + 1), ZXV_SEEK_CUR);   /* resto y suma */
        } else if (len >= 1)
            zxv_file_seek(tap, (int32_t)(len - 1), ZXV_SEEK_CUR);           /* otro bloque */
    }
    if (ok) z.F |= F_C; else z.F &= (uint8_t)~F_C;
    z.PC = (uint16_t)(rd(z.SP) | rd((uint16_t)(z.SP + 1)) << 8);          /* RET */
    z.SP = (uint16_t)(z.SP + 2);
}

/* ------------------------------------------------------------------ */
/* Una imagen del Spectrum                                              */

static void run_frame(void)
{
    snd_frame_start();
    z80f_int(&z);
    while (z.cyc < frame_t) {
        if (z.PC == 0x0556 && tap >= 0 && zmap[0] == rom_basic()) tap_trap();
        else z80f_step(&z);
    }
    snd_frame_end();
    z.cyc -= frame_t;
    frames++;
}

/* Teclear solo (LOAD ""): cada tecla 4 imágenes pulsada y 10 suelta */
static const char *autotype;         /* "J$P$P\n": $ = con SYMBOL SHIFT */
static int auto_wait, auto_phase;

static void key_bit(char ch, int *row, int *bit)
{
    static const char *rows[8] = { "^ZXCV", "ASDFG", "QWERT", "12345", "09876", "POIUY", "\nLKJH", " $MNB" };
    *row = -1;
    for (int r = 0; r < 8; r++)
        for (int b = 0; b < 5; b++)
            if (rows[r][b] == ch) { *row = r; *bit = b; }
}

static void autotype_step(void)
{
    if (!autotype) return;
    if (auto_wait > 0) { auto_wait--; return; }
    memset(autokeys, 0, 8);
    if (auto_phase) { auto_phase = 0; auto_wait = 10; if (!*autotype) autotype = 0; return; }
    if (!*autotype) { autotype = 0; return; }
    if (*autotype == '$') { autokeys[7] |= 2; autotype++; }
    int r, b;
    key_bit(*autotype++, &r, &b);
    if (r >= 0) autokeys[r] |= (uint8_t)(1u << b);
    auto_phase = 1; auto_wait = 4;
}

/* ------------------------------------------------------------------ */
/* Pantalla                                                             */

static uint32_t expand[256];
static volatile uint32_t *const vram = (volatile uint32_t *)ZXV_VRAM0_BASE;

static void screen_init(void)
{
    for (int v = 0; v < 256; v++) {
        uint32_t w = 0;
        for (int i = 0; i < 8; i++) if (v & (0x80 >> i)) w |= 0xFu << (4 * i);
        expand[v] = w;
    }
    zxv_set_mode(0);
    zxv_set_page(0);
}

static void screen_draw(void)
{
    int flash = (frames & 16) != 0;
    const uint8_t *scr = bank(is128 && (p7ffd & 8) ? 7 : 5);
    for (int y = 0; y < 192; y++) {
        const uint8_t *pix = scr + ((y & 0xC0) << 5) + ((y & 7) << 8) + ((y & 0x38) << 2);
        const uint8_t *att = scr + 0x1800 + (y >> 3) * 32;
        volatile uint32_t *line = vram + y * 32;
        for (int c = 0; c < 32; c++) {
            uint8_t a = att[c];
            uint32_t br = (a & 0x40) ? 8u : 0u;
            uint32_t ink = ((a & 7) | br) * 0x11111111u, paper = (((a >> 3) & 7) | br) * 0x11111111u;
            uint32_t e = expand[pix[c]];
            if ((a & 0x80) && flash) e = ~e;
            line[c] = (e & ink) | (~e & paper);
        }
    }
    REG8(ZXV_V_BORDER) = border;
}

/* Texto con la letra de la ROM del Spectrum (0x3D00), 32x24 */
static void text_at(int col, int row, const char *s, int ink, int paper)
{
    uint32_t i4 = (uint32_t)ink * 0x11111111u, p4 = (uint32_t)paper * 0x11111111u;
    const uint8_t *font = rom48 + 0x3D00;
    for (; *s && col < 32; s++, col++) {
        uint8_t ch = (uint8_t)*s;
        if (ch < 32 || ch > 127) ch = '?';
        const uint8_t *g = font + (ch - 32) * 8;
        for (int r = 0; r < 8; r++) {
            uint32_t e = expand[g[r]];
            vram[(row * 8 + r) * 32 + col] = (e & i4) | (~e & p4);
        }
    }
}

static void text_line(int row, const char *s, int ink, int paper)
{
    char b[33];
    int i = 0;
    while (s[i] && i < 32) { b[i] = s[i]; i++; }
    while (i < 32) b[i++] = ' ';
    b[32] = 0;
    text_at(0, row, b, ink, paper);
}

/* ------------------------------------------------------------------ */
/* Ficheros: .sna y .z80, leídos poco a poco                            */

static int ieq(char a, char b)
{
    if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
    return a == b;
}
static int has_ext(const char *n, const char *e)
{
    int ln = 0, le = 0;
    while (n[ln]) ln++;
    while (e[le]) le++;
    if (ln < le) return 0;
    for (int i = 0; i < le; i++) if (!ieq(n[ln - le + i], e[i])) return 0;
    return 1;
}

/* Lectura con búfer */
static int rf = -1, rpos, rlen;
static uint8_t rbuf[1024];

static int rbyte(void)
{
    if (rpos >= rlen) {
        rlen = zxv_file_read(rf, rbuf, sizeof rbuf);
        rpos = 0;
        if (rlen <= 0) { rlen = 0; return -1; }
    }
    return rbuf[rpos++];
}
static int rbytes(uint8_t *d, int n)
{
    for (int i = 0; i < n; i++) { int c = rbyte(); if (c < 0) return i; d[i] = (uint8_t)c; }
    return n;
}

/* Descomprime de .z80 (ED ED n b = n veces b) hasta tener dlen bytes o
   haber leído slen (slen < 0: hasta el final del fichero). out(o) dice
   dónde va el byte o. Devuelve cuántos ha escrito. */
static int z80_unpack(int slen, uint8_t *(*out)(int), int dlen)
{
    int i = 0, o = 0;
    while (o < dlen && (slen < 0 || i < slen)) {
        int b = rbyte();
        if (b < 0) break;
        i++;
        if (b == 0xED && (slen < 0 || i < slen)) {
            int b2 = rbyte();
            if (b2 < 0) { *out(o++) = 0xED; break; }
            i++;
            if (b2 == 0xED) {
                int n = rbyte(), v = rbyte();
                i += 2;
                if (n < 0 || v < 0) break;
                while (n-- && o < dlen) *out(o++) = (uint8_t)v;
                continue;
            }
            *out(o++) = 0xED;
            if (o < dlen) *out(o++) = (uint8_t)b2;
            continue;
        }
        *out(o++) = (uint8_t)b;
    }
    return o;
}

static uint8_t *z80_dst_bank;
static uint8_t *out_bank(int o) { return z80_dst_bank + o; }
static uint8_t *out_48k(int o) { return bank(o < 0x4000 ? 5 : o < 0x8000 ? 2 : 0) + (o & 0x3FFF); }

static void ay_load(const uint8_t *regs, uint8_t sel)
{
    for (int r = 0; r < 16; r++) ay_reg[r] = regs[r] & ay_mask[r];
    ay_sel = sel;
}

static const char *load_sna(void)
{
    uint8_t h[27], x[4];
    if (rbytes(h, 27) != 27) return "SNA: muy corto";
    /* Los 48 KB primeros: bancos 5, 2 y el que esté en 0xC000 (de
       momento, al 0) */
    uint8_t *b5 = bank(5), *b2 = bank(2), *b0 = bank(0);
    int is_128 = 0;
    set_model(0);                                /* si es de 128K, se cambia luego a mano */
    if (rbytes(b5, 16384) != 16384 || rbytes(b2, 16384) != 16384 || rbytes(b0, 16384) != 16384)
        return "SNA: incompleto";
    if (rbytes(x, 4) == 4) {                     /* 128K: PC, 7FFD, TR-DOS y el resto */
        if (!have128) return "SNA de 128K: falta 128.rom";
        is_128 = 1;
        /* set_model(1) borraría los bancos: el modelo se cambia a mano */
        is128 = 1;
        frame_t = 70908;
        p7ffd = x[2];
        int n = p7ffd & 7;
        if (n != 0) memcpy(bank(n), b0, 16384);
        for (int b = 0; b < 8; b++) {
            if (b == 5 || b == 2 || b == n) continue;
            if (rbytes(bank(b), 16384) != 16384) return "SNA: incompleto";
        }
        map_update();
    }
    z.I = h[0];
    z.L_ = h[1]; z.H_ = h[2]; z.E_ = h[3]; z.D_ = h[4]; z.C_ = h[5]; z.B_ = h[6]; z.F_ = h[7]; z.A_ = h[8];
    z.L = h[9]; z.H = h[10]; z.E = h[11]; z.D = h[12]; z.C = h[13]; z.B = h[14];
    z.IY = (uint16_t)(h[15] | h[16] << 8); z.IX = (uint16_t)(h[17] | h[18] << 8);
    z.IFF1 = z.IFF2 = (h[19] >> 2) & 1;
    z.R = h[20]; z.F = h[21]; z.A = h[22];
    z.SP = (uint16_t)(h[23] | h[24] << 8);
    z.IM = h[25] & 3;
    border = h[26] & 7;
    if (is_128) z.PC = (uint16_t)(x[0] | x[1] << 8);
    else {
        z.PC = (uint16_t)(rd(z.SP) | rd((uint16_t)(z.SP + 1)) << 8);       /* RETN */
        z.SP = (uint16_t)(z.SP + 2);
    }
    return 0;
}

static const char *load_z80(void)
{
    uint8_t h[30 + 2 + 64];
    if (rbytes(h, 30) != 30) return "Z80: muy corto";
    uint8_t f12 = h[12] == 255 ? 1 : h[12];
    uint16_t pc = (uint16_t)(h[6] | h[7] << 8);
    if (pc) {                                    /* versión 1: 48K, un bloque */
        set_model(0);
        if (f12 & 0x20) z80_unpack(-1, out_48k, 49152);
        else {
            if (rbytes(bank(5), 16384) != 16384 || rbytes(bank(2), 16384) != 16384 ||
                rbytes(bank(0), 16384) != 16384) return "Z80: incompleto";
        }
    } else {                                     /* versiones 2 y 3 */
        if (rbytes(h + 30, 2) != 2) return "Z80: cabecera rota";
        int xl = h[30] | h[31] << 8;
        if (xl < 23 || xl > 64 || rbytes(h + 32, xl) != xl) return "Z80: cabecera rota";
        int hw = h[34], m128;
        if (xl == 23) m128 = hw == 3 || hw == 4;
        else m128 = hw == 4 || hw == 5 || hw == 6 || hw == 12;
        if (!m128 && hw > 1 && !(xl != 23 && hw == 3)) return "Z80: ese modelo no";
        if (m128 && !have128) return "Z80 de 128K: falta 128.rom";
        set_model(m128);
        pc = (uint16_t)(h[32] | h[33] << 8);
        if (m128) {
            p7ffd = h[35];
            map_update();
            ay_load(h + 39, h[38]);
        }
        for (;;) {
            uint8_t bh[3];
            if (rbytes(bh, 3) != 3) break;
            int bl = bh[0] | bh[1] << 8, pg = bh[2], dst = -1;
            if (m128) { if (pg >= 3 && pg <= 10) dst = pg - 3; }
            else dst = pg == 4 ? 2 : pg == 5 ? 0 : pg == 8 ? 5 : -1;
            if (bl == 0xFFFF) {                  /* sin comprimir */
                if (dst >= 0) { if (rbytes(bank(dst), 16384) != 16384) return "Z80: bloque roto"; }
                else for (int i = 0; i < 16384; i++) rbyte();
            } else if (dst >= 0) {
                z80_dst_bank = bank(dst);
                z80_unpack(bl, out_bank, 16384);
            } else for (int i = 0; i < bl; i++) rbyte();
        }
    }
    z.A = h[0]; z.F = h[1]; z.C = h[2]; z.B = h[3]; z.L = h[4]; z.H = h[5];
    z.PC = pc;
    z.SP = (uint16_t)(h[8] | h[9] << 8);
    z.I = h[10];
    z.R = (uint8_t)((h[11] & 0x7F) | ((f12 & 1) << 7));
    border = (f12 >> 1) & 7;
    z.E = h[13]; z.D = h[14];
    z.C_ = h[15]; z.B_ = h[16]; z.E_ = h[17]; z.D_ = h[18]; z.L_ = h[19]; z.H_ = h[20];
    z.A_ = h[21]; z.F_ = h[22];
    z.IY = (uint16_t)(h[23] | h[24] << 8); z.IX = (uint16_t)(h[25] | h[26] << 8);
    z.IFF1 = h[27] ? 1 : 0; z.IFF2 = h[28] ? 1 : 0;
    z.IM = h[29] & 3;
    return 0;
}

static const char *open_file(const char *name)
{
    if (has_ext(name, ".tap")) {
        int f = zxv_file_open(name, ZXV_O_READ);
        if (f < 0) return "No se puede abrir";
        if (tap >= 0) zxv_file_close(tap);
        tap = f;
        machine_reset();
        if (is128) autotype = "\n";              /* el menú: Tape Loader */
        else autotype = "J$P$P\n";               /* LOAD "" cuando la ROM esté lista */
        auto_wait = 120; auto_phase = 0;
        return 0;
    }
    rf = zxv_file_open(name, ZXV_O_READ);
    if (rf < 0) return "No se puede abrir";
    rpos = rlen = 0;
    const char *e = has_ext(name, ".sna") ? load_sna() : load_z80();
    zxv_file_close(rf);
    rf = -1;
    if (e) machine_reset();                      /* nada a medias */
    return e;
}

/* ------------------------------------------------------------------ */
/* Selector de ficheros                                                 */

#define MAXF 200
static char names[MAXF][40];
static uint8_t isdir[MAXF];
static int nfiles;

static void scan_dir(void)
{
    zxv_dirent e;
    char cwd[64];
    int d = zxv_dir_open("");
    nfiles = 0;
    if (zxv_dir_current(cwd, sizeof cwd) >= 0 && !(cwd[0] == '/' && cwd[1] == 0)) {
        names[0][0] = '.'; names[0][1] = '.'; names[0][2] = 0; isdir[0] = 1; nfiles = 1;
    }
    if (d < 0) return;
    while (nfiles < MAXF && zxv_dir_read(d, &e) == 1) {
        int dir = (e.attr & ZXV_ATTR_DIR) != 0, l = 0;
        if (!dir && !has_ext(e.name, ".tap") && !has_ext(e.name, ".z80") && !has_ext(e.name, ".sna")) continue;
        while (e.name[l]) l++;
        if (l >= 40) continue;                   /* nombre demasiado largo para la lista */
        memcpy(names[nfiles], e.name, (uint32_t)l + 1);
        isdir[nfiles] = (uint8_t)dir;
        nfiles++;
    }
    zxv_dir_close(d);
}

#define LIST_TOP 3
#define LIST_ROWS 17

/* Devuelve 1 si se ha cargado algo, 0 para volver sin cambios */
static int browser(int can_return)
{
    static int sel, top;
    const char *msg = 0;
    char cwd[64];
    scan_dir();
    if (sel >= nfiles) sel = 0;
    for (;;) {
        if (sel < top) top = sel;
        if (sel >= top + LIST_ROWS) top = sel - LIST_ROWS + 1;
        if (zxv_dir_current(cwd, sizeof cwd) < 0) cwd[0] = 0;
        text_line(0, is128 ? " ZXV-Spectrum 128K" : " ZXV-Spectrum 48K", 7, 1);
        text_line(1, cwd, 1, 7);
        text_line(2, "", 0, 7);
        for (int i = 0; i < LIST_ROWS; i++) {
            int k = top + i;
            char b[34];
            int n = 0;
            if (k < nfiles) {
                b[n++] = ' ';
                for (const char *s = names[k]; *s && n < 31; s++) b[n++] = *s;
                if (isdir[k] && n < 32) b[n++] = '/';
            }
            b[n] = 0;
            if (k == sel) text_line(LIST_TOP + i, b, 7, 0);
            else text_line(LIST_TOP + i, b, isdir[k] ? 1 : 0, 7);
        }
        text_line(20, msg ? msg : "", 2, 7);
        text_line(21, " Enter: abrir   Esc: volver", 0, 5);
        text_line(22, have128 && have48 ? " F2: 48K/128K   F5: reiniciar" : " F5: reiniciar", 0, 5);
        text_line(23, " F10: volver al BASIC de ZX-V", 0, 5);
        REG8(ZXV_V_BORDER) = 7;
        msg = 0;

        int k;
        while ((k = zxv_key_get()) < 0) zxv_wait_vblank();
        if (k == 0xF000 + 0x52 && sel > 0) sel--;                          /* arriba */
        else if (k == 0xF000 + 0x51 && sel + 1 < nfiles) sel++;            /* abajo */
        else if (k == 0xF000 + 0x4B) sel = sel > LIST_ROWS ? sel - LIST_ROWS : 0;
        else if (k == 0xF000 + 0x4E && nfiles) sel = sel + LIST_ROWS < nfiles ? sel + LIST_ROWS : nfiles - 1;
        else if (k == 27 && can_return) return 0;
        else if (k == 0xF000 + 0x3B && have128 && have48) set_model(!is128); /* F2 */
        else if (k == 0xF000 + 0x3E) { machine_reset(); return 1; }       /* F5 */
        else if (k == 0xF000 + 0x43) zxv_exit_to_basic(0);                /* F10 */
        else if (k == 8) { if (zxv_dir_change("..") == 0) { scan_dir(); sel = top = 0; } }
        else if (k == 13 && nfiles) {
            if (isdir[sel]) {
                if (zxv_dir_change(names[sel]) == 0) { scan_dir(); sel = top = 0; }
                else msg = " No se puede entrar";
            } else {
                msg = open_file(names[sel]);
                if (!msg) return 1;
            }
        } else if (k > ' ' && k < 127 && nfiles) {                                   /* salta a la letra */
            for (int i = 1; i <= nfiles; i++) {
                int j = (sel + i) % nfiles;
                if (ieq(names[j][0], (char)k)) { sel = j; break; }
            }
        }
    }
}

/* ------------------------------------------------------------------ */

static uint8_t hits_prev[32];
static int key_hit(int hid)            /* pulsada desde la última vez (KEY_HITS) */
{
    uint8_t now = REG8(ZXV_I_KEY_HITS + (uint32_t)(hid >> 3)), bit = (uint8_t)(1u << (hid & 7));
    int hit = (now ^ hits_prev[hid >> 3]) & bit;
    hits_prev[hid >> 3] = (uint8_t)((hits_prev[hid >> 3] & ~bit) | (now & bit));
    return hit != 0;
}

static int load_rom(const char *name, uint8_t *dst, uint32_t len)
{
    int f = zxv_file_open(name, ZXV_O_READ);
    if (f < 0) return 0;
    int ok = zxv_file_read(f, dst, len) == (int)len;
    zxv_file_close(f);
    return ok;
}

int main(void)
{
    have48 = load_rom("48.rom", rom48_buf, sizeof rom48_buf);
    have128 = load_rom("128.rom", rom128, sizeof rom128);
    if (!have48 && !have128) {
        zxv_print_str("ZXV-Spectrum: falta 48.rom (la ROM del Spectrum 48K)\n"
                      "o 128.rom (la del 128K, 32 KB) en esta carpeta.\n"
                      "No van con el programa.\n");
        return 1;
    }
    rom48 = have48 ? rom48_buf : rom128 + 0x4000;
    snd_init();
    screen_init();
    set_model(have48 ? 0 : 1);
    for (int i = 0; i < 32; i++) hits_prev[i] = REG8(ZXV_I_KEY_HITS + (uint32_t)i);
    while (zxv_key_get() >= 0) {}

    if (!browser(1)) {}                          /* Esc: el BASIC del Spectrum */
    for (int i = 0; i < 32; i++) hits_prev[i] = REG8(ZXV_I_KEY_HITS + (uint32_t)i);

    /* 50 imágenes del Spectrum por segundo con las 60 de ZX-V: 5 de cada 6
       VBLANK. Entre una y otra, la CPU de ZX-V espera parada (WFI). */
    int acc = 0;
    for (;;) {
        zxv_wait_vblank();
        if (key_hit(0x3A)) {                     /* F1: selector */
            while (zxv_key_get() >= 0) {}
            snd_silence();
            browser(1);
            for (int i = 0; i < 32; i++) hits_prev[i] = REG8(ZXV_I_KEY_HITS + (uint32_t)i);
            while (zxv_key_get() >= 0) {}
        }
        if (key_hit(0x3E)) machine_reset();      /* F5 */
        if (key_hit(0x43)) zxv_exit_to_basic(0); /* F10 */
        while (zxv_key_get() >= 0) {}            /* la cola no se usa aquí */

        acc += 50;
        if (acc < 60) continue;
        acc -= 60;
        for (int r = 0; r < 8; r++) keyrows[r] = REG8(ZXV_I_KEYROWS + (uint32_t)r);
        autotype_step();
        run_frame();
        screen_draw();
    }
}
