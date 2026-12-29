#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"

namespace {

const char *startSource(llvm::StringRef name) {
    if (name == "crtbegin_dynamic.o") return "crtbegin.c";
    if (name == "crtbegin_so.o") return "crtbegin_so.c";
    if (name == "crtend_android.o") return "crtend.S";
    if (name == "crtend_so.o") return "crtend_so.S";
    if (name == "crt_pad_segment.o") return "crt_pad_segment.S";
    return nullptr;
}

bool providesAndroid(const PieceRequest &request) {
    return request.target.libc == Libc::Bionic && startSource(request.name);
}

bool buildAndroid(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.kind = "android-start-" + request.name;
    recipe.target = target.clangTriple;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::string base = "@root@/libc/bionic/crt/";
    std::vector<std::string> flags = {"-O2", "-fPIC", "-I" + base, "-ffile-prefix-map=@root@=."};
    if (target.arch == Arch::Aarch64)
        flags.push_back("-mbranch-protection=standard");
    recipe.compiles.push_back({base + "arch-common/bionic/" + startSource(request.name), "start.o", flags});
    PieceCommand link;
    link.arguments = {"ld.lld", "-r", "-z", "noexecstack", "-o", "@work@/" + request.name, "@work@/obj/start.o"};
    if (startsWith(request.name, "crtbegin")) {
        flags.push_back("-DPLATFORM_SDK_VERSION=" + std::to_string(target.androidApi));
        flags.push_back("-DABI_NDK_VERSION=\"tonic\"");
        flags.push_back("-DABI_NDK_BUILD_NUMBER=\"\"");
        recipe.compiles.push_back({base + "crtbrand.S", "brand.o", flags});
        link.arguments.push_back("@work@/obj/brand.o");
    }
    recipe.commands.push_back(std::move(link));
    recipe.outputs.push_back(request.name);
    return runPiece(context.cache, recipe, {context.self, context.jobs}, entry, error);
}

}

extern const PieceFamily pieceFamily_android = {
    "android",
    &providesAndroid,
    &buildAndroid,
};
