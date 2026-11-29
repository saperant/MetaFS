#include "adapters/extractors/BuiltInTextSemantics.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <regex>
#include <string>
#include <vector>

namespace metafs {
namespace extract {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : text) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalpha(c))
            cur += static_cast<char>(std::tolower(c));
        else if (!cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// Days from civil date (Howard Hinnant's algorithm), portable epoch math.
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = static_cast<unsigned>(y - era * 400);
    unsigned mp = m > 2 ? m - 3 : m + 9;
    unsigned doy = (153 * mp + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

int64_t epochOf(int64_t year, unsigned month, unsigned day) {
    return daysFromCivil(year, month, day) * 86400;
}

unsigned daysInMonth(int64_t year, unsigned month) {
    static const unsigned d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        return leap ? 29 : 28;
    }
    return d[month - 1];
}

const std::map<std::string, unsigned>& monthNames() {
    static const std::map<std::string, unsigned> m = {
        {"january", 1}, {"february", 2}, {"march", 3}, {"april", 4},
        {"may", 5},    {"june", 6},     {"july", 7},   {"august", 8},
        {"september", 9},              {"october", 10}, {"november", 11},
        {"december", 12},               {"jan", 1},    {"feb", 2},
        {"mar", 3},    {"apr", 4},     {"jun", 6},    {"jul", 7},
        {"aug", 8},    {"sep", 9},     {"oct", 10},   {"nov", 11},
        {"dec", 12},
    };
    return m;
}

unsigned monthOf(const std::string& w) {
    auto it = monthNames().find(lower(w));
    return it == monthNames().end() ? 0 : it->second;
}

Json timingEntry(int64_t year, unsigned month, unsigned day, double margin,
                 double quality) {
    Json e = Json::makeObject();
    if (day > 0) e.set("day", static_cast<double>(day));
    if (month > 0) e.set("month", static_cast<double>(month));
    e.set("year", static_cast<double>(year));
    e.set("time", static_cast<double>(epochOf(year, month ? month : 1,
                                               day ? day : 1)));
    e.set("margin", margin);
    e.set("quality", quality);
    return e;
}

Json timings(const std::string& text) {
    Json out = Json::makeArray();
    const std::string months =
        "January|February|March|April|May|June|July|August|September|"
        "October|November|December|Jan|Feb|Mar|Apr|Jun|Jul|Aug|Sep|Oct|"
        "Nov|Dec";
    std::regex iso(R"(\b([0-9]{4})[-/]([0-9]{1,2})[-/]([0-9]{1,2})\b)");
    std::regex monDayYear("\\b(" + months +
                          ")\\s+([0-9]{1,2})(?:st|nd|rd|th)?\\s*,?\\s*"
                          "([0-9]{4})\\b",
                          std::regex::icase);
    std::regex dayMonYear("\\b([0-9]{1,2})(?:st|nd|rd|th)?\\s+(" + months +
                          ")\\s*,?\\s*([0-9]{4})\\b",
                          std::regex::icase);
    std::regex monOfYear("\\b(" + months + ")\\s+of\\s+([0-9]{4})\\b",
                         std::regex::icase);
    std::regex ad(R"(\b([0-9]{1,4})\s*(?:A\.D\.|AD)(?![A-Za-z]))",
                  std::regex::icase);
    std::regex bc(R"(\b([0-9][0-9,]{0,8})\s*(?:B\.C\.|BC)(?![A-Za-z]))",
                  std::regex::icase);
    std::regex year(R"(\b(1[0-9]{3}|20[0-9]{2})\b)");
    auto add = [&](const Json& e) {
        if (out.size() < 50) out.push(e);
    };
    for (std::sregex_iterator it(text.begin(), text.end(), iso), end;
         it != end; ++it) {
        int64_t y = std::stoll((*it)[1].str());
        unsigned mo = static_cast<unsigned>(std::stoul((*it)[2].str()));
        unsigned dy = static_cast<unsigned>(std::stoul((*it)[3].str()));
        if (mo < 1 || mo > 12 || dy < 1 || dy > 31) continue;
        add(timingEntry(y, mo, dy, 86400.0, 1.5));
    }
    for (std::sregex_iterator it(text.begin(), text.end(), monDayYear), end;
         it != end; ++it) {
        unsigned mo = monthOf((*it)[1].str());
        if (!mo) continue;
        unsigned dy = static_cast<unsigned>(std::stoul((*it)[2].str()));
        int64_t y = std::stoll((*it)[3].str());
        if (dy < 1 || dy > 31) continue;
        add(timingEntry(y, mo, dy, 86400.0, 1.4));
    }
    for (std::sregex_iterator it(text.begin(), text.end(), dayMonYear), end;
         it != end; ++it) {
        unsigned dy = static_cast<unsigned>(std::stoul((*it)[1].str()));
        unsigned mo = monthOf((*it)[2].str());
        int64_t y = std::stoll((*it)[3].str());
        if (!mo || dy < 1 || dy > 31) continue;
        add(timingEntry(y, mo, dy, 86400.0, 1.4));
    }
    for (std::sregex_iterator it(text.begin(), text.end(), monOfYear), end;
         it != end; ++it) {
        unsigned mo = monthOf((*it)[1].str());
        int64_t y = std::stoll((*it)[2].str());
        if (!mo) continue;
        double margin = static_cast<double>(daysInMonth(y, mo)) * 86400.0;
        add(timingEntry(y, mo, 0, margin, 1.2));
    }
    for (std::sregex_iterator it(text.begin(), text.end(), ad), end; it != end;
         ++it) {
        int64_t y = std::stoll((*it)[1].str());
        add(timingEntry(y, 0, 0, 31536000.0, 1.0));
    }
    for (std::sregex_iterator it(text.begin(), text.end(), bc), end; it != end;
         ++it) {
        std::string n = (*it)[1].str();
        n.erase(std::remove(n.begin(), n.end(), ','), n.end());
        int64_t y = -std::stoll(n) + 1;  // 20BC -> year -19
        add(timingEntry(y, 0, 0, 31536000.0, 1.0));
    }
    for (std::sregex_iterator it(text.begin(), text.end(), year), end; it != end;
         ++it) {
        int64_t y = std::stoll((*it)[1].str());
        add(timingEntry(y, 0, 0, 31536000.0, 1.0));
    }
    return out;
}

struct UnitInfo {
    const char* type;
    const char* unit;
};

const std::map<std::string, UnitInfo>& unitTable() {
    static const std::map<std::string, UnitInfo> t = {
        {"kg", {"mass", "kilogram"}},   {"g", {"mass", "gram"}},
        {"lb", {"mass", "pound"}},      {"lbs", {"mass", "pound"}},
        {"pound", {"mass", "pound"}},  {"pounds", {"mass", "pound"}},
        {"oz", {"mass", "ounce"}},      {"km", {"distance", "kilometer"}},
        {"m", {"distance", "meter"}},   {"cm", {"distance", "centimeter"}},
        {"mm", {"distance", "millimeter"}}, {"mi", {"distance", "mile"}},
        {"ft", {"distance", "foot"}},   {"in", {"distance", "inch"}},
        {"l", {"volume", "liter"}},     {"liter", {"volume", "liter"}},
        {"litre", {"volume", "liter"}}, {"ml", {"volume", "milliliter"}},
        {"gal", {"volume", "gallon"}},  {"gallon", {"volume", "gallon"}},
        {"usd", {"currency", "USD"}},   {"$", {"currency", "USD"}},
        {"eur", {"currency", "EUR"}},   {"gbp", {"currency", "GBP"}},
        {"s", {"time", "second"}},      {"sec", {"time", "second"}},
        {"min", {"time", "minute"}},    {"h", {"time", "hour"}},
        {"hr", {"time", "hour"}},       {"day", {"time", "day"}},
        {"days", {"time", "day"}},
    };
    return t;
}

Json quantities(const std::string& text) {
    Json out = Json::makeArray();
    std::regex re(R"(([0-9][0-9,]*(?:\.[0-9]+)?)\s*([A-Za-z%$]+)?)");
    for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end;
         ++it) {
        if (out.size() >= 100) break;
        std::string ns = (*it)[1].str();
        ns.erase(std::remove(ns.begin(), ns.end(), ','), ns.end());
        double n = std::stod(ns);
        std::string unit = lower((*it)[2].str());
        Json e = Json::makeObject();
        e.set("quantity", n);
        if (unit.empty()) {
            e.set("type", ns.find('.') == std::string::npos ? "integer"
                                                            : "float");
            e.set("quality", 1.0);
        } else if (unit == "%" || unit == "percent") {
            e.set("percent", n);
            e.set("quantity", n / 100.0);
            e.set("type", "percent");
            e.set("quality", 1.0);
        } else {
            auto uit = unitTable().find(unit);
            if (uit != unitTable().end()) {
                e.set("type", uit->second.type);
                e.set("unit", uit->second.unit);
                e.set("quality", 1.0);
            } else if (unit.size() >= 2 &&
                       std::all_of(unit.begin(), unit.end(),
                                   [](unsigned char c) {
                                       return std::isalpha(c) != 0;
                                   })) {
                e.set("kind", unit);
                e.set("type", "named");
                e.set("quality", 0.8);
            } else {
                continue;
            }
        }
        out.push(e);
    }
    return out;
}

Json entities(const std::string& text) {
    std::regex re(R"(\b([A-Z][a-z]+(?:[ \t]+[A-Z][a-z]+)+)\b)");
    std::map<std::string, int64_t> counts;
    std::map<std::string, std::string> types;
    for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end;
         ++it) {
        std::string name = (*it)[1].str();
        ++counts[name];
        std::string low = lower(name);
        std::string type = "individual";
        if (low.find("university") != std::string::npos ||
            low.find("institute") != std::string::npos ||
            low.find("organization") != std::string::npos)
            type = "organization";
        else if (low.find("inc") != std::string::npos ||
                 low.find("ltd") != std::string::npos ||
                 low.find("corp") != std::string::npos ||
                 low.find("gmbh") != std::string::npos ||
                 low.find("company") != std::string::npos)
            type = "company";
        types[name] = type;
    }
    std::vector<std::pair<std::string, int64_t>> rows(counts.begin(),
                                                      counts.end());
    std::stable_sort(rows.begin(), rows.end(),
                     [](const auto& a, const auto& b) {
                         if (a.second != b.second) return a.second > b.second;
                         return a.first < b.first;
                     });
    Json out = Json::makeArray();
    for (const auto& r : rows) {
        if (out.size() >= 20) break;
        Json e = Json::makeObject();
        e.set("name", r.first);
        e.set("type", types[r.first]);
        e.set("count", static_cast<double>(r.second));
        out.push(e);
    }
    return out;
}

const std::vector<std::string>& positiveWords() {
    static const std::vector<std::string> w = {
        "good", "great", "excellent", "happy", "love", "wonderful",
        "amazing", "best", "win", "success", "beautiful", "enjoy",
        "joy", "brilliant", "fantastic", "delightful", "peace", "hope"};
    return w;
}

const std::vector<std::string>& negativeWords() {
    static const std::vector<std::string> w = {
        "bad", "terrible", "awful", "hate", "sad", "angry", "pain",
        "fail", "lose", "ugly", "poor", "fear", "war", "death",
        "horrible", "miserable", "sorry"};
    return w;
}

int64_t countWord(const std::vector<std::string>& ws,
                  const std::string& w) {
    return std::count(ws.begin(), ws.end(), w);
}

Json sentiments(const std::vector<std::string>& ws) {
    int64_t pos = 0, neg = 0, negations = 0;
    for (const auto& w : positiveWords()) pos += countWord(ws, w);
    for (const auto& w : negativeWords()) neg += countWord(ws, w);
    negations = countWord(ws, "not") + countWord(ws, "never") +
                countWord(ws, "nothing");
    int64_t matched = pos + neg;
    if (matched == 0 && negations == 0) return Json();
    double pd = static_cast<double>(pos);
    double nd = static_cast<double>(neg);
    double md = static_cast<double>(matched);
    double positive = matched ? 100.0 * pd / md : 0;
    double negative = matched ? 100.0 * nd / md : 0;
    double summary = matched ? 100.0 * (pd - nd) / md : 0;
    std::string conclusion = "neutral";
    if (summary > 5) conclusion = "positive";
    else if (summary < -5) conclusion = "negative";
    Json pol = Json::makeObject();
    pol.set("conclusion", conclusion);
    pol.set("summary", summary);
    Json stats = Json::makeObject();
    stats.set("_all", static_cast<double>(ws.size()));
    stats.set("_match", static_cast<double>(matched));
    stats.set("positive", static_cast<double>(pos));
    stats.set("negative", static_cast<double>(neg));
    stats.set("negation", static_cast<double>(negations));
    Json s = Json::makeObject();
    s.set("positive", positive);
    s.set("negative", negative);
    s.set("negation", ws.empty()
                           ? 0.0
                           : 100.0 * static_cast<double>(negations) /
                                 static_cast<double>(ws.size()));
    s.set("polarity", pol);
    s.set("_quality", 100.0 * std::min(1.0, md / 20.0));
    s.set("_stats", stats);
    return s;
}

const std::map<std::string, std::vector<std::string>>& topicLexicon() {
    static const std::map<std::string, std::vector<std::string>> l = {
        {"science", {"science", "physics", "chemistry", "biology", "atom",
                     "molecule", "quantum", "experiment", "research",
                     "theory", "scientist"}},
        {"war", {"war", "battle", "soldier", "army", "weapon", "military",
                 "conflict", "fight"}},
        {"love", {"love", "heart", "kiss", "romance", "wedding", "passion"}},
        {"family", {"family", "mother", "father", "parent", "parents", "son",
                    "daughter", "brother", "sister", "child", "children"}},
        {"religion", {"god", "church", "prayer", "bible", "faith", "religion",
                      "spiritual", "holy"}},
        {"politics", {"government", "election", "president", "parliament",
                      "vote", "minister", "policy", "politics", "senate"}},
        {"economics", {"money", "market", "economy", "trade", "bank", "stock",
                       "business", "profit", "currency", "dollar", "euro"}},
        {"health", {"health", "doctor", "hospital", "medicine", "disease",
                    "patient", "clinic", "therapy"}},
        {"nature", {"nature", "forest", "river", "mountain", "animal", "tree",
                    "sea", "ocean", "flower"}},
        {"art", {"art", "painting", "music", "museum", "poem", "novel",
                 "sculpture", "theatre"}},
        {"history", {"history", "historical", "ancient", "century", "king",
                     "empire"}},
        {"emotion", {"emotion", "fear", "anger", "joy", "sadness",
                     "happiness"}},
    };
    return l;
}

Json topics(const std::vector<std::string>& ws) {
    std::map<std::string, int64_t> raw;
    int64_t match = 0;
    for (const auto& kv : topicLexicon()) {
        int64_t c = 0;
        for (const auto& w : kv.second) c += countWord(ws, w);
        if (c > 0) {
            raw[kv.first] = c;
            match += c;
        }
    }
    if (raw.empty()) return Json();
    int64_t maxc = 0;
    for (const auto& kv : raw) maxc = std::max(maxc, kv.second);
    Json t = Json::makeObject();
    for (const auto& kv : raw)
        t.set(kv.first, static_cast<double>(kv.second) /
                            static_cast<double>(maxc));
    Json stats = Json::makeObject();
    stats.set("all", static_cast<double>(ws.size()));
    stats.set("match", static_cast<double>(match));
    t.set("_stats", stats);
    return t;
}

}  // namespace

bool BuiltInTextSemantics::applies(const std::string& mime) const {
    return mime.rfind("text/", 0) == 0 || mime == "application/json";
}

Json BuiltInTextSemantics::analyze(const uint8_t* data, size_t size,
                                   const std::string& /*mime*/) const {
    std::string text(reinterpret_cast<const char*>(data), size);
    std::vector<std::string> ws = words(text);
    Json result = Json::makeObject();
    Json t = timings(text);
    if (t.isArray() && t.size() > 0) result.set("timings", t);
    Json q = quantities(text);
    if (q.isArray() && q.size() > 0) result.set("quantities", q);
    Json e = entities(text);
    if (e.isArray() && e.size() > 0) result.set("entities", e);
    Json s = sentiments(ws);
    if (s.isObject()) result.set("sentiments", s);
    Json top = topics(ws);
    if (top.isObject()) result.set("topics", top);
    if (result.size() == 0) return Json();
    return result;
}

}  // namespace extract
}  // namespace metafs
