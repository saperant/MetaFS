#include "adapters/cli/SmartValues.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

// Keys whose values are dates (epoch seconds) so smart dates apply to them.
bool dateKey(const std::string& key) {
    static const std::string time = "time";
    static const std::string date = "date";
    if (key.size() >= time.size() &&
        key.compare(key.size() - time.size(), time.size(), time) == 0)
        return true;
    if (key.size() >= date.size() &&
        key.compare(key.size() - date.size(), date.size(), date) == 0)
        return true;
    return false;
}

// Whole-unit equality window for a date key, per spec 3.2.2.3:
//   2014       -> 2014/01/01 00:00:00 >= t < 2015/01/01 00:00:00
//   2014/04    -> all of April 2014
//   2014/04/20 -> that entire day
//   full timestamp -> a one-second window
// Relative timing ("2dy ago") gets the about margin (+/- 15% of the
// duration), consistent with ~ on numbers.
bool dateEqualityWindow(const std::string& text, double& lo, double& hi) {
    std::string s = trim(text);
    double rel = 0;
    if (parseRelativeDate(s, rel)) {
        double secs = static_cast<double>(::time(nullptr)) - rel;
        double margin = std::fabs(secs) * 0.15;
        lo = rel - margin;
        hi = rel + margin;
        return true;
    }
    double mid = 0;
    if (!parseAbsoluteDate(s, mid)) return false;
    int slashes = static_cast<int>(
        std::count(s.begin(), s.end(), '/'));
    bool hasTime = s.find(':') != std::string::npos;
    if (hasTime) {
        lo = mid;
        hi = mid + 1.0;
        return true;
    }
    std::tm tmv{};
    std::time_t t = static_cast<std::time_t>(mid);
    ::gmtime_r(&t, &tmv);
    std::tm beg = tmv;
    std::tm end = tmv;
    if (slashes == 0) {
        beg.tm_mon = 0;
        beg.tm_mday = 1;
        beg.tm_hour = 0;
        beg.tm_min = 0;
        beg.tm_sec = 0;
        end = beg;
        end.tm_year += 1;
    } else if (slashes == 1) {
        beg.tm_mday = 1;
        beg.tm_hour = 0;
        beg.tm_min = 0;
        beg.tm_sec = 0;
        end = beg;
        end.tm_mon += 1;
    } else {
        beg.tm_hour = 0;
        beg.tm_min = 0;
        beg.tm_sec = 0;
        end = beg;
        end.tm_mday += 1;
    }
    lo = static_cast<double>(::timegm(&beg));
    hi = static_cast<double>(::timegm(&end));
    return true;
}

// Meaningful "about" window for a date key, per spec 3.2.2.3:
//   ~2014       -> all of 2014 (half-year midpoint, +/- 12 months)
//   ~2014/04    -> 2014/04/15 +/- 30 days
//   ~2014/04/20 -> 2014/04/20 12:00 +/- 24 hours
// Relative timing (~2dy ago) gets the 15% margin.
// The midpoint convention (half year/month/day in) matches the mmeta
// completion rules (spec 3.2.4).
bool dateAboutWindow(const std::string& text, double& lo, double& hi) {
    std::string s = trim(text);
    double rel = 0;
    if (parseRelativeDate(s, rel)) {
        double secs = static_cast<double>(::time(nullptr)) - rel;
        double margin = std::fabs(secs) * 0.15;
        lo = rel - margin;
        hi = rel + margin;
        return true;
    }
    double mid = 0;
    if (!parseAbsoluteDate(s, mid)) return false;
    int slashes = static_cast<int>(
        std::count(s.begin(), s.end(), '/'));
    bool hasTime = s.find(':') != std::string::npos;
    if (hasTime) {
        bool hasSeconds =
            std::count(s.begin(), s.end(), ':') >= 2;
        double margin = hasSeconds ? 60.0 : 3600.0;
        lo = mid - margin;
        hi = mid + margin;
        return true;
    }
    if (slashes == 0) {
        std::tm tmv{};
        std::time_t t = static_cast<std::time_t>(mid);
        ::gmtime_r(&t, &tmv);
        std::tm beg = tmv;
        beg.tm_mon = 0;
        beg.tm_mday = 1;
        beg.tm_hour = 0;
        beg.tm_min = 0;
        beg.tm_sec = 0;
        std::tm end = beg;
        end.tm_year += 1;
        lo = static_cast<double>(::timegm(&beg));
        hi = static_cast<double>(::timegm(&end));
        return true;
    }
    if (slashes == 1) {
        lo = mid - 30.0 * 86400.0;  // half month in: +/- 30 days
        hi = mid + 30.0 * 86400.0;
        return true;
    }
    lo = mid - 24.0 * 3600.0;  // half day in: +/- 24 hours
    hi = mid + 24.0 * 3600.0;
    return true;
}

// Whole-unit range for absolute dates, per spec 3.2.2.3:
//   2014..2015 -> 2014/01/01 00:00:00 >= t < 2015/01/01 00:00:00
// Both sides must parse as absolute dates; used only for date keys, so
// numeric epoch ranges (1400000000..1500000000) still fall through to the
// generic range (parseAbsoluteDate rejects them by digit count).
bool dateRange(const std::string& a, const std::string& b, double& lo,
               double& hi) {
    std::string sa = trim(a);
    int slashesA =
        static_cast<int>(std::count(sa.begin(), sa.end(), '/'));
    double midA = 0;
    if (!parseAbsoluteDate(a, midA)) return false;
    std::tm tmv{};
    std::time_t ta = static_cast<std::time_t>(midA);
    ::gmtime_r(&ta, &tmv);
    std::tm beg = tmv;
    if (slashesA == 0) beg.tm_mon = 0;
    beg.tm_mday = 1;
    beg.tm_hour = 0;
    beg.tm_min = 0;
    beg.tm_sec = 0;
    lo = static_cast<double>(::timegm(&beg));
    std::string sb = trim(b);
    int slashesB =
        static_cast<int>(std::count(sb.begin(), sb.end(), '/'));
    double midB = 0;
    if (!parseAbsoluteDate(b, midB)) return false;
    std::tm tmb{};
    std::time_t tbb = static_cast<std::time_t>(midB);
    ::gmtime_r(&tbb, &tmb);
    std::tm end = tmb;
    if (slashesB == 0) {
        end.tm_year += 1;
        end.tm_mon = 0;
        end.tm_mday = 1;
        end.tm_hour = 0;
        end.tm_min = 0;
        end.tm_sec = 0;
    } else if (slashesB == 1) {
        end.tm_mon += 1;
        end.tm_mday = 1;
        end.tm_hour = 0;
        end.tm_min = 0;
        end.tm_sec = 0;
    } else {
        end.tm_mday += 1;
        end.tm_hour = 0;
        end.tm_min = 0;
        end.tm_sec = 0;
    }
    hi = static_cast<double>(::timegm(&end));
    return true;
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
        {"zb", 1024.0 * 1024 * 1024 * 1024 * 1024 * 1024 * 1024},
        {"zib", 1024.0 * 1024 * 1024 * 1024 * 1024 * 1024 * 1024},
        {"yb", 1024.0 * 1024 * 1024 * 1024 * 1024 * 1024 * 1024 * 1024},
        {"yib", 1024.0 * 1024 * 1024 * 1024 * 1024 * 1024 * 1024 * 1024},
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
        tmv.tm_hour = 0;
        tmv.tm_min = 0;
        tmv.tm_sec = 0;
        tmv.tm_isdst = 0;
        epochOut = static_cast<double>(::timegm(&tmv));
        return true;
    }
    // YYYY[ /M[ /D[ HH:MM[:SS]]]] with completion to mid-points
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

// A smart value on a date-typed key: parses absolute dates, relative timing
// ("2dy ago"), and falls back to the generic smart value otherwise. This is
// what mmeta uses for --otime=2015 and what termToQuery uses for ctime:2015.
Json parseSmartDateValue(const std::string& text) {
    std::string s = trim(text);
    if (s.empty()) return Json();
    double epoch = 0;
    if (parseAbsoluteDate(s, epoch)) return Json(epoch);
    if (parseRelativeDate(s, epoch)) return Json(epoch);
    return parseSmartValue(s);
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
    bool isDateKey = dateKey(key);
    // range a..b
    auto pos = s.find("..");
    if (pos != std::string::npos) {
        std::string a = trim(s.substr(0, pos));
        std::string b = trim(s.substr(pos + 2));
        Json cond = Json::makeObject();
        double lo = 0, hi = 0;
        if (isDateKey && dateRange(a, b, lo, hi)) {
            cond.set("$gte", lo);
            cond.set("$lt", hi);
        } else {
            Json ja = isDateKey ? parseSmartDateValue(a) : parseSmartValue(a);
            Json jb = isDateKey ? parseSmartDateValue(b) : parseSmartValue(b);
            if (ja.isNumber()) cond.set("$gte", ja);
            if (jb.isNumber()) cond.set("$lte", jb);
        }
        Json q = Json::makeObject();
        q.set(key, cond);
        return q;
    }
    // about ~x: +/- 15% (numerical), or "around a date" -> window per spec
    if (!s.empty() && s[0] == '~') {
        std::string x = trim(s.substr(1));
        double lo = 0, hi = 0;
        if (isDateKey && dateAboutWindow(x, lo, hi)) {
            Json cond = Json::makeObject();
            cond.set("$gte", lo);
            cond.set("$lte", hi);
            Json q = Json::makeObject();
            q.set(key, cond);
            return q;
        }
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
    // equality on a date key: whole-unit window (2015 -> all of 2015) or
    // the about margin for relative timing
    if (isDateKey) {
        double lo = 0, hi = 0;
        if (dateEqualityWindow(s, lo, hi)) {
            Json cond = Json::makeObject();
            cond.set("$gte", lo);
            cond.set("$lt", hi);
            Json q = Json::makeObject();
            q.set(key, cond);
            return q;
        }
    }
    Json q = Json::makeObject();
    q.set(key, isDateKey ? parseSmartDateValue(s) : parseSmartValue(s));
    return q;
}

Json termToQuery(const std::string& term) {
    // bare regular expression: /term/ or /term/i on the name
    // (spec quickreference: mfind /term/ and mfind /term/i)
    if (term.size() >= 2 && term[0] == '/') {
        auto closing = term.rfind('/');
        if (closing != std::string::npos && closing > 0) {
            Json cond = Json::makeObject();
            cond.set("$regex", term.substr(1, closing - 1));
            if (closing + 1 < term.size())
                cond.set("$options", term.substr(closing + 1));
            Json q = Json::makeObject();
            q.set("name", cond);
            return q;
        }
    }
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
        cond.set("$gte",
                 dateKey(key) ? parseSmartDateValue(rest.substr(2))
                              : parseSmartValue(rest.substr(2)));
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '<' && rest.size() > 1 &&
        rest[1] == '=') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$lte",
                 dateKey(key) ? parseSmartDateValue(rest.substr(2))
                              : parseSmartValue(rest.substr(2)));
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '!') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        if (rest.size() > 1 && rest[1] == '=') {
            cond.set("$ne",
                     dateKey(key) ? parseSmartDateValue(rest.substr(2))
                                  : parseSmartValue(rest.substr(2)));
        }
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '>') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$gt",
                 dateKey(key) ? parseSmartDateValue(rest.substr(1))
                              : parseSmartValue(rest.substr(1)));
        q.set(key, cond);
        return q;
    }
    if (!rest.empty() && rest[0] == '<') {
        Json q = Json::makeObject();
        Json cond = Json::makeObject();
        cond.set("$lt",
                 dateKey(key) ? parseSmartDateValue(rest.substr(1))
                              : parseSmartValue(rest.substr(1)));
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
    // tag is the natural spelling of the tags key (US-19:
    // "mfs find tag:proj/thesis")
    if (key == "tag") key = "tags";
    // fts special key
    if (key == "fts") {
        Json q = Json::makeObject();
        q.set("fts", rest);
        return q;
    }
    // location special key (spec quickreference "Location/GPS"):
    //   location:Berlin                  -> city, default 10km range
    //   location:city=Berlin,dist=200km  -> explicit city + range
    //   location:lat=40,long=7           -> raw coordinates
    //   location:                        -> any item with location info
    if (key == "location") {
        std::string body = rest;
        // strip the separator if present (":" or "=")
        if (!body.empty() && (body[0] == ':' || body[0] == '='))
            body = body.substr(1);
        std::string city, country, latStr, longStr, distStr;
        bool bare = true;
        // comma-separated k=v pairs (or a bare city name)
        std::vector<std::string> parts;
        std::string cur;
        for (char c : body) {
            if (c == ',') {
                parts.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        parts.push_back(cur);
        for (const auto& part : parts) {
            auto eq = part.find('=');
            if (eq == std::string::npos) continue;
            std::string k = part.substr(0, eq);
            std::string v = part.substr(eq + 1);
            bare = false;
            if (k == "city") city = v;
            else if (k == "country") country = v;
            else if (k == "lat") latStr = v;
            else if (k == "long") longStr = v;
            else if (k == "dist") distStr = v;
        }
        if (bare && !body.empty()) city = body;
        if (city.empty() && latStr.empty()) {
            // "location:" -> any item that has coordinates
            Json q = Json::makeObject();
            Json cond = Json::makeObject();
            cond.set("$exists", 1);
            q.set("location.lat", cond);
            return q;
        }
        Json loc = Json::makeObject();
        if (!latStr.empty()) {
            // raw coordinates: emit a $near query directly
            Json near = Json::makeObject();
            Json coord = Json::makeObject();
            coord.set("lat", parseSmartValue(latStr));
            coord.set("long", parseSmartValue(longStr));
            double meters = 10000;
            if (!distStr.empty()) parseDistance(distStr, meters);
            coord.set("dist", meters);
            near.set("$near", coord);
            Json q = Json::makeObject();
            q.set("location.lat", near);
            return q;
        }
        // city form: resolved server-side by AccessService (coordinates
        // come from the geo lookup, not from the client)
        loc.set("city", city);
        if (!country.empty()) loc.set("country", country);
        double meters = 10000; // spec default: 10km
        if (!distStr.empty() && !parseDistance(distStr, meters)) {
            meters = 10000;
        }
        loc.set("dist", meters);
        Json q = Json::makeObject();
        q.set("location", loc);
        return q;
    }
    // range / about / smart value
    return smartExpressionQuery(key, rest);
}

// Combine several mfind-style terms into one AND query. "fts:<word>" terms
// are collected separately (the caller intersects fts results with the
// metadata query). Bare terms are name searches.
Json termsToQuery(const std::vector<std::string>& terms,
                  std::vector<std::string>& ftsTerms) {
    Json andArr = Json::makeArray();
    for (const auto& term : terms) {
        Json q = termToQuery(term);
        if (q.contains("fts")) {
            ftsTerms.push_back(q.get("fts").asString());
            continue;
        }
        andArr.push(q);
    }
    if (andArr.size() == 0) return Json();
    if (andArr.size() == 1) return andArr.array()[0];
    Json out = Json::makeObject();
    out.set("$and", andArr);
    return out;
}

} // namespace metafs
