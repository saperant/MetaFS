#pragma once

#include <string>
#include <vector>

namespace metafs::db {

// Full-text search index port (inverted word -> uid index).
class FtsRepository {
public:
    virtual ~FtsRepository() = default;

    virtual void index(const std::string& vol, const std::string& uid,
                       const std::vector<std::string>& words) = 0;
    virtual void remove(const std::string& vol, const std::string& uid) = 0;
    virtual std::vector<std::string> find(const std::string& vol,
                                         const std::string& word) = 0;
    virtual int64_t wordCount(const std::string& vol) = 0;
};

} // namespace metafs::db
