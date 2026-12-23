#include "mingw_implibs.h"

#include "driver.h"
#include "pieces/common.h"

#include "llvm/BinaryFormat/COFF.h"
#include "llvm/Object/COFFImportFile.h"
#include "llvm/Object/COFFModuleDefinition.h"
#include "llvm/Support/CrashRecoveryContext.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Process.h"

#include <algorithm>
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

bool mergedLibraries(const Sysroot &sysroot, std::map<std::string, std::vector<std::string>> &merged, std::string &error) {
    std::string path = sysroot.libc + "/mingw/merged-import-libs.txt";
    auto buffer = llvm::MemoryBuffer::getFile(path);
    if (!buffer) {
        error = "read '" + path + "': " + buffer.getError().message();
        return false;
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
    return true;
}

bool definitionNames(const Sysroot &sysroot, const std::string &name, std::vector<std::string> &names, std::string &error) {
    std::map<std::string, std::vector<std::string>> merged;
    if (!mergedLibraries(sysroot, merged, error)) {
        return false;
    }
    auto found = merged.find(name);
    names = found != merged.end() ? found->second : std::vector<std::string>{name};
    return true;
}

bool writeLibrary(const std::string &dllName, const std::string &path, llvm::ArrayRef<llvm::object::COFFShortExport> exports, llvm::COFF::MachineTypes machine, std::string &error) {
    std::string failure;
    auto fail = [](void *message, const char *reason, bool) {
        *static_cast<std::string *>(message) = reason;
        llvm::sys::Process::Exit(1);
    };
    llvm::ScopedFatalErrorHandler handler(fail, &failure);
    llvm::CrashRecoveryContext::Enable();
    llvm::CrashRecoveryContext recovery;
    bool finished = recovery.RunSafely([&] {
        if (llvm::Error written = llvm::object::writeImportLibrary(dllName, path, exports, machine, true)) {
            failure = toString(std::move(written));
        }
    });
    if (finished && failure.empty()) {
        return true;
    }
    error = "unable to write " + path + ": " + (failure.empty() ? "the import library writer crashed" : failure);
    return false;
}

}

bool mingwImportLibraryAvailable(const Target &target, const Sysroot &sysroot, const std::string &name) {
    std::vector<std::string> parts;
    std::string ignored;
    if (!definitionNames(sysroot, name, parts, ignored)) {
        return false;
    }
    for (const std::string &part : parts) {
        std::string path;
        if (!findDefinition(target, sysroot, part, path)) {
            return false;
        }
    }
    return true;
}

bool generateMingwImportLibrary(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &directory, const std::string &name, std::vector<std::string> &paths, std::string &error) {
    using namespace llvm;
    using namespace llvm::object;
    (void)directory;

    COFF::MachineTypes machine = target.arch == Arch::Aarch64 ? COFF::IMAGE_FILE_MACHINE_ARM64 : COFF::IMAGE_FILE_MACHINE_AMD64;

    std::vector<std::string> parts;
    if (!definitionNames(sysroot, name, parts, error)) {
        return false;
    }
    std::vector<std::string> definitions;
    for (const std::string &part : parts) {
        std::string definition;
        if (!findDefinition(target, sysroot, part, definition)) {
            error = "no definition file for '" + part + "'";
            return false;
        }
        definitions.push_back(definition);
    }

    if (session.dryRun) {
        for (const std::string &part : parts)
            paths.push_back(part + ".lib");
        return true;
    }

    std::string openError;
    if (!openPieceCache(session, sysroot, openError)) {
        error = target.name + ": failed to build " + name + ": " + openError;
        return false;
    }

    std::vector<CacheInput> inputs;
    inputs.push_back(CacheInput::fixedBytes("tonic-mingw-import-v1"));
    inputs.push_back(CacheInput::string(pieceIdentity()));
    inputs.push_back(CacheInput::string(target.name));
    inputs.push_back(CacheInput::string(name));
    inputs.push_back(CacheInput::stringsList(parts));
    bool preprocesses = false;
    for (const std::string &definition : definitions) {
        inputs.push_back(CacheInput::file(definition, 1, false));
        if (StringRef(definition).ends_with(".def.in"))
            preprocesses = true;
    }
    if (preprocesses) {
        std::vector<std::string> entries;
        if (!readDirectory(sysroot.libc + "/mingw/def-include", entries, error))
            return false;
        std::vector<std::string> headers;
        for (const std::string &entry : entries) {
            if (llvm::sys::fs::is_regular_file(entry))
                headers.push_back(entry);
        }
        std::sort(headers.begin(), headers.end());
        for (const std::string &header : headers)
            inputs.push_back(CacheInput::file(header, 1, false));
    }

    CacheBuilder builder = [&](const std::string &workDirectory, CacheBuildResult &result, std::string &builderError) -> bool {
        for (size_t index = 0; index < parts.size(); index++) {
            const std::string &definition = definitions[index];
            std::string preprocessed;
            if (StringRef(definition).ends_with(".def.in")) {
                preprocessed = workDirectory + "/" + parts[index] + ".def";
                if (runCompiler(compiler, {"-target", target.name, "-w", "-E", "-P", "-x", "c", "-I", sysroot.libc + "/mingw/def-include", definition, "-o", preprocessed}) != 0) {
                    if (canWrite(preprocessed, builderError)) {
                        builderError = "unable to preprocess " + definition;
                    }
                    return false;
                }
            }
            {
                std::string source = preprocessed.empty() ? definition : preprocessed;
                auto buffer = MemoryBuffer::getFile(source);
                if (!buffer) {
                    builderError = "unable to read " + source;
                    return false;
                }
                Expected<COFFModuleDefinition> parsed = parseCOFFModuleDefinition(**buffer, machine, true, true);
                if (!parsed) {
                    builderError = definition + ": " + toString(parsed.takeError());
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
                std::string path = workDirectory + "/" + parts[index] + ".lib";
                if (!writeLibrary(dllName, path, exports, machine, builderError)) {
                    return false;
                }
                result.outputs.push_back(parts[index] + ".lib");
                if (parts.size() == 1 && parts[0] != name) {
                    std::string alias = workDirectory + "/" + name + ".lib";
                    if (std::error_code failure = llvm::sys::fs::copy_file(path, alias)) {
                        builderError = "unable to write " + alias + ": " + failure.message();
                        return false;
                    }
                    result.outputs.push_back(name + ".lib");
                }
            }
            if (!preprocessed.empty()) {
                std::error_code removeFailure = llvm::sys::fs::remove(preprocessed);
                if (removeFailure) {
                    builderError = "unable to remove " + preprocessed + ": " + removeFailure.message();
                    return false;
                }
            }
        }
        return true;
    };

    CacheEntry entry;
    std::string buildError;
    if (!session.cache.getOrBuild(inputs, builder, entry, buildError)) {
        error = target.name + ": failed to build " + name + ": " + buildError;
        return false;
    }
    entry.lock.release();
    for (const std::string &part : parts)
        paths.push_back(entry.path(part + ".lib"));
    return true;
}
