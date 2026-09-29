#pragma once

#include "core/ports/extract/TextProvider.hpp"

#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace extract {

// External-command text provider (personas P2 12: FTS beyond plain text):
// runs an admin-configured command per item and indexes its stdout.
// This is how OCR for scanned PDFs plugs in without a hard dependency —
// the admin points the command at pdftotext, an OCR wrapper, etc.
//
// The command template may contain:
//   %m  the item MIME type
//   %f  a path to a temp file with the item content
// Content is always available on stdin too. Example:
//   METAFS_TEXT_CMD='pdftotext %f -' (PDF)
class CommandTextProvider : public TextProvider {
public:
    CommandTextProvider(std::vector<std::string> mimePatterns,
                        std::string command);
    bool applies(const std::string& mime) const override;
    std::string text(const uint8_t* data, size_t size,
                     const std::string& mime) const override;

private:
    std::vector<std::string> mimePatterns_;
    std::string command_;
};

// Build from the METAFS_TEXT_CMD environment variable. Format:
//   <mime-pattern[,pattern...]>:<command>
// e.g. "application/pdf:pdftotext %f -" or
//      "application/pdf,image/*:ocr-wrapper %m %f".
// Returns nullptr when unset or malformed.
std::shared_ptr<TextProvider> textProviderFromEnv();

}  // namespace extract
}  // namespace metafs
