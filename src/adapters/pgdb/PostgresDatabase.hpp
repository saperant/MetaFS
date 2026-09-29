#pragma once

#include "core/ports/db/FtsRepository.hpp"
#include "core/ports/db/ItemRepository.hpp"
#include "core/ports/db/UserRepository.hpp"

#include <libpq-fe.h>

#include <map>
#include <mutex>
#include <string>

namespace metafs::db {

// PostgreSQL adapter for the Database API ports.
// One connection per database, used for multi-volume setups.
class PostgresDatabase : public ItemRepository,
                         public FtsRepository,
                         public UserRepository {
public:
    explicit PostgresDatabase(const std::string& connectionString);
    ~PostgresDatabase() override;

    PostgresDatabase(const PostgresDatabase&) = delete;
    PostgresDatabase& operator=(const PostgresDatabase&) = delete;

    // ---- ItemRepository ----
    bool volumeExists(const std::string& vol) override;
    std::vector<std::string> volumes() override;
    void createVolume(const std::string& vol, const std::string& uid,
                      int64_t ctime, int64_t ownerId) override;
    bool dropVolume(const std::string& vol) override;
    std::string volumeUid(const std::string& vol) override;
    int64_t volumeCtime(const std::string& vol) override;
    int64_t volumeOwner(const std::string& vol) override;

    void upsertItem(const std::string& vol, const Item& item) override;
    std::optional<Item> getItem(const std::string& vol,
                                const std::string& uid) override;
    void removeItem(const std::string& vol, const std::string& uid) override;
    std::vector<Item> allItems(const std::string& vol,
                              bool includeDeleted) override;
    int64_t countItems(const std::string& vol) override;
    // ---- volume sharing grants ----
    void addGrant(const std::string& vol, int64_t userId,
                  bool readWrite) override;
    bool removeGrant(const std::string& vol, int64_t userId) override;
    std::map<std::string, bool> volumeGrants(const std::string& vol) override;
    int volumeGrant(const std::string& vol, int64_t userId) override;
    // ---- per-key metadata indexes ----
    std::string createIndex(const std::string& vol,
                            const std::string& key) override;
    bool dropIndex(const std::string& vol, const std::string& key) override;
    std::vector<std::string> listIndexes(const std::string& vol) override;
    std::optional<std::vector<Item>> itemsByKey(
        const std::string& vol, const std::string& key,
        const std::string& value) override;
    // ---- saved searches ----
    bool saveSearch(const std::string& vol, int64_t userId,
                    const std::string& name, const std::string& query,
                    const std::string& sortKey, bool descending) override;
    bool deleteSearch(const std::string& vol, int64_t userId,
                      const std::string& name) override;
    std::map<std::string, std::string> volumeSearches(
        const std::string& vol) override;
    std::string getSearch(const std::string& vol, int64_t userId,
                          const std::string& name) override;

    // ---- FtsRepository ----
    void index(const std::string& vol, const std::string& uid,
               const std::vector<std::string>& words) override;
    void remove(const std::string& vol, const std::string& uid) override;
    std::vector<std::string> find(const std::string& vol,
                                  const std::string& word) override;
    int64_t wordCount(const std::string& vol) override;

    // ---- UserRepository ----
    std::optional<User> findByName(const std::string& username) override;
    std::optional<User> findById(int64_t id) override;
    void createUser(const User& user) override;
    void setQuota(int64_t userId, int64_t quota) override;
    std::vector<User> allUsers() override;
    int64_t countUsers() override;
    void saveSession(const Session& session) override;
    std::optional<Session> findSession(const std::string& token) override;
    void deleteSession(const std::string& token) override;
    void pruneSessions(double now) override;

private:
    void exec(const char* sql);
    PGconn* conn_ = nullptr;
    std::mutex mu_;
};

} // namespace metafs::db
