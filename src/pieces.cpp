#include "pieces.h"
#include "pieces/common.h"
#include "runtime_exports.h"
#include "strong_symbols.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/raw_ostream.h"

#include <atomic>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <thread>

namespace {

std::string joinPath(const std::string &directory, const std::string &name) {
    if (directory.empty())
        return name;
    if (directory.back() == '/' || directory.back() == '\\')
        return directory + name;
    return directory + "/" + name;
}

std::string expandPlaceholders(const std::string &text, const PieceRecipe &recipe, const std::string &work) {
    std::string result;
    result.reserve(text.size());
    size_t index = 0;
    while (index < text.size()) {
        if (text.compare(index, 6, "@root@") == 0) {
            result += recipe.sourceRoot;
            index += 6;
        } else if (text.compare(index, 6, "@work@") == 0) {
            result += work;
            index += 6;
        } else {
            bool expanded = false;
            for (const PieceDependency &dependency : recipe.dependencies) {
                std::string token = "@" + dependency.name + "@";
                if (text.compare(index, token.size(), token) == 0) {
                    result += dependency.path;
                    index += token.size();
                    expanded = true;
                    break;
                }
            }
            if (!expanded) {
                result.push_back(text[index]);
                ++index;
            }
        }
    }
    return result;
}

bool normalizeRoot(const std::string &root, std::string &normalized, std::string &error) {
    if (!llvm::sys::path::is_absolute(root)) {
        error = "piece source root '" + root + "' is not absolute";
        return false;
    }
    llvm::SmallString<256> value(root);
    std::error_code ec = llvm::sys::fs::make_absolute(value);
    if (ec) {
        error = "resolve piece source root '" + root + "': " + ec.message();
        return false;
    }
    llvm::sys::path::remove_dots(value, true);
    normalized.assign(value.begin(), value.end());
#ifdef _WIN32
    for (char &c : normalized) {
        if (c == '\\')
            c = '/';
    }
#endif
    while (normalized.size() > 1 && normalized.back() == '/')
        normalized.pop_back();
    return true;
}

bool isValidWorkRelativePath(const std::string &path) {
    if (path.empty() || path.front() == '/' || path.back() == '/')
        return false;
    if (path.find_first_of("\\:") != std::string::npos)
        return false;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos)
            end = path.size();
        std::string component = path.substr(start, end - start);
        if (component.empty() || component == "." || component == "..")
            return false;
        start = end + 1;
    }
    return true;
}

bool isValidObjectName(const std::string &name) {
    const std::string workPrefix = "@work@/";
    if (name.compare(0, workPrefix.size(), workPrefix) == 0)
        return isValidWorkRelativePath(name.substr(workPrefix.size()));
    if (name.empty() || name == "." || name == "..")
        return false;
    if (name.find_first_of("/\\:") != std::string::npos)
        return false;
    return true;
}

std::vector<std::string> collectEnvironment() {
#ifdef _WIN32
    static constexpr llvm::StringRef names[] = {
        "PATH", "SystemRoot", "TMP", "TEMP", "USERPROFILE", "LLVM_PROFILE_FILE",
    };
#else
    static constexpr llvm::StringRef names[] = {
        "PATH", "TMPDIR", "TMP", "TEMP", "LLVM_PROFILE_FILE",
        "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH", "DYLD_FALLBACK_LIBRARY_PATH",
    };
#endif
    std::vector<std::string> storage;
    for (llvm::StringRef name : names) {
        if (std::optional<std::string> value = llvm::sys::Process::GetEnv(name))
            storage.push_back(name.str() + "=" + *value);
    }
    storage.push_back("SOURCE_DATE_EPOCH=0");
    return storage;
}

std::string quoteResponseArgument(const std::string &argument) {
    std::string out = "\"";
    for (char c : argument) {
        if (c == '"' || c == '\\')
            out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string joinCommandLine(const std::vector<std::string> &arguments) {
    std::string line;
    for (const std::string &argument : arguments) {
        if (!line.empty())
            line.push_back(' ');
        line += argument;
    }
    return line;
}

std::string failureMessage(const std::vector<std::string> &command, int status, const std::string &errMsg) {
    std::string line = joinCommandLine(command);
    size_t offset = 0;
    size_t characters = 0;
    while (offset < line.size() && characters < 200) {
        unsigned char lead = static_cast<unsigned char>(line[offset]);
        size_t length = 1;
        if ((lead & 0xE0) == 0xC0)
            length = 2;
        else if ((lead & 0xF0) == 0xE0)
            length = 3;
        else if ((lead & 0xF8) == 0xF0)
            length = 4;
        if (offset + length > line.size())
            length = line.size() - offset;
        offset += length;
        ++characters;
    }
    if (offset < line.size()) {
        line.resize(offset);
        line += "...";
    }
    std::string message = line + " (exit status " + std::to_string(status) + ")";
    if (!errMsg.empty())
        message += ": " + errMsg;
    return message;
}

bool runTool(const std::string &tonic, const std::vector<llvm::StringRef> &arguments,
             const std::vector<llvm::StringRef> &environment, const std::vector<std::string> &command,
             const std::string &output, std::string &error) {
    std::string logPath = output + ".log";
    std::optional<llvm::StringRef> redirects[] = {std::nullopt, std::nullopt, llvm::StringRef(logPath)};
    std::string errMsg;
    bool executionFailed = false;
    int status = llvm::sys::ExecuteAndWait(tonic, arguments, std::optional<llvm::ArrayRef<llvm::StringRef>>(environment),
                                           redirects, 0, 0, &errMsg, &executionFailed);
    std::string printed;
    if (auto log = llvm::MemoryBuffer::getFile(logPath, false, true, true))
        printed = (*log)->getBuffer().str();
    llvm::sys::fs::remove(logPath);

    bool succeeded = status == 0 && !executionFailed;
    if (!succeeded && !canWrite(output, error))
        return false;
    if (!printed.empty()) {
        static std::mutex printMutex;
        std::lock_guard<std::mutex> guard(printMutex);
        llvm::errs() << printed;
    }
    if (!succeeded)
        error = failureMessage(command, status, errMsg);
    return succeeded;
}

bool executeCommand(const PieceRunnerOptions &options, const std::string &workDirectory,
                    const std::vector<llvm::StringRef> &environment, std::atomic<size_t> &responseCounter,
                    const std::vector<std::string> &arguments, const std::string &output, std::string &error) {
    if (arguments.empty()) {
        error = "empty piece command";
        return false;
    }
    std::vector<std::string> command;
    command.push_back(options.tonic);
    for (const std::string &argument : arguments)
        command.push_back(argument);

    std::vector<llvm::StringRef> commandRefs;
    commandRefs.reserve(command.size());
    for (const std::string &argument : command)
        commandRefs.push_back(argument);

    bool needsResponse = options.commandLimit != 0 && joinCommandLine(command).size() > options.commandLimit;
    if (!needsResponse)
        needsResponse = !llvm::sys::commandLineFitsWithinSystemLimits(options.tonic, commandRefs);

    std::string responsePath;
    std::vector<std::string> runCommand = command;
    if (needsResponse) {
        size_t index = responseCounter.fetch_add(1);
        responsePath = joinPath(workDirectory, "response-" + std::to_string(index) + ".rsp");
        std::string contents;
        for (size_t i = 1; i < arguments.size(); ++i)
            contents += quoteResponseArgument(arguments[i]) + ' ';
        if (!writeFile(responsePath, contents, error, llvm::sys::fs::OF_Text))
            return false;
        runCommand.clear();
        runCommand.push_back(options.tonic);
        runCommand.push_back(arguments[0]);
        if (arguments[0] == "ar" || arguments[0] == "ld.lld")
            runCommand.push_back("--rsp-quoting=posix");
        runCommand.push_back("@" + responsePath);
    }

    std::vector<llvm::StringRef> runRefs;
    runRefs.reserve(runCommand.size());
    for (const std::string &argument : runCommand)
        runRefs.push_back(argument);

    bool succeeded = runTool(options.tonic, runRefs, environment, command, output, error);
    if (!responsePath.empty())
        llvm::sys::fs::remove(responsePath);
    return succeeded;
}

std::string resolveWorkPath(const std::string &workDirectory, const std::string &expanded) {
    if (llvm::sys::path::is_absolute(expanded))
        return expanded;
    return joinPath(workDirectory, expanded);
}

bool buildRecipe(const PieceRecipe &recipe, const PieceRunnerOptions &options, const std::string &workDirectory,
                 const std::vector<llvm::StringRef> &environment, std::atomic<size_t> &responseCounter,
                 CacheBuildResult &result, std::string &error) {
    const std::string objectDirectory = joinPath(workDirectory, "obj");
    const std::string depDirectory = joinPath(workDirectory, "deps");
    std::error_code ec = llvm::sys::fs::create_directories(objectDirectory);
    if (ec) {
        error = "create directory '" + objectDirectory + "': " + ec.message();
        return false;
    }
    ec = llvm::sys::fs::create_directories(depDirectory);
    if (ec) {
        error = "create directory '" + depDirectory + "': " + ec.message();
        return false;
    }

    for (const std::string &output : recipe.outputs) {
        std::string parent = llvm::sys::path::parent_path(resolveWorkPath(workDirectory, output)).str();
        ec = llvm::sys::fs::create_directories(parent);
        if (ec) {
            error = "create directory '" + parent + "': " + ec.message();
            return false;
        }
    }

    std::atomic<size_t> nextCompile{0};
    std::atomic<bool> failed{false};
    std::mutex errorMutex;
    std::string firstError;
    size_t workerCount = static_cast<size_t>(options.jobs < 1 ? 1 : options.jobs);
    if (workerCount > recipe.compiles.size())
        workerCount = recipe.compiles.size();

    auto compileOne = [&](size_t index, std::string &compileError) -> bool {
        const PieceCompile &compile = recipe.compiles[index];
        std::string source = expandPlaceholders(compile.source, recipe, workDirectory);
        std::string object = expandPlaceholders(compile.object, recipe, workDirectory);
        std::string objectPath = llvm::sys::path::is_absolute(object) ? object : joinPath(objectDirectory, object);
        std::error_code directoryError = llvm::sys::fs::create_directories(llvm::sys::path::parent_path(objectPath));
        if (directoryError) {
            compileError = "create directory '" + llvm::sys::path::parent_path(objectPath).str() +
                           "': " + directoryError.message();
            return false;
        }
        std::string depPath = joinPath(depDirectory, std::to_string(index) + ".d");
        std::vector<std::string> arguments;
        arguments.push_back("cc");
        arguments.push_back("-target");
        arguments.push_back(recipe.target);
        arguments.push_back("-c");
        for (const std::string &flag : compile.flags)
            arguments.push_back(expandPlaceholders(flag, recipe, workDirectory));
        arguments.push_back(source);
        arguments.push_back("-o");
        arguments.push_back(objectPath);
        std::string extension = llvm::sys::path::extension(source).str();
        if (extension != ".s") {
            arguments.push_back("-MD");
            arguments.push_back("-MF");
            arguments.push_back(depPath);
        }
        return executeCommand(options, workDirectory, environment, responseCounter, arguments, objectPath, compileError);
    };

    std::vector<std::thread> workers;
    for (size_t worker = 0; worker < workerCount; ++worker) {
        workers.emplace_back([&] {
            for (;;) {
                if (failed.load())
                    return;
                size_t index = nextCompile.fetch_add(1);
                if (index >= recipe.compiles.size())
                    return;
                std::string compileError;
                if (!compileOne(index, compileError)) {
                    std::lock_guard<std::mutex> guard(errorMutex);
                    if (!failed.load()) {
                        failed.store(true);
                        firstError = compileError;
                    }
                    return;
                }
            }
        });
    }
    for (std::thread &worker : workers)
        worker.join();
    if (failed.load()) {
        error = firstError;
        return false;
    }

    if (!recipe.strongSymbols.empty()) {
        std::vector<std::string> objects;
        for (const PieceCompile &compile : recipe.compiles)
            objects.push_back(objectDirectory + "/" + compile.object);
        if (!makeSymbolsStrong(objects, expandPlaceholders(recipe.strongSymbols, recipe, workDirectory), error))
            return false;
    }

    for (const PieceArchive &archive : recipe.archives) {
        std::string archiveName = expandPlaceholders(archive.name, recipe, workDirectory);
        std::string archivePath = resolveWorkPath(workDirectory, archiveName);
        ec = llvm::sys::fs::create_directories(llvm::sys::path::parent_path(archivePath));
        if (ec) {
            error = "create directory '" + llvm::sys::path::parent_path(archivePath).str() + "': " + ec.message();
            return false;
        }
        std::vector<std::string> arguments;
        arguments.push_back("ar");
        arguments.push_back("crsD");
        arguments.push_back(archivePath);
        for (const std::string &member : archive.objects) {
            std::string expanded = expandPlaceholders(member, recipe, workDirectory);
            arguments.push_back(llvm::sys::path::is_absolute(expanded) ? expanded : joinPath(objectDirectory, expanded));
        }
        if (!executeCommand(options, workDirectory, environment, responseCounter, arguments, archivePath, error))
            return false;
        if (!archive.exports.empty()) {
            std::vector<std::string> extra;
            for (const std::string &file : archive.extraExports)
                extra.push_back(expandPlaceholders(file, recipe, workDirectory));
            if (!writeRuntimeExports(archivePath, extra, resolveWorkPath(workDirectory, archive.exports), error))
                return false;
        }
    }

    std::string commandOutput = resolveWorkPath(workDirectory, recipe.outputs.empty() ? "command" : recipe.outputs.front());
    for (const PieceCommand &pieceCommand : recipe.commands) {
        std::vector<std::string> arguments;
        arguments.reserve(pieceCommand.arguments.size());
        for (const std::string &argument : pieceCommand.arguments)
            arguments.push_back(expandPlaceholders(argument, recipe, workDirectory));
        if (!executeCommand(options, workDirectory, environment, responseCounter, arguments, commandOutput, error))
            return false;
    }

    std::error_code removeError;
    std::vector<std::string> removed{objectDirectory};
    for (llvm::sys::fs::recursive_directory_iterator entry(objectDirectory, removeError), end; !removeError && entry != end; entry.increment(removeError))
        removed.push_back(entry->path());
    for (size_t index = removed.size(); !removeError && index-- > 0;)
        removeError = llvm::sys::fs::remove(removed[index]);
    if (removeError) {
        error = "remove directory '" + objectDirectory + "': " + removeError.message();
        return false;
    }

    result.outputs = recipe.outputs;
    result.depfiles.clear();
    for (size_t index = 0; index < recipe.compiles.size(); ++index) {
        std::string source = expandPlaceholders(recipe.compiles[index].source, recipe, workDirectory);
        std::string extension = llvm::sys::path::extension(source).str();
        if (extension != ".s")
            result.depfiles.push_back("deps/" + std::to_string(index) + ".d");
    }
    return true;
}

std::string lowerCase(std::string text) {
    for (char &character : text)
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    return text;
}

} // namespace

bool runPieceTool(const std::string &tonic, const std::vector<std::string> &arguments, const std::string &output,
                  std::string &error) {
    PieceRunnerOptions options;
    options.tonic = tonic;
    std::vector<std::string> environment = collectEnvironment();
    std::atomic<size_t> responseCounter{0};
    return executeCommand(options, llvm::sys::path::parent_path(output).str(),
                          std::vector<llvm::StringRef>(environment.begin(), environment.end()), responseCounter, arguments,
                          output, error);
}

bool runPiece(Cache &cache, const PieceRecipe &recipe, const PieceRunnerOptions &options, CacheEntry &entry,
              std::string &error) {
    if (options.tonic.empty()) {
        error = "piece runner has no tonic compiler path";
        return false;
    }
    for (const PieceCompile &compile : recipe.compiles) {
        if (!isValidObjectName(compile.object)) {
            error = "invalid object name '" + compile.object + "' for compile '" + compile.source + "'";
            return false;
        }
    }

    if (cache.prefixRoots[1].empty()) {
        std::string prefixError;
        if (!cache.addPrefix(1, recipe.sourceRoot, prefixError)) {
            error = "register piece source root '" + recipe.sourceRoot + "': " + prefixError;
            return false;
        }
    } else {
        std::string normalized;
        if (!normalizeRoot(recipe.sourceRoot, normalized, error))
            return false;
        if (normalized != cache.prefixRoots[1]) {
            error = "piece source root '" + normalized + "' does not match cache prefix 1 root '" +
                    cache.prefixRoots[1] + "'";
            return false;
        }
    }

    std::vector<CacheInput> inputs;
    inputs.push_back(CacheInput::fixedBytes("tonic-piece-v1"));
    inputs.push_back(CacheInput::string(recipe.kind));
    inputs.push_back(CacheInput::string(recipe.target));
    inputs.push_back(CacheInput::string(recipe.identity));
    for (const PieceDependency &dependency : recipe.dependencies) {
        uint8_t prefix = 0;
        std::string normalized;
        std::string ignored;
        if (!cache.prefixRoots[1].empty() && normalizeRoot(dependency.path, normalized, ignored)) {
            const std::string &root = cache.prefixRoots[1];
            if (normalized.size() > root.size() && normalized.compare(0, root.size(), root) == 0 &&
                normalized[root.size()] == '/')
                prefix = 1;
        }
        inputs.push_back(CacheInput::string("dependency"));
        inputs.push_back(CacheInput::string(dependency.name));
        inputs.push_back(CacheInput::file(dependency.path, prefix));
    }
    for (const PieceCompile &compile : recipe.compiles) {
        std::string source = expandPlaceholders(compile.source, recipe, "");
        inputs.push_back(CacheInput::file(source, 1));
        inputs.push_back(CacheInput::stringsList(compile.flags));
        inputs.push_back(CacheInput::string(compile.object));
    }
    if (!recipe.strongSymbols.empty())
        inputs.push_back(CacheInput::file(expandPlaceholders(recipe.strongSymbols, recipe, ""), 1));
    for (const PieceArchive &archive : recipe.archives) {
        inputs.push_back(CacheInput::string(archive.name));
        inputs.push_back(CacheInput::stringsList(archive.objects));
        inputs.push_back(CacheInput::string(archive.exports));
        for (const std::string &file : archive.extraExports)
            inputs.push_back(CacheInput::file(expandPlaceholders(file, recipe, ""), 1));
    }
    for (const PieceCommand &command : recipe.commands)
        inputs.push_back(CacheInput::stringsList(command.arguments));
    inputs.push_back(CacheInput::stringsList(recipe.outputs));

    std::vector<std::string> environmentStorage = collectEnvironment();
    std::vector<llvm::StringRef> environment;
    environment.reserve(environmentStorage.size());
    for (const std::string &entryValue : environmentStorage)
        environment.push_back(entryValue);

    std::atomic<size_t> responseCounter{0};
    CacheBuilder builder = [&](const std::string &workDirectory, CacheBuildResult &buildResult,
                               std::string &builderError) {
        return buildRecipe(recipe, options, workDirectory, environment, responseCounter, buildResult, builderError);
    };
    return cache.getOrBuild(inputs, builder, entry, error);
}

std::string pieceObjectName(const std::string &source, std::set<std::string> &used) {
    llvm::StringRef path(source);
    std::string stem(llvm::sys::path::stem(path));
    std::string parent(llvm::sys::path::filename(llvm::sys::path::parent_path(path)));
    std::string name = stem;
    if (used.count(lowerCase(name)))
        name = parent + "_" + name;
    for (int counter = 2; used.count(lowerCase(name)); ++counter)
        name = stem + "_" + std::to_string(counter);
    used.insert(lowerCase(name));
    return name + ".o";
}
