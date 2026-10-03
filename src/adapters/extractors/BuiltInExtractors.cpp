#include "adapters/extractors/BuiltInExtractors.hpp"

#include "core/entities/Json.hpp"

#ifdef METAFS_HAVE_ZLIB
#include <zlib.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

namespace metafs {
namespace extract {
namespace {

std::string lower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> splitWords(const std::string& text) {
    std::vector<std::string> words;
    std::string cur;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                words.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) words.push_back(cur);
    return words;
}

// Case-insensitive substring search.
size_t findCI(const std::string& haystack, const std::string& needle,
              size_t from = 0) {
    if (needle.empty()) return from;
    if (haystack.size() < needle.size()) return std::string::npos;
    std::string h = lower(haystack);
    std::string n = lower(needle);
    return h.find(n, from);
}

// zlib inflate into a string. windowBits 15 = zlib stream (PNG zTXt),
// -15 = raw deflate (zip members). Fails (false) when built without
// zlib, on corrupt input, or past the 16 MiB output cap.
bool zlibInflate(const uint8_t* d, size_t n, int windowBits,
                 std::string& out) {
#ifdef METAFS_HAVE_ZLIB
    z_stream zs{};
    zs.next_in = const_cast<Bytef*>(d);
    zs.avail_in = static_cast<uInt>(n);
    if (inflateInit2(&zs, windowBits) != Z_OK) return false;
    std::vector<char> buf(64 * 1024);
    bool ok = false;
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
        zs.next_out = reinterpret_cast<Bytef*>(buf.data());
        zs.avail_out = static_cast<uInt>(buf.size());
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) break;
        out.append(buf.data(), buf.size() - zs.avail_out);
        if (out.size() > 16u * 1024 * 1024) break;
        if (rc == Z_OK && zs.avail_out != 0) break;  // needs more input
    }
    ok = rc == Z_STREAM_END;
    inflateEnd(&zs);
    return ok;
#else
    (void)d;
    (void)n;
    (void)windowBits;
    (void)out;
    return false;
#endif
}

// XML entity decoding for the handful of entities that appear in
// document metadata.
std::string xmlUnescape(std::string s) {
    auto rep = [&](const std::string& a, const std::string& b) {
        size_t p;
        while ((p = s.find(a)) != std::string::npos) s.replace(p, a.size(), b);
    };
    rep("&amp;", "&");
    rep("&lt;", "<");
    rep("&gt;", ">");
    rep("&quot;", "\"");
    rep("&apos;", "'");
    return s;
}

// Text statistics shared by the plain-text and html extractors.
void addTextStats(Json& patch, const std::string& text, const char* prefix) {
    std::string p = prefix;
    std::vector<std::string> words = splitWords(text);
    std::set<std::string> unique;
    for (auto& w : words) unique.insert(lower(w));
    int64_t lines = 0;
    for (char c : text)
        if (c == '\n') ++lines;
    if (!text.empty() && text.back() != '\n') ++lines;
    patch.set(p + "chars", static_cast<double>(text.size()));
    patch.set(p + "words", static_cast<double>(words.size()));
    patch.set(p + "unique_words", static_cast<double>(unique.size()));
    patch.set(p + "lines", static_cast<double>(lines));
}

class TextExtractor : public Extractor {
public:
    std::string name() const override { return "text"; }

    bool applies(const std::string& mime) const override {
        static const char* kMimes[] = {"text/plain",   "text/markdown",
                                       "text/csv",     "application/json",
                                       "text/css",     "text/xml",
                                       "text/x-python"};
        for (const char* m : kMimes)
            if (mime == m) return true;
        return false;
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        std::string text(reinterpret_cast<const char*>(data), size);
        addTextStats(patch, text, "");
        return patch;
    }
};

class HtmlExtractor : public Extractor {
public:
    std::string name() const override { return "html"; }

    bool applies(const std::string& mime) const override {
        return mime == "text/html" || mime == "application/xhtml+xml";
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        std::string raw(reinterpret_cast<const char*>(data), size);

        // <title>...</title>
        size_t t0 = findCI(raw, "<title");
        if (t0 != std::string::npos) {
            size_t gt = raw.find('>', t0);
            size_t t1 = findCI(raw, "</title", t0);
            if (gt != std::string::npos && t1 != std::string::npos &&
                gt + 1 < t1) {
                patch.set("title", trim(raw.substr(gt + 1, t1 - gt - 1)));
            }
        }

        // strip script/style blocks, then tags
        std::string text = raw;
        for (const char* block : {"<script", "<style"}) {
            size_t pos = 0;
            std::string openTag = block;
            std::string closeTag = std::string("</") + (block + 1) + ">";
            while ((pos = findCI(text, openTag, pos)) != std::string::npos) {
                size_t end = findCI(text, closeTag, pos);
                if (end == std::string::npos) {
                    text.erase(pos);
                    break;
                }
                size_t closeGt = text.find('>', end);
                size_t stop = closeGt == std::string::npos ? end : closeGt + 1;
                text.erase(pos, stop - pos);
            }
        }
        std::string stripped;
        bool inTag = false;
        for (char c : text) {
            if (c == '<') {
                inTag = true;
                stripped.push_back(' ');  // word boundary at the tag
            } else if (c == '>') {
                inTag = false;
            } else if (!inTag) {
                stripped.push_back(c);
            }
        }
        addTextStats(patch, stripped, "text.");

        // link count (href= occurrences)
        size_t links = 0;
        size_t pos = 0;
        while ((pos = findCI(raw, "href=", pos)) != std::string::npos) {
            ++links;
            pos += 5;
        }
        patch.set("links", static_cast<double>(links));
        return patch;
    }
};

class ImageExtractor : public Extractor {
public:
    std::string name() const override { return "image"; }

    bool applies(const std::string& mime) const override {
        return mime == "image/jpeg" || mime == "image/png" ||
               mime == "image/gif" || mime == "image/webp";
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        Json patch = Json::makeObject();
        int64_t w = 0;
        int64_t h = 0;
        if (mime == "image/png" && !pngDims(data, size, w, h)) return patch;
        if (mime == "image/gif" && !gifDims(data, size, w, h)) return patch;
        if (mime == "image/jpeg" && !jpegDims(data, size, w, h)) return patch;
        if (mime == "image/webp" && !webpDims(data, size, w, h)) return patch;
        if (w <= 0 || h <= 0) return patch;
        patch.set("width", static_cast<double>(w));
        patch.set("height", static_cast<double>(h));
        patch.set("megapixels",
                  (static_cast<double>(w) * static_cast<double>(h)) / 1000000.0);
        if (mime == "image/jpeg") jpegExif(data, size, patch);
        if (mime == "image/png") pngText(data, size, patch);
        return patch;
    }

private:
    static bool pngDims(const uint8_t* d, size_t n, int64_t& w, int64_t& h) {
        static const uint8_t sig[8] = {0x89, 0x50, 0x4E, 0x47,
                                       0x0D, 0x0A, 0x1A, 0x0A};
        if (n < 24 || std::memcmp(d, sig, 8) != 0) return false;
        w = (int64_t(d[16]) << 24) | (int64_t(d[17]) << 16) |
            (int64_t(d[18]) << 8) | int64_t(d[19]);
        h = (int64_t(d[20]) << 24) | (int64_t(d[21]) << 16) |
            (int64_t(d[22]) << 8) | int64_t(d[23]);
        return true;
    }

    static bool gifDims(const uint8_t* d, size_t n, int64_t& w, int64_t& h) {
        if (n < 10 || std::memcmp(d, "GIF8", 4) != 0) return false;
        w = int64_t(d[6]) | (int64_t(d[7]) << 8);
        h = int64_t(d[8]) | (int64_t(d[9]) << 8);
        return true;
    }

    static uint32_t rd16(const uint8_t* p, bool le) {
        return le ? (uint32_t(p[0]) | (uint32_t(p[1]) << 8))
                  : ((uint32_t(p[0]) << 8) | uint32_t(p[1]));
    }

    static uint32_t rd32(const uint8_t* p, bool le) {
        return le ? (uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
                          (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24))
                  : ((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
                     (uint32_t(p[2]) << 8) | uint32_t(p[3]));
    }

    static void jpegExif(const uint8_t* d, size_t n, Json& patch) {
        size_t pos = 2;
        while (pos + 3 < n) {
            if (d[pos] != 0xFF) return;
            uint8_t marker = d[pos + 1];
            if (marker == 0xFF) {
                ++pos;
                continue;
            }
            if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) ||
                marker == 0x01) {
                pos += 2;
                continue;
            }
            if (marker == 0xD9) return;
            size_t len = (size_t(d[pos + 2]) << 8) | size_t(d[pos + 3]);
            if (len < 2 || pos + 2 + len > n) return;
            if (marker == 0xDA) return;  // SOS: image data follows
            if (marker == 0xE1 && pos + 4 + 6 <= n && len >= 8) {
                size_t payload = len - 2;
                if (pos + 4 + payload > n) payload = n - (pos + 4);
                if (std::memcmp(d + pos + 4, "Exif\0\0", 6) == 0) {
                    if (payload > 6) parseExif(d + pos + 10, payload - 6, patch);
                } else if (std::memcmp(d + pos + 4,
                                       "http://ns.adobe.com/xap/1.0/\0", 29) ==
                           0) {
                    jpegXmp(d + pos + 4 + 29, payload - 29, patch);
                }
            }
            pos += 2 + len;
        }
    }

    // PNG text keywords (tEXt/zTXt/iTXt) to the same image.* keys the
    // EXIF side uses.
    static void pngKeyword(Json& patch, const std::string& key,
                           const std::string& val) {
        if (val.empty()) return;
        if (key == "Title") patch.set("title", val);
        else if (key == "Author") patch.set("artist", val);
        else if (key == "Description") patch.set("description", val);
        else if (key == "Copyright") patch.set("copyright", val);
        else if (key == "Software") patch.set("software", val);
    }

    // PNG tEXt/zTXt/iTXt chunks (RFC 2083): zTXt text and compressed
    // iTXt text are zlib streams.
    static void pngText(const uint8_t* d, size_t n, Json& patch) {
        if (n < 8) return;
        size_t pos = 8;  // signature
        while (pos + 8 <= n) {
            uint32_t len = (uint32_t(d[pos]) << 24) | (uint32_t(d[pos + 1]) << 16) |
                           (uint32_t(d[pos + 2]) << 8) | uint32_t(d[pos + 3]);
            const uint8_t* type = d + pos + 4;
            if (pos + 8 + len > n) return;
            const uint8_t* chunk = d + pos + 8;
            if (std::memcmp(type, "tEXt", 4) == 0) {
                const uint8_t* nul =
                    static_cast<const uint8_t*>(std::memchr(chunk, 0, len));
                if (nul && nul > chunk) {
                    std::string key(reinterpret_cast<const char*>(chunk),
                                    static_cast<size_t>(nul - chunk));
                    std::string val(reinterpret_cast<const char*>(nul + 1),
                                    len - static_cast<size_t>(nul - chunk) - 1);
                    pngKeyword(patch, key, val);
                }
            } else if (std::memcmp(type, "zTXt", 4) == 0) {
                // keyword\0 compression_method zlib-stream
                const uint8_t* nul =
                    static_cast<const uint8_t*>(std::memchr(chunk, 0, len));
                if (nul && nul > chunk && nul + 2 <= chunk + len &&
                    nul[1] == 0) {
                    std::string key(reinterpret_cast<const char*>(chunk),
                                    static_cast<size_t>(nul - chunk));
                    const uint8_t* z = nul + 2;
                    std::string val;
                    if (z <= chunk + len &&
                        zlibInflate(z, static_cast<size_t>(chunk + len - z),
                                    15, val))
                        pngKeyword(patch, key, val);
                }
            } else if (std::memcmp(type, "iTXt", 4) == 0) {
                // keyword\0 compression_flag compression_method
                // language\0 translated_keyword\0 utf-8 text
                const uint8_t* nul =
                    static_cast<const uint8_t*>(std::memchr(chunk, 0, len));
                if (nul && nul > chunk && nul + 3 <= chunk + len) {
                    std::string key(reinterpret_cast<const char*>(chunk),
                                    static_cast<size_t>(nul - chunk));
                    bool compressed = nul[1] == 1 && nul[2] == 0;
                    const uint8_t* lang = nul + 3;
                    const uint8_t* langEnd = static_cast<const uint8_t*>(
                        std::memchr(lang, 0, static_cast<size_t>(chunk + len - lang)));
                    if (langEnd) {
                        const uint8_t* tr = langEnd + 1;
                        const uint8_t* trEnd = static_cast<const uint8_t*>(
                            std::memchr(tr, 0, static_cast<size_t>(chunk + len - tr)));
                        if (trEnd && trEnd + 1 <= chunk + len) {
                            const uint8_t* text = trEnd + 1;
                            size_t textLen =
                                static_cast<size_t>(chunk + len - text);
                            std::string val;
                            if (compressed)
                                zlibInflate(text, textLen, 15, val);
                            else
                                val.assign(reinterpret_cast<const char*>(text),
                                           textLen);
                            pngKeyword(patch, key, val);
                        }
                    }
                }
            } else if (std::memcmp(type, "IEND", 4) == 0) {
                return;
            }
            pos += 8 + len + 4;  // header + data + CRC
        }
    }

    // The first rdf:li value inside an XMP element, e.g.
    // <dc:title><rdf:Alt><rdf:li xml:lang="x-default">V</rdf:li>
    static std::string xmpValue(const std::string& xml, const char* tag) {
        std::string open = std::string("<") + tag;
        size_t e = xml.find(open);
        if (e == std::string::npos) return "";
        size_t li = xml.find("<rdf:li", e);
        size_t close = xml.find(std::string("</") + tag + ">", e);
        if (close == std::string::npos) return "";
        if (li == std::string::npos || li > close) {
            // plain element content: <tag>value</tag>
            size_t gt = xml.find('>', e);
            if (gt == std::string::npos || gt > close) return "";
            std::string v = xml.substr(gt + 1, close - gt - 1);
            return v;
        }
        size_t liGt = xml.find('>', li);
        if (liGt == std::string::npos || liGt > close) return "";
        size_t liEnd = xml.find("</rdf:li>", liGt);
        if (liEnd == std::string::npos || liEnd > close) return "";
        std::string v = xml.substr(liGt + 1, liEnd - liGt - 1);
        return v;
    }

    static std::string trimmed(std::string s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return "";
        size_t e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    }

    // XMP (APP1 "http://ns.adobe.com/xap/1.0/"): the common Dublin Core
    // fields. A full RDF/XML parser is not worth the weight here.
    static void jpegXmp(const uint8_t* d, size_t n, Json& patch) {
        std::string xml(reinterpret_cast<const char*>(d), n);
        std::string v;
        v = trimmed(xmlUnescape(xmpValue(xml, "dc:title")));
        if (!v.empty()) patch.set("title", v);
        v = trimmed(xmlUnescape(xmpValue(xml, "dc:description")));
        if (!v.empty()) patch.set("description", v);
        v = trimmed(xmlUnescape(xmpValue(xml, "dc:creator")));
        if (!v.empty()) patch.set("artist", v);
        v = trimmed(xmlUnescape(xmpValue(xml, "xmp:CreatorTool")));
        if (!v.empty()) patch.set("creator_tool", v);
    }

    // EXIF value types: element size in bytes by field type
    static size_t exifTypeSize(uint16_t type) {
        switch (type) {
            case 1: case 2: case 6: case 7: return 1;  // BYTE ASCII SBYTE UNDEF
            case 3: case 8: return 2;                  // SHORT SSHORT
            case 4: case 9: case 11: return 4;        // LONG SLONG FLOAT
            case 5: case 10: case 12: return 8;      // RATIONAL SRATIONAL DOUBLE
            default: return 0;
        }
    }

    static std::string exifAscii(const uint8_t* v, uint32_t count) {
        std::string s(reinterpret_cast<const char*>(v), count);
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }

    static double exifRational(const uint8_t* p, bool le) {
        uint32_t num = rd32(p, le);
        uint32_t den = rd32(p + 4, le);
        if (den == 0) return 0.0;
        return static_cast<double>(num) / static_cast<double>(den);
    }

    static double exifShort(const uint8_t* v, bool le) {
        return static_cast<double>(rd16(v, le));
    }

    // degrees/minutes/seconds (three RATIONALs) to decimal degrees
    static double exifDms(const uint8_t* v, bool le) {
        return exifRational(v, le) + exifRational(v + 8, le) / 60.0 +
               exifRational(v + 16, le) / 3600.0;
    }

    static void exifDateTime(const uint8_t* v, uint32_t count,
                             Json& patch) {
        std::string dt(reinterpret_cast<const char*>(v), count);
        while (!dt.empty() && dt.back() == '\0') dt.pop_back();
        struct tm tmv {};
        if (!dt.empty() &&
            strptime(dt.c_str(), "%Y:%m:%d %H:%M:%S", &tmv) != nullptr) {
            time_t epoch = ::timegm(&tmv);
            if (epoch >= 0)
                patch.set("mtime", static_cast<double>(epoch));
        }
    }

    // kind: 0 = IFD0, 1 = Exif IFD, 2 = GPS IFD
    static void walkIfd(const uint8_t* t, size_t n, bool le, uint32_t off,
                        int kind, Json& patch, Json& gps) {
        if (off + 2 > n) return;
        uint32_t count = rd16(t + off, le);
        if (off + 2 + count * 12u > n) return;
        char latRef = 'N', lonRef = 'E';
        double lat = 0, lon = 0, alt = 0;
        bool haveLat = false, haveLon = false, haveAlt = false, belowSea = false;
        for (uint32_t i = 0; i < count && off + 2 + (i + 1) * 12u <= n; ++i) {
            const uint8_t* e = t + off + 2 + i * 12u;
            uint16_t tag = static_cast<uint16_t>(rd16(e, le));
            uint16_t type = static_cast<uint16_t>(rd16(e + 2, le));
            uint32_t cnt = rd32(e + 4, le);
            size_t tsz = exifTypeSize(type);
            if (tsz == 0 || cnt == 0 || cnt > n) continue;
            size_t total = tsz * cnt;
            const uint8_t* v = e + 8;
            if (total > 4) {
                uint32_t valOff = rd32(e + 8, le);
                if (valOff + total > n) continue;
                v = t + valOff;
            }
            if (kind == 0) {
                if (tag == 0x010F && type == 2)
                    patch.set("make", exifAscii(v, cnt));
                else if (tag == 0x0110 && type == 2)
                    patch.set("model", exifAscii(v, cnt));
                else if (tag == 0x0131 && type == 2)
                    patch.set("software", exifAscii(v, cnt));
                else if (tag == 0x013B && type == 2)
                    patch.set("artist", exifAscii(v, cnt));
                else if (tag == 0x0112 && type == 3)
                    patch.set("orientation", exifShort(v, le));
                else if (tag == 0x8769 && type == 4)
                    walkIfd(t, n, le, rd32(e + 8, le), 1, patch, gps);
                else if (tag == 0x8825 && type == 4)
                    walkIfd(t, n, le, rd32(e + 8, le), 2, patch, gps);
            } else if (kind == 1) {
                if (tag == 0x9003 && type == 2 && cnt <= 20)
                    exifDateTime(v, cnt, patch);
                else if (tag == 0x8827 && type == 3)
                    patch.set("iso", exifShort(v, le));
                else if (tag == 0x829A && type == 5)
                    patch.set("exposure_time", exifRational(v, le));
                else if (tag == 0x829D && type == 5)
                    patch.set("f_number", exifRational(v, le));
                else if (tag == 0x920A && type == 5)
                    patch.set("focal_length", exifRational(v, le));
                else if (tag == 0xA405 && type == 3)
                    patch.set("focal_length_35mm", exifShort(v, le));
            } else {  // GPS IFD
                if (tag == 0x0001 && type == 2 && cnt >= 1)
                    latRef = static_cast<char>(v[0]);
                else if (tag == 0x0002 && type == 5 && cnt == 3) {
                    lat = exifDms(v, le);
                    haveLat = true;
                } else if (tag == 0x0003 && type == 2 && cnt >= 1) {
                    lonRef = static_cast<char>(v[0]);
                } else if (tag == 0x0004 && type == 5 && cnt == 3) {
                    lon = exifDms(v, le);
                    haveLon = true;
                } else if (tag == 0x0005 && type == 1 && cnt >= 1) {
                    belowSea = v[0] != 0;
                } else if (tag == 0x0006 && type == 5 && cnt == 1) {
                    alt = exifRational(v, le);
                    haveAlt = true;
                }
            }
        }
        if (kind != 2) return;
        if (haveLat) gps.set("latitude", latRef == 'S' ? -lat : lat);
        if (haveLon) gps.set("longitude", lonRef == 'W' ? -lon : lon);
        if (haveAlt) gps.set("altitude", belowSea ? -alt : alt);
    }

    static void parseExif(const uint8_t* t, size_t n, Json& patch) {
        if (n < 8) return;
        bool le;
        if (t[0] == 'I' && t[1] == 'I')
            le = true;
        else if (t[0] == 'M' && t[1] == 'M')
            le = false;
        else
            return;
        if (rd16(t + 2, le) != 0x2A) return;
        Json gps = Json::makeObject();
        walkIfd(t, n, le, rd32(t + 4, le), 0, patch, gps);
        if (gps.contains("latitude") || gps.contains("longitude") ||
            gps.contains("altitude"))
            patch.set("gps", gps);
    }

    static bool webpDims(const uint8_t* d, size_t n, int64_t& w, int64_t& h) {
        if (n < 30 || std::memcmp(d, "RIFF", 4) != 0 ||
            std::memcmp(d + 8, "WEBP", 4) != 0)
            return false;
        if (std::memcmp(d + 12, "VP8L", 4) == 0 && d[20] == 0x2F) {
            uint32_t bits = static_cast<uint32_t>(d[21]) |
                            (static_cast<uint32_t>(d[22]) << 8) |
                            (static_cast<uint32_t>(d[23]) << 16);
            w = static_cast<int64_t>(bits & 0x3FFF) + 1;
            h = static_cast<int64_t>((bits >> 14) & 0x3FFF) + 1;
            return true;
        }
        if (std::memcmp(d + 12, "VP8 ", 4) == 0 && n >= 30) {
            const uint8_t* f = d + 20;
            if (f[3] != 0x9D || f[4] != 0x01 || f[5] != 0x2A) return false;
            w = static_cast<int64_t>(f[6]) |
                ((static_cast<int64_t>(f[7]) & 0x3F) << 8);
            h = static_cast<int64_t>(f[8]) | (static_cast<int64_t>(f[9]) << 8);
            return true;
        }
        if (std::memcmp(d + 12, "VP8X", 4) == 0 && n >= 30) {
            w = static_cast<int64_t>(d[24]) |
                (static_cast<int64_t>(d[25]) << 8) |
                (static_cast<int64_t>(d[26]) << 16);
            h = static_cast<int64_t>(d[27]) |
                (static_cast<int64_t>(d[28]) << 8) |
                (static_cast<int64_t>(d[29]) << 16);
            return w > 0 || h > 0;
        }
        return false;
    }

    static bool jpegDims(const uint8_t* d, size_t n, int64_t& w, int64_t& h) {
        if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
        size_t pos = 2;
        while (pos + 3 < n) {
            if (d[pos] != 0xFF) return false;
            uint8_t marker = d[pos + 1];
            if (marker == 0xFF) {  // fill bytes
                ++pos;
                continue;
            }
            if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) ||
                marker == 0x01) {
                pos += 2;
                continue;
            }
            if (marker == 0xD9) return false;  // EOI without SOF
            size_t len = (size_t(d[pos + 2]) << 8) | size_t(d[pos + 3]);
            if (len < 2 || pos + 2 + len > n) return false;
            // SOF0..SOF15 except DHT (C4), JPG (C8), DAC (CC)
            if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 &&
                marker != 0xC8 && marker != 0xCC) {
                if (len < 7) return false;
                h = (int64_t(d[pos + 5]) << 8) | int64_t(d[pos + 6]);
                w = (int64_t(d[pos + 7]) << 8) | int64_t(d[pos + 8]);
                return true;
            }
            pos += 2 + len;
        }
        return false;
    }
};

// MP4/MOV: an ISO base media box walk down to moov/mvhd (duration)
// and the trak/tkhd (display dimensions). Only the two useful boxes
// are read; unknown boxes are skipped by size.
// WebM/MKV: a minimal EBML walk down to Segment/Info (TimecodeScale,
// Duration, DateUTC) and Tracks/TrackEntry (PixelWidth/PixelHeight).
class VideoExtractor : public Extractor {
public:
    std::string name() const override { return "video"; }

    bool applies(const std::string& mime) const override {
        return mime == "video/mp4" || mime == "video/quicktime" ||
               mime == "video/webm" || mime == "video/x-matroska";
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        Json patch = Json::makeObject();
        if (size < 12) return patch;
        if (mime == "video/webm" || mime == "video/x-matroska") {
            static const uint8_t kEbml[4] = {0x1A, 0x45, 0xDF, 0xA3};
            if (std::memcmp(data, kEbml, 4) != 0) return patch;
            ebmlTop(data, size, patch);
            return patch;
        }
        if (std::memcmp(data + 4, "ftyp", 4) != 0 &&
            std::memcmp(data + 4, "moov", 4) != 0)
            return patch;
        walkBoxes(data, size, 0, size, patch);
        return patch;
    }

private:
    static uint32_t rdBE32(const uint8_t* p) {
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
               (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    }

    static uint64_t rdBE64(const uint8_t* p) {
        uint64_t hi = rdBE32(p);
        uint64_t lo = rdBE32(p + 4);
        return (hi << 32) | lo;
    }

    static void walkBoxes(const uint8_t* d, size_t n, size_t start,
                          size_t end, Json& patch) {
        size_t pos = start;
        while (pos + 8 <= end && pos + 8 <= n) {
            uint64_t size = rdBE32(d + pos);
            size_t hdr = 8;
            if (size == 1) {
                if (pos + 16 > end) return;
                size = rdBE64(d + pos + 8);
                hdr = 16;
            } else if (size == 0) {
                size = end - pos;
            }
            if (size < hdr || pos + size > end) return;
            const uint8_t* type = d + pos + 4;
            size_t body = pos + hdr;
            if (std::memcmp(type, "moov", 4) == 0 ||
                std::memcmp(type, "trak", 4) == 0 ||
                std::memcmp(type, "mdia", 4) == 0 ||
                std::memcmp(type, "minf", 4) == 0)
                walkBoxes(d, n, body, pos + static_cast<size_t>(size), patch);
            else if (std::memcmp(type, "mvhd", 4) == 0)
                mvhd(d, n, body, pos + static_cast<size_t>(size), patch);
            else if (std::memcmp(type, "tkhd", 4) == 0)
                tkhd(d, n, body, pos + static_cast<size_t>(size), patch);
            pos += static_cast<size_t>(size);
        }
    }

    static void mvhd(const uint8_t* d, size_t n, size_t body, size_t end,
                     Json& patch) {
        if (body >= end || body + 4 > n) return;
        uint8_t version = d[body];
        uint64_t timescale = 0, duration = 0, creation = 0;
        if (version == 0) {
            if (body + 20 > end || body + 20 > n) return;
            creation = rdBE32(d + body + 4);
            timescale = rdBE32(d + body + 12);
            duration = rdBE32(d + body + 16);
        } else {
            if (body + 32 > end || body + 32 > n) return;
            creation = rdBE64(d + body + 4);
            timescale = rdBE32(d + body + 20);
            duration = rdBE64(d + body + 24);
        }
        if (timescale > 0 && duration > 0)
            patch.set("duration",
                      static_cast<double>(duration) /
                          static_cast<double>(timescale));
        // seconds since 1904-01-01 (the QuickTime epoch)
        if (creation > 0) {
            int64_t epoch = static_cast<int64_t>(creation) - 2082844800;
            if (epoch > 0)
                patch.set("mtime", static_cast<double>(epoch));
        }
    }

    static void tkhd(const uint8_t* d, size_t n, size_t body, size_t end,
                     Json& patch) {
        if (body >= end || body + 4 > n) return;
        uint8_t version = d[body];
        // fixed offsets to the 16.16 display width/height: body layout
        // is version/flags, creation, modification, track id, reserved,
        // duration, reserved, layer, group, volume, reserved, matrix
        size_t off = version == 0 ? 76 : 84;
        if (body + off + 8 > end || body + off + 8 > n) return;
        double w = static_cast<double>(rdBE32(d + body + off)) / 65536.0;
        double h = static_cast<double>(rdBE32(d + body + off + 4)) / 65536.0;
        // the first track with nonzero dimensions is the video track
        if (w > 0 && h > 0 && !patch.contains("width")) {
            patch.set("width", w);
            patch.set("height", h);
        }
    }

    // ---- Matroska/WebM (EBML) ----
    // Reads a vint ([1, 8] bytes); for sizes the marker bit is
    // stripped. Returns the consumed length, 0 on malformed input.
    // allOnes: an "unknown" size extending to the end of its parent.
    static size_t ebmlVint(const uint8_t* d, size_t n, uint64_t& v,
                           bool stripMarker, bool& allOnes) {
        allOnes = false;
        if (n < 1 || d[0] == 0) return 0;
        int len = 1;
        while (len < 8 && (d[0] & (0x80 >> (len - 1))) == 0) ++len;
        if (static_cast<size_t>(len) > n) return 0;
        uint64_t val = 0;
        for (int i = 0; i < len; ++i) val = (val << 8) | d[i];
        if (stripMarker) val &= ~(uint64_t(1) << (7 * len));
        allOnes = stripMarker && val == ((uint64_t(1) << (7 * len)) - 1);
        v = val;
        return static_cast<size_t>(len);
    }

    struct Ebml {
        uint64_t id;
        size_t body;
        size_t end;
    };

    // Next element within [pos, limit); false on malformed/short data.
    static bool ebmlNext(const uint8_t* d, size_t n, size_t pos,
                         size_t limit, Ebml& e) {
        if (pos >= limit || limit > n) return false;
        uint64_t id = 0, size = 0;
        bool allOnes = false;
        size_t idLen = ebmlVint(d + pos, limit - pos, id, false, allOnes);
        if (idLen == 0) return false;
        size_t sizeLen =
            ebmlVint(d + pos + idLen, limit - pos - idLen, size, true, allOnes);
        if (sizeLen == 0) return false;
        size_t body = pos + idLen + sizeLen;
        if (allOnes) size = limit - body;  // unknown size: to the end
        if (body > limit || size > limit - body) return false;
        e.id = id;
        e.body = body;
        e.end = body + size;
        return true;
    }

    static uint64_t ebmlUint(const uint8_t* p, size_t len) {
        uint64_t v = 0;
        for (size_t i = 0; i < len && i < 8; ++i) v = (v << 8) | p[i];
        return v;
    }

    static double ebmlFloat(const uint8_t* p, size_t len) {
        if (len == 4) {
            uint32_t bits = rdBE32(p);
            float f;
            std::memcpy(&f, &bits, sizeof(f));
            return static_cast<double>(f);
        }
        if (len == 8) {
            uint64_t bits = rdBE64(p);
            double f;
            std::memcpy(&f, &bits, sizeof(f));
            return f;
        }
        return 0.0;
    }

    // Top level: only the Segment matters (0x18538067)
    static void ebmlTop(const uint8_t* d, size_t n, Json& patch) {
        Ebml e;
        size_t pos = 0;
        while (ebmlNext(d, n, pos, n, e)) {
            if (e.id == 0x18538067) ebmlSegment(d, n, e.body, e.end, patch);
            pos = e.end;
        }
    }

    static void ebmlSegment(const uint8_t* d, size_t n, size_t start,
                            size_t end, Json& patch) {
        Ebml e;
        for (size_t pos = start; ebmlNext(d, n, pos, end, e); pos = e.end) {
            if (e.id == 0x1549A966) ebmlInfo(d, n, e.body, e.end, patch);
            else if (e.id == 0x1654AE6B)
                ebmlTracks(d, n, e.body, e.end, patch);
        }
    }

    // Info: TimecodeScale (default 1e6 ns), Duration, DateUTC
    static void ebmlInfo(const uint8_t* d, size_t n, size_t start,
                         size_t end, Json& patch) {
        uint64_t scale = 1000000;
        double duration = 0;
        int64_t date = 0;
        bool haveDuration = false, haveDate = false;
        Ebml e;
        for (size_t pos = start; ebmlNext(d, n, pos, end, e); pos = e.end) {
            size_t len = e.end - e.body;
            if (e.id == 0x2AD7B1 && len > 0 && len <= 8)
                scale = ebmlUint(d + e.body, len);
            else if (e.id == 0x4489 && (len == 4 || len == 8)) {
                duration = ebmlFloat(d + e.body, len);
                haveDuration = true;
            } else if (e.id == 0x4461 && len == 8) {
                date = static_cast<int64_t>(rdBE64(d + e.body));
                haveDate = true;
            }
        }
        if (haveDuration && duration > 0)
            patch.set("duration",
                      duration * static_cast<double>(scale) / 1e9);
        // DateUTC: nanoseconds since 2001-01-01 UTC
        if (haveDate)
            patch.set("mtime", 978307200.0 + static_cast<double>(date) / 1e9);
    }

    static void ebmlTracks(const uint8_t* d, size_t n, size_t start,
                           size_t end, Json& patch) {
        Ebml e;
        for (size_t pos = start; ebmlNext(d, n, pos, end, e); pos = e.end)
            if (e.id == 0xAE) ebmlTrack(d, n, e.body, e.end, patch);
    }

    // the first video track (a TrackEntry with a Video element) with
    // nonzero pixel dimensions wins
    static void ebmlTrack(const uint8_t* d, size_t n, size_t start,
                         size_t end, Json& patch) {
        Ebml e;
        for (size_t pos = start; ebmlNext(d, n, pos, end, e); pos = e.end)
            if (e.id == 0xE0) ebmlVideo(d, n, e.body, e.end, patch);
    }

    // Video element children (Matroska spec): PixelWidth/PixelHeight
    static void ebmlVideo(const uint8_t* d, size_t n, size_t start,
                         size_t end, Json& patch) {
        uint64_t w = 0, h = 0;
        Ebml e;
        for (size_t pos = start; ebmlNext(d, n, pos, end, e); pos = e.end) {
            size_t len = e.end - e.body;
            if (e.id == 0xB0 && len > 0 && len <= 8)
                w = ebmlUint(d + e.body, len);
            else if (e.id == 0xBA && len > 0 && len <= 8)
                h = ebmlUint(d + e.body, len);
        }
        if (w > 0 && h > 0 && !patch.contains("width")) {
            patch.set("width", static_cast<double>(w));
            patch.set("height", static_cast<double>(h));
        }
    }
};

class AudioExtractor : public Extractor {
public:
    std::string name() const override { return "audio"; }

    bool applies(const std::string& mime) const override {
        return mime == "audio/mpeg";
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        size_t audioStart = 0;
        if (size >= 10 && std::memcmp(data, "ID3", 3) == 0) {
            uint8_t verMajor = data[3];
            // syncsafe size (28 bits)
            size_t tagSize = (size_t(data[6]) & 0x7F) << 21 |
                             (size_t(data[7]) & 0x7F) << 14 |
                             (size_t(data[8]) & 0x7F) << 7 |
                             (size_t(data[9]) & 0x7F);
            size_t bodyEnd = std::min(size, size_t(10) + tagSize);
            size_t pos = 10;
            while (pos + 10 <= bodyEnd) {
                const uint8_t* f = data + pos;
                if (f[0] == 0x00) break;  // padding
                char id[5] = {(char)f[0], (char)f[1], (char)f[2],
                              (char)f[3], 0};
                size_t fsize;
                if (verMajor >= 4) {  // syncsafe
                    fsize = (size_t(f[4]) & 0x7F) << 21 |
                            (size_t(f[5]) & 0x7F) << 14 |
                            (size_t(f[6]) & 0x7F) << 7 | size_t(f[7]);
                } else {  // v2.3: plain big-endian
                    fsize = (size_t(f[4]) << 24) | (size_t(f[5]) << 16) |
                            (size_t(f[6]) << 8) | size_t(f[7]);
                }
                if (fsize == 0 || pos + 10 + fsize > bodyEnd) break;
                if (id[0] == 'T' && fsize >= 2) {
                    std::string value = id3Text(f + 10, fsize);
                    std::string key;
                    if (std::strcmp(id, "TIT2") == 0) key = "title";
                    else if (std::strcmp(id, "TPE1") == 0) key = "artist";
                    else if (std::strcmp(id, "TALB") == 0) key = "album";
                    else if (std::strcmp(id, "TDRC") == 0 ||
                             std::strcmp(id, "TYER") == 0)
                        key = "year";
                    else if (std::strcmp(id, "TCON") == 0) key = "genre";
                    else if (std::strcmp(id, "TRCK") == 0) key = "track";
                    if (!key.empty() && !value.empty()) patch.set(key, value);
                }
                pos += 10 + fsize;
            }
            audioStart = bodyEnd;
        }
        estimateDuration(patch, data, size, audioStart);
        return patch;
    }

private:
    static uint32_t be32(const uint8_t* d) {
        return (uint32_t(d[0]) << 24) | (uint32_t(d[1]) << 16) |
               (uint32_t(d[2]) << 8) | uint32_t(d[3]);
    }

    // MPEG audio bitrate in kbps by version (3 = MPEG1, 2 = MPEG2,
    // 0 = MPEG2.5), layer (1 = III, 2 = II, 3 = I) and bitrate index
    static int mpegBitrateKbps(int version, int layer, int index) {
        static const int kV1L1[15] = {0,   32,  64,  96,  128, 160, 192,
                                      224, 256, 288, 320, 352, 384, 416,
                                      448};
        static const int kV1L2[15] = {0,   32,  48,  56,  64,  80,  96,
                                      112, 128, 160, 192, 224, 256, 320,
                                      384};
        static const int kV1L3[15] = {0,   32,  40,  48,  56,  64,  80,
                                      96,  112, 128, 160, 192, 224, 256,
                                      320};
        static const int kV2L1[15] = {0,   32,  48,  56,  64,  80,  96,
                                      112, 128, 144, 160, 176, 192, 224,
                                      256};
        static const int kV2L23[15] = {0,   8,   16,  24,  32,  40,  48,
                                      56,  64,  80,  96,  112, 128, 144,
                                      160};
        const int* table =
            version == 3 ? (layer == 3 ? kV1L1
                                      : (layer == 2 ? kV1L2 : kV1L3))
                         : (layer == 3 ? kV2L1 : kV2L23);
        return table[index];
    }

    static int mpegSampleRateHz(int version, int index) {
        static const int kV1[3] = {44100, 48000, 32000};
        static const int kV2[3] = {22050, 24000, 16000};
        static const int kV25[3] = {11025, 12000, 8000};
        return (version == 3 ? kV1 : (version == 2 ? kV2 : kV25))[index];
    }

    // duration in seconds from the first MPEG audio frame (US-24): a
    // Xing/Info VBR header gives the exact frame count, otherwise the
    // duration is estimated as audio bytes * 8 / bitrate (CBR)
    static void estimateDuration(Json& patch, const uint8_t* d, size_t n,
                                 size_t audioStart) {
        size_t limit = std::min(n, audioStart + 8192);
        for (size_t pos = audioStart; pos + 4 <= limit; ++pos) {
            if (d[pos] != 0xFF || (d[pos + 1] & 0xE0) != 0xE0) continue;
            int version = (d[pos + 1] >> 3) & 0x3;
            int layer = (d[pos + 1] >> 1) & 0x3;
            if (version == 1 || layer == 0) continue;  // reserved
            int bitrateIdx = (d[pos + 2] >> 4) & 0xF;
            int rateIdx = (d[pos + 2] >> 2) & 0x3;
            if (bitrateIdx == 0 || bitrateIdx == 15 || rateIdx == 3)
                continue;
            int bitrate = mpegBitrateKbps(version, layer, bitrateIdx);
            int sampleRate = mpegSampleRateHz(version, rateIdx);
            if (bitrate <= 0 || sampleRate <= 0) continue;
            bool v1 = version == 3;
            int samplesPerFrame =
                layer == 3 ? 384 : (layer == 2 ? 1152 : (v1 ? 1152 : 576));
            if (layer == 1) {  // Layer III: look for a Xing/Info header
                bool mono = (d[pos + 3] >> 6) == 0x3;
                size_t side =
                    v1 ? (mono ? size_t(17) : size_t(32))
                       : (mono ? size_t(9) : size_t(17));
                size_t xing = pos + 4 + side;
                if (xing + 12 <= n &&
                    (std::memcmp(d + xing, "Xing", 4) == 0 ||
                     std::memcmp(d + xing, "Info", 4) == 0) &&
                    (be32(d + xing + 4) & 0x1) != 0) {  // frames present
                    uint32_t frames = be32(d + xing + 8);
                    if (frames > 0) {
                        patch.set("duration",
                                  static_cast<double>(frames) *
                                      samplesPerFrame / sampleRate);
                        return;
                    }
                }
            }
            if (n > audioStart) {
                double payloadBytes = static_cast<double>(n - audioStart);
                patch.set("duration",
                          payloadBytes * 8.0 / (bitrate * 1000.0));
            }
            return;
        }
    }

    static std::string id3Text(const uint8_t* f, size_t n) {
        if (n < 1) return "";
        uint8_t enc = f[0];
        const uint8_t* s = f + 1;
        size_t len = n - 1;
        // cut at first null (text frames store one value)
        size_t term = 0;
        if (enc == 1 || enc == 2) {  // UTF-16: null is 2 bytes
            while (term + 1 < len && !(s[term] == 0 && s[term + 1] == 0))
                term += 2;
        } else {
            while (term < len && s[term] != 0) ++term;
        }
        len = term;
        if (enc == 1) {  // UTF-16 with BOM
            if (len < 2) return "";
            bool be = !(len >= 3 && s[0] == 0xFF && s[1] == 0xFE);
            size_t off = (len >= 2 && ((s[0] == 0xFF && s[1] == 0xFE) ||
                                       (s[0] == 0xFE && s[1] == 0xFF)))
                             ? 2
                             : 0;
            std::string out;
            for (size_t i = off; i + 1 < len; i += 2) {
                uint16_t cp = be ? (uint16_t)((s[i] << 8) | s[i + 1])
                                 : (uint16_t)((s[i + 1] << 8) | s[i]);
                if (cp == 0) break;
                if (cp < 0x80)
                    out.push_back((char)cp);
                else if (cp < 0x800) {
                    out.push_back((char)(0xC0 | (cp >> 6)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back((char)(0xE0 | (cp >> 12)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
            }
            return out;
        }
        if (enc == 2) return "";  // UTF-16BE without BOM: skip (rare)
        return std::string(reinterpret_cast<const char*>(s), len);
    }
};

class PdfExtractor : public Extractor {
public:
    std::string name() const override { return "pdf"; }

    bool applies(const std::string& mime) const override {
        return mime == "application/pdf";
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        std::string raw(reinterpret_cast<const char*>(data),
                        std::min(size, size_t(2 * 1024 * 1024)));
        if (raw.size() < 5 || raw.compare(0, 5, "%PDF-") != 0) return patch;
        // heuristic: count "/Type /Page" (and "/Type/Page"), not "/Pages"
        size_t pages = 0;
        size_t pos = 0;
        while ((pos = findCI(raw, "/type", pos)) != std::string::npos) {
            pos += 5;
            while (pos < raw.size() &&
                   (raw[pos] == ' ' || raw[pos] == '\t' || raw[pos] == '\r' ||
                    raw[pos] == '\n' || raw[pos] == 0x00))
                ++pos;
            if (raw.compare(pos, 5, "/Page") == 0) {
                if (pos + 5 >= raw.size() ||
                    !(raw[pos + 5] == 's' || raw[pos + 5] == 'S')) {
                    ++pages;
                    pos += 5;
                } else {
                    pos += 6;
                }
            }
        }
        if (pages == 0) {
            // fallback: largest /Count N in the file (page tree nodes)
            pos = 0;
            while ((pos = findCI(raw, "/count", pos)) != std::string::npos) {
                pos += 6;
                while (pos < raw.size() &&
                       !(raw[pos] >= '0' && raw[pos] <= '9') &&
                       raw[pos] != '-')
                    ++pos;
                long v = std::strtol(raw.c_str() + pos, nullptr, 10);
                if (v > static_cast<long>(pages)) pages = static_cast<size_t>(v);
            }
        }
        if (pages == 0) return patch;
        patch.set("pages", static_cast<double>(pages));
        return patch;
    }
};

// Content of the first <tag ...>...</tag> (tag includes its namespace
// prefix, e.g. "dc:title"), entities decoded, trimmed. `next` (when
// given) receives the position after the closing tag. Empty on miss;
// the tag name must be followed by whitespace, '>' or '/' so that
// "dc:date" does not match "dc:datexyz".
std::string xmlTag(const std::string& xml, const char* tag, size_t from = 0,
                   size_t* next = nullptr) {
    if (next) *next = std::string::npos;
    std::string open = std::string("<") + tag;
    size_t e = xml.find(open, from);
    while (e != std::string::npos) {
        if (e + open.size() >= xml.size()) return "";
        char after = xml[e + open.size()];
        if (after == '>' || after == '/' || after == ' ' || after == '\t' ||
            after == '\r' || after == '\n')
            break;
        e = xml.find(open, e + 1);
    }
    if (e == std::string::npos) return "";
    size_t gt = xml.find('>', e);
    size_t close = xml.find(std::string("</") + tag + ">", e);
    if (gt == std::string::npos || close == std::string::npos || gt >= close)
        return "";
    if (next) *next = close + std::strlen(tag) + 3;
    return trim(xmlUnescape(xml.substr(gt + 1, close - gt - 1)));
}

// ISO 8601 subset (YYYY-MM-DD[Thh:mm[:ss[.frac]]], trailing Z or
// offset ignored) to epoch seconds; 0 when unparseable.
double isoEpoch(const std::string& iso) {
    if (iso.size() < 10) return 0;
    int y = 0, mo = 0, dd = 0;
    if (std::sscanf(iso.c_str(), "%d-%d-%d", &y, &mo, &dd) != 3) return 0;
    struct tm t {};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = dd;
    double frac = 0;
    if (iso.size() >= 16) {
        int h = 0, mi = 0;
        double s = 0;
        int got = std::sscanf(iso.c_str() + 10, "%*c%d:%d:%lf", &h, &mi, &s);
        if (got >= 2) {
            t.tm_hour = h;
            t.tm_min = mi;
            t.tm_sec = static_cast<int>(s);
            frac = s - static_cast<int>(s);
        }
    }
    time_t epoch = ::timegm(&t);
    if (epoch <= 0) return 0;
    return static_cast<double>(epoch) + frac;
}

// Document metadata from ZIP-based formats (in-process, no external
// unzip): OOXML core properties (docProps/core.xml), ODF metadata
// (meta.xml) and the EPUB OPF package metadata. Written under doc.*.
class DocExtractor : public Extractor {
public:
    std::string name() const override { return "doc"; }

    bool applies(const std::string& mime) const override {
        static const char* kMimes[] = {
            "application/vnd.openxmlformats-officedocument"
            ".wordprocessingml.document",
            "application/vnd.openxmlformats-officedocument"
            ".spreadsheetml.sheet",
            "application/vnd.openxmlformats-officedocument"
            ".presentationml.presentation",
            "application/vnd.oasis.opendocument.text",
            "application/vnd.oasis.opendocument.spreadsheet",
            "application/vnd.oasis.opendocument.presentation",
            "application/epub+zip",
            "application/epub"};
        for (const char* m : kMimes)
            if (mime == m) return true;
        return false;
    }

    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override {
        Json patch = Json::makeObject();
        if (size < 4 || std::memcmp(data, "PK\x03\x04", 4) != 0) return patch;
        if (mime.rfind("application/vnd.openxmlformats", 0) == 0) {
            std::string core = zipMember(data, size, "docProps/core.xml");
            if (!core.empty()) ooxmlCore(core, patch);
        } else if (mime.rfind("application/vnd.oasis.opendocument", 0) == 0) {
            std::string meta = zipMember(data, size, "meta.xml");
            if (!meta.empty()) odfMeta(meta, patch);
        } else {  // EPUB: container.xml names the OPF metadata member
            std::string container =
                zipMember(data, size, "META-INF/container.xml");
            std::string opfPath = xmlAttr(container, "rootfile", "full-path");
            if (!opfPath.empty()) {
                std::string opf = zipMember(data, size, opfPath);
                if (!opf.empty()) epubOpf(opf, patch);
            }
        }
        return patch;
    }

private:
    static void setIf(Json& patch, const char* key, const std::string& v) {
        if (!v.empty()) patch.set(key, v);
    }

    static uint16_t le16(const uint8_t* p) {
        return static_cast<uint16_t>(uint16_t(p[0]) |
                                     (uint16_t(p[1]) << 8));
    }

    static uint32_t le32(const uint8_t* p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
               (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }

    // Decompressed content of one zip member (stored or deflate),
    // empty on miss. Metadata members are capped at 8 MiB.
    static std::string zipMember(const uint8_t* d, size_t n,
                                 const std::string& want) {
        if (n < 22) return "";
        // end-of-central-directory: scan backwards (max 22 + comment)
        size_t floorPos = n > 65557 ? n - 65557 : 0;
        size_t eocd = 0;
        bool found = false;
        size_t p = n - 22;
        while (true) {
            if (std::memcmp(d + p, "PK\x05\x06", 4) == 0) {
                eocd = p;
                found = true;
                break;
            }
            if (p == floorPos) break;
            --p;
        }
        if (!found) return "";
        size_t entries = le16(d + eocd + 10);
        size_t pos = le32(d + eocd + 16);  // central directory offset
        for (size_t i = 0; i < entries && pos + 46 <= n; ++i) {
            if (std::memcmp(d + pos, "PK\x01\x02", 4) != 0) return "";
            uint16_t method = le16(d + pos + 10);
            uint32_t csize = le32(d + pos + 20);
            uint32_t usize = le32(d + pos + 24);
            size_t nameLen = le16(d + pos + 28);
            size_t extraLen = le16(d + pos + 30);
            size_t commentLen = le16(d + pos + 32);
            size_t namePos = pos + 46;
            size_t lho = le32(d + pos + 42);
            if (namePos + nameLen > n) return "";
            std::string name(reinterpret_cast<const char*>(d + namePos),
                             nameLen);
            if (name == want) {
                if (lho + 30 > n || std::memcmp(d + lho, "PK\x03\x04", 4) != 0)
                    return "";
                size_t dataPos = lho + 30 + le16(d + lho + 26) +
                                  le16(d + lho + 28);
                if (usize > 8u * 1024 * 1024) return "";
                if (dataPos > n || csize > n - dataPos) return "";
                if (method == 0)
                    return std::string(
                        reinterpret_cast<const char*>(d + dataPos), csize);
                if (method == 8) {
                    std::string out;
                    if (!zlibInflate(d + dataPos, csize, -15, out))
                        return "";
                    return out;
                }
                return "";
            }
            pos = namePos + nameLen + extraLen + commentLen;
        }
        return "";
    }

    // Value of attr in the first <tag ...> element, e.g. the EPUB
    // rootfile full-path. The tag name must be followed by whitespace,
    // '>' or '/' so "rootfile" does not match "rootfiles".
    static std::string xmlAttr(const std::string& xml, const char* tag,
                               const char* attr) {
        std::string open = std::string("<") + tag;
        size_t e = xml.find(open);
        while (e != std::string::npos) {
            if (e + open.size() >= xml.size()) return "";
            char after = xml[e + open.size()];
            if (after == '>' || after == '/' || after == ' ' || after == '\t' ||
                after == '\r' || after == '\n')
                break;
            e = xml.find(open, e + 1);
        }
        if (e == std::string::npos) return "";
        size_t gt = xml.find('>', e);
        if (gt == std::string::npos) return "";
        std::string needle = std::string(attr) + "=\"";
        size_t a = xml.find(needle, e);
        if (a == std::string::npos || a > gt) return "";
        size_t v = a + needle.size();
        size_t end = xml.find('"', v);
        if (end == std::string::npos || end > gt) return "";
        return xmlUnescape(xml.substr(v, end - v));
    }

    // OOXML core properties (docProps/core.xml)
    static void ooxmlCore(const std::string& xml, Json& patch) {
        setIf(patch, "title", xmlTag(xml, "dc:title"));
        setIf(patch, "author", xmlTag(xml, "dc:creator"));
        setIf(patch, "editor", xmlTag(xml, "cp:lastModifiedBy"));
        setIf(patch, "subject", xmlTag(xml, "dc:subject"));
        setIf(patch, "keywords", xmlTag(xml, "cp:keywords"));
        double created = isoEpoch(xmlTag(xml, "dcterms:created"));
        double modified = isoEpoch(xmlTag(xml, "dcterms:modified"));
        if (created > 0) patch.set("created", created);
        if (modified > 0) patch.set("mtime", modified);
    }

    // ODF package metadata (meta.xml)
    static void odfMeta(const std::string& xml, Json& patch) {
        setIf(patch, "title", xmlTag(xml, "dc:title"));
        setIf(patch, "author", xmlTag(xml, "dc:creator"));
        setIf(patch, "description", xmlTag(xml, "dc:description"));
        setIf(patch, "subject", xmlTag(xml, "dc:subject"));
        setIf(patch, "creator_tool", xmlTag(xml, "meta:generator"));
        // meta:keyword repeats per keyword: join them
        std::string keywords;
        std::string kw;
        size_t pos = 0;
        while (!(kw = xmlTag(xml, "meta:keyword", pos, &pos)).empty()) {
            if (!keywords.empty()) keywords += ", ";
            keywords += kw;
        }
        setIf(patch, "keywords", keywords);
        double created = isoEpoch(xmlTag(xml, "meta:creation-date"));
        double modified = isoEpoch(xmlTag(xml, "dc:date"));
        if (created > 0) patch.set("created", created);
        if (modified > 0) patch.set("mtime", modified);
    }

    // EPUB package metadata (the OPF named by container.xml)
    static void epubOpf(const std::string& xml, Json& patch) {
        setIf(patch, "title", xmlTag(xml, "dc:title"));
        setIf(patch, "author", xmlTag(xml, "dc:creator"));
        setIf(patch, "publisher", xmlTag(xml, "dc:publisher"));
        setIf(patch, "language", xmlTag(xml, "dc:language"));
        setIf(patch, "description", xmlTag(xml, "dc:description"));
        setIf(patch, "subject", xmlTag(xml, "dc:subject"));
        double modified = isoEpoch(xmlTag(xml, "dcterms:modified"));
        if (modified <= 0) modified = isoEpoch(xmlTag(xml, "dc:date"));
        if (modified > 0) patch.set("mtime", modified);
    }
};

// Shell-quote a value for single-quoted embedding in a command line.
std::string shellQuote(const std::string& v) {
    std::string out = "'";
    for (char c : v) {
        if (c == '\'')
            out += "'\\''";
        else
            out.push_back(c);
    }
    out += "'";
    return out;
}

}  // namespace

std::shared_ptr<Extractor> makeTextExtractor() {
    return std::make_shared<TextExtractor>();
}

std::shared_ptr<Extractor> makeHtmlExtractor() {
    return std::make_shared<HtmlExtractor>();
}

std::shared_ptr<Extractor> makeImageExtractor() {
    return std::make_shared<ImageExtractor>();
}

std::shared_ptr<Extractor> makeAudioExtractor() {
    return std::make_shared<AudioExtractor>();
}

std::shared_ptr<Extractor> makePdfExtractor() {
    return std::make_shared<PdfExtractor>();
}

std::shared_ptr<Extractor> makeVideoExtractor() {
    return std::make_shared<VideoExtractor>();
}

std::shared_ptr<Extractor> makeDocExtractor() {
    return std::make_shared<DocExtractor>();
}

std::vector<std::shared_ptr<Extractor>> makeBuiltInExtractors() {
    return {makeTextExtractor(), makeHtmlExtractor(), makeImageExtractor(),
            makeVideoExtractor(), makeAudioExtractor(), makePdfExtractor(),
            makeDocExtractor()};
}

CommandExtractor::CommandExtractor(std::string name,
                                   std::vector<std::string> mimePatterns,
                                   std::string command)
    : name_(std::move(name)),
      mimePatterns_(std::move(mimePatterns)),
      command_(std::move(command)) {}

std::string CommandExtractor::name() const { return name_; }

bool CommandExtractor::applies(const std::string& mime) const {
    std::string m = lower(mime);
    for (const auto& pattern : mimePatterns_) {
        std::string p = lower(pattern);
        if (p == "*" || p == m) return true;
        // wildcard prefix like "image/*"
        if (p.size() >= 2 && p[p.size() - 1] == '*' &&
            p.compare(0, p.size() - 1, m, 0, std::min(p.size() - 1, m.size())) == 0 &&
            m.size() >= p.size() - 1)
            return true;
    }
    return false;
}

Json CommandExtractor::extract(const uint8_t* data, size_t size,
                               const std::string& mime) const {
    // Run the configured command with the content on stdin. stdout is
    // redirected to a temp file (popen is one-directional). The item's
    // context (mime) is passed as a single-quoted JSON argument.
    std::string tmp = "/tmp/metafs-extractor-XXXXXX";
    std::vector<char> buf(tmp.begin(), tmp.end());
    buf.push_back('\0');
    int fd = mkstemp(buf.data());
    if (fd < 0) return Json();
    std::string outFile(buf.data());
    std::string ctx = std::string("{\"mime\":\"") + mime + "\"}";
    std::string cmd = "(" + command_ + " " + shellQuote(ctx) + ") > " +
                      outFile + " 2>/dev/null";
    Json patch;
    FILE* pipe = popen(cmd.c_str(), "w");
    if (pipe) {
        size_t off = 0;
        while (off < size) {
            size_t chunk = std::min<size_t>(size - off, 64 * 1024);
            size_t written = std::fwrite(data + off, 1, chunk, pipe);
            if (written == 0) break;
            off += written;
        }
        int status = pclose(pipe);
        if (status == 0) {
            std::string out;
            FILE* f = std::fopen(outFile.c_str(), "rb");
            if (f) {
                std::vector<char> chunk(64 * 1024);
                size_t got;
                while ((got = std::fread(chunk.data(), 1, chunk.size(), f)) > 0)
                    out.append(chunk.data(), got);
                std::fclose(f);
            }
            Json parsed;
            if (!out.empty() && Json::parse(out, parsed) && parsed.isObject())
                patch = parsed;
        }
    }
    ::close(fd);
    std::remove(outFile.c_str());
    return patch;
}

std::vector<std::shared_ptr<Extractor>> loadCommandExtractors(
    const std::string& configPath) {
    std::vector<std::shared_ptr<Extractor>> out;
    Json cfg;
    try {
        cfg = Json::parseFile(configPath);
    } catch (const std::exception&) {
        return out;  // missing/invalid config = no plugins
    }
    if (!cfg.isArray()) return out;
    for (const auto& entry : cfg.array()) {
        if (!entry.isObject()) continue;
        std::string name = entry.get("name").asString("");
        std::string command = entry.get("command").asString("");
        Json mimes = entry.get("mime");
        if (name.empty() || command.empty() || !mimes.isArray()) continue;
        std::vector<std::string> patterns;
        for (const auto& m : mimes.array())
            if (m.isString()) patterns.push_back(m.asString());
        if (patterns.empty()) continue;
        out.push_back(std::make_shared<CommandExtractor>(name, patterns,
                                                          command));
    }
    return out;
}

}  // namespace extract
}  // namespace metafs
