#pragma once

// Citation metadata interchange (milestone 7, Zotero study): translate an
// item's `citation.*` metadata (plus same-named top-level keys as a
// fallback) into CSL JSON or BibTeX. Pure functions over JSON — no ports,
// no vendors, usable by any consumer of the Access API.
//
// The `citation.*` object is provider-defined free-form JSON (see
// itemCite), so the mapping is tolerant: a field is picked from the first
// synonym that exists, and author strings in either "Family, Given" or
// "Given Family" form are parsed into CSL name objects.

#include "core/entities/Json.hpp"

#include <string>
#include <vector>

namespace metafs::citation {

// One CSL name: family/given, or a literal for unparsable names.
struct Name {
    std::string family;
    std::string given;
    std::string literal;
};

// Field synonyms checked in order, in `citation.<k>` first, then `<k>`.
std::string lookup(const Json& meta, const std::vector<std::string>& keys);

// Parse one author string: "Family, Given", "Given Family" or a single
// word; CSL objects ({family,given} / {literal}) pass through.
std::vector<Name> parseAuthors(const Json& authors);

// CSL JSON record for one item: id/type/title/author/issued/DOI/...
// Fields without a source are omitted; type defaults to article-journal.
Json cslRecord(const std::string& uid, const Json& meta);

// BibTeX entry for one item (@article{author2024, ...}).
std::string bibtex(const std::string& uid, const Json& meta);

// The entry key of a BibTeX record: <first-author-family><year>, with a
// uid-based fallback when no author is known.
std::string bibtexKey(const std::string& uid, const Json& meta);

}  // namespace metafs::citation
