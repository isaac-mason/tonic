#include "mingw_implibs.h"

#include "driver.h"
#include "llvm/BinaryFormat/COFF.h"
#include "llvm/Object/COFFImportFile.h"
#include "llvm/Object/COFFModuleDefinition.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"

#include <map>
#include <sstream>

const char *const mingwAlwaysLinkedLibraries[] = {
    "api-ms-win-crt-conio-l1-1-0",
    "api-ms-win-crt-convert-l1-1-0",
    "api-ms-win-crt-environment-l1-1-0",
    "api-ms-win-crt-filesystem-l1-1-0",
    "api-ms-win-crt-heap-l1-1-0",
    "api-ms-win-crt-locale-l1-1-0",
    "api-ms-win-crt-math-l1-1-0",
    "api-ms-win-crt-multibyte-l1-1-0",
    "api-ms-win-crt-private-l1-1-0",
    "api-ms-win-crt-process-l1-1-0",
    "api-ms-win-crt-runtime-l1-1-0",
    "api-ms-win-crt-stdio-l1-1-0",
    "api-ms-win-crt-string-l1-1-0",
    "api-ms-win-crt-time-l1-1-0",
    "api-ms-win-crt-utility-l1-1-0",
    "advapi32",
    "kernel32",
    "ntdll",
    "shell32",
    "user32",
};
const unsigned mingwAlwaysLinkedLibraryCount = sizeof mingwAlwaysLinkedLibraries / sizeof mingwAlwaysLinkedLibraries[0];

namespace {

bool fileExists(const std::string &path) {
    return llvm::sys::fs::exists(path);
}

std::string architectureDirectory(const Target &target) {
    return target.arch == Arch::Aarch64 ? "libarm64" : "lib64";
}

bool findDefinition(const Target &target, const Sysroot &sysroot, const std::string &name, std::string &path) {
    std::string base = sysroot.libc + "/mingw";
    std::string candidates[] = {
        base + "/" + architectureDirectory(target) + "/" + name + ".def",
        base + "/lib-common/" + name + ".def",
        base + "/lib-common/" + name + ".def.in",
    };
    for (const std::string &candidate : candidates) {
        if (fileExists(candidate)) {
            path = candidate;
            return true;
        }
    }
    return false;
}

std::map<std::string, std::vector<std::string>> mergedLibraries(const Sysroot &sysroot) {
    std::map<std::string, std::vector<std::string>> merged;
    auto buffer = llvm::MemoryBuffer::getFile(sysroot.libc + "/mingw/merged-import-libs.txt");
    if (!buffer) {
        return merged;
    }
    std::istringstream lines((*buffer)->getBuffer().str());
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string name;
        words >> name;
        if (name.empty()) {
            continue;
        }
        std::string part;
        while (words >> part) {
            merged[name].push_back(part);
        }
    }
    return merged;
}

std::vector<std::string> definitionNames(const Sysroot &sysroot, const std::string &name) {
    std::map<std::string, std::vector<std::string>> merged = mergedLibraries(sysroot);
    auto found = merged.find(name);
    if (found != merged.end()) {
        return found->second;
    }
    return {name};
}

}

bool mingwImportLibraryAvailable(const Target &target, const Sysroot &sysroot, const std::string &name) {
    for (const std::string &part : definitionNames(sysroot, name)) {
        std::string path;
        if (!findDefinition(target, sysroot, part, path)) {
            return false;
        }
    }
    return true;
}

bool generateMingwImportLibrary(PieceSession &, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &directory, const std::string &name, std::vector<std::string> &paths, std::string &error) {
    using namespace llvm;
    using namespace llvm::object;

    COFF::MachineTypes machine = target.arch == Arch::Aarch64 ? COFF::IMAGE_FILE_MACHINE_ARM64 : COFF::IMAGE_FILE_MACHINE_AMD64;

    std::vector<std::string> parts = definitionNames(sysroot, name);
    for (size_t index = 0; index < parts.size(); index++) {
        std::string definition;
        if (!findDefinition(target, sysroot, parts[index], definition)) {
            error = "no definition file for '" + parts[index] + "'";
            return false;
        }
        std::string source = definition;
        if (StringRef(definition).ends_with(".def.in")) {
            source = directory + "/" + parts[index] + ".def";
            if (runCompiler(compiler, {"-target", target.name, "-w", "-E", "-P", "-x", "c", "-I", sysroot.libc + "/mingw/def-include", definition, "-o", source}) != 0) {
                error = "unable to preprocess " + definition;
                return false;
            }
        }

        auto buffer = MemoryBuffer::getFile(source);
        if (!buffer) {
            error = "unable to read " + source;
            return false;
        }
        Expected<COFFModuleDefinition> parsed = parseCOFFModuleDefinition(**buffer, machine, true, true);
        if (!parsed) {
            error = definition + ": " + toString(parsed.takeError());
            return false;
        }
        std::vector<COFFShortExport> exports;
        for (COFFShortExport &exported : parsed->Exports) {
            if (!exported.ExtName.empty()) {
                exported.Name = exported.ExtName;
                exported.ExtName.clear();
            }
            if (exported.ImportName.empty() && !StringRef(exported.Name).starts_with("?")) {
                size_t at = StringRef(exported.Name).find('@', 1);
                exported.Name = exported.Name.substr(0, at);
            }
            exports.push_back(std::move(exported));
        }

        std::string dllName = parsed->OutputFile.empty() ? parts[index] + ".dll" : parsed->OutputFile;
        std::string path = directory + "/" + parts[index] + ".lib";
        if (Error failure = writeImportLibrary(dllName, path, exports, machine, true)) {
            error = definition + ": " + toString(std::move(failure));
            return false;
        }
        paths.push_back(path);
        if (parts.size() == 1 && parts[0] != name) {
            std::string alias = directory + "/" + name + ".lib";
            if (std::error_code failure = llvm::sys::fs::copy_file(path, alias)) {
                error = "unable to write " + alias + ": " + failure.message();
                return false;
            }
        }
    }
    return true;
}
