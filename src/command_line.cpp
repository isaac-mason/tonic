#include "command_line.h"

#include "clang/Basic/Sanitizers.h"
#include "clang/Driver/Types.h"
#include "clang/Options/Options.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Option/Arg.h"
#include "llvm/Option/OptTable.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/TargetParser/Triple.h"

#include "cache.h"
#include "libraries.h"
#include "mingw_implibs.h"
#include "runtimes.h"

#include <cstdlib>
#include <optional>
#include <utility>

using llvm::opt::Arg;
namespace options = clang::options;
namespace types = clang::driver::types;

namespace {

const char sharedCxxOption[] = "-shared-libstdc++";

bool matches(const Arg &argument, llvm::ArrayRef<unsigned> ids) {
    return llvm::any_of(ids, [&](unsigned id) { return argument.getOption().matches(id); });
}

std::vector<types::ID> inputTypes(const CommandLine &line) {
    std::vector<types::ID> result;
    types::ID forced = types::TY_INVALID;
    for (const Arg *argument : line.parsed) {
        if (matches(*argument, {options::OPT_x})) {
            llvm::StringRef name = argument->getValue();
            forced = name == "none" ? types::TY_INVALID : types::lookupTypeForTypeSpecifier(argument->getValue());
        } else if (matches(*argument, {options::OPT_INPUT})) {
            llvm::StringRef extension = llvm::sys::path::extension(argument->getValue());
            types::ID type = forced;
            if (type == types::TY_INVALID && extension.consume_front(".")) {
                type = types::lookupTypeForExtension(extension);
                if (line.cxxMode && type != types::TY_INVALID) {
                    type = types::lookupCXXTypeForCType(type);
                }
            }
            result.push_back(type);
        }
    }
    return result;
}

bool isLinkerFlag(llvm::StringRef token, llvm::ArrayRef<const char *> names) {
    return llvm::any_of(names, [&](const char *name) { return token == name; });
}

unsigned mostMacosLinkerValues(llvm::StringRef option) {
    if (option == "-rename_section") {
        return 4;
    }
    if (isLinkerFlag(option, {"-platform_version", "-sectalign", "-sectcreate", "-sectorder", "-segcreate", "-segprot"})) {
        return 3;
    }
    if (isLinkerFlag(option, {"-add_empty_section", "-alias", "-move_to_ro_segment", "-move_to_rw_segment", "-rename_segment",
                              "-sectobjectsymbols", "-section_order", "-seg_page_size", "-segaddr"})) {
        return 2;
    }
    return 1;
}

struct LibraryScan {
    const Target &target;
    const Sysroot &sysroot;
    LinkOptions &link;
    std::vector<std::string> directories;
    std::vector<bool> saved;
    bool staticOnly = false;
    bool findsShared = false;
    bool unwindArchive = false;
    bool unwindShared = false;
    std::vector<std::vector<std::string>> kept = {};
    std::optional<size_t> awaitsName = {};

    bool provides(llvm::StringRef name) {
        LibraryKind kind = findLibrary(target, name, directories, staticOnly);
        if (kind != LibraryKind::Missing) {
            findsShared = findsShared || kind == LibraryKind::Shared;
            return false;
        }
        LibraryRole role = libraryRole(target, name);
        if (target.libc == Libc::Bionic && (role == LibraryRole::None || role == LibraryRole::Libc || name == "stdc++")) {
            link.androidLibraries = true;
            return false;
        }
        switch (role) {
        case LibraryRole::Libc:
            link.libc = true;
            return true;
        case LibraryRole::CompilerRuntime:
            link.compilerRuntime = true;
            return true;
        case LibraryRole::Cxx:
            link.cxx = true;
            return true;
        case LibraryRole::Unwinder:
            unwindArchive = true;
            link.unwinder = true;
            return true;
        case LibraryRole::CompilerRuntimeAndUnwinder:
            unwindShared = true;
            link.compilerRuntime = true;
            link.unwinder = true;
            return true;
        case LibraryRole::None:
            break;
        }
        if (target.libc != Libc::Mingw || !mingwImportLibraryAvailable(target, sysroot, name.str())) {
            return false;
        }
        if (!llvm::is_contained(link.importLibraries, name)) {
            link.importLibraries.push_back(name.str());
        }
        return true;
    }

    void readFlag(llvm::StringRef token) {
        if (isLinkerFlag(token, {"-Bstatic", "-static", "-dn", "-non_shared"})) staticOnly = true;
        if (isLinkerFlag(token, {"-Bdynamic", "-dy", "-call_shared"})) staticOnly = false;
        if (token == "--push-state") saved.push_back(staticOnly);
        if (token == "--pop-state" && !saved.empty()) {
            staticOnly = saved.back();
            saved.pop_back();
        }
        if (isLinkerFlag(token, {"-shared", "--shared", "-dll", "--dll", "-dylib", "-bundle"})) link.shared = true;
        if (isLinkerFlag(token, {"-pie", "--pie"})) link.pie = true;
    }

    void keep(llvm::ArrayRef<const char *> tokens) {
        size_t current = kept.size();
        kept.emplace_back();
        for (llvm::StringRef token : tokens) {
            if (awaitsName) {
                size_t holder = *std::exchange(awaitsName, std::nullopt);
                if (provides(token)) {
                    kept[holder].pop_back();
                } else {
                    kept[current].push_back(token.str());
                }
                continue;
            }
            llvm::StringRef name = token;
            if (isLinkerFlag(token, {"-l", "-library", "--library"})) {
                awaitsName = current;
            } else if ((name.consume_front("--library=") || name.consume_front("-library=") || name.consume_front("-l")) && !name.empty() && provides(name)) {
                continue;
            }
            readFlag(token);
            kept[current].push_back(token.str());
        }
    }
};

bool linksRelocatable(const CommandLine &line) {
    return llvm::any_of(line.parsed, [](const Arg *argument) {
        return matches(*argument, {options::OPT_r}) ||
               (matches(*argument, {options::OPT_Wl_COMMA, options::OPT_Xlinker}) &&
                llvm::any_of(argument->getValues(), [](llvm::StringRef token) {
                    return isLinkerFlag(token, {"-r", "-relocatable", "--relocatable"});
                }));
    });
}

bool usesFlatNamespace(const llvm::opt::InputArgList &parsed) {
    return parsed.hasArg(options::OPT_flat__namespace) || llvm::any_of(parsed, [](const Arg *argument) {
        return matches(*argument, {options::OPT_Wl_COMMA, options::OPT_Xlinker}) &&
               llvm::is_contained(argument->getValues(), llvm::StringRef("-flat_namespace"));
    });
}

std::string multiarchName(const Target &target) {
    std::string arch = archName(target.arch);
    if (target.libc == Libc::Bionic) return target.name;
    std::string abi = target.libc == Libc::Musl ? "musl" : "gnu";
    switch (archFamily(target.arch)) {
    case ArchFamily::Arm:
        arch = "arm";
        abi = target.abi == Abi::Gnu ? "gnueabihf" : target.abi == Abi::Gnusf ? "gnueabi" : target.abi == Abi::Musl ? "musleabihf" : abiName(target.abi);
        break;
    case ArchFamily::Mips:
        if (target.arch == Arch::Mipsf32 || target.arch == Arch::Mipsf64) arch = "mips";
        if (target.arch == Arch::Mipsf32el || target.arch == Arch::Mipsf64el) arch = "mipsel";
        if (target.arch == Arch::Mipsr6) arch = "mipsisa32r6";
        if (target.arch == Arch::Mipsr6el) arch = "mipsisa32r6el";
        if (target.arch == Arch::Mips64r6) arch = "mipsisa64r6";
        if (target.arch == Arch::Mips64r6el) arch = "mipsisa64r6el";
        if (pointerBits(target) == 64 && target.abi == Abi::Gnu) abi = "gnuabi64";
        if (target.abi == Abi::Gnun32) abi = "gnuabin32";
        break;
    case ArchFamily::X86:
        if (target.arch == Arch::X86) arch = "i386";
        if (target.abi == Abi::Gnux32) abi = "gnux32";
        break;
    case ArchFamily::Aarch64:
    case ArchFamily::Wasm:
    case ArchFamily::Hexagon:
    case ArchFamily::Loongarch:
    case ArchFamily::Powerpc:
    case ArchFamily::Riscv:
    case ArchFamily::S390x:
    case ArchFamily::Sparc:
        break;
    }
    return arch + "-linux-" + abi;
}

std::vector<std::string> sysrootLibraryDirectories(const std::string &sysroot, const Target &target) {
    if (sysroot.empty() || target.os != Os::Linux) {
        return {};
    }
    std::string triple = multiarchName(target);
    return {sysroot + "/lib/" + triple, sysroot + "/usr/lib/" + triple, sysroot + "/lib", sysroot + "/usr/lib"};
}

std::vector<std::string> librarySearchDirectories(const CommandLine &line, const Target &target) {
    std::string sysroot = line.parsed.getLastArgValue(options::OPT__sysroot_EQ).str();
    std::vector<std::string> directories;
    std::string cache, variable, error;
    bool hasCache = resolveGlobalCacheRoot(cache, variable, error);
    auto add = [&](llvm::StringRef directory) {
        bool relative = !sysroot.empty() && (directory.consume_front("=") || directory.consume_front("$SYSROOT"));
        std::string path = (relative ? sysroot : "") + directory.str();
        if (!hasCache || !llvm::sys::fs::equivalent(llvm::sys::path::parent_path(path), cache + "/o")) {
            directories.push_back(path);
        }
    };
    bool separate = false;
    for (const Arg *argument : line.parsed) {
        if (matches(*argument, {options::OPT_L})) {
            add(argument->getValue());
        } else if (matches(*argument, {options::OPT_Wl_COMMA, options::OPT_Xlinker})) {
            for (llvm::StringRef value : argument->getValues()) {
                if (separate) {
                    add(value);
                    separate = false;
                } else if (isLinkerFlag(value, {"-L", "-library-path", "--library-path"})) {
                    separate = true;
                } else if (value.consume_front("--library-path=") || value.consume_front("-library-path=") || value.consume_front("-L")) {
                    add(value);
                }
            }
        }
    }
    llvm::append_range(directories, sysrootLibraryDirectories(sysroot, target));
    return directories;
}

bool namesSharedLibrary(llvm::StringRef path) {
    llvm::StringRef name = llvm::sys::path::filename(path);
    return name.ends_with(".so") || name.contains(".so.");
}

}

size_t CommandLine::endOf(const Arg &argument) const {
    for (const Arg *other : parsed) {
        if (other->getIndex() > argument.getIndex()) {
            return other->getIndex();
        }
    }
    return words.size();
}

void CommandLine::drop(const Arg &argument) {
    size_t end = endOf(argument);
    for (size_t i = argument.getIndex(); i < end; i++) {
        words[i].dropped = !words[i].lineEnd;
    }
}

void CommandLine::drop(llvm::ArrayRef<unsigned> ids) {
    for (const Arg *argument : parsed) {
        if (matches(*argument, ids)) {
            drop(*argument);
        }
    }
}

void CommandLine::silence(llvm::ArrayRef<unsigned> ids) {
    bool ignored = false;
    for (const Arg *argument : parsed) {
        if (matches(*argument, {options::OPT_start_no_unused_arguments, options::OPT_end_no_unused_arguments})) {
            ignored = argument->getOption().matches(options::OPT_start_no_unused_arguments);
        } else if (!ignored && matches(*argument, ids)) {
            size_t end = endOf(*argument);
            for (size_t i = argument->getIndex(); i < end; i++) {
                words[i].silent = true;
            }
        }
    }
}

void CommandLine::replace(const Arg &argument, const std::string &text) {
    drop(argument);
    words[argument.getIndex()].text = text;
    words[argument.getIndex()].dropped = false;
}

std::vector<std::string> CommandLine::remaining() const {
    std::vector<std::string> texts;
    for (const Word &word : words) {
        if (!word.dropped && !word.lineEnd) {
            texts.push_back(word.text);
        }
    }
    return texts;
}

CommandLine parseCommandLine(llvm::ArrayRef<const char *> arguments, bool clMode, bool cxxMode) {
    unsigned missingIndex = 0;
    unsigned missingCount = 0;
    llvm::opt::Visibility visibility(clMode ? options::CLOption : options::ClangOption);
    CommandLine line{clang::getDriverOptTable().ParseArgs(arguments, missingIndex, missingCount, visibility), {}, cxxMode};
    for (const char *argument : arguments) {
        line.words.push_back({argument ? argument : "", argument == nullptr, false});
    }
    bool mayIgnore = false;
    for (const Arg *argument : line.parsed) {
        if (matches(*argument, {options::OPT_start_no_unused_arguments, options::OPT_end_no_unused_arguments})) {
            mayIgnore = matches(*argument, {options::OPT_start_no_unused_arguments});
        } else if (matches(*argument, {options::OPT_static_libstdcxx})) {
            line.sharedCxx = false;
        } else if (!clMode && matches(*argument, {options::OPT_UNKNOWN}) && argument->getSpelling() == sharedCxxOption) {
            line.sharedCxx = true;
            line.mayIgnoreSharedCxx = mayIgnore;
            line.drop(*argument);
        }
    }
    for (unsigned id : {options::OPT__sysroot_EQ, options::OPT_isysroot}) {
        if (line.parsed.getLastArgValue(id).empty()) {
            line.drop({id});
        }
    }
    return line;
}

std::string unusedSharedCxx(const CommandLine &line, const LinkOptions &link) {
    if (!line.sharedCxx || link.sharedCxx || line.mayIgnoreSharedCxx || line.parsed.hasArg(options::OPT_Qunused_arguments)) {
        return "";
    }
    return sharedCxxOption;
}

bool stopsBeforeLinking(const CommandLine &line) {
    if (line.parsed.hasArg(options::OPT_c, options::OPT_S, options::OPT_E, options::OPT_M, options::OPT_MM) ||
        line.parsed.hasArg(options::OPT__SLASH_EP, options::OPT__SLASH_P) ||
        line.parsed.hasArg(options::OPT__precompile, options::OPT__precompile_reduced_bmi, options::OPT_extract_api, options::OPT_fmodule_header, options::OPT_fmodule_header_EQ) ||
        line.parsed.hasArg(options::OPT_fsyntax_only, options::OPT_print_supported_cpus, options::OPT_print_enabled_extensions, options::OPT_module_file_info, options::OPT_verify_pch) ||
        line.parsed.hasArg(options::OPT_rewrite_objc, options::OPT_rewrite_legacy_objc, options::OPT__analyze, options::OPT_emit_cir, options::OPT_emit_ast)) {
        return true;
    }
    std::vector<types::ID> inputs = inputTypes(line);
    return !inputs.empty() && llvm::all_of(inputs, [](types::ID type) {
        return type != types::TY_INVALID && types::onlyPrecompileType(type);
    });
}

bool hasCxxInput(const CommandLine &line) {
    return llvm::any_of(inputTypes(line), [](types::ID type) {
        return type != types::TY_INVALID && types::isCXX(type);
    });
}

bool usesCxxModules(const CommandLine &line) {
    if (line.parsed.hasArg(options::OPT_fmodule_file, options::OPT_fprebuilt_module_path) ||
        line.parsed.hasFlag(options::OPT_fmodules_driver, options::OPT_fno_modules_driver, false))
        return true;
    return llvm::any_of(inputTypes(line), [](types::ID type) {
        return type == types::TY_CXXModule || type == types::TY_CXXStdModule;
    });
}

bool compilesCxx(const CommandLine &line) {
    return line.cxxMode || hasCxxInput(line);
}

void silenceHandledOptions(CommandLine &line, const Target &target, bool linking) {
    bool cxx = compilesCxx(line);
    if (llvm::any_of(inputTypes(line), [](types::ID type) { return type != types::TY_INVALID && types::getPreprocessedType(type) != types::TY_INVALID; })) {
        line.silence({options::OPT_nostdinc, options::OPT_nobuiltininc, options::OPT_nostdlibinc, options::OPT_nostdincxx, options::OPT_stdlibxx_isystem});
        if (cxx) {
            line.silence({options::OPT_stdlib_EQ});
        }
        if (target.isDarwin) {
            line.drop({options::OPT_ibuiltininc});
        }
    }
    if (!linking) {
        return;
    }
    line.silence({options::OPT_rtlib_EQ, options::OPT_pthread, options::OPT_pg, options::OPT_fopenmp, options::OPT_fopenmp_EQ, options::OPT_fno_openmp});
    if (cxx) {
        line.silence({options::OPT_stdlib_EQ});
    }
    if (target.isDarwin) {
        line.silence({options::OPT_shared_libgcc, options::OPT_static_libsan, options::OPT_pthreads});
        return;
    }
    line.silence({options::OPT_unwindlib_EQ, options::OPT_static_libgcc, options::OPT_nolibc});
    if (cxx) {
        line.silence({options::OPT_static_libstdcxx});
    }
    if (target.isWindows) {
        line.silence({options::OPT_shared_libgcc, options::OPT_mthreads, options::OPT_coverage});
    } else {
        line.silence({options::OPT_shared_libgcc, options::OPT_rdynamic, options::OPT_pthreads, options::OPT_static_openmp});
    }
}

bool enablesSanitizer(const CommandLine &line, llvm::StringRef name) {
    bool enabled = false;
    for (const Arg *argument : line.parsed) {
        bool enables = matches(*argument, {options::OPT_fsanitize_EQ});
        if (enables || matches(*argument, {options::OPT_fno_sanitize_EQ})) {
            if (llvm::any_of(argument->getValues(), [&](llvm::StringRef value) { return value == name; })) {
                enabled = enables;
            }
        }
    }
    return enabled;
}

bool definesMacro(const CommandLine &line, llvm::StringRef define) {
    define.consume_front("-D");
    llvm::StringRef name = define.split('=').first;
    return llvm::any_of(line.parsed, [&](const Arg *argument) {
        return matches(*argument, {options::OPT_D, options::OPT_U}) &&
               llvm::StringRef(argument->getValue()).take_until([](char c) { return c == '=' || c == '('; }) == name;
    });
}

std::string takeTargetName(CommandLine &line) {
    std::string name = line.parsed.getLastArgValue(options::OPT_target, "").str();
    if (const Arg *argument = line.parsed.getLastArg(options::OPT_target, options::OPT_target_legacy_spelling)) {
        name = argument->getValue();
    }
    line.drop({options::OPT_target, options::OPT_target_legacy_spelling});
    return name;
}

static const char *otherWidthArch(Arch arch, bool wide) {
    switch (arch) {
    case Arch::X86_64: return wide ? nullptr : "i386";
    case Arch::X86: return wide ? "x86_64" : nullptr;
    case Arch::Aarch64: return wide ? nullptr : "arm";
    case Arch::Aarch64be: return wide ? nullptr : "armeb";
    case Arch::Arm:
    case Arch::Thumb: return wide ? "aarch64" : nullptr;
    case Arch::Armeb:
    case Arch::Thumbeb: return wide ? "aarch64be" : nullptr;
    case Arch::Loongarch32: return wide ? "loongarch64" : nullptr;
    case Arch::Loongarch64: return wide ? nullptr : "loongarch32";
    case Arch::Mips:
    case Arch::Mipsf32:
    case Arch::Mipsf64:
    case Arch::Mipsf64n8:
    case Arch::Mipsn8: return wide ? "mips64" : nullptr;
    case Arch::Mipsel:
    case Arch::Mipsf32el:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8el: return wide ? "mips64el" : nullptr;
    case Arch::Mipsr6: return wide ? "mips64r6" : nullptr;
    case Arch::Mipsr6el: return wide ? "mips64r6el" : nullptr;
    case Arch::Mips64:
    case Arch::Mips64n8: return wide ? nullptr : "mips";
    case Arch::Mips64el:
    case Arch::Mips64n8el: return wide ? nullptr : "mipsel";
    case Arch::Mips64r6: return wide ? nullptr : "mipsr6";
    case Arch::Mips64r6el: return wide ? nullptr : "mipsr6el";
    case Arch::Powerpc: return wide ? "powerpc64" : nullptr;
    case Arch::Powerpc64: return wide ? nullptr : "powerpc";
    case Arch::Powerpc64le: return wide ? nullptr : "powerpcle";
    case Arch::Riscv32: return wide ? "riscv64" : nullptr;
    case Arch::Riscv64: return wide ? nullptr : "riscv32";
    case Arch::Sparc: return wide ? "sparc64" : nullptr;
    case Arch::Sparc64: return wide ? nullptr : "sparc";
    case Arch::Wasm32: return wide ? "wasm64" : nullptr;
    case Arch::Wasm64: return wide ? nullptr : "wasm32";
    case Arch::Hexagon:
    case Arch::S390x: return nullptr;
    }
    return nullptr;
}

static std::string targetChosenByWidth(const Arg &argument, const Target &target) {
    llvm::StringRef system = llvm::StringRef(target.name).split('-').second;
    if (target.libc == Libc::Bionic && matches(argument, {options::OPT_m16, options::OPT_mx32}))
        return "x86-linux-android";
    if (matches(argument, {options::OPT_m16}) && target.arch == Arch::X86_64 && target.isDarwin) {
        return "i386-" + system.str();
    }
    if (matches(argument, {options::OPT_mx32}) && target.arch == Arch::X86_64 && target.abi != Abi::Gnux32 && target.abi != Abi::Muslx32) {
        return "x86_64-" + system.split('-').first.str() + (target.libc == Libc::Musl ? "-muslx32" : "-gnux32");
    }
    if (matches(argument, {options::OPT_m64}) && (target.abi == Abi::Gnux32 || target.abi == Abi::Muslx32)) {
        return std::string("x86_64-linux-") + (target.libc == Libc::Musl ? "musl" : "gnu");
    }
    if (!matches(argument, {options::OPT_m32}) && !matches(argument, {options::OPT_m64})) {
        return "";
    }
    const char *other = otherWidthArch(target.arch, matches(argument, {options::OPT_m64}));
    return other ? std::string(other) + "-" + system.str() : "";
}

static std::string targetChosenByVersion(const Arg &argument, const Target &target) {
    std::string arch = std::string(archName(target.arch)) + "-";
    if (matches(argument, {options::OPT_mtargetos_EQ})) {
        llvm::StringRef name = argument.getValue();
        llvm::Triple triple("unknown-apple-" + name);
        return triple.isiOS() || triple.isWatchOS() || triple.isXROS() ? arch + name.str() : "";
    }
    if (matches(argument, {options::OPT_mios_version_min_EQ, options::OPT_mios_simulator_version_min_EQ})) {
        return arch + "ios";
    }
    if (matches(argument, {options::OPT_mtvos_version_min_EQ, options::OPT_mtvos_simulator_version_min_EQ})) {
        return arch + "tvos";
    }
    if (matches(argument, {options::OPT_mwatchos_version_min_EQ, options::OPT_mwatchos_simulator_version_min_EQ})) {
        return arch + "watchos";
    }
    return "";
}

static bool checkIosSdk(const Target &target, const std::string &path, std::string &error) {
    if (path.empty())
        return true;
    llvm::StringRef expected = target.os == Os::Ios ? "iphoneos" : "iphonesimulator";
    auto settings = llvm::MemoryBuffer::getFile(path + "/SDKSettings.json");
    if (settings) {
        auto value = llvm::json::parse((*settings)->getBuffer());
        if (!value) {
            llvm::consumeError(value.takeError());
        } else if (const auto *object = value->getAsObject()) {
            const auto *properties = object->getObject("DefaultProperties");
            if (properties && properties->getString("PLATFORM_NAME") == expected)
                return true;
        }
    }
    error = "'" + path + "' is not an " + expected.str() + " SDK for " + target.name;
    return false;
}

static bool chooseIosMinimum(CommandLine &line, Target &target, std::string &error) {
    auto choose = [&](llvm::StringRef version, const std::string &option) {
        Target chosen;
        if (!parseTarget(target.name + "." + version.str(), chosen, error))
            return false;
        if (target.hasOsVersion && target.clangTriple != chosen.clangTriple) {
            error = "'" + option + "' disagrees with target '" + target.clangTriple + "'";
            return false;
        }
        target = chosen;
        return true;
    };
    bool simulator = target.os == Os::IosSimulator;
    for (const Arg *argument : line.parsed) {
        if (matches(*argument, {options::OPT_arch})) {
            if (llvm::StringRef(argument->getValue()) == "arm64")
                continue;
            error = "unsupported architecture '" + argument->getAsString(line.parsed) + "' for " + target.name + ", expected arm64";
            return false;
        }
        if (!matches(*argument, {options::OPT_mios_version_min_EQ, options::OPT_mios_simulator_version_min_EQ,
                                 options::OPT_mmacos_version_min_EQ, options::OPT_mtargetos_EQ}))
            continue;
        llvm::StringRef version = argument->getValue();
        bool matchesSystem = matches(*argument, {simulator ? options::OPT_mios_simulator_version_min_EQ : options::OPT_mios_version_min_EQ});
        if (matches(*argument, {options::OPT_mtargetos_EQ}))
            matchesSystem = version.consume_front("ios") && version.consume_back("-simulator") == simulator && !version.contains('-');
        std::string option = argument->getAsString(line.parsed);
        if (!matchesSystem) {
            error = "'" + option + "' disagrees with target '" + target.name + "'";
            return false;
        }
        if (!choose(version, option))
            return false;
        // Clang refuses -mtargetos with -target. The triple now carries the minimum.
        line.drop(*argument);
    }
    const char *minimum = std::getenv("IPHONEOS_DEPLOYMENT_TARGET");
    return !minimum || !*minimum || choose(minimum, std::string("IPHONEOS_DEPLOYMENT_TARGET=") + minimum);
}

bool checkTargetOptions(CommandLine &line, Target &target, std::string &error) {
    if (target.libc == Libc::Bionic || isIos(target)) {
        for (const Arg *argument : line.parsed) {
            if (target.libc == Libc::Bionic && matches(*argument, {options::OPT_Wl_COMMA, options::OPT_Xlinker})) {
                for (llvm::StringRef word : argument->getValues()) {
                    if (isLinkerFlag(word, {"-static", "--static", "-static-pie", "-no-pie", "--no-pie", "-nopie"})) {
                        error = "'" + word.str() + "' is not supported for " + target.name;
                        return false;
                    }
                }
            }
            if ((target.libc == Libc::Bionic && matches(*argument, {options::OPT_static, options::OPT_static_pie, options::OPT_no_pie, options::OPT_nopie})) ||
                matches(*argument, {options::OPT_pg, options::OPT_coverage, options::OPT_fcreate_profile,
                                    options::OPT_fprofile_generate_cold_function_coverage, options::OPT_fprofile_generate_cold_function_coverage_EQ})) {
                error = "'" + argument->getAsString(line.parsed) + "' is not supported for " + target.name;
                return false;
            }
        }
        const auto &args = line.parsed;
        if (args.hasFlag(options::OPT_fprofile_generate, options::OPT_fprofile_generate_EQ, options::OPT_fno_profile_generate, false) ||
            args.hasFlag(options::OPT_fcs_profile_generate, options::OPT_fcs_profile_generate_EQ, options::OPT_fno_profile_generate, false) ||
            args.hasFlag(options::OPT_fprofile_instr_generate, options::OPT_fprofile_instr_generate_EQ, options::OPT_fno_profile_instr_generate, false) ||
            args.hasFlag(options::OPT_fprofile_arcs, options::OPT_fno_profile_arcs, false) ||
            args.hasFlag(options::OPT_fcoverage_mapping, options::OPT_fno_coverage_mapping, false) ||
            args.hasFlag(options::OPT_fxray_instrument, options::OPT_fno_xray_instrument, false)) {
            error = "profile, coverage or XRay instrumentation is not supported for " + target.name;
            return false;
        }
    }
    auto refuses = [&](const Arg &argument, const std::string &name) {
        if (name.empty()) {
            return false;
        }
        std::string option = argument.getAsString(line.parsed);
        Target chosen;
        std::string unsupported;
        if (parseTarget(name, chosen, unsupported) && !(target.os == Os::Macos && isIos(chosen))) {
            error = "'" + option + "' chooses another target than '" + target.name + "'; use -target " + name;
        } else {
            error = "unsupported target '" + name + "' chosen by '" + option + "'";
        }
        return true;
    };
    const Arg *width = line.parsed.getLastArg(options::OPT_m64, options::OPT_mx32, options::OPT_m32, options::OPT_m16);
    if (width && refuses(*width, targetChosenByWidth(*width, target))) {
        return false;
    }
    if (isIos(target)) {
        std::string headers = namedSdk(line, target, SdkUse::Headers);
        std::string linking = namedSdk(line, target, SdkUse::Linking);
        if (!chooseIosMinimum(line, target, error) || !checkIosSdk(target, headers, error) ||
            (linking != headers && !checkIosSdk(target, linking, error)))
            return false;
    }
    return !target.isDarwin || llvm::none_of(line.parsed, [&](const Arg *argument) {
        return !line.words[argument->getIndex()].dropped && refuses(*argument, targetChosenByVersion(*argument, target));
    });
}

bool chooseLinker(CommandLine &line, const std::string &self, bool linking, std::string &error) {
    if (!linking) {
        return true;
    }
    if (const Arg *argument = line.parsed.getLastArg(options::OPT_ld_path_EQ)) {
        llvm::StringRef path = argument->getValue();
        if (!path.empty() && !llvm::sys::fs::equivalent(path, self)) {
            error = "invalid linker name in argument '" + argument->getAsString(line.parsed) + "'";
            return false;
        }
    } else if (const Arg *argument = line.parsed.getLastArg(options::OPT_fuse_ld_EQ)) {
        llvm::StringRef name = argument->getValue();
        if (!name.empty() && name != "ld" && name != "lld") {
            error = "invalid linker name in argument '" + argument->getAsString(line.parsed) + "'";
            return false;
        }
    }
    line.drop({options::OPT_ld_path_EQ, options::OPT_fuse_ld_EQ});
    return true;
}

bool userProvidesFile(const CommandLine &line, const Target &target, llvm::StringRef name) {
    std::string sysroot = line.parsed.getLastArgValue(options::OPT__sysroot_EQ).str();
    std::vector<std::string> directories = line.parsed.getAllArgValues(options::OPT_B);
    llvm::append_range(directories, line.parsed.getAllArgValues(options::OPT_resource_dir));
    llvm::append_range(directories, sysrootLibraryDirectories(sysroot, target));
    if (!sysroot.empty() && target.isWindows) {
        directories.push_back(sysroot + "/" + archName(target.arch) + "-w64-mingw32/lib");
        directories.push_back(sysroot + "/lib");
    }
    return llvm::any_of(directories, [&](const std::string &directory) {
        llvm::SmallString<256> path(directory);
        llvm::sys::path::append(path, name);
        return llvm::sys::fs::exists(path);
    });
}

SystemHeaders systemHeaders(const CommandLine &line, const Target &target) {
    SystemHeaders headers;
    bool none = line.parsed.hasArg(options::OPT_nostdinc);
    headers.builtin = !none && !line.parsed.hasArg(options::OPT_nobuiltininc);
    if (target.isDarwin && line.parsed.hasArg(options::OPT_ibuiltininc)) {
        headers.builtin = line.parsed.hasFlag(options::OPT_ibuiltininc, options::OPT_nobuiltininc, false);
    }
    headers.libc = !none && !line.parsed.hasArg(options::OPT_nostdlibinc);
    headers.cxx = headers.libc && !line.parsed.hasArg(options::OPT_nostdincxx, options::OPT_stdlibxx_isystem);
    return headers;
}

std::string namedSdk(const CommandLine &line, const Target &target, SdkUse use) {
    if (!target.isDarwin) {
        return "";
    }
    llvm::StringRef headers = line.parsed.getLastArgValue(options::OPT_isysroot);
    llvm::StringRef linking = line.parsed.getLastArgValue(options::OPT__sysroot_EQ);
    if (use == SdkUse::Headers ? headers.empty() : !linking.empty()) {
        return linking.str();
    }
    return headers.str();
}

void applyMacosMinimum(const CommandLine &line, Target &target, bool usesHost) {
    if (target.os != Os::Macos || target.hasOsVersion) {
        return;
    }
    bool option = line.parsed.hasArg(options::OPT_mmacos_version_min_EQ, options::OPT_mtargetos_EQ);
    const char *environment = std::getenv("MACOSX_DEPLOYMENT_TARGET");
    if ((usesHost || target.usesDarwinVersion) && (option || (environment && *environment))) {
        target.clangTriple = std::string(archName(target.arch)) + "-apple-darwin";
    } else if (option) {
        target.clangTriple = std::string(archName(target.arch)) + "-apple-macos";
    }
}

static bool chooseOpenMp(const llvm::opt::InputArgList &parsed, const Target &target, LibraryScan &scan, std::string &error) {
    if (target.flavor == LinkerFlavor::Wasm || !parsed.hasFlag(options::OPT_fopenmp, options::OPT_fopenmp_EQ, options::OPT_fno_openmp, false)) {
        return true;
    }
    const Arg *argument = parsed.getLastArg(options::OPT_fopenmp_EQ);
    llvm::StringRef name = argument ? argument->getValue() : "libomp";
    if (!llvm::is_contained({"libomp", "libgomp", "libiomp5"}, name)) {
        error = "unsupported argument '" + name.str() + "' to option '" + argument->getSpelling().str() + "'";
        return false;
    }
    std::string library = name.drop_front(3).str();
    if (target.isWindows && library == "iomp5") {
        library = "iomp5md";
    }
    scan.link.staticOpenMp = (target.os == Os::Linux || isBsd(target)) && parsed.hasArg(options::OPT_static_openmp);
    scan.staticOnly = scan.staticOnly || scan.link.staticOpenMp;
    if (!scan.provides(library)) {
        scan.link.openMp = library;
    }
    return true;
}

static bool checkLibraryNames(const llvm::opt::InputArgList &parsed, const Target &target, std::string &error) {
    const Arg *runtime = parsed.getLastArg(options::OPT_rtlib_EQ);
    llvm::StringRef name = runtime ? runtime->getValue() : "";
    bool invalid = runtime && !llvm::is_contained({"compiler-rt", "libgcc", "platform"}, name);
    if (target.isDarwin) {
        if (invalid || (name == "libgcc" && parsed.getLastArgValue(options::OPT_unwindlib_EQ) == "libunwind")) {
            error = "unsupported runtime library '" + name.str() + "' for platform 'darwin'";
            return false;
        }
        return true;
    }
    if (invalid) {
        error = "invalid runtime library name in argument '" + runtime->getAsString(parsed) + "'";
        return false;
    }
    if (target.libc == Libc::Mingw && (name == "libgcc" || name == "platform")) {
        return true;
    }
    const Arg *unwinder = parsed.getLastArg(options::OPT_unwindlib_EQ);
    if (unwinder && !llvm::is_contained({"", "none", "platform", "libunwind", "libgcc"}, llvm::StringRef(unwinder->getValue()))) {
        error = "invalid unwind library name in argument '" + unwinder->getAsString(parsed) + "'";
        return false;
    }
    bool libgcc = name == "libgcc" || (name == "platform" && target.os == Os::Linux && target.libc != Libc::Bionic);
    if (libgcc && unwinder && llvm::StringRef(unwinder->getValue()) == "libunwind") {
        error = "--rtlib=libgcc requires --unwindlib=libgcc";
        return false;
    }
    return true;
}

static bool usesCxxLibrary(const CommandLine &line, const Target &target, bool linking) {
    bool preprocesses = llvm::any_of(inputTypes(line), [](types::ID type) {
        return type != types::TY_INVALID && types::isCXX(type) && types::getPreprocessedType(type) != types::TY_INVALID;
    });
    if (preprocesses && systemHeaders(line, target).cxx) {
        return true;
    }
    return linking && line.cxxMode && !line.parsed.hasArg(options::OPT_nostdlib, options::OPT_nodefaultlibs, options::OPT_nostdlibxx) &&
           !((target.os == Os::Linux || isBsd(target)) && line.parsed.hasArg(options::OPT_r));
}

static bool checkCxxLibraryName(const CommandLine &line, const Target &target, bool linking, std::string &error) {
    const Arg *library = line.parsed.getLastArg(options::OPT_stdlib_EQ);
    if (!library || !usesCxxLibrary(line, target, linking)) {
        return true;
    }
    llvm::StringRef name = library->getValue();
    if (name == "libc++" || name == "libstdc++" || (name == "platform" && target.flavor != LinkerFlavor::Wasm)) {
        return true;
    }
    error = "invalid library name in argument '" + library->getAsString(line.parsed) + "'";
    return false;
}

static bool checkSharedCxx(const CommandLine &line, const Target &target, const LinkOptions &link, std::string &error) {
    std::string option = sharedCxxOption;
    if (target.libc == Libc::None) {
        error = option + " is not supported for " + target.name;
        return false;
    }
    if (const Arg *argument = line.parsed.getLastArg(options::OPT_static, options::OPT_static_pie, options::OPT_dynamic);
        argument && !matches(*argument, {options::OPT_dynamic})) {
        error = option + " cannot be used with " + argument->getSpelling().str();
        return false;
    }
    if (usesThreadSanitizer(line.remaining())) {
        error = option + " cannot be used with -fsanitize=thread";
        return false;
    }
    if (!sharedUnwinderFile(target).empty() && line.parsed.hasArg(options::OPT_static_libgcc)) {
        error = option + " needs the shared unwinder for " + target.name + ", so it cannot be used with -static-libgcc";
        return false;
    }
    if (target.libc == Libc::Glibc && link.unwinder && link.unwindLink == UnwindLink::Archive) {
        error = option + " needs the system's libgcc_s.so.1 for " + target.name + ", so it cannot be used with -static-libgcc or libunwind";
        return false;
    }
    return true;
}

bool resolveLinkOptions(CommandLine &line, const Target &target, const Sysroot &sysroot, bool linking, LinkOptions &link, std::string &error) {
    const llvm::opt::InputArgList &parsed = line.parsed;
    if (!checkCxxLibraryName(line, target, linking, error)) {
        return false;
    }
    if (!linking) {
        line.drop({options::OPT_dynamic});
        return true;
    }
    if (target.isDarwin && usesFlatNamespace(parsed)) {
        error = "-flat_namespace is not supported for " + target.name;
        return false;
    }
    link.shared = parsed.hasArg(options::OPT_shared, options::OPT_dynamiclib, options::OPT_bundle, options::OPT_mdll);
    link.relocatable = linksRelocatable(line);
    link.pie = parsed.hasArg(options::OPT_static_pie) || parsed.hasFlag(options::OPT_pie, options::OPT_no_pie, false);
    if (target.libc == Libc::Bionic) {
        link.androidPad = parsed.hasFlag(options::OPT_fandroid_pad_segment, options::OPT_fno_android_pad_segment, false);
        line.drop({options::OPT_fandroid_pad_segment, options::OPT_fno_android_pad_segment});
    }
    link.unicodeEntry = parsed.hasArg(options::OPT_municode);
    link.verbose = parsed.hasArg(options::OPT_v);

    bool noLibraries = parsed.hasArg(options::OPT_nostdlib, options::OPT_nodefaultlibs);
    link.startFiles = !parsed.hasArg(options::OPT_nostdlib, options::OPT_nostartfiles);
    link.defaultLibraries = !noLibraries;
    link.compilerRuntime = !noLibraries;
    link.libc = !noLibraries && !parsed.hasArg(options::OPT_nolibc);
    link.cxxLibrary = !noLibraries && !parsed.hasArg(options::OPT_nostdlibxx);
    link.cxx = link.cxxLibrary && compilesCxx(line);
    link.staticLibgcc = !noLibraries && parsed.hasArg(options::OPT_static_libgcc);
    if (!noLibraries && !parsed.hasArg(options::OPT_r) && !checkLibraryNames(parsed, target, error)) {
        return false;
    }
    bool omitsUnwinder = parsed.getLastArgValue(options::OPT_unwindlib_EQ) == "none";
    link.unwinder = target.libc != Libc::Bionic && !noLibraries && !link.relocatable && !omitsUnwinder;
    link.windowsApp = llvm::is_contained(parsed.getAllArgValues(options::OPT_l), "windowsapp");
    if (target.libc == Libc::Mingw && link.libc && parsed.hasArg(options::OPT_mwindows) && !link.windowsApp) {
        link.importLibraries = {"gdi32", "comdlg32"};
    }
    if (link.relocatable) {
        link.defaultLibraries = link.compilerRuntime = link.libc = link.cxxLibrary = link.cxx = false;
    }

    const Arg *mode = parsed.getLastArg(options::OPT_static, options::OPT_static_pie, options::OPT_dynamic);
    bool wantsDynamic = mode && mode->getOption().matches(options::OPT_dynamic);
    bool wantsStatic = mode && !wantsDynamic;

    LibraryScan scan{target, sysroot, link, librarySearchDirectories(line, target), {}, wantsStatic};
    std::vector<const Arg *> linkerArguments;
    unsigned pendingValues = 0;
    for (const Arg *argument : parsed) {
        if (matches(*argument, {options::OPT_INPUT})) {
            llvm::StringRef path = argument->getValue();
            scan.findsShared = scan.findsShared || (namesSharedLibrary(path) && isSharedLibrary(target, path.str(), scan.directories));
        } else if (matches(*argument, {options::OPT_l})) {
            if (scan.provides(argument->getValue())) {
                line.drop(*argument);
            }
        } else if (target.isDarwin && matches(*argument, {options::OPT_single__module})) {
            line.drop(*argument);
        } else if (matches(*argument, {options::OPT_Wl_COMMA, options::OPT_Xlinker})) {
            std::vector<const char *> words;
            for (const char *word : argument->getValues()) {
                llvm::StringRef text(word);
                if (!target.isDarwin || pendingValues || text != "-single_module") {
                    words.push_back(word);
                }
                if (text.starts_with("-")) {
                    pendingValues = mostMacosLinkerValues(text);
                } else if (pendingValues) {
                    pendingValues--;
                }
            }
            scan.keep(words);
            linkerArguments.push_back(argument);
        }
    }
    link.unwinder = link.unwinder || (link.cxx && !omitsUnwinder);
    if (target.libc == Libc::Glibc && !link.relocatable && !scan.unwindArchive &&
        parsed.getLastArgValue(options::OPT_unwindlib_EQ) != "libunwind" &&
        !parsed.hasArg(options::OPT_static_libgcc, options::OPT_static, options::OPT_static_pie)) {
        link.unwindLink = line.cxxMode || parsed.hasArg(options::OPT_shared_libgcc) || scan.unwindShared ? UnwindLink::Shared
                                                                                                         : UnwindLink::AsNeeded;
        scan.findsShared = scan.findsShared || scan.unwindShared;
    }
    link.sharedCxx = line.sharedCxx && link.cxx && !link.relocatable;
    if (link.sharedCxx) {
        if (!checkSharedCxx(line, target, link, error)) {
            return false;
        }
        scan.findsShared = true;
    }
    link.sharedUnwinder = !sharedUnwinderFile(target).empty() && !link.relocatable &&
                          (link.sharedCxx || (parsed.hasArg(options::OPT_shared_libgcc) &&
                                              !parsed.hasArg(options::OPT_static_libgcc, options::OPT_static, options::OPT_static_pie)));
    if (!noLibraries && !link.relocatable && !chooseOpenMp(parsed, target, scan, error)) {
        return false;
    }
    for (const auto &[argument, words] : llvm::zip_equal(linkerArguments, scan.kept)) {
        if (words.empty()) {
            line.drop(*argument);
        } else if (words.size() != argument->getNumValues()) {
            line.replace(*argument, "-Wl," + llvm::join(words, ","));
        }
    }

    bool choosesPie = parsed.hasArg(options::OPT_pie, options::OPT_no_pie, options::OPT_nopie, options::OPT_static_pie);
    if (target.os == Os::Linux && !link.shared && !link.relocatable && !wantsStatic && !choosesPie) {
        link.pie = target.libc == Libc::Bionic || link.pie || usesThreadSanitizer(line.remaining());
    }

    if (target.os == Os::Openbsd && !link.shared && !link.relocatable && !wantsStatic && !choosesPie) {
        link.pie = true;
    }

    bool interposes = interposesLibc(line.remaining());
    bool shareable = target.libc == Libc::Bionic || ((target.libc == Libc::Glibc || isBsd(target)) && (link.libc || link.pie)) || interposes || scan.findsShared;
    line.drop({options::OPT_dynamic});
    if (link.relocatable) {
        if (link.libc && target.libc == Libc::Glibc) {
            error = "glibc requires dynamic linking; -r with a glibc library is not supported for " + target.name;
            return false;
        }
        line.drop({options::OPT_static_pie, options::OPT_pie, options::OPT_no_pie, options::OPT_nopie});
        if (target.flavor == LinkerFlavor::Elf) {
            line.drop({options::OPT_r});
        }
        return true;
    }
    link.dynamic = (link.shared && !(wantsStatic && target.flavor == LinkerFlavor::Elf)) || wantsDynamic || (!wantsStatic && shareable);
    if (target.flavor != LinkerFlavor::Elf) {
        return true;
    }
    link.staticLink = !link.dynamic;
    if (link.staticLink) {
        link.unwindLink = UnwindLink::Archive;
        link.sharedUnwinder = false;
    }
    link.staticMacro = parsed.hasArg(options::OPT_static);
    if (wantsStatic && link.libc && (target.libc == Libc::Glibc || isBsd(target) || (target.libc == Libc::Musl && interposes))) {
        const char *requirer = target.libc == Libc::Glibc ? "glibc" : target.libc == Libc::Freebsd ? "FreeBSD" : target.libc == Libc::Netbsd ? "NetBSD" : target.libc == Libc::Openbsd ? "OpenBSD" : "a sanitizer";
        error = std::string(requirer) + " requires dynamic linking; " + mode->getAsString(parsed) + " is not supported for " + target.name;
        return false;
    }
    if (link.shared) {
        return true;
    }
    line.drop({options::OPT_static, options::OPT_static_pie, options::OPT_pie, options::OPT_no_pie, options::OPT_nopie});
    return true;
}

std::vector<std::string> linkModeArguments(const LinkOptions &link, const Target &target) {
    if (target.flavor != LinkerFlavor::Elf) {
        return {};
    }
    if (link.relocatable) {
        return {"-r"};
    }
    if (link.shared) {
        return {};
    }
    if (link.staticLink) {
        return link.pie ? std::vector<std::string>{"-static-pie"} : std::vector<std::string>{"-static", "-no-pie"};
    }
    return {link.pie ? "-pie" : "-no-pie"};
}
