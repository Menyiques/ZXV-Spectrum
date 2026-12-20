# Prueba de velocidad: Spectrum 48K en ZX-V (20-12-2026)

Programa nativo de ZX-V (`build.sh` → `out/zxvz80.zxv`) con el núcleo Z80
de ZXC (`z80.c`, `z80.h`: código propio, exacto al ciclo de máquina).
Necesita `48.rom` en la unidad actual de la máquina (no va con el
programa). Arranca la ROM, teclea
`10 FOR I=1 TO 700: PRINT "Z";: NEXT I: CLS : GOTO 10`, `RUN`, y mide.

Resultado en el simulador del PC (modelo de ciclos del Hazard3, a un 0,2 %
de la máquina real): `resultado-pc.txt`.

| | ciclos de ZX-V por T del Z80 | % de ZX-V para 3,5 MHz |
|---|---|---|
| A, bus por punteros (ZXC tal cual) | 18,3 | 44 % |
| B, memoria en línea | 15,3 | 37 % |
| Pantalla entera al modo 0, 50 veces/s | — | 5,5 % |

El límite es 41 ciclos por T. Sin contención de la ULA ni sonido todavía.
