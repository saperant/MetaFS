#pragma once

#include "core/entities/Errors.hpp"
#include "core/entities/Item.hpp"
#include "core/entities/Json.hpp"
#include "core/ports/db/ItemRepository.hpp"
#include "core/ports/extract/Extractor.hpp"
#include "core/ports/geo/GeoLookup.hpp"
#include "core/ports/storage/Storage.hpp"

#include <memory>
#include <string>
#include <vector>

namespace metafs {

// Registry + use case for metadata extraction (spec handbook 9, handlers).
// Runs all applicable extractors on an item and merges their patches into
// the item metadata. Extractors run on:
//   - write: triggered from AccessService::itemPut (the "update" trigger)
//   - manual: mfs extract <uid> / mfs extract --all (re-extraction)
class ExtractionService {
public:
    ExtractionService(std::shared_ptr<db::ItemRepository> items,
                      std::shared_ptr<storage::Storage> storage);

    void registerExtractor(std::shared_ptr<extract::Extractor> ex);

    // Optional place lookup: when EXIF GPS coordinates surface as
    // location.*, the nearest known city fills location.city/country
    // (spec semantics 2.1.1: GPS coordinate to location name).
    void setGeoLookup(std::shared_ptr<geo::GeoLookup> geo);

    // Run all applicable extractors on the item and merge the patches into
    // its metadata under each extractor's namespace (ex.name.*); manually
    // set metadata elsewhere survives. Returns the number of keys changed.
    int extractItem(const std::string& vol, Item& item);

    // Manual re-extraction of specific items (by uid) or the whole volume
    // (all=true). Returns a report:
    //   {"extracted": n, "keys_updated": m, "errors": [...]}
    Json extractVolumeItems(const std::string& vol, bool all,
                             const std::vector<std::string>& uids);

    const std::vector<std::shared_ptr<extract::Extractor>>& extractors() const {
        return extractors_;
    }

private:
    std::shared_ptr<db::ItemRepository> items_;
    std::shared_ptr<storage::Storage> storage_;
    std::shared_ptr<geo::GeoLookup> geo_;
    std::vector<std::shared_ptr<extract::Extractor>> extractors_;
};

}  // namespace metafs
