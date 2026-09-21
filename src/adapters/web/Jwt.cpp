#include "adapters/web/Jwt.hpp"

#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "core/entities/Errors.hpp"

#include <chrono>
#include <ctime>

namespace metafs {

namespace {

std::string b64url(const std::string& data) {
    static crypto::OpenSslCrypto c;
    std::string b64 = c.base64Encode(data);
    // url-safe, no padding
    std::string out;
    for (char ch : b64) {
        if (ch == '+')
            out += '-';
        else if (ch == '/')
            out += '_';
        else if (ch == '=')
            continue;
        else
            out += ch;
    }
    return out;
}

bool b64urlDecode(const std::string& in, std::string& out) {
    static crypto::OpenSslCrypto c;
    std::string b64;
    for (char ch : in) {
        if (ch == '-')
            b64 += '+';
        else if (ch == '_')
            b64 += '/';
        else
            b64 += ch;
    }
    while (b64.size() % 4 != 0) b64 += '=';
    return c.base64Decode(b64, out);
}

int64_t nowSec() { return std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count(); }

} // namespace

Jwt::Jwt(std::string secret) : secret_(std::move(secret)) {
    if (secret_.empty()) {
        static crypto::OpenSslCrypto c;
        secret_ = c.randomHex(32);
    }
}

std::string Jwt::issue(const std::string& subject, int64_t ttlSeconds) const {
    Json header = Json::makeObject();
    header.set("alg", "HS256");
    header.set("typ", "JWT");
    Json claims = Json::makeObject();
    claims.set("sub", subject);
    int64_t now = nowSec();
    claims.set("iat", static_cast<double>(now));
    claims.set("exp", static_cast<double>(now + ttlSeconds));
    std::string signingInput =
        b64url(header.dump()) + "." + b64url(claims.dump());
    static crypto::OpenSslCrypto c;
    std::string sig = c.hmacSha256Hex(
        secret_, reinterpret_cast<const uint8_t*>(signingInput.data()),
        signingInput.size());
    std::string sigBytes;
    for (size_t i = 0; i + 1 < sig.size(); i += 2) {
        unsigned char byte = static_cast<unsigned char>(
            std::stoul(sig.substr(i, 2), nullptr, 16));
        sigBytes += static_cast<char>(byte);
    }
    return signingInput + "." + b64url(sigBytes);
}

bool Jwt::verify(const std::string& token, Json& claimsOut) const {
    auto dot1 = token.find('.');
    auto dot2 = token.find('.', dot1 + 1);
    if (dot1 == std::string::npos || dot2 == std::string::npos) return false;
    std::string headerB64 = token.substr(0, dot1);
    std::string claimsB64 = token.substr(dot1 + 1, dot2 - dot1 - 1);
    std::string sigB64 = token.substr(dot2 + 1);

    std::string headerRaw;
    if (!b64urlDecode(headerB64, headerRaw)) return false;
    Json header;
    if (!Json::parse(headerRaw, header)) return false;
    // security plan: HS256 only, never accept alg:none or other algorithms
    if (header.get("alg").asString("") != "HS256") return false;

    std::string sigBytes;
    if (!b64urlDecode(sigB64, sigBytes)) return false;
    std::string signingInput = token.substr(0, dot2);
    static crypto::OpenSslCrypto c;
    std::string expected = c.hmacSha256Hex(
        secret_, reinterpret_cast<const uint8_t*>(signingInput.data()),
        signingInput.size());
    std::string expectedBytes;
    for (size_t i = 0; i + 1 < expected.size(); i += 2) {
        unsigned char byte = static_cast<unsigned char>(
            std::stoul(expected.substr(i, 2), nullptr, 16));
        expectedBytes += static_cast<char>(byte);
    }
    if (!c.constantTimeEquals(sigBytes, expectedBytes)) return false;

    std::string claimsRaw;
    if (!b64urlDecode(claimsB64, claimsRaw)) return false;
    if (!Json::parse(claimsRaw, claimsOut)) return false;
    int64_t exp = claimsOut.get("exp").asInt(0);
    if (exp < nowSec()) return false;
    return true;
}

} // namespace metafs
