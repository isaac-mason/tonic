#include "compile_database.h"

#include "clang/Driver/Driver.h"
#include "clang/Driver/DriverDiagnostic.h"
#include "clang/Driver/Job.h"
#include "clang/Driver/Tool.h"
#include "clang/Driver/Types.h"
#include "clang/Options/Options.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/YAMLParser.h"
#include "llvm/Support/raw_ostream.h"

#include <iterator>
#include <memory>
#include <system_error>

#include "glibc_symbols.h"

using namespace clang::driver;
namespace options = clang::options;

namespace {

std::string recordedTarget(const Command &job, const Target &target) {
    llvm::ArrayRef<const char *> arguments = job.getArguments();
    const auto *option = llvm::find_if(arguments, [](llvm::StringRef argument) { return argument == "-triple"; });
    std::string name = option == arguments.end() ? target.clangTriple : *std::next(option);
    if (target.libc == Libc::Glibc) {
        name += "." + versionText(target.glibc, '.');
    }
    if (target.isWindows && target.windowsVersion != defaultWindowsVersion) {
        name = std::string(archName(target.arch)) + "-windows.0x" + llvm::utohexstr(static_cast<uint64_t>(target.windowsVersion) << 16, false, 8) + "-gnu";
    }
    return name;
}

void writeRecord(llvm::raw_ostream &stream, const Compilation &compilation, const Command &job, const CommandLine &line, const Target &target, const std::string &self) {
    using llvm::yaml::escape;
    const InputInfo &input = job.getInputInfos().front();
    llvm::ErrorOr<std::string> directory = compilation.getDriver().getVFS().getCurrentWorkingDirectory();
    stream << "{ \"directory\": \"" << escape(directory ? *directory : ".") << "\", \"file\": \"" << escape(input.getFilename()) << "\"";
    if (!job.getOutputFilenames().empty()) {
        stream << ", \"output\": \"" << escape(job.getOutputFilenames().front()) << "\"";
    }
    stream << ", \"arguments\": [\"" << escape(self) << "\"";
    auto add = [&](llvm::StringRef argument) { stream << ", \"" << escape(argument) << "\""; };
    add(line.cxxMode ? "c++" : "cc");
    add(std::string("-x") + types::getTypeName(input.getType()));
    add(input.getFilename());
    if (!job.getOutputFilenames().empty()) {
        add("-o");
        add(job.getOutputFilenames().front());
    }
    for (const llvm::opt::Arg *argument : line.parsed) {
        const llvm::opt::Option &option = argument->getOption();
        if (option.getKind() == llvm::opt::Option::InputClass || option.matches(options::OPT_x) || option.matches(options::OPT_o) ||
            option.matches(options::OPT_M_Group) || option.matches(options::OPT_gen_cdb_fragment_path) || option.matches(options::OPT__DASH_DASH)) {
            continue;
        }
        llvm::opt::ArgStringList rendered;
        argument->render(line.parsed, rendered);
        for (llvm::StringRef text : rendered) {
            add(text);
        }
    }
    add("--target=" + recordedTarget(job, target));
    stream << "]},\n";
}

}

void writeCompileDatabase(const Compilation &compilation, const CommandLine &line, const Target &target, const std::string &self) {
    const Driver &driver = compilation.getDriver();
    bool combined = line.parsed.hasArg(options::OPT_MJ);
    std::string path = line.parsed.getLastArgValue(combined ? options::OPT_MJ : options::OPT_gen_cdb_fragment_path).str();
    if (!combined && !line.parsed.hasArg(options::OPT_gen_cdb_fragment_path)) {
        return;
    }
    auto report = [&](llvm::StringRef file, std::error_code code) {
        driver.Diag(clang::diag::err_drv_compilationdatabase) << file << code.message();
    };
    std::unique_ptr<llvm::raw_fd_ostream> stream;
    std::string written = path;
    auto finish = [&] {
        stream->close();
        if (std::error_code code = stream->error()) {
            stream->clear_error();
            report(written, code);
        }
        stream.reset();
    };
    for (const Command &job : compilation.getJobs()) {
        if (llvm::StringRef(job.getCreator().getName()) != "clang" || job.getInputInfos().empty() || job.getArguments().empty() ||
            llvm::StringRef(job.getArguments().front()) != "-cc1") {
            continue;
        }
        if (combined && !stream) {
            std::error_code code;
            stream = std::make_unique<llvm::raw_fd_ostream>(path, code, llvm::sys::fs::OF_TextWithCRLF | llvm::sys::fs::OF_Append);
            if (code) {
                report(path, code);
                return;
            }
        } else if (!combined) {
            llvm::SmallString<256> model(path);
            driver.getVFS().makeAbsolute(model);
            if (std::error_code code = llvm::sys::fs::create_directory(model, true)) {
                report(path, code);
                return;
            }
            llvm::sys::path::append(model, llvm::sys::path::filename(job.getInputInfos().front().getFilename()) + ".%%%%.json");
            int descriptor = -1;
            llvm::SmallString<256> file;
            if (std::error_code code = llvm::sys::fs::createUniqueFile(model, descriptor, file, llvm::sys::fs::OF_Text)) {
                report(model, code);
                return;
            }
            stream = std::make_unique<llvm::raw_fd_ostream>(descriptor, true);
            written = file.str().str();
        }
        writeRecord(*stream, compilation, job, line, target, self);
        if (!combined) {
            finish();
        }
    }
    if (stream) {
        finish();
    }
}
