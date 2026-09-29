#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace metafs::db {

struct User {
    int64_t id = 0;
    std::string username;
    std::string saltHex;
    std::string hashHex;
    bool admin = false;
    bool enabled = true;
    // Per-user storage quota in bytes; negative = unlimited.
    int64_t quota = -1;
};

struct Session {
    std::string token;
    int64_t userId = 0;
    double createdAt = 0;
    double expiresAt = 0;
};

// User & session storage port (network mode; multi-user).
class UserRepository {
public:
    virtual ~UserRepository() = default;

    virtual std::optional<User> findByName(const std::string& username) = 0;
    virtual std::optional<User> findById(int64_t id) = 0;
    virtual void createUser(const User& user) = 0;
    virtual void setQuota(int64_t userId, int64_t quota) = 0;
    virtual std::vector<User> allUsers() = 0;
    virtual int64_t countUsers() = 0;

    virtual void saveSession(const Session& session) = 0;
    virtual std::optional<Session> findSession(const std::string& token) = 0;
    virtual void deleteSession(const std::string& token) = 0;
    virtual void pruneSessions(double now) = 0;
};

} // namespace metafs::db
