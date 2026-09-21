#pragma once

#include "core/entities/Item.hpp"
#include "core/entities/Query.hpp"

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
};

} // namespace metafs::db
