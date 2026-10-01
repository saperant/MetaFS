#include "adapters/compress/ZlibCompressor.hpp"

#include "core/entities/Errors.hpp"

#ifdef METAFS_HAVE_ZLIB
#include <zlib.h>
#endif

namespace metafs {
namespace compress {

#ifdef METAFS_HAVE_ZLIB
namespace {

class ZlibCompressor : public Compressor {
public:
    std::vector<uint8_t> deflate(const uint8_t* data,
                                 size_t size) const override {
        uLongf out = compressBound(static_cast<uLong>(size));
        std::vector<uint8_t> buf(out);
        int rc = ::compress2(buf.data(), &out, data,
                             static_cast<uLong>(size), Z_BEST_COMPRESSION);
        if (rc != Z_OK) throw Error(Errc::Io, "zlib compress failed");
        buf.resize(out);
        return buf;
    }

    std::vector<uint8_t> inflate(const uint8_t* data,
                                 size_t size) const override {
        // zlib streams carry no uncompressed size, so grow the buffer
        // until the stream is consumed (archives are bounded by the
        // volume size, so this stays bounded).
        std::vector<uint8_t> out(64 * 1024);
        for (int attempt = 0; attempt < 20; ++attempt) {
            uLongf have = static_cast<uLongf>(out.size());
            int rc = ::uncompress(out.data(), &have, data,
                                  static_cast<uLong>(size));
            if (rc == Z_OK) {
                out.resize(have);
                return out;
            }
            if (rc != Z_BUF_ERROR) {
                throw Error(Errc::Io,
                            "zlib uncompress failed: corrupt archive?");
            }
            out.resize(out.size() * 4);
        }
        throw Error(Errc::Io, "zlib uncompress failed: output too large");
    }
};

}  // namespace

std::shared_ptr<Compressor> makeZlibCompressor() {
    return std::make_shared<ZlibCompressor>();
}

#else  // !METAFS_HAVE_ZLIB

std::shared_ptr<Compressor> makeZlibCompressor() {
    return nullptr;  // built without zlib: compression unavailable
}

#endif

}  // namespace compress
}  // namespace metafs
