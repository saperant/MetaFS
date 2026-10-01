#include "core/citation/CitationFormat.hpp"

#include <cctype>
#include <map>
#include <set>

namespace metafs::citation {
namespace {

// ---- key lookup: citation.<k> wins over top-level <k> ---------------------

Json findField(const Json& meta, const std::string& key) {
    Json c = meta.getPath("citation." + key);
    if (!c.isNull()) return c;
    return meta.get(key);
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string firstNonEmpty(const Json& meta, const std::vector<std::string>& keys,
                          const std::string& dflt = "") {
    for (const auto& k : keys) {
        Json v = findField(meta, k);
        if (v.isString()) {
            std::string s = trim(v.asString());
            if (!s.empty()) return s;
        } else if (v.isNumber()) {
            return Json::numberToString(v.asNumber());
        }
    }
    return dflt;
}

Name parseName(const std::string& raw) {
    Name n;
    std::string s = trim(raw);
    if (s.empty()) return n;
    auto comma = s.find(',');
    if (comma != std::string::npos) {
        // "Family, Given"
        n.family = trim(s.substr(0, comma));
        n.given = trim(s.substr(comma + 1));
        return n;
    }
    auto sp = s.rfind(' ');
    if (sp != std::string::npos) {
        // "Given Family" (last space splits)
        n.given = trim(s.substr(0, sp));
        n.family = trim(s.substr(sp + 1));
        return n;
    }
    n.family = s;  // single word
    return n;
}

// CSL item type inference from the provider's free-form `type`/`itemType`.
std::string cslType(const Json& meta) {
    static const std::map<std::string, std::string> kSynonyms = {
        {"article", "article-journal"},
        {"journal", "article-journal"},
        {"journal-article", "article-journal"},
        {"journalarticle", "article-journal"},
        {"paper", "article-journal"},
        {"book", "book"},
        {"monograph", "book"},
        {"chapter", "chapter"},
        {"book-chapter", "chapter"},
        {"conference", "paper-conference"},
        {"inproceedings", "paper-conference"},
        {"proceedings-article", "paper-conference"},
        {"conference-paper", "paper-conference"},
        {"thesis", "thesis"},
        {"phdthesis", "thesis"},
        {"dissertation", "thesis"},
        {"report", "report"},
        {"techreport", "report"},
        {"webpage", "webpage"},
        {"web", "webpage"},
        {"online", "webpage"},
    };
    // CSL types a provider may already emit verbatim
    static const std::set<std::string> kCslTypes = {
        "article-journal", "article-magazine", "article-newspaper",
        "book", "chapter", "dataset", "figure", "manuscript",
        "paper-conference", "patent", "personal_communication", "report",
        "review", "speech", "thesis", "treaty", "webpage",
    };
    const std::string kDefault = "article-journal";
    std::string t = firstNonEmpty(meta, {"type", "itemType", "genre"});
    if (t.empty()) return kDefault;
    if (kCslTypes.count(t) > 0) return t;
    auto it = kSynonyms.find(t);
    return it == kSynonyms.end() ? kDefault : it->second;
}

// Publication year from `year`, or the leading digits of `date`/`issued`.
std::string pubYear(const Json& meta) {
    Json y = findField(meta, "year");
    if (y.isNumber()) return Json::numberToString(y.asNumber());
    if (y.isString()) {
        std::string s = trim(y.asString());
        if (!s.empty()) return s;
    }
    std::string d = firstNonEmpty(meta, {"date", "issued", "published"});
    size_t i = 0;
    while (i < d.size() && !std::isdigit(static_cast<unsigned char>(d[i])))
        ++i;
    std::string digits;
    while (i < d.size() && std::isdigit(static_cast<unsigned char>(d[i])))
        digits += d[i++];
    if (digits.size() >= 4) return digits.substr(0, 4);
    return "";
}

std::string bibType(const std::string& cslType) {
    if (cslType == "article-journal") return "article";
    if (cslType == "book") return "book";
    if (cslType == "chapter") return "incollection";
    if (cslType == "paper-conference") return "inproceedings";
    if (cslType == "thesis") return "phdthesis";
    if (cslType == "report") return "techreport";
    return "misc";
}

std::string sanitizeKey(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)))
            out += static_cast<char>(std::tolower(
                static_cast<unsigned char>(c)));
    }
    return out;
}

// Escape the characters BibTeX/LaTeX read structurally; values are wrapped
// in braces, so newlines also become spaces.
std::string bibEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '{':
        case '}':
        case '#':
        case '$':
        case '%':
        case '&':
        case '_': out += '\\'; out += c; break;
        case '\\': out += "\\textbackslash{}"; break;
        case '~': out += "\\textasciitilde{}"; break;
        case '^': out += "\\textasciicircum{}"; break;
        case '\n':
        case '\r': out += ' '; break;
        default: out += c;
        }
    }
    return out;
}

}  // namespace

std::string lookup(const Json& meta, const std::vector<std::string>& keys) {
    return firstNonEmpty(meta, keys);
}

std::vector<Name> parseAuthors(const Json& authors) {
    std::vector<Name> out;
    if (!authors.isArray()) return out;
    for (const auto& a : authors.array()) {
        if (a.isObject()) {
            Name n;
            n.family = a.get("family").asString("");
            n.given = a.get("given").asString("");
            n.literal = a.get("literal").asString("");
            if (!n.family.empty() || !n.literal.empty()) out.push_back(n);
        } else if (a.isString()) {
            Name n = parseName(a.asString());
            if (!n.family.empty()) out.push_back(n);
        }
    }
    return out;
}

Json cslRecord(const std::string& uid, const Json& meta) {
    Json rec = Json::makeObject();
    rec.set("id", uid);
    std::string type = cslType(meta);
    rec.set("type", type);
    std::string title = firstNonEmpty(meta, {"title"});
    if (title.empty()) title = meta.get("name").asString("");  // file name fallback
    if (!title.empty()) rec.set("title", title);

    Json authors = findField(meta, "authors");
    if (authors.isNull()) authors = findField(meta, "author");
    std::vector<Name> authorsParsed = parseAuthors(authors);
    if (!authorsParsed.empty()) {
        Json arr = Json::makeArray();
        for (const auto& n : authorsParsed) {
            Json o = Json::makeObject();
            if (!n.literal.empty()) {
                o.set("literal", n.literal);
            } else {
                o.set("family", n.family);
                if (!n.given.empty()) o.set("given", n.given);
            }
            arr.push(o);
        }
        rec.set("author", arr);
    }

    std::string year = pubYear(meta);
    if (!year.empty()) {
        Json issued = Json::makeObject();
        Json parts = Json::makeArray();
        Json y = Json::makeArray();
        y.push(year);
        parts.push(y);
        issued.set("date-parts", parts);
        rec.set("issued", issued);
    }

    struct Field {
        const char* cslKey;
        std::vector<std::string> keys;
    };
    static const std::vector<Field> kFields = {
        {"DOI", {"doi"}},
        {"URL", {"url", "link"}},
        {"ISBN", {"isbn"}},
        {"container-title", {"containerTitle", "container-title", "journal",
                            "journalName", "publication", "venue"}},
        {"volume", {"volume"}},
        {"issue", {"issue", "number"}},
        {"page", {"pages", "page"}},
        {"publisher", {"publisher"}},
        {"language", {"language"}},
    };
    for (const auto& f : kFields) {
        std::string v = firstNonEmpty(meta, f.keys);
        if (!v.empty()) rec.set(f.cslKey, v);
    }
    return rec;
}

std::string bibtexKey(const std::string& uid, const Json& meta) {
    std::string family;
    Json authors = findField(meta, "authors");
    if (authors.isNull()) authors = findField(meta, "author");
    std::vector<Name> names = parseAuthors(authors);
    if (!names.empty())
        family = names[0].literal.empty() ? names[0].family : names[0].literal;
    // no author (or a name with no ASCII alphanumerics): the uid keeps
    // the key unique and stable
    std::string base = sanitizeKey(family);
    if (base.empty()) return sanitizeKey(uid);
    return base + pubYear(meta);
}

std::string bibtex(const std::string& uid, const Json& meta) {
    std::string type = bibType(cslType(meta));
    std::string key = bibtexKey(uid, meta);
    std::string out = "@" + type + "{" + key + ",\n";

    auto field = [&](const std::string& bibKey, const std::string& value) {
        if (!value.empty())
            out += "  " + bibKey + " = {" + bibEscape(value) + "},\n";
    };

    Json csl = cslRecord(uid, meta);
    field("title", csl.get("title").asString(""));

    std::string authorsOut;
    Json cslAuthors = csl.get("author");
    if (cslAuthors.isArray()) {
        bool first = true;
        for (const auto& a : cslAuthors.array()) {
            if (!first) authorsOut += " and ";
            first = false;
            std::string lit = a.get("literal").asString("");
            if (!lit.empty()) {
                authorsOut += lit;
                continue;
            }
            std::string fam = a.get("family").asString("");
            std::string giv = a.get("given").asString("");
            authorsOut += fam;
            if (!giv.empty()) authorsOut += ", " + giv;
        }
    }
    field("author", authorsOut);
    field("year", pubYear(meta));
    // journal only applies to @article; books and proceedings carry the
    // venue in booktitle
    field("journal", type == "article"
                         ? csl.get("container-title").asString("")
                         : "");
    field("booktitle", type == "inproceedings" || type == "incollection"
                           ? csl.get("container-title").asString("")
                           : "");
    field("publisher", csl.get("publisher").asString(""));
    field("volume", csl.get("volume").asString(""));
    field("number", csl.get("issue").asString(""));
    field("pages", csl.get("page").asString(""));
    field("doi", csl.get("DOI").asString(""));
    field("url", csl.get("URL").asString(""));
    field("isbn", csl.get("ISBN").asString(""));
    // strip the trailing comma of the last field
    if (out.size() >= 2 && out.substr(out.size() - 2) == ",\n")
        out = out.substr(0, out.size() - 2) + "\n";
    out += "}\n";
    return out;
}

}  // namespace metafs::citation
