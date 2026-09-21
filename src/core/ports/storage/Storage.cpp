#include "core/ports/storage/Storage.hpp"

namespace metafs::storage {

std::vector<uint8_t> Storage::readAll(const std::string& vol,
                                      const std::string& hash) {
    std::vector<uint8_t> out;
    auto stream = open(vol, hash);
    if (!stream) return out;
    int64_t size = stream->size();
    if (size > 0) out.reserve(static_cast<size_t>(size));
    uint8_t buf[65536];
    while (true) {
        int64_t n = stream->read(buf, sizeof(buf));
        if (n <= 0) break;
        out.insert(out.end(), buf, buf + n);
    }
    return out;
}

int64_t Storage::copyTo(const std::string& vol, const std::string& hash,
                        const std::function<void(const uint8_t*, int64_t)>& sink) {
    auto stream = open(vol, hash);
    if (!stream) return -1;
    int64_t total = 0;
    uint8_t buf[65536];
    while (true) {
        int64_t n = stream->read(buf, sizeof(buf));
        if (n <= 0) break;
        sink(buf, n);
        total += n;
    }
    return total;
}

} // namespace metafs::storage
