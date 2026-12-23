#include <machine/asm.h>
#include <sys/elf_common.h>
#include "notes.h"

	.section .note.tag,"aGR",%note,.freebsd.noteG,comdat
	.p2align	2
	.4byte		2f-1f
	.4byte		4f-3f
	.4byte		NT_FREEBSD_ABI_TAG
1:	.asciz		NOTE_FREEBSD_VENDOR
2:	.p2align	2
3:	.4byte		__FreeBSD_version
4:

	.section .note.GNU-stack,"",%progbits

#ifdef __aarch64__
GNU_PROPERTY_AARCH64_FEATURE_1_NOTE(GNU_PROPERTY_AARCH64_FEATURE_1_VAL)
#endif
