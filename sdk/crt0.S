/*
 * crt0.S - Entrada de un programa .ZXV.
 *
 * La ROM ya ha cargado la imagen, borrado el BSS y preparado la pila; aquí
 * se borra lo que el programa tenga en la VRAM oculta (ZXV_VRAM0_DATA y
 * ZXV_VRAM1_DATA, D108: no va en el fichero), se apunta tp a las variables
 * de hilo (las de picolibc, zxv.ld), se marca la pila libre para
 * zxv_stack_unused (D161) y se salta a main. Si main vuelve, su valor
 * llega a la ROM (o a USR).
 */
    .section .text.start, "ax"
    .globl _start
_start:
    /* Si hay algo en la VRAM oculta, antes se espera a que acabe de enviarse
     * la imagen de antes de empezar (la del BASIC o la pantalla de carga, que
     * puede ser la página entera): se borra lo que se está enviando. */
    la t0, __vram0_start
    la t1, __vram1_end
    la t2, __vram1_start
    la t3, __vram0_end
    bne t0, t3, 5f
    beq t2, t1, 4f
5:  li t2, 0x2000071C                   /* ZXV_SV_SYSFLAGS: ZXV_SYSF_LINK_BUSY (bit 0) */
6:  lw t3, 0(t2)
    andi t3, t3, 1
    bnez t3, 6b
    la t0, __vram0_start
    la t1, __vram0_end
1:  bgeu t0, t1, 2f
    sw zero, 0(t0)
    addi t0, t0, 4
    j 1b
2:  la t0, __vram1_start
    la t1, __vram1_end
3:  bgeu t0, t1, 4f
    sw zero, 0(t0)
    addi t0, t0, 4
    j 3b
4:  la tp, __tls_base
    /* La pila libre, de detrás del programa (__zxv_end) a 64 bytes por
     * debajo de sp, con 0xA5: lo que siga así no se ha usado nunca
     * (zxv_stack_unused, D161). Unos 1,5 ms con toda la RAM libre. */
    la t0, __zxv_end
    addi t0, t0, 3
    andi t0, t0, -4
    addi t1, sp, -64
    li t2, 0xA5A5A5A5
7:  bgeu t0, t1, 8f
    sw t2, 0(t0)
    sw t2, 4(t0)
    addi t0, t0, 8
    j 7b
8:  tail main
