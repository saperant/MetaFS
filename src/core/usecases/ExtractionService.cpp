#include "core/usecases/ExtractionService.hpp"

namespace metafs {

ExtractionService::ExtractionService(
    std::shared_ptr<db::ItemRepository> items,
    std::shared_ptr<storage::Storage> storage)
    : items_(std::move(items)), storage_(std::move(storage)) {}

void ExtractionService::registerExtractor(
    std::shared_ptr<extract::Extractor> ex) {
    if (!ex) return;
    extractors_.push_back(std::move(ex));
}

void ExtractionService::setGeoLookup(std::shared_ptr<geo::GeoLookup> geo) {
    geo_ = std::move(geo);
}

int ExtractionService::extractItem(const std::string& vol, Item& item) {
    if (item.isFolder() || item.deleted()) return 0;
    std::vector<uint8_t> data;
    if (!item.hash().empty()) data = storage_->readAll(vol, item.hash());
    Json meta = item.meta();
    int changed = 0;
    for (const auto& ex : extractors_) {
        if (!ex->applies(item.mime())) continue;
        Json patch;
        try {
            patch = ex->extract(data.data(), data.size(), item.mime());
        } catch (const std::exception&) {
            continue;  // extractor failure must not break the write path
        }
        if (!patch.isObject()) continue;
        // merge under the extractor's namespace (ex.name.*): manually set
        // metadata elsewhere survives (spec quickreference best practice)
        for (const auto& kv : patch.object()) {
            std::string dotted = ex->name() + "." + kv.first;
            if (!(meta.getPath(dotted) == kv.second)) ++changed;
            meta.setPath(dotted, kv.second);
        }
    }
    // EXIF GPS coordinates surface as location.lat/long (spec semantics
    // "Location/GPS" and quickreference mfind location:): photos found
    // by place work without manual mmeta. A manually set location is
    // never clobbered (extractors only fill what is absent).
    Json img = meta.get("image");
    if (img.isObject() && !meta.contains("location")) {
        Json gps = img.get("gps");
        if (gps.isObject() && gps.contains("latitude") &&
            gps.contains("longitude")) {
            Json loc = Json::makeObject();
            loc.set("lat", gps.get("latitude"));
            loc.set("long", gps.get("longitude"));
            if (!gps.get("altitude").isNull())
                loc.set("elevation", gps.get("altitude"));
            if (geo_) {
                geo::Place place;
                if (geo_->nearest(gps.get("latitude").asNumber(0),
                                  gps.get("longitude").asNumber(0), place)) {
                    loc.set("city", place.city);
                    loc.set("country", place.country);
                    changed += 2;
                }
            }
            meta.set("location", loc);
            changed += 2;
        }
    }
    if (changed > 0) {
        meta.set("extracted", true);
        item.setMeta(meta);
        items_->upsertItem(vol, item);
    }
    return changed;
}

Json ExtractionService::extractVolumeItems(const std::string& vol, bool all,
                                           const std::vector<std::string>& uids) {
    Json report = Json::makeObject();
    int extracted = 0;
    int keysUpdated = 0;
    Json errors = Json::makeArray();
    if (!uids.empty()) {
        for (const auto& uid : uids) {
            auto opt = items_->getItem(vol, uid);
            if (!opt) {
                Json e = Json::makeObject();
                e.set("uid", uid);
                e.set("error", "no such item");
                errors.push(e);
                continue;
            }
            Item item = *opt;
            int changed = extractItem(vol, item);
            if (changed > 0) {
                ++extracted;
                keysUpdated += changed;
            }
        }
    } else if (all) {
        for (const auto& item : items_->allItems(vol, false)) {
            Item copy = item;
            int changed = extractItem(vol, copy);
            if (changed > 0) {
                ++extracted;
                keysUpdated += changed;
            }
        }
    }
    report.set("extracted", static_cast<double>(extracted));
    report.set("keys_updated", static_cast<double>(keysUpdated));
    if (errors.size() > 0) report.set("errors", errors);
    return report;
}

}  // namespace metafs
