#include <stdio.h>
#include <wchar.h>
#include <windows.h>

#define PATH_CAPACITY 32768
#define COMMAND_CAPACITY 32767
#define COMMAND_START L"tonic "

static wchar_t module[PATH_CAPACITY];
static wchar_t long_module[PATH_CAPACITY];
static wchar_t compiler[PATH_CAPACITY + 16];
static wchar_t command[COMMAND_CAPACITY];

static wchar_t *file_name(wchar_t *path) {
    wchar_t *name = path;
    for (wchar_t *at = path; *at; at++) {
        if (*at == L'\\' || *at == L'/') {
            name = at + 1;
        }
    }
    return name;
}

static const wchar_t *after_program(const wchar_t *line) {
    int quoted = 0;
    while (*line && (quoted || (*line != L' ' && *line != L'\t'))) {
        if (*line++ == L'"') {
            quoted = !quoted;
        }
    }
    return line;
}

static int fail(const char *what) {
    fprintf(stderr, "tonic linker: %s (error %lu)\n", what, GetLastError());
    return 1;
}

int main(void) {
    DWORD length = GetModuleFileNameW(NULL, module, PATH_CAPACITY);
    if (length == 0 || length >= PATH_CAPACITY) {
        return fail("cannot find its own path");
    }
    length = GetLongPathNameW(module, long_module, PATH_CAPACITY);
    wchar_t *name = file_name(length > 0 && length < PATH_CAPACITY ? long_module : module);
    size_t name_length = wcslen(name);
    if (name_length > 4 && _wcsicmp(name + name_length - 4, L".exe") == 0) {
        name_length -= 4;
        name[name_length] = 0;
    }
    _wcslwr(name);

    const wchar_t *arguments = after_program(GetCommandLineW());
    if (wcslen(COMMAND_START) + name_length + wcslen(arguments) >= COMMAND_CAPACITY) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return fail("the command line is too long");
    }
    wcscpy(command, COMMAND_START);
    wcscat(command, name);
    wcscat(command, arguments);

    wcscpy(compiler, module);
    wcscpy(file_name(compiler), L"tonic.exe");

    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(compiler, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        return fail("cannot run the tonic.exe beside it");
    }
    DWORD status;
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &status)) {
        return fail("cannot wait for tonic.exe");
    }
    ExitProcess(status);
}
