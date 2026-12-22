#include "runtime_exports.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/MemoryBuffer.h"

#include "pieces/common.h"

#include <set>

namespace {

bool isNewOrDelete(llvm::StringRef name) {
    if (!name.consume_front("_Zn") && !name.consume_front("_Zd")) return false;
    static const llvm::StringSet<> operators = {
        "wm", "wj", "am", "aj",
        "wmRKSt9nothrow_t", "wjRKSt9nothrow_t", "amRKSt9nothrow_t", "ajRKSt9nothrow_t",
        "wmSt11align_val_t", "wjSt11align_val_t", "amSt11align_val_t", "ajSt11align_val_t",
        "wmSt11align_val_tRKSt9nothrow_t", "wjSt11align_val_tRKSt9nothrow_t",
        "amSt11align_val_tRKSt9nothrow_t", "ajSt11align_val_tRKSt9nothrow_t",
        "lPv", "aPv", "lPvm", "aPvm", "lPvj", "aPvj",
        "lPvRKSt9nothrow_t", "aPvRKSt9nothrow_t",
        "lPvSt11align_val_t", "aPvSt11align_val_t",
        "lPvSt11align_val_tRKSt9nothrow_t", "aPvSt11align_val_tRKSt9nothrow_t",
        "lPvmSt11align_val_t", "aPvmSt11align_val_t", "lPvjSt11align_val_t", "aPvjSt11align_val_t",
    };
    return operators.contains(name);
}

bool isVersioned(llvm::StringRef name) {
    static const llvm::StringSet<> functions = {
        "memcpy", "pthread_attr_getaffinity_np", "pthread_cond_broadcast", "pthread_cond_destroy", "pthread_cond_init",
        "pthread_cond_signal", "pthread_cond_timedwait", "pthread_cond_wait", "realpath", "sched_getaffinity",
    };
    return functions.contains(name);
}

llvm::Error readFunctions(llvm::MemoryBufferRef buffer, llvm::StringSet<> &functions) {
    llvm::Expected<std::unique_ptr<llvm::object::Archive>> archive = llvm::object::Archive::create(buffer);
    if (!archive) return archive.takeError();
    llvm::Error failure = llvm::Error::success();
    for (const llvm::object::Archive::Child &child : (*archive)->children(failure)) {
        llvm::Expected<std::unique_ptr<llvm::object::Binary>> member = child.getAsBinary();
        if (!member) return llvm::joinErrors(std::move(failure), member.takeError());
        const auto *object = llvm::dyn_cast<llvm::object::ObjectFile>(member->get());
        if (object == nullptr) continue;
        for (const llvm::object::SymbolRef &symbol : object->symbols()) {
            llvm::Expected<uint32_t> flags = symbol.getFlags();
            if (!flags) return llvm::joinErrors(std::move(failure), flags.takeError());
            if (!(*flags & llvm::object::SymbolRef::SF_Global) || (*flags & llvm::object::SymbolRef::SF_Undefined)) continue;
            llvm::Expected<llvm::object::section_iterator> section = symbol.getSection();
            if (!section) return llvm::joinErrors(std::move(failure), section.takeError());
            if (*section == object->section_end() || !(*section)->isText()) continue;
            llvm::Expected<llvm::StringRef> name = symbol.getName();
            if (!name) return llvm::joinErrors(std::move(failure), name.takeError());
            functions.insert(*name);
        }
    }
    return failure;
}

}

bool writeRuntimeExports(const std::string &archive, const std::vector<std::string> &extraFiles, const std::string &output,
                         std::string &error) {
    auto buffer = llvm::MemoryBuffer::getFile(archive, false, false);
    if (!buffer) {
        error = "read '" + archive + "': " + buffer.getError().message();
        return false;
    }
    llvm::StringSet<> functions;
    if (llvm::Error failure = readFunctions(**buffer, functions)) {
        error = "read '" + archive + "': " + llvm::toString(std::move(failure));
        return false;
    }
    std::set<std::string> exported;
    for (llvm::StringRef name : functions.keys()) {
        llvm::StringRef original = name;
        if (isNewOrDelete(name) || name.starts_with("__sanitizer_")) {
            exported.insert(name.str());
        } else if (original.consume_front("___interceptor_") || original.consume_front("__interceptor_")) {
            exported.insert(name.str());
            if (functions.contains(original) && !isVersioned(original)) exported.insert(original.str());
        }
    }
    std::vector<std::string> extra;
    for (const std::string &file : extraFiles) {
        if (!readSourceList(file, extra, error)) return false;
    }
    exported.insert(extra.begin(), extra.end());

    std::string list = "{\n";
    for (const std::string &name : exported) list += "  " + name + ";\n";
    return writeFile(output, list + "};\n", error);
}
