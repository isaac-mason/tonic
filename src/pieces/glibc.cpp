#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <set>
#include <string>
#include <vector>

namespace {

struct GlibcVariant {
    const char *directory;
    int minor;
};

const GlibcVariant kGlibcVariants[] = {
    {"glibc-2.32", 32},
    {"glibc-2.33", 33},
    {"glibc-2.34", 34},
};

bool isGlibcTarget(const std::string &name) {
    return name == "x86_64-linux-gnu" || name == "aarch64-linux-gnu";
}

const GlibcVariant *findVariant(const std::string &name, std::string &piece) {
    for (const GlibcVariant &variant : kGlibcVariants) {
        std::string prefix = std::string(variant.directory) + "/";
        if (!startsWith(name, prefix))
            continue;
        piece = name.substr(prefix.size());
        if (piece == "crt1.o" || piece == "Scrt1.o" || piece == "libc_nonshared.a")
            return &variant;
        return nullptr;
    }
    return nullptr;
}

void addIncludeFlag(std::vector<std::string> &flags, const std::string &path) {
    flags.push_back("-I");
    flags.push_back(path);
}

void addArchDirectories(std::vector<std::string> &flags, Arch arch, const std::string &directory, const char *nptl) {
    std::string suffix = nptl ? std::string("/") + nptl : std::string();
    if (arch == Arch::X86_64) {
        addIncludeFlag(flags, directory + "/x86_64" + suffix);
        addIncludeFlag(flags, directory + "/x86" + suffix);
    } else {
        addIncludeFlag(flags, directory + "/aarch64" + suffix);
    }
}

void glibcIncludes(const Target &target, int minor, std::vector<std::string> &flags) {
    const std::string glibc = "@root@/libc/glibc";
    addIncludeFlag(flags, glibc + "/include");
    addArchDirectories(flags, target.arch, glibc + "/sysdeps/unix/sysv/linux", nullptr);
    addArchDirectories(flags, target.arch, glibc + "/sysdeps", "nptl");
    addIncludeFlag(flags, glibc + "/sysdeps/unix/sysv/linux/generic");
    addIncludeFlag(flags, glibc + "/sysdeps/unix/sysv/linux/include");
    addIncludeFlag(flags, glibc + "/sysdeps/unix/sysv/linux");
    addIncludeFlag(flags, glibc + "/sysdeps/nptl");
    addIncludeFlag(flags, glibc + "/sysdeps/pthread");
    addIncludeFlag(flags, glibc + "/sysdeps/unix/sysv");
    addArchDirectories(flags, target.arch, glibc + "/sysdeps/unix", nullptr);
    addIncludeFlag(flags, glibc + "/sysdeps/unix");
    addArchDirectories(flags, target.arch, glibc + "/sysdeps", nullptr);
    addIncludeFlag(flags, glibc + "/sysdeps/generic");
    addIncludeFlag(flags, glibc);
    std::string headerArch = target.arch == Arch::X86_64 ? "x86" : archName(target.arch);
    addIncludeFlag(flags, "@root@/libc/include/" + headerArch + "-linux-gnu");
    addIncludeFlag(flags, "@root@/libc/include/generic-glibc");
    addIncludeFlag(flags, "@root@/libc/include/" + headerArch + "-linux-any");
    addIncludeFlag(flags, "@root@/libc/include/any-linux-any");
    if (minor <= 32) {
        flags.push_back("-Dweak_hidden_alias(name,aliasname)=extern __typeof (name) aliasname __attribute__ ((weak, alias (#name), __visibility__(\"hidden\"))) __attribute_copy__ (name);");
    }
}

void appendFlags(std::vector<std::string> &flags, const std::vector<std::string> &added) {
    flags.insert(flags.end(), added.begin(), added.end());
}

} // namespace

bool providesGlibc(const PieceRequest &request) {
    if (!isGlibcTarget(request.target.name))
        return false;
    std::string piece;
    return findVariant(request.name, piece) != nullptr;
}

bool buildGlibc(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    std::string piece;
    const GlibcVariant *variant = findVariant(request.name, piece);
    if (!variant) {
        error = "unknown glibc piece " + request.name;
        return false;
    }
    const Target &target = request.target;
    const std::string glibc = "@root@/libc/glibc";
    std::string arch = archName(target.arch);

    PieceRecipe recipe;
    recipe.kind = std::string("glibc-") + variant->directory + "-" + piece;
    recipe.target = arch + "-linux-gnu.2." + std::to_string(variant->minor);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::vector<std::string> includes;
    glibcIncludes(target, variant->minor, includes);
    std::string output = std::string(variant->directory) + "/" + piece;

    if (piece == "crt1.o" || piece == "Scrt1.o") {
        bool oldInitFini = variant->minor <= 33;
        std::string startDirectory = target.arch == Arch::X86_64 ? "x86_64" : "aarch64";

        std::vector<std::string> startFlags = commonFlags(target, true);
        appendFlags(startFlags, includes);
        for (const char *flag : {"-w", "-D_LIBC_REENTRANT", "-include"})
            startFlags.push_back(flag);
        startFlags.push_back(glibc + "/include/libc-modules.h");
        startFlags.push_back("-DMODULE_NAME=libc");
        startFlags.push_back("-include");
        startFlags.push_back(glibc + "/include/libc-symbols.h");
        for (const char *flag : {"-DPIC", "-DSHARED", "-DTOP_NAMESPACE=glibc", "-DASSEMBLER", "-Wa,--noexecstack"})
            startFlags.push_back(flag);

        std::vector<std::string> noteFlags = commonFlags(target, true);
        addIncludeFlag(noteFlags, glibc + "/csu");
        appendFlags(noteFlags, includes);
        for (const char *flag : {"-w", "-D_LIBC_REENTRANT", "-DMODULE_NAME=libc", "-DTOP_NAMESPACE=glibc", "-DASSEMBLER", "-Wa,--noexecstack"})
            noteFlags.push_back(flag);

        std::vector<std::string> initFlags = commonFlags(target, true);
        initFlags.push_back("-w");

        recipe.compiles.push_back({glibc + "/sysdeps/" + startDirectory + "/" + (oldInitFini ? "start-2.33.S" : "start.S"),
                                   "start.o", std::move(startFlags)});
        recipe.compiles.push_back({glibc + "/csu/abi-note.S", "abi-note.o", std::move(noteFlags)});
        recipe.compiles.push_back({glibc + "/csu/init.c", "init.o", std::move(initFlags)});

        PieceCommand command;
        command.arguments = {"ld.lld", "-r", "-o", "@work@/" + output, "@work@/obj/start.o", "@work@/obj/abi-note.o",
                             "@work@/obj/init.o"};
        recipe.commands.push_back(std::move(command));
        recipe.outputs.push_back(output);
    } else {
        std::vector<std::string> shared = {"stdlib/atexit.c", "stdlib/at_quick_exit.c",
                                           "sysdeps/pthread/pthread_atfork.c", "debug/stack_chk_fail_local.c"};
        if (variant->minor <= 32) {
            for (const char *name : {"stat", "fstat", "lstat", "stat64", "fstat64", "lstat64", "fstatat", "fstatat64",
                                     "mknodat", "mknod"}) {
                shared.push_back(std::string("io/") + name + "-2.32.c");
            }
        }
        if (variant->minor <= 33)
            shared.push_back("csu/elf-init-2.33.c");

        std::set<std::string> used;
        for (const std::string &source : shared) {
            std::vector<std::string> flags = commonFlags(target, true);
            for (const char *flag : {"-w", "-std=gnu11", "-fgnu89-inline", "-fmerge-all-constants", "-frounding-math",
                                     "-fno-common", "-fmath-errno", "-ftls-model=initial-exec", "-Qunused-arguments"})
                flags.push_back(flag);
            appendFlags(flags, includes);
            flags.push_back("-DNO_INITFINI");
            flags.push_back("-D_LIBC_REENTRANT");
            flags.push_back("-include");
            flags.push_back(glibc + "/include/libc-modules.h");
            flags.push_back("-DMODULE_NAME=libc");
            flags.push_back("-include");
            flags.push_back(glibc + "/include/libc-symbols.h");
            flags.push_back("-DPIC");
            flags.push_back("-DLIBC_NONSHARED=1");
            flags.push_back("-DTOP_NAMESPACE=glibc");
            recipe.compiles.push_back({glibc + "/" + source, pieceObjectName(source, used), std::move(flags)});
        }

        PieceArchive archive;
        archive.name = output;
        for (const PieceCompile &compile : recipe.compiles)
            archive.objects.push_back(compile.object);
        recipe.archives.push_back(std::move(archive));
        recipe.outputs.push_back(output);
    }

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_glibc = {
    "glibc",
    &providesGlibc,
    &buildGlibc,
};
