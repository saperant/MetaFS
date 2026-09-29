#pragma once

#include "core/ports/storage/Storage.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace metafs::storage {

// Minimal S3 Storage adapter (path-style, AWS SigV4). Credentials come from
// the environment (AWS_ACCESS_KEY_ID / AWS_SECRET_ACCESS_KEY /
// AWS_SESSION_TOKEN) or explicit configuration — never stored in metadata
// (security plan §1). Requires OpenSSL.
class S3Storage : public Storage {
public:
    struct Config {
        std::string endpoint;     // e.g. s3.amazonaws.com
        std::string region = "us-east-1";
        std::string bucket;
        std::string accessKey;
        std::string secretKey;
        bool useTls = true;
    };

    explicit S3Storage(Config config);
    ~S3Storage() override = default;

    std::string put(const std::string& vol, const uint8_t* data,
                    int64_t size) override;
    std::unique_ptr<IInputStream> open(const std::string& vol,
                                       const std::string& hash) override;
    bool exists(const std::string& vol, const std::string& hash) override;
    bool remove(const std::string& vol, const std::string& hash) override;
    std::vector<std::string> list(const std::string& vol) override;

    static std::string canonicalKey(const std::string& vol,
                                     const std::string& hash);

private:
    int http(const std::string& method, const std::string& key,
             const uint8_t* body, int64_t bodyLen, std::vector<uint8_t>& out,
             std::string& etagOut);
    std::string sign(const std::string& method, const std::string& key,
                     const std::string& payloadHash,
                     const std::string& amzDate) const;

    Config cfg_;
};

} // namespace metafs::storage
