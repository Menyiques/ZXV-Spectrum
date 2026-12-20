/*
 * ula.h - La memoria y la contención de la ULA, para spectrum.c y para
 * out/z80_fast.c (build.sh lo incluye allí).
 *
 * zmap[p] es lo que se ve en 0x4000 * p, ya restado: la dirección a está en
 * zmap[a >> 14][a]. zcont[p] dice si esa página está contendida (la de
 * 0x4000 siempre; la de 0xC000 en el 128K, con un banco impar).
 *
 * Contención: durante las 192 líneas de la pantalla, en los 128 primeros T
 * de cada línea, un acceso a memoria contendida que empieza en el T t
 * espera 6, 5, 4, 3, 2, 1, 0, 0 T según (t - ula_start) mod 8. ula_start
 * es 14335 en el 48K y 14361 en el 128K (con la interrupción en el T 0).
 */
#ifndef ULA_H
#define ULA_H
#include <stdint.h>

extern uint8_t *zmap[4];
extern uint8_t zcont[4];
extern uint32_t ula_start, ula_line, ula_len, ula_recip;

static inline int ula_delay(int t)
{
    uint32_t d = (uint32_t)(t - (int)ula_start);
    if (d >= ula_len) return 0;
    uint32_t pos = d - ((d * ula_recip) >> 24) * ula_line;   /* d mod ula_line */
    if (pos >= 128) return 0;
    return (int)((0x00123456u >> ((pos & 7) * 4)) & 15);
}

#endif
