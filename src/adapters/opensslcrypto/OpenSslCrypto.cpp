#include "adapters/opensslcrypto/OpenSslCrypto.hpp"

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <cstring>
#include <stdexcept>

namespace metafs::crypto {

namespace {

std::string toHex(const uint8_t* data, size_t len) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 0x0F];
    }
    return out;
}

} // namespace

std::string OpenSslCrypto::sha256Hex(const uint8_t* data, size_t len) {
    uint8_t md[EVP_MAX_MD_SIZE];
    unsigned int mdLen = 0;
    if (!EVP_Digest(data, len, md, &mdLen, EVP_sha256(), nullptr))
        throw std::runtime_error("EVP_Digest failed");
    return toHex(md, mdLen);
}

std::string OpenSslCrypto::hmacSha256Hex(const std::string& key,
                                        const uint8_t* data, size_t len) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int mdLen = 0;
    if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), data,
              len, md, &mdLen))
        throw std::runtime_error("HMAC failed");
    return toHex(md, mdLen);
}

std::vector<uint8_t> OpenSslCrypto::pbkdf2(const std::string& secret,
                                           const std::string& salt,
                                           int64_t iterations, int64_t keyLen) {
    std::vector<uint8_t> out(static_cast<size_t>(keyLen));
    if (!PKCS5_PBKDF2_HMAC(secret.data(), static_cast<int>(secret.size()),
                           reinterpret_cast<const unsigned char*>(salt.data()),
                           static_cast<int>(salt.size()),
                           static_cast<int>(iterations), EVP_sha256(),
                           static_cast<int>(keyLen), out.data()))
        throw std::runtime_error("PBKDF2 failed");
    return out;
}

std::vector<uint8_t> OpenSslCrypto::randomBytes(size_t n) {
    std::vector<uint8_t> out(n);
    if (n > 0 && RAND_bytes(out.data(), static_cast<int>(n)) != 1)
        throw std::runtime_error("RAND_bytes failed");
    return out;
}

std::string OpenSslCrypto::randomHex(size_t n) {
    auto bytes = randomBytes(n);
    return toHex(bytes.data(), bytes.size());
}

std::string OpenSslCrypto::base64Encode(const std::string& data) {
    auto* b64 = BIO_new(BIO_f_base64());
    BIO_set_flags(b64, BIO_FLAGS_BASE64_NO_NL);
    auto* mem = BIO_new(BIO_s_mem());
    b64 = BIO_push(b64, mem);
    BIO_write(b64, data.data(), static_cast<int>(data.size()));
    (void)BIO_flush(b64);
    char* ptr = nullptr;
    long len = BIO_get_mem_data(mem, &ptr);
    std::string out(ptr, ptr + len);
    BIO_free_all(b64);
    return out;
}

bool OpenSslCrypto::base64Decode(const std::string& in, std::string& out) {
    auto* b64 = BIO_new(BIO_f_base64());
    BIO_set_flags(b64, BIO_FLAGS_BASE64_NO_NL);
    auto* mem = BIO_new_mem_buf(in.data(), static_cast<int>(in.size()));
    b64 = BIO_push(b64, mem);
    std::vector<char> buf(in.size() + 3);
    int n = BIO_read(b64, buf.data(), static_cast<int>(buf.size()));
    BIO_free_all(b64);
    if (n < 0) return false;
    out.assign(buf.data(), buf.data() + n);
    return true;
}

bool OpenSslCrypto::constantTimeEquals(const std::string& a,
                                       const std::string& b) {
    if (a.size() != b.size()) return false;
    volatile unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(
            static_cast<unsigned char>(a[i]) ^
            static_cast<unsigned char>(b[i]));
    return diff == 0;
}

} // namespace metafs::crypto
