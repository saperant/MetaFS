#pragma once

#include <stdexcept>
#include <string>

namespace metafs {

enum class Errc {
    Ok = 0,
    NoEntry = 1,
    Permission = 2,
    Invalid = 3,
    Exists = 4,
    TooLarge = 5,
    NoVolume = 6,
    AuthFailed = 7,
    AuthRequired = 8,
    NotFound = 9,
    Io = 10,
    Query = 11,
    Conflict = 12,
};

class Error : public std::runtime_error {
public:
    Error(Errc code, const std::string& msg)
        : std::runtime_error(msg), code_(code) {}
    Errc code() const { return code_; }

    int posixCode() const {
        switch (code_) {
        case Errc::NoEntry:
        case Errc::NoVolume:
        case Errc::NotFound: return -2;  // -ENOENT
        case Errc::Permission: return -13; // -EACCES
        case Errc::AuthFailed:
        case Errc::AuthRequired: return -13;
        case Errc::Exists: return -17;   // -EEXIST
        case Errc::Invalid:
        case Errc::Query: return -22;   // -EINVAL
        case Errc::TooLarge: return -75; // -EOVERFLOW
        case Errc::Conflict: return -11; // -EAGAIN (stale write)
        case Errc::Io: return -5;        // -EIO
        default: return -5;
        }
    }

    const char* codeName() const {
        switch (code_) {
        case Errc::Ok: return "ok";
        case Errc::NoEntry: return "no_entry";
        case Errc::Permission: return "permission";
        case Errc::Invalid: return "invalid";
        case Errc::Exists: return "exists";
        case Errc::TooLarge: return "too_large";
        case Errc::NoVolume: return "no_volume";
        case Errc::AuthFailed: return "auth_failed";
        case Errc::AuthRequired: return "auth_required";
        case Errc::NotFound: return "not_found";
        case Errc::Io: return "io";
        case Errc::Query: return "query";
        case Errc::Conflict: return "conflict";
        }
        return "unknown";
    }

private:
    Errc code_;
};

} // namespace metafs
