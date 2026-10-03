#pragma once

#include "core/ports/extract/Extractor.hpp"

#include <memory>
#include <string>
#include <vector>

namespace metafs {
namespace extract {

// Built-in extractors (pure C++17, no dependencies), mirroring the
// upstream system handlers (spec handbook 9): text, html, image, audio,
// pdf. Each writes under its own metadata namespace (text.*, image.*, ...).

std::shared_ptr<Extractor> makeTextExtractor();
std::shared_ptr<Extractor> makeHtmlExtractor();
std::shared_ptr<Extractor> makeImageExtractor();
std::shared_ptr<Extractor> makeVideoExtractor();
std::shared_ptr<Extractor> makeAudioExtractor();
std::shared_ptr<Extractor> makePdfExtractor();
std::shared_ptr<Extractor> makeDocExtractor();

std::vector<std::shared_ptr<Extractor>> makeBuiltInExtractors();

// External-command plugin: runs an admin-configured command with the item
// content on stdin and a JSON context on ARGV, expecting a JSON patch
// object on stdout (spec handbook 9: "handlers are small programs").
// Config (extractors.json):\n//   [{"name":"exiftool","mime":["image/*","video/*"],"command":"exiftool -j -"}]
class CommandExtractor : public Extractor {
public:
    CommandExtractor(std::string name, std::vector<std::string> mimePatterns,
                     std::string command);
    std::string name() const override;
    bool applies(const std::string& mime) const override;
    Json extract(const uint8_t* data, size_t size,
                 const std::string& mime) const override;

private:
    std::string name_;
    std::vector<std::string> mimePatterns_;
    std::string command_;
};

// Load CommandExtractor plugins from a JSON config file (missing file =
// no plugins). Each entry: {"name": str, "mime": [patterns],
// "command": str}. Returns only valid entries; invalid ones are skipped.
std::vector<std::shared_ptr<Extractor>> loadCommandExtractors(
    const std::string& configPath);

}  // namespace extract
}  // namespace metafs
