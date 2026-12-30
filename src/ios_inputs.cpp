#include "MachO/Config.h"
#include "MachO/InputFiles.h"
#include "lld/Common/ErrorHandler.h"
#include "llvm/BinaryFormat/Magic.h"
#include "llvm/Bitcode/BitcodeReader.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/MachO.h"
#include "llvm/TargetParser/Triple.h"
#include "llvm/TextAPI/Platform.h"

namespace {

using namespace llvm;

Error checkPlatform(MemoryBufferRef buffer, MachO::PlatformType expected) {
    MachO::PlatformType platform = MachO::PLATFORM_UNKNOWN;
    switch (identify_magic(buffer.getBuffer())) {
    case file_magic::archive: {
        auto archive = object::Archive::create(buffer);
        if (!archive) return archive.takeError();
        Error failure = Error::success();
        for (const auto &member : (*archive)->children(failure)) {
            auto data = member.getMemoryBufferRef();
            if (!data) return joinErrors(std::move(failure), data.takeError());
            if (auto error = checkPlatform(*data, expected))
                return joinErrors(std::move(failure), createFileError(data->getBufferIdentifier(), std::move(error)));
        }
        return failure;
    }
    case file_magic::bitcode: {
        auto triple = getBitcodeTargetTriple(buffer);
        if (!triple) return triple.takeError();
        platform = MachO::mapToPlatformType(Triple(*triple));
        break;
    }
    case file_magic::macho_object:
    case file_magic::macho_executable:
    case file_magic::macho_bundle:
    case file_magic::macho_dynamically_linked_shared_lib: {
        auto object = object::ObjectFile::createMachOObjectFile(buffer);
        if (!object) return object.takeError();
        for (const auto &command : (*object)->load_commands()) {
            switch (command.C.cmd) {
            case MachO::LC_BUILD_VERSION:
                platform = static_cast<MachO::PlatformType>((*object)->getBuildVersionLoadCommand(command).platform);
                break;
            case MachO::LC_VERSION_MIN_IPHONEOS: platform = MachO::PLATFORM_IOS; break;
            case MachO::LC_VERSION_MIN_MACOSX: platform = MachO::PLATFORM_MACOS; break;
            case MachO::LC_VERSION_MIN_TVOS: platform = MachO::PLATFORM_TVOS; break;
            case MachO::LC_VERSION_MIN_WATCHOS: platform = MachO::PLATFORM_WATCHOS; break;
            default: continue;
            }
            if (platform == expected) return Error::success();
        }
        break;
    }
    default: return Error::success();
    }
    // LLD takes an object that names no platform, as assemblers may write.
    if (platform == expected || platform == MachO::PLATFORM_UNKNOWN) return Error::success();
    return createStringError("expected " + MachO::getPlatformName(expected) + ", found " +
                             object::MachOObjectFile::getBuildPlatform(platform));
}

// LLD removes the simulator distinction. Check the slice it selected, including
// unreferenced members of archives found through -l, frameworks and file lists.
file_magic identifyInput(MemoryBufferRef buffer) {
    auto platform = lld::macho::config->platform();
    if (platform == MachO::PLATFORM_IOS || platform == MachO::PLATFORM_IOSSIMULATOR) {
        if (auto error = checkPlatform(buffer, platform))
            lld::fatal(buffer.getBufferIdentifier() + ": " + toString(std::move(error)));
    }
    return identify_magic(buffer.getBuffer());
}

}

// LLD asks this once, of each file that it links. Files it only copies or reads lines from do not pass here.
#define identify_magic(bytes) identifyInput(mbref)
#include "MachO/Driver.cpp"
