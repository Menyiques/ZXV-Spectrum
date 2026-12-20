# ZXV-Spectrum: un Spectrum 48K en ZX-V

Programa nativo de ZX-V (`spectrum.zxv`) que funciona en cualquier ZX-V
(la máquina de las dos Pico 2, el emulador oficial o ZXV-Pi). El Z80 es el
núcleo de ZXC (`z80.c`, `z80.h`: código propio, exacto al ciclo de máquina),
compilado con la memoria en línea (`build.sh` hace `out/z80_fast.c`).

**La ROM del Spectrum no va con el programa**: hay que poner `48.rom` (16 KB)
en la misma carpeta que `spectrum.zxv`.

## Uso

1. Copia `spectrum.zxv`, `48.rom` y tus `.tap`, `.z80` o `.sna` en una
   carpeta de la tarjeta (en ZXV-Pi, la carpeta `zxv`).
2. En el BASIC de ZX-V: `LOAD "spectrum"`.
3. Sale el selector: flechas para elegir, Enter para abrir, Retroceso para
   subir de carpeta, una letra para saltar. Esc va al BASIC del Spectrum.

Durante el juego: **F1** el selector, **F5** reiniciar, **F10** volver al
BASIC de ZX-V. Teclado como en ZX-V (Shift = CAPS SHIFT, Ctrl = SYMBOL
SHIFT, Esc = BREAK, cursores = CAPS SHIFT + 5–8) y el mando 1 como Kempston.

## Qué hace (fase 2, 20-12-2026)

- 50 imágenes por segundo: 5 de cada 6 VBLANK de ZX-V (entre medias, la CPU
  de ZX-V queda parada).
- Pantalla: bitmap y atributos al modo 0 (256×192), parpadeo y borde (un
  color por imagen).
- `.tap`: trampa en LD-BYTES de la ROM (0x0556): carga al instante con
  `LOAD ""`, que se teclea solo. Solo cargadores normales de la ROM.
- `.z80` (versiones 1, 2 y 3, de 48K) y `.sna` (48K).

Probado en el simulador del PC y en QEMU con el kernel de ZXV-Pi: el BASIC
(`PRINT 2+2`), un `.tap` (Mario Bros Game & Watch) y snapshots de prueba
(SNA, Z80 v1 comprimido y Z80 v3). Con un juego en marcha usa unos 73 M de
los 144 M ciclos por segundo de ZX-V.

Falta: sonido (beeper y AY: fase 3), 128K (fase 4), TZX y cargadores
turbo, contención de la ULA y efectos de borde por línea.

## Velocidad

`velocidad/` es la prueba previa: 15,3 ciclos de ZX-V por ciclo del Z80
(37 % de ZX-V para 3,5 MHz) y 5,5 % más por redibujar la pantalla.
