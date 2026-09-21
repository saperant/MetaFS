#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace metafs::crypto {

// Crypto primitive port (Clean Architecture). Implementation: OpenSSL.
class CryptoProvider {
public:
    virtual ~CryptoProvider() = default;

    virtual std::string sha256Hex(const uint8_t* data, size_t len) = 0;
    virtual std::string hmacSha256Hex(const std::string& key,
                                      const uint8_t* data, size_t len) = 0;
    virtual std::vector<uint8_t> pbkdf2(const std::string& secret,
                                       const std::string& salt,
                                       int64_t iterations, int64_t keyLen) = 0;
    virtual std::vector<uint8_t> randomBytes(size_t n) = 0;
    virtual std::string randomHex(size_t n) = 0;
    virtual std::string base64Encode(const std::string& data) = 0;
    virtual bool base64Decode(const std::string& in, std::string& out) = 0;
    virtual bool constantTimeEquals(const std::string& a,
                                    const std::string& b) = 0;
};

} // namespace metafs::crypto
