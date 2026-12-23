#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"
#include "target_names.h"

#include <string>
#include <utility>
#include <vector>

namespace {

struct BsdSource {
    std::string path;
    std::vector<std::string> flags;
};

std::string compileTarget(const Target &target) {
    std::string name = target.name;
    size_t system = name.find('-');
    size_t suffix = name.find('-', system + 1);
    std::string version = "." + std::to_string(target.osVersion.major) + "." + std::to_string(target.osVersion.minor);
    name.insert(suffix == std::string::npos ? name.size() : suffix, version);
    return name;
}

std::vector<std::string> baseFlags() {
    return {"-O2", "-w", "-ffile-prefix-map=@root@=."};
}

std::vector<std::string> with(std::vector<std::string> flags, const std::vector<std::string> &more) {
    flags.insert(flags.end(), more.begin(), more.end());
    return flags;
}

const char *freebsdDirectory(Arch arch) {
    switch (arch) {
    case Arch::X86_64: return "amd64";
    case Arch::Aarch64: return "aarch64";
    case Arch::Arm: return "arm";
    case Arch::Powerpc64:
    case Arch::Powerpc64le: return "powerpc64";
    case Arch::Riscv64: return "riscv";
    case Arch::Wasm32: case Arch::Wasm64: case Arch::X86: case Arch::Aarch64be: case Arch::Armeb: case Arch::Thumb:
    case Arch::Thumbeb: case Arch::Hexagon: case Arch::Loongarch32: case Arch::Loongarch64: case Arch::Mips:
    case Arch::Mipsel: case Arch::Mipsf32: case Arch::Mipsf32el: case Arch::Mipsf64: case Arch::Mipsf64el:
    case Arch::Mipsf64n8: case Arch::Mipsf64n8el: case Arch::Mipsn8: case Arch::Mipsn8el: case Arch::Mipsr6:
    case Arch::Mipsr6el: case Arch::Mips64: case Arch::Mips64el: case Arch::Mips64n8: case Arch::Mips64n8el:
    case Arch::Mips64r6: case Arch::Mips64r6el: case Arch::Powerpc: case Arch::Riscv32: case Arch::S390x:
    case Arch::Sparc: case Arch::Sparc64:
        return nullptr;
    }
    return nullptr;
}

const char *netbsdDirectory(Arch arch) {
    switch (arch) {
    case Arch::X86_64: return "x86_64";
    case Arch::X86: return "i386";
    case Arch::Aarch64:
    case Arch::Aarch64be: return "aarch64";
    case Arch::Arm:
    case Arch::Armeb: return "earm";
    case Arch::Mips:
    case Arch::Mipsel:
    case Arch::Mipsf32:
    case Arch::Mipsf32el:
    case Arch::Mips64:
    case Arch::Mips64el: return "mips";
    case Arch::Powerpc: return "powerpc";
    case Arch::Riscv32:
    case Arch::Riscv64: return "riscv";
    case Arch::Sparc: return "sparc";
    case Arch::Sparc64: return "sparc64";
    case Arch::Wasm32: case Arch::Wasm64: case Arch::Thumb: case Arch::Thumbeb: case Arch::Hexagon:
    case Arch::Loongarch32: case Arch::Loongarch64: case Arch::Mipsf64: case Arch::Mipsf64el: case Arch::Mipsf64n8:
    case Arch::Mipsf64n8el: case Arch::Mipsn8: case Arch::Mipsn8el: case Arch::Mipsr6: case Arch::Mipsr6el:
    case Arch::Mips64n8: case Arch::Mips64n8el: case Arch::Mips64r6: case Arch::Mips64r6el: case Arch::Powerpc64:
    case Arch::Powerpc64le: case Arch::S390x:
        return nullptr;
    }
    return nullptr;
}

const char *openbsdDirectory(Arch arch) {
    switch (arch) {
    case Arch::X86_64: return "amd64";
    case Arch::X86: return "i386";
    case Arch::Aarch64: return "aarch64";
    case Arch::Arm: return "arm";
    case Arch::Mips64: return "mips64";
    case Arch::Powerpc: return "powerpc";
    case Arch::Powerpc64: return "powerpc64";
    case Arch::Riscv64: return "riscv64";
    case Arch::Sparc64: return "sparc64";
    case Arch::Wasm32: case Arch::Wasm64: case Arch::Aarch64be: case Arch::Armeb: case Arch::Thumb:
    case Arch::Thumbeb: case Arch::Hexagon: case Arch::Loongarch32: case Arch::Loongarch64: case Arch::Mips:
    case Arch::Mipsel: case Arch::Mipsf32: case Arch::Mipsf32el: case Arch::Mipsf64: case Arch::Mipsf64el:
    case Arch::Mipsf64n8: case Arch::Mipsf64n8el: case Arch::Mipsn8: case Arch::Mipsn8el: case Arch::Mipsr6:
    case Arch::Mipsr6el: case Arch::Mips64el: case Arch::Mips64n8: case Arch::Mips64n8el: case Arch::Mips64r6:
    case Arch::Mips64r6el: case Arch::Powerpc64le: case Arch::Riscv32: case Arch::S390x: case Arch::Sparc:
        return nullptr;
    }
    return nullptr;
}

std::vector<BsdSource> freebsdSources(const Target &target, const std::string &name) {
    const std::string csu = "@root@/libc/freebsd/lib/csu/";
    const std::string common = csu + "common/";
    const std::string machine = csu + freebsdDirectory(target.arch) + "/";
    std::vector<std::string> flags = with(baseFlags(), {"-std=gnu99", "-fno-common", "-DSTRIP_FBSDID", "-fno-omit-frame-pointer",
                                                        "-I", csu + "common", "-I", "@root@/libc/freebsd/lib/libc/include",
                                                        "-I", "@root@/libc/freebsd/lib/libsys", "-I", csu + freebsdDirectory(target.arch)});
    if (target.arch == Arch::Powerpc64 || target.arch == Arch::Powerpc64le)
        flags.push_back("-mlongcall");
    const std::vector<std::string> assembly = with(flags, {"-DLOCORE"});
    const std::vector<std::string> shared = {"-DSHARED", "-fPIC"};
    const BsdSource brand = {"@root@/pieces/freebsd-note.S", assembly};

    if (name == "crt1.o" || name == "Scrt1.o") {
        std::vector<std::string> pic;
        if (name == "Scrt1.o")
            pic = {"-fPIC", "-DPIC"};
        std::vector<BsdSource> sources = {{machine + "crt1_c.c", with(flags, pic)},
                                          brand,
                                          {common + "feature_note.S", assembly},
                                          {common + "ignore_init_note.S", assembly}};
        if (target.arch != Arch::Powerpc64 && target.arch != Arch::Powerpc64le)
            sources.push_back({machine + "crt1_s.S", with(assembly, pic)});
        return sources;
    }
    if (name == "crti.o")
        return {{machine + "crti.S", assembly}, brand};
    if (name == "crtn.o")
        return {{machine + "crtn.S", assembly}};
    if (name == "crtbegin.o")
        return {{common + "crtbegin.c", flags}};
    if (name == "crtbeginS.o")
        return {{common + "crtbegin.c", with(flags, shared)}};
    if (name == "crtend.o")
        return {{common + "crtend.c", flags}};
    return {{common + "crtend.c", with(flags, shared)}};
}

std::vector<BsdSource> netbsdSources(const Target &target, const std::string &name) {
    const std::string csu = "@root@/libc/netbsd/lib/csu/";
    const std::string common = csu + "common/";
    const std::string directory = netbsdDirectory(target.arch);
    const std::string machine = csu + "arch/" + directory + "/";
    std::vector<std::string> flags = with(baseFlags(), {"-I", csu + "arch/" + directory, "-I", csu + "common"});
    if (directory == "aarch64" || directory == "earm" || directory == "riscv")
        flags.push_back("-DHAVE_INITFINI_ARRAY");
    if (directory == "earm") {
        std::string march = floatAbi(target.abi) == FloatAbi::Soft ? "earm" : "earmhf";
        if (target.arch == Arch::Armeb)
            march += "eb";
        flags.push_back("-DELF_NOTE_MARCH_DESC=\"" + march + "\"");
        flags.push_back("-DELF_NOTE_MARCH_DESCSZ=" + std::to_string(march.size() + 1));
    }
    if (directory == "i386" || directory == "sparc")
        flags.push_back("-DELFSIZE=32");
    if (directory == "x86_64" || directory == "sparc64")
        flags.push_back("-DELFSIZE=64");
    if (directory == "mips")
        flags.push_back("-DELFSIZE=_MIPS_SZPTR");

    const bool assemblyBegin = directory == "i386" || directory == "x86_64";
    const std::string begin = assemblyBegin ? machine + "crtbegin.S" : common + "crtbegin.c";

    if (name == "crt0.o")
        return {{machine + "crt0.S", flags}, {common + "crt0-common.c", with(flags, {"-fPIC"})}};
    if (name == "crti.o")
        return {{machine + "crti.S", flags}};
    if (name == "crtn.o")
        return {{machine + "crtn.S", flags}};
    if (name == "crtbegin.o")
        return {{begin, assemblyBegin ? flags : with(flags, {"-fPIE"})}};
    if (name == "crtbeginS.o")
        return {{begin, with(flags, {"-fPIC", "-DSHARED"})}};
    return {{machine + "crtend.S", flags}};
}

std::vector<BsdSource> openbsdSources(const Target &target, const std::string &name) {
    const std::string csu = "@root@/libc/openbsd/lib/csu/";
    const std::string directory = openbsdDirectory(target.arch);
    std::vector<std::string> flags = with(baseFlags(), {"-I", csu + directory, "-I", csu.substr(0, csu.size() - 1)});
    if (directory == "amd64" || directory == "i386")
        flags.push_back("-fno-omit-frame-pointer");
    flags.push_back(directory == "mips64" ? "-DBOOT_H=\"boot_md.h\"" : "-DBOOT_H=\"boot.h\"");

    std::string source = name.substr(0, name.size() - 2) + ".c";
    if (name == "crtbeginS.o" || name == "crtendS.o")
        flags.push_back("-fPIC");
    return {{csu + source, flags}};
}

bool providesBsd(const PieceRequest &request) {
    const std::string &name = request.name;
    const bool begin = name == "crtbegin.o" || name == "crtbeginS.o" || name == "crtend.o";
    const bool init = name == "crti.o" || name == "crtn.o";
    switch (request.target.libc) {
    case Libc::Freebsd:
        return freebsdDirectory(request.target.arch) &&
               (begin || init || name == "crtendS.o" || name == "crt1.o" || name == "Scrt1.o");
    case Libc::Netbsd:
        return netbsdDirectory(request.target.arch) && (begin || init || name == "crt0.o");
    case Libc::Openbsd:
        return openbsdDirectory(request.target.arch) && (begin || name == "crtendS.o" || name == "crt0.o");
    case Libc::None:
    case Libc::Musl:
    case Libc::Glibc:
    case Libc::Mingw:
    case Libc::Darwin:
        return false;
    }
    return false;
}

bool buildBsd(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    std::vector<BsdSource> sources = target.libc == Libc::Freebsd ? freebsdSources(target, request.name)
                                     : target.libc == Libc::Netbsd ? netbsdSources(target, request.name)
                                                                   : openbsdSources(target, request.name);

    PieceRecipe recipe;
    recipe.kind = "bsd-start-" + request.name;
    recipe.target = compileTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    PieceCommand command;
    const std::string output = "@work@/" + request.name;
    if (sources.size() > 1 || target.libc == Libc::Openbsd) {
        command.arguments = {"ld.lld", "-r", "-o", output};
        if (target.libc == Libc::Openbsd)
            command.arguments.insert(command.arguments.begin() + 1, "-x");
    } else {
        command.arguments = {"objcopy"};
    }
    for (size_t index = 0; index < sources.size(); ++index) {
        std::string object = std::to_string(index) + ".o";
        recipe.compiles.push_back({sources[index].path, object, std::move(sources[index].flags)});
        command.arguments.push_back("@work@/obj/" + object);
    }
    if (command.arguments.front() == "objcopy")
        command.arguments.push_back(output);
    recipe.commands.push_back(std::move(command));
    recipe.outputs.push_back(request.name);

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

}

extern const PieceFamily pieceFamily_bsd = {
    "bsd",
    &providesBsd,
    &buildBsd,
};
