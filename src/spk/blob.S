// The speaker service ELF (built from service.c by the Makefile), linked into fruityfish.elf.
    .section .rodata
    .balign 16
    .global spk_service_elf
spk_service_elf:
    .incbin SPK_ELF
    .balign 16
