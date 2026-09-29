#pragma once

#include "core/entities/Errors.hpp"
#include "core/entities/Item.hpp"
#include "core/entities/Json.hpp"
#include "core/ports/db/ItemRepository.hpp"
#include "core/ports/storage/Storage.hpp"
#include "core/ports/thumb/PosterProvider.hpp"
#include "core/ports/thumb/ThumbGenerator.hpp"
#include <memory>
#include <string>
#include <vector>

namespace metafs {

// Use case for thumbnail generation (spec handbook 9: handlers store
// preview-specific information under `thumb.*`). Thumbnails are stored as
// ordinary content objects (content-addressed, deduplicated) and referenced
// from the item metadata:
//   thumb.hash   - content hash of the PNG thumbnail object
//   thumb.width  - thumbnail width
//   thumb.height - thumbnail height
//   thumb.src    - the web route serving the thumbnail
// Runs on:
//   - write: triggered from AccessService::itemPut for image/* items
//   - lazy:  AccessService::itemThumb generates on first request
//   - manual: mfs thumb <uid> / mfs thumb --all (re-generation)
class ThumbService {
public:
    ThumbService(std::shared_ptr<db::ItemRepository> items,
                 std::shared_ptr<storage::Storage> storage,
                 std::shared_ptr<thumb::ThumbGenerator> generator,
                 int maxDim = 256);

    void setMaxDim(int dim) { maxDim_ = dim; }
    int maxDim() const { return maxDim_; }
    // Pad-to-square mode: thumbnails are centered on a square canvas so
    // gallery grids line up (personas P3). Off by default.
    void setPadToSquare(bool pad) { padToSquare_ = pad; }
    bool padToSquare() const { return padToSquare_; }
    // Poster provider (personas P3: video poster frames): when the
    // built-in generator cannot decode a mime (video/*), the provider
    // extracts a still frame which is then scaled like any image.
    void setPosterProvider(std::shared_ptr<thumb::PosterProvider> pp) {
        posterProvider_ = std::move(pp);
    }

    // Generate (or re-generate) the thumbnail for the item and store it as a
    // content object, updating the item's thumb.* metadata. Returns false for
    // non-image items, decode failures, or storage errors (item unchanged);
    // must not throw.
    bool generateThumb(const std::string& vol, Item& item);

    // Ensure the item has a thumbnail: return the existing thumbnail content
    // hash, or generate one lazily. Returns "" when no thumbnail is
    // available (item unchanged on failure).
    std::string ensureThumb(const std::string& vol, Item& item);

    // Manual re-generation of specific items (by uid) or the whole volume
    // (all=true, image items only). Returns a report:
    //   {"thumbnailed": n, "skipped": m, "errors": [...]}
    Json thumbVolumeItems(const std::string& vol, bool all,
                          const std::vector<std::string>& uids);

private:
    std::shared_ptr<db::ItemRepository> items_;
    std::shared_ptr<storage::Storage> storage_;
    std::shared_ptr<thumb::ThumbGenerator> generator_;
    int maxDim_ = 256;
    bool padToSquare_ = false;
    std::shared_ptr<thumb::PosterProvider> posterProvider_;
};

}  // namespace metafs
