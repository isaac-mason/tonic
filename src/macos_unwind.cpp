#include "MachO/UnwindInfoSection.h"
#include "MachO/InputSection.h"
#include "MachO/Layout.h"
#include "MachO/OutputSection.h"
#include "MachO/OutputSegment.h"
#include "MachO/SymbolTable.h"
#include "MachO/Symbols.h"
#include "MachO/SyntheticSections.h"
#include "MachO/Target.h"
#include "lld/Common/ErrorHandler.h"
#include "lld/Common/Memory.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/BinaryFormat/MachO.h"
#include "llvm/Support/Parallel.h"
#include "mach-o/compact_unwind_encoding.h"

#include <algorithm>
#include <numeric>
#include <tuple>
#include <utility>
#include <vector>

namespace llvm {

template <typename Entry, typename Compare>
auto sortUnwind(std::vector<Entry> &entries, Compare) -> decltype(std::declval<Entry>().functionAddress, void()) {
    stable_sort(entries, [](const Entry &a, const Entry &b) {
        return std::tie(a.functionAddress, a.functionLength, a.encoding) <
            std::tie(b.functionAddress, b.functionLength, b.encoding);
    });
    uint64_t end = 0;
    llvm::erase_if(entries, [&](const Entry &entry) {
        bool inside = entry.functionLength == 0 && entry.encoding == 0 && entry.functionAddress < end;
        end = std::max<uint64_t>(end, entry.functionAddress + entry.functionLength);
        return inside;
    });
}

template <typename Encoding, typename Count, typename Compare>
void sortUnwind(std::vector<std::pair<Encoding, Count>> &encodings, Compare compare) {
    stable_sort(encodings, compare);
}

}

#define sort sortUnwind
#include "MachO/UnwindInfoSection.cpp"
