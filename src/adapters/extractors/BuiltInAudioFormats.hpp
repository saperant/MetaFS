#pragma once

#include "core/ports/extract/Extractor.hpp"

#include <memory>
#include <vector>

namespace metafs {
namespace extract {

// Built-in audio format extractors (US-24 and the P4 DJ persona):
// WAV, FLAC, Ogg Vorbis/Opus and M4A metadata — duration always, plus
// the container's tag fields (title/artist/album/genre/year/track)
// where the format carries them. All keys land in the "audio.*"
// namespace via the extraction service. MP3 lives in
// makeAudioExtractor() (BuiltInExtractors).
std::vector<std::shared_ptr<Extractor>> makeAudioFormatExtractors();

}  // namespace extract
}  // namespace metafs
