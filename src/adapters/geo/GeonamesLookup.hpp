#pragma once
#include "core/ports/geo/GeoLookup.hpp"
#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace geo {

// Geonames adapter: resolves city names from a cities500-style TSV dump
// (https://geonames.org, CC BY 4.0). Columns are read positionally:
//   1 name, 3 alternates (comma-separated), 4 lat, 5 long, 8 country code,
//   14 population.
// The file is loaded lazily on first lookup and cached; a tiny built-in
// fallback table covers major cities when no dump is installed.
class GeonamesLookup : public GeoLookup {
public:
    // path: e.g. /var/lib/metafs/cities500.txt; "" uses the fallback only.
    explicit GeonamesLookup(const std::string& path);
    bool resolve(const std::string& city, const std::string& country,
                 Place& out) override;
    bool nearest(double lat, double lon, Place& out) override;

private:
    void load();
    struct Entry {
        std::string city;
        std::string country;
        double lat = 0.0;
        double lon = 0.0;
        int64_t population = 0;
    };
    std::string path_;
    bool loaded_ = false;
    std::vector<Entry> entries_;
};

std::unique_ptr<GeoLookup> makeGeonamesLookup(const std::string& path);

}  // namespace geo
}  // namespace metafs
