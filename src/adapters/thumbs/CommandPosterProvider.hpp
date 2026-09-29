#pragma once
#include "core/ports/thumb/PosterProvider.hpp"
#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace thumb {

// External-command poster provider (personas P3: video poster frames):
// runs an admin-configured command per item and uses its stdout as the
// encoded still image (PNG). This is how video poster frames plug in
// without a hard dependency — the admin points the command at ffmpeg.
//
// The command template may contain:
//   %m  the item MIME type
//   %f  a path to a temp file with the item content
// Content is always available on stdin too. Example:
//   METAFS_POSTER_CMD='ffmpeg -i %f -frames:v 1 -f image2 -vcodec png -'
class CommandPosterProvider : public PosterProvider {
public:
    CommandPosterProvider(std::vector<std::string> mimePatterns,
                          std::string command);
    bool applies(const std::string& mime) const override;
    std::vector<uint8_t> poster(const uint8_t* data, size_t size,
                                const std::string& mime) const override;

private:
    std::vector<std::string> mimePatterns_;
    std::string command_;
};

// Build from the METAFS_POSTER_CMD environment variable. Format:
//   <mime-pattern[,pattern...]>:<command>
// e.g. "video/*:ffmpeg -i %f -frames:v 1 -f image2 -vcodec png -".
// Returns nullptr when unset or malformed.
std::shared_ptr<PosterProvider> posterProviderFromEnv();

}  // namespace thumb
}  // namespace metafs
