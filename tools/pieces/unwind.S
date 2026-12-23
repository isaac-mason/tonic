.text
.macro entry name
.globl \name
.type \name, %function
\name: .quad 0
.endm

#ifdef __arm__

entry _Unwind_DeleteException
entry _Unwind_ForcedUnwind
entry _Unwind_GetLanguageSpecificData
entry _Unwind_GetRegionStart
entry _Unwind_GetTextRelBase
entry _Unwind_GetDataRelBase
entry _Unwind_RaiseException
entry _Unwind_Resume
entry _Unwind_GetCFA
entry _Unwind_Resume_or_Rethrow
entry __gcc_personality_v0
entry _Unwind_Complete
entry _Unwind_VRS_Get
entry _Unwind_VRS_Set
entry _Unwind_VRS_Pop
entry __aeabi_unwind_cpp_pr0
entry __aeabi_unwind_cpp_pr1
entry __aeabi_unwind_cpp_pr2
entry __gnu_unwind_frame
entry _Unwind_Backtrace

#else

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

#if defined(__x86_64__)
#define FRAME GCC_3.0
#elif defined(__s390x__) || (defined(__sparc__) && defined(__arch64__))
#define FRAME GLIBC_2.2
#else
#define FRAME GLIBC_2.0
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

#endif
