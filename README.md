# ZXV-Spectrum: un Spectrum 48K y 128K en ZX-V

Programa nativo de [ZX-V](https://github.com/cronomantic/ZX-V) (`spectrum.zxv`)
que funciona en cualquier ZX-V (la máquina de las dos Pico 2, el emulador
oficial o [ZXV-Pi](https://github.com/Menyiques/ZXV-Pi), donde se ha probado
en una Raspberry Pi 3B). Se baja ya compilado de la página de
[releases](https://github.com/Menyiques/ZXV-Spectrum/releases). El Z80 es el
núcleo de ZXC (`z80.c`, `z80.h`: código propio, exacto al ciclo de máquina),
compilado con la memoria en línea, paginada y con la contención de la ULA
(`build.sh` hace `out/z80_fast.c`; los tiempos de la ULA están en `ula.h`).

**Las ROM del Spectrum no van con el programa**: hay que poner en la misma
carpeta que `spectrum.zxv` `48.rom` (16 KB), `128.rom` (32 KB: la del
editor y la del BASIC de 48K, en ese orden) o las dos. Con solo `128.rom`,
el 48K usa su segunda mitad.

## Uso

1. Copia `spectrum.zxv`, las ROM y tus `.tap`, `.tzx`, `.z80` o `.sna` en una
   carpeta de la tarjeta (en ZXV-Pi, la carpeta `zxv`).
2. En el BASIC de ZX-V: `LOAD "spectrum"`.
3. Sale el selector: flechas para elegir, Enter para abrir, Retroceso para
   subir de carpeta, una letra para saltar, **F2** para cambiar entre 48K y
   128K (con las dos ROM). Esc va al BASIC del Spectrum.

Los `.z80` y `.sna` eligen el modelo solos. Las cintas (`.tap`, `.tzx`) se
cargan en el modelo que diga el selector: en el 48K se teclea `LOAD ""`, en
el 128K se pulsa Enter en el menú (Tape Loader). La cinta anda sola cuando
un cargador la lee y se para cuando deja de hacerlo; F5 la rebobina.

Durante el juego: **F1** el selector (Esc vuelve al juego), **F5**
reiniciar, **F10** volver al BASIC de ZX-V. Teclado como en ZX-V (Shift =
CAPS SHIFT, Ctrl = SYMBOL SHIFT, Esc = BREAK, cursores = CAPS SHIFT + 5–8)
y el mando 1 como Kempston.

## Qué hace (fase 5, 20-12-2026)

- 50 imágenes por segundo: 5 de cada 6 VBLANK de ZX-V (entre medias, la CPU
  de ZX-V queda parada). 69.888 T por imagen en el 48K y 70.908 en el 128K.
- 128K: los 8 bancos de RAM (en la VRAM oculta de ZX-V), el puerto 0x7FFD
  (banco en 0xC000, ROM, pantalla sombra del banco 7 y bloqueo) y el AY.
- Contención de la ULA como en ZXC: en cada acceso a la memoria contendida
  (0x4000-0x7FFF, y en el 128K los bancos impares en 0xC000), en los ciclos
  internos con esa dirección en el bus y en la E/S (los cuatro patrones).
  El bus flotante: los puertos que nadie contesta dan lo que la ULA lee de
  la pantalla en ese momento.
- Pantalla por línea: cada línea se toma cuando el haz llega a ella, así que
  los efectos multicolor (Nirvana, BIFROST) y las rayas del borde salen
  bien. Se dibuja en la página oculta de ZX-V y se cambia de página al
  acabar la imagen; el borde de cada una de las 240 líneas va por la tabla
  por línea de ZX-V.
- Cintas: `.tap` y `.tzx`. Un generador de pulsos lleva la señal de EAR
  (bloques 0x10 normal, 0x11 turbo, 0x12 tono, 0x13 pulsos, 0x14 datos,
  0x15 grabación directa, 0x18 CSW en RLE, 0x19 generalizado, 0x20 pausa y
  parada, 0x23 salto, 0x24/0x25 bucle, 0x26/0x27 llamadas, 0x2A parada en
  48K, 0x2B nivel; los de texto se saltan), hasta 8192 bloques. Cuando se
  llama a LD-BYTES de la ROM con un bloque normal delante, se carga al
  instante: entrando por 0x0556 o por 0x0562 (tras el DI, como hacen las
  demos que siguen con música mientras cargan, por ejemplo Bad Apple 2). Los
  cargadores propios leen los pulsos.
- La cinta se pone en marcha cuando el programa lee EAR como un cargador
  (el mismo IN repetido enseguida con el contador B cambiando de uno en uno)
  y se para tras un segundo sin hacerlo, en un bloque de parada o al final.
  Mientras anda, la emulación va tan deprisa como puede, sin sonido (en el
  simulador del PC, unas 1,2 veces; en la Pi, varias veces más), y el bucle
  de muestreo de la ROM y sus copias se saltan de golpe hasta el flanco
  siguiente.
- `.z80` (versiones 1, 2 y 3, de 48K y 128K) y `.sna` (48K y 128K).
- Beeper (bit 4 del puerto 0xFE) por los canales de muestras 8-11 de ZX-V.
  Cada imagen del Spectrum (20 ms) son 960 muestras de 48 kHz, cada una con
  la parte de su tiempo en que el altavoz estuvo arriba: los cambios muy
  rápidos (efectos por anchura de pulso) salen como niveles intermedios,
  sin perderse. Se suben a un anillo de 0,5 s en la memoria de sonido, por
  delante de lo que suena, sin esperar nunca a la subida anterior: lo que
  se ha juntado se sube de una vez cuando ha acabado. Una subida tarda en
  la placa unos 50 ms con el firmware de la 1.1.0 de ZX-V (y unos 20 con
  el siguiente), así que al arrancar se mide y el adelanto es el doble más
  10 ms: unos 110 ms con la 1.1.0, unos 50 con el siguiente.
- AY (128K): al primer AY de ZX-V, que es el mismo chip con el mismo reloj,
  por la cola con marca de tiempo: cada escritura suena a la hora de su
  T-estado, en la misma escala que el beeper.

Probado en el simulador del PC:
- lo de la fase 4: el BASIC de los dos modelos, Mario Bros Game & Watch, la
  demo de efectos del AY en 128K, snapshots de prueba y los tonos exactos;
- un TZX de prueba con un bloque de cada tipo de datos (0x11, 0x12+0x13+0x14,
  0x19 y 0x15) leído pulso a pulso por la ROM: la misma pantalla que con el
  TAP de bloques normales;
- un cargador turbo propio en RAM con pulsos a la mitad de los de la ROM:
  la pantalla llega exacta, byte a byte;
- multicolor: una prueba que cambia el borde y un atributo en cada línea, y
  las demos de Nirvana y BIFROST;
- juegos y demos: Ringo (128K, baja resolución multicolor), DreamWalker:
  Alter Ego 2 y Stormfinch (Nirvana) y Bad Apple 2 (128K, 4352 bloques
  cargados mientras suena la música).

Con un juego de 48K en marcha la emulación cuesta un 20 % más que en la
fase 4 por la contención.

Falta: probarlo con cargadores turbo de juegos reales (Speedlock, Alkatraz...),
el bloque 0x18 con compresión Z-RLE y los formatos PZX y CSW sueltos.

## Velocidad

`velocidad/` es la prueba previa: 15,3 ciclos de ZX-V por ciclo del Z80
(37 % de ZX-V para 3,5 MHz) y 5,5 % más por redibujar la pantalla.

## Compilar

Hace falta `riscv64-unknown-elf-gcc` (en Windows, el de MSYS2 en
`C:\msys64\mingw64`, que `build.sh` pone en el PATH) y Python 3:

    sh build.sh

Sale `out/spectrum.zxv`. `sdk/` es la parte del SDK de ZX-V que hace falta
(`crt0.S`, `zxv.ld`, `zxv.h` y `zxv_api.h`), copiada del repositorio de
ZX-V; `tools/mkzxv.py` hace el `.zxv` a partir del ELF.

## Licencia

ZXV-Spectrum se publica con la licencia **GPL 3** (`LICENSE`). El SDK de
ZX-V (`sdk/`) es MIT, © Cronomantic (`sdk/LICENSE`). No incluye ninguna ROM:
ni las del Spectrum (© Amstrad) ni la de ZX-V.
