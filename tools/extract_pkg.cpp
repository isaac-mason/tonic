#include "tool_support.h"

#include <cstdint>
#include <cstring>

extern "C" {
#include "vendor/puff/puff.h"
#include "vendor/xz/xz.h"
}

using namespace tool;

static const char *const usage =
    "extract_pkg <package.pkg> <output directory> <path in the payload> [--only <path> ...]\n"
    "\n"
    "Extracts the files below a path of a macOS installer package's payload (xar, then pbzx, then cpio) into the\n"
    "output directory, without the path. With --only, just those paths below it.\n";

static uint64_t read_big_endian(std::FILE *file, int bytes) {
    uint64_t value = 0;
    for (int i = 0; i < bytes; i++) {
        int c = std::fgetc(file);
        if (c == EOF) fatal("the package ends early");
        value = value << 8 | static_cast<uint64_t>(c);
    }
    return value;
}

static void read_exactly(std::FILE *file, void *buffer, size_t size) {
    if (std::fread(buffer, 1, size, file) != size) fatal("the package ends early");
}

static std::string xml_value(const std::string &element, const char *tag) {
    std::string open = std::string("<") + tag + ">";
    size_t start = element.find(open);
    if (start == std::string::npos) fatal(std::string("the xar table of contents has no ") + tag);
    start += open.size();
    size_t end = element.find(std::string("</") + tag, start);
    if (end == std::string::npos) fatal(std::string("the xar table of contents has no end of ") + tag);
    return element.substr(start, end - start);
}

struct Xar {
    std::FILE *file;
    uint64_t heap;
    std::string table;
};

static Xar open_xar(std::FILE *file) {
    char signature[4];
    read_exactly(file, signature, 4);
    if (std::memcmp(signature, "xar!", 4) != 0) fatal("expected the xar! signature");
    uint64_t header_size = read_big_endian(file, 2);
    uint64_t version = read_big_endian(file, 2);
    if (version > 1) fatal("the xar archive is newer than version 1");
    uint64_t compressed = read_big_endian(file, 8);
    uint64_t length = read_big_endian(file, 8);
    read_big_endian(file, 4);
    if (std::fseek(file, static_cast<long>(header_size), SEEK_SET) != 0) fatal("unable to seek in the package");

    std::vector<unsigned char> packed(compressed);
    read_exactly(file, packed.data(), packed.size());
    if (packed.size() < 2) fatal("the xar table of contents is empty");

    std::string table(length, '\0');
    unsigned long destination = length;
    unsigned long source = static_cast<unsigned long>(packed.size()) - 2;
    if (puff(reinterpret_cast<unsigned char *>(&table[0]), &destination, packed.data() + 2, &source) != 0 || destination != length)
        fatal("unable to inflate the xar table of contents");
    return {file, header_size + compressed, table};
}

struct Region {
    uint64_t offset, length;
};

static Region find_in_xar(const Xar &xar, const std::string &name) {
    size_t start = 0;
    while ((start = xar.table.find("<file", start)) != std::string::npos) {
        size_t end = xar.table.find("</file", start);
        if (end == std::string::npos) fatal("the xar table of contents has a file without an end");
        std::string element = xar.table.substr(start, end - start);
        if (xml_value(element, "name") == name)
            return {xar.heap + std::stoull(xml_value(element, "offset")), std::stoull(xml_value(element, "length"))};
        start = end + 1;
    }
    fatal("the xar archive has no " + name);
}

enum class Kind { Directory, Regular, Link, Other };

class Cpio {
public:
    Cpio(fs::path output, std::string prefix, std::vector<std::string> only)
        : output_(std::move(output)), prefix_(std::move(prefix)), only_(std::move(only)) {}

    void push(const unsigned char *data, size_t size) {
        pending_.append(reinterpret_cast<const char *>(data), size);
        while (step()) {
        }
        if (position_ > (1u << 20)) {
            pending_.erase(0, position_);
            position_ = 0;
        }
    }

    bool finished() const { return finished_; }

    void finish() {
        // A framework's Headers can precede Versions/Current in the payload.
        auto make_link = [](const auto &entry) {
            const auto &[link, target] = entry;
            fs::path resolved = link.parent_path() / target;
            std::error_code error;
            if (!fs::exists(resolved, error)) return false;
            if (fs::is_directory(resolved, error)) {
                fs::create_directory_symlink(target, link, error);
                if (error) fs::copy(resolved, link, fs::copy_options::recursive, error);
            } else {
                fs::create_symlink(target, link, error);
                if (error) fs::copy_file(resolved, link, fs::copy_options::overwrite_existing, error);
            }
            if (error) warn("unable to link '" + link.string() + "' to '" + target + "'");
            return true;
        };
        while (!links_.empty()) {
            auto end = std::remove_if(links_.begin(), links_.end(), make_link);
            if (end == links_.end()) break;
            links_.erase(end, links_.end());
        }
        for (const auto &[link, target] : links_) {
            std::error_code error;
            fs::create_symlink(target, link, error);
            if (error) warn("unable to link '" + link.string() + "' to '" + target + "'");
        }
    }

private:
    size_t available() const { return pending_.size() - position_; }

    static uint64_t octal(const char *text, size_t length) {
        uint64_t value = 0;
        for (size_t i = 0; i < length; i++) {
            if (text[i] >= '0' && text[i] <= '7') value = value << 3 | static_cast<uint64_t>(text[i] - '0');
        }
        return value;
    }

    bool selected(const std::string &name, std::string &relative) const {
        std::string clean = name.compare(0, 2, "./") == 0 ? name.substr(2) : name;
        if (clean.compare(0, prefix_.size(), prefix_) != 0) return false;
        if (!prefix_.empty() && clean.size() > prefix_.size() && clean[prefix_.size()] != '/') return false;
        relative = clean.substr(prefix_.size());
        if (!relative.empty() && relative[0] == '/') relative.erase(0, 1);
        if (relative.empty()) return false;
        std::istringstream parts(relative);
        std::string part;
        while (std::getline(parts, part, '/')) {
            if (part == "..") fatal("the payload has a path with ..: " + name);
        }
        if (only_.empty()) return true;
        for (const std::string &path : only_) {
            if (relative == path || relative.compare(0, path.size() + 1, path + "/") == 0) return true;
            if (path.compare(0, relative.size() + 1, relative + "/") == 0) return true;
        }
        return false;
    }

    bool step() {
        if (finished_) return false;
        if (state_ == State::Header) {
            const size_t header_size = 76;
            if (available() < header_size) return false;
            const char *header = pending_.data() + position_;
            uint64_t mode = octal(header + 18, 6);
            name_size_ = octal(header + 59, 6);
            size_ = octal(header + 65, 11);
            position_ += header_size;
            switch (mode & 0170000) {
            case 0040000: kind_ = Kind::Directory; break;
            case 0120000: kind_ = Kind::Link; break;
            case 0100000:
            case 0110000: kind_ = Kind::Regular; break;
            default: kind_ = Kind::Other; break;
            }
            state_ = State::Name;
            return true;
        }
        if (state_ == State::Name) {
            if (available() < name_size_) return false;
            name_.assign(pending_.data() + position_, name_size_ ? name_size_ - 1 : 0);
            position_ += name_size_;
            if (name_ == "TRAILER!!!") {
                finished_ = true;
                return false;
            }
            if (kind_ == Kind::Other) fatal("the payload has an entry that is neither a file, a directory nor a link: " + name_);
            selected_ = selected(name_, relative_);
            state_ = State::Data;
            remaining_ = size_;
            file_ = nullptr;
            target_.clear();
            if (kind_ == Kind::Directory && selected_) {
                std::error_code error;
                fs::create_directories(output_ / relative_, error);
            }
            if (kind_ == Kind::Regular && selected_) {
                fs::path path = output_ / relative_;
                std::error_code error;
                fs::create_directories(path.parent_path(), error);
                file_ = std::fopen(path.string().c_str(), "wb");
                if (!file_) fatal("unable to create '" + path.string() + "'");
            }
            return true;
        }
        size_t take = std::min<uint64_t>(remaining_, available());
        if (file_ && std::fwrite(pending_.data() + position_, 1, take, file_) != take) fatal("unable to write '" + relative_ + "'");
        if (kind_ == Kind::Link) target_.append(pending_.data() + position_, take);
        position_ += take;
        remaining_ -= take;
        if (remaining_ > 0) return false;
        if (file_ && std::fclose(file_) != 0) fatal("unable to write '" + relative_ + "'");
        file_ = nullptr;
        if (kind_ == Kind::Link && selected_) {
            fs::path path = output_ / relative_;
            std::error_code error;
            fs::create_directories(path.parent_path(), error);
            links_.push_back({path, target_});
        }
        state_ = State::Header;
        return true;
    }

    enum class State { Header, Name, Data };
    fs::path output_;
    std::string prefix_;
    std::vector<std::string> only_;
    std::string pending_;
    size_t position_ = 0;
    State state_ = State::Header;
    Kind kind_ = Kind::Other;
    uint64_t name_size_ = 0, size_ = 0, remaining_ = 0;
    std::string name_, relative_, target_;
    bool selected_ = false, finished_ = false;
    std::FILE *file_ = nullptr;
    std::vector<std::pair<fs::path, std::string>> links_;
};

static void extract_pbzx(const Xar &xar, const Region &payload, Cpio &cpio) {
    std::FILE *file = xar.file;
    if (std::fseek(file, static_cast<long>(payload.offset), SEEK_SET) != 0) fatal("unable to seek in the package");
    char magic[4];
    read_exactly(file, magic, 4);
    if (std::memcmp(magic, "pbzx", 4) != 0) fatal("expected the pbzx header");

    xz_crc32_init();
    xz_crc64_init();
    struct xz_dec *decoder = xz_dec_init(XZ_PREALLOC, 1u << 24);
    if (!decoder) fatal("unable to start the xz decoder");
    std::vector<unsigned char> input, output(1u << 16);
    uint64_t flags = read_big_endian(file, 8);
    while (flags & (1u << 24)) {
        flags = read_big_endian(file, 8);
        uint64_t length = read_big_endian(file, 8);
        input.resize(length);
        read_exactly(file, input.data(), input.size());
        if (length == 0x1000000) {
            cpio.push(input.data(), input.size());
            continue;
        }
        if (length < 8 || std::memcmp(input.data(), "\xfd" "7zXZ\0", 6) != 0 || std::memcmp(input.data() + length - 2, "YZ", 2) != 0)
            fatal("a pbzx chunk is not an xz stream");
        struct xz_buf buffer = {};
        buffer.in = input.data();
        buffer.in_size = input.size();
        buffer.out = output.data();
        buffer.out_size = output.size();
        do {
            buffer.out_pos = 0;
            enum xz_ret status = xz_dec_catrun(decoder, &buffer, false);
            if (status != XZ_OK && status != XZ_STREAM_END) fatal("unable to decode a pbzx chunk: xz status " + std::to_string(static_cast<int>(status)));
            cpio.push(output.data(), buffer.out_pos);
        } while (buffer.in_pos < buffer.in_size || buffer.out_pos == buffer.out_size);
    }
    xz_dec_end(decoder);
}

int main(int argc, char **argv) {
    std::vector<std::string> positionals, only;
    for (int i = 1; i < argc; i++) {
        std::string argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            std::fputs(usage, stderr);
            return 0;
        }
        if (argument == "--only") {
            if (i + 1 >= argc) fatal("expected a path after --only");
            only.push_back(argv[++i]);
        } else {
            positionals.push_back(argument);
        }
    }
    if (positionals.size() != 3) fatal("expected a package, an output directory and a path in the payload");

    std::FILE *file = std::fopen(positionals[0].c_str(), "rb");
    if (!file) fatal("unable to open '" + positionals[0] + "'");
    Xar xar = open_xar(file);
    Region payload = find_in_xar(xar, "Payload");

    std::string prefix = positionals[2];
    while (!prefix.empty() && prefix.back() == '/') prefix.pop_back();
    Cpio cpio(positionals[1], prefix, only);
    extract_pbzx(xar, payload, cpio);
    if (!cpio.finished()) fatal("the payload has no end");
    cpio.finish();
    std::fclose(file);
    return 0;
}
