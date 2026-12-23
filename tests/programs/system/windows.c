#include <windows.h>
#include <winternl.h>
#include <direct.h>
#include <dirent.h>
#include <fcntl.h>
#include <intrin.h>
#include <io.h>
#include <process.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static volatile LONG word;
static volatile LONG attached;
static _Thread_local int local = 5;
static SRWLOCK lock = SRWLOCK_INIT;

__declspec(dllexport) int exported_by_name(void) { return 41; }

static void NTAPI notified(void *module, DWORD reason, void *reserved) {
    (void)module;
    (void)reserved;
    if (reason == DLL_THREAD_ATTACH) InterlockedIncrement(&attached);
}
__attribute__((section(".CRT$XLB"), used)) const PIMAGE_TLS_CALLBACK notified_entry = notified;

static DWORD WINAPI wake(void *result) {
    *(int *)result = local;
    AcquireSRWLockExclusive(&lock);
    InterlockedExchange(&word, 1);
    ReleaseSRWLockExclusive(&lock);
    WakeByAddressAll((void *)&word);
    return 7;
}

int main(void) {
    int seen = 0;
    LONG zero = 0;
    DWORD code;
    local = 6;
    HANDLE thread = CreateThread(0, 0, wake, &seen, 0, 0);
    if (!thread) return 1;
    while (!word) WaitOnAddress(&word, &zero, sizeof zero, INFINITE);
    if (WaitForSingleObject(thread, INFINITE) || !GetExitCodeThread(thread, &code) || code != 7) return 2;
    if (seen != 5 || local != 6 || attached < 1) return 3;

    HANDLE job = CreateJobObjectW(0, 0);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) return 4;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(0, 1, 0, &size);
    STARTUPINFOEXW startup = {.StartupInfo.cb = sizeof startup};
    startup.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, size);
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size)) return 5;
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof job, 0, 0)) return 6;
    PROCESS_INFORMATION process;
    wchar_t line[] = L"cmd.exe /c exit 9";
    if (!CreateProcessW(0, line, 0, 0, FALSE, EXTENDED_STARTUPINFO_PRESENT, 0, 0, &startup.StartupInfo, &process)) return 7;
    if (WaitForSingleObject(process.hProcess, INFINITE) || !GetExitCodeProcess(process.hProcess, &code) || code != 9) return 8;

#if defined(__x86_64__)
    static const unsigned char bytes[] = {0xb8, 42, 0, 0, 0, 0xc3};
#else
    static const uint32_t bytes[] = {0x52800540, 0xd65f03c0};
#endif
    unsigned char *page = VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD old;
    if (!page) return 9;
    memcpy(page, bytes, sizeof bytes);
    RUNTIME_FUNCTION *function = (RUNTIME_FUNCTION *)(page + 1024);
    memset(function, 0, sizeof *function);
#if defined(__x86_64__)
    page[2048] = 1;
    function->EndAddress = sizeof bytes;
    function->UnwindData = 2048;
#else
    function->UnwindData = 1 | (sizeof bytes / 4) << 2;
#endif
    if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old) || !FlushInstructionCache(GetCurrentProcess(), page, 4096)) return 10;
    if (((int (*)(void))page)() != 42) return 11;
    if (!RtlAddFunctionTable(function, 1, (uintptr_t)page)) return 12;
    DWORD64 base;
    if (RtlLookupFunctionEntry((uintptr_t)page, &base, 0) != function || base != (uintptr_t)page) return 13;
    if (!RtlDeleteFunctionTable(function)) return 14;

    PROCESS_BASIC_INFORMATION basic;
    if (NtQueryInformationProcess(GetCurrentProcess(), ProcessBasicInformation, &basic, sizeof basic, 0) || !basic.PebBaseAddress) return 15;
    wchar_t build[32];
    DWORD length = sizeof build;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", RRF_RT_REG_SZ, 0, build, &length)) return 16;

    char folder[] = "system-folder";
    struct stat information;
    if (_mkdir(folder) || stat(folder, &information) || !S_ISDIR(information.st_mode)) return 17;
    DIR *directory = opendir(folder);
    if (!directory || !readdir(directory) || closedir(directory) || rmdir(folder)) return 18;
    int ends[2];
    char text[4] = {0};
    if (_pipe(ends, 256, _O_BINARY) || write(ends[1], "ab\n", 3) != 3 || read(ends[0], text, 3) != 3 || strcmp(text, "ab\n")) return 19;

    int (*found)(void) = (int (*)(void))(void *)GetProcAddress(GetModuleHandleW(0), "exported_by_name");
    if (!found || found() != 41) return 20;
    printf("system passed\n");
    return 0;
}
