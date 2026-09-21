#include "core/usecases/AuthService.hpp"
#include "core/usecases/AccessService.hpp"

#include <cctype>
#include <ctime>

namespace metafs {

namespace {
double nowD() { return static_cast<double>(::time(nullptr)); }
}

AuthService::AuthService(std::shared_ptr<auth::Authenticator> authenticator,
                         std::shared_ptr<db::UserRepository> users,
                         std::shared_ptr<crypto::CryptoProvider> crypto,
                         int64_t sessionTtlSec)
    : authenticator_(std::move(authenticator)), users_(std::move(users)),
      crypto_(std::move(crypto)), sessionTtlSec_(sessionTtlSec) {}

bool AuthService::validUsername(const std::string& username) {
    if (username.empty() || username.size() > 32) return false;
    for (char ch : username) {
        unsigned char c = static_cast<unsigned char>(ch);
        bool ok = std::isalnum(c) || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

Json AuthService::registerUser(const std::string& username,
                              const std::string& secret, bool admin) {
    if (!validUsername(username))
        throw Error(Errc::Invalid, "invalid username");
    if (secret.size() < 8)
        throw Error(Errc::Invalid, "password too short (min 8 chars)");
    if (users_->findByName(username))
        throw Error(Errc::Exists, "user already exists");
    db::User user;
    user.username = username;
    user.saltHex = crypto_->randomHex(16);
    user.hashHex = authenticator_->hashPassword(secret, user.saltHex);
    user.admin = admin;
    user.enabled = true;
    users_->createUser(user);
    Json out = Json::makeObject();
    out.set("username", username);
    out.set("admin", admin);
    return out;
}

Json AuthService::login(const std::string& username,
                        const std::string& secret) {
    auth::AuthResult r = authenticator_->verify(username, secret);
    if (!r.ok)
        throw Error(Errc::AuthFailed, "authentication failed");
    db::Session s;
    s.token = crypto_->randomHex(32);
    s.userId = r.userId;
    s.createdAt = nowD();
    s.expiresAt = s.createdAt + static_cast<double>(sessionTtlSec_);
    users_->saveSession(s);
    Json out = Json::makeObject();
    out.set("token", s.token);
    out.set("username", r.username);
    out.set("admin", r.isAdmin);
    out.set("expires_at", s.expiresAt);
    return out;
}

bool AuthService::logout(const std::string& token) {
    auto s = users_->findSession(token);
    if (!s) return false;
    users_->deleteSession(token);
    return true;
}

Json AuthService::verify(const std::string& token) {
    users_->pruneSessions(nowD());
    auto s = users_->findSession(token);
    if (!s)
        throw Error(Errc::AuthRequired, "no valid session");
    auto u = users_->findById(s->userId);
    if (!u || !u->enabled)
        throw Error(Errc::AuthRequired, "user disabled or gone");
    Json out = Json::makeObject();
    out.set("username", u->username);
    out.set("admin", u->admin);
    out.set("expires_at", s->expiresAt);
    return out;
}

AuthContext AuthService::contextFor(const std::string& token) {
    users_->pruneSessions(nowD());
    auto s = users_->findSession(token);
    if (!s)
        throw Error(Errc::AuthRequired, "authentication required");
    auto u = users_->findById(s->userId);
    if (!u || !u->enabled)
        throw Error(Errc::AuthRequired, "user disabled or gone");
    AuthContext ctx;
    ctx.userId = u->id;
    ctx.username = u->username;
    ctx.isAdmin = u->admin;
    return ctx;
}

} // namespace metafs
