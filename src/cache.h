#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct Digest {
    uint8_t bytes[16] = {};

    std::string hex() const;
    bool operator==(const Digest &other) const;
    bool operator!=(const Digest &other) const;
};

struct CacheLock {
    int fd = -1;
    bool exclusive = false;
    void *processMutex = nullptr;

    CacheLock() = default;
    ~CacheLock();
    CacheLock(CacheLock &&other) noexcept;
    CacheLock &operator=(CacheLock &&other) noexcept;
    CacheLock(const CacheLock &) = delete;
    CacheLock &operator=(const CacheLock &) = delete;

    void release();
    bool valid() const;
};

struct CacheInput {
    enum class Kind : uint8_t { FixedBytes, String, Strings, File };

    Kind kind = Kind::FixedBytes;
    std::string bytes;
    std::vector<std::string> strings;
    std::string path;
    uint8_t prefix = 0;
    bool metadataOnly = false;

    static CacheInput fixedBytes(std::string data);
    static CacheInput string(std::string text);
    static CacheInput stringsList(std::vector<std::string> values);
    static CacheInput file(std::string path, uint8_t prefix = 0, bool metadataOnly = false);
};

struct CacheBuildResult {
    std::vector<std::string> outputs;
    std::vector<std::string> depfiles;
};

// The builder receives a fresh work directory, must write only inside it, and
// must never call back into the cache (in particular getOrBuild or Manifest on
// any Cache). Returning true promises every named output exists inside the work
// directory. The test build asserts that the builder never re-enters the cache.
using CacheBuilder = std::function<bool(const std::string &workDirectory, CacheBuildResult &result, std::string &error)>;

struct CacheEntry {
    std::string directory;
    Digest digest;
    CacheLock lock;

    CacheEntry() = default;
    CacheEntry(CacheEntry &&) noexcept = default;
    CacheEntry &operator=(CacheEntry &&) noexcept = default;
    CacheEntry(const CacheEntry &) = delete;
    CacheEntry &operator=(const CacheEntry &) = delete;

    bool valid() const;
    std::string path(const std::string &name) const;
};

struct Cache {
    std::string root;
    std::string rootVariable;
    std::string manifests;
    std::string outputs;
    std::string temporary;
    int64_t recentProblematicTimestamp = 0;
    std::mutex mutex;
    std::string prefixRoots[8];
    bool prefixesFrozen = false;

    Cache();
    ~Cache();
    Cache(const Cache &) = delete;
    Cache &operator=(const Cache &) = delete;

    bool open(const std::string &root, std::string &error);
    bool addPrefix(uint8_t index, const std::string &absoluteDirectory, std::string &error);
    bool addPrefix(uint8_t index, const std::string &absoluteDirectory);
    bool getOrBuild(const std::vector<CacheInput> &inputs, const CacheBuilder &builder, CacheEntry &entry, std::string &error);
};

struct ManifestOutput {
    std::string name;
    Digest digest;
    uint64_t size = 0;
};

class Manifest {
public:
    enum class CheckResult {
        Hit,
        IncompleteManifest,
        InvalidManifest,
        PathCreated,
        PathDeleted,
        DirectoryStatusChanged,
        MetadataChanged,
        ContentsChanged,
    };

    Manifest();
    ~Manifest();
    Manifest(Manifest &&other) noexcept;
    Manifest &operator=(Manifest &&other) noexcept;
    Manifest(const Manifest &) = delete;
    Manifest &operator=(const Manifest &) = delete;

    bool init(Cache &cache, std::string &error);
    void deinit();

    void addBytes(const std::string &bytes);
    void addUint(uint64_t value);
    void addString(const std::string &value);
    void addStrings(const std::vector<std::string> &values);
    bool addFile(const std::string &path, uint8_t prefix, bool metadataOnly, std::string &error);

    bool check(bool wantSharedLock, std::string &error);
    CheckResult lastResult() const;

    bool hitDigest(Digest &digest, std::string &error);
    bool addFilePost(const std::string &path, uint8_t prefix, bool metadataOnly, std::string &error);
    bool addDepFilePost(const std::string &path, std::string &error);
    bool missDigest(Digest &digest, std::string &error);
    bool convertHitToMiss(const Digest &digest, std::string &error);
    bool setOutputs(const std::vector<ManifestOutput> &outputs, std::string &error);

    bool writeManifest(std::string &error);
    bool finalize(std::string &error);
    bool downgradeToShared(std::string &error);
    void markUsed(const std::string &directory);
    CacheLock takeLock();
    const std::vector<ManifestOutput> &outputs() const;
    const std::string &manifestPath() const;

private:
    struct Impl;
    Impl *impl = nullptr;
};

// Resolves TONIC_GLOBAL_CACHE_DIR, else LOCALAPPDATA/tonic on Windows, else
// $XDG_CACHE_HOME/tonic, else $HOME/.cache/tonic. Relative overrides become
// absolute against the current directory when read.
bool resolveGlobalCacheRoot(std::string &root, std::string &variable, std::string &error);

// SipHash128(1, 3) with Zig's fixed cache key over a byte string without a
// length prefix, matching Zig's hashFile and oneShot.
Digest cacheHashBytes(const std::string &bytes);
