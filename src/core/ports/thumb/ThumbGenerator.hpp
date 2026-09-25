#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace metafs {
namespace thumb {

// A decoded raster image: 8-bit RGBA, row-major, width*height*4 bytes.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

// Port (Clean Architecture): image decoding and PNG encoding for thumbnail
// generation (spec handbook 9, handlers: `thumb.*` metadata keys).
// Implementations must not throw; decode/encode failures return false.
class ThumbGenerator {
public:
    virtual ~ThumbGenerator() = default;

    // True when this generator can decode the given mime type.
    virtual bool supports(const std::string& mime) const = 0;

    // Decode the encoded image into 8-bit RGBA. Returns false on unsupported
    // mime, malformed or truncated data.
    virtual bool decode(const uint8_t* data, size_t size,
                        const std::string& mime, Image& out) = 0;

    // Encode the RGBA image as a standard PNG (8-bit, color type 6).
    virtual bool encodePng(const Image& img, std::vector<uint8_t>& out) = 0;
};

}  // namespace thumb
}  // namespace metafs
