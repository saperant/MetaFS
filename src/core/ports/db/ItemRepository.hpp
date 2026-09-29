#pragma once

#include "core/entities/Item.hpp"
#include "core/entities/Query.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace metafs::db {

// Database API port (Clean Architecture): item metadata persistence.
// Implementations: SQLite (default), PostgreSQL, MariaDB.
class ItemRepository {
public:
    virtual ~ItemRepository() = default;

    virtual bool volumeExists(const std::string& vol) = 0;
    virtual std::vector<std::string> volumes() = 0;
    virtual void createVolume(const std::string& vol, const std::string& uid,
                              int64_t ctime, int64_t ownerId) = 0;
    virtual bool dropVolume(const std::string& vol) = 0;
    virtual std::string volumeUid(const std::string& vol) = 0;
    virtual int64_t volumeCtime(const std::string& vol) = 0;
    virtual int64_t volumeOwner(const std::string& vol) = 0;

    virtual void upsertItem(const std::string& vol, const Item& item) = 0;
    virtual std::optional<Item> getItem(const std::string& vol,
                                       const std::string& uid) = 0;
    virtual void removeItem(const std::string& vol, const std::string& uid) = 0;

    // All non-deleted items of a volume (deleted ones included when
    // includeDeleted = true). Used by the query engine and fsck.
    virtual std::vector<Item> allItems(const std::string& vol,
                                      bool includeDeleted) = 0;

    virtual int64_t countItems(const std::string& vol) = 0;

    // ---- volume sharing grants (security plan §8) ----
    // A grant lets a user read ("read") or also write ("readwrite") a
    // volume they do not own. Only the volume owner or an admin grants;
    // grants are per (volume, user).
    virtual void addGrant(const std::string& vol, int64_t userId,
                          bool readWrite) = 0;
    virtual bool removeGrant(const std::string& vol, int64_t userId) = 0;
    // All grants of a volume: username -> readWrite flag.
    virtual std::map<std::string, bool> volumeGrants(const std::string& vol) = 0;
    // The grant for one user: 0 = none, 1 = read, 2 = read+write.
    virtual int volumeGrant(const std::string& vol, int64_t userId) = 0;

    // ---- per-key metadata indexes (personas P2 13) ----
    // Create an index on a metadata key (dot paths allowed). Index names
    // are scoped per volume: idx_<vol>_<sanitized key>. Returns the index
    // name. Implementations without index support throw.
    virtual std::string createIndex(const std::string& vol,
                                    const std::string& key) = 0;
    // Drop an index created by createIndex. Returns false if absent.
    virtual bool dropIndex(const std::string& vol,
                           const std::string& key) = 0;
    // Keys indexed for a volume (the metadata keys, not index names).
    virtual std::vector<std::string> listIndexes(const std::string& vol) = 0;
    // Fast path for single-key equality lookups. Returns nullopt when the
    // adapter has no index for the key (caller falls back to a scan).
    virtual std::optional<std::vector<Item>> itemsByKey(
        const std::string& vol, const std::string& key,
        const std::string& value) = 0;

    // ---- saved searches / smart folders (personas P2 14) ----
    // Upsert a named query for a user on a volume. Returns false when a
    // different user already owns the name.
    virtual bool saveSearch(const std::string& vol, int64_t userId,
                            const std::string& name, const std::string& query,
                            const std::string& sortKey, bool descending) = 0;
    // Delete a saved search; false when absent or owned by someone else.
    virtual bool deleteSearch(const std::string& vol, int64_t userId,
                              const std::string& name) = 0;
    // All saved searches of a volume: name -> query JSON text.
    virtual std::map<std::string, std::string> volumeSearches(
        const std::string& vol) = 0;
    // One saved search: query JSON text, or empty when absent.
    virtual std::string getSearch(const std::string& vol, int64_t userId,
                                  const std::string& name) = 0;
};

} // namespace metafs::db
