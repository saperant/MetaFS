#pragma once

#include "core/entities/Json.hpp"

#include <string>

namespace metafs {

// Minimal JWT (HS256) implementation per docs/plans/security.md: `sub`,
// `iat`, `exp` claims; only HS256 accepted (no alg:none); constant-time
// signature comparison.
class Jwt {
public:
    explicit Jwt(std::string secret);

    std::string issue(const std::string& subject, int64_t ttlSeconds) const;
    bool verify(const std::string& token, Json& claimsOut) const;

private:
    std::string secret_;
};

} // namespace metafs
