#pragma once

#include "core/ports/extract/TextProvider.hpp"

#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace extract {

// Strip HTML/XML markup from text: removes tags (and script/style
// blocks entirely), decodes the common entities, and collapses
// whitespace. Used to turn EPUB (X)HTML members into indexable text.
std::string stripHtml(const std::string& in);

// Wraps a TextProvider and strips HTML markup from its output.
class HtmlStrippingTextProvider : public TextProvider {
public:
    explicit HtmlStrippingTextProvider(std::shared_ptr<TextProvider> inner);
    bool applies(const std::string& mime) const override;
    std::string text(const uint8_t* data, size_t size,
                     const std::string& mime) const override;

private:
    std::shared_ptr<TextProvider> inner_;
};

// Zero-config PDF text extraction (milestone 7, US-23): shells out to
// pdftotext when it is installed — no linked dependency.
// METAFS_PDFTOTEXT overrides the command: a full template when it
// contains %f, otherwise a binary name. Returns nullptr when the
// command is not available.
std::shared_ptr<TextProvider> pdfTextProvider();

// EPUB text extraction (US-23): `unzip -p` over the (X)HTML members,
// tags stripped in-process. METAFS_UNZIP overrides the command the same
// way. Returns nullptr when the command is not available.
std::shared_ptr<TextProvider> epubTextProvider();

// Office documents (docx/xlsx/pptx, ODF): ZIP containers of XML, so
// the same unzip + tag-stripping pipeline as EPUB — full-text search
// covers word processing, spreadsheets and slides. METAFS_UNZIP
// overrides the command the same way. Returns nullptr when the command
// is not available.
std::shared_ptr<TextProvider> officeTextProvider();

// First provider whose applies() matches wins; the order is the
// construction order. An empty composite never applies.
class CompositeTextProvider : public TextProvider {
public:
    explicit CompositeTextProvider(
        std::vector<std::shared_ptr<TextProvider>> providers);
    bool applies(const std::string& mime) const override;
    std::string text(const uint8_t* data, size_t size,
                     const std::string& mime) const override;

private:
    std::vector<std::shared_ptr<TextProvider>> providers_;
};

// The default text provider chain: the admin-configured
// METAFS_TEXT_CMD provider first, then the built-in PDF and EPUB
// providers. Null entries are skipped; may return an empty composite.
std::shared_ptr<TextProvider> defaultTextProviders(
    std::shared_ptr<TextProvider> admin);

}  // namespace extract
}  // namespace metafs
