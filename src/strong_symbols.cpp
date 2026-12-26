#include "strong_symbols.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/BinaryFormat/MachO.h"
#include "llvm/Object/MachO.h"
#include "llvm/Support/Endian.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileOutputBuffer.h"
#include "llvm/Support/GlobPattern.h"
#include "llvm/Support/MemoryBuffer.h"

#include <cstddef>
#include <vector>

using namespace llvm;

namespace {

bool parsePatterns(StringRef list, StringRef contents, std::vector<GlobPattern> &patterns, std::string &error) {
    SmallVector<StringRef, 8> lines;
    contents.split(lines, '\n');
    for (StringRef line : lines) {
        line = line.split('#').first.trim();
        if (line.empty())
            continue;
        Expected<GlobPattern> pattern = GlobPattern::create(line);
        if (!pattern) {
            error = "'" + list.str() + "': " + toString(pattern.takeError());
            return false;
        }
        patterns.push_back(std::move(*pattern));
    }
    return true;
}

bool isExportedWeak(const MachO::nlist_64 &entry) {
    const unsigned weak = MachO::N_WEAK_DEF, hideable = MachO::N_WEAK_DEF | MachO::N_WEAK_REF;
    return (entry.n_type & MachO::N_EXT) && !(entry.n_type & (MachO::N_PEXT | MachO::N_STAB)) &&
           (entry.n_type & MachO::N_TYPE) == MachO::N_SECT && (entry.n_desc & hideable) == weak;
}

}

bool makeSymbolsStrong(ArrayRef<std::string> objects, StringRef list, std::string &error) {
    ErrorOr<std::unique_ptr<MemoryBuffer>> names = MemoryBuffer::getFile(list, true);
    if (!names) {
        error = "read '" + list.str() + "': " + names.getError().message();
        return false;
    }
    std::vector<GlobPattern> patterns;
    if (!parsePatterns(list, (*names)->getBuffer(), patterns, error))
        return false;
    StringSet<> strong;
    for (const std::string &path : objects) {
        ErrorOr<std::unique_ptr<MemoryBuffer>> input = MemoryBuffer::getFile(path, false, false);
        if (!input) {
            error = "read '" + path + "': " + input.getError().message();
            return false;
        }
        StringRef contents = (*input)->getBuffer();
        Expected<std::unique_ptr<object::MachOObjectFile>> object = object::ObjectFile::createMachOObjectFile(**input);
        if (!object) {
            error = "'" + path + "': " + toString(object.takeError());
            return false;
        }
        Expected<std::unique_ptr<FileOutputBuffer>> output = FileOutputBuffer::create(path, contents.size());
        if (!output) {
            error = "write '" + path + "': " + toString(output.takeError());
            return false;
        }
        copy(contents, (*output)->getBufferStart());
        for (const object::SymbolRef &symbol : (*object)->symbols()) {
            MachO::nlist_64 entry = (*object)->getSymbol64TableEntry(symbol.getRawDataRefImpl());
            Expected<StringRef> name = symbol.getName();
            if (!name) {
                error = "'" + path + "': " + toString(name.takeError());
                return false;
            }
            if (!isExportedWeak(entry) || none_of(patterns, [&](const GlobPattern &pattern) { return pattern.match(*name); }) ||
                !strong.insert(*name).second)
                continue;
            size_t offset = symbol.getRawDataRefImpl().p - reinterpret_cast<uintptr_t>(contents.data());
            support::endian::write16le((*output)->getBufferStart() + offset + offsetof(MachO::nlist_64, n_desc),
                                       entry.n_desc & ~unsigned(MachO::N_WEAK_DEF));
        }
        if (Error failure = (*output)->commit()) {
            error = "write '" + path + "': " + toString(std::move(failure));
            return false;
        }
    }
    return true;
}
