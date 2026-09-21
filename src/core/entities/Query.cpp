#include "core/entities/Query.hpp"

#include <algorithm>
#include <cctype>

namespace metafs {

namespace {

bool isOperator(const std::string& key) {
    return !key.empty() && key[0] == '$';
}

bool knownOperator(const std::string& key) {
    static const char* ops[] = {"$eq",  "$gt",  "$gte", "$lt",  "$lte",
                                "$ne",  "$not", "$and", "$or",  "$nor",
                                "$exists", "$regex", "$options", "$in"};
    for (const char* op : ops)
        if (key == op) return true;
    return false;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

} // namespace

Query Query::parse(const std::string& text) {
    Json q = Json::parse(text);
    if (!q.isObject())
        throw Error(Errc::Query, "query must be a JSON object");
    return Query(q);
}

bool Query::matchObject(const Json& q, const Json& meta) {
    if (!q.isObject()) return false;
    for (const auto& kv : q.object()) {
        const std::string& key = kv.first;
        if (isOperator(key)) {
            if (!knownOperator(key))
                throw Error(Errc::Query, "unknown query operator: " + key);
            if (key == "$and" || key == "$or" || key == "$nor") {
                if (!kv.second.isArray())
                    throw Error(Errc::Query, key + " requires an array");
                bool any = false;
                bool all = true;
                for (const auto& sub : kv.second.array()) {
                    bool m = matchObject(sub, meta);
                    any = any || m;
                    all = all && m;
                }
                if (key == "$and" && !all) return false;
                if (key == "$or" && !any) return false;
                if (key == "$nor" && any) return false;
            } else if (key == "$not") {
                if (matchObject(kv.second, meta)) return false;
            } else {
                throw Error(Errc::Query, "misplaced operator: " + key);
            }
        } else {
            Json value = meta.getPath(key);
            if (!matchCondition(kv.second, value)) return false;
        }
    }
    return true;
}

bool Query::matchCondition(const Json& cond, const Json& value) {
    if (cond.isObject()) {
        bool hasOperator = false;
        for (const auto& kv : cond.object()) {
            if (isOperator(kv.first)) {
                hasOperator = true;
                if (!knownOperator(kv.first) && kv.first != "$options")
                    throw Error(Errc::Query,
                                "unknown query operator: " + kv.first);
            }
        }
        if (hasOperator) {
            for (const auto& kv : cond.object()) {
                if (!isOperator(kv.first)) continue;
                if (kv.first == "$options") continue;
                if (!matchOperator(kv.first, cond, value)) return false;
            }
            return true;
        }
    }
    if (value.isArray() && !cond.isArray()) {
        for (const auto& e : value.array())
            if (equalValues(e, cond)) return true;
    }
    return equalValues(value, cond);
}

bool Query::matchOperator(const std::string& op, const Json& cond,
                          const Json& value) {
    if (op == "$exists") {
        bool want = cond.get(op).asBool(false);
        bool has = !value.isNull();
        return has == want;
    }
    if (op == "$regex") {
        std::string pattern = cond.get("$regex").asString();
        std::string options = cond.get("$options").asString();
        if (value.isNull()) return false;
        std::string s = value.isString() ? value.asString()
                                         : value.dump();
        std::regex re = makeRegex(pattern, options);
        return std::regex_search(s, re);
    }
    if (op == "$in") {
        if (!cond.isArray())
            throw Error(Errc::Query, "$in requires an array");
        for (const auto& e : cond.array())
            if (equalValues(value, e)) return true;
        return false;
    }
    Json operand = cond.get(op);
    int cmp = compareValues(value, operand);
    if (op == "$eq") return equalValues(value, operand);
    if (op == "$ne") return !equalValues(value, operand);
    if (op == "$gt") return cmp > 0;
    if (op == "$gte") return cmp >= 0;
    if (op == "$lt") return cmp < 0;
    if (op == "$lte") return cmp <= 0;
    throw Error(Errc::Query, "unknown query operator: " + op);
}

bool Query::equalValues(const Json& a, const Json& b) {
    if (a.type() == b.type()) return a == b;
    if (a.isNumber() && b.isNumber()) return a.asNumber() == b.asNumber();
    if (a.isNumber() && b.isString()) {
        try {
            return a.asNumber() == std::stod(b.asString());
        } catch (...) {
            return false;
        }
    }
    if (a.isString() && b.isNumber()) {
        try {
            return std::stod(a.asString()) == b.asNumber();
        } catch (...) {
            return false;
        }
    }
    return false;
}

int Query::compareValues(const Json& a, const Json& b) {
    if (a.isNull()) return b.isNull() ? 0 : -1;
    if (b.isNull()) return 1;
    if (a.isNumber() || b.isNumber()) {
        double x = a.isNumber() ? a.asNumber()
                                : (a.isString() ? std::stod(a.asString()) : 0.0);
        double y = b.isNumber() ? b.asNumber()
                                : (b.isString() ? std::stod(b.asString()) : 0.0);
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (a.isString() && b.isString()) {
        int c = a.asString().compare(b.asString());
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
    if (a.isBool() && b.isBool()) {
        int x = a.asBool() ? 1 : 0;
        int y = b.asBool() ? 1 : 0;
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    return a == b ? 0 : -1;
}

std::regex Query::makeRegex(const std::string& pattern,
                            const std::string& options) {
    auto opts = std::regex::ECMAScript;
    if (toLower(options).find('i') != std::string::npos)
        opts |= std::regex::icase;
    return std::regex(pattern, opts);
}

} // namespace metafs
