#include "adapters/geo/GeonamesLookup.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <mutex>
#include <sstream>

namespace metafs {
namespace geo {
namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::vector<std::string> splitTs(const std::string& line) {
    std::vector<std::string> out;
    std::stringstream ss(line);
    std::string cell;
    while (std::getline(ss, cell, '\t')) out.push_back(cell);
    return out;
}

// Minimal fallback table: enough for tests and offline installs; a real
// cities500 dump (100k+ rows) overrides it entirely.
struct FallbackEntry {
    const char* city;
    const char* country;
    double lat;
    double lon;
    int64_t population;
};

const std::vector<FallbackEntry>& fallbackEntries() {
    static const std::vector<FallbackEntry> entries = {
        {"Berlin", "DE", 52.520008, 13.404954, 3664088},
        {"Hamburg", "DE", 53.551085, 9.993682, 1841179},
        {"Munich", "DE", 48.135125, 11.581981, 1471508},
        {"Paris", "FR", 48.856613, 2.352222, 2148000},
        {"Lyon", "FR", 45.764043, 4.835659, 513275},
        {"London", "GB", 51.507351, -0.127758, 8908081},
        {"Vienna", "AT", 48.208174, 16.373819, 1897491},
        {"Vienna", "US", 38.901225, -77.265259, 16214},
        {"Zurich", "CH", 47.376886, 8.541694, 415367},
        {"Warsaw", "PL", 52.229676, 21.012229, 1790658},
        {"New York", "US", 40.712775, -74.005973, 8398748},
        {"Denver", "US", 39.739236, -104.990251, 727211},
        {"Portland", "US", 45.515232, -122.678385, 653115},
        {"Tokyo", "JP", 35.689487, 139.691706, 13929286},
        {"Sydney", "AU", -33.868820, 151.209290, 5231147},
        {"Toronto", "CA", 43.653226, -79.383184, 2930000},
    };
    return entries;
}

}  // namespace

GeonamesLookup::GeonamesLookup(const std::string& path) : path_(path) {}

void GeonamesLookup::load() {
    if (loaded_) return;
    loaded_ = true;
    if (!path_.empty()) {
        std::ifstream f(path_);
        if (f) {
            std::string line;
            while (std::getline(f, line)) {
                if (line.empty() || line[0] == '#' || line.size() < 3)
                    continue;
                auto cells = splitTs(line);
                if (cells.size() < 5) continue;
                try {
                    Entry e;
                    e.city = cells[0];
                    e.lat = std::stod(cells[3]);
                    e.lon = std::stod(cells[4]);
                    e.country = cells.size() > 7 ? cells[7] : "";
                    e.population = cells.size() > 13 && !cells[13].empty()
                                       ? std::stoll(cells[13])
                                       : 0;
                    entries_.push_back(e);
                } catch (...) {
                    // malformed row: skip
                }
            }
        }
    }
    if (entries_.empty()) {
        for (const auto& fb : fallbackEntries()) {
            Entry e;
            e.city = fb.city;
            e.country = fb.country;
            e.lat = fb.lat;
            e.lon = fb.lon;
            e.population = fb.population;
            entries_.push_back(e);
        }
    }
}

bool GeonamesLookup::resolve(const std::string& city,
                             const std::string& country, Place& out) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    load();
    std::string want = toLower(city);
    std::string wantCountry = toLower(country);
    if (want.empty()) return false;
    const Entry* best = nullptr;
    for (const auto& e : entries_) {
        if (toLower(e.city) != want) continue;
        if (!wantCountry.empty() && toLower(e.country) != wantCountry)
            continue;
        if (!best || e.population > best->population) best = &e;
    }
    if (best) {
        out.city = best->city;
        out.country = best->country;
        out.lat = best->lat;
        out.lon = best->lon;
        return true;
    }
    return false;
}

std::unique_ptr<GeoLookup> makeGeonamesLookup(const std::string& path) {
    return std::unique_ptr<GeoLookup>(new GeonamesLookup(path));
}

}  // namespace geo
}  // namespace metafs
