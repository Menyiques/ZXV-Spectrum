# ZXV-Spectrum: un Spectrum 48K y 128K en ZX-V

Programa nativo de ZX-V (`spectrum.zxv`) que funciona en cualquier ZX-V
(la máquina de las dos Pico 2, el emulador oficial o ZXV-Pi). El Z80 es el
núcleo de ZXC (`z80.c`, `z80.h`: código propio, exacto al ciclo de máquina),
compilado con la memoria en línea y paginada (`build.sh` hace
`out/z80_fast.c`).

**Las ROM del Spectrum no van con el programa**: hay que poner en la misma
carpeta que `spectrum.zxv` `48.rom` (16 KB), `128.rom` (32 KB: la del
editor y la del BASIC de 48K, en ese orden) o las dos. Con solo `128.rom`,
el 48K usa su segunda mitad.

## Uso

1. Copia `spectrum.zxv`, las ROM y tus `.tap`, `.z80` o `.sna` en una
   carpeta de la tarjeta (en ZXV-Pi, la carpeta `zxv`).
2. En el BASIC de ZX-V: `LOAD "spectrum"`.
3. Sale el selector: flechas para elegir, Enter para abrir, Retroceso para
   subir de carpeta, una letra para saltar, **F2** para cambiar entre 48K y
   128K (con las dos ROM). Esc va al BASIC del Spectrum.

Los `.z80` y `.sna` eligen el modelo solos. Los `.tap` se cargan en el
modelo que diga el selector: en el 48K se teclea `LOAD ""`, en el 128K se
pulsa Enter en el menú (Tape Loader).

Durante el juego: **F1** el selector (Esc vuelve al juego), **F5**
reiniciar, **F10** volver al BASIC de ZX-V. Teclado como en ZX-V (Shift =
CAPS SHIFT, Ctrl = SYMBOL SHIFT, Esc = BREAK, cursores = CAPS SHIFT + 5–8)
y el mando 1 como Kempston.

## Qué hace (fase 4, 20-12-2026)

- 50 imágenes por segundo: 5 de cada 6 VBLANK de ZX-V (entre medias, la CPU
  de ZX-V queda parada). 69.888 T por imagen en el 48K y 70.908 en el 128K.
- 128K: los 8 bancos de RAM (en la VRAM oculta de ZX-V), el puerto 0x7FFD
  (banco en 0xC000, ROM, pantalla sombra del banco 7 y bloqueo) y el AY.
- Pantalla: bitmap y atributos al modo 0 (256×192), parpadeo y borde (un
  color por imagen).
- `.tap`: trampa en LD-BYTES de la ROM de 48K (0x0556): carga al instante.
  Solo cargadores normales de la ROM.
- `.z80` (versiones 1, 2 y 3, de 48K y 128K) y `.sna` (48K y 128K).
- Beeper (bit 4 del puerto 0xFE) por los canales de muestras 8-11 de ZX-V.
  Cada imagen del Spectrum (20 ms) son 960 muestras de 48 kHz, cada una con
  la parte de su tiempo en que el altavoz estuvo arriba: los cambios muy
  rápidos (efectos por anchura de pulso) salen como niveles intermedios,
  sin perderse. Se suben a un anillo de 0,5 s en la memoria de sonido, unos
  30 ms por delante de lo que suena.
- AY (128K): al primer AY de ZX-V, que es el mismo chip con el mismo reloj,
  por la cola con marca de tiempo: cada escritura suena a la hora de su
  T-estado, en la misma escala que el beeper.

Probado en el simulador del PC: el BASIC de los dos modelos, `.tap` en 48K
y en 128K (Mario Bros Game & Watch, una demo de efectos del AY), snapshots
de prueba (SNA de 48K y 128K, Z80 v1 comprimido y v3 de 48K y 128K) y F1 a
mitad de juego. Un tono de beeper y uno del AY salen a la frecuencia exacta
y sin cortes. En la Pi 3B real, el beeper (fase 3). Con un juego de 48K en
marcha usa unos 79 M de los 144 M ciclos por segundo de ZX-V (la paginación
cuesta un 8 %).

Falta: TZX y cargadores turbo, contención de la ULA y efectos de borde por
línea.

## Velocidad

`velocidad/` es la prueba previa: 15,3 ciclos de ZX-V por ciclo del Z80
(37 % de ZX-V para 3,5 MHz) y 5,5 % más por redibujar la pantalla.
