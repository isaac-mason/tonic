#include "runtimes.h"

#include "clang/Basic/Sanitizers.h"
#include "clang/Driver/Action.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/Job.h"
#include "clang/Driver/SanitizerArgs.h"
#include "clang/Driver/ToolChain.h"
#include "clang/Driver/XRayArgs.h"
#include "clang/Options/Options.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include "macos_jobs.h"
#include "pieces/registry.h"
#include "target.h"

#include <utility>

using namespace clang::driver;
namespace options = clang::options;
namespace path = llvm::sys::path;

namespace {

const char runtimePrefix[] = "libclang_rt.";
const char profileName[] = "libclang_rt.profile.a";

bool isRuntimePath(llvm::StringRef argument, llvm::StringRef resourceDirectory) {
    if (!path::filename(argument).starts_with(runtimePrefix)) return false;

    auto component = path::begin(argument);
    auto end = path::end(argument);
    for (auto directory = path::begin(resourceDirectory); directory != path::end(resourceDirectory); ++directory) {
        if (component == end || *component != *directory) return false;
        ++component;
    }
    return component != end && *component == "lib";
}

std::string runtimeName(llvm::StringRef argument) {
    std::string name = path::filename(argument).str();
    return name == "libclang_rt.profile_osx.a" ? profileName : name;
}

bool listsExports(llvm::StringRef name) {
    return llvm::is_contained({"libclang_rt.asan.a", "libclang_rt.asan_cxx.a", "libclang_rt.tsan.a", "libclang_rt.tsan_cxx.a",
                               "libclang_rt.ubsan_standalone.a", "libclang_rt.ubsan_standalone_cxx.a"}, name);
}

std::string displayName(llvm::StringRef name) {
    name.consume_front(runtimePrefix);
    static const std::pair<const char *, const char *> names[] = {
        {"asan_abi", "The AddressSanitizer stable ABI runtime"},
        {"asan", "AddressSanitizer"},
        {"cfi", "Cross-DSO control flow integrity"},
        {"dfsan", "DataFlowSanitizer"},
        {"fuzzer", "libFuzzer"},
        {"hwasan", "HWAddressSanitizer"},
        {"lsan", "LeakSanitizer"},
        {"memprof", "Memory profiling"},
        {"msan", "MemorySanitizer"},
        {"nsan", "NumericalStabilitySanitizer"},
        {"profile", "Profile and coverage instrumentation"},
        {"rtsan", "RealtimeSanitizer"},
        {"safestack", "SafeStack"},
        {"scudo", "Scudo"},
        {"stats", "Sanitizer statistics"},
        {"tsan", "ThreadSanitizer"},
        {"tysan", "TypeSanitizer"},
        {"ubsan_minimal", "The minimal UndefinedBehaviorSanitizer runtime"},
        {"ubsan_loop_detect", "The UndefinedBehaviorSanitizer loop detection runtime"},
        {"ubsan", "UndefinedBehaviorSanitizer"},
        {"xray", "XRay"},
    };
    for (const auto &[prefix, display] : names) {
        if (name.starts_with(prefix)) return display;
    }
    return name.str();
}

bool isProvided(const std::string &name, const Target &target) {
    return providesPiece(PieceRequest{name, target, true, false, true});
}

void planMacos(const Compilation &compilation, const SanitizerArgs &sanitizers, const XRayArgs &xray, bool cxx, RuntimePlan &plan) {
    const llvm::opt::DerivedArgList &arguments = compilation.getArgs();
    if (arguments.hasArg(options::OPT_static, options::OPT_fapple_kext, options::OPT_mkernel)) return;

    auto add = [&](const std::string &name, RuntimePlacement placement) {
        plan.inputs.push_back({runtimePrefix + name, placement});
    };
    auto addDynamic = [&](const std::string &name) {
        add(name + "_osx_dynamic.dylib", RuntimePlacement::DYNAMIC);
    };
    if (sanitizers.linkRuntimes()) {
        if (sanitizers.needsAsanRt()) {
            if (sanitizers.needsStableAbi()) add("asan_abi.a", RuntimePlacement::PLAIN);
            else addDynamic("asan");
        }
        if (sanitizers.needsRtsanRt()) addDynamic("rtsan");
        if (sanitizers.needsLsanRt()) addDynamic("lsan");
        if (sanitizers.needsUbsanRt()) {
            if (sanitizers.requiresMinimalRuntime()) {
                add("ubsan_minimal.a", RuntimePlacement::WHOLE);
            } else {
                add("ubsan_standalone.a", RuntimePlacement::WHOLE);
                if (sanitizers.needsUbsanCXXRt()) add("ubsan_standalone_cxx.a", RuntimePlacement::WHOLE);
            }
        }
        if (sanitizers.needsTsanRt()) addDynamic("tsan");
        if (sanitizers.needsTysanRt()) addDynamic("tysan");
        if (sanitizers.needsFuzzer() && !arguments.hasArg(options::OPT_dynamiclib, options::OPT_shared)) {
            add("fuzzer.a", RuntimePlacement::PLAIN);
            plan.cxxLibrary = true;
        }
        if (sanitizers.needsAsanRt() && !sanitizers.needsStableAbi() && (cxx || plan.cxxLibrary || sanitizers.linkCXXRuntimes())) {
            add("asan_dynamic_runtime_thunk_osx.a", RuntimePlacement::WHOLE);
        }
        if (sanitizers.needsNsanRt()) addDynamic("nsan");
        if (sanitizers.needsUbsanLoopDetectRt()) add("ubsan_loop_detect.a", RuntimePlacement::WHOLE);
        if (sanitizers.needsCfiCrossDsoRt() || sanitizers.needsCfiCrossDsoDiagRt()) add("cfi.a", RuntimePlacement::WHOLE);
        if (sanitizers.needsStatsRt()) {
            add("stats_client.a", RuntimePlacement::WHOLE);
            addDynamic("stats");
        }
    }
    if (sanitizers.needsMemProfRt()) addDynamic("memprof");
    if (xray.needsXRayRt()) {
        for (const char *name : {"xray.a", "xray-basic.a", "xray-fdr.a"}) add(name, RuntimePlacement::WHOLE);
    }
}

void planMingw(const Target &target, const SanitizerArgs &sanitizers, RuntimePlan &plan) {
    std::string suffix = std::string("-") + archName(target.arch);
    if (!sanitizers.linkRuntimes()) return;
    if (sanitizers.needsAsanRt()) {
        plan.inputs.push_back({"libclang_rt.asan_dynamic" + suffix + ".dll.a", RuntimePlacement::LEADING});
        plan.inputs.push_back({"libclang_rt.asan_dynamic_runtime_thunk" + suffix + ".a", RuntimePlacement::THUNK});
    }
}

void planOthers(const SanitizerArgs &sanitizers, const XRayArgs &xray, RuntimePlan &plan) {
    const std::pair<bool, const char *> needed[] = {
        {sanitizers.needsUbsanRt() && sanitizers.requiresMinimalRuntime(), "ubsan_minimal"},
        {sanitizers.needsUbsanRt() && !sanitizers.requiresMinimalRuntime(), "ubsan_standalone"},
        {sanitizers.needsUbsanCXXRt() && !sanitizers.requiresMinimalRuntime() && sanitizers.linkCXXRuntimes(), "ubsan_standalone_cxx"},
        {sanitizers.needsUbsanLoopDetectRt(), "ubsan_loop_detect"},
        {sanitizers.needsCfiCrossDsoRt() || sanitizers.needsCfiCrossDsoDiagRt(), "cfi"},
        {sanitizers.needsStatsRt(), "stats"},
        {sanitizers.needsMemProfRt(), "memprof"},
        {sanitizers.needsLsanRt(), "lsan"},
        {sanitizers.needsFuzzer(), "fuzzer"},
        {xray.needsXRayRt(), "xray"},
    };
    for (const auto &[isNeeded, name] : needed) {
        if (isNeeded && (sanitizers.linkRuntimes() || llvm::StringRef(name) == "xray")) {
            plan.inputs.push_back({std::string(runtimePrefix) + name + ".a", RuntimePlacement::WHOLE});
        }
    }
}

bool needsSanitizerRuntime(const SanitizerArgs &san) {
    return san.needsAsanRt() || san.needsHwasanRt() || san.needsTsanRt() || san.needsTysanRt() || san.needsUbsanRt() ||
           san.needsUbsanLoopDetectRt() || san.needsLsanRt() || san.needsMsanRt() || san.needsNsanRt() || san.needsRtsanRt() ||
           san.needsDfsanRt() || san.needsSafeStackRt() || san.needsScudoRt() || san.needsCfiCrossDsoRt() ||
           san.needsCfiCrossDsoDiagRt() || san.needsStatsRt() || san.needsMemProfRt() || san.needsFuzzer() || san.hasMemTag();
}

bool refuse(const std::string &name, const Target &target, std::string &error) {
    bool shared = target.flavor == LinkerFlavor::Elf && llvm::StringRef(name).ends_with(".so");
    bool otherTarget = (target.arch != Arch::X86_64 && target.arch != Arch::Aarch64) || target.abi == Abi::Gnux32 || target.abi == Abi::Muslx32;
    if (!shared && !otherTarget && isProvided(name, target)) return false;
    error = "tonic: " + std::string(shared ? "the shared " : "") + displayName(name) + (shared ? " runtime" : "") +
            " is not supported for " + target.name;
    return true;
}

clang::SanitizerMask enabledSanitizers(const std::vector<std::string> &arguments) {
    clang::SanitizerMask kinds;
    for (llvm::StringRef argument : arguments) {
        bool enables = argument.consume_front("-fsanitize=");
        if (!enables && !argument.consume_front("-fno-sanitize=")) continue;
        llvm::SmallVector<llvm::StringRef, 4> values;
        argument.split(values, ',');
        for (llvm::StringRef value : values) {
            clang::SanitizerMask mask = value == "all" ? clang::SanitizerKind::All : clang::parseSanitizerValue(value, true);
            mask = clang::expandSanitizerGroups(mask);
            kinds = enables ? kinds | mask : kinds & ~mask;
        }
    }
    return kinds;
}

}

bool usesThreadSanitizer(const std::vector<std::string> &arguments) {
    return static_cast<bool>(enabledSanitizers(arguments) & clang::SanitizerKind::Thread);
}

bool interposesLibc(const std::vector<std::string> &arguments) {
    return static_cast<bool>(enabledSanitizers(arguments) & (clang::SanitizerKind::Address | clang::SanitizerKind::Thread | clang::SanitizerKind::Leak));
}

bool planRuntimes(const Compilation &compilation, const Target &target, bool startFiles, bool defaultLibraries,
                  bool cxx, bool staticLibgcc, RuntimePlan &plan, std::string &error) {
    const ToolChain &toolChain = compilation.getDefaultToolChain();
    const llvm::opt::DerivedArgList &arguments = compilation.getArgs();
    plan.resourceDirectory = compilation.getDriver().ResourceDir;
    plan.runtimeSearchPath = arguments.hasFlag(options::OPT_frtlib_add_rpath, options::OPT_fno_rtlib_add_rpath, true);

    const Command *linker = nullptr;
    bool linksX86 = false;
    for (const Command &job : compilation.getJobs()) {
        if (job.getSource().getKind() != Action::LinkJobClass) continue;
        linker = &job;
        linksX86 = linksX86 || (target.isDarwin ? linkTarget(target, job) : target).arch == Arch::X86_64;
    }
    bool phone = target.libc == Libc::Bionic || isIos(target);
    if (linker == nullptr && !phone) return true;
    // Check before the compile-only and relocatable exits. Clang has already
    // applied group expansion, disabled checks and trap-only instrumentation.
    SanitizerArgs sanitizers = toolChain.getSanitizerArgs(arguments);
    if (phone && needsSanitizerRuntime(sanitizers)) {
        error = "tonic: sanitizer or memory profiling runtime is not supported for " + target.name;
        return false;
    }
    if (linker == nullptr) return true;
    if (startFiles && arguments.hasArg(options::OPT_pg)) {
        bool executable = !arguments.hasArg(options::OPT_shared, options::OPT_dynamiclib, options::OPT_bundle);
        if (target.libc == Libc::Darwin && linksX86 && executable) {
            error = "tonic: the clang compiler does not support -pg option on versions of OS X 10.9 and later";
            return false;
        }
        bool profiles = target.libc == Libc::Glibc || target.libc == Libc::Musl || isBsd(target);
        if (target.libc == Libc::Mingw || (profiles && executable && !arguments.hasArg(options::OPT_r))) {
            error = "tonic: Profiling with -pg is not supported for " + target.name;
            return false;
        }
    }
    bool omitsRuntimes = arguments.hasArg(options::OPT_static, options::OPT_fapple_kext, options::OPT_mkernel);
    if (target.libc == Libc::Darwin && staticLibgcc && !omitsRuntimes) {
        error = "tonic: error: unsupported option '-static-libgcc'";
        return false;
    }

    plan.threadSanitizer = sanitizers.needsTsanRt();
    if (arguments.hasArg(options::OPT_r)) return true;

    XRayArgs xray = toolChain.getXRayArgs(arguments);
    bool profile = ToolChain::needsProfileRT(arguments) || ToolChain::needsGCovInstrumentation(arguments);
    if (target.flavor == LinkerFlavor::Elf) {
        plan.cxxLibrary = sanitizers.needsFuzzer() && sanitizers.linkRuntimes() && !arguments.hasArg(options::OPT_shared);
    }
    if (target.libc == Libc::Darwin && defaultLibraries && !omitsRuntimes && !sanitizers.needsSharedRt()) {
        const char *name = sanitizers.needsUbsanRt()   ? "UndefinedBehaviorSanitizer"
                           : sanitizers.needsRtsanRt() ? "RealtimeSanitizer"
                           : sanitizers.needsAsanRt()  ? "AddressSanitizer"
                           : sanitizers.needsTsanRt()  ? "ThreadSanitizer"
                                                       : nullptr;
        if (name != nullptr) {
            error = "tonic: static " + std::string(name) + " runtime is not supported on darwin";
            return false;
        }
    }
    if (target.flavor != LinkerFlavor::Elf && defaultLibraries) {
        if (target.libc == Libc::Darwin) planMacos(compilation, sanitizers, xray, cxx, plan);
        else {
            if (target.libc == Libc::Mingw) planMingw(target, sanitizers, plan);
            planOthers(sanitizers, xray, plan);
        }
    }
    if (target.flavor != LinkerFlavor::Elf && target.libc != Libc::Darwin && defaultLibraries && profile) {
        plan.inputs.push_back({profileName, RuntimePlacement::PLAIN});
    }

    for (llvm::StringRef argument : linker->getArguments()) {
        if (isRuntimePath(argument, plan.resourceDirectory) && !argument.contains("libclang_rt.builtins") &&
            refuse(runtimeName(argument), target, error)) {
            return false;
        }
    }
    for (const RuntimeInput &input : plan.inputs) {
        if (refuse(input.name, target, error)) return false;
    }
    return true;
}

void removeRuntimes(const RuntimePlan &plan, std::vector<std::string> &arguments) {
    llvm::erase_if(arguments, [&](const std::string &argument) { return isRuntimePath(argument, plan.resourceDirectory); });
}

bool linkRuntimes(const RuntimePlan &plan, const Target &target, std::vector<std::string> &arguments,
                  ResolveRuntime resolve, RuntimeLink &link) {
    std::vector<std::string> placed;
    bool linked = false;
    bool listed = false;
    bool unlisted = false;
    std::string exports;
    for (const std::string &argument : arguments) {
        if (!isRuntimePath(argument, plan.resourceDirectory)) {
            if (listed && !unlisted && argument == "--export-dynamic") {
                listed = false;
                continue;
            }
            if (!plan.cxxLibrary || argument != "-lc++") placed.push_back(argument);
            if (!exports.empty() && argument == "--no-whole-archive") {
                placed.push_back("--dynamic-list=" + exports);
                exports.clear();
            }
            continue;
        }
        std::string name = runtimeName(argument);
        if (llvm::StringRef(name).starts_with("libclang_rt.builtins")) continue;
        std::string piece;
        if (!resolve(name, piece)) return false;
        placed.push_back(piece);
        linked = linked || name != profileName;
        if (listsExports(name)) {
            exports = piece + ".syms";
            listed = true;
        } else if (name == "libclang_rt.lsan.a") {
            unlisted = true;
        }
    }
    arguments = std::move(placed);

    std::vector<std::string> searchPaths;
    for (const RuntimeInput &input : plan.inputs) {
        std::string piece;
        if (!resolve(input.name, piece)) return false;
        linked = linked || (input.placement != RuntimePlacement::DYNAMIC && input.name != profileName);
        switch (input.placement) {
        case RuntimePlacement::LEADING:
            link.leading.push_back(piece);
            break;
        case RuntimePlacement::PLAIN:
            link.trailing.push_back(piece);
            break;
        case RuntimePlacement::THUNK:
            link.trailing.push_back("--require-defined");
            link.trailing.push_back("__asan_seh_interceptor");
            [[fallthrough]];
        case RuntimePlacement::WHOLE:
            if (target.flavor == LinkerFlavor::MachO) {
                link.trailing.push_back("-force_load");
                link.trailing.push_back(piece);
            } else {
                link.trailing.push_back("--whole-archive");
                link.trailing.push_back(piece);
                link.trailing.push_back("--no-whole-archive");
            }
            break;
        case RuntimePlacement::DYNAMIC: {
            link.trailing.push_back(piece);
            llvm::SmallString<256> directory = path::parent_path(piece);
            if (searchPaths.empty()) searchPaths.push_back("@executable_path");
            if (directory.empty()) break;
            if (std::error_code code = llvm::sys::fs::make_absolute(directory)) {
                llvm::errs() << "tonic: " << directory << ": " << code.message() << '\n';
                return false;
            }
            if (plan.runtimeSearchPath && !llvm::is_contained(searchPaths, directory.str())) {
                searchPaths.push_back(std::string(directory));
            }
            break;
        }
        }
    }
    for (const std::string &directory : searchPaths) {
        link.trailing.push_back("-rpath");
        link.trailing.push_back(directory);
    }

    link.cxxLibrary = plan.cxxLibrary;
    if (linked && target.libc != Libc::Glibc && (target.flavor == LinkerFlavor::Elf || target.libc == Libc::Darwin)) {
        std::string piece;
        if (!resolve(target.libc == Libc::Darwin ? "libc++abi.a" : "libunwind.a", piece)) return false;
        link.trailing.push_back(piece);
    }
    return true;
}
