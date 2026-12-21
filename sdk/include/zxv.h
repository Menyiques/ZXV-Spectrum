/*
 * zxv.h - Direcciones y constantes de la máquina ZX-V (especificación 1.0).
 *
 * Única fuente de verdad compartida por la ROM, el SDK y el emulador (lo
 * que los programas no usan, en zxv_internal.h, D221). Son #define, salvo
 * zxv_stack_unused (solo en C), así que sirve tanto en C (anfitrión y
 * RISC-V) como en ensamblador (preprocesado con cpp; ahí no valen las
 * macros con conversiones de tipo, como ZXV_LANG o ZXV_RGB). Para
 * ensamblador, además, ZXV_CALL (en los números de la API).
 */
#ifndef ZXV_H
#define ZXV_H

#define ZXV_SPEC_VERSION        0x00010000u     /* 1.0, congelada (D221); la historia, en spec §11.7 */

/* --- Mapa de memoria (spec §3) ------------------------------------------ */
#define ZXV_ROM_BASE            0x10040000u     /* ROM ZX-V */
/* El disco ROM (la unidad ROM:), en su propia partición de la flash (D96),
 * que el firmware ve aquí: fuera de las dos copias del firmware y la ROM. */
#define ZXV_ROMDISK_BASE        0x10400000u
#define ZXV_ROMDISK_SIZE        0x0027B000u     /* 2.540 KB */

#define ZXV_SYS_BASE            0x20000000u     /* área de sistema, 16 KB */
#define ZXV_VRAM0_BASE          0x20004000u
#define ZXV_VRAM1_BASE          0x2001C000u
#define ZXV_VRAM_PAGE_SIZE      0x00018000u     /* 96 KB */
/* La VRAM oculta (D108): en modo 0 y con VSIZE 0, cada página enseña solo sus
 * primeros 24 KB y los 72 KB de detrás son RAM del programa. Para tablas y
 * bancos grandes, sin gastar RAM de usuario:
 *
 *   ZXV_VRAM0_DATA static uint8_t alturas[18 * 1024];
 *
 * Empiezan a cero (crt0.S) y no pueden tener otro valor inicial (no van en
 * el fichero: GCC lo rechaza). Se pierden si el programa pasa al modo 1 o
 * usa el campo de juego virtual, que ocupan la página entera. */
#define ZXV_VRAM_HIDDEN         0x00006000u     /* desde aquí, en cada página */
#define ZXV_VRAM_HIDDEN_SIZE    0x00012000u     /* 72 KB */
#define ZXV_VRAM0_DATA          __attribute__((section(".bss.zxv_vram0")))
#define ZXV_VRAM1_DATA          __attribute__((section(".bss.zxv_vram1")))
#define ZXV_URAM_BASE           0x20034000u     /* RAM de usuario */
#define ZXV_URAM_END            0x20070000u     /* exclusivo (240 KB, D114) */
#define ZXV_RESERVED_BASE       0x20070000u     /* reservada (PMP), 72 KB */

/* --- Área de sistema (spec §3.2) ---------------------------------------- */
#define ZXV_API_TABLE           (ZXV_SYS_BASE + 0x0000u)
#define ZXV_VIDEO_REGS          (ZXV_SYS_BASE + 0x0400u)
#define ZXV_INPUT_REGS          (ZXV_SYS_BASE + 0x0500u)
#define ZXV_SOUND_REGS          (ZXV_SYS_BASE + 0x0600u)
#define ZXV_SYSVARS             (ZXV_SYS_BASE + 0x0700u)
#define ZXV_AY_FIFO             (ZXV_SYS_BASE + 0x0800u)
#define ZXV_BEEP_QUEUE          (ZXV_SYS_BASE + 0x0A00u)
#define ZXV_REMAP_TABLES        (ZXV_SYS_BASE + 0x1200u)
#define ZXV_LINE_TABLE          (ZXV_SYS_BASE + 0x1800u)
#define ZXV_DBG_BOX             (ZXV_SYS_BASE + 0x2700u)

/* --- El buzón del depurador del BASIC (spec §8.2) -----------------------
 * Lo escriben la ROM y el anfitrión (el emulador, el panel de VS Code), cada
 * palabra solo uno de los dos. Desplazamientos desde ZXV_DBG_BOX. */
#define ZXV_DBG_SIZE            0x300u
#define ZXV_DBG_MAGIC_VALUE     0x4456585Au     /* "ZXVD" */
#define ZXV_DBG_VERSION_VALUE   2u
#define ZXV_DBG_MAGIC           0x00u   /* u32, ROM: ZXV_DBG_MAGIC_VALUE */
#define ZXV_DBG_VERSION         0x04u   /* u32, ROM */
#define ZXV_DBG_CTRL            0x08u   /* u32, anfitrión: ZXV_DBGC_... */
#define ZXV_DBG_PAUSE           0x0Cu   /* u32, anfitrión: + 1 = parar ya */
#define ZXV_DBG_CMD             0x10u   /* u32, anfitrión: orden | argumento << 8 */
#define ZXV_DBG_SEQ             0x14u   /* u32, anfitrión: cambia con cada orden */
#define ZXV_DBG_BPGEN           0x18u   /* u32, anfitrión: cambia con los puntos */
#define ZXV_DBG_STATE           0x20u   /* u32, ROM: ZXV_DBGS_... */
#define ZXV_DBG_PAUSE_ACK       0x24u   /* u32, ROM: el último PAUSE atendido */
#define ZXV_DBG_ACK             0x28u   /* u32, ROM: el último SEQ atendido */
#define ZXV_DBG_RESULT          0x2Cu   /* u32, ROM: lo que sigue (por páginas) o el informe */
#define ZXV_DBG_ENDS            0x30u   /* u32, ROM: programas acabados */
#define ZXV_DBG_LINE            0x34u   /* u16, ROM: dónde está parada */
#define ZXV_DBG_STMT            0x36u   /* u8 */
#define ZXV_DBG_REASON          0x37u   /* u8: ZXV_DBGR_... */
#define ZXV_DBG_ERR             0x38u   /* u8: el informe, si ha parado por un error */
#define ZXV_DBG_DEPTH           0x39u   /* u8: GO SUB y PROC en curso */
#define ZXV_DBG_END_REPORT      0x3Au   /* u8: el informe con el que acabó */
#define ZXV_DBG_BP              0x3Cu   /* ZXV_DBG_BP_MAX x (u16 línea, u8 sentencia, u8 activo) */
#define ZXV_DBG_BP_MAX          48u
#define ZXV_DBG_TEXT            0x100u  /* texto de ida y vuelta */
#define ZXV_DBG_TEXT_SIZE       0x200u

#define ZXV_DBGC_ON             0x01u   /* CTRL: conectado */
#define ZXV_DBGC_ERRORS         0x02u   /* parar en los errores */
#define ZXV_DBGC_UNCAUGHT       0x04u   /* ... solo en los que no recoge ON ERROR */

#define ZXV_DBGS_IDLE           0u      /* STATE: no hay programa en marcha */
#define ZXV_DBGS_RUNNING        1u
#define ZXV_DBGS_STOPPED        2u

#define ZXV_DBGR_BREAKPOINT     1u      /* REASON */
#define ZXV_DBGR_STEP           2u
#define ZXV_DBGR_PAUSE          3u
#define ZXV_DBGR_ERROR          4u

#define ZXV_DBGO_CONTINUE       1u      /* CMD */
#define ZXV_DBGO_STEP_IN        2u
#define ZXV_DBGO_STEP_OVER      3u
#define ZXV_DBGO_STEP_OUT       4u
#define ZXV_DBGO_EVAL           5u      /* TEXT: la expresión */
#define ZXV_DBGO_VARS           6u      /* argumento: desde qué variable */
#define ZXV_DBGO_STACK          7u      /* argumento: desde qué marco */
#define ZXV_DBGO_ARRAY          8u      /* TEXT: el nombre; argumento: desde qué elemento */
#define ZXV_DBGO_LIST           9u      /* argumento: desde qué línea (v2; también sin programa) */

/* --- Registros de vídeo (spec §4.5) ------------------------------------- */
#define ZXV_V_MODE              (ZXV_VIDEO_REGS + 0x00u)   /* u8  */
#define ZXV_V_PAGE              (ZXV_VIDEO_REGS + 0x01u)   /* u8  */
#define ZXV_V_BORDER            (ZXV_VIDEO_REGS + 0x02u)   /* u8  */
#define ZXV_V_FLAGS             (ZXV_VIDEO_REGS + 0x03u)   /* u8  */
#define ZXV_V_SCROLL_X          (ZXV_VIDEO_REGS + 0x04u)   /* u16 */
#define ZXV_V_SCROLL_Y          (ZXV_VIDEO_REGS + 0x06u)   /* u16 */
#define ZXV_V_REMAP             (ZXV_VIDEO_REGS + 0x08u)   /* u8  */
#define ZXV_V_VSIZE             (ZXV_VIDEO_REGS + 0x09u)   /* u8, campo virtual (modo 0) */
#define ZXV_V_OUT_INFO          (ZXV_VIDEO_REGS + 0x0Cu)   /* u32, solo lectura */

/* Las paletas (spec §4.6, D90): 4 tablas de 16 colores RGB565 (u16). Un píxel
 * de valor v en una línea con la tabla t se ve con
 * ZXV_PALETTES[t][ZXV_REMAP_TABLES[t][v]]. */
#define ZXV_PALETTES            (ZXV_VIDEO_REGS + 0x80u)
#define ZXV_PALETTE(t)          (ZXV_PALETTES + 32u * (uint32_t)(t))
/* Un color RGB565 de r, g, b de 0 a 255, con la curva de la salida (spec
 * §4.1): 215 (D7) es el nivel normal, 27 (54 en verde), y de ahí a 255 en
 * línea recta. ZXV_RGB(215, 0, 0) es el rojo de siempre. */
#define ZXV_TO5(v)              ((v) <= 215u ? ((v) * 27u + 107u) / 215u : 27u + (((v) - 215u) * 4u + 20u) / 40u)
#define ZXV_TO6(v)              ((v) <= 215u ? ((v) * 54u + 107u) / 215u : 54u + (((v) - 215u) * 9u + 20u) / 40u)
#define ZXV_RGB(r, g, b)        ((uint16_t)((ZXV_TO5((uint32_t)(r)) << 11) | (ZXV_TO6((uint32_t)(g)) << 5) | \
                                            ZXV_TO5((uint32_t)(b))))
/* El color de siempre del índice i (spec §4.1), en RGB565. */
#define ZXV_STD_CHAN5(i, bit)   (((i) & (bit)) ? (((i) & 8) ? 31u : 27u) : 0u)
#define ZXV_STD_RGB565(i)       ((uint16_t)((ZXV_STD_CHAN5(i, 2) << 11) | \
                                            ((((i) & 4) ? (((i) & 8) ? 63u : 54u) : 0u) << 5) | \
                                            ZXV_STD_CHAN5(i, 1)))

#define ZXV_VFLAG_LINETAB       0x01u
#define ZXV_VFLAG_BLANK         0x02u

#define ZXV_OUT_DVI             1u      /* OUT_INFO: DVI, sin audio */
#define ZXV_OUT_HDMI            2u      /* HDMI, con audio (los demás tipos, reservados) */
#define ZXV_OUT_SCREEN_SHIFT    16      /* OUT_INFO, bits 16-17: el monitor (por el HPD) */
#define ZXV_OUT_SCREEN_MASK     (3u << 16)
#define ZXV_OUT_SCREEN_UNKNOWN  (0u << 16)  /* no se sabe (la protoboard, o aún no se ha conectado) */
#define ZXV_OUT_SCREEN_NONE     (1u << 16)  /* estaba conectado y se ha quitado */
#define ZXV_OUT_SCREEN_ON       (2u << 16)  /* conectado */

#define ZXV_MODE0_W             256
#define ZXV_MODE0_H             192
#define ZXV_MODE1_W             512
#define ZXV_MODE1_H             384

/* Campo de juego virtual (spec §4.9): tamaño de la página en modo 0. */
#define ZXV_VSIZE_SCREEN        0   /* 256 x 192 */
#define ZXV_VSIZE_2X2           1   /* 512 x 384 */
#define ZXV_VSIZE_WIDE          2   /* 1024 x 192 */
#define ZXV_VSIZE_TALL          3   /* 256 x 768 */

#define ZXV_LINE_ENTRY_SIZE     8
/* El cuadro lógico (spec 4.4, D81): 640 x 480, lo mismo que sale por la
 * pantalla, con el área activa de 512 x 384 en medio. En modo 0 cada píxel es
 * de 2 x 2: 320 x 240 y 24 líneas de borde arriba. La tabla por línea tiene una
 * entrada por línea del cuadro, desde la primera del borde de arriba. */
#define ZXV_FRAME_W             640
#define ZXV_FRAME_H             480
#define ZXV_BORDER_X            64      /* a cada lado, en píxeles de modo 1 */
#define ZXV_BORDER_Y            48      /* arriba y abajo, en líneas de modo 1 */
#define ZXV_FRAME_LINES(mode)   ((mode) ? ZXV_FRAME_H : ZXV_FRAME_H / 2)
#define ZXV_BORDER_LINES(mode)  ((mode) ? ZXV_BORDER_Y : ZXV_BORDER_Y / 2)
#define ZXV_LT_BORDER           0   /* u8,  0xFF = global   */
#define ZXV_LT_REMAP            1   /* u8,  0xFF = global   */
#define ZXV_LT_SCROLL_X         2   /* u16, 0xFFFF = global */
#define ZXV_LT_SRC_LINE         4   /* u16, 0xFFFF = global */

/* --- Registros de entrada (spec §6.1) ----------------------------------- */
#define ZXV_I_KEYROWS           (ZXV_INPUT_REGS + 0x00u)   /* 8 x u8, 0 = pulsada */
#define ZXV_I_KEY_HEAD          (ZXV_INPUT_REGS + 0x08u)   /* u8, sistema   */
#define ZXV_I_KEY_TAIL          (ZXV_INPUT_REGS + 0x09u)   /* u8, programa  */
#define ZXV_I_KEYMAP            (ZXV_INPUT_REGS + 0x10u)   /* 32 x u8       */
#define ZXV_I_KEY_MODS          (ZXV_INPUT_REGS + 0x30u)   /* u8            */
#define ZXV_I_JOY0              (ZXV_INPUT_REGS + 0x40u)   /* u16           */
#define ZXV_I_JOY1              (ZXV_INPUT_REGS + 0x42u)   /* u16           */
#define ZXV_I_JOY2              (ZXV_INPUT_REGS + 0x44u)   /* u16, el tercer mando (D122) */
#define ZXV_I_JOY3              (ZXV_INPUT_REGS + 0x46u)   /* u16, el cuarto */
#define ZXV_I_MOUSE_X           (ZXV_INPUT_REGS + 0x48u)   /* i16           */
#define ZXV_I_MOUSE_Y           (ZXV_INPUT_REGS + 0x4Au)   /* i16           */
#define ZXV_I_MOUSE_BTN         (ZXV_INPUT_REGS + 0x4Cu)   /* u8            */
#define ZXV_I_MOUSE_WHEEL       (ZXV_INPUT_REGS + 0x4Du)   /* i8            */
/* Las pulsaciones (D157, desde la especificación 0.4): un bit por tecla
 * (código HID) y uno por botón de cada mando, que cambia (0 <-> 1) cada vez
 * que se pulsa. El programa guarda la lectura anterior y compara: así ve
 * la pulsación aunque la tecla ya se haya soltado (un frame largo). */
#define ZXV_I_KEY_HITS          (ZXV_INPUT_REGS + 0x50u)   /* 32 x u8       */
#define ZXV_I_JOY0_HITS         (ZXV_INPUT_REGS + 0x70u)   /* u16, los bits de JOY0 */
#define ZXV_I_JOY1_HITS         (ZXV_INPUT_REGS + 0x72u)   /* u16           */
#define ZXV_I_JOY2_HITS         (ZXV_INPUT_REGS + 0x74u)   /* u16           */
#define ZXV_I_JOY3_HITS         (ZXV_INPUT_REGS + 0x76u)   /* u16           */
#define ZXV_I_KEY_FIFO          (ZXV_INPUT_REGS + 0x80u)   /* 64 x u16      */
#define ZXV_KEY_FIFO_LEN        64

#define ZXV_KEY_SPECIAL         0xF000u     /* 0xF000 | código HID */

#define ZXV_JOY_RIGHT           0x0001u
#define ZXV_JOY_LEFT            0x0002u
#define ZXV_JOY_DOWN            0x0004u
#define ZXV_JOY_UP              0x0008u
#define ZXV_JOY_FIRE1           0x0010u
#define ZXV_JOY_FIRE2           0x0020u
#define ZXV_JOY_FIRE3           0x0040u
#define ZXV_JOY_START           0x0080u
#define ZXV_JOY_SELECT          0x0100u
#define ZXV_JOY_FIRE4           0x0200u
#define ZXV_JOY_L               0x0400u     /* el gatillo de arriba izquierdo (L, L1, LB) */
#define ZXV_JOY_R               0x0800u     /* y el derecho (R, R1, RB) */
#define ZXV_JOY_CONNECTED       0x8000u

/* --- Registros de sonido (spec §5.2) ------------------------------------ */
#define ZXV_S_BEEPER            (ZXV_SOUND_REGS + 0x00u)   /* u8  */
#define ZXV_S_AY_STEREO         (ZXV_SOUND_REGS + 0x01u)   /* u8  */
#define ZXV_S_VOLUME            (ZXV_SOUND_REGS + 0x02u)   /* u8  */
#define ZXV_S_AFLAGS            (ZXV_SOUND_REGS + 0x03u)   /* u8  */
#define ZXV_S_AY_HEAD           (ZXV_SOUND_REGS + 0x04u)   /* u16, programa */
#define ZXV_S_AY_TAIL           (ZXV_SOUND_REGS + 0x06u)   /* u16, sistema  */
#define ZXV_S_BEEP_HEAD         (ZXV_SOUND_REGS + 0x08u)   /* u16, programa */
#define ZXV_S_BEEP_TAIL         (ZXV_SOUND_REGS + 0x0Au)   /* u16, sistema  */
#define ZXV_S_AY_REGS           (ZXV_SOUND_REGS + 0x10u)   /* 16 x u8       */
#define ZXV_S_AY2_REGS          (ZXV_SOUND_REGS + 0x20u)   /* 16 x u8, el segundo AY */
#define ZXV_AY_FIFO_LEN         256
#define ZXV_AY2                 16          /* sumado al registro: el segundo AY (TurboSound) */
#define ZXV_BEEP_QUEUE_LEN      256
#define ZXV_BEEP_LATENCY_US     2000    /* retraso fijo de la cola del beeper */
/* El dato de la cola del beeper (spec §5.4): el nivel del beeper o, con el
 * bit 31, una escritura en el AY que suena a su hora (reg 0-31, como en la
 * cola del AY). */
#define ZXV_EV_AY               0x80000000u
#define ZXV_EV_AY_WRITE(reg, val) (ZXV_EV_AY | ((uint32_t)(reg) & 0xFFu) << 8 | ((uint32_t)(val) & 0xFFu))

/* --- Los canales de muestras (spec §5.6) -------------------------------- */
/* Doce canales que reproducen muestras de la memoria de sonido (96 KB de
 * muestras y la tabla de muestras), en la ULA. Sus registros se escriben por
 * las colas del AY (como si fueran del AY, con estos números) y se leen en
 * SMP_REGS. */
#define ZXV_S_SMP_VOLUME        (ZXV_SOUND_REGS + 0x0Cu)   /* u8, el volumen de los canales */
#define ZXV_S_SMP_REGS          (ZXV_SOUND_REGS + 0x40u)   /* 96 x u8, solo lectura */
#define ZXV_S_SMP_SRC           (ZXV_SOUND_REGS + 0xA0u)   /* u32: subir a la memoria de sonido desde aquí... */
#define ZXV_S_SMP_DST           (ZXV_SOUND_REGS + 0xA4u)   /* u32: ... a aquí... */
#define ZXV_S_SMP_LEN           (ZXV_SOUND_REGS + 0xA8u)   /* u32: ... tantos bytes (múltiplo de 4) */
#define ZXV_S_SMP_UPLOAD        (ZXV_SOUND_REGS + 0xACu)   /* u8: 1 la empieza; el sistema lo pone a 0 al acabar */
#define ZXV_SMP_CHANNELS        12
#define ZXV_SMP_KEYON_HI        36u     /* para las colas: los canales 8-11 (bits 0-3) del ZXV_SMP_KEYON siguiente */
#define ZXV_SMP_KEYON           37u     /* para las colas: arranca a la vez los canales 0-7 (bits 0-7) y los de KEYON_HI */
#define ZXV_SMP_REG(ch, f)      (64u + 8u * (uint32_t)(ch) + (uint32_t)(f))   /* el número para las colas */
#define ZXV_SMP_SLOT            0       /* la muestra (0-255) */
#define ZXV_SMP_VOL             1       /* volumen, 0-64 */
#define ZXV_SMP_PAN             2       /* panorama: 0 izquierda, 128 centro, 255 derecha */
#define ZXV_SMP_CTRL            3       /* ZXV_SMP_KEY... */
#define ZXV_SMP_STEP            4       /* 3 bytes (u24, 8.16): el paso por muestra de 48 kHz */
#define ZXV_SMP_OFFSET          7       /* desde dónde, de 256 en 256 muestras; en modo directo, lo que suena (i8) */
#define ZXV_SMP_KEY             0x01u   /* CTRL: dispara la muestra */
#define ZXV_SMP_STOP            0x02u   /* CTRL: la para */
#define ZXV_SMP_NOINTERP        0x04u   /* CTRL: sin interpolar */
#define ZXV_SMP_DIRECT          0x08u   /* CTRL: modo directo (el DAC) */
#define ZXV_SMP_MEM             0x18000u    /* bytes de muestras */
#define ZXV_SMP_TABLE           ZXV_SMP_MEM /* la tabla de muestras, detrás */
#define ZXV_SMP_SLOTS           256
#define ZXV_SMP_SLOT_SIZE       12
#define ZXV_SMP_SOUND_MEM       (ZXV_SMP_MEM + ZXV_SMP_SLOTS * ZXV_SMP_SLOT_SIZE)
#define ZXV_SMP_PCM8            0       /* formato: 8 bits con signo */
#define ZXV_SMP_ADPCM           1       /* formato: ADPCM IMA en bloques (spec §5.6) */
#define ZXV_SMP_ADPCM_BLOCK     64
#define ZXV_SMP_ADPCM_BYTES     36
#define ZXV_SMP_ADPCM_MAX_STEP  0x20000u
#define ZXV_AY_STEREO_MONO      0
#define ZXV_AY_STEREO_ABC       1
#define ZXV_AY_STEREO_ACB       2

/* --- Variables del sistema (spec §8.1) ---------------------------------- */
#define ZXV_SV_FRAMES           (ZXV_SYSVARS + 0x00u)
#define ZXV_SV_VERSION          (ZXV_SYSVARS + 0x04u)
#define ZXV_SV_FRAME_HOOK       (ZXV_SYSVARS + 0x08u)
#define ZXV_SV_RAMTOP           (ZXV_SYSVARS + 0x0Cu)
#define ZXV_SV_URAM_START       (ZXV_SYSVARS + 0x10u)
#define ZXV_SV_URAM_END         (ZXV_SYSVARS + 0x14u)
#define ZXV_SV_CPU_HZ           (ZXV_SYSVARS + 0x18u)
#define ZXV_SV_SYSFLAGS         (ZXV_SYSVARS + 0x1Cu)
#define ZXV_SV_LANG             (ZXV_SYSVARS + 0x20u)   /* u32: ZXV_LANG('e','s') */
#define ZXV_SV_EDITOR           (ZXV_SYSVARS + 0x24u)   /* u32: 1 = el BASIC espera una orden */
#define ZXV_SV_PREFS            (ZXV_SYSVARS + 0x28u)   /* u32: las preferencias (ZXV_PREF_...) */
/* El programa .ZXV en marcha (D109): su fichero, abierto mientras va si lleva
 * bancos (el número del fichero + 1; 0 si no), y el CRC de su imagen (el de
 * su cabecera; 0 sin programa). Solo lectura: las escribe el cargador. */
#define ZXV_SV_PROG_FILE        (ZXV_SYSVARS + 0x2Cu)
#define ZXV_SV_PROG_CRC         (ZXV_SYSVARS + 0x30u)

/* Las preferencias de la máquina, que guarda la plataforma (spec §7.11). */
#define ZXV_PREF_NO_CLICK       0x01u   /* las teclas del editor, sin clic */
#define ZXV_PREFS_MASK          0x0Fu   /* los bits que pueden tener sentido en una 1.x (los demás, a 0) */

/* El idioma de la máquina: su código ISO 639-1, dos letras minúsculas. */
#define ZXV_LANG(a, b)          ((uint32_t)(a) | (uint32_t)(b) << 8)
#define ZXV_LANG_EN             ZXV_LANG('e', 'n')
#define ZXV_LANG_ES             ZXV_LANG('e', 's')

#define ZXV_SYSF_LINK_BUSY      0x01u
#define ZXV_SYSF_BREAK          0x02u

/* --- Números de la API (spec §7.3) -------------------------------------- */
#define ZXV_API_VERSION         0
#define ZXV_API_WAIT_VBLANK     1
#define ZXV_API_SET_FRAME_HOOK  2
#define ZXV_API_TIME_US         3
#define ZXV_API_SET_MODE        4
#define ZXV_API_SET_PAGE        5
#define ZXV_API_CLS             6
#define ZXV_API_PLOT            7
#define ZXV_API_PRINT_CHAR      8
#define ZXV_API_PRINT_STR       9
#define ZXV_API_KEY_GET         10
#define ZXV_API_JOY_READ        11
#define ZXV_API_AY_WRITE        12
#define ZXV_API_BEEPER_EVENT    13
#define ZXV_API_FILE_OPEN       14
#define ZXV_API_FILE_READ       15
#define ZXV_API_FILE_WRITE      16
#define ZXV_API_FILE_CLOSE      17
#define ZXV_API_FILE_LOAD       18
#define ZXV_API_EXIT_TO_BASIC   19
#define ZXV_API_REPORT_ERROR    20
#define ZXV_API_FILE_SEEK       21
#define ZXV_API_FILE_STAT       22
#define ZXV_API_FILE_REMOVE     23
#define ZXV_API_FILE_RENAME     24
#define ZXV_API_DIR_MAKE        25
#define ZXV_API_DIR_CHANGE      26
#define ZXV_API_DIR_CURRENT     27
#define ZXV_API_DIR_OPEN        28
#define ZXV_API_DIR_READ        29
#define ZXV_API_DIR_CLOSE       30
#define ZXV_API_ZXV_EXEC        31

/* Gráficos para juegos (spec §7.8): 32-47, 52 y 56-58. Una función nueva,
 * sea de lo que sea, toma el siguiente número libre (spec §7.3). */
#define ZXV_API_GFX_TARGET      32
#define ZXV_API_GFX_DRAW_PAGE   33
#define ZXV_API_GFX_CLIP        34
#define ZXV_API_GFX_BLIT        35
#define ZXV_API_SPR_PREPARE     36
#define ZXV_API_SPR_DRAW        37
#define ZXV_API_SPR_COLLIDE     38
#define ZXV_API_MAP_DRAW        39
#define ZXV_API_MAP_CELL        40
#define ZXV_API_M7_DRAW         41
#define ZXV_API_M7_CAMERA       42
#define ZXV_API_GFX_LINE        43
#define ZXV_API_GFX_RECT        44
#define ZXV_API_GFX_TRI         45
#define ZXV_API_GFX_POLY        46
#define ZXV_API_GFX_CIRCLE      47
#define ZXV_API_CLOCK_GET       48
#define ZXV_API_CLOCK_SET       49
#define ZXV_API_LANG_SET        50
#define ZXV_API_AY_EVENT        51
#define ZXV_API_SPR_DRAW_SCALED 52
#define ZXV_API_TEXT_COLORS     53
#define ZXV_API_TEXT_AT         54
#define ZXV_API_BEEPER_EVENT_AT 55
#define ZXV_API_GFX_PATTERN     56      /* desde la versión 0.2 */
#define ZXV_API_M7_DRAW_MAP     57      /* desde la versión 0.2 */
#define ZXV_API_M7_AFFINE       58      /* desde la versión 0.2 */

/* En ensamblador (.S): ZXV_CALL(n) llama a la función n de la API por su
 * tabla (spec §7.3), con los argumentos en a0-a7 y el resultado en a0, como
 * una llamada de C: usa t0 y pisa ra y los registros temporales. Ejemplo:
 * li a0, 7; ZXV_CALL(ZXV_API_CLS). */
#ifdef __ASSEMBLER__
#define ZXV_CALL(n)             lui t0, %hi(ZXV_API_TABLE); lw t0, 4 * (n)(t0); jalr t0
#endif

/* --- Reloj (spec §7.9) --------------------------------------------------- */
#define ZXV_CLOCK_SIZE          8
#define ZXV_CK_YEAR             0       /* u16, 2000-2099 */
#define ZXV_CK_MONTH            2       /* u8, 1-12 */
#define ZXV_CK_DAY              3       /* u8, 1-31 */
#define ZXV_CK_HOUR             4       /* u8, 0-23 */
#define ZXV_CK_MIN              5       /* u8, 0-59 */
#define ZXV_CK_SEC              6       /* u8, 0-59 */
#define ZXV_CK_WDAY             7       /* u8, 1 lunes ... 7 domingo (al leer) */

/* --- Ficheros (spec §7.7) ------------------------------------------------ */
#define ZXV_O_READ              0x01u
#define ZXV_O_WRITE             0x02u
#define ZXV_O_CREATE            0x04u   /* crear si no existe */
#define ZXV_O_TRUNC             0x08u   /* vaciar al abrir */
#define ZXV_O_APPEND            0x10u   /* posición al final al abrir */

#define ZXV_SEEK_SET            0
#define ZXV_SEEK_CUR            1
#define ZXV_SEEK_END            2

#define ZXV_NAME_MAX            63      /* caracteres por nombre */
#define ZXV_PATH_MAX            255     /* caracteres por ruta */
#define ZXV_MAX_FILES           8       /* ficheros abiertos a la vez, por unidad */
#define ZXV_MAX_DIRS            4       /* carpetas abiertas a la vez, por unidad */

/* Entrada de carpeta / resultado de stat (72 bytes). */
#define ZXV_DIRENT_SIZE         72
#define ZXV_DE_NAME             0       /* char[64], terminado en cero */
#define ZXV_DE_SIZE             64      /* u32 */
#define ZXV_DE_ATTR             68      /* u32 */
#define ZXV_ATTR_DIR            0x01u

/* Códigos de error (negativos, D221): del -1 al -63, los de la ROM (estos);
 * del -64 al -127, los de las bibliotecas del SDK (ZXV_SAVE_E_DAMAGED -64,
 * ZXV_SAVE_E_VERSION -65, ZXV_INFLATE_E_DATA -66, ZXV_INFLATE_E_SPACE -67;
 * uno nuevo, el siguiente libre). Ninguno cambia de número en las 1.x. */
#define ZXV_OK                  0
#define ZXV_E_NOENT             (-1)    /* no existe */
#define ZXV_E_EXIST             (-2)    /* ya existe */
#define ZXV_E_NAME              (-3)    /* nombre o ruta no válidos */
#define ZXV_E_NOTDIR            (-4)    /* no es una carpeta */
#define ZXV_E_ISDIR             (-5)    /* es una carpeta */
#define ZXV_E_NOTEMPTY          (-6)    /* carpeta no vacía */
#define ZXV_E_BADF              (-7)    /* descriptor no válido */
#define ZXV_E_MFILE             (-8)    /* demasiados abiertos */
#define ZXV_E_ACCESS            (-9)    /* operación no permitida por el modo */
#define ZXV_E_FAULT             (-10)   /* buffer fuera de la memoria permitida */
#define ZXV_E_IO                (-11)   /* error de lectura o escritura */
#define ZXV_E_NOCARD            (-12)   /* no hay tarjeta */
#define ZXV_E_NOSPC             (-13)   /* tarjeta llena */
#define ZXV_E_FORMAT            (-14)   /* fichero no válido (un .ZXV, sus bancos, una actualización) */
#define ZXV_E_RANGE             (-15)   /* no cabe (en la memoria de usuario, en un buffer, en la de sonido) */
#define ZXV_E_NOCLOCK           (-16)   /* el reloj no está en hora */
#define ZXV_E_INVAL             (-17)   /* valor no válido (una fecha que no existe) */
#define ZXV_E_OFFLINE           (-18)   /* la unidad EXT: no tiene servidor */
#define ZXV_E_CHANGED           (-19)   /* el fichero del programa ha cambiado (sus bancos, D109) */
#define ZXV_E_NOSYS             (-20)   /* la ROM no tiene esa función (una entrada libre de la API; D221).
                                         * Las ROM de antes de la especificación 1.0 daban -1 */

/* --- Ejecutables .ZXV (spec §9.2) ---------------------------------------- */
#define ZXV_HDR_SIZE            72      /* la de elf2zxv; una cabecera puede medir más (D221) */
#define ZXV_HDR_SIZE_MAX        4096    /* lo que admite el cargador (múltiplo de 4) */
#define ZXV_HDR_MAGIC           0x3156585Au     /* "ZXV1" */
#define ZXV_HDR_PROFILE         1u
#define ZXV_H_MAGIC             0x00
#define ZXV_H_HDR_SIZE          0x04    /* u16 */
#define ZXV_H_PROFILE           0x06    /* u16 */
#define ZXV_H_LOAD              0x08
#define ZXV_H_ENTRY             0x0C
#define ZXV_H_IMAGE_SIZE        0x10
#define ZXV_H_BSS_SIZE          0x14
#define ZXV_H_STACK             0x18
#define ZXV_H_MODE              0x1C    /* u8 */
#define ZXV_H_FLAGS             0x1D    /* u8, reservado: 0 al escribir, se ignora al leer */
#define ZXV_H_CRC               0x20
#define ZXV_H_NAME              0x24    /* char[28] */
#define ZXV_H_SCREEN            0x40    /* u32: la pantalla de carga, detrás de la cabecera */

/* --- Los bancos de un .ZXV (D109): detrás de la imagen, que el cargador no
 * mira. Al final del fichero, el cierre: "ZXVBANK1", dónde empieza el índice
 * y cuánto ocupa (u32 cada uno). El índice: una cabecera y una entrada por
 * banco. Todo en little endian. ---------------------------------------- */
#define ZXV_BANK_MAGIC          "ZXVBANK1"
#define ZXV_BANK_TAIL           16
#define ZXV_BANK_T_INDEX        8       /* u32: dónde empieza el índice */
#define ZXV_BANK_T_INDEX_LEN    12      /* u32: lo que ocupa */
#define ZXV_BANK_HEAD           16
#define ZXV_BANK_I_COUNT        0       /* u32: cuántos bancos */
#define ZXV_BANK_I_PROG_CRC     4       /* u32: el CRC de la imagen del programa (su huella) */
#define ZXV_BANK_I_IMAGE_SIZE   8       /* u32: el tamaño de la imagen */
#define ZXV_BANK_I_CRC          12      /* u32: el CRC de las entradas */
#define ZXV_BANK_ENTRY          48
#define ZXV_BANK_NAME_MAX       15      /* caracteres por nombre */
#define ZXV_BANK_E_NAME         0       /* char[16], con su 0 */
#define ZXV_BANK_E_KIND         16      /* u8: ZXV_BANK_DATA o ZXV_BANK_CODE */
#define ZXV_BANK_E_METHOD       17      /* u8: ZXV_BANK_STORED o ZXV_BANK_DEFLATE */
#define ZXV_BANK_E_REGION       18      /* u8: la zona de los de código (0-7, la de zxvbanks.py); 0 los de datos */
                                        /* 19: reservado (0 al escribir; al leer, se ignora) */
#define ZXV_BANK_E_OFFSET       20      /* u32: dónde empieza, desde el principio del fichero */
#define ZXV_BANK_E_STORED       24      /* u32: lo que ocupa en el fichero */
#define ZXV_BANK_E_SIZE         28      /* u32: lo que ocupa de verdad */
#define ZXV_BANK_E_CRC          32      /* u32: el CRC de lo de verdad */
#define ZXV_BANK_E_ADDR         36      /* u32: los de código, dónde van */
                                        /* 40-47: reservados (0 al escribir; al leer, se ignoran) */
#define ZXV_BANK_DATA           0
#define ZXV_BANK_CODE           1
#define ZXV_BANK_STORED         0
#define ZXV_BANK_DEFLATE        1       /* deflate sin envoltorio (RFC 1951) */

/* --- Pantallas (D89): el objeto pantalla de un .gfx y la pantalla de carga
 * de un .zxv o un .zvb. Modo (u8), color del borde (u8), marcas (u8), 0 (u8),
 * la paleta si la lleva (D90) y los píxeles de la página como en la VRAM. -- */
#define ZXV_SCREEN_HEAD         4
#define ZXV_SCREEN_PIXELS(mode) ((mode) ? 98304u : 24576u)
#define ZXV_SCREEN_SIZE(mode)   (ZXV_SCREEN_HEAD + ZXV_SCREEN_PIXELS(mode))
/* Las marcas (el byte 2): con paleta, sus 16 colores RGB565 (32 bytes) van
 * antes de los píxeles (D90). */
#define ZXV_SCREEN_F_PALETTE    0x01u
#define ZXV_SCREEN_PALETTE      32u
#define ZXV_SCREEN_SIZE_F(mode, flags) \
    (ZXV_SCREEN_SIZE(mode) + (((flags) & ZXV_SCREEN_F_PALETTE) ? ZXV_SCREEN_PALETTE : 0u))

/* --- La pila (D161) ----------------------------------------------------- */

/* Lo que la pila no ha usado nunca, en bytes: al arrancar, crt0.S marca la
 * RAM libre entre el programa y la pila, y esto cuenta lo que sigue marcado
 * desde abajo. Para saber cuánto margen queda tras jugar un rato (con la
 * pila de siempre; con --stack de elf2zxv.py no vale). Con la biblioteca de
 * C (zxvc.c), desde el final del montón de malloc. En zxvlib.c y zxvc.c. */
#ifndef __ASSEMBLER__
#include <stdint.h>
uint32_t zxv_stack_unused(void);
#endif

/* --- Temporización ------------------------------------------------------ */
#define ZXV_FRAME_HZ            60      /* D81; lo del Spectrum, en cincuentavos */
#define ZXV_CPU_HZ_REF          144000000u

#endif /* ZXV_H */
