#pragma once

#include "core/ports/crypto/CryptoProvider.hpp"

namespace metafs::crypto {

// OpenSSL adapter for the CryptoProvider port.
class OpenSslCrypto : public CryptoProvider {
public:
    OpenSslCrypto() = default;

    std::string sha256Hex(const uint8_t* data, size_t len) override;
    std::string hmacSha256Hex(const std::string& key, const uint8_t* data,
                              size_t len) override;
    std::vector<uint8_t> pbkdf2(const std::string& secret,
                               const std::string& salt, int64_t iterations,
                               int64_t keyLen) override;
    std::vector<uint8_t> randomBytes(size_t n) override;
    std::string randomHex(size_t n) override;
    std::string base64Encode(const std::string& data) override;
    bool base64Decode(const std::string& in, std::string& out) override;
    bool constantTimeEquals(const std::string& a, const std::string& b) override;
};

} // namespace metafs::crypto
