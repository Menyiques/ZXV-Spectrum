/*
 * spectrum.c - Un Spectrum 48K y 128K como programa nativo de ZX-V (fase 5).
 *
 * El Z80 es el núcleo de ZXC (z80.c, exacto al ciclo de máquina) con la
 * memoria en línea (build.sh hace z80_fast.c), paginada de 16 en 16 KB y
 * con la contención de la ULA (ula.h). Las ROM del Spectrum no van con el
 * programa: se leen de 48.rom y 128.rom (32 KB: la del editor y la del
 * BASIC de 48K) en la carpeta desde la que se arranca; basta con una.
 *
 * - 50 imágenes por segundo (69.888 T cada una en el 48K, 70.908 en el
 *   128K), con time_us de ZX-V.
 * - 128K: los 8 bancos de RAM (en la VRAM oculta de ZX-V), el puerto 0x7FFD
 *   (banco en 0xC000, ROM, pantalla sombra del banco 7 y bloqueo) y el AY.
 * - Contención de la ULA en memoria (también en los ciclos internos) y en
 *   E/S, y el bus flotante en los puertos que nadie contesta.
 * - Pantalla: cada línea se dibuja cuando el haz llega a ella (multicolor),
 *   en la página oculta de ZX-V (doble búfer), y el borde va línea a línea
 *   por la tabla por línea de ZX-V (las rayas de carga).
 * - Teclado: la matriz del Spectrum que ya da ZX-V (KEYROWS); el mando 1
 *   como Kempston (sus 5 bits bajos son los mismos).
 * - Ficheros: .z80 (versiones 1, 2 y 3, de 48K y 128K), .sna (48K y 128K),
 *   .tap y .tzx. La cinta suena por EAR pulso a pulso (bloques 0x10-0x15,
 *   0x18 en RLE, 0x19, pausas, saltos, bucles, llamadas...), y los bloques
 *   normales se cargan al instante con una trampa en LD-BYTES de la ROM.
 *   Mientras un cargador propio lee la cinta, la emulación va todo lo
 *   deprisa que puede, sin sonido. LOAD "" se teclea solo (en el 128K,
 *   Enter en el menú: Tape Loader).
 * - Sonido: el beeper (bit 4 del puerto 0xFE) por canales de muestras de
 *   ZX-V, 960 muestras por imagen con los niveles intermedios; el AY, por
 *   el AY de ZX-V con la hora de cada escritura.
 * - Teclas: F1 el selector de ficheros, F5 reiniciar, F10 volver al BASIC;
 *   en el selector, F2 cambia entre 48K y 128K.
 */
#include <stdint.h>
#include "zxv.h"
#include "zxv_api.h"
#include "z80.h"
#include "ula.h"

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
uint8_t zcont[4];
uint32_t ula_start = 14335, ula_line = 224, ula_len = 192 * 224, ula_recip = 74899;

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
static uint8_t kbtab[256];           /* lo que da el teclado según el byte alto del puerto */
static uint32_t frames;

/* El banco b visto desde 'base': zmap[p][a] con a de base a base + 16 K */
static uint8_t *shifted(uint8_t *b, uint32_t base) { return (uint8_t *)((uintptr_t)b - base); }

static void map_update(void)
{
    zmap[0] = is128 ? rom128 + ((p7ffd & 0x10) ? 0x4000 : 0) : rom48;
    zmap[1] = shifted(bank(5), 0x4000);
    zmap[2] = shifted(bank(2), 0x8000);
    zmap[3] = shifted(bank(is128 ? p7ffd & 7 : 0), 0xC000);
    zcont[0] = zcont[2] = 0;
    zcont[1] = 1;
    zcont[3] = is128 && (p7ffd & 1);              /* bancos 1, 3, 5 y 7 */
}

/* Los tiempos de la ULA de cada modelo */
static void ula_setup(void)
{
    ula_line = is128 ? 228 : 224;
    ula_start = is128 ? 14361 : 14335;
    ula_len = 192 * ula_line;
    ula_recip = (1u << 24) / ula_line + 1;
}

/* Ciclos internos con la dirección a en el bus (el núcleo avisa) */
static void mem_idle(void *c, uint16_t a, int n);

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
/* snd_lead muestras por delante. Cada imagen deja sus muestras en una  */
/* copia del anillo en la RAM (snd_local), y lo que falte por subir se  */
/* sube de una vez cuando la subida anterior ya ha acabado: nunca se    */
/* espera. Una subida tarda en la placa entre 3 y 50 ms según el        */
/* firmware (con el de la 1.1.0, 50 ms aunque sea pequeña), así que al  */
/* arrancar se mide y el adelanto es el doble más 10 ms (la imagen se   */
/* emula de golpe tras el VBLANK, y las 5 de cada 6 VBLANK la adelantan */
/* hasta 13 ms). Si se sale del margen (al empezar, tras el selector,   */
/* si va lento), vuelve a empezar.                                      */
/*                                                                      */
/* El AY (128K) va al primer AY de ZX-V, que es el mismo (1,7734 MHz),  */
/* por la cola con marca de tiempo: cada escritura a la hora de su      */
/* T-estado en la misma escala que el anillo.                           */

#define SND_CH     8                             /* los canales 8-11 */
#define SND_VOL    54                            /* 4 x 54: el volumen del beeper de ZX-V */
#define SND_SLOT   255                           /* su entrada en la tabla */
#define SND_RING   24000u                        /* 0,5 s: 25 imágenes */
#define SND_FRAME  960u                          /* muestras por imagen */
#define SND_LEAD_MIN 1440u                       /* 30 ms por delante, como poco */
#define SND_AMP    127                           /* el altavoz arriba */
#define SND_MAXCHG 8192

static uint32_t chg[SND_MAXCHG];                 /* T-estados de los cambios */
static int nchg, snd_now, snd_lv0;               /* nivel ahora y al empezar la imagen */
static int8_t snd_local[SND_RING] __attribute__((aligned(4)));   /* el anillo, aquí */
static int snd_on;
static uint32_t snd_t0, snd_wpos, snd_upos;      /* escrito; subido o subiéndose */
static uint32_t snd_lead = SND_LEAD_MIN;          /* muestras por delante (snd_init) */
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

/* Lo escrito y aún no subido, de una vez (hasta el final del anillo), si
   la subida anterior ya ha acabado; si no, a la próxima */
static void snd_flush(void)
{
    if (!snd_on || snd_upos >= snd_wpos || REG8(ZXV_S_SMP_UPLOAD) == 1) return;
    uint32_t from = snd_upos % SND_RING, n = snd_wpos - snd_upos;
    if (n > SND_RING - from) n = SND_RING - from;
    snd_upload(from, snd_local + from, n);
    snd_upos += n;
}

static void snd_init(void)
{
    static uint32_t e[3] = { 0 | (uint32_t)ZXV_SMP_PCM8 << 24, SND_RING, 0 };   /* en bucle */
    zxv_wait_vblank();                           /* lo que tarda una subida, como mucho */
    uint32_t t = zxv_time_us();
    snd_upload(ZXV_SMP_TABLE + SND_SLOT * ZXV_SMP_SLOT_SIZE, e, sizeof e);
    while (REG8(ZXV_S_SMP_UPLOAD) == 1) {}
    t = zxv_time_us() - t;
    snd_lead = (2u * t + 10000u) * 6u / 125u;
    if (snd_lead < SND_LEAD_MIN) snd_lead = SND_LEAD_MIN;
    if (snd_lead > SND_RING / 4) snd_lead = SND_RING / 4;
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
        if (d >= (int32_t)(snd_lead / 2) && d <= (int32_t)(SND_RING - 3 * SND_FRAME) &&
            snd_wpos - snd_upos <= SND_RING / 2) { snd_flush(); return; }
        snd_reg(now, ZXV_SMP_CTRL, ZXV_SMP_STOP | ZXV_SMP_NOINTERP);
    }
    snd_on = 1;
    snd_wpos = snd_upos = 0;
    snd_t0 = now + snd_lead * 125u / 6u;         /* la muestra 0 suena aquí */
    snd_reg(snd_t0 - ZXV_BEEP_LATENCY_US, ZXV_SMP_CTRL, ZXV_SMP_KEY | ZXV_SMP_NOINTERP);
    if (is128)                                   /* el AY, como lo dejó el Spectrum */
        for (int r = 0; r < 14; r++) zxv_ay_event(snd_t0 - ZXV_BEEP_LATENCY_US, r, ay_reg[r]);
}

/* Al acabar: las 960 muestras de la imagen, al anillo. En unidades de  */
/* T / 960, la muestra i va de i * frame_t a (i + 1) * frame_t.         */
static void snd_frame_end(void)
{
    int8_t *o = snd_local + snd_wpos % SND_RING;   /* 25 imágenes justas: no da la vuelta */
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
        snd_wpos += SND_FRAME;
        if (snd_wpos >= 2 * SND_RING && snd_upos >= SND_RING) {
            snd_wpos -= SND_RING; snd_upos -= SND_RING; snd_t0 += 500000u;
        }
        snd_flush();
    }
}

/* Silencio ya (al reiniciar, al ir al selector, al salir). En la cola   */
/* quedan escrituras del AY con hora futura (hasta snd_lead) que volverían*/
/* a subir el volumen: se calla también justo detrás de la última.       */
static void snd_silence(void)
{
    if (snd_on) {
        uint32_t t = snd_time(0) + 1000u;
        snd_reg(zxv_time_us(), ZXV_SMP_CTRL, ZXV_SMP_STOP | ZXV_SMP_NOINTERP);
        for (int r = 8; r <= 10; r++) zxv_ay_event(t, r, 0);
    }
    ay_mute();
    snd_on = 0;
    nchg = 0;
    snd_now = snd_lv0 = 0;
}

/* ------------------------------------------------------------------ */
/* Entrada y salida                                                     */

/* Contención de E/S, al empezar el ciclo (el núcleo suma luego 4 T):
   byte alto en memoria contendida o no, y bit 0 (la ULA, o no). */
static void io_contend(uint16_t p)
{
    int t = z.cyc, hc = zcont[p >> 14];
    if (p & 1) {
        if (!hc) return;                          /* N:4 */
        for (int i = 0; i < 4; i++) t += ula_delay(t) + 1;   /* C:1 x 4 */
    } else {
        if (hc) t += ula_delay(t);                /* C:1, o N:1 */
        t += 1;
        t += ula_delay(t) + 3;                    /* C:3 */
    }
    z.cyc = t - 4;
}

static void mem_idle(void *c, uint16_t a, int n)
{
    (void)c;
    if (!zcont[a >> 14]) { z.cyc += n; return; }
    while (n--) z.cyc += ula_delay(z.cyc) + 1;
}

/* El bus flotante: lo que la ULA esté leyendo de la pantalla en el T t */
static uint8_t floating_bus(int t)
{
    uint32_t d = (uint32_t)(t - (int)ula_start);
    if (d >= ula_len) return 0xFF;
    uint32_t y = (d * ula_recip) >> 24, pos = d - y * ula_line;
    if (pos >= 128) return 0xFF;
    const uint8_t *scr = bank(is128 && (p7ffd & 8) ? 7 : 5);
    uint32_t col = (pos >> 3) * 2;
    switch (pos & 7) {
    case 5: col++; /* sigue */
    case 3: return scr[((y & 0xC0) << 5) + ((y & 7) << 8) + ((y & 0x38) << 2) + col];
    case 6: col++; /* sigue */
    case 4: return scr[0x1800 + (y >> 3) * 32 + col];
    default: return 0xFF;
    }
}

static int tape_ear(void);
static int tape_f;                       /* (definida con la cinta) */
static void tape_rewind(void);

static uint8_t io_read(void *c, uint16_t p)
{
    (void)c;
    io_contend(p);
    if (!(p & 1)) {                              /* la ULA: teclado y EAR */
        uint8_t v = kbtab[p >> 8];
        int ear = tape_ear();                    /* la cinta, o -1 */
        /* sin cinta (issue 3), EAR sigue a lo último escrito en el bit 4 */
        if (ear < 0) ear = (last_out & 0x10) != 0;
        return (uint8_t)(v | 0xA0 | (ear ? 0x40 : 0));
    }
    if (is128 && (p & 0xC002) == 0xC000)         /* AY: el registro elegido */
        return ay_sel < 16 ? ay_reg[ay_sel] : 0xFF;
    if (!(p & 0xE0)) {                           /* Kempston (puerto 0x1F) */
        uint16_t j = REG16(ZXV_I_JOY0);
        return (j & 0x8000u) ? (uint8_t)(j & 0x1F) : 0;
    }
    return floating_bus(z.cyc + 3);
}

static void io_write(void *c, uint16_t p, uint8_t v)
{
    (void)c;
    io_contend(p);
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
    Z80Bus bus = { mem_read, mem_write, io_read, io_write, 0, 0, 0, 0, 0, mem_idle };
    for (int b = 0; b < 8; b++) memset(bank(b), 0, 16384);
    p7ffd = 0;
    frame_t = is128 ? 70908 : 69888;
    ula_setup();
    map_update();
    z80f_init(&z, bus);
    z80f_reset(&z);
    border = 7; last_out = 0;
    memset(ay_reg, 0, sizeof ay_reg); ay_sel = 0;
    snd_silence();
    if (tape_f >= 0) tape_rewind();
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
/* La cinta: .tap y .tzx                                                */
/*                                                                      */
/* Al meterla se apunta dónde empieza cada bloque. Un generador de     */
/* pulsos la recorre (tape_seg: el nivel y cuántos T dura) y EAR lo lee */
/* a la hora de cada IN (tape_now). La cinta anda cuando un cargador    */
/* lee EAR a menudo (más de EAR_BUSY veces en una imagen) y se para tras*/
/* un segundo sin hacerlo, o en un bloque de parada. Cuando la ROM llama*/
/* a LD-BYTES con un bloque normal (TAP, o 0x10 del TZX) por delante,   */
/* se carga de golpe sin pulsos (tape_trap).                            */

#define MAXBLK   8192
#define EAR_BUSY 300
#define TMS      3500                            /* T por milisegundo */
#define GDB_NP   8                               /* pulsos por símbolo, como mucho */

static int tape_f = -1, tape_tzx, nblk, cur_blk;
static uint32_t blk_off[MAXBLK];
static uint8_t tbuf[512];
static int tb_pos, tb_len;
static uint32_t tb_start, tb_next;              /* dónde empieza el búfer y lo siguiente */
static int tape_play, tape_eot, tape_idle, ear_reads;
static uint32_t tape_base, seg_end;              /* T absolutos (con vuelta) */
static int gl;                                   /* el nivel de la cinta */

static void tseek(uint32_t off)
{
    zxv_file_seek(tape_f, (int32_t)off, ZXV_SEEK_SET);
    tb_pos = tb_len = 0; tb_start = tb_next = off;
}
static int tget(void)
{
    if (tb_pos >= tb_len) {
        tb_start = tb_next;
        tb_len = zxv_file_read(tape_f, tbuf, sizeof tbuf);
        tb_pos = 0;
        if (tb_len <= 0) { tb_len = 0; return 0; }
        tb_next += (uint32_t)tb_len;
    }
    return tbuf[tb_pos++];
}
static uint32_t tpos(void) { return tb_start + (uint32_t)tb_pos; }
static uint32_t tget16(void) { uint32_t a = (uint32_t)tget(); return a | (uint32_t)tget() << 8; }
static uint32_t tget24(void) { uint32_t a = tget16(); return a | (uint32_t)tget() << 16; }
static uint32_t tget32(void) { uint32_t a = tget16(); return a | tget16() << 16; }
static int tat(uint32_t off) { tseek(off); return tget(); }

/* Lo que ocupa el bloque TZX de tipo id que empieza en off (sin el id) */
static uint32_t tzx_len(int id, uint32_t off)
{
    tseek(off + 1);
    switch (id) {
    case 0x10: tget16(); return 4 + tget16();
    case 0x11: tseek(off + 1 + 0x0F); return 0x12 + tget24();
    case 0x12: return 4;
    case 0x13: return 1 + 2 * (uint32_t)tget();
    case 0x14: tseek(off + 1 + 7); return 0x0A + tget24();
    case 0x15: tseek(off + 1 + 5); return 8 + tget24();
    case 0x20: case 0x23: case 0x24: return 2;
    case 0x21: case 0x30: return 1 + (uint32_t)tget();
    case 0x22: case 0x25: case 0x27: return 0;
    case 0x26: return 2 + 2 * tget16();
    case 0x28: case 0x32: return 2 + tget16();
    case 0x31: tget(); return 2 + (uint32_t)tget();
    case 0x33: return 1 + 3 * (uint32_t)tget();
    case 0x35: tseek(off + 1 + 0x10); return 0x14 + tget32();
    case 0x5A: return 9;
    default: return 4 + tget32();                /* 0x18, 0x19, 0x2A, 0x2B y los demás */
    }
}

/* El generador */
enum { G_START, G_PILOT, G_SYNC1, G_SYNC2, G_DATA, G_TONE, G_PULSES, G_DIRECT,
       G_CSW, G_GDB_P, G_GDB_D, G_ENDBLK, G_PAUSE, G_PAUSE2, G_NEXT, G_STOP, G_END };
static struct {
    int st;
    uint32_t pilot, npilot, sync1, sync2, zero, one, pause, left, last, len, tps;
    int bits, half;
    uint8_t byte;
    uint32_t csw_rate, csw_n;
    /* 0x19 */
    uint32_t totp, totd, rep;
    int npp, asp, npd, asd, nb, sym_i, sym_np;
    const uint16_t *sym_p;
    uint8_t sym_f;
} g;
static uint8_t gp_f[256], gd_f[256];
static uint16_t gp_p[256][GDB_NP], gd_p[256][GDB_NP];
static int loop_start, loop_n, call_ret = -1, call_n, call_i;
static uint32_t call_off;

static void std_block(uint32_t len, int flag)
{
    g.pilot = 2168; g.npilot = flag < 128 ? 8063 : 3223;
    g.sync1 = 667; g.sync2 = 735; g.zero = 855; g.one = 1710;
    g.left = len; g.last = 8; g.bits = 0; g.half = 0;
    g.st = len ? G_PILOT : G_ENDBLK;
}

static void gdb_defs(uint8_t *f, uint16_t (*p)[GDB_NP], int n, int np)
{
    for (int i = 0; i < n; i++) {
        f[i] = (uint8_t)tget();
        for (int k = 0; k < np; k++) p[i][k] = (uint16_t)tget16();
        for (int k = np; k < GDB_NP; k++) p[i][k] = 0;
    }
}

/* Prepara el bloque cur_blk (los que no suenan se hacen aquí mismo) */
static void blk_start(void)
{
    for (;;) {
        if (cur_blk < 0) cur_blk = 0;
        if (cur_blk >= nblk) { g.st = G_END; return; }
        uint32_t off = blk_off[cur_blk];
        if (!tape_tzx) {                         /* TAP: longitud y datos */
            tseek(off);
            uint32_t len = tget16();
            int flag = tget();
            tseek(off + 2);
            std_block(len, flag);
            g.pause = 1000;
            return;
        }
        int id = tat(off);
        switch (id) {
        case 0x10: {
            g.pause = tget16();
            uint32_t len = tget16();
            int flag = tget();
            tseek(off + 5);
            std_block(len, flag);
            return;
        }
        case 0x11:
            g.pilot = tget16(); g.sync1 = tget16(); g.sync2 = tget16();
            g.zero = tget16(); g.one = tget16(); g.npilot = tget16();
            g.last = (uint32_t)tget(); g.pause = tget16(); g.left = tget24();
            g.bits = 0; g.half = 0;
            g.st = g.left ? G_PILOT : G_ENDBLK;
            return;
        case 0x12: g.pilot = tget16(); g.npilot = tget16(); g.pause = 0; g.st = G_TONE; return;
        case 0x13: g.npilot = (uint32_t)tget(); g.pause = 0; g.st = G_PULSES; return;
        case 0x14:
            g.zero = tget16(); g.one = tget16(); g.last = (uint32_t)tget();
            g.pause = tget16(); g.left = tget24(); g.bits = 0; g.half = 0;
            g.st = g.left ? G_DATA : G_ENDBLK;
            return;
        case 0x15:
            g.tps = tget16(); g.pause = tget16(); g.last = (uint32_t)tget(); g.left = tget24();
            g.bits = 0;
            g.st = g.left && g.tps ? G_DIRECT : G_ENDBLK;
            return;
        case 0x18: {
            uint32_t len = tget32();
            g.pause = tget16(); g.csw_rate = tget24();
            int comp = tget();
            g.csw_n = tget32();
            if (comp == 1 && g.csw_rate && len >= 10) { g.left = len - 10; g.st = G_CSW; return; }
            g.st = g.pause ? G_PAUSE : G_NEXT;   /* Z-RLE: no */
            return;
        }
        case 0x19: {
            tget32();
            g.pause = tget16();
            g.totp = tget32(); g.npp = tget(); g.asp = tget(); if (!g.asp) g.asp = 256;
            g.totd = tget32(); g.npd = tget(); g.asd = tget(); if (!g.asd) g.asd = 256;
            if (g.npp > GDB_NP || g.npd > GDB_NP) { cur_blk++; continue; }
            if (g.totp) gdb_defs(gp_f, gp_p, g.asp, g.npp);
            g.nb = 1;
            while ((1 << g.nb) < g.asd) g.nb++;
            g.rep = 0; g.sym_np = 0; g.sym_i = 0;
            g.st = g.totp ? G_GDB_P : G_GDB_D;
            if (!g.totp && g.totd) gdb_defs(gd_f, gd_p, g.asd, g.npd);
            g.bits = 0;
            return;
        }
        case 0x20:
            g.pause = tget16();
            g.st = g.pause ? G_PAUSE : G_STOP;
            return;
        case 0x23: cur_blk += (int16_t)tget16(); continue;
        case 0x24: loop_n = (int)tget16(); cur_blk++; loop_start = cur_blk; continue;
        case 0x25: if (--loop_n > 0) cur_blk = loop_start; else cur_blk++; continue;
        case 0x26:
            call_n = (int)tget16(); call_i = 0; call_off = off + 3; call_ret = cur_blk + 1;
            if (!call_n) { cur_blk++; continue; }
            tseek(call_off); cur_blk += (int16_t)tget16();
            continue;
        case 0x27:
            if (call_ret < 0) { cur_blk++; continue; }
            if (++call_i < call_n) {
                int base = call_ret - 1;
                tseek(call_off + 2 * (uint32_t)call_i);
                cur_blk = base + (int16_t)tget16();
            } else { cur_blk = call_ret; call_ret = -1; }
            continue;
        case 0x2A:
            cur_blk++;
            if (!is128) { g.st = G_STOP; cur_blk--; return; }
            continue;
        case 0x2B: tget32(); gl = tget() ? 1 : 0; cur_blk++; continue;
        default: cur_blk++; continue;            /* texto, información... */
        }
    }
}

/* Un símbolo del bloque 0x19: su primer pulso según sus banderas */
static uint32_t gdb_pulse(void)
{
    uint32_t d = g.sym_p[g.sym_i];
    if (g.sym_i == 0) {
        switch (g.sym_f & 3) {
        case 0: gl ^= 1; break;
        case 1: break;
        case 2: gl = 0; break;
        case 3: gl = 1; break;
        }
    } else gl ^= 1;
    g.sym_i++;
    if (g.sym_i >= g.sym_np || !g.sym_p[g.sym_i]) g.sym_np = 0;   /* acabado */
    return d;
}
static void gdb_sym(const uint8_t *f, uint16_t (*p)[GDB_NP], int s, int np)
{
    g.sym_f = f[s]; g.sym_p = p[s]; g.sym_np = np; g.sym_i = 0;
    if (!np || !p[s][0]) g.sym_np = 0;
}

/* El siguiente trozo: deja el nivel en gl y devuelve cuántos T dura (0:
   la cinta se para) */
static uint32_t tape_seg(void)
{
    for (int guard = 0; guard < 4096; guard++) {
        switch (g.st) {
        case G_START: blk_start(); break;
        case G_PILOT:
            if (g.npilot && g.pilot) { g.npilot--; gl ^= 1; return g.pilot; }
            g.st = G_SYNC1; break;
        case G_SYNC1: g.st = G_SYNC2; if (g.sync1) { gl ^= 1; return g.sync1; } break;
        case G_SYNC2: g.st = G_DATA; if (g.sync2) { gl ^= 1; return g.sync2; } break;
        case G_DATA:
            if (g.half) { g.half = 0; if (g.len) { gl ^= 1; return g.len; } break; }
            if (!g.bits) {
                if (!g.left) { g.st = G_ENDBLK; break; }
                g.byte = (uint8_t)tget(); g.left--;
                g.bits = g.left ? 8 : (int)(g.last ? g.last : 8);
            }
            g.len = (g.byte & 0x80) ? g.one : g.zero;
            g.byte <<= 1; g.bits--; g.half = 1;
            if (!g.len) break;
            gl ^= 1; return g.len;
        case G_TONE:
            if (g.npilot && g.pilot) { g.npilot--; gl ^= 1; return g.pilot; }
            g.st = G_NEXT; break;
        case G_PULSES:
            while (g.npilot) { uint32_t d = tget16(); g.npilot--; if (d) { gl ^= 1; return d; } }
            g.st = G_NEXT; break;
        case G_DIRECT: {
            uint32_t d = 0;
            int lv = -1;
            for (;;) {                           /* los bits iguales, juntos */
                if (!g.bits) {
                    if (!g.left) break;
                    g.byte = (uint8_t)tget(); g.left--;
                    g.bits = g.left ? 8 : (int)(g.last ? g.last : 8);
                }
                int b = g.byte >> 7;
                if (lv >= 0 && b != lv) break;
                lv = b; g.byte <<= 1; g.bits--; d += g.tps;
                if (d > 100000) break;
            }
            if (lv < 0) { g.st = G_ENDBLK; break; }
            gl = lv; return d;
        }
        case G_CSW: {
            if (!g.csw_n || !g.left) { g.st = G_ENDBLK; break; }
            uint32_t v = (uint32_t)tget(); g.left--; g.csw_n--;
            if (!v) { v = tget32(); g.left = g.left >= 4 ? g.left - 4 : 0; }
            uint32_t d = (uint32_t)(((uint64_t)v * 3500000u) / g.csw_rate);
            gl ^= 1;
            if (d) return d;
            break;
        }
        case G_GDB_P:
            if (g.sym_np) return gdb_pulse();
            if (g.rep) { g.rep--; gdb_sym(gp_f, gp_p, g.byte, g.npp); break; }
            if (!g.totp) {                       /* ahora, los símbolos de datos */
                if (g.totd) gdb_defs(gd_f, gd_p, g.asd, g.npd);
                g.st = G_GDB_D; g.bits = 0; break;
            }
            g.totp--;
            g.byte = (uint8_t)tget(); g.rep = tget16();
            if (g.byte >= g.asp) g.rep = 0;
            break;
        case G_GDB_D:
            if (g.sym_np) return gdb_pulse();
            if (!g.totd) { g.st = G_ENDBLK; break; }
            {
                int s = 0;
                for (int i = 0; i < g.nb; i++) {
                    if (!g.bits) { g.len = (uint32_t)tget(); g.bits = 8; }
                    s = s << 1 | (int)((g.len >> 7) & 1);
                    g.len <<= 1; g.bits--;
                }
                g.totd--;
                if (s < g.asd) gdb_sym(gd_f, gd_p, s, g.npd);
            }
            break;
        case G_ENDBLK:
            if (g.pause) { g.st = G_PAUSE; break; }
            g.st = G_NEXT; break;
        case G_PAUSE:                            /* un flanco (cierra el último pulso), */
            g.st = G_PAUSE2;                     /* 1 ms así, y luego abajo */
            gl ^= 1;
            return TMS;
        case G_PAUSE2:
            g.st = G_NEXT;
            gl = 0;
            if (g.pause > 1) return (g.pause - 1) * TMS;
            break;
        case G_NEXT: cur_blk++; g.st = G_START; break;
        case G_STOP: cur_blk++; g.st = G_START; return 0;
        case G_END: tape_eot = 1; return 0;
        }
    }
    return 0;
}

static uint32_t tape_now(void) { return tape_base + (uint32_t)z.cyc; }

static void tape_advance(uint32_t now)
{
    while ((int32_t)(now - seg_end) >= 0) {
        uint32_t d = tape_seg();
        if (!d) { tape_play = 0; return; }
        seg_end += d;
    }
}

/* EAR: el nivel de la cinta si está andando, o -1. Cuenta las lecturas que
   parecen de un cargador: el mismo IN otra vez enseguida, con B uno más o
   uno menos (el contador de los bucles de flancos); así un juego que espera
   una tecla no pone la cinta en marcha. */
static uint16_t ear_pc;
static uint8_t ear_b;
static uint32_t ear_t;

static int tape_ear(void)
{
    if (tape_f < 0) return -1;
    uint32_t now = tape_now();
    uint8_t db = (uint8_t)(z.B - ear_b);
    if (z.PC == ear_pc && now - ear_t < 1000 && (db == 1 || db == 0xFF)) ear_reads++;
    ear_pc = z.PC; ear_b = z.B; ear_t = now;
    if (!tape_play) return -1;
    tape_advance(tape_now());
    return gl;
}

static void tape_motor(int on)
{
    if (on && !tape_play && !tape_eot && tape_f >= 0) { tape_play = 1; seg_end = tape_now(); }
    if (!on) tape_play = 0;
}

static void tape_rewind(void)
{
    cur_blk = 0; g.st = G_START; gl = 0; tape_eot = 0; tape_play = 0; tape_idle = 0;
    loop_n = 0; call_ret = -1;
}

static void tape_eject(void)
{
    if (tape_f >= 0) zxv_file_close(tape_f);
    tape_f = -1; nblk = 0; tape_play = 0;
}

/* Mete la cinta: apunta los bloques. 0 si no se puede */
static const char *tape_insert(const char *name, int tzx)
{
    tape_eject();
    tape_f = zxv_file_open(name, ZXV_O_READ);
    if (tape_f < 0) return "No se puede abrir";
    tape_tzx = tzx;
    uint32_t off = 0;
    nblk = 0;
    if (tzx) {
        static const char sig[8] = "ZXTape!\x1A";
        tseek(0);
        for (int i = 0; i < 8; i++)
            if (tget() != (uint8_t)sig[i]) { tape_eject(); return "TZX: no es un TZX"; }
        off = 10;
    }
    for (;;) {
        if (nblk >= MAXBLK) break;
        tseek(off);
        tb_len = zxv_file_read(tape_f, tbuf, sizeof tbuf); tb_pos = 0;
        if (tb_len <= 0) break;
        tb_next += (uint32_t)tb_len;
        blk_off[nblk++] = off;
        if (tzx) off += 1 + tzx_len(tbuf[0], off);
        else off += 2 + (uint32_t)(tbuf[0] | (tb_len > 1 ? tbuf[1] << 8 : 0));
    }
    if (!nblk) { tape_eject(); return "Cinta vacía"; }
    tape_rewind();
    return 0;
}

/* El tipo del bloque b (0x10 para los del TAP) */
static int blk_type(int b) { return tape_tzx ? tat(blk_off[b]) : 0x10; }

/* LD-BYTES (0x0556) de la ROM con la cinta delante de un bloque normal:
   se carga de golpe. Si no lo hay (la cinta a mitad de un bloque, o uno
   turbo), devuelve 0 y la ROM lee los pulsos. */
static int tape_trap(int alt)
{
    if (g.st != G_START && g.st != G_PILOT && g.st != G_NEXT && g.st != G_ENDBLK &&
        g.st != G_PAUSE && g.st != G_PAUSE2 && g.st != G_STOP) return 0;
    if (g.st == G_PILOT && g.npilot < 1000) return 0;          /* ya casi en los datos */
    uint32_t keep = tpos();
    int b = cur_blk;
    if (g.st == G_NEXT || g.st == G_ENDBLK || g.st == G_PAUSE || g.st == G_PAUSE2 || g.st == G_STOP) b++;
    for (; b < nblk; b++) {                      /* lo que no suena, se salta */
        int t = blk_type(b);
        if (t == 0x10) break;
        if (t != 0x20 && t != 0x21 && t != 0x22 && t != 0x30 && t != 0x31 && t != 0x32 &&
            t != 0x33 && t != 0x35 && t != 0x5A) { tseek(keep); return 0; }
    }
    if (b >= nblk) {
        if (tape_tzx) { tseek(keep); return 0; }
        b = 0;                                   /* el TAP, otra vez desde el principio */
    }
    uint32_t off = blk_off[b], len;
    if (tape_tzx) { tseek(off + 3); len = tget16(); }
    else { tseek(off); len = tget16(); }
    /* A = el byte de bandera que se espera; DE = longitud; IX = destino;
       acarreo = LOAD (si no, VERIFY: se da por bueno). */
    int ok = 0;
    uint32_t want = (uint32_t)(z.D << 8 | z.E), done = 0;
    /* Entrando por 0x0562 (tras el DI, como hacen las demos que siguen con
       música), la bandera y el acarreo ya están en A' y F'. */
    uint8_t fa = alt ? z.A_ : z.A, ff = alt ? z.F_ : z.F;
    if (len >= 2 && tget() == fa) {
        uint32_t data = len - 2;
        int load = ff & F_C;
        while (done < data && done < want) {
            uint8_t v = (uint8_t)tget();
            if (load) wr((uint16_t)(z.IX + done), v);
            done++;
        }
        ok = done == want;
        z.IX = (uint16_t)(z.IX + done);
        want -= done;
        z.D = (uint8_t)(want >> 8); z.E = (uint8_t)want;
    }
    if (ok) z.F |= F_C; else z.F &= (uint8_t)~F_C;
    z.PC = (uint16_t)(rd(z.SP) | rd((uint16_t)(z.SP + 1)) << 8);          /* RET */
    z.SP = (uint16_t)(z.SP + 2);
    cur_blk = b + 1; g.st = G_START; gl = 0;
    tape_play = 0; tape_idle = 0;
    return 1;
}

/* El bucle de muestreo de EAR de la ROM (LD-SAMPLE, 0x05ED) y sus copias
   en los cargadores turbo:
       INC B / RET Z / LD A,n / IN A,(FE) / RRA / RET NC / XOR C / AND 20 / JR Z
   Con la cinta andando se salta de golpe hasta la vuelta en la que EAR
   cambia (esa la hace el Z80), contando la contención de cada IN. Solo
   fuera de la memoria contendida. */
static const uint8_t ldsamp[13] = { 0x04, 0xC8, 0x3E, 0x00, 0xDB, 0xFE, 0x1F, 0xD0, 0xA9, 0xE6, 0x20, 0x28, 0xF3 };

static int ldsample_fast(int lim)
{
    uint16_t pc = z.PC;
    if (zcont[pc >> 14] || pc > 0xFFF0 || zcont[z.I >> 6]) return 0;
    for (int i = 0; i < 13; i++)
        if (i != 3 && rd((uint16_t)(pc + i)) != ldsamp[i]) return 0;
    if (!(kbtab[rd((uint16_t)(pc + 3))] & 1)) return 0;     /* una tecla: que salga */
    int want = (z.C >> 5) & 1, t = z.cyc, k = 0;
    uint8_t b = z.B;
    while (b != 0xFF) {                          /* B a 0: RET Z, lo hace el Z80 */
        int tt = t + 23;                         /* el ciclo de E/S del IN */
        tt += ula_delay(tt) + 1;                 /* C:1 */
        tt += ula_delay(tt) + 3;                 /* C:3 */
        if (tt + 32 + 80 >= lim) break;
        tape_advance(tape_base + (uint32_t)(tt - 4));
        if (!tape_play || gl != want) break;     /* el flanco: esta vuelta, el Z80 */
        b++; k++; t = tt + 32;
    }
    if (!k) return 0;
    z.B = b; z.cyc = t;
    z.A = 0; z.F = 0x54;                         /* como tras AND 20h con resultado 0 */
    z.R = (uint8_t)((z.R & 0x80) | ((z.R + 9 * k) & 0x7F));
    z.MEMPTR = pc; z.Q = 0;
    ear_reads += k;
    return 1;
}

/* Tras cada imagen: la cinta anda si un cargador lee EAR */
static void tape_frame(void)
{
    if (tape_f < 0) return;
    if (ear_reads > EAR_BUSY) { tape_idle = 0; tape_motor(1); }
    else if (tape_play && ++tape_idle > 50) tape_motor(0);
    ear_reads = 0;
}

/* ------------------------------------------------------------------ */
/* Una imagen del Spectrum                                              */

/* Pantalla por línea: la línea y (0-239) del cuadro de ZX-V (24 de borde,
   192 de pantalla y 24 de borde) se toma cuando el haz pasa por el borde
   izquierdo de esa línea del Spectrum: el color del borde y, en las de la
   pantalla, sus 32 bytes y atributos tal como están entonces. */
static int ev_y, ev_t, turbo;
static uint8_t lborder[240];
static void screen_line(int y);

static void line_event(void)
{
    lborder[ev_y] = border;
    if (ev_y >= 24 && ev_y < 216) screen_line(ev_y - 24);
    ev_y++;
    ev_t = (int)ula_start + (ev_y - 24) * (int)ula_line - 16;
}

/* kbtab: el teclado (las filas cuyo bit está a 0 en el byte alto) */
static void kb_update(void)
{
    uint8_t row[8];
    for (int r = 0; r < 8; r++) row[r] = (uint8_t)(keyrows[r] & ~autokeys[r]);
    for (int h = 0; h < 256; h++) {
        uint8_t v = 0x1F;
        for (int r = 0; r < 8; r++) if (!(h & (1 << r))) v &= row[r];
        kbtab[h] = v;
    }
}

static void run_frame(void)
{
    kb_update();
    if (!turbo) snd_frame_start();
    ev_y = 0;
    ev_t = (int)ula_start - 24 * (int)ula_line - 16;
    z80f_int(&z);
    while (z.cyc < frame_t) {
        int lim = ev_y < 240 && ev_t < frame_t ? ev_t : frame_t;
        if (tape_f >= 0) {
            while (z.cyc < lim) {
                uint16_t pc = z.PC;
                if ((pc == 0x0556 || pc == 0x0562) && zmap[0] == rom_basic() && tape_trap(pc == 0x0562)) continue;
                if (tape_play && zmap[pc >> 14][pc] == 0x04 && ldsample_fast(lim)) continue;
                z80f_step(&z);
            }
        } else
            while (z.cyc < lim) z80f_step(&z);
        while (ev_y < 240 && z.cyc >= ev_t) line_event();
    }
    while (ev_y < 240) line_event();
    if (tape_play) tape_advance(tape_base + (uint32_t)frame_t);
    if (turbo) nchg = 0, snd_lv0 = snd_now;
    else snd_frame_end();
    z.cyc -= frame_t;
    tape_base += (uint32_t)frame_t;
    frames++;
    tape_frame();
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
static int vis_page;                             /* la página que se ve */
static volatile uint32_t *page_ptr(int p) { return (volatile uint32_t *)(p ? ZXV_VRAM1_BASE : ZXV_VRAM0_BASE); }
static volatile uint32_t *back;                  /* donde se dibuja la imagen */

static void screen_init(void)
{
    for (int v = 0; v < 256; v++) {
        uint32_t w = 0;
        for (int i = 0; i < 8; i++) if (v & (0x80 >> i)) w |= 0xFu << (4 * i);
        expand[v] = w;
    }
    zxv_set_mode(0);
    zxv_set_page(0);
    vis_page = 0;
    back = page_ptr(1);
    for (int y = 0; y < 240; y++) {              /* la tabla por línea: solo el borde */
        volatile uint8_t *e = (volatile uint8_t *)(uintptr_t)(ZXV_LINE_TABLE + 8u * (uint32_t)y);
        e[0] = 0xFF; e[1] = 0xFF; e[2] = 0xFF; e[3] = 0xFF; e[4] = 0xFF; e[5] = 0xFF; e[6] = 0; e[7] = 0;
    }
}

static void screen_line(int y)
{
    int flash = (frames & 16) != 0;
    const uint8_t *scr = bank(is128 && (p7ffd & 8) ? 7 : 5);
    const uint8_t *pix = scr + ((y & 0xC0) << 5) + ((y & 7) << 8) + ((y & 0x38) << 2);
    const uint8_t *att = scr + 0x1800 + (y >> 3) * 32;
    volatile uint32_t *line = back + y * 32;
    for (int c = 0; c < 32; c++) {
        uint8_t a = att[c];
        uint32_t br = (a & 0x40) ? 8u : 0u;
        uint32_t ink = ((a & 7) | br) * 0x11111111u, paper = (((a >> 3) & 7) | br) * 0x11111111u;
        uint32_t e = expand[pix[c]];
        if ((a & 0x80) && flash) e = ~e;
        line[c] = (e & ink) | (~e & paper);
    }
}

/* La imagen hecha, a la vista: cambia de página y pone el borde de cada
   línea (los dos los toma ZX-V en el VBLANK siguiente) */
static void frame_show(void)
{
    for (int y = 0; y < 240; y++)
        REG8(ZXV_LINE_TABLE + 8u * (uint32_t)y) = lborder[y];
    REG8(ZXV_V_BORDER) = border;
    REG8(ZXV_V_FLAGS) = (uint8_t)(REG8(ZXV_V_FLAGS) | ZXV_VFLAG_LINETAB);
    vis_page ^= 1;
    REG8(ZXV_V_PAGE) = (uint8_t)vis_page;
    back = page_ptr(vis_page ^ 1);
}

/* Para el selector: el borde de siempre, en la página que se ve */
static void screen_plain(void)
{
    REG8(ZXV_V_FLAGS) = (uint8_t)(REG8(ZXV_V_FLAGS) & ~ZXV_VFLAG_LINETAB);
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
            page_ptr(vis_page)[(row * 8 + r) * 32 + col] = (e & i4) | (~e & p4);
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
        ula_setup();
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
    int tzx = has_ext(name, ".tzx");
    if (tzx || has_ext(name, ".tap")) {
        const char *e = tape_insert(name, tzx);
        if (e) return e;
        machine_reset();
        if (is128) autotype = "\n";              /* el menú: Tape Loader */
        else autotype = "J$P$P\n";               /* LOAD "" cuando la ROM esté lista */
        auto_wait = 120; auto_phase = 0;
        return 0;
    }
    tape_eject();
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
static char names[MAXF][sizeof ((zxv_dirent *)0)->name];  /* el nombre entero */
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
        if (!dir && !has_ext(e.name, ".tap") && !has_ext(e.name, ".tzx") && !has_ext(e.name, ".z80") && !has_ext(e.name, ".sna")) continue;
        while (l < (int)sizeof e.name - 1 && e.name[l]) l++;
        memcpy(names[nfiles], e.name, (uint32_t)l);
        names[nfiles][l] = 0;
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
    screen_plain();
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
                /* Se recorta solo al pintarlo: 30 columnas (29 si es carpeta, por la /) */
                int room = isdir[k] ? 29 : 30, l = 0;
                while (names[k][l]) l++;
                b[n++] = ' ';
                if (l <= room) for (const char *s = names[k]; *s; s++) b[n++] = *s;
                else {
                    for (int j = 0; j < room - 3; j++) b[n++] = names[k][j];
                    b[n++] = '.'; b[n++] = '.'; b[n++] = '.';
                }
                if (isdir[k]) b[n++] = '/';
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
        else if (k == 0xF000 + 0x43) { snd_silence(); zxv_exit_to_basic(0); } /* F10 */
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
        /* El BASIC limpia la pantalla al volver: el aviso va en su informe */
        zxv_report_error(1, "Falta 48.rom o 128.rom");   /* W Falta 48.rom o 128.rom (1), 0:1 */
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
        if (key_hit(0x43)) { snd_silence(); zxv_exit_to_basic(0); }   /* F10 */
        while (zxv_key_get() >= 0) {}            /* la cola no se usa aquí */

        if (tape_play) {
            /* Un cargador lee la cinta: imágenes seguidas, sin sonido, hasta
               casi el siguiente VBLANK (unas 2,5 veces más deprisa) */
            uint32_t t0 = zxv_time_us();
            if (!turbo) { snd_silence(); turbo = 1; }
            for (int r = 0; r < 8; r++) keyrows[r] = REG8(ZXV_I_KEYROWS + (uint32_t)r);
            uint32_t t = t0, cost = 0;
            do {                                 /* sin pasarse del VBLANK */
                autotype_step();
                run_frame();
                uint32_t n = zxv_time_us();
                cost = n - t; t = n;
            } while (tape_play && t - t0 + cost < 15000);
            frame_show();
            acc = 0;
            continue;
        }
        turbo = 0;
        acc += 50;
        if (acc < 60) continue;
        acc -= 60;
        for (int r = 0; r < 8; r++) keyrows[r] = REG8(ZXV_I_KEYROWS + (uint32_t)r);
        autotype_step();
        run_frame();
        frame_show();
    }
}
