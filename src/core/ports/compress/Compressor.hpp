#pragma once

#include <cstdint>
#include <vector>

namespace metafs {
namespace compress {

// Lossless block compression port (marc archives, US-39: the +z
// modifier). Implementations live outside the core (e.g. zlib via
// src/adapters/compress); the core only sees whole-block
// compress/decompress.
class Compressor {
public:
    virtual ~Compressor() = default;
    // Compress the block. Throws Error(Errc::Io) on failure.
    virtual std::vector<uint8_t> deflate(const uint8_t* data,
                                         size_t size) const = 0;
    // Decompress a block produced by deflate(). Throws Error(Errc::Io)
    // on corrupt input.
    virtual std::vector<uint8_t> inflate(const uint8_t* data,
                                         size_t size) const = 0;
};

}  // namespace compress
}  // namespace metafs
