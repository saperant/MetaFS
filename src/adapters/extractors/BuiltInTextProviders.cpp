#include "adapters/extractors/BuiltInTextProviders.hpp"

#include "adapters/extractors/CommandTextProvider.hpp"

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace metafs {
namespace extract {
namespace {

char lowerChar(unsigned char c) { return static_cast<char>(std::tolower(c)); }

// case-insensitive comparison of in[from, from+n) against a lowercase
// literal
bool iEquals(const std::string& in, size_t from, const char* lower,
             size_t n) {
    if (in.size() < from + n) return false;
    for (size_t i = 0; i < n; ++i)
        if (lowerChar(static_cast<unsigned char>(in[from + i])) != lower[i])
            return false;
    return true;
}

void decodeEntities(std::string& out, const std::string& in, size_t pos,
                    size_t end) {
    // in[pos, end) is the entity body without '&' and ';'
    std::string ent = in.substr(pos, end - pos);
    if (ent == "amp") out += '&';
    else if (ent == "lt") out += '<';
    else if (ent == "gt") out += '>';
    else if (ent == "quot") out += '"';
    else if (ent == "apos") out += '\'';
    else if (ent == "nbsp") out += ' ';
    else if (!ent.empty() && ent[0] == '#') {
        // numeric: &#65; or &#x41;
        long code = 0;
        bool ok = false;
        if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) {
            if (ent.size() > 2) {
                code = std::strtol(ent.c_str() + 2, nullptr, 16);
                ok = code > 0 && code < 128;
            }
        } else if (ent.size() > 1) {
            code = std::strtol(ent.c_str() + 1, nullptr, 10);
            ok = code > 0 && code < 128;
        }
        if (ok) out += static_cast<char>(code);
    }
}

bool commandExists(const std::string& cmd) {
    if (cmd.empty()) return false;
    std::string probe = "command -v " + cmd + " >/dev/null 2>&1";
    return std::system(probe.c_str()) == 0;
}

std::string firstWord(const std::string& cmd) {
    auto pos = cmd.find_first_of(" \t");
    return pos == std::string::npos ? cmd : cmd.substr(0, pos);
}

std::string envOr(const char* name, const char* dflt) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string(dflt);
}

}  // namespace

std::string stripHtml(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    const size_t n = in.size();
    while (i < n) {
        char c = in[i];
        if (c == '<') {
            // tag name starts after '<' (skip optional '/')
            size_t namePos = i + 1;
            if (namePos < n && in[namePos] == '/') ++namePos;
            size_t nameEnd = namePos;
            while (nameEnd < n &&
                   std::isalnum(static_cast<unsigned char>(in[nameEnd])))
                ++nameEnd;
            std::string name = in.substr(namePos, nameEnd - namePos);
            for (char& nc : name)
                nc = lowerChar(static_cast<unsigned char>(nc));
            if (name == "script" || name == "style") {
                // skip the element entirely, including its closing tag
                size_t close = i + 1;
                size_t hit = std::string::npos;
                while ((close = in.find("</", close)) != std::string::npos) {
                    if (iEquals(in, close + 2, name.c_str(), name.size())) {
                        hit = close;
                        break;
                    }
                    close += 2;
                }
                if (hit == std::string::npos) break;
                size_t gt = in.find('>', hit);
                if (gt == std::string::npos) break;
                i = gt + 1;
                continue;
            }
            size_t gt = in.find('>', i);
            if (gt == std::string::npos) break;
            i = gt + 1;
            continue;
        }
        if (c == '&') {
            size_t semi = in.find(';', i);
            if (semi != std::string::npos && semi - i <= 10 && semi > i + 1) {
                decodeEntities(out, in, i + 1, semi);
                i = semi + 1;
                continue;
            }
        }
        out += c;
        ++i;
    }
    // collapse whitespace runs to single spaces
    std::string collapsed;
    collapsed.reserve(out.size());
    bool pendingSpace = false;
    for (char c : out) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            pendingSpace = !collapsed.empty();
        } else {
            if (pendingSpace) collapsed += ' ';
            pendingSpace = false;
            collapsed += c;
        }
    }
    return collapsed;
}

HtmlStrippingTextProvider::HtmlStrippingTextProvider(
    std::shared_ptr<TextProvider> inner)
    : inner_(std::move(inner)) {}

bool HtmlStrippingTextProvider::applies(const std::string& mime) const {
    return inner_ && inner_->applies(mime);
}

std::string HtmlStrippingTextProvider::text(const uint8_t* data, size_t size,
                                            const std::string& mime) const {
    if (!inner_) return "";
    return stripHtml(inner_->text(data, size, mime));
}

std::shared_ptr<TextProvider> pdfTextProvider() {
    // METAFS_PDFTOTEXT is a full command template when it contains %f,
    // otherwise a binary name (the pdftotext calling convention
    // "<binary> <input> -" is appended)
    std::string spec = envOr("METAFS_PDFTOTEXT", "pdftotext %f -");
    std::string tmpl =
        spec.find("%f") != std::string::npos ? spec : spec + " %f -";
    if (!commandExists(firstWord(spec))) return nullptr;
    return std::make_shared<CommandTextProvider>(
        std::vector<std::string>{"application/pdf"}, tmpl);
}

std::shared_ptr<TextProvider> epubTextProvider() {
    // METAFS_UNZIP is a full command template when it contains %f,
    // otherwise a binary name (the default prints every (X)HTML
    // member; tags are stripped in-process)
    std::string spec = envOr("METAFS_UNZIP", "unzip");
    if (spec.find("%f") == std::string::npos)
        spec += " -p %f '*.xhtml' '*.html' '*.htm'";
    if (!commandExists(firstWord(spec))) return nullptr;
    auto inner = std::make_shared<CommandTextProvider>(
        std::vector<std::string>{"application/epub+zip", "application/epub"},
        spec);
    return std::make_shared<HtmlStrippingTextProvider>(inner);
}

std::shared_ptr<TextProvider> officeTextProvider() {
    // every format is a zip of XML members; unzip prints them, the
    // wrapper strips the markup (shared strings for xlsx carry the
    // cell text; slides print in order)
    struct Spec {
        const char* mime;
        const char* members;
    };
    static const Spec kSpecs[] = {
        // Word (documents, macro-enabled documents, templates)
        {"application/vnd.openxmlformats-officedocument"
         ".wordprocessingml.document", "word/document.xml"},
        {"application/vnd.openxmlformats-officedocument"
         ".wordprocessingml.document.macroEnabled.12", "word/document.xml"},
        {"application/vnd.openxmlformats-officedocument"
         ".wordprocessingml.template", "word/document.xml"},
        // Excel (shared strings carry the cell text)
        {"application/vnd.openxmlformats-officedocument"
         ".spreadsheetml.sheet", "xl/sharedStrings.xml"},
        {"application/vnd.openxmlformats-officedocument"
         ".spreadsheetml.sheet.macroEnabled.12", "xl/sharedStrings.xml"},
        {"application/vnd.openxmlformats-officedocument"
         ".spreadsheetml.template", "xl/sharedStrings.xml"},
        // PowerPoint (slides print in order)
        {"application/vnd.openxmlformats-officedocument"
         ".presentationml.presentation", "ppt/slides/slide*.xml"},
        {"application/vnd.openxmlformats-officedocument"
         ".presentationml.presentation.macroEnabled.12",
         "ppt/slides/slide*.xml"},
        {"application/vnd.openxmlformats-officedocument"
         ".presentationml.template", "ppt/slides/slide*.xml"},
        // ODF family (content.xml; the Base database carries no
        // document text, so odb stays metadata-only)
        {"application/vnd.oasis.opendocument.text", "content.xml"},
        {"application/vnd.oasis.opendocument.text-template", "content.xml"},
        {"application/vnd.oasis.opendocument.spreadsheet", "content.xml"},
        {"application/vnd.oasis.opendocument.spreadsheet-template",
         "content.xml"},
        {"application/vnd.oasis.opendocument.presentation", "content.xml"},
        {"application/vnd.oasis.opendocument.presentation-template",
         "content.xml"},
        {"application/vnd.oasis.opendocument.graphics", "content.xml"},
        {"application/vnd.oasis.opendocument.graphics-template",
         "content.xml"},
        {"application/vnd.oasis.opendocument.formula", "content.xml"},
    };
    std::string cmd = envOr("METAFS_UNZIP", "unzip");
    bool fullTemplate = cmd.find("%f") != std::string::npos;
    if (!commandExists(firstWord(cmd))) return nullptr;
    std::vector<std::shared_ptr<TextProvider>> formats;
    for (const auto& spec : kSpecs) {
        std::string command = fullTemplate
                                  ? cmd
                                  : cmd + " -p %f '" + spec.members + "'";
        auto inner = std::make_shared<CommandTextProvider>(
            std::vector<std::string>{spec.mime}, command);
        formats.push_back(
            std::make_shared<HtmlStrippingTextProvider>(inner));
    }
    return std::make_shared<CompositeTextProvider>(std::move(formats));
}

CompositeTextProvider::CompositeTextProvider(
    std::vector<std::shared_ptr<TextProvider>> providers)
    : providers_(std::move(providers)) {}

bool CompositeTextProvider::applies(const std::string& mime) const {
    for (const auto& p : providers_)
        if (p && p->applies(mime)) return true;
    return false;
}

std::string CompositeTextProvider::text(const uint8_t* data, size_t size,
                                        const std::string& mime) const {
    for (const auto& p : providers_) {
        if (!p || !p->applies(mime)) continue;
        std::string out = p->text(data, size, mime);
        if (!out.empty()) return out;
        // an empty result is a miss: try the next provider (e.g. a
        // PDF with no text layer should not shadow an OCR fallback)
    }
    return "";
}

std::shared_ptr<TextProvider> defaultTextProviders(
    std::shared_ptr<TextProvider> admin) {
    std::vector<std::shared_ptr<TextProvider>> chain;
    if (admin) chain.push_back(std::move(admin));
    if (auto pdf = pdfTextProvider()) chain.push_back(pdf);
    if (auto epub = epubTextProvider()) chain.push_back(epub);
    if (auto office = officeTextProvider()) chain.push_back(office);
    return std::make_shared<CompositeTextProvider>(std::move(chain));
}

}  // namespace extract
}  // namespace metafs
