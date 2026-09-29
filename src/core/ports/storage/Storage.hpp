#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace metafs::storage {

// Abstract read stream over stored content.
class IInputStream {
public:
    virtual ~IInputStream() = default;
    virtual int64_t read(uint8_t* buf, int64_t len) = 0;  // 0 = EOF, <0 error
    virtual int64_t size() const = 0;
};

// Storage API port (Clean Architecture): content-object persistence.
// Content is addressed by its SHA-256 hex hash (the item's `hash`/`uid` for
// plain files). Implementations: local filesystem (sharded dirs), S3.
class Storage {
public:
    virtual ~Storage() = default;

    // Store content; returns its SHA-256 hex hash (the content address).
    // If the object already exists, it is not written again (dedup).
    virtual std::string put(const std::string& vol, const uint8_t* data,
                            int64_t size) = 0;

    virtual std::unique_ptr<IInputStream> open(const std::string& vol,
                                               const std::string& hash) = 0;

    virtual bool exists(const std::string& vol, const std::string& hash) = 0;
    virtual bool remove(const std::string& vol, const std::string& hash) = 0;
    // All stored content objects of a volume (hex hashes). Used by the
    // fsck orphan pass. Throws when the backend cannot enumerate.
    virtual std::vector<std::string> list(const std::string& vol) = 0;

    // Convenience: read the whole object.
    virtual std::vector<uint8_t> readAll(const std::string& vol,
                                         const std::string& hash);

    // Convenience: stream object content to a sink; returns bytes written.
    virtual int64_t copyTo(const std::string& vol, const std::string& hash,
                           const std::function<void(const uint8_t*, int64_t)>& sink);
};

} // namespace metafs::storage
