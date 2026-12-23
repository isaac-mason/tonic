.text
.macro entry name
.globl \name
.type \name, %function
\name: .quad 0
.endm

entry _Unwind_DeleteException
entry _Unwind_Find_FDE
entry _Unwind_ForcedUnwind
entry _Unwind_GetGR
entry _Unwind_GetIP
entry _Unwind_GetLanguageSpecificData
entry _Unwind_GetRegionStart
entry _Unwind_GetTextRelBase
entry _Unwind_GetDataRelBase
entry _Unwind_RaiseException
entry _Unwind_Resume
entry _Unwind_SetGR
entry _Unwind_SetIP
entry _Unwind_FindEnclosingFunction
entry _Unwind_GetCFA
entry _Unwind_Backtrace
entry _Unwind_Resume_or_Rethrow
entry __gcc_personality_v0
entry _Unwind_GetIPInfo

#ifdef __aarch64__
#define FRAME GLIBC_2.0
#else
#define FRAME GCC_3.0
#endif

.macro versioned name, version
entry \name
.symver \name, \name\()@@@\version
.endm

versioned __register_frame, FRAME
versioned __register_frame_info, FRAME
versioned __register_frame_info_table, FRAME
versioned __register_frame_table, FRAME
versioned __deregister_frame, FRAME
versioned __deregister_frame_info, FRAME
versioned __register_frame_info_bases, GCC_3.0
versioned __register_frame_info_table_bases, GCC_3.0
versioned __deregister_frame_info_bases, GCC_3.0
