#pragma once
#include <string>

namespace metafs {
namespace geo {

// A resolved place (spec quickreference: `location.*` keys).
struct Place {
    std::string city;    // canonical city name
    std::string country; // ISO country code, e.g. "DE"
    double lat = 0.0;
    double lon = 0.0;
};

// Port (Clean Architecture): resolves a city name to GPS coordinates
// and the nearest city to given coordinates (spec handbook 9,
// `location` handler; quickreference "Location/GPS"; semantics 2.1.1:
// both directions of the name/coordinate mapping).
// Implementations must not throw; unknown cities return false.
class GeoLookup {
public:
    virtual ~GeoLookup() = default;
    // Resolve a city by name, optionally disambiguated by country code
    // (e.g. "US" to tell Vienna/US from Vienna/AT). Case-insensitive.
    virtual bool resolve(const std::string& city,
                         const std::string& country, Place& out) = 0;
    // Reverse direction: the closest known city to the coordinates
    // (great-circle distance). Returns false when nothing is loaded.
    virtual bool nearest(double lat, double lon, Place& out) = 0;
};

}  // namespace geo
}  // namespace metafs
