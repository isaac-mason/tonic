#include "driver.h"

LLD_HAS_DRIVER(coff)
LLD_HAS_DRIVER(elf)
LLD_HAS_DRIVER(mingw)
LLD_HAS_DRIVER(macho)
LLD_HAS_DRIVER(wasm)

llvm::ArrayRef<lld::DriverDef> lldDrivers() {
    static const lld::DriverDef drivers[] = LLD_ALL_DRIVERS;
    return drivers;
}
