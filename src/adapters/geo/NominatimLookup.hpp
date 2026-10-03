#pragma once

#include "core/ports/geo/GeoLookup.hpp"

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace metafs {
namespace geo {

// Nominatim (OpenStreetMap) reverse geocoding adapter: nearest() asks
// https://nominatim.openstreetmap.org/reverse by shelling out to curl
// (same pattern as the pdftotext/unzip text providers — no linked
// HTTP/TLS dependency). Results are cached in memory and persisted in
// <cachePath> on a ~1 km grid (coordinates rounded to two decimals),
// so bulk imports of photos from one area make one request. A 1 s
// throttle honors the Nominatim usage policy; heavy use should
// install a cities500 dump or self-host instead.
// resolve() (city -> coordinates) is not offered by the service
// adapter: it returns false and a chain falls back to the local dump.
class NominatimLookup : public GeoLookup {
public:
    // cachePath: e.g. <storage-root>/geocache.tsv. command: a command
    // template in which the URL token is replaced with the
    // shell-quoted request URL; "" reads METAFS_GEOCODER_CMD
    // (default: curl with a 2 s timeout).
    NominatimLookup(std::string cachePath, std::string command);
    bool resolve(const std::string& city, const std::string& country,
                 Place& out) override;
    bool nearest(double lat, double lon, Place& out) override;

private:
    void loadCache();

    std::string cachePath_;
    std::string command_;
    std::mutex mtx_;
    bool loaded_ = false;
    // ~1 km grid key (rounded to two decimals) -> resolved place
    std::map<std::pair<long, long>, Place> cache_;
    std::chrono::steady_clock::time_point lastCall_{};
};

// Tries primary first and falls back when it reports false (both
// directions). Offline-first wiring uses local-first/remote or
// remote-first/local.
class GeoLookupChain : public GeoLookup {
public:
    GeoLookupChain(std::unique_ptr<GeoLookup> primary,
                   std::unique_ptr<GeoLookup> fallback);
    bool resolve(const std::string& city, const std::string& country,
                 Place& out) override;
    bool nearest(double lat, double lon, Place& out) override;

private:
    std::unique_ptr<GeoLookup> primary_;
    std::unique_ptr<GeoLookup> fallback_;
};

// Wiring for the binaries: METAFS_GEOCODER=nominatim returns
// remote-first with the local Geonames dump as fallback; any other
// value keeps the offline default (dump or built-in fallback cities).
std::shared_ptr<GeoLookup> makeGeoLookup(const std::string& storageRoot);

}  // namespace geo
}  // namespace metafs
