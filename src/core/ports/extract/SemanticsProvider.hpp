#pragma once
#include <cstdint>
#include <string>
#include "core/entities/Json.hpp"

namespace metafs {
namespace extract {

// Semantics provider port (personas P2 15, spec semantics.md/cloud.md):
// turns item content into semantic metadata (faces, objects, sentiments,
// ...) computed by an external service and stored under semantics.*.
class SemanticsProvider {
public:
    virtual ~SemanticsProvider() = default;

    // Whether this provider handles the given MIME type.
    virtual bool applies(const std::string& mime) const = 0;

    // Analyze the content bytes; returns a JSON object merged under
    // semantics.* (e.g. {"faces": [...], "objects": [...]}).
    // Returns null/empty when the content yields nothing. Must not throw.
    virtual Json analyze(const uint8_t* data, size_t size,
                         const std::string& mime) const = 0;
};

}  // namespace extract
}  // namespace metafs
