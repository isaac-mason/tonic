#include "llvm/Support/LLVMDriver.h"

int llvm_objcopy_main(int argc, char **argv, const llvm::ToolContext &);

extern "C" int tonic_objcopy_main(int, char **);
int tonic_objcopy_main(int argc, char **argv) {
    return llvm_objcopy_main(argc, argv, {argv[0], nullptr, false});
}
