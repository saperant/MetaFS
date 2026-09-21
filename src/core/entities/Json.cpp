#include "core/entities/Json.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace metafs {

namespace {

void dumpTo(const Json& j, std::string& out, int indent, int depth) {
    char buf[64];
    switch (j.type()) {
    case Json::Type::Null:
        out += "null";
        break;
    case Json::Type::Bool:
        out += j.asBool() ? "true" : "false";
        break;
    case Json::Type::Number: {
        double v = j.asNumber();
        if (std::isfinite(v) && v == std::floor(v) &&
            std::fabs(v) < 9.0e15) {
            std::snprintf(buf, sizeof(buf), "%lld",
                          static_cast<long long>(v));
        } else if (std::isfinite(v)) {
            std::snprintf(buf, sizeof(buf), "%.17g", v);
        } else {
            std::snprintf(buf, sizeof(buf), "null");
        }
        out += buf;
        break;
    }
    case Json::Type::String: {
        out += '"';
        const std::string& s = j.asString();
        for (char ch : s) {
            unsigned char c = static_cast<unsigned char>(ch);
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
            }
        }
        out += '"';
        break;
    }
    case Json::Type::Array: {
        out += '[';
        bool first = true;
        for (const Json& e : j.array()) {
            if (!first) out += ',';
            first = false;
            if (indent > 0) {
                out += '\n';
                out.append(static_cast<size_t>(indent * (depth + 1)), ' ');
            }
            dumpTo(e, out, indent, depth + 1);
        }
        if (indent > 0 && !j.array().empty()) {
            out += '\n';
            out.append(static_cast<size_t>(indent * depth), ' ');
        }
        out += ']';
        break;
    }
    case Json::Type::Object: {
        out += '{';
        bool first = true;
        for (const auto& kv : j.object()) {
            if (!first) out += ',';
            first = false;
            if (indent > 0) {
                out += '\n';
                out.append(static_cast<size_t>(indent * (depth + 1)), ' ');
            }
            Json key(kv.first);
            dumpTo(key, out, indent, depth + 1);
            out += indent > 0 ? ": " : ":";
            dumpTo(kv.second, out, indent, depth + 1);
        }
        if (indent > 0 && !j.object().empty()) {
            out += '\n';
            out.append(static_cast<size_t>(indent * depth), ' ');
        }
        out += '}';
        break;
    }
    }
}

struct Parser {
    const char* p;
    const char* end;
    int depth = 0;

    explicit Parser(const std::string& s)
        : p(s.data()), end(s.data() + s.size()) {}

    void skipWs() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' ||
                           *p == '\r'))
            ++p;
    }

    bool fail(const std::string& msg) {
        throw std::runtime_error(std::string("JSON parse error: ") + msg);
    }

    Json parseValue() {
        skipWs();
        if (p >= end) fail("unexpected end of input");
        if (++depth > 200) fail("nesting too deep");
        Json v;
        switch (*p) {
        case 'n':
            expect("null");
            v = Json();
            break;
        case 't':
            expect("true");
            v = Json(true);
            break;
        case 'f':
            expect("false");
            v = Json(false);
            break;
        case '"':
            v = Json(parseString());
            break;
        case '[': {
            ++p;
            Json a = Json::makeArray();
            skipWs();
            if (p < end && *p == ']') {
                ++p;
            } else {
                while (true) {
                    a.push(parseValue());
                    skipWs();
                    if (p >= end) fail("unterminated array");
                    if (*p == ']') {
                        ++p;
                        break;
                    }
                    if (*p != ',') fail("expected ',' in array");
                    ++p;
                }
            }
            v = std::move(a);
            break;
        }
        case '{': {
            ++p;
            Json o = Json::makeObject();
            skipWs();
            if (p < end && *p == '}') {
                ++p;
            } else {
                while (true) {
                    skipWs();
                    if (p >= end || *p != '"') fail("expected key string");
                    std::string key = parseString();
                    skipWs();
                    if (p >= end || *p != ':') fail("expected ':'");
                    ++p;
                    o.set(key, parseValue());
                    skipWs();
                    if (p >= end) fail("unterminated object");
                    if (*p == '}') {
                        ++p;
                        break;
                    }
                    if (*p != ',') fail("expected ',' in object");
                    ++p;
                }
            }
            v = std::move(o);
            break;
        }
        default: {
            char* endptr = nullptr;
            double d = std::strtod(p, &endptr);
            if (endptr == p) fail("unexpected character");
            p = endptr;
            v = Json(d);
            break;
        }
        }
        --depth;
        return v;
    }

    void expect(const char* word) {
        size_t n = std::strlen(word);
        if (static_cast<size_t>(end - p) < n || std::strncmp(p, word, n) != 0)
            fail(std::string("expected '") + word + "'");
        p += n;
    }

    std::string parseString() {
        if (p >= end || *p != '"') fail("expected string");
        ++p;
        std::string s;
        while (p < end) {
            unsigned char c = static_cast<unsigned char>(*p++);
            if (c == '"') return s;
            if (c == '\\') {
                if (p >= end) fail("unterminated escape");
                char e = *p++;
                switch (e) {
                case '"': s += '"'; break;
                case '\\': s += '\\'; break;
                case '/': s += '/'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u': {
                    if (end - p < 4) fail("bad unicode escape");
                    unsigned cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = *p++;
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                        else fail("bad unicode escape");
                    }
                    if (cp < 0x80) {
                        s += static_cast<char>(cp);
                    } else if (cp < 0x800) {
                        s += static_cast<char>(0xC0 | (cp >> 6));
                        s += static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        s += static_cast<char>(0xE0 | (cp >> 12));
                        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        s += static_cast<char>(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: fail("unknown escape");
                }
            } else {
                s += static_cast<char>(c);
            }
        }
        fail("unterminated string");
        return s;
    }
};

void splitPath(const std::string& dotted, std::vector<std::string>& out) {
    std::string cur;
    for (char c : dotted) {
        if (c == '.') {
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
}

} // namespace

std::string Json::numberToString(double v) {
    char buf[64];
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 9.0e15) {
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
    } else {
        std::snprintf(buf, sizeof(buf), "%.17g", v);
    }
    return buf;
}

std::string Json::dump() const {
    std::string out;
    dumpTo(*this, out, 0, 0);
    return out;
}

std::string Json::dumpPretty() const {
    std::string out;
    dumpTo(*this, out, 2, 0);
    return out;
}

Json Json::getPath(const std::string& dotted) const {
    std::vector<std::string> parts;
    splitPath(dotted, parts);
    const Json* cur = this;
    for (const auto& part : parts) {
        if (!cur->isObject()) return Json();
        if (!cur->contains(part)) return Json();
        cur = &(*cur->obj_)[part];
    }
    return *cur;
}

void Json::setPath(const std::string& dotted, Json v) {
    std::vector<std::string> parts;
    splitPath(dotted, parts);
    if (parts.empty()) return;
    ensure(Type::Object);
    Json* cur = this;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        if (!cur->isObject()) cur->ensure(Type::Object);
        if (!cur->obj_) cur->obj_ = std::make_shared<Object>();
        Json& next = (*cur->obj_)[parts[i]];
        if (next.isNull() && i + 2 < parts.size()) {
            // continue creating path below
        }
        if (next.isNull()) next = Json::makeObject();
        cur = &next;
    }
    cur->set(parts.back(), std::move(v));
}

void Json::removePath(const std::string& dotted) {
    std::vector<std::string> parts;
    splitPath(dotted, parts);
    if (parts.empty()) return;
    Json* cur = this;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        if (!cur->isObject() || !cur->contains(parts[i])) return;
        cur = &(*cur->obj_)[parts[i]];
    }
    cur->remove(parts.back());
}

void Json::merge(const Json& patch) {
    if (!isObject() || !patch.isObject()) {
        *this = patch;
        return;
    }
    for (const auto& kv : patch.object()) {
        if (kv.second.isNull()) {
            remove(kv.first);
        } else if (contains(kv.first) && get(kv.first).isObject() &&
                   kv.second.isObject()) {
            Json child = get(kv.first);
            child.merge(kv.second);
            set(kv.first, child);
        } else {
            set(kv.first, kv.second);
        }
    }
}

bool Json::operator==(const Json& o) const {
    if (type_ != o.type_) return false;
    switch (type_) {
    case Type::Null: return true;
    case Type::Bool: return bool_ == o.bool_;
    case Type::Number: return num_ == o.num_;
    case Type::String: return str_ == o.str_;
    case Type::Array: return array() == o.array();
    case Type::Object: return object() == o.object();
    }
    return false;
}

bool Json::parse(const std::string& text, Json& out) {
    try {
        Parser p(text);
        out = p.parseValue();
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

Json Json::parse(const std::string& text) {
    Parser p(text);
    Json v = p.parseValue();
    return v;
}

Json Json::parseFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return parse(ss.str());
}

std::string dumpJson(const Json& j) { return j.dump(); }
std::string dumpJsonPretty(const Json& j) { return j.dumpPretty(); }

} // namespace metafs
