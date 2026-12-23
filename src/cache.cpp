#include "cache.h"

#include <siphash/SipHash.h>

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>

namespace {

const unsigned char HASH_KEY[16] = {
    0x02, 0xe9, 0xfa, 0xfe, 0xe0, 0x95, 0x81, 0x55,
    0xf5, 0x5a, 0x15, 0xcb, 0x4a, 0xf4, 0x00, 0x09,
};

const uint32_t CACHE_FORMAT_VERSION = 2;
const char *CACHE_VERSION_TAG_PREFIX = "tonic-cache-v";
const std::chrono::hours USE_INTERVAL(1);
const std::chrono::hours PRUNE_INTERVAL(7 * 24);
const std::chrono::hours PRUNE_AFTER(31 * 24);
const char CACHE_MAGIC[8] = {'T', 'O', 'N', 'I', 'C', 'M', 'F', '2'};

thread_local int builderDepth = 0;

// Zig streams SipHash through update calls. The pinned LLVM header exposes the
// one-shot siphash<1, 3> template, so the streaming surface buffers the message
// and finalizes once with the same key and parameters Zig uses.
class Hasher {
public:
    void update(const void *data, size_t size) {
        if (size != 0)
            bytes.append(static_cast<const char *>(data), size);
    }

    void update(const std::string &value) {
        update(value.data(), value.size());
    }

    Digest final() const {
        Digest result;
        siphash<1, 3>(reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size(), HASH_KEY, result.bytes);
        return result;
    }

private:
    std::string bytes;
};

void appendLe64(std::string &out, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xff));
}

void appendLe32(std::string &out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xff));
}

uint64_t readLe64(const char *data) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i)
        value |= static_cast<uint64_t>(static_cast<unsigned char>(data[i])) << (i * 8);
    return value;
}

uint64_t readLeU64(const std::string &data, size_t offset) {
    return readLe64(data.data() + offset);
}

std::string joinPath(const std::string &directory, const std::string &name) {
    if (directory.empty())
        return name;
    if (directory.back() == '/' || directory.back() == '\\')
        return directory + name;
    return directory + "/" + name;
}

std::string slashPath(const std::string &path) {
#ifdef _WIN32
    std::string result = path;
    for (char &c : result) {
        if (c == '\\')
            c = '/';
    }
    return result;
#else
    return path;
#endif
}

std::string joinPrefixPath(const std::string &root, const std::string &relative) {
    if (relative.empty() || relative == ".")
        return root;
    if (root == "/")
        return root + relative;
    return root + "/" + relative;
}

bool pathBelowRoot(const std::string &absolute, const std::string &root) {
    if (root == "/")
        return absolute.size() > 1 && absolute[0] == '/';
    if (absolute == root)
        return true;
    return absolute.size() > root.size() && absolute.compare(0, root.size(), root) == 0 &&
           absolute[root.size()] == '/';
}

bool makeAbsolute(std::string &path, std::string &error) {
    llvm::SmallString<256> value(path);
    std::error_code ec = llvm::sys::fs::make_absolute(value);
    if (ec) {
        error = ec.message();
        return false;
    }
    llvm::sys::path::remove_dots(value, true);
    path.assign(value.begin(), value.end());
    return true;
}

std::mutex &processMutexFor(const std::string &path) {
    static std::mutex registryMutex;
    static std::map<std::string, std::mutex *> registry;
    std::lock_guard<std::mutex> guard(registryMutex);
    auto it = registry.find(path);
    if (it != registry.end())
        return *it->second;
    std::mutex *created = new std::mutex();
    registry[path] = created;
    return *created;
}

int64_t modificationTimeNs(const llvm::sys::fs::file_status &status) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(status.getLastModificationTime().time_since_epoch()).count();
}

bool isWriteRefusal(const std::error_code &ec) {
    return ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted ||
           ec == std::errc::read_only_file_system;
}

void setModificationTimeToNow(const std::string &path) {
    std::error_code ignored;
    std::filesystem::last_write_time(std::filesystem::u8path(path), std::filesystem::file_time_type::clock::now(), ignored);
}

bool isOlderThan(const llvm::sys::fs::file_status &status, std::chrono::hours age) {
    return std::chrono::system_clock::now() - status.getLastModificationTime() > age;
}

struct PathStat {
    uint64_t size = 0;
    uint64_t inode = 0;
    int64_t mtime = 0;
    bool isDirectory = false;
    bool isRegular = false;
};

bool statPath(const std::string &path, PathStat &result, bool &exists, std::error_code &ec) {
    llvm::sys::fs::file_status status;
    ec = llvm::sys::fs::status(path, status, true);
    if (ec) {
        exists = false;
        if (ec == std::make_error_code(std::errc::no_such_file_or_directory))
            ec.clear();
        return !ec;
    }
    exists = true;
    result.size = status.getSize();
    result.inode = status.getUniqueID().getFile();
    result.mtime = modificationTimeNs(status);
    result.isDirectory = llvm::sys::fs::is_directory(status);
    result.isRegular = llvm::sys::fs::is_regular_file(status);
    return true;
}

bool readWholeFile(int fd, std::string &out, std::string &error) {
    llvm::sys::fs::file_status status;
    std::error_code ec = llvm::sys::fs::status(llvm::sys::fs::convertFDToNativeFile(fd), status);
    if (ec) {
        error = ec.message();
        return false;
    }
    uint64_t size = status.getSize();
    out.resize(static_cast<size_t>(size));
    size_t offset = 0;
    while (offset < size) {
        auto n = llvm::sys::fs::readNativeFileSlice(
            llvm::sys::fs::convertFDToNativeFile(fd),
            llvm::MutableArrayRef<char>(out.data() + offset, static_cast<size_t>(size) - offset), offset);
        if (!n) {
            error = llvm::toString(n.takeError());
            return false;
        }
        if (*n == 0)
            break;
        offset += *n;
    }
    out.resize(offset);
    return true;
}

bool readWholePath(const std::string &path, std::string &out, std::string &error) {
    int fd = -1;
    std::error_code ec = llvm::sys::fs::openFileForRead(path, fd, llvm::sys::fs::OF_None);
    if (ec) {
        error = "open file '" + path + "': " + ec.message();
        return false;
    }
    bool ok = readWholeFile(fd, out, error);
    llvm::sys::Process::SafelyCloseFileDescriptor(fd);
    if (!ok) {
        error = "read file '" + path + "': " + error;
        return false;
    }
    return true;
}

bool hashFileContents(const std::string &path, Digest &digest, std::string &error) {
    int fd = -1;
    std::error_code ec = llvm::sys::fs::openFileForRead(path, fd, llvm::sys::fs::OF_None);
    if (ec) {
        error = "open file '" + path + "': " + ec.message();
        return false;
    }
    Hasher hasher;
    char buffer[65536];
    uint64_t offset = 0;
    while (true) {
        auto n = llvm::sys::fs::readNativeFileSlice(
            llvm::sys::fs::convertFDToNativeFile(fd), llvm::MutableArrayRef<char>(buffer, sizeof buffer), offset);
        if (!n) {
            error = "read file '" + path + "': " + llvm::toString(n.takeError());
            llvm::sys::Process::SafelyCloseFileDescriptor(fd);
            return false;
        }
        if (*n == 0)
            break;
        hasher.update(buffer, *n);
        offset += *n;
    }
    llvm::sys::Process::SafelyCloseFileDescriptor(fd);
    digest = hasher.final();
    return true;
}

bool hashDirectory(const std::string &path, Digest &digest, std::string &error) {
    std::error_code ec;
    llvm::sys::fs::directory_iterator it(path, ec, false);
    if (ec) {
        error = "open directory '" + path + "': " + ec.message();
        return false;
    }
    llvm::sys::fs::directory_iterator end;
    std::vector<std::string> entries;
    while (it != end) {
        llvm::sys::fs::file_type type = it->type();
        uint8_t kind = 3;
        if (type == llvm::sys::fs::file_type::regular_file)
            kind = 1;
        else if (type == llvm::sys::fs::file_type::directory_file)
            kind = 2;
        llvm::StringRef name = llvm::sys::path::filename(it->path());
        std::string entry;
        entry.push_back(static_cast<char>(kind));
        entry.append(name.begin(), name.end());
        entries.push_back(entry);
        it.increment(ec);
        if (ec) {
            error = "read directory '" + path + "': " + ec.message();
            return false;
        }
    }
    std::sort(entries.begin(), entries.end(), [](const std::string &a, const std::string &b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char ca, char cb) {
            return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb);
        });
    });
    Hasher hasher;
    for (const std::string &entry : entries) {
        hasher.update(entry);
        char zero = 0;
        hasher.update(&zero, 1);
    }
    digest = hasher.final();
    return true;
}

bool hashPath(const std::string &path, const PathStat &stat, Digest &digest, std::string &error) {
    if (stat.isDirectory)
        return hashDirectory(path, digest, error);
    return hashFileContents(path, digest, error);
}

void appendInputBytes(Hasher &hasher, const std::string &bytes) {
    std::string length;
    appendLe64(length, bytes.size());
    hasher.update(length);
    hasher.update(bytes);
}

void appendInputUint(Hasher &hasher, uint64_t value) {
    std::string encoded;
    appendLe64(encoded, value);
    hasher.update(encoded);
}

const uint8_t FLAG_IS_DIRECTORY = 1 << 0;
const uint8_t FLAG_METADATA_ONLY = 1 << 1;
const uint8_t FLAG_EXISTS = 1 << 2;
const uint8_t FLAG_PREFIX_SHIFT = 3;
const uint8_t FLAG_IS_OUTPUT = 1 << 6;

struct FileRecord {
    uint64_t size = 0;
    uint64_t inode = 0;
    int64_t mtime = 0;
    Digest digest;
    uint8_t flags = 0;
    std::string path;

    uint8_t prefix() const { return static_cast<uint8_t>((flags >> FLAG_PREFIX_SHIFT) & 7); }
    bool isDirectory() const { return (flags & FLAG_IS_DIRECTORY) != 0; }
    bool metadataOnly() const { return (flags & FLAG_METADATA_ONLY) != 0; }
    bool exists() const { return (flags & FLAG_EXISTS) != 0; }
    bool isOutput() const { return (flags & FLAG_IS_OUTPUT) != 0; }

    std::string flagsAndPath() const {
        std::string result;
        result.push_back(static_cast<char>(flags));
        result.append(path);
        result.push_back('\0');
        return result;
    }
};

bool encodePrefixedPath(const Cache &cache, uint8_t prefix, const std::string &absolute, std::string &stored,
                        std::string &error, const char *kind) {
    if (prefix > 7) {
        error = std::string(kind) + " '" + absolute + "' uses invalid prefix index " +
                std::to_string(static_cast<unsigned>(prefix));
        return false;
    }
    if (prefix == 0) {
        stored = slashPath(absolute);
        return true;
    }
    const std::string &root = cache.prefixRoots[prefix];
    if (root.empty()) {
        error = std::string(kind) + " '" + absolute + "' uses unregistered prefix " +
                std::to_string(static_cast<unsigned>(prefix));
        return false;
    }
    std::string normalized = slashPath(absolute);
    if (!pathBelowRoot(normalized, root)) {
        error = std::string(kind) + " '" + normalized + "' is outside prefix " +
                std::to_string(static_cast<unsigned>(prefix)) + " root '" + root + "'";
        return false;
    }
    if (normalized == root)
        stored = ".";
    else if (root == "/")
        stored = normalized.substr(1);
    else
        stored = normalized.substr(root.size() + 1);
    return true;
}

bool resolvePrefixedPath(const Cache &cache, uint8_t prefix, const std::string &stored, std::string &absolute,
                         std::string &error, const char *kind) {
    if (prefix > 7) {
        error = std::string(kind) + " '" + stored + "' uses invalid prefix index " +
                std::to_string(static_cast<unsigned>(prefix));
        return false;
    }
    if (prefix == 0) {
        absolute = stored;
        return true;
    }
    const std::string &root = cache.prefixRoots[prefix];
    if (root.empty()) {
        error = std::string(kind) + " '" + stored + "' uses unregistered prefix " +
                std::to_string(static_cast<unsigned>(prefix));
        return false;
    }
    absolute = joinPrefixPath(root, stored);
    return true;
}

uint64_t recordBytes(const FileRecord &record) {
    return 41 + record.path.size() + 1;
}

uint64_t recordStride(const FileRecord &record) {
    uint64_t end = 41 + record.path.size();
    uint64_t padding = 8 - (end % 8);
    return end + padding;
}

void encodeRecord(std::string &out, const FileRecord &record) {
    appendLe64(out, record.size);
    appendLe64(out, record.inode);
    appendLe64(out, static_cast<uint64_t>(record.mtime));
    out.append(reinterpret_cast<const char *>(record.digest.bytes), 16);
    out.push_back(static_cast<char>(record.flags));
    out.append(record.path);
    out.push_back('\0');
    while (out.size() % 8 != 0)
        out.push_back('\0');
}

bool decodeRecords(const std::string &payload, std::vector<FileRecord> &records) {
    size_t offset = 0;
    while (offset < payload.size()) {
        if (offset + 42 > payload.size())
            return false;
        FileRecord record;
        record.size = readLeU64(payload, offset);
        record.inode = readLeU64(payload, offset + 8);
        record.mtime = static_cast<int64_t>(readLeU64(payload, offset + 16));
        std::memcpy(record.digest.bytes, payload.data() + offset + 24, 16);
        record.flags = static_cast<uint8_t>(payload[offset + 40]);
        const char *begin = payload.data() + offset + 41;
        const char *end = payload.data() + payload.size();
        const char *zero = static_cast<const char *>(std::memchr(begin, 0, static_cast<size_t>(end - begin)));
        if (!zero)
            return false;
        record.path.assign(begin, zero);
        uint64_t stride = recordStride(record);
        if (offset + stride > payload.size())
            return false;
        for (uint64_t i = 41 + record.path.size() + 1; i < stride; ++i) {
            if (payload[offset + i] != '\0')
                return false;
        }
        records.push_back(record);
        offset += static_cast<size_t>(stride);
    }
    return true;
}

bool parseManifest(const std::string &content, std::vector<FileRecord> &records, Manifest::CheckResult &failure) {
    if (content.size() < 25 || std::memcmp(content.data(), CACHE_MAGIC, 8) != 0) {
        failure = Manifest::CheckResult::IncompleteManifest;
        return false;
    }
    failure = Manifest::CheckResult::InvalidManifest;
    Digest checksum = cacheHashBytes(content.substr(24));
    if (std::memcmp(checksum.bytes, content.data() + 8, 16) != 0 || content.back() != '\0')
        return false;
    return decodeRecords(content.substr(24, content.size() - 25), records);
}

Digest outputDigest(const Digest &inputDigest, const std::vector<FileRecord> &records) {
    Hasher hasher;
    hasher.update(inputDigest.bytes, 16);
    for (const FileRecord &record : records) {
        if (!record.isOutput())
            hasher.update(record.digest.bytes, 16);
    }
    return hasher.final();
}

bool parseDigest(llvm::StringRef text, Digest &digest) {
    if (text.size() != 32)
        return false;
    for (unsigned i = 0; i < 16; ++i) {
        uint8_t value = 0;
        if (text.substr(i * 2, 2).getAsInteger(16, value))
            return false;
        digest.bytes[i] = value;
    }
    return digest.hex() == text;
}

bool isSameFile(int fd, const std::string &path) {
    llvm::sys::fs::file_status opened;
    llvm::sys::fs::file_status current;
    return !llvm::sys::fs::status(llvm::sys::fs::convertFDToNativeFile(fd), opened) &&
           !llvm::sys::fs::status(path, current) && opened.getUniqueID() == current.getUniqueID();
}

bool isSafeRelativeName(const std::string &name) {
    if (name.empty())
        return false;
    if (name[0] == '/' || name[0] == '\\')
        return false;
    if (name.size() >= 2 && name[1] == ':')
        return false;
    size_t start = 0;
    while (start <= name.size()) {
        size_t end = name.find_first_of("/\\", start);
        if (end == std::string::npos)
            end = name.size();
        std::string component = name.substr(start, end - start);
        if (component == "..")
            return false;
        if (end == name.size())
            break;
        start = end + 1;
    }
    return true;
}

bool verifyOutputFile(const std::string &path, const ManifestOutput &output) {
    PathStat stat;
    bool exists = false;
    std::error_code ec;
    if (!statPath(path, stat, exists, ec) || !exists || stat.isDirectory || !stat.isRegular)
        return false;
    if (stat.size != output.size)
        return false;
    Digest digest;
    std::string error;
    if (!hashFileContents(path, digest, error))
        return false;
    return digest == output.digest;
}

struct DepToken {
    enum class Kind { Target, TargetMustResolve, Prereq, PrereqMustResolve, Error };
    Kind kind = Kind::Error;
    std::string bytes;
    size_t index = 0;
    const char *errorName = "";
};

class DepTokenizer {
public:
    explicit DepTokenizer(const std::string &input) : bytes(input) {}

    DepToken next() {
        bool mustResolve = false;
        size_t start = index;
        while (index < bytes.size()) {
            char c = bytes[index];
            switch (state) {
            case State::Lhs:
                if (c == '\t' || c == '\n' || c == '\r' || c == ' ')
                    ++index;
                else {
                    start = index;
                    state = State::Target;
                }
                break;
            case State::Target:
                switch (c) {
                case '\n': case '\r':
                    return illegal("invalid_target", index, c);
                case '$':
                    state = State::TargetDollarSign;
                    ++index;
                    break;
                case '\\':
                    state = State::TargetReverseSolidus;
                    ++index;
                    break;
                case ':':
                    state = State::TargetColon;
                    ++index;
                    break;
                case '\t': case ' ': {
                    state = State::TargetSpace;
                    std::string value = bytes.substr(start, index - start);
                    ++index;
                    return finishTarget(mustResolve, value);
                }
                default:
                    ++index;
                    break;
                }
                break;
            case State::TargetReverseSolidus:
                if (c == '\t' || c == '\n' || c == '\r')
                    return illegal("bad_target_escape", index, c);
                if (c == ' ' || c == '#' || c == '\\')
                    mustResolve = true;
                if (c == '$')
                    state = State::TargetDollarSign;
                else
                    state = State::Target;
                ++index;
                break;
            case State::TargetDollarSign:
                if (c == '$') {
                    mustResolve = true;
                    state = State::Target;
                    ++index;
                } else {
                    return illegal("expected_dollar", index, c);
                }
                break;
            case State::TargetColon:
                if (c == '\n' || c == '\r') {
                    std::string value = bytes.substr(start, index - 1 - start);
                    if (!value.empty()) {
                        state = State::Lhs;
                        return finishTarget(mustResolve, value);
                    }
                    state = State::Lhs;
                } else if (c == '/' || c == '\\') {
                    state = State::TargetColonReverseSolidus;
                    ++index;
                } else {
                    std::string value = bytes.substr(start, index - 1 - start);
                    if (!value.empty()) {
                        state = State::Rhs;
                        return finishTarget(mustResolve, value);
                    }
                    state = State::Lhs;
                }
                break;
            case State::TargetColonReverseSolidus:
                if (c == '\n' || c == '\r') {
                    std::string value = bytes.substr(start, index - 2 - start);
                    if (!value.empty()) {
                        state = State::Lhs;
                        return finishTarget(mustResolve, value);
                    }
                    state = State::Lhs;
                } else {
                    state = State::Target;
                }
                break;
            case State::TargetSpace:
                if (c == '\t' || c == ' ')
                    ++index;
                else if (c == ':') {
                    state = State::Rhs;
                    ++index;
                } else {
                    return illegal("expected_colon", index, c);
                }
                break;
            case State::Rhs:
                if (c == '\t' || c == ' ')
                    ++index;
                else if (c == '\n' || c == '\r')
                    state = State::Lhs;
                else if (c == '\\') {
                    state = State::RhsContinuation;
                    ++index;
                } else if (c == '"') {
                    state = State::PrereqQuote;
                    ++index;
                    start = index;
                } else {
                    start = index;
                    state = State::Prereq;
                }
                break;
            case State::RhsContinuation:
                if (c == '\n') {
                    state = State::Rhs;
                    ++index;
                } else if (c == '\r') {
                    state = State::RhsContinuationLinefeed;
                    ++index;
                } else {
                    return illegal("continuation_eol", index, c);
                }
                break;
            case State::RhsContinuationLinefeed:
                if (c == '\n') {
                    state = State::Rhs;
                    ++index;
                } else {
                    return illegal("continuation_eol", index, c);
                }
                break;
            case State::PrereqQuote:
                if (c == '"') {
                    std::string value = bytes.substr(start, index - start);
                    ++index;
                    state = State::Rhs;
                    return finishPrereq(mustResolve, value);
                }
                ++index;
                break;
            case State::Prereq:
                if (c == '\t' || c == ' ') {
                    std::string value = bytes.substr(start, index - start);
                    state = State::Rhs;
                    return finishPrereq(mustResolve, value);
                }
                if (c == '\n' || c == '\r') {
                    std::string value = bytes.substr(start, index - start);
                    state = State::Lhs;
                    return finishPrereq(mustResolve, value);
                }
                if (c == '\\') {
                    state = State::PrereqContinuation;
                    ++index;
                } else {
                    ++index;
                }
                break;
            case State::PrereqContinuation:
                if (c == '\n') {
                    ++index;
                    state = State::Rhs;
                    return finishPrereq(mustResolve, bytes.substr(start, index - 2 - start));
                }
                if (c == '\r') {
                    state = State::PrereqContinuationLinefeed;
                    ++index;
                } else if (c == '\\') {
                    ++index;
                } else if (c == ' ') {
                    mustResolve = true;
                    state = State::Prereq;
                    ++index;
                } else {
                    state = State::Prereq;
                    ++index;
                }
                break;
            case State::PrereqContinuationLinefeed:
                if (c == '\n') {
                    ++index;
                    state = State::Rhs;
                    return finishPrereq(mustResolve, bytes.substr(start, index - 3 - start));
                }
                return illegal("continuation_eol", index, c);
            }
        }
        switch (state) {
        case State::Lhs:
        case State::Rhs:
        case State::RhsContinuation:
        case State::RhsContinuationLinefeed:
            return DepToken{};
        case State::Target:
            return incomplete("incomplete_target", start);
        case State::TargetReverseSolidus:
        case State::TargetDollarSign:
            return illegal("incomplete_escape", index - 1, bytes[index - 1]);
        case State::TargetColon: {
            std::string value = bytes.substr(start, index - 1 - start);
            if (!value.empty()) {
                ++index;
                state = State::Rhs;
                return finishTarget(mustResolve, value);
            }
            state = State::Lhs;
            return DepToken{};
        }
        case State::TargetColonReverseSolidus: {
            std::string value = bytes.substr(start, index - 2 - start);
            if (!value.empty()) {
                ++index;
                state = State::Rhs;
                return finishTarget(mustResolve, value);
            }
            state = State::Lhs;
            return DepToken{};
        }
        case State::TargetSpace:
            return illegal("expected_colon", index - 1, bytes[index - 1]);
        case State::PrereqQuote:
            return incomplete("incomplete_quoted_prerequisite", start);
        case State::Prereq: {
            std::string value = bytes.substr(start, index - start);
            state = State::Lhs;
            return finishPrereq(mustResolve, value);
        }
        case State::PrereqContinuation: {
            std::string value = bytes.substr(start, index - 1 - start);
            state = State::Lhs;
            return finishPrereq(mustResolve, value);
        }
        case State::PrereqContinuationLinefeed: {
            std::string value = bytes.substr(start, index - 2 - start);
            state = State::Lhs;
            return finishPrereq(mustResolve, value);
        }
        }
        return DepToken{};
    }

    static std::string resolvePrereq(const std::string &input) {
        std::string out;
        bool escape = false;
        for (char c : input) {
            if (!escape) {
                if (c == '\\')
                    escape = true;
                else
                    out.push_back(c);
                continue;
            }
            if (c == ' ') {
                out.push_back(c);
                escape = false;
            } else if (c == '\\') {
                out.push_back(c);
            } else {
                out.push_back('\\');
                out.push_back(c);
                escape = false;
            }
        }
        return out;
    }

private:
    enum class State {
        Lhs,
        Target,
        TargetReverseSolidus,
        TargetDollarSign,
        TargetColon,
        TargetColonReverseSolidus,
        TargetSpace,
        Rhs,
        RhsContinuation,
        RhsContinuationLinefeed,
        PrereqQuote,
        Prereq,
        PrereqContinuation,
        PrereqContinuationLinefeed,
    };

    static DepToken finishTarget(bool mustResolve, const std::string &value) {
        DepToken token;
        token.kind = mustResolve ? DepToken::Kind::TargetMustResolve : DepToken::Kind::Target;
        token.bytes = value;
        return token;
    }

    static DepToken finishPrereq(bool mustResolve, const std::string &value) {
        DepToken token;
        token.kind = mustResolve ? DepToken::Kind::PrereqMustResolve : DepToken::Kind::Prereq;
        token.bytes = value;
        return token;
    }

    static DepToken incomplete(const char *name, size_t position) {
        DepToken token;
        token.kind = DepToken::Kind::Error;
        token.errorName = name;
        token.index = position;
        return token;
    }

    static DepToken illegal(const char *name, size_t position, char c) {
        DepToken token;
        token.kind = DepToken::Kind::Error;
        token.errorName = name;
        token.index = position;
        token.bytes.assign(1, c);
        return token;
    }

    const std::string &bytes;
    size_t index = 0;
    State state = State::Lhs;
};

} // namespace


std::string Digest::hex() const {
    static const char digits[] = "0123456789abcdef";
    std::string result;
    result.resize(32);
    for (unsigned i = 0; i < 16; ++i) {
        result[i * 2] = digits[bytes[i] >> 4];
        result[i * 2 + 1] = digits[bytes[i] & 0xf];
    }
    return result;
}

bool Digest::operator==(const Digest &other) const {
    return std::memcmp(bytes, other.bytes, sizeof bytes) == 0;
}

bool Digest::operator!=(const Digest &other) const {
    return !(*this == other);
}

CacheLock::~CacheLock() {
    release();
}

CacheLock::CacheLock(CacheLock &&other) noexcept : fd(other.fd), exclusive(other.exclusive), processMutex(other.processMutex) {
    other.fd = -1;
    other.exclusive = false;
    other.processMutex = nullptr;
}

CacheLock &CacheLock::operator=(CacheLock &&other) noexcept {
    if (this != &other) {
        release();
        fd = other.fd;
        exclusive = other.exclusive;
        processMutex = other.processMutex;
        other.fd = -1;
        other.exclusive = false;
        other.processMutex = nullptr;
    }
    return *this;
}

void CacheLock::release() {
    if (fd >= 0) {
        llvm::sys::fs::unlockFile(fd);
        llvm::sys::Process::SafelyCloseFileDescriptor(fd);
        fd = -1;
    }
    exclusive = false;
    if (processMutex) {
        static_cast<std::mutex *>(processMutex)->unlock();
        processMutex = nullptr;
    }
}

bool CacheLock::valid() const {
    return fd >= 0;
}

CacheInput CacheInput::fixedBytes(std::string data) {
    CacheInput input;
    input.kind = Kind::FixedBytes;
    input.bytes = std::move(data);
    return input;
}

CacheInput CacheInput::string(std::string text) {
    CacheInput input;
    input.kind = Kind::String;
    input.bytes = std::move(text);
    return input;
}

CacheInput CacheInput::stringsList(std::vector<std::string> values) {
    CacheInput input;
    input.kind = Kind::Strings;
    input.strings = std::move(values);
    return input;
}

CacheInput CacheInput::file(std::string path, uint8_t prefix, bool metadataOnly) {
    CacheInput input;
    input.kind = Kind::File;
    input.path = std::move(path);
    input.prefix = prefix;
    input.metadataOnly = metadataOnly;
    return input;
}

bool CacheEntry::valid() const {
    return !directory.empty() && lock.valid();
}

std::string CacheEntry::path(const std::string &name) const {
    return joinPath(directory, name);
}

Digest cacheHashBytes(const std::string &bytes) {
    Hasher hasher;
    hasher.update(bytes);
    return hasher.final();
}

bool resolveGlobalCacheRoot(std::string &root, std::string &variable, std::string &error) {
    std::optional<std::string> tonic = llvm::sys::Process::GetEnv("TONIC_GLOBAL_CACHE_DIR");
    if (tonic && !tonic->empty()) {
        variable = "TONIC_GLOBAL_CACHE_DIR";
        root = *tonic;
    } else {
        bool found = false;
#ifdef _WIN32
        std::optional<std::string> localAppData = llvm::sys::Process::GetEnv("LOCALAPPDATA");
        if (localAppData && !localAppData->empty()) {
            variable = "LOCALAPPDATA";
            root = joinPath(*localAppData, "tonic");
            found = true;
        }
#endif
        if (!found) {
            std::optional<std::string> xdg = llvm::sys::Process::GetEnv("XDG_CACHE_HOME");
            if (xdg && !xdg->empty()) {
                variable = "XDG_CACHE_HOME";
                root = joinPath(*xdg, "tonic");
                found = true;
            }
        }
        if (!found) {
            std::optional<std::string> home = llvm::sys::Process::GetEnv("HOME");
            if (home && !home->empty()) {
                variable = "HOME";
                root = joinPath(joinPath(*home, ".cache"), "tonic");
                found = true;
            }
        }
        if (!found) {
#ifdef _WIN32
            error = "global cache directory unavailable: none of TONIC_GLOBAL_CACHE_DIR, LOCALAPPDATA, XDG_CACHE_HOME and HOME is set";
#else
            error = "global cache directory unavailable: none of TONIC_GLOBAL_CACHE_DIR, XDG_CACHE_HOME and HOME is set";
#endif
            return false;
        }
    }
    std::string absoluteError;
    if (!makeAbsolute(root, absoluteError)) {
        error = "resolve cache directory '" + root + "' from " + variable + ": " + absoluteError;
        return false;
    }
    return true;
}

namespace {

bool setAside(const Cache &cache, const std::string &path, const std::function<bool(const std::string &)> &unused) {
    llvm::SmallString<256> directory;
    if (llvm::sys::fs::createUniqueDirectory(joinPath(cache.temporary, "tmp"), directory))
        return false;
    std::string aside = joinPath(directory.str().str(), "entry");
    bool removed = false;
    if (!llvm::sys::fs::rename(path, aside)) {
        removed = unused(aside);
        if (!removed && !llvm::sys::fs::exists(path))
            llvm::sys::fs::rename(aside, path);
    }
    llvm::sys::fs::remove_directories(directory, true);
    return removed;
}

bool isUnused(const std::string &path) {
    llvm::sys::fs::file_status status;
    return !llvm::sys::fs::status(path, status) && isOlderThan(status, PRUNE_AFTER);
}

std::vector<std::string> directoryEntries(const std::string &directory, std::error_code &ec) {
    std::vector<std::string> paths;
    for (llvm::sys::fs::directory_iterator it(directory, ec, false), end; it != end && !ec; it.increment(ec))
        paths.push_back(it->path());
    return paths;
}

bool isLoadedByPrograms(const std::string &output) {
    std::error_code ec;
    const std::vector<std::string> files = directoryEntries(output, ec);
    return (ec && ec != std::errc::no_such_file_or_directory) ||
           llvm::any_of(files, [](llvm::StringRef file) { return file.ends_with(".dylib") || file.ends_with(".dll"); });
}

bool lockUnusedManifest(const std::string &path, CacheLock &lock) {
    std::mutex &processMutex = processMutexFor(path);
    if (!processMutex.try_lock())
        return false;
    lock.processMutex = &processMutex;
    if (llvm::sys::fs::openFileForReadWrite(path, lock.fd, llvm::sys::fs::CD_OpenExisting, llvm::sys::fs::OF_None)) {
        lock.fd = -1;
        return false;
    }
    return !llvm::sys::fs::tryLockFile(lock.fd, std::chrono::milliseconds(0), llvm::sys::fs::LockKind::Exclusive) &&
           isSameFile(lock.fd, path);
}

bool pruneManifest(const Cache &cache, const Digest &inputDigest, std::set<std::string> &named) {
    const std::string path = joinPath(cache.manifests, inputDigest.hex());
    CacheLock lock;
    if (!lockUnusedManifest(path, lock))
        return !llvm::sys::fs::exists(path);
    std::string content;
    std::string ignored;
    if (!readWholeFile(lock.fd, content, ignored))
        return false;
    std::vector<FileRecord> records;
    Manifest::CheckResult failure;
    const bool complete = parseManifest(content, records, failure);
    const std::string output = complete ? joinPath(cache.outputs, outputDigest(inputDigest, records).hex()) : "";
    if (!isUnused(path) || (complete && isLoadedByPrograms(output))) {
        named.insert(output);
        return true;
    }
    if (complete)
        setAside(cache, output, [](const std::string &) { return true; });
    setAside(cache, path, [](const std::string &) { return true; });
    return true;
}

void pruneEntries(const Cache &cache) {
    Digest digest;
    std::set<std::string> named;
    std::error_code ec;
    const std::vector<std::string> manifests = directoryEntries(cache.manifests, ec);
    bool complete = !ec;
    for (const std::string &path : manifests) {
        if (parseDigest(llvm::sys::path::filename(path), digest) && !pruneManifest(cache, digest, named))
            complete = false;
    }
    for (const std::string &path : directoryEntries(cache.outputs, ec)) {
        if (complete && parseDigest(llvm::sys::path::filename(path), digest) && isUnused(path) &&
            !named.count(joinPath(cache.outputs, digest.hex())) && !isLoadedByPrograms(path))
            setAside(cache, path, isUnused);
    }
    for (const std::string &path : directoryEntries(cache.temporary, ec)) {
        if (llvm::sys::path::filename(path).starts_with("tmp-") && isUnused(path))
            llvm::sys::fs::remove_directories(path, true);
    }
}

void pruneCache(const Cache &cache) {
    const std::string timestamp = joinPath(cache.root, "prune.timestamp");
    llvm::sys::fs::file_status status;
    std::error_code ec = llvm::sys::fs::status(timestamp, status);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return;
    const auto age = std::chrono::system_clock::now() - status.getLastModificationTime();
    if (!ec && age < PRUNE_INTERVAL && age > -USE_INTERVAL)
        return;
    if (!ec && !llvm::sys::fs::can_write(timestamp))
        return;
    if (!ec)
        pruneEntries(cache);
    int fd = -1;
    if (!llvm::sys::fs::openFileForWrite(timestamp, fd, llvm::sys::fs::CD_CreateAlways))
        llvm::sys::Process::SafelyCloseFileDescriptor(fd);
}

} // namespace

Cache::Cache() = default;

Cache::~Cache() = default;

bool Cache::addPrefix(uint8_t index, const std::string &absoluteDirectory, std::string &error) {
    if (index == 0 || index > 7) {
        error = "prefix index " + std::to_string(static_cast<unsigned>(index)) + " must be between 1 and 7";
        return false;
    }
    if (prefixesFrozen) {
        error = "prefix " + std::to_string(static_cast<unsigned>(index)) + " registered after a manifest used the cache";
        return false;
    }
    if (!llvm::sys::path::is_absolute(absoluteDirectory)) {
        error = "prefix " + std::to_string(static_cast<unsigned>(index)) + " root '" + absoluteDirectory + "' is not absolute";
        return false;
    }
    std::string root = absoluteDirectory;
    std::string absoluteError;
    if (!makeAbsolute(root, absoluteError)) {
        error = "resolve prefix " + std::to_string(static_cast<unsigned>(index)) + " root '" + absoluteDirectory + "': " + absoluteError;
        return false;
    }
    root = slashPath(root);
    while (root.size() > 1 && root.back() == '/')
        root.pop_back();
    if (!prefixRoots[index].empty()) {
        if (prefixRoots[index] == root)
            return true;
        error = "prefix " + std::to_string(static_cast<unsigned>(index)) + " already registered as '" + prefixRoots[index] +
                "', cannot register '" + root + "'";
        return false;
    }
    prefixRoots[index] = root;
    return true;
}

bool Cache::addPrefix(uint8_t index, const std::string &absoluteDirectory) {
    std::string ignored;
    return addPrefix(index, absoluteDirectory, ignored);
}

bool Cache::open(const std::string &rootValue, std::string &error) {
    if (rootValue.empty()) {
        if (!resolveGlobalCacheRoot(root, rootVariable, error))
            return false;
    } else {
        root = rootValue;
        rootVariable = "cache root";
        std::string absoluteError;
        if (!makeAbsolute(root, absoluteError)) {
            error = "resolve cache directory '" + root + "' from " + rootVariable + ": " + absoluteError;
            return false;
        }
    }
    manifests = joinPath(root, "h");
    outputs = joinPath(root, "o");
    temporary = joinPath(root, "tmp");
    const char *names[] = {"h", "o", "tmp"};
    for (const char *name : names) {
        std::string path = joinPath(root, name);
        std::error_code ec = llvm::sys::fs::create_directories(path);
        if (ec && isWriteRefusal(ec) && (path == temporary || llvm::sys::fs::is_directory(path)))
            continue;
        if (ec) {
            error = "create directory '" + path + "' failed: " + ec.message() + " (" + rootVariable + ")";
            return false;
        }
    }
    pruneCache(*this);
    return true;
}

struct Manifest::Impl {
    enum class State { Input, Hit, HitDigested, Miss, MissDigested, Finalized };

    Cache *cache = nullptr;
    Hasher hashState;
    Digest inputDigest;
    bool haveInputDigest = false;
    CacheLock lock;
    bool readOnly = false;
    bool recentlyUsed = false;
    bool wantRefreshTimestamp = true;
    std::vector<FileRecord> inputRecords;
    std::vector<FileRecord> files;
    std::vector<ManifestOutput> outputRecords;
    bool statsChanged = false;
    State state = State::Input;
    CheckResult lastResult = CheckResult::InvalidManifest;
    std::string manifestPath;

    bool isProblematicTimestamp(int64_t mtime) {
        if (mtime < cache->recentProblematicTimestamp)
            return false;
        std::lock_guard<std::mutex> guard(cache->mutex);
        if (mtime < cache->recentProblematicTimestamp)
            return false;
        if (wantRefreshTimestamp) {
            wantRefreshTimestamp = false;
            int fd = -1;
            std::error_code ec = llvm::sys::fs::openFileForWrite(joinPath(cache->manifests, "timestamp"), fd, llvm::sys::fs::CD_CreateAlways);
            if (ec)
                return true;
            llvm::sys::fs::file_status status;
            ec = llvm::sys::fs::status(llvm::sys::fs::convertFDToNativeFile(fd), status);
            llvm::sys::Process::SafelyCloseFileDescriptor(fd);
            if (ec)
                return true;
            cache->recentProblematicTimestamp = modificationTimeNs(status);
        }
        return mtime >= cache->recentProblematicTimestamp;
    }

    void setStat(FileRecord &record, const PathStat &stat) {
        const uint64_t inode = record.inode;
        const int64_t mtime = record.mtime;
        record.size = stat.size;
        record.inode = stat.inode;
        record.mtime = stat.mtime;
        if (isProblematicTimestamp(stat.mtime)) {
            record.mtime = 0;
            record.inode = 0;
        }
        statsChanged |= record.inode != inode || record.mtime != mtime;
    }

    void hashFromMetadata(FileRecord &record) {
        Hasher hasher;
        std::string encoded;
        appendLe64(encoded, record.size);
        appendLe64(encoded, record.inode);
        appendLe64(encoded, static_cast<uint64_t>(record.mtime));
        hasher.update(encoded);
        record.digest = hasher.final();
    }

    bool populateAllInputHashes(std::string &error) {
        files = inputRecords;
        for (FileRecord &record : files) {
            std::string actual;
            if (!resolvePrefixedPath(*cache, record.prefix(), record.path, actual, error, "input"))
                return false;
            PathStat stat;
            bool exists = false;
            std::error_code ec;
            if (!statPath(actual, stat, exists, ec)) {
                error = "stat input file '" + actual + "': " + ec.message();
                return false;
            }
            if (!exists) {
                if (record.metadataOnly()) {
                    record.flags &= static_cast<uint8_t>(~FLAG_EXISTS);
                    record.size = 0;
                    record.inode = 0;
                    record.mtime = 0;
                    hashFromMetadata(record);
                    continue;
                }
                error = "stat input file '" + actual + "': no such file or directory";
                return false;
            }
            if (stat.isDirectory != record.isDirectory()) {
                error = "stat input file '" + actual + "': " +
                        (stat.isDirectory ? "is a directory" : "not a directory");
                return false;
            }
            if (!stat.isDirectory && !stat.isRegular) {
                error = "stat input file '" + actual + "': not a regular file";
                return false;
            }
            setStat(record, stat);
            if (record.metadataOnly()) {
                hashFromMetadata(record);
                continue;
            }
            if (!hashPath(actual, stat, record.digest, error))
                return false;
        }
        return true;
    }

    void closeManifest() {
        llvm::sys::fs::unlockFile(lock.fd);
        llvm::sys::Process::SafelyCloseFileDescriptor(lock.fd);
        lock.fd = -1;
        lock.exclusive = false;
    }

    bool openAndLock(bool wantSharedLock, std::string &writeError, std::string &error) {
        readOnly = false;
        std::error_code ec = llvm::sys::fs::openFileForReadWrite(manifestPath, lock.fd, llvm::sys::fs::CD_OpenAlways,
                                                                 llvm::sys::fs::OF_None);
        if (ec) {
            lock.fd = -1;
            writeError = "open manifest file '" + manifestPath + "' for writing: " + ec.message() + " (" +
                         cache->rootVariable + ")";
            if (!wantSharedLock || !isWriteRefusal(ec) ||
                llvm::sys::fs::openFileForRead(manifestPath, lock.fd, llvm::sys::fs::OF_None)) {
                lock.fd = -1;
                error = writeError;
                return false;
            }
            readOnly = true;
        }
        if (!readOnly) {
            ec = llvm::sys::fs::tryLockFile(lock.fd, std::chrono::milliseconds(0), llvm::sys::fs::LockKind::Exclusive);
            if (!ec) {
                lock.exclusive = true;
                return true;
            }
            if (ec != std::errc::no_lock_available) {
                error = "lock manifest file '" + manifestPath + "' exclusive: " + ec.message();
                return false;
            }
        }
        ec = llvm::sys::fs::lockFile(lock.fd, wantSharedLock ? llvm::sys::fs::LockKind::Shared
                                                             : llvm::sys::fs::LockKind::Exclusive);
        if (ec) {
            error = "lock manifest file '" + manifestPath + "' " + (wantSharedLock ? "shared: " : "exclusive: ") + ec.message();
            return false;
        }
        lock.exclusive = !wantSharedLock;
        return true;
    }

    // Returns false only for fatal errors; otherwise sets result to Hit or a miss reason.
    bool checkLocked(CheckResult &result, std::string &error) {
        files = inputRecords;
        outputRecords.clear();
        statsChanged = false;
        result = CheckResult::InvalidManifest;

        llvm::sys::fs::file_status manifestStatus;
        std::error_code ec = llvm::sys::fs::status(llvm::sys::fs::convertFDToNativeFile(lock.fd), manifestStatus);
        if (ec) {
            error = "stat manifest file '" + manifestPath + "': " + ec.message();
            return false;
        }
        recentlyUsed = !isOlderThan(manifestStatus, USE_INTERVAL);
        uint64_t manifestSize = manifestStatus.getSize();
        const uint64_t maxManifestSize = 256ull * 1024 * 1024;
        if (manifestSize == 0) {
            result = CheckResult::IncompleteManifest;
            return true;
        }
        if (manifestSize > maxManifestSize) {
            result = CheckResult::InvalidManifest;
            return true;
        }
        std::string content;
        if (!readWholeFile(lock.fd, content, error)) {
            error = "read manifest file '" + manifestPath + "': " + error;
            return false;
        }
        std::vector<FileRecord> diskRecords;
        if (!parseManifest(content, diskRecords, result))
            return true;

        if (diskRecords.size() < inputRecords.size()) {
            result = CheckResult::IncompleteManifest;
            return true;
        }

        size_t inputCount = inputRecords.size();
        for (size_t i = 0; i < inputCount; ++i) {
            const FileRecord &disk = diskRecords[i];
            const FileRecord &expected = inputRecords[i];
            if (disk.isOutput() || disk.flagsAndPath() != expected.flagsAndPath()) {
                result = CheckResult::InvalidManifest;
                return true;
            }
        }

        CheckResult inputMiss = CheckResult::Hit;
        for (size_t i = 0; i < inputCount; ++i) {
            const FileRecord &disk = diskRecords[i];
            FileRecord expected = inputRecords[i];
            std::string actual;
            if (!resolvePrefixedPath(*cache, expected.prefix(), expected.path, actual, error, "input"))
                return false;
            PathStat stat;
            bool exists = false;
            if (!statPath(actual, stat, exists, ec)) {
                error = "stat input file '" + actual + "': " + ec.message();
                return false;
            }
            if (!exists) {
                if (expected.metadataOnly())
                    continue;
                error = "stat input file '" + actual + "': no such file or directory";
                return false;
            }
            if (stat.isDirectory != expected.isDirectory()) {
                error = "stat input file '" + actual + "': " +
                        (stat.isDirectory ? "is a directory" : "not a directory");
                return false;
            }
            if (!stat.isDirectory && !stat.isRegular) {
                error = "stat input file '" + actual + "': not a regular file";
                return false;
            }
            bool changed = disk.size != stat.size || disk.inode != stat.inode || disk.mtime != stat.mtime ||
                           disk.mtime == 0 || disk.inode == 0;
            if (changed) {
                FileRecord updated = disk;
                setStat(updated, stat);
                if (disk.metadataOnly()) {
                    hashFromMetadata(updated);
                    if (updated.digest != disk.digest) {
                        inputMiss = CheckResult::MetadataChanged;
                        break;
                    }
                } else {
                    Digest digest;
                    if (!hashPath(actual, stat, digest, error))
                        return false;
                    if (digest != disk.digest) {
                        inputMiss = CheckResult::ContentsChanged;
                        break;
                    }
                    updated.digest = digest;
                }
                updated.path = expected.path;
                updated.flags = disk.flags;
                files[i] = updated;
            } else {
                FileRecord kept = disk;
                kept.path = expected.path;
                files[i] = kept;
            }
        }
        if (inputMiss != CheckResult::Hit) {
            result = inputMiss;
            return true;
        }

        for (size_t i = inputCount; i < diskRecords.size(); ++i) {
            const FileRecord &disk = diskRecords[i];
            if (disk.isOutput()) {
                if (disk.isDirectory() || disk.metadataOnly() || !isSafeRelativeName(disk.path)) {
                    result = CheckResult::InvalidManifest;
                    return true;
                }
                ManifestOutput output;
                output.name = disk.path;
                output.digest = disk.digest;
                output.size = disk.size;
                outputRecords.push_back(output);
                continue;
            }
            if (disk.path.empty() || disk.path.size() <= 1) {
                result = CheckResult::InvalidManifest;
                return true;
            }
            std::string actual;
            if (!resolvePrefixedPath(*cache, disk.prefix(), disk.path, actual, error, "discovered"))
                return false;
            PathStat stat;
            bool exists = false;
            if (!statPath(actual, stat, exists, ec)) {
                error = "stat discovered file '" + actual + "': " + ec.message();
                return false;
            }
            if (!exists) {
                result = CheckResult::PathDeleted;
                return true;
            }
            if (disk.metadataOnly()) {
                if (stat.isDirectory != disk.isDirectory()) {
                    result = CheckResult::DirectoryStatusChanged;
                    return true;
                }
                FileRecord updated = disk;
                bool changed = disk.size != stat.size || disk.inode != stat.inode || disk.mtime != stat.mtime ||
                               disk.mtime == 0 || disk.inode == 0;
                setStat(updated, stat);
                hashFromMetadata(updated);
                if (changed)
                    result = updated.digest != disk.digest ? CheckResult::MetadataChanged : CheckResult::MetadataChanged;
                if (changed)
                    return true;
                files.push_back(updated);
                continue;
            }
            if (stat.isDirectory != disk.isDirectory()) {
                result = CheckResult::DirectoryStatusChanged;
                return true;
            }
            if (!stat.isDirectory && !stat.isRegular) {
                result = CheckResult::DirectoryStatusChanged;
                return true;
            }
            bool changed = disk.size != stat.size || disk.inode != stat.inode || disk.mtime != stat.mtime ||
                           disk.mtime == 0 || disk.inode == 0;
            if (changed) {
                Digest digest;
                if (!hashPath(actual, stat, digest, error))
                    return false;
                if (digest != disk.digest) {
                    result = CheckResult::ContentsChanged;
                    return true;
                }
                FileRecord updated = disk;
                updated.digest = digest;
                setStat(updated, stat);
                files.push_back(updated);
            } else {
                files.push_back(disk);
            }
        }
        result = CheckResult::Hit;
        return true;
    }
};

Manifest::Manifest() : impl(new Impl()) {}

Manifest::~Manifest() {
    deinit();
    delete impl;
    impl = nullptr;
}

Manifest::Manifest(Manifest &&other) noexcept : impl(other.impl) {
    other.impl = nullptr;
}

Manifest &Manifest::operator=(Manifest &&other) noexcept {
    if (this != &other) {
        deinit();
        delete impl;
        impl = other.impl;
        other.impl = nullptr;
    }
    return *this;
}

void Manifest::deinit() {
    if (!impl)
        return;
    impl->lock.release();
    impl->files.clear();
    impl->inputRecords.clear();
    impl->outputRecords.clear();
    impl->state = Impl::State::Finalized;
}

bool Manifest::init(Cache &cache, std::string &error) {
    if (!impl)
        impl = new Impl();
    if (impl->cache) {
        error = "manifest already initialized";
        return false;
    }
    impl->cache = &cache;
    cache.prefixesFrozen = true;
    impl->hashState = Hasher();
    std::string versionTag = std::string(CACHE_VERSION_TAG_PREFIX) + std::to_string(CACHE_FORMAT_VERSION);
    impl->hashState.update(versionTag);
    impl->state = Impl::State::Input;
    return true;
}

void Manifest::addBytes(const std::string &bytes) {
    appendInputBytes(impl->hashState, bytes);
}

void Manifest::addUint(uint64_t value) {
    appendInputUint(impl->hashState, value);
}

void Manifest::addString(const std::string &value) {
    appendInputBytes(impl->hashState, value);
}

void Manifest::addStrings(const std::vector<std::string> &values) {
    appendInputUint(impl->hashState, values.size());
    for (const std::string &value : values)
        appendInputBytes(impl->hashState, value);
}

bool Manifest::addFile(const std::string &path, uint8_t prefix, bool metadataOnly, std::string &error) {
    if (impl->state != Impl::State::Input) {
        error = "add input file after cache check: '" + path + "'";
        return false;
    }
    std::string absolute = path;
    std::string absoluteError;
    if (!makeAbsolute(absolute, absoluteError)) {
        error = "resolve input path '" + path + "': " + absoluteError;
        return false;
    }
    absolute = slashPath(absolute);
    std::string stored;
    if (!encodePrefixedPath(*impl->cache, prefix, absolute, stored, error, "input file"))
        return false;
    for (FileRecord &existing : impl->inputRecords) {
        if (existing.path == stored && existing.prefix() == prefix) {
            if (!metadataOnly)
                existing.flags &= static_cast<uint8_t>(~FLAG_METADATA_ONLY);
            return true;
        }
    }
    FileRecord record;
    record.path = stored;
    record.flags = FLAG_EXISTS | static_cast<uint8_t>(prefix << FLAG_PREFIX_SHIFT);
    if (metadataOnly)
        record.flags |= FLAG_METADATA_ONLY;
    PathStat stat;
    bool exists = false;
    std::error_code ec;
    if (!statPath(absolute, stat, exists, ec)) {
        error = "stat input file '" + absolute + "': " + ec.message();
        return false;
    }
    if (exists && stat.isDirectory)
        record.flags |= FLAG_IS_DIRECTORY;
    impl->inputRecords.push_back(record);
    return true;
}

bool Manifest::check(bool wantSharedLock, std::string &error) {
    if (impl->state != Impl::State::Input) {
        error = "manifest check called twice";
        return false;
    }
    Cache *cache = impl->cache;
    if (!cache) {
        error = "manifest is not initialized";
        return false;
    }

    Hasher inputHasher = impl->hashState;
    for (const FileRecord &record : impl->inputRecords) {
        std::string flagsAndPath = record.flagsAndPath();
        inputHasher.update(flagsAndPath);
    }
    impl->inputDigest = inputHasher.final();
    impl->haveInputDigest = true;
    impl->manifestPath = joinPath(cache->manifests, impl->inputDigest.hex());

    // POSIX fcntl record locks are owned by the process, not a descriptor, so
    // two requests for one key in this process must not overlap or closing a
    // descriptor would drop the other's lock. Serialise them per manifest path.
    std::mutex *processMutex = &processMutexFor(impl->manifestPath);
    processMutex->lock();

    impl->lock.processMutex = processMutex;
    std::string writeError;
    for (;;) {
        if (!impl->openAndLock(wantSharedLock, writeError, error)) {
            impl->lock.release();
            return false;
        }
        if (impl->readOnly || isSameFile(impl->lock.fd, impl->manifestPath))
            break;
        impl->closeManifest();
    }
    const int fd = impl->lock.fd;
    std::error_code ec;

    impl->wantRefreshTimestamp = true;
    for (;;) {
        CheckResult result = CheckResult::InvalidManifest;
        if (!impl->checkLocked(result, error)) {
            impl->lock.release();
            return false;
        }
        if (result == CheckResult::Hit) {
            impl->lastResult = result;
            impl->state = Impl::State::Hit;
            if (impl->statsChanged && impl->lock.exclusive && !writeManifest(error))
                llvm::errs() << "warning: " << error << "\n";
            if (wantSharedLock) {
                if (!downgradeToShared(error))
                    return false;
            }
            return true;
        }
        if (impl->lock.exclusive) {
            if (!impl->populateAllInputHashes(error)) {
                impl->lock.release();
                return false;
            }
            impl->lastResult = result;
            impl->state = Impl::State::Miss;
            return true;
        }
        if (impl->readOnly) {
            error = writeError;
            impl->lock.release();
            return false;
        }
        std::error_code unlockError = llvm::sys::fs::unlockFile(fd);
        if (unlockError) {
            error = "unlock manifest file '" + impl->manifestPath + "': " + unlockError.message();
            impl->lock.release();
            return false;
        }
        ec = llvm::sys::fs::lockFile(fd, llvm::sys::fs::LockKind::Exclusive);
        if (ec) {
            error = "lock manifest file '" + impl->manifestPath + "' exclusive: " + ec.message();
            impl->lock.release();
            return false;
        }
        impl->lock.exclusive = true;
    }
}

Manifest::CheckResult Manifest::lastResult() const {
    return impl ? impl->lastResult : CheckResult::InvalidManifest;
}

bool Manifest::hitDigest(Digest &digest, std::string &error) {
    if (impl->state != Impl::State::Hit) {
        error = "manifest hit digest requested without a hit";
        return false;
    }
    digest = outputDigest(impl->inputDigest, impl->files);
    impl->state = Impl::State::HitDigested;
    return true;
}

bool Manifest::addFilePost(const std::string &path, uint8_t prefix, bool metadataOnly, std::string &error) {
    if (impl->state != Impl::State::Miss) {
        error = "add discovered file outside cache miss: '" + path + "'";
        return false;
    }
    std::string absolute = path;
    std::string absoluteError;
    if (!makeAbsolute(absolute, absoluteError)) {
        error = "resolve discovered path '" + path + "': " + absoluteError;
        return false;
    }
    absolute = slashPath(absolute);
    std::string stored;
    if (!encodePrefixedPath(*impl->cache, prefix, absolute, stored, error, "discovered file"))
        return false;
    for (FileRecord &existing : impl->files) {
        if (existing.path == stored && existing.prefix() == prefix) {
            if (!metadataOnly)
                existing.flags &= static_cast<uint8_t>(~FLAG_METADATA_ONLY);
            return true;
        }
    }
    FileRecord record;
    record.path = stored;
    record.flags = FLAG_EXISTS | static_cast<uint8_t>(prefix << FLAG_PREFIX_SHIFT);
    if (metadataOnly)
        record.flags |= FLAG_METADATA_ONLY;
    PathStat stat;
    bool exists = false;
    std::error_code ec;
    if (!statPath(absolute, stat, exists, ec)) {
        error = "stat discovered file '" + absolute + "': " + ec.message();
        return false;
    }
    if (!exists) {
        if (!metadataOnly) {
            error = "stat discovered file '" + absolute + "': no such file or directory";
            return false;
        }
        record.flags &= static_cast<uint8_t>(~FLAG_EXISTS);
        record.size = 0;
        record.inode = 0;
        record.mtime = 0;
        impl->hashFromMetadata(record);
        impl->files.push_back(record);
        return true;
    }
    if (stat.isDirectory)
        record.flags |= FLAG_IS_DIRECTORY;
    else if (!stat.isRegular) {
        error = "stat discovered file '" + absolute + "': not a regular file";
        return false;
    }
    impl->setStat(record, stat);
    if (metadataOnly) {
        impl->hashFromMetadata(record);
    } else if (!hashPath(absolute, stat, record.digest, error)) {
        return false;
    }
    impl->files.push_back(record);
    return true;
}

bool Manifest::addDepFilePost(const std::string &path, std::string &error) {
    if (impl->state != Impl::State::Miss) {
        error = "add depfile outside cache miss: '" + path + "'";
        return false;
    }
    std::string contents;
    if (!readWholePath(path, contents, error))
        return false;
    DepTokenizer tokenizer(contents);
    while (true) {
        DepToken token = tokenizer.next();
        if (token.kind == DepToken::Kind::Error) {
            if (token.errorName && std::strlen(token.errorName) != 0) {
                error = "parse depfile '" + path + "': " + token.errorName + " at position " + std::to_string(token.index);
                return false;
            }
            return true;
        }
        if (token.kind == DepToken::Kind::Prereq || token.kind == DepToken::Kind::PrereqMustResolve) {
            std::string prereq = token.kind == DepToken::Kind::Prereq ? token.bytes : DepTokenizer::resolvePrereq(token.bytes);
            std::string absolute = prereq;
            std::string absoluteError;
            if (!makeAbsolute(absolute, absoluteError)) {
                error = "depfile '" + path + "': resolve prerequisite '" + prereq + "': " + absoluteError;
                return false;
            }
            absolute = slashPath(absolute);
            uint8_t prefix = 0;
            size_t longest = 0;
            for (uint8_t index = 1; index <= 7; ++index) {
                const std::string &root = impl->cache->prefixRoots[index];
                if (root.empty() || !pathBelowRoot(absolute, root))
                    continue;
                if (root.size() > longest) {
                    longest = root.size();
                    prefix = index;
                }
            }
            if (!addFilePost(absolute, prefix, false, error)) {
                error = "depfile '" + path + "': " + error;
                return false;
            }
        }
    }
}

bool Manifest::missDigest(Digest &digest, std::string &error) {
    if (impl->state != Impl::State::Miss) {
        error = "manifest miss digest requested without a miss";
        return false;
    }
    digest = outputDigest(impl->inputDigest, impl->files);
    impl->state = Impl::State::MissDigested;
    return true;
}

bool Manifest::convertHitToMiss(const Digest &digest, std::string &error) {
    (void)digest;
    if (impl->state != Impl::State::Hit && impl->state != Impl::State::HitDigested) {
        error = "manifest is not a hit";
        return false;
    }
    if (!impl->lock.exclusive) {
        error = "manifest hit is not locked exclusively";
        return false;
    }
    impl->outputRecords.clear();
    impl->state = Impl::State::Miss;
    return true;
}

bool Manifest::setOutputs(const std::vector<ManifestOutput> &outputs, std::string &error) {
    if (impl->state != Impl::State::MissDigested) {
        error = "set outputs before finalizing a miss";
        return false;
    }
    impl->outputRecords = outputs;
    return true;
}

const std::vector<ManifestOutput> &Manifest::outputs() const {
    return impl->outputRecords;
}

const std::string &Manifest::manifestPath() const {
    return impl->manifestPath;
}

bool Manifest::writeManifest(std::string &error) {
    if (!impl->lock.valid()) {
        error = "write manifest '" + impl->manifestPath + "': no lock";
        return false;
    }
    std::string payload;
    for (const FileRecord &record : impl->files)
        encodeRecord(payload, record);
    for (const ManifestOutput &output : impl->outputRecords) {
        FileRecord record;
        record.size = output.size;
        record.digest = output.digest;
        record.flags = FLAG_EXISTS | FLAG_IS_OUTPUT;
        record.path = output.name;
        encodeRecord(payload, record);
    }
    payload.push_back('\0');

    Digest checksum = cacheHashBytes(payload);
    std::string content;
    content.reserve(24 + payload.size());
    content.append(CACHE_MAGIC, 8);
    content.append(reinterpret_cast<const char *>(checksum.bytes), 16);
    content.append(payload);

    std::error_code ec = llvm::sys::fs::resize_file(impl->lock.fd, content.size());
    if (ec) {
        error = "resize manifest file '" + impl->manifestPath + "': " + ec.message();
        return false;
    }
    {
        llvm::raw_fd_ostream stream(impl->lock.fd, false);
        stream.SetUnbuffered();
        stream.pwrite(content.data(), content.size(), 0);
        stream.flush();
        std::error_code writeError = stream.error();
        if (writeError) {
            stream.clear_error();
            error = "write manifest file '" + impl->manifestPath + "': " + writeError.message();
            return false;
        }
    }
    return true;
}

bool Manifest::downgradeToShared(std::string &error) {
    if (!impl->lock.valid() || !impl->lock.exclusive)
        return true;
    std::error_code ec = llvm::sys::fs::lockFile(impl->lock.fd, llvm::sys::fs::LockKind::Shared);
    if (ec) {
        error = "downgrade manifest lock '" + impl->manifestPath + "' to shared: " + ec.message();
        return false;
    }
    impl->lock.exclusive = false;
    return true;
}

bool Manifest::finalize(std::string &error) {
    if (impl->state != Impl::State::MissDigested) {
        error = "manifest finalize without a completed miss";
        return false;
    }
    bool wrote = writeManifest(error);
    if (wrote)
        impl->state = Impl::State::Finalized;
    std::string lockError;
    if (downgradeToShared(lockError)) {
        // Downgrade succeeded; keep a write error if any.
        return wrote;
    }
    if (wrote)
        error = lockError;
    return false;
}

void Manifest::markUsed(const std::string &directory) {
    if (impl->readOnly || impl->recentlyUsed)
        return;
    setModificationTimeToNow(directory);
    setModificationTimeToNow(impl->manifestPath);
}

CacheLock Manifest::takeLock() {
    CacheLock result = std::move(impl->lock);
    impl->lock = CacheLock();
    return result;
}

bool Cache::getOrBuild(const std::vector<CacheInput> &inputs, const CacheBuilder &builder, CacheEntry &entry, std::string &error) {
    auto started = std::chrono::steady_clock::now();
#ifdef TONIC_CACHE_TEST_BUILD
    if (builderDepth > 0) {
        error = "cache builder re-entered the cache";
        return false;
    }
#endif
    const bool trace = [] {
        const char *value = std::getenv("TONIC_CACHE_TRACE");
        return value && std::strcmp(value, "1") == 0;
    }();

    bool requireExclusive = false;
    for (;;) {
        Manifest manifest;
        if (!manifest.init(*this, error))
            return false;
        for (const CacheInput &input : inputs) {
            switch (input.kind) {
            case CacheInput::Kind::FixedBytes:
                manifest.addBytes(input.bytes);
                break;
            case CacheInput::Kind::String:
                manifest.addString(input.bytes);
                break;
            case CacheInput::Kind::Strings:
                manifest.addStrings(input.strings);
                break;
            case CacheInput::Kind::File:
                if (!manifest.addFile(input.path, input.prefix, input.metadataOnly, error))
                    return false;
                break;
            }
        }
        if (!manifest.check(!requireExclusive, error))
            return false;

        bool buildFromHit = false;
        Digest digest;
        if (manifest.lastResult() == Manifest::CheckResult::Hit) {
            if (!manifest.hitDigest(digest, error))
                return false;
            std::string directory = joinPath(outputs, digest.hex());
            bool valid = true;
            for (const ManifestOutput &output : manifest.outputs()) {
                if (!verifyOutputFile(joinPath(directory, output.name), output)) {
                    valid = false;
                    break;
                }
            }
            if (valid) {
                if (!manifest.downgradeToShared(error))
                    return false;
                manifest.markUsed(directory);
                entry.directory = directory;
                entry.digest = digest;
                entry.lock = manifest.takeLock();
                if (trace) {
                    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
                    std::fprintf(stderr, "%s hit %s %.6f\n", digest.hex().c_str(), entry.directory.c_str(), seconds);
                }
                return true;
            }
            if (!requireExclusive) {
                manifest.deinit();
                requireExclusive = true;
                continue;
            }
            if (!manifest.convertHitToMiss(digest, error))
                return false;
            buildFromHit = true;
        }
        (void)buildFromHit;

        std::string workDirectorySmall;
        {
            llvm::SmallString<256> uniquePath;
            std::error_code ec = llvm::sys::fs::createUniqueDirectory(joinPath(temporary, "tmp"), uniquePath);
            if (ec) {
                error = "create temporary directory under '" + temporary + "': " + ec.message();
                return false;
            }
            workDirectorySmall.assign(uniquePath.begin(), uniquePath.end());
        }
        const std::string workDirectory = workDirectorySmall;

        CacheBuildResult buildResult;
        std::string builderError;
        ++builderDepth;
        bool built = builder(workDirectory, buildResult, builderError);
        --builderDepth;
        if (!built) {
            llvm::sys::fs::remove_directories(workDirectory, true);
            error = builderError.empty() ? "cache builder failed" : builderError;
            return false;
        }

        for (const std::string &depfile : buildResult.depfiles) {
            if (!isSafeRelativeName(depfile)) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "invalid depfile name from cache builder: '" + depfile + "'";
                return false;
            }
            std::string depfilePath = joinPath(workDirectory, depfile);
            if (!manifest.addDepFilePost(depfilePath, error)) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                return false;
            }
        }

        if (!manifest.missDigest(digest, error)) {
            llvm::sys::fs::remove_directories(workDirectory, true);
            return false;
        }

        std::vector<ManifestOutput> outputRecords;
        for (const std::string &name : buildResult.outputs) {
            if (!isSafeRelativeName(name)) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "invalid output name from cache builder: '" + name + "'";
                return false;
            }
            for (const ManifestOutput &existing : outputRecords) {
                if (existing.name == name) {
                    llvm::sys::fs::remove_directories(workDirectory, true);
                    error = "duplicate output name from cache builder: '" + name + "'";
                    return false;
                }
            }
            std::string outputPath = joinPath(workDirectory, name);
            PathStat stat;
            bool exists = false;
            std::error_code ec;
            if (!statPath(outputPath, stat, exists, ec)) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "stat output file '" + outputPath + "': " + ec.message();
                return false;
            }
            if (!exists || !stat.isRegular) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "stat output file '" + outputPath + "': not a regular file";
                return false;
            }
            ManifestOutput output;
            output.name = name;
            output.size = stat.size;
            if (!hashFileContents(outputPath, output.digest, error)) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "read output file '" + outputPath + "': " + error;
                return false;
            }
            outputRecords.push_back(output);
        }

        std::string destination = joinPath(outputs, digest.hex());
        const bool current = !outputRecords.empty() && llvm::all_of(outputRecords, [&](const ManifestOutput &output) {
            return verifyOutputFile(joinPath(destination, output.name), output);
        });
        if (current) {
            llvm::sys::fs::remove_directories(workDirectory, true);
            setModificationTimeToNow(destination);
        } else {
            PathStat stale;
            bool exists = false;
            std::error_code ec;
            if (!statPath(destination, stale, exists, ec)) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "stat output directory '" + destination + "': " + ec.message();
                return false;
            }
            if (exists) {
                std::error_code removeError = stale.isDirectory
                    ? llvm::sys::fs::remove_directories(destination, false)
                    : llvm::sys::fs::remove(destination, false);
                if (removeError) {
                    llvm::sys::fs::remove_directories(workDirectory, true);
                    error = "remove stale output path '" + destination + "': " + removeError.message();
                    return false;
                }
            }
            ec = llvm::sys::fs::rename(workDirectory, destination);
            if (ec) {
                llvm::sys::fs::remove_directories(workDirectory, true);
                error = "rename output directory '" + workDirectory + "' to '" + destination + "': " + ec.message();
                return false;
            }
        }
        if (!manifest.setOutputs(outputRecords, error))
            return false;
        std::string finalizeError;
        if (!manifest.finalize(finalizeError)) {
            llvm::errs() << "warning: " << finalizeError << "\n";
        }
        entry.directory = destination;
        entry.digest = digest;
        entry.lock = manifest.takeLock();
        if (trace) {
            double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            std::fprintf(stderr, "%s build %s %.6f\n", digest.hex().c_str(), entry.directory.c_str(), seconds);
        }
        return true;
    }
}
