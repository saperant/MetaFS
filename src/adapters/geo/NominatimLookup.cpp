#include "adapters/geo/NominatimLookup.hpp"

#include "adapters/geo/GeonamesLookup.hpp"
#include "core/entities/Json.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace metafs {
namespace geo {
namespace {

std::string envOr(const char* name, const char* dflt) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string(dflt);
}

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

// Run the command template (URL token replaced) and capture stdout;
// empty on any failure.
std::string fetchUrl(const std::string& command, const std::string& url) {
    std::string cmd = command;
    size_t pos;
    while ((pos = cmd.find("URL")) != std::string::npos)
        cmd.replace(pos, 3, shellQuote(url));
    FILE* pipe = ::popen(cmd.c_str(), "r");
    if (!pipe) return "";
    std::string out;
    char buf[8192];
    size_t got;
    while ((got = std::fread(buf, 1, sizeof(buf), pipe)) > 0)
        out.append(buf, got);
    int status = ::pclose(pipe);
    return status == 0 ? out : "";
}

// The populated-place field Nominatim uses, most specific first.
std::string cityOf(const Json& address) {
    static const char* kKeys[] = {"city",   "town", "village",
                                  "municipality", "hamlet", "county"};
    for (const char* key : kKeys) {
        std::string v = address.get(key).asString("");
        if (!v.empty()) return v;
    }
    return "";
}

}  // namespace

NominatimLookup::NominatimLookup(std::string cachePath, std::string command)
    : cachePath_(std::move(cachePath)),
      command_(command.empty()
                   ? envOr("METAFS_GEOCODER_CMD",
                           "curl -sf -A 'MetaFS reverse geocoding' "
                           "--max-time 2 URL")
                   : std::move(command)) {}

bool NominatimLookup::resolve(const std::string& city,
                              const std::string& country, Place& out) {
    (void)city;
    (void)country;
    (void)out;
    return false;  // name -> coordinates stays with the local dump
}

void NominatimLookup::loadCache() {
    std::ifstream in(cachePath_);
    std::string line;
    while (std::getline(in, line)) {
        // <lat-key>\t<lon-key>\t<city>\t<country>
        auto t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        auto t2 = line.find('\t', t1 + 1);
        auto t3 = line.find('\t', t2 + 1);
        if (t2 == std::string::npos || t3 == std::string::npos) continue;
        try {
            long keyLat = std::stol(line.substr(0, t1));
            long keyLon = std::stol(line.substr(t1 + 1, t2 - t1 - 1));
            Place p;
            p.city = line.substr(t2 + 1, t3 - t2 - 1);
            p.country = line.substr(t3 + 1);
            cache_[{keyLat, keyLon}] = p;
        } catch (const std::exception&) {
            continue;  // corrupt line: skip
        }
    }
}

bool NominatimLookup::nearest(double lat, double lon, Place& out) {
    long keyLat = std::lround(lat * 100.0);  // ~1 km grid
    long keyLon = std::lround(lon * 100.0);
    std::lock_guard<std::mutex> lock(mtx_);
    if (!loaded_) {
        loadCache();
        loaded_ = true;
    }
    auto it = cache_.find({keyLat, keyLon});
    if (it != cache_.end()) {
        out = it->second;
        out.lat = lat;
        out.lon = lon;
        return true;
    }
    // Nominatim usage policy: at most one request per second
    auto now = std::chrono::steady_clock::now();
    if (lastCall_ != std::chrono::steady_clock::time_point{} &&
        now - lastCall_ < std::chrono::seconds(1))
        std::this_thread::sleep_until(lastCall_ + std::chrono::seconds(1));
    char coords[64];
    std::snprintf(coords, sizeof(coords), "%.5f", lat);
    std::string url = envOr("METAFS_GEOCODER_URL",
                            "https://nominatim.openstreetmap.org");
    url += "/reverse?format=jsonv2&lat=" + std::string(coords);
    std::snprintf(coords, sizeof(coords), "%.5f", lon);
    url += "&lon=" + std::string(coords) + "&zoom=10&accept-language=en";
    std::string body = fetchUrl(command_, url);
    lastCall_ = std::chrono::steady_clock::now();
    if (body.empty()) return false;
    Json j;
    if (!Json::parse(body, j) || !j.isObject()) return false;
    std::string city = cityOf(j.get("address"));
    std::string country = j.get("address").get("country_code").asString("");
    for (char& c : country)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (city.empty() && country.empty()) return false;
    Place p;
    p.city = city;
    p.country = country;
    p.lat = lat;
    p.lon = lon;
    cache_[{keyLat, keyLon}] = p;
    FILE* f = std::fopen(cachePath_.c_str(), "a");
    if (f) {
        std::fprintf(f, "%ld\t%ld\t%s\t%s\n", keyLat, keyLon, p.city.c_str(),
                     p.country.c_str());
        std::fclose(f);
    }
    out = p;
    return true;
}

GeoLookupChain::GeoLookupChain(std::unique_ptr<GeoLookup> primary,
                               std::unique_ptr<GeoLookup> fallback)
    : primary_(std::move(primary)), fallback_(std::move(fallback)) {}

bool GeoLookupChain::resolve(const std::string& city,
                             const std::string& country, Place& out) {
    if (primary_ && primary_->resolve(city, country, out)) return true;
    return fallback_ && fallback_->resolve(city, country, out);
}

bool GeoLookupChain::nearest(double lat, double lon, Place& out) {
    if (primary_ && primary_->nearest(lat, lon, out)) return true;
    return fallback_ && fallback_->nearest(lat, lon, out);
}

std::shared_ptr<GeoLookup> makeGeoLookup(const std::string& storageRoot) {
    if (envOr("METAFS_GEOCODER", "local") == "nominatim")
        return std::make_shared<GeoLookupChain>(
            std::make_unique<NominatimLookup>(storageRoot + "/geocache.tsv",
                                              ""),
            makeGeonamesLookup(storageRoot + "/cities500.txt"));
    return makeGeonamesLookup(storageRoot + "/cities500.txt");
}

}  // namespace geo
}  // namespace metafs
