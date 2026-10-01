#pragma once

#include "core/ports/compress/Compressor.hpp"

#include <memory>

namespace metafs {
namespace compress {

// zlib DEFLATE adapter (marc +z, US-39). Returns nullptr when MetaFS
// was built without zlib (METAFS_HAVE_ZLIB): the caller then simply
// has no compressor, and compressed archives report a clear error
// instead of failing obscurely.
std::shared_ptr<Compressor> makeZlibCompressor();

}  // namespace compress
}  // namespace metafs
