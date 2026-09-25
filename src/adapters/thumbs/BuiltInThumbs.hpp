#pragma once

#include "core/ports/thumb/ThumbGenerator.hpp"
#include <memory>

namespace metafs {
namespace thumb {

// Built-in generator (adapter): decodes PNG, baseline JPEG and GIF into
// 8-bit RGBA, encodes thumbnails as PNG using zlib. Pure C++17, no image
// libraries.
std::shared_ptr<ThumbGenerator> makeBuiltInThumbGenerator();

}  // namespace thumb
}  // namespace metafs
