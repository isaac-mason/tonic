#include "tool_support.h"

#include <set>

using namespace tool;

static const char *freebsd_files[] = {
    "COPYRIGHT",
    "lib/csu/aarch64/crt.h",
    "lib/csu/aarch64/crt1_c.c",
    "lib/csu/aarch64/crt1_s.S",
    "lib/csu/aarch64/crti.S",
    "lib/csu/aarch64/crtn.S",
    "lib/csu/amd64/crt.h",
    "lib/csu/amd64/crt1_c.c",
    "lib/csu/amd64/crt1_s.S",
    "lib/csu/amd64/crti.S",
    "lib/csu/amd64/crtn.S",
    "lib/csu/arm/crt.h",
    "lib/csu/arm/crt1_c.c",
    "lib/csu/arm/crt1_s.S",
    "lib/csu/arm/crti.S",
    "lib/csu/arm/crtn.S",
    "lib/csu/common/crtbegin.c",
    "lib/csu/common/crtbrand.S",
    "lib/csu/common/crtend.c",
    "lib/csu/common/csu_common.h",
    "lib/csu/common/feature_note.S",
    "lib/csu/common/ignore_init_note.S",
    "lib/csu/common/notes.h",
    "lib/csu/powerpc64/crt.h",
    "lib/csu/powerpc64/crt1_c.c",
    "lib/csu/powerpc64/crti.S",
    "lib/csu/powerpc64/crtn.S",
    "lib/csu/riscv/crt.h",
    "lib/csu/riscv/crt1_c.c",
    "lib/csu/riscv/crt1_s.S",
    "lib/csu/riscv/crti.S",
    "lib/csu/riscv/crtn.S",
    "lib/libc/include/libc_private.h",
    "lib/libsys/libsys.h",
};

static const char *netbsd_architectures[] = {
    "aarch64", "earm", "i386", "mips", "powerpc", "riscv", "sparc", "sparc64", "x86_64",
};

static const char *netbsd_architecture_files[] = {
    "crt0.S",
    "crtend.S",
    "crti.S",
    "crtn.S",
};

static const char *netbsd_files[] = {
    "lib/csu/arch/aarch64/crtbegin.h",
    "lib/csu/arch/earm/crtbegin.h",
    "lib/csu/arch/i386/crtbegin.S",
    "lib/csu/arch/mips/crtbegin.h",
    "lib/csu/arch/powerpc/crtbegin.h",
    "lib/csu/arch/riscv/crtbegin.h",
    "lib/csu/arch/sparc/crtbegin.h",
    "lib/csu/arch/sparc64/crtbegin.h",
    "lib/csu/arch/x86_64/crtbegin.S",
    "lib/csu/common/crt0-common.c",
    "lib/csu/common/crtbegin.c",
    "lib/csu/common/csu-common.h",
    "lib/csu/common/sysident.S",
};

static const char *openbsd_files[] = {
    "lib/csu/aarch64/md_init.h",
    "lib/csu/amd64/md_init.h",
    "lib/csu/arm/md_init.h",
    "lib/csu/crt0.c",
    "lib/csu/crtbegin.c",
    "lib/csu/crtbeginS.c",
    "lib/csu/crtend.c",
    "lib/csu/crtendS.c",
    "lib/csu/extern.h",
    "lib/csu/i386/md_init.h",
    "lib/csu/mips64/md_init.h",
    "lib/csu/os-note-elf.h",
    "lib/csu/powerpc/md_init.h",
    "lib/csu/powerpc64/md_init.h",
    "lib/csu/riscv64/md_init.h",
    "lib/csu/sparc64/md_init.h",
};

// The headers of other libraries in each system's set.
static const char *freebsd_excluded[] = {
    "Block.h", "Block_private.h", "FlexLexer.h", "__libunwind_config.h", "alias.h", "archive.h", "archive_entry.h", "atf-c",
    "atf-c++", "atf-c++.hpp", "atf-c.h", "be.h", "blacklist.h", "blocklist.h", "bluetooth.h", "bsdxml.h", "bsdxml_external.h",
    "bsm/audit_uevents.h", "bsm/libbsm.h", "bsnmp", "bzlib.h", "c++", "calendar.h", "camlib.h", "capsicum_helpers.h", "casper",
    "com_err.h", "curses.h", "cuse.h", "dev/vmm", "devctl.h", "devdctl", "devinfo.h", "devstat.h", "dtrace.h", "dwarf.h", "edit",
    "efivar-dp.h", "efivar.h", "eti.h", "fetch.h", "filecomplete.h", "form.h", "gssapi", "gssapi.h", "gssrpc", "histedit.h",
    "infiniband", "jail.h", "kadm5", "kdb.h", "krad.h", "krb5", "krb5.h", "kvm.h", "lib80211", "lib9p", "libcasper.h",
    "libcasper_service.h", "libdwarf.h", "libgeom.h", "libgpio.h", "libipt", "libmilter", "libnetmap.h", "libnvpair.h",
    "libproc.h", "libprocstat.h", "librss.h", "libufs.h", "libunwind.h", "libusb.h", "libusb20.h", "libusb20_desc.h", "libxo",
    "libzdb.h", "libzfs.h", "libzfs_core.h", "libzfsbootenv.h", "lzma", "lzma.h", "magic.h", "md4.h", "md5.h", "memstat.h",
    "menu.h", "mixer.h", "mp.h", "mtlib.h", "ncurses.h", "ncurses_dll.h", "netgraph.h", "omp.h", "opencsd", "openssl", "panel.h",
    "pathconv.h", "pcap", "pcap-bpf.h", "pcap-namedb.h", "pcap-netmap.h", "pcap.h", "pmc.h", "pmcformat.h", "pmclog.h", "private",
    "profile.h", "radlib.h", "radlib_vs.h", "rdma", "ripemd.h", "rpoll.h", "rtld_db.h", "scsi_wrap.h", "sdp.h",
    "security/openpam.h", "security/openpam_attr.h", "security/openpam_version.h", "security/pam_appl.h",
    "security/pam_constants.h", "security/pam_mod_misc.h", "security/pam_modules.h", "security/pam_types.h", "sha.h", "sha224.h",
    "sha256.h", "sha384.h", "sha512.h", "sha512t.h", "skein.h", "skein_freebsd.h", "skein_iv.h", "skein_port.h", "sys/ctf_api.h",
    "sys/dtrace.h", "sysdecode.h", "taclib.h", "tcpd.h", "teken", "term.h", "termcap.h", "thread_db.h", "thread_pool_impl.h",
    "ugidfw.h", "ulog.h", "unctrl.h", "unwind.h", "unwind_arm_ehabi.h", "unwind_itanium.h", "usb.h", "usbhid.h", "utempter.h",
    "verto-module.h", "verto.h", "vgl.h", "vmmapi.h", "ypclnt.h", "zconf.h", "zdb.h", "zinject.h", "zlib.h", "zstream.h",
    "zutil_import.h",
};

static const char *netbsd_excluded[] = {
    "archive.h", "archive_entry.h", "atf-c", "atf-c++", "atf-c++.hpp", "atf-c.h", "blocklist.h", "bluetooth.h", "bozohttpd.h",
    "bzlib.h", "cbor", "cbor.h", "curses.h", "des.h", "dm.h", "dns_sd.h", "dwarf.h", "eti.h", "evdns.h", "event.h", "event2",
    "evhttp.h", "evrpc.h", "evutil.h", "expat.h", "expat_config.h", "expat_external.h", "fetch.h", "fido", "fido.h", "form.h",
    "fuse.h", "fuse_log.h", "fuse_lowlevel.h", "fuse_opt.h", "g++", "gcc-12", "gssapi", "gssapi.h", "histedit.h", "iscsi.h",
    "isns.h", "isns_defs.h", "kadm5", "krb5", "krb5.h", "lber.h", "lber_types.h", "ldap.h", "ldap_cdefs.h", "ldap_features.h",
    "ldap_schema.h", "ldap_utf8.h", "libdwarf.h", "libintl.h", "libproc.h", "lua.hpp", "lzf.h", "lzfP.h", "lzma", "lzma.h",
    "magic.h", "menu.h", "mj.h", "netpgp", "netpgp.h", "npf.h", "nvmm.h", "objc", "openldap.h", "openssl", "panel.h", "pcap",
    "pcap-namedb.h", "pcap.h", "pci.h", "perfuse.h", "puffs.h", "puffsdump.h", "radlib.h", "radlib_vs.h", "readline", "refuse",
    "rpcsvc/bootparam_prot.h", "rpcsvc/bootparam_prot.x", "rpcsvc/klm_prot.h", "rpcsvc/klm_prot.x", "rpcsvc/mount.h",
    "rpcsvc/mount.x", "rpcsvc/nfs_prot.h", "rpcsvc/nfs_prot.x", "rpcsvc/nlm_prot.h", "rpcsvc/nlm_prot.x", "rpcsvc/rex.h",
    "rpcsvc/rex.x", "rpcsvc/rnusers.h", "rpcsvc/rnusers.x", "rpcsvc/rquota.h", "rpcsvc/rquota.x", "rpcsvc/rstat.h",
    "rpcsvc/rstat.x", "rpcsvc/rusers.h", "rpcsvc/rusers.x", "rpcsvc/rwall.h", "rpcsvc/rwall.x", "rpcsvc/sm_inter.h",
    "rpcsvc/sm_inter.x", "rpcsvc/spray.h", "rpcsvc/spray.x", "rpcsvc/yp.h", "rpcsvc/yp.x", "rpcsvc/yppasswd.h",
    "rpcsvc/yppasswd.x", "rtld_db.h", "rump/p2k.h", "rump/rumpclient.h", "rump/rumpuser_component.h", "rump/rumpuser_port.h",
    "rump/ukfs.h", "saslc.h", "sdp.h", "security", "skey.h", "sqlite3.h", "sqlite3ext.h", "tcpd.h", "term.h", "termcap.h",
    "unbound.h", "unctrl.h", "usbhid.h", "zconf.h", "zlib.h",
};

static const char *openbsd_excluded[] = {
    "FlexLexer.h", "agentx.h", "c++", "cbor", "cbor.h", "crypto", "curses.h", "dev", "eti.h", "event.h", "evutil.h", "expat.h",
    "expat_external.h", "fido", "fido.h", "form.h", "fuse", "gelf.h", "histedit.h", "keynote.h", "libelf.h", "llvm", "llvm-c",
    "menu.h", "ncurses.h", "ncurses_dll.h", "openssl", "panel.h", "pcap-namedb.h", "pcap.h", "readline", "rpcsvc", "skey.h",
    "term.h", "termcap.h", "tls.h", "unctrl.h", "zconf.h", "zlib.h",
};

static std::vector<std::string> start_files(const std::string &system) {
    std::vector<std::string> files;
    if (system == "freebsd") {
        files.assign(std::begin(freebsd_files), std::end(freebsd_files));
    } else if (system == "netbsd") {
        files.assign(std::begin(netbsd_files), std::end(netbsd_files));
        for (const char *architecture : netbsd_architectures) {
            for (const char *file : netbsd_architecture_files) {
                files.push_back(std::string("lib/csu/arch/") + architecture + "/" + file);
            }
        }
    } else if (system == "openbsd") {
        files.assign(std::begin(openbsd_files), std::end(openbsd_files));
    } else {
        fatal("unknown system '" + system + "'");
    }
    return files;
}

static void copy_start_files(const std::string &system, const fs::path &source, const fs::path &tonic) {
    std::vector<std::string> files = start_files(system);
    fs::path destination = tonic / "lib" / "libc" / system;
    for (const std::string &file : files) {
        if (!fs::is_regular_file(source / file)) fatal("'" + (source / file).string() + "' is missing");
    }
    fs::remove_all(destination / "lib");
    fs::remove(destination / "COPYRIGHT");
    for (const std::string &file : files) {
        if (!copy_file_over(source / file, destination / file)) fatal("unable to copy '" + file + "'");
    }
}

// genassym computes __NetBSD_Version__ and the length of the machine name; tonic's compiler defines both.
static void write_assym(const fs::path &generated, const fs::path &tonic) {
    std::string text;
    if (!read_file(generated, text)) fatal("unable to read '" + generated.string() + "'");
    std::istringstream lines(text);
    std::string line;
    std::string out;
    unsigned dropped = 0;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string directive;
        std::string name;
        words >> directive >> name;
        if (name == "__NetBSD_Version__" || name == "ELF_NOTE_MARCH_DESCSZ") {
            dropped++;
            continue;
        }
        out += line + "\n";
    }
    if (dropped != 2) fatal("'" + generated.string() + "' is not the output of sysident_assym.cf");
    write_file(tonic / "lib" / "libc" / "netbsd" / "lib" / "csu" / "common" / "sysident_assym.h", out);
}

static fs::path resolve_in(const fs::path &root, const fs::path &file) {
    std::error_code error;
    fs::path resolved = fs::canonical(file, error);
    if (error) fatal("unable to resolve '" + file.string() + "'");
    std::string relative = resolved.lexically_relative(root).generic_string();
    if (relative.empty() || relative == ".." || starts_with(relative, "../")) fatal("'" + file.string() + "' leads out of its set");
    return resolved;
}

static std::set<std::string> excluded_headers(const std::string &system) {
    if (system == "freebsd") return {std::begin(freebsd_excluded), std::end(freebsd_excluded)};
    if (system == "netbsd") return {std::begin(netbsd_excluded), std::end(netbsd_excluded)};
    if (system == "openbsd") return {std::begin(openbsd_excluded), std::end(openbsd_excluded)};
    fatal("unknown system '" + system + "'");
}

static void collect_tree(const fs::path &root, const fs::path &include, const fs::path &destination,
                         const std::set<std::string> &excluded, const std::string &above) {
    for (fs::recursive_directory_iterator it(include), end; it != end; ++it) {
        fs::path relative = it->path().lexically_relative(include);
        std::string listed = above + relative.generic_string();
        if (excluded.count(listed)) {
            if (it->is_directory() && !it->is_symlink()) it.disable_recursion_pending();
            continue;
        }
        if (it->is_symlink()) {
            fs::path resolved = resolve_in(root, it->path());
            if (fs::is_directory(resolved)) {
                std::string above = it->path().parent_path().lexically_relative(resolved).generic_string();
                if (!above.empty() && above != ".." && !starts_with(above, "../")) fatal("'" + it->path().string() + "' links to its own folder");
                collect_tree(root, resolved, destination / relative, excluded, listed + "/");
            } else if (!copy_file_over(resolved, destination / relative)) {
                fatal("unable to copy '" + relative.string() + "'");
            }
        } else if (it->is_regular_file()) {
            if (!copy_file_over(it->path(), destination / relative)) fatal("unable to copy '" + relative.string() + "'");
        }
    }
}

// FreeBSD publishes armv7 only as a package of a later patch level than the release the other sets come from, so only
// the headers that differ by CPU are taken from it.
static void keep_cpu_headers(const fs::path &destination) {
    static const std::set<std::string> kept = {"fenv.h", "float.h", "floatingpoint.h", "machine"};
    std::vector<fs::path> others;
    for (const fs::directory_entry &entry : fs::directory_iterator(destination)) {
        if (!kept.count(entry.path().filename().string())) others.push_back(entry.path());
    }
    for (const fs::path &other : others) fs::remove_all(other);
}

// Writes a set's headers as plain files. NetBSD's `machine` link is in its base set, so its target is given.
static void collect_headers(const std::string &system, const fs::path &set_root, const fs::path &destination,
                            const std::string &machine) {
    std::error_code error;
    fs::path root = fs::canonical(set_root, error);
    fs::path include = root / "usr" / "include";
    if (error || !fs::is_directory(include)) fatal("'" + include.string() + "' is missing");
    bool cpu_only = machine == "--cpu-headers";
    if (!machine.empty() && !cpu_only) {
        if (!fs::is_directory(include / machine)) fatal("'" + (include / machine).string() + "' is missing");
        for (const fs::path &file : list_files(include / machine)) {
            if (!copy_file_over(include / machine / file, include / "machine" / file)) fatal("unable to copy '" + file.string() + "'");
        }
    }
    collect_tree(root, include, destination, excluded_headers(system), "");
    if (cpu_only) keep_cpu_headers(destination);
}

static std::vector<std::string> read_lines(const fs::path &path) {
    std::string text;
    if (!read_file(path, text)) fatal("unable to read '" + path.string() + "'");
    std::vector<std::string> lines;
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end + 1;
        lines.push_back(text.substr(start, end - start));
        start = end;
    }
    return lines;
}

static void write_lines(const fs::path &path, const std::vector<std::string> &lines) {
    std::string text;
    for (const std::string &line : lines) text += line;
    write_file(path, text);
}

static size_t find_line(const fs::path &path, const std::vector<std::string> &lines, const std::string &prefix, size_t from = 0) {
    for (size_t index = from; index < lines.size(); index++) {
        if (starts_with(lines[index], prefix)) return index;
    }
    fatal("'" + path.string() + "' has no line '" + prefix + "'");
}

static void leave_to_compiler(const fs::path &path, const std::vector<std::string> &prefixes, const std::string &replacement) {
    std::vector<std::string> lines = read_lines(path);
    size_t first = find_line(path, lines, prefixes.front());
    for (size_t index = 0; index < prefixes.size(); index++) {
        if (first + index >= lines.size() || !starts_with(lines[first + index], prefixes[index]))
            fatal("'" + path.string() + "' has no line '" + prefixes[index] + "' where it was");
    }
    lines.erase(lines.begin() + first, lines.begin() + first + prefixes.size());
    if (!replacement.empty()) lines.insert(lines.begin() + first, replacement + "\n");
    write_lines(path, lines);
}

static void guard_freebsd_ssp(const fs::path &include) {
    const std::string oldest = "1500500";
    size_t headers = 0;
    size_t users = 0;
    for (const fs::path &file : list_files(include)) {
        fs::path path = include / file;
        std::vector<std::string> lines = read_lines(path);
        if (starts_with(file.generic_string(), "ssp/")) {
            std::string message = "#error \"" + file.generic_string() + " did not exist before FreeBSD 15\"\n";
            size_t first = find_line(path, lines, "#ifndef _");
            lines.insert(lines.begin() + first, {"#if __FreeBSD_version < " + oldest + "\n", message, "#endif\n", "\n"});
            headers++;
        } else {
            size_t used = 0;
            while (used < lines.size() && !starts_with(lines[used], "#include <ssp/")) used++;
            if (used == lines.size()) continue;
            size_t first = used;
            while (first > 0 && !starts_with(lines[first], "#if")) first--;
            size_t last = find_line(path, lines, "#endif", used);
            if (!starts_with(lines[first], "#if")) fatal("'" + path.string() + "' includes ssp without a condition");
            if (!ends_with(lines[last], "\n")) lines[last] += "\n";
            lines.insert(lines.begin() + last + 1, "#endif\n");
            lines.insert(lines.begin() + first, "#if __FreeBSD_version >= " + oldest + "\n");
            users++;
        }
        write_lines(path, lines);
    }
    if (!headers || !users) fatal("'" + include.string() + "' has no ssp headers");
}

static void guard_netbsd_pthread(const fs::path &path) {
    std::vector<std::string> lines = read_lines(path);
    size_t about = find_line(path, lines, " * If _NETBSD_PTHREAD_CREATE_WEAK is defined");
    size_t last = find_line(path, lines, "#define\tpthread_attr_destroy", about);
    size_t first = about - 1;
    if (!starts_with(lines[first], "/*")) fatal("'" + path.string() + "' has no comment above the aliases");
    size_t end = last + 1;
    int depth = 0;
    for (size_t index = first; index <= last; index++) {
        if (starts_with(lines[index], "#if")) depth++;
        if (starts_with(lines[index], "#endif")) depth--;
    }
    if (depth != 0) fatal("'" + path.string() + "' has the aliases inside another condition");
    lines.insert(lines.begin() + end, "#endif\n");
    lines.insert(lines.begin() + first, "#if __NetBSD_Version__ >= 1100000000\n");
    write_lines(path, lines);
}

static void guard_headers(const std::string &system, const fs::path &include) {
    if (system == "freebsd") {
        for (const char *file : {"osreldate.h", "sys/param.h"})
            leave_to_compiler(include / file, {"#undef __FreeBSD_version", "#define __FreeBSD_version"}, "");
        guard_freebsd_ssp(include);
    } else if (system == "netbsd") {
        leave_to_compiler(include / "sys/param.h", {"#define\t__NetBSD_Version__\t"}, "");
        guard_netbsd_pthread(include / "pthread.h");
    } else if (system == "openbsd") {
        leave_to_compiler(include / "sys/param.h", {"#define OpenBSD\t", "#define OpenBSD"}, "#define OpenBSD ___OpenBSD");
    } else {
        fatal("unknown system '" + system + "'");
    }
}

// Without this a stack walk goes on past _start with registers of its own, and may read above the stack.
static void end_stack_walk(const fs::path &path) {
    std::vector<std::string> lines = read_lines(path);
    size_t start = find_line(path, lines, "ENTRY(_start)");
    for (const std::string &line : lines) {
        if (starts_with(line, "\t.cfi_undefined")) fatal("'" + path.string() + "' ends the stack walk itself");
    }
    lines.insert(lines.begin() + start + 1, "\t.cfi_undefined ra\n");
    write_lines(path, lines);
}

static void usage() {
    std::fprintf(stderr, "usage: update_bsd start <freebsd|netbsd|openbsd> <source> <tonic>\n");
    std::fprintf(stderr, "       update_bsd assym <genassym output> <tonic>\n");
    std::fprintf(stderr, "       update_bsd headers <freebsd|netbsd|openbsd> <set> <directory> [machine]\n");
    std::fprintf(stderr, "       update_bsd guard <freebsd|netbsd|openbsd> <generic headers>\n");
    std::exit(1);
}

int main(int argc, char **argv) {
    std::vector<std::string> arguments(argv + 1, argv + argc);
    if (arguments.size() == 4 && arguments[0] == "start") {
        copy_start_files(arguments[1], arguments[2], arguments[3]);
        if (arguments[1] == "freebsd") end_stack_walk(fs::path(arguments[3]) / "lib/libc/freebsd/lib/csu/riscv/crt1_s.S");
    } else if (arguments.size() == 3 && arguments[0] == "assym") {
        write_assym(arguments[1], arguments[2]);
    } else if ((arguments.size() == 4 || arguments.size() == 5) && arguments[0] == "headers") {
        collect_headers(arguments[1], arguments[2], arguments[3], arguments.size() == 5 ? arguments[4] : "");
    } else if (arguments.size() == 3 && arguments[0] == "guard") {
        guard_headers(arguments[1], arguments[2]);
    } else {
        usage();
    }
    return 0;
}
