#include "core/usecases/ThumbService.hpp"

namespace metafs {

ThumbService::ThumbService(std::shared_ptr<db::ItemRepository> items,
                            std::shared_ptr<storage::Storage> storage,
                            std::shared_ptr<thumb::ThumbGenerator> generator,
                            int maxDim)
    : items_(std::move(items)),
      storage_(std::move(storage)),
      generator_(std::move(generator)),
      maxDim_(maxDim > 0 ? maxDim : 256) {}

bool ThumbService::generateThumb(const std::string& vol, Item& item) {
    if (item.isFolder() || item.deleted()) return false;
    const std::string& mime = item.mime();
    if (!generator_) return false;
    if (!generator_->supports(mime) &&
        !(posterProvider_ && posterProvider_->applies(mime)))
        return false;
    if (item.hash().empty()) return false;
    std::vector<uint8_t> data;
    try {
        data = storage_->readAll(vol, item.hash());
    } catch (const std::exception&) {
        return false;
    }
    thumb::Image img;
    bool decoded = generator_->decode(data.data(), data.size(), mime, img);
    if (!decoded && posterProvider_ && posterProvider_->applies(mime)) {
        std::vector<uint8_t> frame =
            posterProvider_->poster(data.data(), data.size(), mime);
        if (!frame.empty())
            decoded = generator_->decode(frame.data(), frame.size(),
                                         "image/png", img);
    }
    if (!decoded) return false;
    // nearest-neighbor scale to fit maxDim_ x maxDim_ (aspect preserved)
    double scale = 1.0;
    if (img.width > maxDim_ || img.height > maxDim_) {
        double sx = static_cast<double>(maxDim_) / img.width;
        double sy = static_cast<double>(maxDim_) / img.height;
        scale = sx < sy ? sx : sy;
    }
    int tw = img.width > 0 ? static_cast<int>(img.width * scale + 0.5) : 0;
    int th = img.height > 0 ? static_cast<int>(img.height * scale + 0.5) : 0;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    thumb::Image scaled;
    scaled.width = tw;
    scaled.height = th;
    scaled.rgba.assign(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4, 0);
    if (tw == img.width && th == img.height) {
        scaled.rgba = img.rgba;
    } else {
        for (int y = 0; y < th; ++y) {
            int sy = img.height > 1
                         ? static_cast<int>(static_cast<double>(y) *
                                           (img.height - 1) / (th - 1) + 0.5)
                         : 0;
            if (sy < 0) sy = 0;
            if (sy >= img.height) sy = img.height - 1;
            for (int x = 0; x < tw; ++x) {
                int sx = img.width > 1
                             ? static_cast<int>(
                                   static_cast<double>(x) * (img.width - 1) /
                                       (tw - 1) +
                                   0.5)
                             : 0;
                if (sx < 0) sx = 0;
                if (sx >= img.width) sx = img.width - 1;
                size_t src = (static_cast<size_t>(sy) * static_cast<size_t>(img.width) + static_cast<size_t>(sx)) * 4;
                size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4;
                scaled.rgba[dst] = img.rgba[src];
                scaled.rgba[dst + 1] = img.rgba[src + 1];
                scaled.rgba[dst + 2] = img.rgba[src + 2];
                scaled.rgba[dst + 3] = img.rgba[src + 3];
            }
        }
    }
    int finalW = tw, finalH = th;
    if (padToSquare_) {
        int side = tw > th ? tw : th;
        thumb::Image square;
        square.width = side;
        square.height = side;
        square.rgba.assign(static_cast<size_t>(side) *
                               static_cast<size_t>(side) * 4,
                           0);
        int offX = (side - tw) / 2;
        int offY = (side - th) / 2;
        for (int y = 0; y < th; ++y) {
            for (int x = 0; x < tw; ++x) {
                size_t src =
                    (static_cast<size_t>(y) * static_cast<size_t>(tw) +
                     static_cast<size_t>(x)) * 4;
                size_t dst = (static_cast<size_t>(y + offY) *
                                  static_cast<size_t>(side) +
                              static_cast<size_t>(x + offX)) * 4;
                for (int c = 0; c < 4; ++c)
                    square.rgba[dst + static_cast<size_t>(c)] =
                        scaled.rgba[src + static_cast<size_t>(c)];
            }
        }
        scaled = square;
        finalW = side;
        finalH = side;
    }
    std::vector<uint8_t> png;
    if (!generator_->encodePng(scaled, png)) return false;
    std::string thumbHash;
    try {
        thumbHash = storage_->put(vol, png.data(),
                                  static_cast<int64_t>(png.size()));
    } catch (const std::exception&) {
        return false;
    }
    if (thumbHash.empty()) return false;
    Json meta = item.meta();
    std::string oldHash = meta.getPath("thumb.hash").asString("");
    meta.setPath("thumb.hash", Json(thumbHash));
    meta.setPath("thumb.width", Json(finalW));
    meta.setPath("thumb.height", Json(finalH));
    meta.setPath("thumb.src", Json("/" + vol + "/thumb/" + item.uid()));
    item.setMeta(meta);
    try {
        items_->upsertItem(vol, item);
    } catch (const std::exception&) {
        return false;
    }
    if (!oldHash.empty() && oldHash != thumbHash) {
        // the old thumbnail object may be shared with other items; only
        // drop it when nothing else references it
        bool referenced = false;
        try {
            for (const auto& other : items_->allItems(vol, true)) {
                (void)other;
                if (other.meta().getPath("thumb.hash").asString("") ==
                    oldHash) {
                    referenced = true;
                    break;
                }
            }
        } catch (const std::exception&) {
            referenced = true;
        }
        if (!referenced) {
            try {
                storage_->remove(vol, oldHash);
            } catch (const std::exception&) {
            }
        }
    }
    return true;
}

std::string ThumbService::ensureThumb(const std::string& vol, Item& item) {
    Json meta = item.meta();
    std::string hash = meta.getPath("thumb.hash").asString("");
    if (!hash.empty()) {
        try {
            if (storage_->exists(vol, hash)) return hash;
        } catch (const std::exception&) {
        }
    }
    if (!generateThumb(vol, item)) return "";
    return item.meta().getPath("thumb.hash").asString("");
}

Json ThumbService::thumbVolumeItems(const std::string& vol, bool all,
                                    const std::vector<std::string>& uids) {
    Json report = Json::makeObject();
    int thumbnailed = 0;
    int skipped = 0;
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
            if (!generator_->supports(item.mime()) || item.isFolder()) {
                ++skipped;
                continue;
            }
            if (generateThumb(vol, item))
                ++thumbnailed;
            else {
                Json e = Json::makeObject();
                e.set("uid", uid);
                e.set("error", "thumbnail generation failed");
                errors.push(e);
            }
        }
    } else if (all) {
        for (const auto& item : items_->allItems(vol, false)) {
            Item copy = item;
            if (!generator_->supports(copy.mime()) || copy.isFolder()) {
                ++skipped;
                continue;
            }
            if (generateThumb(vol, copy))
                ++thumbnailed;
            else {
                Json e = Json::makeObject();
                e.set("uid", copy.uid());
                e.set("error", "thumbnail generation failed");
                errors.push(e);
            }
        }
    }
    report.set("thumbnailed", Json(static_cast<double>(thumbnailed)));
    report.set("skipped", Json(static_cast<double>(skipped)));
    report.set("errors", errors);
    return report;
}

}  // namespace metafs
