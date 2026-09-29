#pragma once

#include "core/ports/storage/Storage.hpp"

#include <string>

namespace metafs::storage {

// Local filesystem Storage adapter: content-addressed objects sharded by
// hash prefix (mirrors upstream /files/20/91/<uid> layout).
//   <root>/<vol>/data/<h0><h1>/<h2><h3>/<hash>   (0600)
class LocalStorage : public Storage {
public:
    explicit LocalStorage(std::string root);
    ~LocalStorage() override = default;

    std::string put(const std::string& vol, const uint8_t* data,
                    int64_t size) override;
    std::unique_ptr<IInputStream> open(const std::string& vol,
                                       const std::string& hash) override;
    bool exists(const std::string& vol, const std::string& hash) override;
    bool remove(const std::string& vol, const std::string& hash) override;
    std::vector<std::string> list(const std::string& vol) override;

    const std::string& root() const { return root_; }

private:
    std::string objectPath(const std::string& vol, const std::string& hash) const;
    void ensureDirs(const std::string& vol, const std::string& hash) const;

    std::string root_;
};

} // namespace metafs::storage
