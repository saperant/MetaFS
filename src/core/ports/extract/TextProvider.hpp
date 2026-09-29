#pragma once

#include <cstdint>
#include <string>

namespace metafs {
namespace extract {

// Text provider port (personas P2 12: FTS beyond plain text): turns
// arbitrary item content into plain text for the full-text index.
// Adapters may shell out to external tools (pdftotext, OCR wrappers).
class TextProvider {
public:
    virtual ~TextProvider() = default;
    // Whether this provider handles the given MIME type.
    virtual bool applies(const std::string& mime) const = 0;
    // Extract plain text from the content bytes. Returns empty when the
    // content yields no text. Must not throw.
    virtual std::string text(const uint8_t* data, size_t size,
                             const std::string& mime) const = 0;
};

}  // namespace extract
}  // namespace metafs
