// ****************************************************************************
//
//        PicoDeck — compatibility trampoline at the old recovery base
//
//   Old boot2 images (and older WiFi-module UF2s) jump to 0x100FB000.
//   This stub occupies that address and forwards execution to the new
//   recovery image at __recovery_base (0x100FC000 / 0x101FC000). New boot2
//   builds jump directly to the new recovery base.
//
// ****************************************************************************

    .syntax unified
    .thumb

    .section .recovery_stub_vectors, "a", %progbits
    .align 2
    .word 0x20041000              // initial SP (same as recovery vector[0])
    .word RecoveryStubEntry + 1   // reset entry (Thumb)

    .section .recovery_stub_code, "ax", %progbits
    .align 2
    .thumb_func
    .type RecoveryStubEntry, %function
RecoveryStubEntry:
    ldr r0, =__recovery_base
    ldr r1, =0xE000ED08
    str r0, [r1]                  // VTOR = new recovery vector table
    ldr r0, [r0, #4]              // new recovery reset handler
    bx  r0
    .ltorg
    .size RecoveryStubEntry, . - RecoveryStubEntry
