#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace metafs {
namespace thumb {

// Poster provider port (personas P3: video poster frames): turns
// non-image item content (video) into an encoded still image (PNG) for
// thumbnail generation. Adapters may shell out to external tools
// (ffmpeg).
class PosterProvider {
public:
    virtual ~PosterProvider() = default;

    // Whether this provider handles the given MIME type.
    virtual bool applies(const std::string& mime) const = 0;

    // Extract a still frame as encoded PNG bytes. Returns empty when
    // no frame could be extracted. Must not throw.
    virtual std::vector<uint8_t> poster(const uint8_t* data, size_t size,
                                       const std::string& mime) const = 0;
};

}  // namespace thumb
}  // namespace metafs
