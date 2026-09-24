#pragma once

#include "core/entities/Json.hpp"

#include <string>
#include <vector>

namespace metafs {
namespace extract {

// Metadata extractor port (spec handbook 9: "a handler is a small program
// or function extracting more metadata"). Implementations live in the
// adapter layer; the core only sees this interface.
//
// An extractor inspects item content and returns a JSON *patch* object that
// is merged into the item metadata. Patches should write under a namespace
// owned by the extractor (e.g. "text.*", "image.*", "audio.*") so manually
// set metadata is never clobbered (spec quickreference: don't overwrite
// automatically extracted metadata; correct it aside).
class Extractor {
public:
    virtual ~Extractor() = default;

    // Unique extractor name (also the config key).
    virtual std::string name() const = 0;

    // Whether this extractor wants content of the given MIME type.
    virtual bool applies(const std::string& mime) const = 0;

    // Extract metadata from content. Returns a patch object (possibly
    // empty). Must not throw on malformed content; return an empty patch.
    virtual Json extract(const uint8_t* data, size_t size,
                         const std::string& mime) const = 0;
};

}  // namespace extract
}  // namespace metafs
