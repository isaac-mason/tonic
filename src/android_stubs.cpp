#include "android_stubs.h"

#include "pieces.h"
#include "pieces/common.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSwitch.h"

namespace {

using llvm::StringRef;

struct Tags {
    bool present = true;
    bool versioned = true;
    bool object = false;
    bool weak = false;
};

bool apiLevel(StringRef text, unsigned &level) {
    if (!text.getAsInteger(10, level))
        return true;
    level = llvm::StringSwitch<unsigned>(text)
                .Case("Q", 29)
                .Case("S", 31)
                .Case("Tiramisu", 33)
                .Case("UpsideDownCake", 34)
                .Case("VanillaIceCream", 35)
                .Case("current", 10000)
                .Default(0);
    return level != 0;
}

bool readTags(StringRef text, const Target &target, Tags &tags) {
    StringRef arch = target.arch == Arch::Aarch64 ? "arm64" : "x86_64";
    bool restricted = false, matches = false, specific = false;
    unsigned introduced = 0, versioned = 0;
    llvm::SmallVector<StringRef, 8> words;
    text.split(words, ' ', -1, false);
    for (StringRef word : words) {
        if (word == "arm" || word == "arm64" || word == "x86" || word == "x86_64" || word == "riscv64") {
            restricted = true;
            matches |= word == arch;
        } else if (word == "apex" || word == "llndk" || word == "systemapi" || word == "platform-only" || word == "draft") {
            tags.present = false;
        } else if (word == "var") {
            tags.object = true;
        } else if (word == "weak") {
            tags.weak = true;
        } else if (word.consume_front("versioned=")) {
            if (!apiLevel(word, versioned)) return false;
        } else if (word.consume_front("introduced=")) {
            if (!specific && !apiLevel(word, introduced)) return false;
        } else if (word.consume_front("introduced-")) {
            auto [cpu, value] = word.split('=');
            if (cpu == arch) {
                if (!apiLevel(value, introduced)) return false;
                specific = true;
            }
        } else if (word != "artless") {
            return false;
        }
    }
    tags.present &= (!restricted || matches) && target.androidApi >= introduced;
    tags.versioned = target.androidApi >= versioned;
    return true;
}

// Like ndkstubgen, filter the entire version before any of its symbols. A
// symbol can be present before it belongs in the version script.
bool generate(StringRef text, const Target &target, std::string &assembly, std::string &script) {
    StringRef node;
    Tags section;
    bool local = false, external = false;
    std::string exports;
    while (!text.empty()) {
        auto [line, rest] = text.split('\n');
        text = rest;
        auto [decl, comment] = line.split('#');
        decl = decl.trim();
        if (decl.empty()) continue;
        if (node.empty()) {
            if (!decl.consume_back("{")) return false;
            node = decl.trim();
            section = {};
            if (!readTags(comment.trim(), target, section)) return false;
            if (node.ends_with("_PRIVATE") || node.ends_with("_PLATFORM"))
                section.present = false;
            local = false;
        } else if (external) {
            if (decl == "};") external = false;
        } else if (decl == "extern \"C++\" {") {
            external = true;
        } else if (decl.starts_with("}")) {
            if (!exports.empty())
                script += node.str() + " {\n  global:\n" + exports + decl.str() + "\n";
            exports.clear();
            node = {};
        } else if (decl == "local:" || decl == "global:") {
            local = decl == "local:";
        } else if (section.present && !local) {
            Tags tags;
            if (!decl.consume_back(";") || decl.contains('*') || !readTags(comment.trim(), target, tags)) return false;
            if (!tags.present) continue;
            std::string name = decl.trim().str();
            if (section.versioned && tags.versioned)
                exports += "    " + name + ";\n";
            assembly += tags.object ? ".data\n" : ".text\n";
            assembly += (tags.weak ? ".weak " : ".globl ") + name + "\n.type " + name;
            assembly += tags.object ? ", %object\n" : ", %function\n";
            assembly += name + ": .long 0\n.size " + name + ", 4\n";
        }
    }
    return node.empty() && !assembly.empty();
}

}

bool generateAndroidStubs(PieceSession &session, const Target &target, const Sysroot &sysroot,
                          std::vector<std::string> &libraries, std::string &error) {
    std::string root = sysroot.libc + "/bionic/maps/";
    std::vector<std::string> names;
    if (!readSourceList(root + "libraries", names, error)) return false;
    std::vector<CacheInput> inputs;
    std::vector<bool> versioned;
    for (const std::string &line : names) {
        auto [name, levels] = StringRef(line).split(' ');
        auto [first, versions] = levels.split(' ');
        unsigned minimum, version;
        if (!apiLevel(first, minimum) || !apiLevel(versions, version)) {
            error = "invalid Android library entry '" + line + "'";
            return false;
        }
        if (minimum > target.androidApi) continue;
        libraries.push_back(name.str() + ".so");
        versioned.push_back(target.androidApi >= version);
        if (session.dryRun) continue;
        auto file = llvm::MemoryBuffer::getFile(root + name.str() + ".map.txt");
        if (!file) {
            error = "unable to read " + root + name.str() + ".map.txt";
            return false;
        }
        inputs.push_back(CacheInput::fixedBytes((*file)->getBuffer().str()));
    }
    if (libraries.empty()) {
        error = "no Android libraries for " + target.clangTriple;
        return false;
    }
    if (session.dryRun) return true;
    inputs.push_back(CacheInput::string(pieceIdentity()));
    inputs.push_back(CacheInput::string("android-stubs"));
    inputs.push_back(CacheInput::string(target.clangTriple));
    inputs.push_back(CacheInput::stringsList(names));
    if (!openPieceCache(session, sysroot, error)) return false;
    auto build = [&](const std::string &work, CacheBuildResult &result, std::string &failure) {
        std::string source = work + "/stub.s", object = work + "/stub.o", map = work + "/stub.map";
        for (size_t index = 0; index < libraries.size(); ++index) {
            const std::string &name = libraries[index];
            std::string assembly, script;
            if (!generate(inputs[index].bytes, target, assembly, script)) {
                failure = "invalid Android symbol map for " + name;
                return false;
            }
            if (!writeFile(source, assembly, failure) || !writeFile(map, script, failure) ||
                !runPieceTool(session.self, {"cc", "-target", target.clangTriple, "-c", source, "-o", object}, object, failure))
                return false;
            std::string output = work + "/" + name;
            std::vector<std::string> link = {"ld.lld", "-shared", "-soname", name, "--build-id=none", "-o", output, object};
            if (versioned[index])
                link.insert(link.end(), {"--version-script", map});
            if (!runPieceTool(session.self, link, output, failure)) return false;
            result.outputs.push_back(name);
        }
        for (const std::string &file : {source, object, map})
            llvm::sys::fs::remove(file);
        return true;
    };
    CacheEntry entry;
    if (!session.cache.getOrBuild(inputs, build, entry, error)) return false;
    entry.lock.release();
    for (std::string &name : libraries)
        name = entry.path(name);
    return true;
}
