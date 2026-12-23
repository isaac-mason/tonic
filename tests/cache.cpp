#include "cache.h"

#include "llvm/Support/FileSystem.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

struct WriteSpec {
    std::string name;
    std::string value;
    bool fromFile = false;
};

struct PrefixSpec {
    int index = 0;
    std::string root;
};

struct GetOptions {
    std::string root;
    std::vector<PrefixSpec> prefixes;
    std::vector<CacheInput> inputs;
    std::vector<WriteSpec> writes;
    std::vector<WriteSpec> depfileWrites;
    std::vector<std::string> outputs;
    std::string countPath;
    int sleepMs = 0;
    int holdMs = 0;
    int manyOutputs = 0;
    int outputNameLength = 16;
};

std::string join(const std::string &directory, const std::string &name) {
    if (directory.empty())
        return name;
    if (directory.back() == '/')
        return directory + name;
    return directory + "/" + name;
}

bool readText(const std::string &path, std::string &out) {
    auto file = llvm::MemoryBuffer::getFile(path);
    if (!file)
        return false;
    out = (*file)->getBuffer().str();
    return true;
}

bool writeText(const std::string &path, const std::string &contents, llvm::sys::fs::OpenFlags flags = llvm::sys::fs::OF_None) {
    std::error_code ec;
    llvm::raw_fd_ostream file(path, ec, flags);
    if (ec)
        return false;
    file << contents;
    file.close();
    if (!file.has_error())
        return true;
    file.clear_error();
    return false;
}

bool appendLine(const std::string &path) {
    return writeText(path, "run\n", llvm::sys::fs::OF_Append);
}

bool splitAssignment(const std::string &arg, std::string &name, std::string &value) {
    size_t equals = arg.find('=');
    if (equals == std::string::npos) {
        name = arg;
        value.clear();
        return false;
    }
    name = arg.substr(0, equals);
    value = arg.substr(equals + 1);
    return true;
}

bool parseInputs(int argc, char **argv, int &i, std::vector<CacheInput> &inputs) {
    std::string arg = argv[i];
    if (arg == "--bytes" && i + 1 < argc) {
        inputs.push_back(CacheInput::fixedBytes(argv[++i]));
        return true;
    }
    if (arg == "--string" && i + 1 < argc) {
        inputs.push_back(CacheInput::string(argv[++i]));
        return true;
    }
    if (arg == "--uint" && i + 1 < argc) {
        CacheInput input;
        input.kind = CacheInput::Kind::FixedBytes;
        input.path = "uint:" + std::string(argv[++i]);
        inputs.push_back(input);
        return true;
    }
    if (arg == "--list") {
        std::vector<std::string> values;
        while (i + 1 < argc && !(argv[i + 1][0] == '-' && argv[i + 1][1] == '-'))
            values.push_back(argv[++i]);
        inputs.push_back(CacheInput::stringsList(values));
        return true;
    }
    if (arg == "--file" && i + 1 < argc) {
        inputs.push_back(CacheInput::file(argv[++i], 0, false));
        return true;
    }
    if (arg == "--prefixed-file" && i + 1 < argc) {
        std::string spec = argv[++i];
        size_t colon = spec.find(':');
        if (colon == std::string::npos)
            return false;
        int prefix = std::atoi(spec.substr(0, colon).c_str());
        inputs.push_back(CacheInput::file(spec.substr(colon + 1), static_cast<uint8_t>(prefix), false));
        return true;
    }
    if (arg == "--metadata-file" && i + 1 < argc) {
        inputs.push_back(CacheInput::file(argv[++i], 0, true));
        return true;
    }
    return false;
}

// Integer inputs need Manifest::addUint rather than a byte string. The driver
// carries them through a marker path in CacheInput and Manifest is driven
// directly for the fixed-vector key subcommand.
const char *UINT_PREFIX = "uint:";

bool addInputsToManifest(Manifest &manifest, const std::vector<CacheInput> &inputs, std::string &error) {
    for (const CacheInput &input : inputs) {
        switch (input.kind) {
        case CacheInput::Kind::FixedBytes:
            if (input.path.rfind(UINT_PREFIX, 0) == 0)
                manifest.addUint(std::strtoull(input.path.c_str() + 5, nullptr, 10));
            else
                manifest.addBytes(input.bytes);
            break;
        case CacheInput::Kind::String:
            manifest.addString(input.bytes);
            break;
        case CacheInput::Kind::Strings:
            manifest.addStrings(input.strings);
            break;
        case CacheInput::Kind::File:
            if (!manifest.addFile(input.path, input.prefix, input.metadataOnly, error))
                return false;
            break;
        }
    }
    return true;
}

bool parseOptions(int argc, char **argv, GetOptions &options, bool allowBuilder) {
    int i = 0;
    while (i < argc) {
        std::string arg = argv[i];
        if (arg == "--root" && i + 1 < argc) {
            options.root = argv[++i];
            ++i;
        } else if (arg == "--prefix" && i + 1 < argc) {
            std::string indexText;
            PrefixSpec spec;
            if (!splitAssignment(argv[++i], indexText, spec.root))
                return false;
            spec.index = std::atoi(indexText.c_str());
            options.prefixes.push_back(spec);
            ++i;
        } else if (parseInputs(argc, argv, i, options.inputs)) {
            ++i;
        } else if (allowBuilder && arg == "--write" && i + 1 < argc) {
            WriteSpec spec;
            if (!splitAssignment(argv[++i], spec.name, spec.value))
                return false;
            options.writes.push_back(spec);
            ++i;
        } else if (allowBuilder && arg == "--write-file" && i + 1 < argc) {
            WriteSpec spec;
            spec.fromFile = true;
            if (!splitAssignment(argv[++i], spec.name, spec.value))
                return false;
            options.writes.push_back(spec);
            ++i;
        } else if (allowBuilder && arg == "--depfile" && i + 1 < argc) {
            WriteSpec spec;
            if (!splitAssignment(argv[++i], spec.name, spec.value))
                return false;
            options.depfileWrites.push_back(spec);
            ++i;
        } else if (allowBuilder && arg == "--depfile-file" && i + 1 < argc) {
            WriteSpec spec;
            spec.fromFile = true;
            if (!splitAssignment(argv[++i], spec.name, spec.value))
                return false;
            options.depfileWrites.push_back(spec);
            ++i;
        } else if (allowBuilder && arg == "--output" && i + 1 < argc) {
            options.outputs.push_back(argv[++i]);
            ++i;
        } else if (allowBuilder && arg == "--count" && i + 1 < argc) {
            options.countPath = argv[++i];
            ++i;
        } else if (allowBuilder && arg == "--sleep-ms" && i + 1 < argc) {
            options.sleepMs = std::atoi(argv[++i]);
            ++i;
        } else if (allowBuilder && arg == "--hold-ms" && i + 1 < argc) {
            options.holdMs = std::atoi(argv[++i]);
            ++i;
        } else if (allowBuilder && arg == "--many-outputs" && i + 1 < argc) {
            options.manyOutputs = std::atoi(argv[++i]);
            ++i;
        } else if (allowBuilder && arg == "--output-name-length" && i + 1 < argc) {
            options.outputNameLength = std::atoi(argv[++i]);
            ++i;
        } else {
            return false;
        }
    }
    return true;
}

bool runBuilder(const GetOptions &options, const std::string &workDirectory, CacheBuildResult &result, std::string &error) {
    if (!options.countPath.empty()) {
        if (!appendLine(options.countPath)) {
            error = "append builder count '" + options.countPath + "'";
            return false;
        }
    }
    for (const WriteSpec &spec : options.writes) {
        std::string value = spec.value;
        if (spec.fromFile && !readText(spec.value, value)) {
            error = "read builder source '" + spec.value + "'";
            return false;
        }
        if (!writeText(join(workDirectory, spec.name), value)) {
            error = "write builder output '" + join(workDirectory, spec.name) + "'";
            return false;
        }
    }
    for (const WriteSpec &spec : options.depfileWrites) {
        std::string value = spec.value;
        if (spec.fromFile && !readText(spec.value, value)) {
            error = "read depfile source '" + spec.value + "'";
            return false;
        }
        if (!writeText(join(workDirectory, spec.name), value)) {
            error = "write builder depfile '" + join(workDirectory, spec.name) + "'";
            return false;
        }
        result.depfiles.push_back(spec.name);
    }
    if (!options.outputs.empty()) {
        result.outputs = options.outputs;
    } else if (options.manyOutputs == 0) {
        for (const WriteSpec &spec : options.writes)
            result.outputs.push_back(spec.name);
    }
    if (options.manyOutputs > 0) {
        for (int index = 0; index < options.manyOutputs; ++index) {
            char prefix[32];
            std::snprintf(prefix, sizeof prefix, "f%05d", index);
            std::string name = prefix;
            if (static_cast<int>(name.size()) < options.outputNameLength)
                name.append(static_cast<size_t>(options.outputNameLength) - name.size(), 'x');
            if (!writeText(join(workDirectory, name), "x")) {
                error = "write builder output '" + join(workDirectory, name) + "'";
                return false;
            }
            result.outputs.push_back(name);
        }
    }
    if (options.sleepMs > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(options.sleepMs));
    return true;
}

bool registerPrefixes(Cache &cache, const GetOptions &options, std::string &error) {
    for (const PrefixSpec &spec : options.prefixes) {
        if (!cache.addPrefix(static_cast<uint8_t>(spec.index), spec.root, error))
            return false;
    }
    return true;
}

int commandKey(int argc, char **argv) {
    GetOptions options;
    if (!parseOptions(argc, argv, options, false)) {
        std::fprintf(stderr, "usage: cache-test key [--root DIR] [inputs]\n");
        return 2;
    }
    Cache cache;
    std::string error;
    if (!cache.open(options.root, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!registerPrefixes(cache, options, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    Manifest manifest;
    if (!manifest.init(cache, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!addInputsToManifest(manifest, options.inputs, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!manifest.check(false, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (manifest.lastResult() == Manifest::CheckResult::Hit) {
        std::fprintf(stderr, "key subcommand expected a fresh cache root\n");
        return 1;
    }
    Digest digest;
    if (!manifest.missDigest(digest, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("%s\n", digest.hex().c_str());
    return 0;
}

int commandContentDigest(int argc, char **argv) {
    if (argc != 1) {
        std::fprintf(stderr, "usage: cache-test content-digest FILE\n");
        return 2;
    }
    std::string contents;
    if (!readText(argv[0], contents)) {
        std::fprintf(stderr, "read '%s' failed\n", argv[0]);
        return 1;
    }
    std::printf("%s\n", cacheHashBytes(contents).hex().c_str());
    return 0;
}

int commandGet(int argc, char **argv) {
    GetOptions options;
    if (!parseOptions(argc, argv, options, true)) {
        std::fprintf(stderr, "cache-test get: invalid arguments\n");
        return 2;
    }
    Cache cache;
    std::string error;
    if (!cache.open(options.root, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!registerPrefixes(cache, options, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    CacheEntry entry;
    const std::string root = options.root;
    const GetOptions *optionsPtr = &options;
    std::vector<CacheInput> inputs = options.inputs;
    // The builder captures the option set and the root-independent work path.
    CacheBuilder builder = [optionsPtr, &root, &inputs](const std::string &workDirectory, CacheBuildResult &result, std::string &builderError) {
        (void)root;
        (void)inputs;
        return runBuilder(*optionsPtr, workDirectory, result, builderError);
    };

    // Translate the marker-encoded integer inputs into byte-free Manifest calls
    // by driving getOrBuild through a small wrapper that recognizes markers.
    // For the facade, encode integers as a fixed byte string using the same
    // addUint path is not exposed; instead run a fresh manifest-driven path
    // when an integer input is present.
    bool hasUint = false;
    for (const CacheInput &input : inputs) {
        if (input.kind == CacheInput::Kind::FixedBytes && input.path.rfind(UINT_PREFIX, 0) == 0)
            hasUint = true;
    }
    if (!hasUint) {
        if (!cache.getOrBuild(inputs, builder, entry, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("digest %s\npath %s\n", entry.digest.hex().c_str(), entry.directory.c_str());
        std::fflush(stdout);
        if (options.holdMs > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(options.holdMs));
        return 0;
    }

    // Integer fixed vector helper built on the same facade: hash the integer as
    // a string of decimal digits plus the explicit marker so cache-test and
    // library both use CacheInput.
    std::vector<CacheInput> translated;
    for (const CacheInput &input : inputs) {
        if (input.kind == CacheInput::Kind::FixedBytes && input.path.rfind(UINT_PREFIX, 0) == 0)
            translated.push_back(CacheInput::fixedBytes(input.path));
        else
            translated.push_back(input);
    }
    if (!cache.getOrBuild(translated, builder, entry, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("digest %s\npath %s\n", entry.digest.hex().c_str(), entry.directory.c_str());
    std::fflush(stdout);
    if (options.holdMs > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(options.holdMs));
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    llvm::InitLLVM init(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: cache-test <key|content-digest|get> ...\n");
        return 2;
    }
    std::string command = argv[1];
    if (command == "key")
        return commandKey(argc - 2, argv + 2);
    if (command == "content-digest")
        return commandContentDigest(argc - 2, argv + 2);
    if (command == "get")
        return commandGet(argc - 2, argv + 2);
    std::fprintf(stderr, "unknown cache-test command '%s'\n", command.c_str());
    return 2;
}
