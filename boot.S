/* Minimal cartridge startup. All code and constants reside in ROM. */
        .cpu 68000
        .section .vectors,"a"
        .long 0x00fffffc, _start
        .rept 26
        .long exception
        .endr
        .long hblank_irq
        .long exception
        .long vblank_irq
        .rept 33
        .long exception
        .endr
        .section .header,"a"
        .ascii "SEGA MEGA DRIVE "
        .ascii "(C) 2026        "
        .ascii "RAYCASTER                                       "
        .ascii "RAYCASTER                                       "
        .ascii "GM 00000000-00"
        .word 0
        .ascii "J               "
        .long 0, __rom_end-1, 0x00ff0000, 0x00ffffff
        .fill 12,1,0x20
        .fill 12,1,0x20
        .ascii "                                        "
        .ascii "JUE             "
        .section .text.start,"ax"
        .globl _start
_start:
        move.w #0x2700,%sr
        move.b 0xa10001,%d0
        andi.b #15,%d0
        beq.s 1f
        move.l #0x53454741,0xa14000
1:      lea __bss_start,%a0
        lea __bss_end,%a1
2:      cmpa.l %a1,%a0
        bcc.s 3f
        clr.b (%a0)+
        bra.s 2b
3:      jsr game_main
exception:
        bra.s exception
/* These BSS diagnostics are also safe in the legacy DDA build, where H-Int
   stays disabled. Main code arms only after programming all DMA registers,
   then touches no VDP ports until the handler clears portal_dma_pending. */
        .comm portal_dma_pending,2,2
        .comm portal_dma_begin_hv,2,2
        .comm portal_dma_end_hv,2,2
        .comm portal_dma_transfers,2,2
hblank_irq:
        tst.w portal_dma_pending
        beq.s 4f
        move.l %d0,-(%sp)
        move.w 0xc00008,portal_dma_begin_hv
        move.w #0x8134,0xc00004   /* DMA/V-Int on, display off (V28). */
        move.l #0x40200080,0xc00004 /* RAM -> VRAM tile 1. CPU stalls for DMA. */
5:      move.w 0xc00004,%d0
        btst #1,%d0
        bne.s 5b
        move.w 0xc00008,portal_dma_end_hv
        move.w #0x8174,0xc00004   /* Restore display before the next frame. */
        addq.w #1,portal_dma_transfers
        clr.w portal_dma_pending
        .globl portal_dma_done
portal_dma_done:
        move.l (%sp)+,%d0
4:      rte
vblank_irq:
        addq.w #1,vblank_ticks
        rte
        .section .text,"ax"
        .globl __mulsi3
__mulsi3:
        move.l %d2,-(%sp)
        move.l 8(%sp),%d0
        move.l 12(%sp),%d1
        move.l %d0,%a0
        swap %d0
        mulu.w %d1,%d0
        swap %d1
        move.l %a0,%a1
        move.l %a1,%d2
        mulu.w %d1,%d2
        add.w %d2,%d0
        swap %d0
        clr.w %d0
        swap %d1
        move.l %a0,%d2
        mulu.w %d1,%d2
        add.l %d2,%d0
        move.l (%sp)+,%d2
        rts
        .section .note.GNU-stack,"",@progbits
