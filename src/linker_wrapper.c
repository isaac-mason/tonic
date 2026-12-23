#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#define PATH_CAPACITY 32768
#define COMMAND_CAPACITY 32767
#define COMMAND_START L"tonic "

static wchar_t module[PATH_CAPACITY];
static wchar_t long_module[PATH_CAPACITY];
static wchar_t compiler[PATH_CAPACITY + 16];
static wchar_t command[COMMAND_CAPACITY];
static wchar_t command_file[PATH_CAPACITY + 16];
static wchar_t words[COMMAND_CAPACITY];
static char text[3 * (PATH_CAPACITY + COMMAND_CAPACITY)];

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
    fprintf(stderr, "tonic: %s (error %lu)\n", what, GetLastError());
    return 1;
}

static int read_command(void) {
    FILE *file = _wfopen(command_file, L"rb");
    if (!file) {
        return 0;
    }
    size_t length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = 0;
    char *line = strchr(text, '\n');
    if (!line) {
        return -1;
    }
    *line++ = 0;
    text[strcspn(text, "\r")] = 0;
    line[strcspn(line, "\r\n")] = 0;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, compiler, PATH_CAPACITY) ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, words, COMMAND_CAPACITY)) {
        return -1;
    }
    return 1;
}

int main(void) {
    DWORD length = GetModuleFileNameW(NULL, module, PATH_CAPACITY);
    if (length == 0 || length >= PATH_CAPACITY) {
        return fail("cannot find its own path");
    }
    length = GetLongPathNameW(module, long_module, PATH_CAPACITY);
    wchar_t *path = length > 0 && length < PATH_CAPACITY ? long_module : module;
    wchar_t *name = file_name(path);
    size_t name_length = wcslen(name);
    if (name_length > 4 && _wcsicmp(name + name_length - 4, L".exe") == 0) {
        name_length -= 4;
        name[name_length] = 0;
    }
    _wcslwr(name);
    wcscpy(command_file, path);
    wcscat(command_file, L".command");
    int found = read_command();
    if (found < 0) {
        SetLastError(ERROR_BAD_FORMAT);
        return fail("cannot read the .command file beside it");
    }
    const wchar_t *first = found ? words : name;

    const wchar_t *arguments = after_program(GetCommandLineW());
    if (wcslen(COMMAND_START) + wcslen(first) + wcslen(arguments) >= COMMAND_CAPACITY) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return fail("the command line is too long");
    }
    wcscpy(command, COMMAND_START);
    wcscat(command, first);
    wcscat(command, arguments);

    if (!found) {
        wcscpy(compiler, module);
        wcscpy(file_name(compiler), L"tonic.exe");
    }

    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(compiler, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        return fail(found ? "cannot run the program its .command file names" : "cannot run the tonic.exe beside it");
    }
    DWORD status;
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &status)) {
        return fail("cannot wait for tonic.exe");
    }
    ExitProcess(status);
}
