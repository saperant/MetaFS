#include "adapters/localstorage/LocalStorage.hpp"

#include "adapters/opensslcrypto/OpenSslCrypto.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace metafs::storage {

namespace {

class FileInputStream : public IInputStream {
public:
    explicit FileInputStream(const std::string& path) {
        f_ = std::fopen(path.c_str(), "rb");
    }
    ~FileInputStream() override {
        if (f_) std::fclose(f_);
    }
    int64_t read(uint8_t* buf, int64_t len) override {
        if (!f_ || len <= 0) return -1;
        size_t n = std::fread(buf, 1, static_cast<size_t>(len), f_);
        if (n == 0 && std::ferror(f_)) return -1;
        return static_cast<int64_t>(n);
    }
    int64_t size() const override {
        if (!f_) return -1;
        long pos = std::ftell(f_);
        std::fseek(f_, 0, SEEK_END);
        long end = std::ftell(f_);
        std::fseek(f_, pos, SEEK_SET);
        return end;
    }

private:
    std::FILE* f_ = nullptr;
};

void mkdirOne(const std::string& path, int mode) {
    if (::mkdir(path.c_str(), static_cast<mode_t>(mode)) != 0 &&
        errno != EEXIST) {
        throw std::runtime_error("cannot create directory " + path);
    }
}

} // namespace

LocalStorage::LocalStorage(std::string root) : root_(std::move(root)) {
    mkdirOne(root_, 0700);
}

std::string LocalStorage::objectPath(const std::string& vol,
                                     const std::string& hash) const {
    // root/<vol>/data/<h0h1>/<h2h3>/<hash>
    return root_ + "/" + vol + "/data/" + hash.substr(0, 2) + "/" +
           hash.substr(2, 2) + "/" + hash;
}

void LocalStorage::ensureDirs(const std::string& vol,
                              const std::string& hash) const {
    mkdirOne(root_ + "/" + vol, 0700);
    mkdirOne(root_ + "/" + vol + "/data", 0700);
    mkdirOne(root_ + "/" + vol + "/data/" + hash.substr(0, 2), 0700);
    mkdirOne(root_ + "/" + vol + "/data/" + hash.substr(0, 2) + "/" +
                  hash.substr(2, 2),
              0700);
}

std::string LocalStorage::put(const std::string& vol, const uint8_t* data,
                              int64_t size) {
    static crypto::OpenSslCrypto crypto;
    std::string hash = crypto.sha256Hex(data, static_cast<size_t>(size));
    std::string path = objectPath(vol, hash);
    if (exists(vol, hash)) return hash;  // dedup
    ensureDirs(vol, hash);
    // The tmp name must be unique per call: the FUSE daemon and the
    // server are multi-threaded, and two concurrent stores of the same
    // content would otherwise clobber each other's tmp file (the loser's
    // rename() then fails). list() skips non-hex names, so the suffix
    // stays invisible to fsck.
    static std::atomic<uint64_t> seq{0};
    std::string tmp = path + ".tmp." + std::to_string(::getpid()) + "." +
                      std::to_string(seq.fetch_add(1));
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) throw std::runtime_error("cannot write " + tmp);
    if (size > 0) std::fwrite(data, 1, static_cast<size_t>(size), f);
    std::fclose(f);
    ::chmod(tmp.c_str(), 0600);
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        ::unlink(tmp.c_str());
        throw std::runtime_error("cannot store object " + hash);
    }
    return hash;
}

std::unique_ptr<IInputStream> LocalStorage::open(const std::string& vol,
                                                  const std::string& hash) {
    if (hash.size() != 64) return nullptr;
    for (char c : hash)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return nullptr;
    std::string path = objectPath(vol, hash);
    auto s = std::make_unique<FileInputStream>(path);
    if (s->size() < 0) return nullptr;
    return s;
}

bool LocalStorage::exists(const std::string& vol, const std::string& hash) {
    struct stat st;
    return ::stat(objectPath(vol, hash).c_str(), &st) == 0;
}

bool LocalStorage::remove(const std::string& vol, const std::string& hash) {
    return ::unlink(objectPath(vol, hash).c_str()) == 0;
}

std::vector<std::string> LocalStorage::list(const std::string& vol) {
    // Walk root/<vol>/data/<h0h1>/<h2h3>/<hash>; only well-formed hex names
    // are content objects (`.tmp.*` partial writes are skipped).
    std::vector<std::string> out;
    std::string data = root_ + "/" + vol + "/data";
    DIR* level1 = ::opendir(data.c_str());
    if (!level1) return out;
    while (dirent* d1 = ::readdir(level1)) {
        std::string n1 = d1->d_name;
        if (n1.size() != 2) continue;
        DIR* level2 = ::opendir((data + "/" + n1).c_str());
        if (!level2) continue;
        while (dirent* d2 = ::readdir(level2)) {
            std::string n2 = d2->d_name;
            if (n2.size() != 2) continue;
            DIR* level3 = ::opendir((data + "/" + n1 + "/" + n2).c_str());
            if (!level3) continue;
            while (dirent* d3 = ::readdir(level3)) {
                std::string hash = d3->d_name;
                if (hash.size() != 64) continue;
                bool hex = true;
                for (char c : hash)
                    if (!((c >= '0' && c <= '9') ||
                          (c >= 'a' && c <= 'f'))) {
                        hex = false;
                        break;
                    }
                if (hex) out.push_back(hash);
            }
            ::closedir(level3);
        }
        ::closedir(level2);
    }
    ::closedir(level1);
    return out;
}

} // namespace metafs::storage
