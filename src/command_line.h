#pragma once

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Option/ArgList.h"

#include <string>
#include <vector>

#include "sysroot.h"
#include "target.h"

struct Word {
    std::string text;
    bool lineEnd = false;
    bool dropped = false;
    bool silent = false;
};

struct CommandLine {
    llvm::opt::InputArgList parsed;
    std::vector<Word> words;
    bool cxxMode = false;
    bool sharedCxx = false;
    bool mayIgnoreSharedCxx = false;

    size_t endOf(const llvm::opt::Arg &argument) const;
    void drop(const llvm::opt::Arg &argument);
    void drop(llvm::ArrayRef<unsigned> ids);
    void silence(llvm::ArrayRef<unsigned> ids);
    void replace(const llvm::opt::Arg &argument, const std::string &text);
    std::vector<std::string> remaining() const;
};

enum class UnwindLink { Archive, AsNeeded, Shared };

struct LinkOptions {
    bool shared = false;
    bool relocatable = false;
    bool pie = false;
    bool staticLink = false;
    bool dynamic = false;
    bool startFiles = true;
    bool defaultLibraries = true;
    bool compilerRuntime = true;
    bool libc = true;
    bool cxxLibrary = true;
    bool cxx = false;
    bool sharedCxx = false;
    bool unwinder = false;
    bool sharedUnwinder = false;
    UnwindLink unwindLink = UnwindLink::Archive;
    bool staticLibgcc = false;
    bool staticOpenMp = false;
    std::string openMp;
    bool unicodeEntry = false;
    bool verbose = false;
    bool staticMacro = true;
    bool windowsApp = false;
    bool androidPad = false;
    bool androidLibraries = false;
    std::vector<std::string> importLibraries;
};

struct SystemHeaders {
    bool builtin = true;
    bool libc = true;
    bool cxx = true;
};

CommandLine parseCommandLine(llvm::ArrayRef<const char *> arguments, bool clMode, bool cxxMode);
bool stopsBeforeLinking(const CommandLine &line);
std::string unusedSharedCxx(const CommandLine &line, const LinkOptions &link);
bool hasCxxInput(const CommandLine &line);
bool usesCxxModules(const CommandLine &line);
bool compilesCxx(const CommandLine &line);
void silenceHandledOptions(CommandLine &line, const Target &target, bool linking);
bool enablesSanitizer(const CommandLine &line, llvm::StringRef name);
bool definesMacro(const CommandLine &line, llvm::StringRef define);
std::string takeTargetName(CommandLine &line);
bool checkTargetOptions(const CommandLine &line, const Target &target, std::string &error);
bool chooseLinker(CommandLine &line, const std::string &self, bool linking, std::string &error);
bool userProvidesFile(const CommandLine &line, const Target &target, llvm::StringRef name);
SystemHeaders systemHeaders(const CommandLine &line, const Target &target);
enum class SdkUse { Headers, Linking };
std::string namedSdk(const CommandLine &line, const Target &target, SdkUse use);
void applyMacosMinimum(const CommandLine &line, Target &target, bool usesHost);
bool resolveLinkOptions(CommandLine &line, const Target &target, const Sysroot &sysroot, bool linking, LinkOptions &link, std::string &error);
std::vector<std::string> linkModeArguments(const LinkOptions &link, const Target &target);
