#if defined(__APPLE__)
#define NAME(name) _##name
    .section __TEXT,__const
#elif defined(_WIN32)
#define NAME(name) name
    .section .rdata,"dr"
#else
#define NAME(name) name
    .section .rodata
#endif
    .globl NAME(embedded_start)
    .globl NAME(embedded_end)
    .balign 16
NAME(embedded_start):
#ifdef EMBEDDED
    .incbin EMBEDDED
#else
    .incbin "embedded.txt"
#endif
NAME(embedded_end):
    .byte 0
#if defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
