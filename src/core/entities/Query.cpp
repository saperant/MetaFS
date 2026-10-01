#include "core/entities/Query.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace metafs {

namespace {

bool isOperator(const std::string& key) {
    return !key.empty() && key[0] == '$';
}

bool knownOperator(const std::string& key) {
    static const char* ops[] = {"$eq",   "$gt",   "$gte",  "$lt",  "$lte",
                                "$ne",   "$not",  "$and",  "$or",  "$nor",
                                "$exists", "$regex", "$options", "$in",
                                "$near"};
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
            if (!matchCondition(kv.second, value, key, meta)) return false;
        }
    }
    return true;
}

bool Query::matchCondition(const Json& cond, const Json& value,
                           const std::string& key, const Json& meta) {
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
                if (!matchOperator(kv.first, cond, value, key, meta))
                    return false;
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
                          const Json& value, const std::string& key,
                          const Json& meta) {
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
        Json list = cond.get("$in");
        if (!list.isArray())
            throw Error(Errc::Query, "$in requires an array");
        for (const auto& e : list.array())
            if (equalValues(value, e)) return true;
        return false;
    }
    if (op == "$near") {
        // { "<key>.lat": { "$near": { lat, long, dist } } }: haversine
        // distance between the item's lat/long pair and the target
        // coordinates within `dist` meters (spec quickreference
        // "Location/GPS"). The matched value is the item's latitude; the
        // longitude is read from the sibling "...long" key.
        Json spec = cond.get("$near");
        double lat = spec.get("lat").asNumber(0);
        double lon = spec.get("long").asNumber(0);
        double dist = spec.get("dist").asNumber(10000);
        if (value.isNull() || meta.isNull()) return false;
        std::string lonKey = key;
        auto pos = lonKey.rfind("lat");
        if (pos != std::string::npos)
            lonKey.replace(pos, 3, "long");
        Json itemLon = meta.getPath(lonKey);
        if (itemLon.isNull()) return false;
        return Query::distanceMeters(value.asNumber(0),
                                     itemLon.asNumber(0), lat, lon) <= dist;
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

double Query::distanceMeters(double lat1, double lon1, double lat2,
                             double lon2) {
    constexpr double pi = 3.14159265358979323846;
    auto rad = [](double deg) { return deg * pi / 180.0; };
    constexpr double radius = 6371000.0; // mean Earth radius, meters
    double dlat = rad(lat2 - lat1);
    double dlon = rad(lon2 - lon1);
    double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
               std::cos(rad(lat1)) * std::cos(rad(lat2)) *
                   std::sin(dlon / 2) * std::sin(dlon / 2);
    double c = 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
    return radius * c;
}

} // namespace metafs
