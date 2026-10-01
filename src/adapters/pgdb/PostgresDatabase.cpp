#include "adapters/pgdb/PostgresDatabase.hpp"

#include "core/entities/Json.hpp"

#include <stdexcept>
#include <vector>

namespace metafs::db {

namespace {

void check(PGconn* conn, PGresult* res, const char* context) {
    if (!res) {
        throw std::runtime_error(std::string(context) + ": PQexec failed: " + 
                                 PQerrorMessage(conn));
    }
    ExecStatusType status = PQresultStatus(res);
    if (status != PGRES_COMMAND_OK && status != PGRES_TUPLES_OK) {
        std::string err = PQerrorMessage(conn);
        PQclear(res);
        throw std::runtime_error(std::string(context) + ": " + err);
    }
}

void check_conn(PGconn* conn, const char* context) {
    if (PQstatus(conn) != CONNECTION_OK) {
        std::string err = PQerrorMessage(conn);
        throw std::runtime_error(std::string(context) + ": " + err);
    }
}

// Simple RAII wrapper for PGresult
struct PgResult {
    PGresult* res = nullptr;
    explicit PgResult(PGconn* conn, const char* sql) {
        res = PQexec(conn, sql);
    }
    ~PgResult() { if (res) PQclear(res); }
    PGresult* get() const { return res; }
};

// Helper to get string value from result
std::string get_text(PGresult* res, int row, int col) {
    if (!res || row >= PQntuples(res) || col >= PQnfields(res)) return "";
    char* val = PQgetvalue(res, row, col);
    return val ? val : "";
}

// Helper to get int64 value from result
int64_t get_int64(PGresult* res, int row, int col) {
    std::string val = get_text(res, row, col);
    if (val.empty()) return 0;
    return std::atoll(val.c_str());
}

// Helper to get double value from result
double get_double(PGresult* res, int row, int col) {
    std::string val = get_text(res, row, col);
    if (val.empty()) return 0.0;
    return std::stod(val.c_str());
}

// Helper to get bool value from result (stored as integer 0/1)
bool get_bool(PGresult* res, int row, int col) {
    int64_t val = get_int64(res, row, col);
    return val != 0;
}

// Helper to escape strings for SQL
std::string escape_sql(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\'') out += "\\'";
        else if (c == '\\') out += "\\\\";
        else out += c;
    }
    return out;
}

} // namespace

PostgresDatabase::PostgresDatabase(const std::string& connectionString) {
    conn_ = PQconnectdb(connectionString.c_str());
    check_conn(conn_, "PQconnectdb");
    
    // Set up schema
    exec("CREATE TABLE IF NOT EXISTS volumes ("
         " name TEXT PRIMARY KEY,"
         " uid TEXT NOT NULL,"
         " ctime BIGINT NOT NULL,"
         " owner_id BIGINT NOT NULL DEFAULT 0)");
    
    exec("CREATE TABLE IF NOT EXISTS items ("
         " uid TEXT NOT NULL,"
         " vol TEXT NOT NULL,"
         " meta TEXT NOT NULL,"
         " deleted INTEGER NOT NULL DEFAULT 0,"
         " PRIMARY KEY (uid, vol))");
    
    exec("CREATE INDEX IF NOT EXISTS items_vol_idx ON items (vol)");
    exec("CREATE INDEX IF NOT EXISTS items_uid_idx ON items (uid)");
    
    exec("CREATE TABLE IF NOT EXISTS fts ("
         " word TEXT NOT NULL,"
         " uid TEXT NOT NULL,"
         " vol TEXT NOT NULL,"
         " PRIMARY KEY (word, uid, vol))");
    
    exec("CREATE INDEX IF NOT EXISTS fts_vol_idx ON fts (vol)");
    exec("CREATE INDEX IF NOT EXISTS fts_word_idx ON fts (word)");
    
    exec("CREATE TABLE IF NOT EXISTS users ("
         " id BIGSERIAL PRIMARY KEY,"
         " username TEXT NOT NULL UNIQUE,"
         " salt TEXT NOT NULL,"
         " hash TEXT NOT NULL,"
         " admin INTEGER NOT NULL DEFAULT 0,"
         " enabled INTEGER NOT NULL DEFAULT 1,"
         " quota BIGINT NOT NULL DEFAULT -1)");
    
    exec("CREATE TABLE IF NOT EXISTS volume_grants ("
         " vol TEXT NOT NULL,"
         " user_id BIGINT NOT NULL,"
         " read_write INTEGER NOT NULL DEFAULT 0,"
         " PRIMARY KEY (vol, user_id))");
        exec("CREATE TABLE IF NOT EXISTS saved_searches ("
             " vol TEXT NOT NULL,"
             " user_id BIGINT NOT NULL,"
             " name TEXT NOT NULL,"
             " query TEXT NOT NULL,"
             " sort TEXT NOT NULL DEFAULT '',"
             " descending BIGINT NOT NULL DEFAULT 0,"
             " PRIMARY KEY (vol, name))");
    exec("CREATE TABLE IF NOT EXISTS sessions ("
         " token TEXT PRIMARY KEY,"
         " user_id BIGINT NOT NULL,"
         " created_at DOUBLE PRECISION NOT NULL,"
         " expires_at DOUBLE PRECISION NOT NULL)");
    
    exec("CREATE INDEX IF NOT EXISTS sessions_token_idx ON sessions (token)");
}

PostgresDatabase::~PostgresDatabase() {
    if (conn_) {
        PQfinish(conn_);
        conn_ = nullptr;
    }
}

void PostgresDatabase::exec(const char* sql) {
    PgResult res(conn_, sql);
    check(conn_, res.get(), "exec");
}

// ============================================================================
// ItemRepository Implementation
// ============================================================================

bool PostgresDatabase::volumeExists(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT 1 FROM volumes WHERE name = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeExists");
    return PQntuples(res.get()) > 0;
}

std::vector<std::string> PostgresDatabase::volumes() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    PgResult res(conn_, "SELECT name FROM volumes ORDER BY name");
    check(conn_, res.get(), "volumes");
    for (int i = 0; i < PQntuples(res.get()); i++) {
        out.push_back(get_text(res.get(), i, 0));
    }
    return out;
}

void PostgresDatabase::createVolume(const std::string& vol,
                                    const std::string& uid, int64_t ctime,
                                    int64_t ownerId) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string escaped_uid = escape_sql(uid);
    std::string sql = "INSERT INTO volumes (name, uid, ctime, owner_id) "
                      "VALUES ('" + escaped_vol + "', '" + escaped_uid + "', " +
                      std::to_string(ctime) + ", " + std::to_string(ownerId) + ")";
    exec(sql.c_str());
}


// ---- saved searches (personas P2 14) -------------------------------------

bool PostgresDatabase::saveSearch(const std::string& vol, int64_t userId,
                                  const std::string& name,
                                  const std::string& query,
                                  const std::string& sortKey,
                                  bool descending) {
    std::lock_guard<std::mutex> lock(mu_);
    {
        std::string sql = "SELECT user_id FROM saved_searches "
                          "WHERE vol = '" + escape_sql(vol) +
                          "' AND name = '" + escape_sql(name) + "'";
        PgResult res(conn_, sql.c_str());
        check(conn_, res.get(), "saveSearch");
        if (PQntuples(res.get()) > 0 &&
            get_int64(res.get(), 0, 0) != userId)
            return false;
    }
    std::string sql =
        "INSERT INTO saved_searches "
        "(vol, user_id, name, query, sort, descending) VALUES ('" +
        escape_sql(vol) + "', " + std::to_string(userId) + ", '" +
        escape_sql(name) + "', '" + escape_sql(query) + "', '" +
        escape_sql(sortKey) + "', " +
        (descending ? "1" : "0") +
        ") ON CONFLICT (vol, name) DO UPDATE SET "
        "user_id = EXCLUDED.user_id, query = EXCLUDED.query, "
        "sort = EXCLUDED.sort, descending = EXCLUDED.descending";
    exec(sql.c_str());
    return true;
}

bool PostgresDatabase::deleteSearch(const std::string& vol, int64_t userId,
                                    const std::string& name) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string sql = "DELETE FROM saved_searches WHERE vol = '" +
                      escape_sql(vol) + "' AND name = '" +
                      escape_sql(name) + "' AND user_id = " +
                      std::to_string(userId);
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "deleteSearch");
    return PQcmdTuples(res.get())[0] != '0';
}

std::map<std::string, std::string> PostgresDatabase::volumeSearches(
    const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::map<std::string, std::string> out;
    std::string sql = "SELECT name, query FROM saved_searches "
                      "WHERE vol = '" + escape_sql(vol) + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeSearches");
    for (int i = 0; i < PQntuples(res.get()); ++i)
        out[get_text(res.get(), i, 0)] = get_text(res.get(), i, 1);
    return out;
}

std::string PostgresDatabase::getSearch(const std::string& vol,
                                        int64_t userId,
                                        const std::string& name) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string sql = "SELECT query FROM saved_searches WHERE vol = '" +
                      escape_sql(vol) + "' AND name = '" +
                      escape_sql(name) + "' AND user_id = " +
                      std::to_string(userId);
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "getSearch");
    if (PQntuples(res.get()) == 0) return "";
    return get_text(res.get(), 0, 0);
}

bool PostgresDatabase::dropVolume(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    
    exec(("DELETE FROM items WHERE vol = '" + escaped_vol + "'").c_str());
    exec(("DELETE FROM fts WHERE vol = '" + escaped_vol + "'").c_str());
    exec(("DELETE FROM volume_grants WHERE vol = '" + escaped_vol + "'").c_str());
    exec(("DELETE FROM saved_searches WHERE vol = '" + escaped_vol + "'").c_str());
    {
        std::string sql = "SELECT indexname FROM pg_indexes WHERE "
                          "indexname LIKE 'idx_" + escaped_vol + "_%'";
        PgResult res(conn_, sql.c_str());
        check(conn_, res.get(), "dropVolume indexes");
        for (int i = 0; i < PQntuples(res.get()); ++i)
            exec(("DROP INDEX IF EXISTS " +
                  escape_sql(get_text(res.get(), i, 0)))
                     .c_str());
    }
    exec(("DELETE FROM volumes WHERE name = '" + escaped_vol + "'").c_str());
    
    return true;
}

std::string PostgresDatabase::volumeUid(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT uid FROM volumes WHERE name = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeUid");
    if (PQntuples(res.get()) == 0) return "";
    return get_text(res.get(), 0, 0);
}

int64_t PostgresDatabase::volumeCtime(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT ctime FROM volumes WHERE name = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeCtime");
    if (PQntuples(res.get()) == 0) return 0;
    return get_int64(res.get(), 0, 0);
}

int64_t PostgresDatabase::volumeOwner(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT owner_id FROM volumes WHERE name = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeOwner");
    if (PQntuples(res.get()) == 0) return 0;
    return get_int64(res.get(), 0, 0);
}

void PostgresDatabase::upsertItem(const std::string& vol, const Item& item) {
    std::lock_guard<std::mutex> lock(mu_);
    
    std::string meta_str = item.meta().dump();
    std::string escaped_uid = escape_sql(item.uid());
    std::string escaped_vol = escape_sql(vol);
    std::string escaped_meta = escape_sql(meta_str);
    
    int deleted = item.deleted() || item.meta().get("deleted").asBool(false) ? 1 : 0;
    
    std::string sql = "INSERT INTO items (uid, vol, meta, deleted) "
                      "VALUES ('" + escaped_uid + "', '" + escaped_vol + "', '" + escaped_meta + "', " + 
                      std::to_string(deleted) + ") "
                      "ON CONFLICT (uid, vol) DO UPDATE SET "
                      "meta = EXCLUDED.meta, deleted = EXCLUDED.deleted";
    exec(sql.c_str());
}

std::optional<Item> PostgresDatabase::getItem(const std::string& vol,
                                              const std::string& uid) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_uid = escape_sql(uid);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT meta, deleted FROM items WHERE uid = '" + escaped_uid + 
                      "' AND vol = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "getItem");
    
    if (PQntuples(res.get()) == 0) return std::nullopt;
    
    std::string meta_str = get_text(res.get(), 0, 0);
    bool is_deleted = get_int64(res.get(), 0, 1) != 0;
    
    Json meta;
    if (!Json::parse(meta_str, meta)) return std::nullopt;
    
    Item item(meta);
    item.setUid(uid);
    item.setDeleted(is_deleted || meta.get("deleted").asBool(false));
    return item;
}

void PostgresDatabase::removeItem(const std::string& vol,
                                  const std::string& uid) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_uid = escape_sql(uid);
    std::string escaped_vol = escape_sql(vol);
    
    exec(("DELETE FROM items WHERE uid = '" + escaped_uid + "' AND vol = '" + escaped_vol + "'").c_str());
    exec(("DELETE FROM fts WHERE uid = '" + escaped_uid + "' AND vol = '" + escaped_vol + "'").c_str());
}

std::vector<Item> PostgresDatabase::allItems(const std::string& vol,
                                           bool includeDeleted) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Item> out;
    std::string escaped_vol = escape_sql(vol);
    
    std::string condition = includeDeleted ? "vol = '" + escaped_vol + "'" :
                          "vol = '" + escaped_vol + "' AND deleted = 0";
    std::string sql = "SELECT uid, meta, deleted FROM items WHERE " + condition;
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "allItems");
    
    for (int i = 0; i < PQntuples(res.get()); i++) {
        std::string uid = get_text(res.get(), i, 0);
        std::string meta_str = get_text(res.get(), i, 1);
        bool is_deleted = get_int64(res.get(), i, 2) != 0;
        
        Json meta;
        if (!Json::parse(meta_str, meta)) continue;
        
        Item item(meta);
        item.setUid(uid);
        item.setDeleted(is_deleted);
        out.push_back(std::move(item));
    }
    return out;
}

int64_t PostgresDatabase::countItems(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT COUNT(*) FROM items WHERE vol = '" + escaped_vol + "' AND deleted = 0";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "countItems");
    if (PQntuples(res.get()) == 0) return 0;
    return get_int64(res.get(), 0, 0);
}

// ============================================================================
// FtsRepository Implementation
// ============================================================================

void PostgresDatabase::index(const std::string& vol, const std::string& uid,
                            const std::vector<std::string>& words) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_uid = escape_sql(uid);
    std::string escaped_vol = escape_sql(vol);
    
    // Delete existing entries for this uid/vol
    exec(("DELETE FROM fts WHERE uid = '" + escaped_uid + "' AND vol = '" + escaped_vol + "'").c_str());
    
    // Insert new words
    for (const auto& word : words) {
        std::string escaped_word = escape_sql(word);
        std::string insert_sql = "INSERT INTO fts (word, uid, vol) VALUES ('" + escaped_word + 
                                "', '" + escaped_uid + "', '" + escaped_vol + "')";
        exec(insert_sql.c_str());
    }
}

void PostgresDatabase::remove(const std::string& vol, const std::string& uid) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_uid = escape_sql(uid);
    std::string escaped_vol = escape_sql(vol);
    exec(("DELETE FROM fts WHERE uid = '" + escaped_uid + "' AND vol = '" + escaped_vol + "'").c_str());
}

std::vector<std::string> PostgresDatabase::find(const std::string& vol,
                                              const std::string& word) {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<std::string> out;
    std::string escaped_word = escape_sql(word);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT uid FROM fts WHERE word = '" + escaped_word + 
                      "' AND vol = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "fts_find");
    
    for (int i = 0; i < PQntuples(res.get()); i++) {
        out.push_back(get_text(res.get(), i, 0));
    }
    return out;
}

int64_t PostgresDatabase::wordCount(const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT COUNT(*) FROM fts WHERE vol = '" + escaped_vol + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "wordCount");
    if (PQntuples(res.get()) == 0) return 0;
    return get_int64(res.get(), 0, 0);
}

// ============================================================================
// Volume sharing grants Implementation
// ============================================================================

void PostgresDatabase::addGrant(const std::string& vol, int64_t userId,
                                bool readWrite) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    int rw = readWrite ? 1 : 0;
    std::string sql = "INSERT INTO volume_grants (vol, user_id, read_write) "
                      "VALUES ('" +
                      escaped_vol + "', " + std::to_string(userId) + ", " +
                      std::to_string(rw) +
                      ") ON CONFLICT (vol, user_id) DO UPDATE SET "
                      "read_write = EXCLUDED.read_write";
    exec(sql.c_str());
}

bool PostgresDatabase::removeGrant(const std::string& vol, int64_t userId) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "DELETE FROM volume_grants WHERE vol = '" + escaped_vol +
                      "' AND user_id = " + std::to_string(userId);
    exec(sql.c_str());
    return true;
}

std::map<std::string, bool> PostgresDatabase::volumeGrants(
    const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::map<std::string, bool> out;
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT u.username, g.read_write FROM volume_grants g "
                      "JOIN users u ON u.id = g.user_id WHERE g.vol = '" +
                      escaped_vol + "' ORDER BY u.username";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeGrants");
    for (int i = 0; i < PQntuples(res.get()); i++) {
        out[get_text(res.get(), i, 0)] = get_bool(res.get(), i, 1);
    }
    return out;
}

int PostgresDatabase::volumeGrant(const std::string& vol, int64_t userId) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_vol = escape_sql(vol);
    std::string sql = "SELECT read_write FROM volume_grants WHERE vol = '" +
                      escaped_vol + "' AND user_id = " + std::to_string(userId);
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "volumeGrant");
    if (PQntuples(res.get()) == 0) return 0;
    return get_bool(res.get(), 0, 0) ? 2 : 1;
}

// ---- per-key metadata indexes (personas P2 13) --------------------------

static bool validIndexKey(const std::string& key) {
    if (key.empty() || key.size() > 128) return false;
    for (char c : key) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

static std::string pgIndexName(const std::string& vol,
                               const std::string& key) {
    std::string k;
    for (char c : key) k += (c == '.') ? '_' : c;
    return "idx_" + vol + "_" + k;
}

std::string PostgresDatabase::createIndex(const std::string& vol,
                                          const std::string& key) {
    if (!validIndexKey(key))
        throw Error(Errc::Invalid, "invalid index key: " + key);
    std::string name = pgIndexName(vol, key);
    std::string sql =
        "CREATE INDEX IF NOT EXISTS " + name +
        " ON items ((meta::json->>'" + key + "')) WHERE vol = '" +
        escape_sql(vol) + "' AND deleted = 0";
    exec(sql.c_str());
    return name;
}

bool PostgresDatabase::dropIndex(const std::string& vol,
                                 const std::string& key) {
    if (!validIndexKey(key)) return false;
    std::string name = pgIndexName(vol, key);
    std::string sql = "SELECT 1 FROM pg_indexes WHERE indexname = '" +
                      escape_sql(name) + "'";
    {
        std::lock_guard<std::mutex> lock(mu_);
        PgResult res(conn_, sql.c_str());
        check(conn_, res.get(), "dropIndex");
        if (PQntuples(res.get()) == 0) return false;
    }
    exec(("DROP INDEX " + name).c_str());
    return true;
}

std::vector<std::string> PostgresDatabase::listIndexes(
    const std::string& vol) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string prefix = "idx_" + vol + "_";
    std::string sql = "SELECT indexname FROM pg_indexes WHERE indexname " "LIKE '" +
                      escape_sql(prefix) + "%'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "listIndexes");
    std::vector<std::string> out;
    for (int i = 0; i < PQntuples(res.get()); ++i)
        out.push_back(get_text(res.get(), i, 0));
    return out;
}

std::optional<std::vector<Item>> PostgresDatabase::itemsByKey(
    const std::string& vol, const std::string& key,
    const std::string& value) {
    if (!validIndexKey(key)) return std::nullopt;
    std::lock_guard<std::mutex> lock(mu_);
    {
        std::string name = pgIndexName(vol, key);
        std::string sql = "SELECT 1 FROM pg_indexes WHERE indexname = '" +
                          escape_sql(name) + "'";
        PgResult res(conn_, sql.c_str());
        check(conn_, res.get(), "itemsByKey");
        if (PQntuples(res.get()) == 0) return std::nullopt;
    }
    std::string sql =
        "SELECT uid, meta, deleted FROM items WHERE vol = '" +
        escape_sql(vol) + "' AND deleted = 0 AND meta::json->>'" + key +
        "' = '" + escape_sql(value) + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "itemsByKey");
    std::vector<Item> out;
    for (int i = 0; i < PQntuples(res.get()); ++i) {
        Json meta;
        if (!Json::parse(get_text(res.get(), i, 1), meta)) continue;
        Item item(meta);
        item.setUid(get_text(res.get(), i, 0));
        item.setDeleted(get_int64(res.get(), i, 2) != 0);
        out.push_back(std::move(item));
    }
    return out;
}

// ============================================================================
// UserRepository Implementation
// ============================================================================

std::optional<User> PostgresDatabase::findByName(const std::string& username) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_username = escape_sql(username);
    std::string sql = "SELECT id, username, salt, hash, admin, enabled, quota "
                      "FROM users WHERE username = '" + escaped_username + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "findByName");
    
    if (PQntuples(res.get()) == 0) return std::nullopt;
    
    User u;
    u.id = get_int64(res.get(), 0, 0);
    u.username = get_text(res.get(), 0, 1);
    u.saltHex = get_text(res.get(), 0, 2);
    u.hashHex = get_text(res.get(), 0, 3);
    u.admin = get_bool(res.get(), 0, 4);
    u.enabled = get_bool(res.get(), 0, 5);
    u.quota = get_int64(res.get(), 0, 6);
    return u;
}

std::optional<User> PostgresDatabase::findById(int64_t id) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string sql = "SELECT id, username, salt, hash, admin, enabled, quota "
                      "FROM users WHERE id = " + std::to_string(id);
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "findById");
    
    if (PQntuples(res.get()) == 0) return std::nullopt;
    
    User u;
    u.id = get_int64(res.get(), 0, 0);
    u.username = get_text(res.get(), 0, 1);
    u.saltHex = get_text(res.get(), 0, 2);
    u.hashHex = get_text(res.get(), 0, 3);
    u.admin = get_bool(res.get(), 0, 4);
    u.enabled = get_bool(res.get(), 0, 5);
    u.quota = get_int64(res.get(), 0, 6);
    return u;
}

void PostgresDatabase::setQuota(int64_t userId, int64_t quota) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string sql = "UPDATE users SET quota = " + std::to_string(quota) +
                      " WHERE id = " + std::to_string(userId);
    exec(sql.c_str());
}

void PostgresDatabase::createUser(const User& user) {
    std::lock_guard<std::mutex> lock(mu_);
    
    int admin = user.admin ? 1 : 0;
    int enabled = user.enabled ? 1 : 0;
    
    std::string escaped_username = escape_sql(user.username);
    std::string escaped_salt = escape_sql(user.saltHex);
    std::string escaped_hash = escape_sql(user.hashHex);
    
    std::string sql = "INSERT INTO users (username, salt, hash, admin, enabled) "
                      "VALUES ('" + escaped_username + "', '" + escaped_salt + 
                      "', '" + escaped_hash + "', " + std::to_string(admin) + 
                      ", " + std::to_string(enabled) + ")";
    exec(sql.c_str());
}

std::vector<User> PostgresDatabase::allUsers() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<User> out;
    PgResult res(conn_,
                 "SELECT id, username, salt, hash, admin, enabled, quota FROM users");
    check(conn_, res.get(), "allUsers");
    
    for (int i = 0; i < PQntuples(res.get()); i++) {
        User u;
        u.id = get_int64(res.get(), i, 0);
        u.username = get_text(res.get(), i, 1);
        u.saltHex = get_text(res.get(), i, 2);
        u.hashHex = get_text(res.get(), i, 3);
        u.admin = get_bool(res.get(), i, 4);
        u.enabled = get_bool(res.get(), i, 5);
        u.quota = get_int64(res.get(), i, 6);
        out.push_back(std::move(u));
    }
    return out;
}

int64_t PostgresDatabase::countUsers() {
    std::lock_guard<std::mutex> lock(mu_);
    PgResult res(conn_, "SELECT COUNT(*) FROM users");
    check(conn_, res.get(), "countUsers");
    if (PQntuples(res.get()) == 0) return 0;
    return get_int64(res.get(), 0, 0);
}

void PostgresDatabase::saveSession(const Session& session) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_token = escape_sql(session.token);
    
    std::string sql = "INSERT INTO sessions (token, user_id, created_at, expires_at) "
                      "VALUES ('" + escaped_token + "', " + std::to_string(session.userId) +
                      ", " + std::to_string(session.createdAt) + ", " +
                      std::to_string(session.expiresAt) + ") "
                      "ON CONFLICT (token) DO UPDATE SET "
                      "user_id = EXCLUDED.user_id, created_at = EXCLUDED.created_at, "
                      "expires_at = EXCLUDED.expires_at";
    exec(sql.c_str());
}

std::optional<Session> PostgresDatabase::findSession(const std::string& token) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_token = escape_sql(token);
    std::string sql = "SELECT token, user_id, created_at, expires_at "
                      "FROM sessions WHERE token = '" + escaped_token + "'";
    PgResult res(conn_, sql.c_str());
    check(conn_, res.get(), "findSession");
    
    if (PQntuples(res.get()) == 0) return std::nullopt;
    
    Session s;
    s.token = get_text(res.get(), 0, 0);
    s.userId = get_int64(res.get(), 0, 1);
    s.createdAt = get_double(res.get(), 0, 2);
    s.expiresAt = get_double(res.get(), 0, 3);
    return s;
}

void PostgresDatabase::deleteSession(const std::string& token) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string escaped_token = escape_sql(token);
    std::string sql = "DELETE FROM sessions WHERE token = '" + escaped_token + "'";
    exec(sql.c_str());
}

void PostgresDatabase::pruneSessions(double now) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string sql = "DELETE FROM sessions WHERE expires_at < " + std::to_string(now);
    exec(sql.c_str());
}

}  // namespace metafs::db
