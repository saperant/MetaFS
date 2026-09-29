#include "adapters/sqlitedb/SqliteDatabase.hpp"

#include <stdexcept>

namespace metafs::db {

namespace {

void check(sqlite3* db, int rc) {
    if (rc != SQLITE_OK) {
        throw std::runtime_error(std::string("sqlite error: ") +
                                 sqlite3_errmsg(db));
    }
}

struct Stmt {
    sqlite3_stmt* st = nullptr;
    sqlite3* db = nullptr;
    Stmt(sqlite3* d, const char* sql) : db(d) {
        check(db, sqlite3_prepare_v2(db, sql, -1, &st, nullptr));
    }
    ~Stmt() { sqlite3_finalize(st); }
    void bind(int idx, const std::string& v) {
        check(db, sqlite3_bind_text(st, idx, v.c_str(),
                                    static_cast<int>(v.size()),
                                    SQLITE_TRANSIENT));
    }
    void bind(int idx, int64_t v) {
        check(db, sqlite3_bind_int64(st, idx, v));
    }
    void bind(int idx, double v) {
        check(db, sqlite3_bind_double(st, idx, v));
    }
    int step() {
        int rc = sqlite3_step(st);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
            throw std::runtime_error(std::string("sqlite error: ") +
                                     sqlite3_errmsg(db));
        }
        return rc;
    }
    std::string text(int col) const {
        const unsigned char* t = sqlite3_column_text(st, col);
        return t ? reinterpret_cast<const char*>(t) : "";
    }
    int64_t int64(int col) const { return sqlite3_column_int64(st, col); }
    double real(int col) const { return sqlite3_column_double(st, col); }
};

} // namespace

SqliteDatabase::SqliteDatabase(const std::string& path) {
    int rc = sqlite3_open(path.c_str(), &db_);
    if (rc != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "cannot open";
        if (db_) sqlite3_close(db_);
        db_ = nullptr;
        throw std::runtime_error("cannot open database " + path + ": " + msg);
    }
    sqlite3_busy_timeout(db_, 5000);
    exec("PRAGMA journal_mode=WAL");
    exec("PRAGMA foreign_keys=ON");
    exec("CREATE TABLE IF NOT EXISTS volumes ("
         " name TEXT PRIMARY KEY,"
         " uid TEXT NOT NULL,"
         " ctime INTEGER NOT NULL,"
         " owner_id INTEGER NOT NULL DEFAULT 0)");
    exec("CREATE TABLE IF NOT EXISTS items ("
         " uid TEXT NOT NULL,"
         " vol TEXT NOT NULL,"
         " meta TEXT NOT NULL,"
         " deleted INTEGER NOT NULL DEFAULT 0,"
         " PRIMARY KEY (uid, vol))");
    exec("CREATE INDEX IF NOT EXISTS items_vol ON items (vol)");
    exec("CREATE TABLE IF NOT EXISTS fts ("
         " word TEXT NOT NULL,"
         " uid TEXT NOT NULL,"
         " vol TEXT NOT NULL,"
         " PRIMARY KEY (word, uid, vol))");
    exec("CREATE TABLE IF NOT EXISTS users ("
         " id INTEGER PRIMARY KEY AUTOINCREMENT,"
         " username TEXT NOT NULL UNIQUE,"
         " salt TEXT NOT NULL,"
         " hash TEXT NOT NULL,"
         " admin INTEGER NOT NULL DEFAULT 0,"
         " enabled INTEGER NOT NULL DEFAULT 1)");
    // quota column (per-user space accounting): additive migration, safe to
    // re-run on existing databases.
    {
        bool hasQuota = false;
        {
            Stmt st(db_, "SELECT 1 FROM pragma_table_info('users') "
                         "WHERE name='quota'");
            hasQuota = st.step() == SQLITE_ROW;
        }
        if (!hasQuota)
            exec("ALTER TABLE users ADD COLUMN "
                 "quota INTEGER NOT NULL DEFAULT -1");
    }
    exec("CREATE TABLE IF NOT EXISTS volume_grants ("
         " vol TEXT NOT NULL,"
         " user_id INTEGER NOT NULL,"
         " read_write INTEGER NOT NULL DEFAULT 0,"
         " PRIMARY KEY (vol, user_id))");
    exec("CREATE TABLE IF NOT EXISTS saved_searches ("
         " vol TEXT NOT NULL,"
         " user_id INTEGER NOT NULL,"
         " name TEXT NOT NULL,"
         " query TEXT NOT NULL,"
         " sort TEXT NOT NULL DEFAULT '',"
         " descending INTEGER NOT NULL DEFAULT 0,"
         " PRIMARY KEY (vol, name))");
    exec("CREATE TABLE IF NOT EXISTS sessions ("
         " token TEXT PRIMARY KEY,"
         " user_id INTEGER NOT NULL,"
         " created_at REAL NOT NULL,"
         " expires_at REAL NOT NULL)");
}

SqliteDatabase::~SqliteDatabase() {
    if (db_) sqlite3_close(db_);
}

void SqliteDatabase::exec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string msg = err ? err : "unknown";
        sqlite3_free(err);
        throw std::runtime_error("sqlite exec: " + msg);
    }
}

// ---- ItemRepository ------------------------------------------------------

bool SqliteDatabase::volumeExists(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT 1 FROM volumes WHERE name=?1");
    st.bind(1, vol);
    return st.step() == SQLITE_ROW;
}

std::vector<std::string> SqliteDatabase::volumes() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    Stmt st(db_, "SELECT name FROM volumes ORDER BY name");
    while (st.step() == SQLITE_ROW) out.push_back(st.text(0));
    return out;
}

void SqliteDatabase::createVolume(const std::string& vol,
                                  const std::string& uid, int64_t ctime,
                                  int64_t ownerId) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "INSERT INTO volumes (name, uid, ctime, owner_id) "
                 "VALUES (?1, ?2, ?3, ?4)");
    st.bind(1, vol);
    st.bind(2, uid);
    st.bind(3, ctime);
    st.bind(4, ownerId);
    st.step();
}


// ---- saved searches (personas P2 14) -------------------------------------

bool SqliteDatabase::saveSearch(const std::string& vol, int64_t userId,
                                const std::string& name,
                                const std::string& query,
                                const std::string& sortKey,
                                bool descending) {
    std::lock_guard<std::mutex> lock(mu_);
    {
        Stmt st(db_, "SELECT user_id FROM saved_searches "
                     "WHERE vol=?1 AND name=?2");
        st.bind(1, vol);
        st.bind(2, name);
        if (st.step() == SQLITE_ROW && st.int64(0) != userId)
            return false;
    }
    Stmt st(db_, "INSERT INTO saved_searches "
                 "(vol, user_id, name, query, sort, descending) "
                 "VALUES (?1, ?2, ?3, ?4, ?5, ?6) "
                 "ON CONFLICT(vol, name) DO UPDATE SET "
                 "user_id=excluded.user_id, query=excluded.query, "
                 "sort=excluded.sort, descending=excluded.descending");
    st.bind(1, vol);
    st.bind(2, userId);
    st.bind(3, name);
    st.bind(4, query);
    st.bind(5, sortKey);
    st.bind(6, static_cast<int64_t>(descending ? 1 : 0));
    st.step();
    return true;
}

bool SqliteDatabase::deleteSearch(const std::string& vol, int64_t userId,
                                  const std::string& name) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "DELETE FROM saved_searches "
                 "WHERE vol=?1 AND name=?2 AND user_id=?3");
    st.bind(1, vol);
    st.bind(2, name);
    st.bind(3, userId);
    st.step();
    return sqlite3_changes(db_) > 0;
}

std::map<std::string, std::string> SqliteDatabase::volumeSearches(
    const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::map<std::string, std::string> out;
    Stmt st(db_, "SELECT name, query FROM saved_searches WHERE vol=?1");
    st.bind(1, vol);
    while (st.step() == SQLITE_ROW) out[st.text(0)] = st.text(1);
    return out;
}

std::string SqliteDatabase::getSearch(const std::string& vol, int64_t userId,
                                      const std::string& name) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT query FROM saved_searches "
                 "WHERE vol=?1 AND name=?2 AND user_id=?3");
    st.bind(1, vol);
    st.bind(2, name);
    st.bind(3, userId);
    if (st.step() != SQLITE_ROW) return "";
    return st.text(0);
}

bool SqliteDatabase::dropVolume(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    {
        Stmt st(db_, "DELETE FROM items WHERE vol=?1");
        st.bind(1, vol);
        st.step();
    }
    {
        Stmt st(db_, "DELETE FROM fts WHERE vol=?1");
        st.bind(1, vol);
        st.step();
    }
    {
        Stmt st(db_, "DELETE FROM volume_grants WHERE vol=?1");
        st.bind(1, vol);
        st.step();
    }
    {
        Stmt st(db_, "DELETE FROM saved_searches WHERE vol=?1");
        st.bind(1, vol);
        st.step();
    }
    {
        std::string prefix = "idx_" + vol + "_";
        Stmt q(db_, "SELECT name FROM sqlite_master WHERE type='index' "
                     "AND name LIKE ?1 || '%'");
        q.bind(1, prefix);
        std::vector<std::string> names;
        while (q.step() == SQLITE_ROW) names.push_back(q.text(0));
        for (const auto& n : names) exec(("DROP INDEX " + n).c_str());
    }
    Stmt st(db_, "DELETE FROM volumes WHERE name=?1");
    st.bind(1, vol);
    st.step();
    return sqlite3_changes(db_) > 0;
}

std::string SqliteDatabase::volumeUid(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT uid FROM volumes WHERE name=?1");
    st.bind(1, vol);
    if (st.step() != SQLITE_ROW) return "";
    return st.text(0);
}

int64_t SqliteDatabase::volumeCtime(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT ctime FROM volumes WHERE name=?1");
    st.bind(1, vol);
    if (st.step() != SQLITE_ROW) return 0;
    return st.int64(0);
}

int64_t SqliteDatabase::volumeOwner(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT owner_id FROM volumes WHERE name=?1");
    st.bind(1, vol);
    if (st.step() != SQLITE_ROW) return 0;
    return st.int64(0);
}

void SqliteDatabase::upsertItem(const std::string& vol, const Item& item) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "INSERT INTO items (uid, vol, meta, deleted) "
                 "VALUES (?1, ?2, ?3, ?4) "
                 "ON CONFLICT (uid, vol) DO UPDATE SET "
                 "meta=excluded.meta, deleted=excluded.deleted");
    st.bind(1, item.uid());
    st.bind(2, vol);
    st.bind(3, item.meta().dump());
    st.bind(4, item.deleted() || item.meta().get("deleted").asBool(false)
                 ? int64_t(1) : int64_t(0));
    st.step();
}

std::optional<Item> SqliteDatabase::getItem(const std::string& vol,
                                            const std::string& uid) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT meta, deleted FROM items WHERE uid=?1 AND vol=?2");
    st.bind(1, uid);
    st.bind(2, vol);
    if (st.step() != SQLITE_ROW) return std::nullopt;
    Json meta;
    if (!Json::parse(st.text(0), meta)) return std::nullopt;
    Item item(meta);
    item.setUid(uid);
    item.setDeleted(st.int64(1) != 0 || meta.get("deleted").asBool(false));
    return item;
}

void SqliteDatabase::removeItem(const std::string& vol,
                                const std::string& uid) {
    std::lock_guard<std::mutex> lock(mu_);
    {
        Stmt st(db_, "DELETE FROM items WHERE uid=?1 AND vol=?2");
        st.bind(1, uid);
        st.bind(2, vol);
        st.step();
    }
    {
        Stmt st(db_, "DELETE FROM fts WHERE uid=?1 AND vol=?2");
        st.bind(1, uid);
        st.bind(2, vol);
        st.step();
    }
}

std::vector<Item> SqliteDatabase::allItems(const std::string& vol,
                                           bool includeDeleted) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Item> out;
    Stmt st(db_, includeDeleted
                      ? "SELECT uid, meta, deleted FROM items WHERE vol=?1"
                      : "SELECT uid, meta, deleted FROM items WHERE vol=?1 "
                        "AND deleted=0");
    st.bind(1, vol);
    while (st.step() == SQLITE_ROW) {
        Json meta;
        if (!Json::parse(st.text(1), meta)) continue;
        Item item(meta);
        item.setUid(st.text(0));
        item.setDeleted(st.int64(2) != 0);
        out.push_back(std::move(item));
    }
    return out;
}

// Per-key metadata indexes (personas P2 13): a validated metadata key is
// safe to interpolate into a json_extract expression index name.
static bool validIndexKey(const std::string& key) {
    if (key.empty() || key.size() > 128) return false;
    for (char c : key) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

static std::string indexName(const std::string& vol, const std::string& key) {
    std::string k;
    for (char c : key) k += (c == '.') ? '_' : c;
    return "idx_" + vol + "_" + k;
}

std::string SqliteDatabase::createIndex(const std::string& vol,
                                        const std::string& key) {
    if (!validIndexKey(key))
        throw Error(Errc::Invalid, "invalid index key: " + key);
    std::string name = indexName(vol, key);
    std::string sql = "CREATE INDEX IF NOT EXISTS " + name +
                      " ON items (json_extract(meta, '$." + key + "'))"
                      " WHERE vol='" + vol + "' AND deleted=0";
    {
        std::lock_guard<std::mutex> lock(mu_);
        char* err = nullptr;
        int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err);
        if (rc != SQLITE_OK) {
            std::string msg = err ? err : "unknown error";
            sqlite3_free(err);
            throw std::runtime_error("sqlite error: " + msg);
        }
    }
    return name;
}

bool SqliteDatabase::dropIndex(const std::string& vol,
                               const std::string& key) {
    if (!validIndexKey(key)) return false;
    std::string name = indexName(vol, key);
    std::lock_guard<std::mutex> lock(mu_);
    {
        Stmt check(db_, "SELECT 1 FROM sqlite_master WHERE type='index' "
                        "AND name=?1");
        check.bind(1, name);
        if (check.step() != SQLITE_ROW) return false;
    }
    exec(("DROP INDEX " + name).c_str());
    return true;
}

std::vector<std::string> SqliteDatabase::listIndexes(
    const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    std::string prefix = "idx_" + vol + "_";
    Stmt st(db_, "SELECT name FROM sqlite_master WHERE type='index' "
                 "AND name LIKE ?1 || '%'");
    st.bind(1, prefix);
    while (st.step() == SQLITE_ROW) out.push_back(st.text(0));
    return out;
}

std::optional<std::vector<Item>> SqliteDatabase::itemsByKey(
    const std::string& vol, const std::string& key,
    const std::string& value) {
    if (!validIndexKey(key)) return std::nullopt;
    std::lock_guard<std::mutex> lock(mu_);
    {
        Stmt st(db_, "SELECT 1 FROM sqlite_master WHERE type='index' "
                     "AND name=?1");
        st.bind(1, indexName(vol, key));
        if (st.step() != SQLITE_ROW) return std::nullopt;
    }
    std::vector<Item> out;
    std::string sql =
        "SELECT uid, meta, deleted FROM items "
        "WHERE vol=?1 AND deleted=0 AND "
        "json_extract(meta, '$." + key + "')=?2";
    Stmt st(db_, sql.c_str());
    st.bind(1, vol);
    bool numeric = !value.empty();
    for (char ch : value) {
        if (!std::isdigit(static_cast<unsigned char>(ch)) && ch != '.' &&
            ch != '-' && ch != '+') {
            numeric = false;
            break;
        }
    }
    if (numeric)
        st.bind(2, std::strtod(value.c_str(), nullptr));
    else
        st.bind(2, value);
    while (st.step() == SQLITE_ROW) {
        Json meta;
        if (!Json::parse(st.text(1), meta)) continue;
        Item item(meta);
        item.setUid(st.text(0));
        item.setDeleted(st.int64(2) != 0);
        out.push_back(std::move(item));
    }
    return out;
}

int64_t SqliteDatabase::countItems(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT COUNT(*) FROM items WHERE vol=?1 AND deleted=0");
    st.bind(1, vol);
    if (st.step() != SQLITE_ROW) return 0;
    return st.int64(0);
}

// ---- volume sharing grants ----------------------------------------------

void SqliteDatabase::addGrant(const std::string& vol, int64_t userId,
                              bool readWrite) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "INSERT OR REPLACE INTO volume_grants "
                 "(vol, user_id, read_write) VALUES (?1, ?2, ?3)");
    st.bind(1, vol);
    st.bind(2, userId);
    st.bind(3, readWrite ? int64_t(1) : int64_t(0));
    st.step();
}

bool SqliteDatabase::removeGrant(const std::string& vol, int64_t userId) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "DELETE FROM volume_grants WHERE vol=?1 AND user_id=?2");
    st.bind(1, vol);
    st.bind(2, userId);
    st.step();
    return sqlite3_changes(db_) > 0;
}

std::map<std::string, bool> SqliteDatabase::volumeGrants(
    const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::map<std::string, bool> out;
    Stmt st(db_, "SELECT u.username, g.read_write FROM volume_grants g "
                 "JOIN users u ON u.id = g.user_id WHERE g.vol=?1 "
                 "ORDER BY u.username");
    st.bind(1, vol);
    while (st.step() == SQLITE_ROW)
        out[st.text(0)] = st.int64(1) != 0;
    return out;
}

int SqliteDatabase::volumeGrant(const std::string& vol, int64_t userId) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT read_write FROM volume_grants "
                 "WHERE vol=?1 AND user_id=?2");
    st.bind(1, vol);
    st.bind(2, userId);
    if (st.step() != SQLITE_ROW) return 0;
    return st.int64(0) != 0 ? 2 : 1;
}

// ---- FtsRepository -------------------------------------------------------

void SqliteDatabase::index(const std::string& vol, const std::string& uid,
                            const std::vector<std::string>& words) {
    std::lock_guard<std::mutex> lock(mu_);
    {
        Stmt st(db_, "DELETE FROM fts WHERE uid=?1 AND vol=?2");
        st.bind(1, uid);
        st.bind(2, vol);
        st.step();
    }
    Stmt st(db_, "INSERT OR IGNORE INTO fts (word, uid, vol) "
                 "VALUES (?1, ?2, ?3)");
    for (const auto& w : words) {
        sqlite3_reset(st.st);
        sqlite3_clear_bindings(st.st);
        st.bind(1, w);
        st.bind(2, uid);
        st.bind(3, vol);
        st.step();
    }
}

void SqliteDatabase::remove(const std::string& vol, const std::string& uid) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "DELETE FROM fts WHERE uid=?1 AND vol=?2");
    st.bind(1, uid);
    st.bind(2, vol);
    st.step();
}

std::vector<std::string> SqliteDatabase::find(const std::string& vol,
                                              const std::string& word) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    Stmt st(db_, "SELECT uid FROM fts WHERE word=?1 AND vol=?2");
    st.bind(1, word);
    st.bind(2, vol);
    while (st.step() == SQLITE_ROW) out.push_back(st.text(0));
    return out;
}

int64_t SqliteDatabase::wordCount(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT COUNT(*) FROM fts WHERE vol=?1");
    st.bind(1, vol);
    if (st.step() != SQLITE_ROW) return 0;
    return st.int64(0);
}

// ---- UserRepository ------------------------------------------------------

std::optional<User> SqliteDatabase::findByName(const std::string& username) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT id, username, salt, hash, admin, enabled, quota "
                 "FROM users WHERE username=?1");
    st.bind(1, username);
    if (st.step() != SQLITE_ROW) return std::nullopt;
    User u;
    u.id = st.int64(0);
    u.username = st.text(1);
    u.saltHex = st.text(2);
    u.hashHex = st.text(3);
    u.admin = st.int64(4) != 0;
    u.enabled = st.int64(5) != 0;
    u.quota = st.int64(6);
    return u;
}

std::optional<User> SqliteDatabase::findById(int64_t id) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT id, username, salt, hash, admin, enabled, quota "
                 "FROM users WHERE id=?1");
    st.bind(1, id);
    if (st.step() != SQLITE_ROW) return std::nullopt;
    User u;
    u.id = st.int64(0);
    u.username = st.text(1);
    u.saltHex = st.text(2);
    u.hashHex = st.text(3);
    u.admin = st.int64(4) != 0;
    u.enabled = st.int64(5) != 0;
    u.quota = st.int64(6);
    return u;
}

void SqliteDatabase::createUser(const User& user) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "INSERT INTO users (username, salt, hash, admin, enabled) "
                 "VALUES (?1, ?2, ?3, ?4, ?5)");
    st.bind(1, user.username);
    st.bind(2, user.saltHex);
    st.bind(3, user.hashHex);
    st.bind(4, user.admin ? int64_t(1) : int64_t(0));
    st.bind(5, user.enabled ? int64_t(1) : int64_t(0));
    st.step();
}

void SqliteDatabase::setQuota(int64_t userId, int64_t quota) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "UPDATE users SET quota=?2 WHERE id=?1");
    st.bind(1, userId);
    st.bind(2, quota);
    st.step();
}

std::vector<User> SqliteDatabase::allUsers() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<User> out;
    Stmt st(db_, "SELECT id, username, salt, hash, admin, enabled, quota "
                 "FROM users ORDER BY id");
    while (st.step() == SQLITE_ROW) {
        User u;
        u.id = st.int64(0);
        u.username = st.text(1);
        u.saltHex = st.text(2);
        u.hashHex = st.text(3);
        u.admin = st.int64(4) != 0;
        u.enabled = st.int64(5) != 0;
        u.quota = st.int64(6);
        out.push_back(u);
    }
    return out;
}

int64_t SqliteDatabase::countUsers() {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT COUNT(*) FROM users");
    if (st.step() != SQLITE_ROW) return 0;
    return st.int64(0);
}

void SqliteDatabase::saveSession(const Session& session) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "INSERT OR REPLACE INTO sessions "
                 "(token, user_id, created_at, expires_at) "
                 "VALUES (?1, ?2, ?3, ?4)");
    st.bind(1, session.token);
    st.bind(2, session.userId);
    st.bind(3, session.createdAt);
    st.bind(4, session.expiresAt);
    st.step();
}

std::optional<Session> SqliteDatabase::findSession(const std::string& token) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "SELECT token, user_id, created_at, expires_at "
                 "FROM sessions WHERE token=?1");
    st.bind(1, token);
    if (st.step() != SQLITE_ROW) return std::nullopt;
    Session s;
    s.token = st.text(0);
    s.userId = st.int64(1);
    s.createdAt = st.real(2);
    s.expiresAt = st.real(3);
    return s;
}

void SqliteDatabase::deleteSession(const std::string& token) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "DELETE FROM sessions WHERE token=?1");
    st.bind(1, token);
    st.step();
}

void SqliteDatabase::pruneSessions(double now) {
    std::lock_guard<std::mutex> lock(mu_);
    Stmt st(db_, "DELETE FROM sessions WHERE expires_at < ?1");
    st.bind(1, now);
    st.step();
}

} // namespace metafs::db
