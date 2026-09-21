#include "adapters/cli/SmartValues.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <regex>
#include <vector>

namespace metafs {

namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    return s;
}

bool parseNumericWithUnit(const std::string& text, double& number,
                          std::string& unit) {
    static std::regex re(
        R"(^\s*([0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?)\s*([A-Za-z%"']*)\s*$)");
    std::smatch m;
    if (!std::regex_match(text, m, re)) return false;
    number = std::stod(m[1].str());
    unit = toLower(m[2].str());
    return true;
}

double durationToSeconds(const std::string& unit) {
    if (unit == "ns") return 1e-9;
    if (unit == "us") return 1e-6;
    if (unit == "ms") return 1e-3;
    if (unit == "s" || unit == "sec" || unit == "secs" || unit == "second" ||
        unit == "seconds")
        return 1;
    if (unit == "m" || unit == "mi" || unit == "min" || unit == "mins" ||
        unit == "minute" || unit == "minutes")
        return 60;
    if (unit == "h" || unit == "hr" || unit == "hrs" || unit == "hour" ||
        unit == "hours")
        return 3600;
    if (unit == "d" || unit == "dy" || unit == "day" || unit == "days")
        return 86400;
    if (unit == "w" || unit == "wk" || unit == "wks" || unit == "week" ||
        unit == "weeks")
        return 604800;
    if (unit == "mo" || unit == "mos" || unit == "mon" || unit == "mons" ||
        unit == "month" || unit == "months")
        return 30.5 * 86400;
    if (unit == "y" || unit == "yr" || unit == "yrs" || unit == "year" ||
        unit == "years")
        return 365.25 * 86400;
    if (unit == "de" || unit == "dec" || unit == "decade" || unit == "decades")
        return 10 * 365.25 * 86400;
    if (unit == "ce" || unit == "cen" || unit == "cents" || unit == "century" ||
        unit == "centuries")
        return 100 * 365.25 * 86400;
    if (unit == "mil" || unit == "millenia") return 1000 * 365.25 * 86400;
    return -1;
}

} // namespace

bool parseStorageSize(const std::string& text, double& bytesOut) {
    static std::map<std::string, double> units = {
        {"kb", 1024.0},   {"kib", 1024.0},  {"mb", 1024.0 * 1024},
        {"mib", 1024.0 * 1024}, {"gb", 1024.0 * 1024 * 1024},
        {"gib", 1024.0 * 1024 * 1024}, {"tb", 1024.0 * 1024 * 1024 * 1024},
        {"tib", 1024.0 * 1024 * 1024 * 1024},
        {"pb", 1024.0 * 1024 * 1024 * 1024 * 1024},
        {"eb", 1024.0 * 1024 * 1024 * 1024 * 1024 * 1024},
    };
    double n;
    std::string unit;
    if (!parseNumericWithUnit(text, n, unit)) return false;
    auto it = units.find(unit);
    if (it == units.end()) return false;
    bytesOut = n * it->second;
    return true;
}

bool parseLargeNumber(const std::string& text, double& out) {
    static std::map<std::string, double> units = {
        {"k", 1e3}, {"m", 1e6}, {"g", 1e9}, {"t", 1e12},
        {"p", 1e15}, {"e", 1e18}, {"z", 1e21}, {"y", 1e24},
    };
    double n;
    std::string unit;
    if (!parseNumericWithUnit(text, n, unit)) return false;
    auto it = units.find(unit);
    if (it == units.end()) return false;
    out = n * it->second;
    return true;
}

bool parseDistance(const std::string& text, double& metersOut) {
    static std::map<std::string, double> units = {
        {"nm", 1e-9}, {"um", 1e-6}, {"mm", 1e-3}, {"cm", 1e-2},
        {"dm", 1e-1}, {"m", 1.0}, {"mt", 1.0}, {"km", 1e3},
        {"in", 0.0254}, {"ft", 0.3048}, {"mi", 1609.34},
        {"nmi", 1852.0}, {"au", 149597870.7}, {"ly", 9.4607e15},
        {"pc", 3.0856776e16},
    };
    double n;
    std::string unit;
    if (!parseNumericWithUnit(text, n, unit)) return false;
    // bare ' and " units
    if (unit == "\"" || unit == "''") unit = "in";
    if (unit == "'" || unit == "'") unit = "ft";
    auto it = units.find(unit);
    if (it == units.end()) return false;
    metersOut = n * it->second;
    return true;
}

bool parseDuration(const std::string& text, double& secondsOut) {
    double n;
    std::string unit;
    if (!parseNumericWithUnit(text, n, unit)) return false;
    double sec = durationToSeconds(unit);
    if (sec <= 0) return false;
    secondsOut = n * sec;
    return true;
}

bool parseRelativeDate(const std::string& text, double& epochOut) {
    static std::regex re(R"(^\s*(.+?)\s+(ago|ahead)\s*$)");
    std::smatch m;
    if (!std::regex_match(text, m, re)) return false;
    double secs;
    if (!parseDuration(m[1].str(), secs)) return false;
    double now = static_cast<double>(::time(nullptr));
    epochOut = m[2].str() == "ago" ? now - secs : now + secs;
    return true;
}

bool parseAbsoluteDate(const std::string& text, double& epochOut) {
    std::string s = trim(text);
    // BC / AD
    static std::regex bcRe(R"(^\s*([0-9]+)\s*BC\s*$)", std::regex::icase);
    static std::regex adRe(R"(^\s*([0-9]+)\s*AD\s*$)", std::regex::icase);
    std::smatch m;
    if (std::regex_match(s, m, bcRe)) {
        int64_t year = std::stoll(m[1].str()) - 1;
        std::tm tmv{};
        tmv.tm_year = static_cast<int>(year) - 1900;
        tmv.tm_mon = 6;   // half year in: July
        tmv.tm_mday = 2;  // mid of the month per spec
        tmv.tm_hour = 0;
        tmv.tm_min = 0;
        tmv.tm_sec = 0;
        tmv.tm_isdst = 0;
        epochOut = static_cast<double>(::timegm(&tmv));
        return true;
    }
    if (std::regex_match(s, m, adRe)) {
        int64_t year = std::stoll(m[1].str());
        std::tm tmv{};
        tmv.tm_year = static_cast<int>(year) - 1900;
        tmv.tm_mon = 6;
        tmv.tm_mday = 2;
        tmv.tm_isdst = 0;
        epochOut = static_cast<double>(::timegm(&tmv));
        return true;
    }
    // YYYY[; /M[; /D[ HH:MM[:SS]]]] with completion to mid-points
    std::vector<std::string> parts;
    std::string cur;
    for (char c : s) {
        if (c == '/' || c == ' ' || c == ':') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    parts.push_back(cur);
    if (parts.empty() || parts[0].empty()) return false;
    bool numeric = true;
    for (char c : parts[0])
        if (!std::isdigit(static_cast<unsigned char>(c))) numeric = false;
    if (!numeric || parts[0].size() != 4) return false;
    int year = std::stoi(parts[0]);
    int month = 7, day = 2, hour = 0, min = 0, sec = 0;
    if (parts.size() >= 2 && !parts[1].empty()) {
        month = std::stoi(parts[1]);
        if (parts.size() == 2) {
            day = 15;  // half month in
        } else {
            day = 1;
        }
    }
    if (parts.size() >= 3 && !parts[2].empty()) {
        day = std::stoi(parts[2]);
        if (parts.size() == 3) hour = 12;  // half day in
    }
    if (parts.size() >= 5) {
        hour = std::stoi(parts[3]);
        min = std::stoi(parts[4]);
        if (parts.size() >= 6) sec = std::stoi(parts[5]);
    }
    if (month < 1 || month > 12 || day < 1 || day > 31) return false;
    std::tm tmv{};
    tmv.tm_year = year - 1900;
    tmv.tm_mon = month - 1;
    tmv.tm_mday = day;
    tmv.tm_hour = hour;
    tmv.tm_min = min;
    tmv.tm_sec = sec;
    tmv.tm_isdst = 0;
    epochOut = static_cast<double>(::timegm(&tmv));
    return true;
}

Json parseSmartValue(const std::string& text) {
    std::string s = trim(text);
    if (s.empty()) return Json();
    double v;
    // percent
    if (s.back() == '%') {
        try {
            return Json(std::stod(s.substr(0, s.size() - 1)) / 100.0);
        } catch (...) {
            return Json(s);
        }
    }
    // storage size (KB/MB/..., KiB/MiB/...)
    if (parseStorageSize(s, v)) return Json(v);
    // large numbers: uppercase K/M/G/T/P/E/Z/Y (case-sensitive per spec:
    // 5M = 5 million, 5m = 5 minutes)
    if (!s.empty() && s.size() >= 2) {
        char last = s.back();
        if (last >= 'A' && last <= 'Z') {
            if (parseLargeNumber(s, v)) return Json(v);
        }
    }
    // duration
    if (parseDuration(s, v)) return Json(v);
    // distance
    if (parseDistance(s, v)) return Json(v);
    // plain number
    try {
        size_t pos = 0;
        double d = std::stod(s, &pos);
        if (pos == s.size()) return Json(d);
    } catch (...) {
    }
    return Json(s);
}

std::string formatEpoch(double epoch) {
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tmv{};
    ::gmtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y/%m/%d %H:%M:%S", &tmv);
    return buf;
}

Json smartExpressionQuery(const std::string& key, const std::string& expr) {
    std::string s = trim(expr);
    // range a..b
    auto pos = s.find("..");
    if (pos != std::string::npos) {
        std::string a = trim(s.substr(0, pos));
        std::string b = trim(s.substr(pos + 2));
        Json cond = Json::makeObject();
        double va = 0, vb = 0;
        // dates in ranges must contain a date separator (YYYY/MM...) so
        // plain numbers like 1000..2000 are numeric ranges
        bool looksDate = (a.find('/') != std::string::npos) &&
                         (b.find('/') != std::string::npos);
        if (looksDate && parseAbsoluteDate(a, va) &&
            parseAbsoluteDate(b, vb)) {
            cond.set("$gte", va);
            cond.set("$lte", vb);
        } else {
            Json ja = parseSmartValue(a);
            Json jb = parseSmartValue(b);
            if (ja.isNumber()) cond.set("$gte", ja);
            if (jb.isNumber()) cond.set("$lte", jb);
        }
        Json q = Json::makeObject();
        q.set(key, cond);
        return q;
    }
    // about ~x: +/- 15% (numerical), or "around a date" -> $gte/$lte window
    if (!s.empty() && s[0] == '~') {
        std::string x = trim(s.substr(1));
        Json jv = parseSmartValue(x);
        if (jv.isNumber()) {
            double v = jv.asNumber();
            double margin = std::fabs(v) * 0.15;
            Json cond = Json::makeObject();
            cond.set("$gte", v - margin);
            cond.set("$lte", v + margin);
            Json q = Json::makeObject();
            q.set(key, cond);
            return q;
        }
    }
    Json q = Json::makeObject();
    q.set(key, parseSmartValue(s));
    return q;
}

Json termToQuery(const std::string& term) {
    // key:... or key=... or key>... etc.
    size_t sep = std::string::npos;
    for (size_t i = 0; i < term.size(); ++i) {
        char c = term[i];
        if ((c == ':' || c == '=' || c == '>' || c == '<' || c == '!') &&
            i > 0) {
            sep = i;
            break;
        }
    }
    if (sep == std::string::npos) {
        Json q = Json::makeObject();
        q.set("name", parseSmartValue(term));
        return q;
    }
    std::string key = term.substr(0, sep);
    std::string rest = term.substr(sep);
    // inequality operators (rest starts with the operator character)
    if (!rest.empty() && rest[0] == '>' && rest.size() > 1 &&
        rest[1] == '=') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$gte", parseSmartValue(rest.substr(2)));
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '<' && rest.size() > 1 && rest[1] == '=') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$lte", parseSmartValue(rest.substr(2)));
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '!') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        if (rest.size() > 1 && rest[1] == '=') {
            cond.set("$ne", parseSmartValue(rest.substr(2)));
        }
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '>') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$gt", parseSmartValue(rest.substr(1)));
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '<') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$lt", parseSmartValue(rest.substr(1)));
        q.set(key, cond);
        return q;
    }
    // ':' or '=' separator: strip it
    if (!rest.empty() && (rest[0] == ':' || rest[0] == '=')) {
        rest = rest.substr(1);
        // == verbatim
        if (rest.size() >= 1 && rest[0] == '=') {
            Json q = Json::makeObject();
            q.set(key, rest.substr(1));
            return q;
        }
    }
    // regex /term/i
    if (rest.size() >= 2 && rest.front() == '/') {
        auto closing = rest.find('/', 1);
        if (closing != std::string::npos) {
            std::string pattern = rest.substr(1, closing - 1);
            std::string options =
                closing + 1 < rest.size() ? rest.substr(closing + 1) : "";
            Json cond = Json::makeObject();
            cond.set("$regex", pattern);
            if (!options.empty()) cond.set("$options", options);
            Json q = Json::makeObject();
            q.set(key, cond);
            return q;
        }
    }
    // fts special key
    if (key == "fts") {
        Json q = Json::makeObject();
        q.set("fts", rest);
        return q;
    }
    // range / about / smart value
    return smartExpressionQuery(key, rest);
}

} // namespace metafs
