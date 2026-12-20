/*
 * spectrum.c - Un Spectrum 48K como programa nativo de ZX-V (fase 3).
 *
 * El Z80 es el núcleo de ZXC (z80.c, exacto al ciclo de máquina) con la
 * memoria en línea (build.sh hace z80_fast.c). La ROM del Spectrum no va con
 * el programa: se lee de 48.rom en la carpeta desde la que se arranca.
 *
 * - 50 imágenes por segundo (69.888 T cada una), con time_us de ZX-V.
 * - Pantalla: bitmap y atributos al modo 0 de ZX-V (256x192, 4 bpp), con
 *   el parpadeo (FLASH) y el borde (de un color por imagen).
 * - Teclado: la matriz del Spectrum que ya da ZX-V (KEYROWS); el mando 1
 *   como Kempston (sus 5 bits bajos son los mismos).
 * - Ficheros: .z80 (versiones 1, 2 y 3, solo 48K), .sna (48K) y .tap,
 *   este con una trampa en LD-BYTES de la ROM (carga al instante) y
 *   LOAD "" tecleado solo.
 * - Sonido: el beeper (bit 4 del puerto 0xFE) por un canal de muestras
 *   de ZX-V: 960 muestras por imagen, con los niveles intermedios.
 * - Teclas: F1 el selector de ficheros, F5 reiniciar, F10 volver al BASIC.
 *
 * Aún no: contención de la ULA, AY y 128K (fase 4), TZX.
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
/* La máquina                                                           */

uint8_t zmem[65536];                 /* lo usa z80_fast.c                */
static Z80 z;
static uint8_t border, last_out;
static uint8_t keyrows[8];           /* 0 = pulsada, como el Spectrum    */
static uint8_t autokeys[8];          /* lo que se teclea solo (1 = pulsada) */
static uint32_t frames;
#define FRAME_T 69888

/* ------------------------------------------------------------------ */
/* Sonido: el beeper por un canal de muestras de ZX-V (spec 5.6)        */
/*                                                                      */
/* Cada imagen del Spectrum son 20 ms: 960 muestras de 48 kHz. Durante  */
/* la imagen se apuntan los T-estados en que cambia el bit 4 del puerto */
/* 0xFE; al acabar, cada muestra es la parte de su tiempo (72,8 T) con  */
/* el altavoz arriba, así que los cambios muy rápidos (los efectos que  */
/* juegan con la anchura del pulso) salen como niveles intermedios.     */
/* Las muestras se suben a un anillo de 0,5 s en la memoria de sonido,  */
/* que los canales 8-11 tocan en bucle a 48 kHz desde snd_t0 (us de   */
/* ZX-V): dos a cada lado, para que suene como el beeper de ZX-V.      */
/* La muestra wpos del anillo suena en snd_t0 + wpos / 48 ms: se escribe*/
/* unos 30 ms por delante (la imagen se emula de golpe tras el VBLANK y */
/* las 5 de cada 6 VBLANK la adelantan hasta 13 ms). Si se sale del     */
/* margen (al empezar, tras el selector, si va lento), vuelve a empezar.*/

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

static void snd_beeper(int level)
{
    if (level == snd_now) return;
    snd_now = level;
    if (nchg < SND_MAXCHG) chg[nchg++] = (uint32_t)z.cyc;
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
}

/* Al acabar: las 960 muestras de la imagen, al anillo */
static void snd_frame_end(void)
{
    int8_t *o = snd_buf[snd_bi];
    int lv = snd_lv0, k = 0;
    uint32_t pos = 0;                            /* en quintos de T: 364 por muestra */
    for (uint32_t i = 0; i < SND_FRAME; i++) {
        uint32_t end = (i + 1) * 364u, acc = 0;
        while (k < nchg && chg[k] * 5u < end) {
            uint32_t t = chg[k++] * 5u;
            if (lv) acc += t - pos;
            pos = t; lv ^= 1;
        }
        if (lv) acc += end - pos;
        pos = end;
        o[i] = (int8_t)(acc * SND_AMP / 364u);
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
    snd_on = 0;
    nchg = 0;
    snd_now = snd_lv0 = 0;
}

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
}

static uint8_t mem_read(void *c, uint16_t a) { (void)c; return zmem[a]; }
static void mem_write(void *c, uint16_t a, uint8_t v) { (void)c; if (a >= 0x4000) zmem[a] = v; }

static void machine_reset(void)
{
    Z80Bus bus = { mem_read, mem_write, io_read, io_write, 0, 0, 0, 0, 0, 0 };
    memset(zmem + 0x4000, 0, 0xC000);
    z80f_init(&z, bus);
    z80f_reset(&z);
    border = 7; last_out = 0;
    snd_silence();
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
                    if (load) mem_write(0, (uint16_t)(z.IX + done + i), buf[i]);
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
    z.PC = (uint16_t)(zmem[z.SP] | zmem[(uint16_t)(z.SP + 1)] << 8);      /* RET */
    z.SP = (uint16_t)(z.SP + 2);
}

/* ------------------------------------------------------------------ */
/* Una imagen del Spectrum                                              */

static void run_frame(void)
{
    snd_frame_start();
    z80f_int(&z);
    while (z.cyc < FRAME_T) {
        if (z.PC == 0x0556 && tap >= 0) tap_trap();
        else z80f_step(&z);
    }
    snd_frame_end();
    z.cyc -= FRAME_T;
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
    for (int y = 0; y < 192; y++) {
        const uint8_t *pix = zmem + 0x4000 + ((y & 0xC0) << 5) + ((y & 7) << 8) + ((y & 0x38) << 2);
        const uint8_t *att = zmem + 0x5800 + (y >> 3) * 32;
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
    for (; *s && col < 32; s++, col++) {
        uint8_t ch = (uint8_t)*s;
        if (ch < 32 || ch > 127) ch = '?';
        const uint8_t *g = zmem + 0x3D00 + (ch - 32) * 8;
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
/* Ficheros: .sna y .z80                                                */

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

static uint8_t fbuf[49179 + 16];     /* un fichero entero (el .sna, el .z80) */

static const char *load_sna(int len)
{
    const uint8_t *h = fbuf;
    if (len != 49179) return "SNA: solo 48K";
    machine_reset();
    memcpy(zmem + 0x4000, fbuf + 27, 49152);
    z.I = h[0];
    z.L_ = h[1]; z.H_ = h[2]; z.E_ = h[3]; z.D_ = h[4]; z.C_ = h[5]; z.B_ = h[6]; z.F_ = h[7]; z.A_ = h[8];
    z.L = h[9]; z.H = h[10]; z.E = h[11]; z.D = h[12]; z.C = h[13]; z.B = h[14];
    z.IY = (uint16_t)(h[15] | h[16] << 8); z.IX = (uint16_t)(h[17] | h[18] << 8);
    z.IFF1 = z.IFF2 = (h[19] >> 2) & 1;
    z.R = h[20]; z.F = h[21]; z.A = h[22];
    z.SP = (uint16_t)(h[23] | h[24] << 8);
    z.IM = h[25] & 3;
    border = h[26] & 7;
    z.PC = (uint16_t)(zmem[z.SP] | zmem[(uint16_t)(z.SP + 1)] << 8);       /* RETN */
    z.SP = (uint16_t)(z.SP + 2);
    return 0;
}

/* Descomprime un bloque de .z80 (ED ED n b = n veces b) */
static int z80_unpack(const uint8_t *s, int slen, uint8_t *d, int dlen)
{
    int i = 0, o = 0;
    while (i < slen && o < dlen) {
        if (i + 3 < slen && s[i] == 0xED && s[i + 1] == 0xED) {
            int n = s[i + 2];
            uint8_t b = s[i + 3];
            i += 4;
            while (n-- && o < dlen) d[o++] = b;
        } else d[o++] = s[i++];
    }
    return o;
}

static const char *load_z80(int len)
{
    const uint8_t *h = fbuf;
    if (len < 30) return "Z80: muy corto";
    uint8_t f12 = h[12] == 255 ? 1 : h[12];
    uint16_t pc = (uint16_t)(h[6] | h[7] << 8);
    int pos;
    machine_reset();
    if (pc) {                                    /* versión 1: 48K, un bloque */
        if (f12 & 0x20) {
            int end = len;
            if (len >= 34 && fbuf[len - 4] == 0 && fbuf[len - 3] == 0xED && fbuf[len - 2] == 0xED && fbuf[len - 1] == 0)
                end = len - 4;
            z80_unpack(fbuf + 30, end - 30, zmem + 0x4000, 49152);
        } else {
            if (len < 30 + 49152) return "Z80: incompleto";
            memcpy(zmem + 0x4000, fbuf + 30, 49152);
        }
    } else {                                     /* versiones 2 y 3 */
        int xl = h[30] | h[31] << 8, hw = h[34];
        if (len < 32 + xl) return "Z80: cabecera rota";
        pc = (uint16_t)(h[32] | h[33] << 8);
        if (xl == 23 ? hw > 1 : (hw > 1 && hw != 3)) return "Z80: no es de 48K (fase 4)";
        pos = 32 + xl;
        while (pos + 3 <= len) {
            int bl = fbuf[pos] | fbuf[pos + 1] << 8, pg = fbuf[pos + 2];
            uint16_t dst = pg == 4 ? 0x8000 : pg == 5 ? 0xC000 : pg == 8 ? 0x4000 : 0;
            pos += 3;
            int raw = bl == 0xFFFF;
            if (raw) bl = 16384;
            if (pos + bl > len) return "Z80: bloque roto";
            if (dst) {
                if (raw) memcpy(zmem + dst, fbuf + pos, 16384);
                else z80_unpack(fbuf + pos, bl, zmem + dst, 16384);
            }
            pos += bl;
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
        autotype = "J$P$P\n";                    /* LOAD "" cuando la ROM esté lista */
        auto_wait = 120; auto_phase = 0;
        return 0;
    }
    int f = zxv_file_open(name, ZXV_O_READ);
    if (f < 0) return "No se puede abrir";
    int len = zxv_file_read(f, fbuf, sizeof fbuf);
    zxv_file_close(f);
    if (len <= 0) return "No se puede leer";
    if (has_ext(name, ".sna")) return load_sna(len);
    return load_z80(len);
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
#define LIST_ROWS 18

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
        text_line(0, " ZXV-Spectrum 48K", 7, 1);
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
        text_line(21, msg ? msg : "", 2, 7);
        text_line(22, " Enter: abrir   Esc: volver", 0, 5);
        text_line(23, " F5: reiniciar  F10: al BASIC", 0, 5);
        REG8(ZXV_V_BORDER) = 7;
        msg = 0;

        int k;
        while ((k = zxv_key_get()) < 0) zxv_wait_vblank();
        if (k == 0xF000 + 0x52 && sel > 0) sel--;                          /* arriba */
        else if (k == 0xF000 + 0x51 && sel + 1 < nfiles) sel++;            /* abajo */
        else if (k == 0xF000 + 0x4B) sel = sel > LIST_ROWS ? sel - LIST_ROWS : 0;
        else if (k == 0xF000 + 0x4E && nfiles) sel = sel + LIST_ROWS < nfiles ? sel + LIST_ROWS : nfiles - 1;
        else if (k == 27 && can_return) return 0;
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

int main(void)
{
    int f = zxv_file_open("48.rom", ZXV_O_READ);
    if (f < 0 || zxv_file_read(f, zmem, 16384) != 16384) {
        zxv_print_str("ZXV-Spectrum: falta 48.rom (la ROM del Spectrum 48K)\n"
                      "en esta carpeta. No va con el programa.\n");
        return 1;
    }
    zxv_file_close(f);
    snd_init();
    screen_init();
    machine_reset();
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
