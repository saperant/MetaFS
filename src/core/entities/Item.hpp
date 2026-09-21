#pragma once

#include "core/entities/Json.hpp"

#include <string>

namespace metafs {

// An item of a volume: free-definable JSON metadata (per Handbook
// fundamentals) with typed accessors for the system keys.
class Item {
public:
    Item() = default;
    explicit Item(Json meta) : meta_(std::move(meta)) {}

    const Json& meta() const { return meta_; }
    Json& meta() { return meta_; }
    void setMeta(Json m) { meta_ = std::move(m); }

    const std::string& uid() const { return uid_; }
    void setUid(std::string u) { uid_ = std::move(u); }

    std::string name() const { return meta_.get("name").asString(""); }
    std::string parent() const { return meta_.get("parent").asString("0"); }
    std::string type() const { return meta_.get("type").asString(""); }
    std::string hash() const { return meta_.get("hash").asString(""); }
    std::string mime() const { return meta_.get("mime").asString(""); }
    std::string owner() const { return meta_.get("owner").asString(""); }
    int64_t size() const { return meta_.get("size").asInt(0); }
    int64_t mode() const { return meta_.get("mode").asInt(0644); }
    int64_t version() const { return meta_.get("version").asInt(1); }
    bool isFolder() const { return type() == "folder"; }
    bool deleted() const { return deleted_; }
    void setDeleted(bool d) { deleted_ = d; }

    Json tags() const { return meta_.get("tags"); }
    void addTag(const std::string& tag) {
        Json t = meta_.get("tags");
        if (!t.isArray()) t = Json::makeArray();
        for (const auto& e : t.array())
            if (e.isString() && e.asString() == tag) return;
        t.push(tag);
        meta_.set("tags", t);
    }
    void removeTag(const std::string& tag) {
        Json t = meta_.get("tags");
        if (!t.isArray()) return;
        Json out = Json::makeArray();
        for (const auto& e : t.array())
            if (!(e.isString() && e.asString() == tag)) out.push(e);
        if (out.size() == 0)
            meta_.remove("tags");
        else
            meta_.set("tags", out);
    }
    void setTags(const std::vector<std::string>& tags) {
        Json out = Json::makeArray();
        for (const auto& t : tags) out.push(t);
        if (out.size() == 0)
            meta_.remove("tags");
        else
            meta_.set("tags", out);
    }

private:
    std::string uid_;
    Json meta_;
    bool deleted_ = false;
};

} // namespace metafs
