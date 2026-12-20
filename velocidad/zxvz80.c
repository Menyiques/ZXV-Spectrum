/*
 * zxvz80.c - Prueba de velocidad: ¿cabe un Spectrum 48K en ZX-V?
 *
 * Programa nativo de ZX-V con el núcleo Z80 de ZXC (z80.c, exacto al ciclo
 * de máquina). Arranca la ROM del 48K (SD:48.rom: no va con el programa),
 * teclea un programa BASIC y mide cuántos ciclos de ZX-V (mcycle) cuesta
 * cada ciclo de reloj (T) del Z80. Un Spectrum hace 3.500.000 T/s; ZX-V
 * tiene 144.000.000 ciclos/s, así que hacen falta menos de 41 ciclos por T.
 *
 * Dos variantes del mismo núcleo:
 *   A: el bus por punteros a funciones (z80.c tal cual, como en ZXC)
 *   B: memoria directa en línea (z80_fast.c, sacado de z80.c con sed)
 * Además, cuánto cuesta pasar la pantalla del Spectrum (bitmap + atributos)
 * al modo 0 de ZX-V, que se ve en la pantalla al final de cada prueba.
 *
 * Sin contención de la ULA ni sonido: solo la CPU y la pantalla.
 */
#include <stdint.h>
#include "zxv.h"
#include "zxv_api.h"
#include "z80.h"

void z80f_init(Z80 *z, Z80Bus bus);
void z80f_reset(Z80 *z);
int  z80f_step(Z80 *z);
int  z80f_int(Z80 *z);

static inline uint32_t rd_mcycle(void) { uint32_t v; __asm__ volatile("csrr %0, mcycle" : "=r"(v)); return v; }

void *memset(void *d, int c, uint32_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, uint32_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }

/* ---------------------------------------------------------------- */
/* Texto                                                              */
static char out[2048];
static unsigned outn, shown;
static void put(const char *s) { while (*s && outn < sizeof out - 1) out[outn++] = *s++; out[outn] = 0; }
static void putu(uint32_t v, int w)
{
    char b[12], *s = b + 11; int n;
    *s = 0;
    do { *--s = (char)('0' + v % 10u); v /= 10u; } while (v);
    n = (int)(b + 11 - s);
    while (n++ < w) put(" ");
    put(s);
}
static void putfix(uint32_t v, int dec, int w)     /* v / 10^dec */
{
    uint32_t p = 1; char b[8]; int i;
    for (i = 0; i < dec; i++) p *= 10u;
    putu(v / p, w - dec - 1);
    put(",");
    for (i = dec - 1, v %= p; i >= 0; i--) { b[i] = (char)('0' + v % 10u); v /= 10u; }
    b[dec] = 0;
    put(b);
}
static void puthex(uint32_t v) { char b[9]; for (int i = 7; i >= 0; i--) { b[i] = "0123456789ABCDEF"[v & 15]; v >>= 4; } b[8] = 0; put(b); }
static void flush(void) { zxv_print_str(out + shown); shown = outn; }

/* ---------------------------------------------------------------- */
/* La máquina                                                         */
uint8_t zmem[65536];
static uint8_t border, keyrow[8];               /* filas del teclado, 1 = pulsada */

static uint8_t rd(void *c, uint16_t a) { (void)c; return zmem[a]; }
static void wr(void *c, uint16_t a, uint8_t v) { (void)c; if (a >= 0x4000) zmem[a] = v; }
static uint8_t in_(void *c, uint16_t p)
{
    (void)c;
    if (p & 1) return 0xFF;
    uint8_t v = 0x1F;
    for (int r = 0; r < 8; r++)
        if (!(p & (0x100u << r))) v &= (uint8_t)~keyrow[r];
    return v | 0xE0;
}
static void out_(void *c, uint16_t p, uint8_t v) { (void)c; if (!(p & 1)) border = v & 7; }

static Z80 z;
static int fast;                                 /* variante B */
#define FRAME_T 69888

static void frame(void)
{
    if (fast) {
        z80f_int(&z);
        while (z.cyc < FRAME_T) z80f_step(&z);
    } else {
        z80_int(&z);
        while (z.cyc < FRAME_T) z80_step(&z);
    }
    z.cyc -= FRAME_T;
}

/* ---------------------------------------------------------------- */
/* Teclado: cada tecla, fila y bit; SYM = symbol shift                */
#define K(r, b) (uint8_t)((r) << 3 | (b))
#define SYM 0x80
static uint8_t keycode(char ch)
{
    static const char *rows[8] = { "^ZXCV", "ASDFG", "QWERT", "12345", "09876", "POIUY", "\nLKJH", " $MNB" };
    for (int r = 0; r < 8; r++)
        for (int b = 0; b < 5; b++)
            if (rows[r][b] == ch) return K(r, b);
    return 0xFF;
}
/* Lo que se teclea, en el modo K/L de la ROM: palabras clave con una tecla.
 * 10 FOR I=1 TO 700: PRINT "Z";: NEXT I: CLS : GOTO 10
 * RUN                                                                  */
static const char *const typing[] = {
    "1", "0", "F", "I", "$L", "1", "$F", "7", "0", "0", "$Z",
    "P", "$P", "Z", "$P", "$O", "$Z", "N", "I", "$Z", "V", "$Z", "G", "1", "0", "\n",
    "R", "\n", 0
};
static void press(const char *k)
{
    for (int r = 0; r < 8; r++) keyrow[r] = 0;
    if (!k) return;
    if (k[0] == '$') { keyrow[7] |= 2; k++; }    /* symbol shift: fila 7, bit 1 */
    uint8_t c = keycode(k[0]);
    if (c != 0xFF) keyrow[c >> 3] |= (uint8_t)(1u << (c & 7));
}

/* ---------------------------------------------------------------- */
/* Pantalla del Spectrum -> modo 0 de ZX-V                            */
static uint32_t expand[256];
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
static int flash_on;
static void screen_draw(void)
{
    volatile uint32_t *vram = (volatile uint32_t *)ZXV_VRAM0_BASE;
    for (int y = 0; y < 192; y++) {
        const uint8_t *pix = zmem + 0x4000 + ((y & 0xC0) << 5) + ((y & 7) << 8) + ((y & 0x38) << 2);
        const uint8_t *att = zmem + 0x5800 + (y >> 3) * 32;
        volatile uint32_t *line = vram + y * 32;
        for (int c = 0; c < 32; c++) {
            uint8_t a = att[c];
            uint32_t br = (a & 0x40) ? 8u : 0u;
            uint32_t ink = ((a & 7) | br) * 0x11111111u, paper = (((a >> 3) & 7) | br) * 0x11111111u;
            uint32_t e = expand[pix[c]];
            if ((a & 0x80) && flash_on) e = ~e;
            line[c] = (e & ink) | (~e & paper);
        }
    }
    *(volatile uint8_t *)ZXV_V_BORDER = border;
}

static uint32_t screen_sum(void)
{
    uint32_t s = 0;
    for (int i = 0x4000; i < 0x5B00; i++) s = s * 31u + zmem[i];
    return s;
}

/* ---------------------------------------------------------------- */
static int load_rom(void)
{
    int f = zxv_file_open("48.rom", ZXV_O_READ);
    if (f < 0) return 0;
    int n = zxv_file_read(f, zmem, 16384);
    zxv_file_close(f);
    return n == 16384;
}

/* Un ensayo: reinicia, arranca (150 imágenes), teclea y mide 'frames'
 * imágenes del programa en marcha; también el arranque. */
static void run(int variant)
{
    Z80Bus bus = { rd, wr, in_, out_, 0, 0, 0, 0, 0, 0 };
    uint32_t c0, cboot, cprog, cscr = 0;
    int i, k;

    fast = variant;
    for (i = 0x4000; i < 0x10000; i++) zmem[i] = 0;
    if (fast) { z80f_init(&z, bus); z80f_reset(&z); } else { z80_init(&z, bus); z80_reset(&z); }
    press(0);

    c0 = rd_mcycle();
    for (i = 0; i < 150; i++) frame();          /* 3 s: la ROM se prepara y espera */
    cboot = rd_mcycle() - c0;

    for (k = 0; typing[k]; k++) {               /* teclear (no se mide) */
        press(typing[k]);                       /* la ROM quiere la tecla */
        for (i = 0; i < 4; i++) frame();        /* suelta unas imágenes   */
        press(0);
        for (i = 0; i < 10; i++) frame();
    }

    c0 = rd_mcycle();
    for (i = 0; i < 250; i++) frame();          /* 5 s del programa */
    cprog = rd_mcycle() - c0;

    for (i = 0; i < 10; i++) {                  /* la pantalla entera, 10 veces */
        uint32_t t = rd_mcycle();
        flash_on = i & 1;
        screen_draw();
        cscr += rd_mcycle() - t;
    }
    flash_on = 0;
    screen_draw();

    /* ciclos de ZX-V por T del Z80 (x100) y % de ZX-V para 3,5 MHz */
    uint32_t tb = 150u * FRAME_T, tp = 250u * FRAME_T;
    put(variant ? "B directo" : "A punteros");
    put("\n arranque ");  putfix((uint32_t)((uint64_t)cboot * 100u / tb), 2, 6);
    put(" c/T "); putu((uint32_t)((uint64_t)cboot * 100u / tb * 35u / 144u / 10u), 3); put(" %");
    put("\n BASIC    ");  putfix((uint32_t)((uint64_t)cprog * 100u / tp), 2, 6);
    put(" c/T "); putu((uint32_t)((uint64_t)cprog * 100u / tp * 35u / 144u / 10u), 3); put(" %");
    put("\n pantalla "); putu(cscr / 10u, 7); put(" c, a 50/s "); putfix(cscr / 10u * 50u / 14400u, 2, 5); put(" %");
    put("\n suma pantalla "); puthex(screen_sum()); put("\n");
}

int main(void)
{
    put("ZXV-Z80: Spectrum 48K en ZX-V (prueba)\n");
    put("c/T = ciclos de ZX-V por ciclo del Z80; limite 41\n\n");
    flush();
    if (!load_rom()) { put("Falta SD:48.rom (la ROM del Spectrum)\n"); flush(); return 0; }
    screen_init();
    run(0);
    run(1);

    int f = zxv_file_open("zxvz80.txt", ZXV_O_WRITE | ZXV_O_CREATE | ZXV_O_TRUNC);
    if (f >= 0) { zxv_file_write(f, out, outn); zxv_file_close(f); }
    for (;;) zxv_wait_vblank();
}
