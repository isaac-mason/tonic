#include "macos_jobs.h"

#include "builtin_job.h"

#include "clang/Driver/Action.h"
#include "clang/Driver/Tool.h"
#include "clang/Options/Options.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/BinaryFormat/MachO.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Object/Binary.h"
#include "llvm/Object/IRObjectFile.h"
#include "llvm/Object/MachO.h"
#include "llvm/Object/MachOUniversal.h"
#include "llvm/Object/MachOUniversalWriter.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/LLVMDriver.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <vector>

using namespace clang::driver;
using namespace llvm::object;

int dsymutil_main(int argc, char **argv, const llvm::ToolContext &);

namespace {

const unsigned dwarfSliceAlignment = 5;

struct RemovedFiles {
    std::vector<std::string> paths;

    ~RemovedFiles() {
        for (const std::string &path : paths) {
            llvm::sys::fs::remove(path);
        }
    }
};

int fail(llvm::StringRef path, llvm::Error error) {
    llvm::errs() << "tonic: " << path << ": " << toString(std::move(error)) << '\n';
    return 1;
}

int fail(llvm::StringRef path, std::error_code code) {
    return fail(path, llvm::errorCodeToError(code));
}

bool isBundledLipoJob(const Command &job) {
    return job.getSource().getKind() == Action::LipoJobClass && llvm::sys::path::stem(job.getExecutable()) == "lipo";
}

bool isDebugVerifyJob(const Command &job) {
    return job.getSource().getKind() == Action::VerifyDebugInfoJobClass;
}

bool mayHoldDebugInfo(llvm::StringRef path) {
    llvm::Expected<OwningBinary<ObjectFile>> object = ObjectFile::createObjectFile(path);
    if (!object) {
        llvm::consumeError(object.takeError());
        return true;
    }
    return llvm::any_of(object->getBinary()->sections(), [](const SectionRef &section) { return section.isDebugSection(); });
}

bool mapsTemporaryObject(const Compilation &compilation, const Command &job) {
    for (llvm::StringRef argument : job.getArguments()) {
        for (const char *temporary : compilation.getTempFiles()) {
            if (argument == temporary && mayHoldDebugInfo(argument)) {
                return true;
            }
        }
    }
    return false;
}

int createUniversal(llvm::ArrayRef<std::string> inputs, llvm::StringRef output, const unsigned *alignment) {
    llvm::LLVMContext context;
    llvm::SmallVector<OwningBinary<Binary>, 2> binaries;
    llvm::SmallVector<Slice, 2> slices;
    for (const std::string &input : inputs) {
        llvm::Expected<OwningBinary<Binary>> binary = createBinary(input, &context);
        if (!binary) {
            return fail(input, binary.takeError());
        }
        binaries.push_back(std::move(*binary));
        const Binary *contents = binaries.back().getBinary();
        if (const auto *object = llvm::dyn_cast<MachOObjectFile>(contents)) {
            slices.push_back(alignment ? Slice(*object, *alignment) : Slice(*object));
        } else if (const auto *bitcode = llvm::dyn_cast<IRObjectFile>(contents)) {
            llvm::Expected<Slice> slice = Slice::create(*bitcode, 0);
            if (!slice) {
                return fail(input, slice.takeError());
            }
            slices.push_back(*slice);
        } else {
            return fail(input, std::make_error_code(std::errc::executable_format_error));
        }
    }
    llvm::stable_sort(slices);
    if (llvm::Error error = writeUniversalBinary(slices, output)) {
        return fail(output, std::move(error));
    }
    return 0;
}

int runLipo(const Command &job) {
    std::vector<std::string> inputs;
    for (const InputInfo &input : job.getInputInfos()) {
        inputs.push_back(input.getFilename());
    }
    return createUniversal(inputs, job.getOutputFilenames().front(), nullptr);
}

int readArchitectures(llvm::StringRef path, std::vector<std::string> &names) {
    llvm::Expected<OwningBinary<Binary>> binary = createBinary(path);
    if (!binary) {
        return fail(path, binary.takeError());
    }
    if (const auto *universal = llvm::dyn_cast<MachOUniversalBinary>(binary->getBinary())) {
        for (const auto &slice : universal->objects()) {
            names.push_back(slice.getArchFlagName());
        }
    }
    return 0;
}

struct DebugBundle {
    std::string bundle;
    std::string image;

    std::string resource(llvm::StringRef directory) const {
        llvm::SmallString<256> path(bundle);
        llvm::sys::path::append(path, "Contents", "Resources", directory, llvm::sys::path::filename(image));
        return std::string(path);
    }
};

DebugBundle debugBundle(const Command &job) {
    return {job.getOutputFilenames().front(), job.getInputInfos().front().getFilename()};
}

int runDsymutil(const DebugBundle &paths, llvm::StringRef architecture, bool verify) {
    std::vector<std::string> storage = {"dsymutil", "--reproducer=Off"};
    if (verify) {
        storage.push_back("--verify-dwarf=output");
    }
    if (!architecture.empty()) {
        storage.push_back("--arch=" + architecture.str());
    }
    storage.insert(storage.end(), {"-o", paths.bundle, paths.image});
    std::vector<char *> arguments;
    for (std::string &argument : storage) {
        arguments.push_back(argument.data());
    }
    return dsymutil_main(static_cast<int>(arguments.size()), arguments.data(), {});
}

int createDebugBundle(const DebugBundle &paths, bool verify) {
    std::vector<std::string> architectures;
    if (int status = readArchitectures(paths.image, architectures)) {
        return status;
    }
    if (architectures.empty()) {
        return runDsymutil(paths, "", verify);
    }
    std::string dwarf = paths.resource("DWARF");
    std::string remarks = paths.resource("Remarks");
    RemovedFiles slices;
    for (const std::string &architecture : architectures) {
        if (int status = runDsymutil(paths, architecture, verify)) {
            return status;
        }
        std::string slice = dwarf + "-" + architecture;
        slices.paths.push_back(slice);
        if (std::error_code code = llvm::sys::fs::rename(dwarf, slice)) {
            return fail(dwarf, code);
        }
        if (llvm::sys::fs::exists(remarks)) {
            if (std::error_code code = llvm::sys::fs::rename(remarks, remarks + "-" + architecture)) {
                return fail(remarks, code);
            }
        }
    }
    return createUniversal(slices.paths, dwarf, &dwarfSliceAlignment);
}

struct ImageIdentity {
    uint64_t cpu;
    uint64_t offset;
    std::string uuid;
};

int readIdentities(llvm::StringRef path, std::vector<ImageIdentity> &identities) {
    llvm::Expected<OwningBinary<Binary>> binary = createBinary(path);
    if (!binary) {
        return fail(path, binary.takeError());
    }
    auto read = [&](const MachOObjectFile &object, uint64_t start) {
        for (const auto &command : object.load_commands()) {
            if (command.C.cmd == llvm::MachO::LC_UUID) {
                uint64_t offset = command.Ptr - object.getData().data() + sizeof(llvm::MachO::load_command);
                uint64_t cpu = static_cast<uint64_t>(object.getHeader().cputype) << 32 | (object.getHeader().cpusubtype & ~llvm::MachO::CPU_SUBTYPE_MASK);
                identities.push_back({cpu, start + offset, object.getData().substr(offset, sizeof(llvm::MachO::uuid_command::uuid)).str()});
            }
        }
    };
    if (const auto *object = llvm::dyn_cast<MachOObjectFile>(binary->getBinary())) {
        read(*object, 0);
    } else if (const auto *universal = llvm::dyn_cast<MachOUniversalBinary>(binary->getBinary())) {
        for (const auto &slice : universal->objects()) {
            llvm::Expected<std::unique_ptr<MachOObjectFile>> object = slice.getAsObjectFile();
            if (!object) {
                return fail(path, object.takeError());
            }
            read(**object, slice.getOffset());
        }
    }
    return 0;
}

int copyIdentities(llvm::StringRef image, llvm::StringRef dwarf) {
    std::vector<ImageIdentity> from;
    std::vector<ImageIdentity> to;
    if (readIdentities(image, from) || readIdentities(dwarf, to)) {
        return 1;
    }
    std::error_code code;
    llvm::raw_fd_ostream stream(dwarf, code, llvm::sys::fs::CD_OpenExisting, llvm::sys::fs::FA_Write, llvm::sys::fs::OF_None);
    if (code) {
        return fail(dwarf, code);
    }
    for (const ImageIdentity &identity : to) {
        auto match = llvm::find_if(from, [&](const ImageIdentity &candidate) { return candidate.cpu == identity.cpu; });
        if (match != from.end()) {
            stream.seek(identity.offset);
            stream << match->uuid;
        }
    }
    stream.close();
    if (stream.has_error()) {
        code = stream.error();
        stream.clear_error();
        return fail(dwarf, code);
    }
    return 0;
}

}

Target linkTarget(const Target &target, const Command &job) {
    if (isIos(target)) return target;
    Target result = target;
    llvm::ArrayRef<const char *> arguments = job.getArguments();
    for (size_t i = 0; i + 1 < arguments.size(); i++) {
        if (llvm::StringRef(arguments[i]) == "-arch") {
            result.arch = llvm::StringRef(arguments[i + 1]) == "x86_64" ? Arch::X86_64 : Arch::Aarch64;
            break;
        }
    }
    auto withArch = [&](const std::string &text) {
        return archName(result.arch) + text.substr(text.find('-'));
    };
    result.name = withArch(target.name);
    result.clangTriple = withArch(target.clangTriple);
    return result;
}

bool checkMacosArchitectures(const Compilation &compilation, std::string &error) {
    for (const std::string &name : compilation.getArgs().getAllArgValues(clang::options::OPT_arch)) {
        if (name != "arm64" && name != "x86_64") {
            error = "unsupported architecture '-arch " + name + "' for macos; supported are arm64 and x86_64";
            return false;
        }
    }
    return true;
}

MacosImages replaceMacosJobs(Compilation &compilation, const Target &target, MacosLinkRunner runLink, JobPrinter printLink) {
    MacosImages images{nullptr, std::make_shared<bool>(false)};
    bool verify = false;
    for (const Command &job : compilation.getJobs()) {
        if (job.getCreator().isDsymutilJob()) {
            images.debugJob = &job;
        }
        verify = verify || isDebugVerifyJob(job);
    }

    const Command *debugJob = images.debugJob;
    for (std::unique_ptr<Command> &job : compilation.getJobs().takeJobs()) {
        JobRunner run;
        if (job->getCreator().isLinkJob()) {
            run = [&compilation, target, runLink, debug = debugJob != nullptr, relink = images.relink](const Command &link) {
                bool temporary = mapsTemporaryObject(compilation, link);
                *relink = *relink || (temporary && debug);
                return runLink(link, linkTarget(target, link), temporary && !debug);
            };
        } else if (isBundledLipoJob(*job)) {
            run = runLipo;
        } else if (job.get() == debugJob) {
            run = [verify](const Command &debug) { return createDebugBundle(debugBundle(debug), verify); };
        } else if (isDebugVerifyJob(*job)) {
            run = [](const Command &) { return 0; };
        }
        if (!run) {
            compilation.getJobs().addJob(std::move(job));
            continue;
        }
        auto replacement = std::make_unique<BuiltinJob>(*job, std::move(run), job->getCreator().isLinkJob() ? printLink : nullptr);
        if (job.get() == debugJob) {
            images.debugJob = replacement.get();
        }
        compilation.getJobs().addJob(std::move(replacement));
    }
    return images;
}

int finishMacosImages(const Compilation &compilation, const Target &target, const MacosImages &images, MacosLinkRunner runLink) {
    if (!*images.relink) {
        return 0;
    }
    for (const Command &job : compilation.getJobs()) {
        int status = 0;
        if (job.getCreator().isLinkJob()) {
            status = runLink(job, linkTarget(target, job), true);
        } else if (isBundledLipoJob(job)) {
            status = runLipo(job);
        }
        if (status) {
            return status;
        }
    }
    DebugBundle paths = debugBundle(*images.debugJob);
    return copyIdentities(paths.image, paths.resource("DWARF"));
}

void removeMacosTemporaries(const Compilation &compilation, const llvm::opt::ArgStringList &temporaries) {
    compilation.CleanupFileList(temporaries, true);
    llvm::SmallString<128> shared;
    llvm::sys::path::system_temp_directory(true, shared);
    for (llvm::StringRef path : temporaries) {
        llvm::StringRef parent = llvm::sys::path::parent_path(path);
        if (llvm::sys::fs::is_directory(path)) {
            llvm::sys::fs::remove_directories(path);
        } else if (!llvm::sys::fs::equivalent(parent, shared)) {
            llvm::sys::fs::remove(parent);
        }
    }
}
