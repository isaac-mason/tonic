#include "pieces.h"

#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Program.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage: piece-runner <run|object-name|resolve> ...\n"
                 "  run --root DIR --tonic PATH [--jobs N] [--command-limit N]\n"
                 "      --kind K --target T --identity I --source-root DIR\n"
                 "      [--compile SOURCE OBJECT [flags...] --end]\n"
                 "      [--archive NAME [members...] --end]\n"
                 "      [--command ARG... --end]\n"
                 "      [--output NAME ...]\n"
                 "  resolve TONIC TARGET NAME\n"
                 "  object-name SOURCE...\n");
    return 2;
}

bool requireValue(int argc, char **argv, int &index, const char *option, std::string &out) {
    if (index + 1 >= argc) {
        std::fprintf(stderr, "piece-runner: missing value for %s\n", option);
        return false;
    }
    out = argv[++index];
    return true;
}

int commandObjectName(int argc, char **argv) {
    std::set<std::string> used;
    for (int i = 0; i < argc; ++i)
        std::printf("%s\n", pieceObjectName(argv[i], used).c_str());
    return 0;
}

int commandRun(int argc, char **argv) {
    PieceRecipe recipe;
    PieceRunnerOptions options;
    options.jobs = 1;
    options.commandLimit = 0;
    std::string root;

    int i = 0;
    while (i < argc) {
        std::string arg = argv[i];
        if (arg == "--root") {
            if (!requireValue(argc, argv, i, "--root", root))
                return 2;
        } else if (arg == "--tonic") {
            if (!requireValue(argc, argv, i, "--tonic", options.tonic))
                return 2;
        } else if (arg == "--jobs") {
            std::string value;
            if (!requireValue(argc, argv, i, "--jobs", value))
                return 2;
            options.jobs = std::atoi(value.c_str());
        } else if (arg == "--command-limit") {
            std::string value;
            if (!requireValue(argc, argv, i, "--command-limit", value))
                return 2;
            options.commandLimit = static_cast<size_t>(std::strtoull(value.c_str(), nullptr, 10));
        } else if (arg == "--kind") {
            if (!requireValue(argc, argv, i, "--kind", recipe.kind))
                return 2;
        } else if (arg == "--target") {
            if (!requireValue(argc, argv, i, "--target", recipe.target))
                return 2;
        } else if (arg == "--identity") {
            if (!requireValue(argc, argv, i, "--identity", recipe.identity))
                return 2;
        } else if (arg == "--source-root") {
            if (!requireValue(argc, argv, i, "--source-root", recipe.sourceRoot))
                return 2;
        } else if (arg == "--output") {
            std::string value;
            if (!requireValue(argc, argv, i, "--output", value))
                return 2;
            recipe.outputs.push_back(value);
        } else if (arg == "--compile") {
            PieceCompile compile;
            if (i + 1 >= argc) {
                std::fprintf(stderr, "piece-runner: --compile needs source and object\n");
                return 2;
            }
            compile.source = argv[++i];
            if (i + 1 >= argc) {
                std::fprintf(stderr, "piece-runner: --compile needs source and object\n");
                return 2;
            }
            compile.object = argv[++i];
            bool ended = false;
            while (++i < argc) {
                if (std::strcmp(argv[i], "--end") == 0) {
                    ended = true;
                    break;
                }
                compile.flags.push_back(argv[i]);
            }
            if (!ended) {
                std::fprintf(stderr, "piece-runner: --compile group missing --end\n");
                return 2;
            }
            recipe.compiles.push_back(std::move(compile));
        } else if (arg == "--archive") {
            PieceArchive archive;
            if (!requireValue(argc, argv, i, "--archive", archive.name))
                return 2;
            bool ended = false;
            while (++i < argc) {
                if (std::strcmp(argv[i], "--end") == 0) {
                    ended = true;
                    break;
                }
                archive.objects.push_back(argv[i]);
            }
            if (!ended) {
                std::fprintf(stderr, "piece-runner: --archive group missing --end\n");
                return 2;
            }
            recipe.archives.push_back(std::move(archive));
        } else if (arg == "--command") {
            PieceCommand command;
            bool ended = false;
            while (++i < argc) {
                if (std::strcmp(argv[i], "--end") == 0) {
                    ended = true;
                    break;
                }
                command.arguments.push_back(argv[i]);
            }
            if (!ended) {
                std::fprintf(stderr, "piece-runner: --command group missing --end\n");
                return 2;
            }
            recipe.commands.push_back(std::move(command));
        } else {
            std::fprintf(stderr, "piece-runner: unknown option '%s'\n", arg.c_str());
            return 2;
        }
        ++i;
    }

    Cache cache;
    std::string error;
    if (!cache.open(root, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    CacheEntry entry;
    if (!runPiece(cache, recipe, options, entry, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("digest %s\npath %s\n", entry.digest.hex().c_str(), entry.directory.c_str());
    return 0;
}

int commandFakeTonic(int argc, char **argv) {
    const std::string script = std::string(argv[0]) + ".py";
    auto python = llvm::MemoryBuffer::getFile(std::string(argv[0]) + ".python");
    if (!python) {
        std::fprintf(stderr, "piece-runner: %s has no .python beside it\n", argv[0]);
        return 2;
    }
    const llvm::StringRef interpreter = (*python)->getBuffer();
    std::vector<llvm::StringRef> arguments = {interpreter, "-B", script};
    arguments.insert(arguments.end(), argv, argv + argc);
    std::string error;
    int status = llvm::sys::ExecuteAndWait(interpreter, arguments, std::nullopt, {}, 0, 0, &error);
    if (!error.empty())
        std::fprintf(stderr, "piece-runner: %s\n", error.c_str());
    return status < 0 ? 2 : status;
}

} // namespace

int main(int argc, char **argv) {
    llvm::InitLLVM init(argc, argv);
    if (argc < 2)
        return usage();
    std::string command = argv[1];
    if (command == "resolve" && argc == 5) {
        std::string name = std::string("-print-file-name=") + argv[4];
        return llvm::sys::ExecuteAndWait(argv[2], {argv[2], "cc", "-target", argv[3], name});
    }
    if (command == "run")
        return commandRun(argc - 2, argv + 2);
    if (command == "object-name")
        return commandObjectName(argc - 2, argv + 2);
    if (command == "cc" || command == "ar")
        return commandFakeTonic(argc, argv);
    return usage();
}
