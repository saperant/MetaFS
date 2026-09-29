#include "adapters/thumbs/BuiltInThumbs.hpp"

#ifdef METAFS_HAVE_ZLIB
#include <zlib.h>
#endif

#include <cmath>
#include <cstring>
#include <vector>

namespace metafs {
namespace thumb {
namespace {

// CRC-32 (PNG chunk checksums), table-driven, identical to zlib's crc32().
uint32_t crc32buf(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

#ifdef METAFS_HAVE_ZLIB
// zlib-format stream via zlib deflate (real compression).
bool zlibCompress(const std::vector<uint8_t>& raw, std::vector<uint8_t>& out) {
    uLongf compSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> comp(compSize);
    if (::compress2(comp.data(), &compSize, raw.data(),
                     static_cast<uLong>(raw.size()), Z_BEST_SPEED) != Z_OK)
        return false;
    comp.resize(compSize);
    out.swap(comp);
    return true;
}
#else
// Fallback: zlib stream with stored (uncompressed) DEFLATE blocks; valid
// for any PNG decoder, just without compression.
uint32_t adler32buf(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

bool zlibCompress(const std::vector<uint8_t>& raw, std::vector<uint8_t>& out) {
    out.clear();
    out.push_back(0x78);  // CMF: deflate, 32K window
    out.push_back(0x01);  // FLG: (0x7801) % 31 == 0
    size_t pos = 0;
    do {
        size_t chunk = raw.size() - pos;
        if (chunk > 65535) chunk = 65535;
        bool last = (pos + chunk) >= raw.size();
        out.push_back(last ? 1 : 0);  // BFINAL + BTYPE=00 (stored)
        out.push_back(static_cast<uint8_t>(chunk & 0xFF));
        out.push_back(static_cast<uint8_t>(chunk >> 8));
        out.push_back(static_cast<uint8_t>(~chunk & 0xFF));
        out.push_back(static_cast<uint8_t>((~chunk >> 8) & 0xFF));
        out.insert(out.end(), raw.begin() + pos,
                   raw.begin() + pos + chunk);
        pos += chunk;
    } while (pos < raw.size());
    uint32_t ad = adler32buf(raw.data(), raw.size());
    out.push_back(static_cast<uint8_t>(ad >> 24));
    out.push_back(static_cast<uint8_t>((ad >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((ad >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(ad & 0xFF));
    return true;
}
#endif  // METAFS_HAVE_ZLIB

uint32_t readBE32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

// ---------------------------- PNG decoding --------------------------------

// Decode a raw (non-interlaced) PNG into 8-bit RGBA. Supports bit depths
// 1/2/4/8/16, color types 0 (gray), 2 (rgb), 3 (palette+tRNS), 4 (gray+alpha),
// 6 (rgba).
bool pngDecode(const uint8_t* data, size_t size, Image& out) {
    static const uint8_t sig[8] = {0x89, 0x50, 0x4E, 0x47,
                                   0x0D, 0x0A, 0x1A, 0x0A};
    if (size < 57 || std::memcmp(data, sig, 8) != 0) return false;
    size_t pos = 8;
    uint32_t width = 0, height = 0;
    int bitDepth = 0, colorType = 0, interlace = 0;
    bool haveIHDR = false;
    std::vector<uint8_t> idat;
    std::vector<uint8_t> palette;  // RGB triples
    std::vector<uint8_t> trans;     // palette alpha values
    while (pos + 12 <= size) {
        uint32_t len = readBE32(data + pos);
        if (len > size - pos - 12) return false;
        const uint8_t* type = data + pos + 4;
        const uint8_t* body = data + pos + 8;
        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (len < 13) return false;
            width = readBE32(body);
            height = readBE32(body + 4);
            bitDepth = body[8];
            colorType = body[9];
            interlace = body[12];
            haveIHDR = true;
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            palette.assign(body, body + len);
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            trans.assign(body, body + len);
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            idat.insert(idat.end(), body, body + len);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + len;
    }
    if (!haveIHDR || width == 0 || height == 0 || interlace != 0) return false;
    if (width > 32768 || height > 32768) return false;
    if (idat.empty()) return false;
    if (colorType == 3) {
        if (bitDepth == 16) return false;
    } else if (colorType != 0 && colorType != 2 && colorType != 4 &&
               colorType != 6) {
        return false;
    }
    if (bitDepth != 1 && bitDepth != 2 && bitDepth != 4 && bitDepth != 8 &&
        bitDepth != 16)
        return false;

    int channels = 1;
    if (colorType == 2) channels = 3;
    if (colorType == 4) channels = 2;
    if (colorType == 6) channels = 4;

    int bppBits = channels * bitDepth;
    size_t rowBytes = (static_cast<size_t>(width) * static_cast<size_t>(bppBits) + 7) / 8;
    size_t fbpp = static_cast<size_t>(bppBits / 8);
    if (fbpp == 0) fbpp = 1;
    size_t rawSize = (rowBytes + 1) * static_cast<size_t>(height);
#ifdef METAFS_HAVE_ZLIB
    uLongf decoded = static_cast<uLongf>(rawSize);
    std::vector<uint8_t> raw(rawSize);
    if (::uncompress(raw.data(), &decoded, idat.data(),
                     static_cast<uLong>(idat.size())) != Z_OK)
        return false;
    if (decoded != rawSize) return false;
#else
    return false;  // PNG decode requires zlib inflate
#endif

    // undo the per-row filters (PNG spec filtering, types 0..4)
    std::vector<uint8_t> prev(rowBytes, 0);
    std::vector<uint8_t> cur(rowBytes, 0);
    std::vector<uint8_t> rows;
    rows.reserve(rawSize);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* line = raw.data() + y * (rowBytes + 1);
        uint8_t filter = line[0];
        std::memcpy(cur.data(), line + 1, rowBytes);
        for (size_t i = 0; i < rowBytes; ++i) {
            uint8_t x = cur[i];
            uint8_t a = i >= fbpp ? cur[i - fbpp] : 0;
            uint8_t b = prev[i];
            uint8_t c = i >= fbpp ? prev[i - fbpp] : 0;
            int v = 0;
            switch (filter) {
            case 0: v = x; break;
            case 1: v = x + a; break;
            case 2: v = x + b; break;
            case 3: v = x + (a + b) / 2; break;
            case 4: {
                int p = a + b - c;
                int pa = p > a ? p - a : a - p;
                int pb = p > b ? p - b : b - p;
                int pc = p > c ? p - c : c - p;
                v = x + (pa <= pb && pa <= pc ? a : (pb <= pc ? b : c));
                break;
            }
            default: return false;
            }
            cur[i] = static_cast<uint8_t>(v & 0xFF);
        }
        rows.insert(rows.end(), cur.begin(), cur.end());
        std::swap(prev, cur);
        std::fill(cur.begin(), cur.end(), 0);
    }

    // extract to 8-bit RGBA
    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0xFF);
    auto sample = [&](const uint8_t* row, uint32_t x) -> uint64_t {
        switch (bitDepth) {
        case 16: return (uint64_t(row[x * 2]) << 8) | row[x * 2 + 1];
        case 8: return row[x];
        case 4: return (row[x >> 1] >> (x % 2 == 0 ? 4 : 0)) & 0xF;
        case 2: return (row[x >> 2] >> (2 * (3 - (x & 3)))) & 0x3;
        case 1: return (row[x >> 3] >> (7 - (x & 7))) & 0x1;
        }
        return 0;
    };
    auto scaleTo8 = [&](uint64_t v) -> uint8_t {
        switch (bitDepth) {
        case 16: return static_cast<uint8_t>(v >> 8);
        case 8: return static_cast<uint8_t>(v);
        case 4: return static_cast<uint8_t>(v * 17);
        case 2: return static_cast<uint8_t>(v * 85);
        case 1: return v ? 0xFF : 0x00;
        }
        return 0;
    };
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* row = rows.data() + y * rowBytes;
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 0xFF;
            switch (colorType) {
            case 0: {
                r = g = b = scaleTo8(sample(row, x));
                break;
            }
            case 2: {
                if (bitDepth == 16) {
                    r = row[x * 6];
                    g = row[x * 6 + 2];
                    b = row[x * 6 + 4];
                } else {
                    r = row[x * 3];
                    g = row[x * 3 + 1];
                    b = row[x * 3 + 2];
                }
                break;
            }
            case 3: {
                uint64_t idx = sample(row, x);
                if (idx * 3 + 2 >= palette.size()) break;
                r = palette[idx * 3];
                g = palette[idx * 3 + 1];
                b = palette[idx * 3 + 2];
                if (idx < trans.size()) a = trans[idx];
                break;
            }
            case 4: {
                if (bitDepth == 16) {
                    r = g = b = row[x * 4];
                    a = row[x * 4 + 2];
                } else {
                    r = g = b = row[x * 2];
                    a = row[x * 2 + 1];
                }
                break;
            }
            case 6: {
                if (bitDepth == 16) {
                    r = row[x * 8];
                    g = row[x * 8 + 2];
                    b = row[x * 8 + 4];
                    a = row[x * 8 + 6];
                } else {
                    r = row[x * 4];
                    g = row[x * 4 + 1];
                    b = row[x * 4 + 2];
                    a = row[x * 4 + 3];
                }
                break;
            }
            }
            size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
            out.rgba[dst] = r;
            out.rgba[dst + 1] = g;
            out.rgba[dst + 2] = b;
            out.rgba[dst + 3] = a;
        }
    }
    return true;
}

// ---------------------------- PNG encoding --------------------------------

void pngChunk(std::vector<uint8_t>& out, const char type[4],
              const std::vector<uint8_t>& body) {
    uint8_t len[4] = {static_cast<uint8_t>((body.size() >> 24) & 0xFF),
                      static_cast<uint8_t>((body.size() >> 16) & 0xFF),
                      static_cast<uint8_t>((body.size() >> 8) & 0xFF),
                      static_cast<uint8_t>(body.size() & 0xFF)};
    out.insert(out.end(), len, len + 4);
    out.insert(out.end(), type, type + 4);
    std::vector<uint8_t> crcData(type, type + 4);
    crcData.insert(crcData.end(), body.begin(), body.end());
    out.insert(out.end(), body.begin(), body.end());
    uint32_t crc = crc32buf(crcData.data(), crcData.size());
    uint8_t crcB[4] = {static_cast<uint8_t>((crc >> 24) & 0xFF),
                       static_cast<uint8_t>((crc >> 16) & 0xFF),
                       static_cast<uint8_t>((crc >> 8) & 0xFF),
                       static_cast<uint8_t>(crc & 0xFF)};
    out.insert(out.end(), crcB, crcB + 4);
}

bool pngEncode(const Image& img, std::vector<uint8_t>& out) {
    if (img.width <= 0 || img.height <= 0) return false;
    if (img.rgba.size() != static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4)
        return false;
    size_t rowBytes = static_cast<size_t>(img.width) * 4;
    std::vector<uint8_t> raw;
    raw.reserve((rowBytes + 1) * static_cast<size_t>(img.height));
    for (int y = 0; y < img.height; ++y) {
        raw.push_back(0);  // filter: none
        const uint8_t* row = img.rgba.data() + static_cast<size_t>(y) * rowBytes;
        raw.insert(raw.end(), row, row + rowBytes);
    }
    std::vector<uint8_t> comp;
    if (!zlibCompress(raw, comp)) return false;
    static const uint8_t sig[8] = {0x89, 0x50, 0x4E, 0x47,
                                    0x0D, 0x0A, 0x1A, 0x0A};
    out.clear();
    out.insert(out.end(), sig, sig + 8);
    std::vector<uint8_t> ihdr(13);
    ihdr[0] = static_cast<uint8_t>((img.width >> 24) & 0xFF);
    ihdr[1] = static_cast<uint8_t>((img.width >> 16) & 0xFF);
    ihdr[2] = static_cast<uint8_t>((img.width >> 8) & 0xFF);
    ihdr[3] = static_cast<uint8_t>(img.width & 0xFF);
    ihdr[4] = static_cast<uint8_t>((img.height >> 24) & 0xFF);
    ihdr[5] = static_cast<uint8_t>((img.height >> 16) & 0xFF);
    ihdr[6] = static_cast<uint8_t>((img.height >> 8) & 0xFF);
    ihdr[7] = static_cast<uint8_t>(img.height & 0xFF);
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // color type RGBA
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    pngChunk(out, "IHDR", ihdr);
    pngChunk(out, "IDAT", comp);
    pngChunk(out, "IEND", {});
    return true;
}

// ---------------------------- GIF decoding --------------------------------

// Decode the first frame of a GIF (87a/89a) into RGBA.
bool gifDecode(const uint8_t* data, size_t size, Image& out) {
    if (size < 13 || std::memcmp(data, "GIF8", 4) != 0) return false;
    uint32_t width = data[6] | (data[7] << 8);
    uint32_t height = data[8] | (data[9] << 8);
    if (width == 0 || height == 0) return false;
    if (width > 32768 || height > 32768) return false;
    size_t pos = 13;
    bool globalColorTable = false;
    std::vector<uint8_t> gct;
    if (data[10] & 0x80) {
        size_t gctSize = size_t(2) << (data[10] & 0x07);
        if (pos + gctSize * 3 > size) return false;
        gct.assign(data + pos, data + pos + gctSize * 3);
        pos += gctSize * 3;
        globalColorTable = true;
    }
    // scan to the first image descriptor, skipping extension blocks
    while (pos < size) {
        uint8_t b = data[pos];
        if (b == 0x21) {  // extension: label + sub-blocks
            size_t p = pos + 2;
            while (p < size && data[p] != 0) {
                if (p + 1 + data[p] > size) return false;
                p += 1 + data[p];
            }
            if (p >= size) return false;
            pos = p + 1;
        } else if (b == 0x2C) {  // image descriptor
            break;
        } else if (b == 0x3B) {  // trailer before any image
            return false;
        } else {
            return false;
        }
    }
    if (pos + 10 > size) return false;
    uint32_t frameW = data[pos + 5] | (data[pos + 6] << 8);
    uint32_t frameH = data[pos + 7] | (data[pos + 8] << 8);
    uint8_t packed = data[pos + 9];
    pos += 10;
    std::vector<uint8_t> colorTable = gct;
    if (packed & 0x80) {  // local color table
        size_t lctSize = size_t(2) << (packed & 0x07);
        if (pos + lctSize * 3 > size) return false;
        colorTable.assign(data + pos, data + pos + lctSize * 3);
        pos += lctSize * 3;
    } else if (!globalColorTable) {
        return false;
    }
    (void)frameW;
    (void)frameH;
    if (pos >= size) return false;
    int minCodeSize = data[pos++];
    if (minCodeSize < 2 || minCodeSize > 11) return false;
    std::vector<uint8_t> lzw;
    while (pos < size) {
        uint8_t blk = data[pos++];
        if (blk == 0) break;
        if (pos + blk > size) return false;
        lzw.insert(lzw.end(), data + pos, data + pos + blk);
        pos += blk;
    }
    // LZW decode (GIF variant: clear/eoi codes, growing code size)
    int clear = 1 << minCodeSize;
    int eoi = clear + 1;
    int codeSize = minCodeSize + 1;
    int dictSize = eoi + 1;
    std::vector<std::vector<uint8_t>> table(4096);
    auto resetTable = [&]() {
        std::fill(table.begin(), table.end(), std::vector<uint8_t>());
        for (int i = 0; i < clear; ++i)
            table[static_cast<size_t>(i)] = {static_cast<uint8_t>(i)};
        dictSize = eoi + 1;
        codeSize = minCodeSize + 1;
    };
    resetTable();
    std::vector<uint8_t> pixels;
    uint32_t bitPos = 0;
    auto readCode = [&](int bits) -> int {
        uint32_t v = 0;
        for (int i = 0; i < bits; ++i) {
            size_t byte = bitPos >> 3;
            if (byte >= lzw.size()) return -1;
            if (lzw[byte] & (1u << (bitPos & 7))) v |= (1u << i);
            ++bitPos;
        }
        return static_cast<int>(v);
    };
    std::vector<uint8_t> prev;
    while (true) {
        int code = readCode(codeSize);
        if (code == -1 || code == eoi) break;
        if (code == clear) {
            resetTable();
            prev.clear();
            continue;
        }
        std::vector<uint8_t> entry;
        if (code < dictSize && !table[static_cast<size_t>(code)].empty()) {
            entry = table[static_cast<size_t>(code)];
        } else if (code == dictSize && !prev.empty()) {
            entry = prev;
            entry.push_back(prev[0]);
        } else {
            break;  // corrupt stream
        }
        pixels.insert(pixels.end(), entry.begin(), entry.end());
        if (!prev.empty() && dictSize < static_cast<int>(table.size())) {
            std::vector<uint8_t> nc = prev;
            nc.push_back(entry[0]);
            table[static_cast<size_t>(dictSize++)] = nc;
            if (dictSize == (1 << codeSize) && codeSize < 12) ++codeSize;
        }
        prev = entry;
    }
    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(static_cast<size_t>(width) * height * 4, 0x00);
    size_t count =
        std::min(pixels.size(), static_cast<size_t>(width) * height);
    for (size_t i = 0; i < count; ++i) {
        uint8_t idx = pixels[i];
        if (static_cast<size_t>(idx) * 3 + 2 >= colorTable.size()) continue;
        size_t dst = i * 4;
        out.rgba[dst] = colorTable[static_cast<size_t>(idx) * 3];
        out.rgba[dst + 1] = colorTable[static_cast<size_t>(idx) * 3 + 1];
        out.rgba[dst + 2] = colorTable[static_cast<size_t>(idx) * 3 + 2];
        out.rgba[dst + 3] = 0xFF;
    }
    return true;
}

// --------------------------- JPEG decoding --------------------------------

struct HuffTable {
    uint8_t counts[17] = {0};
    std::vector<uint8_t> values;
    int minCode[17];
    int maxCode[17];
    int valPtr[17];

    void build() {
        int code = 0;
        int k = 0;
        for (int l = 1; l <= 16; ++l) {
            valPtr[l] = k;
            if (counts[l] > 0) {
                minCode[l] = code;
                code += counts[l];
                maxCode[l] = code - 1;
            } else {
                minCode[l] = 0x7FFFFFFF;
                maxCode[l] = -1;
            }
            k += counts[l];
            code <<= 1;
        }
    }
};

// Baseline (sequential, Huffman) JPEG decode into RGBA. Progressive and
// arithmetic coding are rejected.
bool jpegDecode(const uint8_t* data, size_t size, Image& out) {
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) return false;
    size_t pos = 2;
    int width = 0, height = 0, comps = 0;
    uint8_t compId[4] = {0};
    uint8_t hSamp[4] = {1, 1, 1, 1};
    uint8_t vSamp[4] = {1, 1, 1, 1};
    uint8_t qTables[4][64];
    bool qPresent[4] = {false};
    HuffTable dcTables[4];
    HuffTable acTables[4];
    bool dcPresent[4] = {false};
    bool acPresent[4] = {false};
    uint8_t compQSel[4] = {0};
    uint8_t compDcSel[4] = {0};
    uint8_t compAcSel[4] = {0};
    int restartInterval = 0;
    bool haveSOF = false;
    while (pos + 1 < size) {
        if (data[pos] != 0xFF) {
            ++pos;
            continue;
        }
        uint8_t marker = data[pos + 1];
        if (marker == 0xFF) {
            ++pos;
            continue;
        }
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) ||
            marker == 0x01 || marker == 0xD9) {
            pos += 2;
            continue;
        }
        if (pos + 4 > size) return false;
        size_t len = (size_t(data[pos + 2]) << 8) | size_t(data[pos + 3]);
        if (len < 2 || pos + 2 + len > size) return false;
        const uint8_t* body = data + pos + 4;
        size_t bodyLen = len - 2;
        if (marker == 0xDB) {  // DQT (zigzag order)
            size_t p = 0;
            while (p < bodyLen) {
                uint8_t pq = body[p] >> 4;
                uint8_t tq = body[p] & 0x0F;
                ++p;
                if (tq > 3) return false;
                if (pq == 1) {
                    if (p + 128 > bodyLen) return false;
                    for (int i = 0; i < 64; ++i)
                        qTables[tq][static_cast<size_t>(i)] = body[p + static_cast<size_t>(i) * 2];
                    p += 128;
                } else {
                    if (p + 64 > bodyLen) return false;
                    for (int i = 0; i < 64; ++i) qTables[tq][static_cast<size_t>(i)] = body[p + static_cast<size_t>(i)];
                    p += 64;
                }
                qPresent[tq] = true;
            }
        } else if ((marker == 0xC0 || marker == 0xC1) && bodyLen >= 6) {
            if (bodyLen < 6u + 3u * body[5]) return false;
            height = (body[1] << 8) | body[2];
            width = (body[3] << 8) | body[4];
            comps = body[5];
            if (width == 0 || height == 0) return false;
            if (width > 32768 || height > 32768) return false;
            if (comps < 1 || comps > 4) return false;
            for (int c = 0; c < comps; ++c) {
                size_t off = 6 + 3 * static_cast<size_t>(c);
                compId[c] = body[off];
                hSamp[c] = body[off + 1] >> 4;
                vSamp[c] = body[off + 1] & 0x0F;
                if (hSamp[c] == 0 || vSamp[c] == 0) return false;
                compQSel[c] = body[off + 2];
            }
            haveSOF = true;
        } else if (marker == 0xC2) {
            return false;  // progressive not supported
        } else if (marker == 0xC4) {  // DHT
            size_t p = 0;
            while (p + 1 < bodyLen) {
                uint8_t tc = body[p] >> 4;
                uint8_t th = body[p] & 0x0F;
                if (th > 3) return false;
                ++p;
                HuffTable& t = tc == 0 ? dcTables[th] : acTables[th];
                int total = 0;
                for (int i = 0; i < 16; ++i) {
                    t.counts[static_cast<size_t>(i) + 1] = body[p + static_cast<size_t>(i)];
                    total += body[p + static_cast<size_t>(i)];
                }
                p += 16;
                if (static_cast<size_t>(p) + static_cast<size_t>(total) > bodyLen) return false;
                t.values.assign(body + p, body + p + total);
                p += static_cast<size_t>(total);
                t.build();
                if (tc == 0)
                    dcPresent[th] = true;
                else
                    acPresent[th] = true;
            }
        } else if (marker == 0xDD && bodyLen >= 4) {  // DRI
            restartInterval = (body[0] << 8) | body[1];
        } else if (marker == 0xDA) {  // SOS
            if (!haveSOF) return false;
            if (bodyLen < 1 + 2u * body[0]) return false;
            int scanComps = body[0];
            if (scanComps != comps) return false;
            for (int c = 0; c < scanComps; ++c) {
                size_t off = 1 + 2 * static_cast<size_t>(c);
                uint8_t id = body[off];
                int slot = -1;
                for (int k = 0; k < comps; ++k)
                    if (compId[k] == id) slot = k;
                if (slot < 0) return false;
                compDcSel[slot] = body[off + 1] >> 4;
                compAcSel[slot] = body[off + 1] & 0x0F;
            }
            size_t scanHead = 1 + 2 * static_cast<size_t>(scanComps) + 3;
            if (pos + 2 + scanHead > size) return false;
            const uint8_t* scanData = data + pos + 2 + scanHead;
            size_t scanSize = size - (pos + 2 + scanHead);
            for (int c = 0; c < comps; ++c) {
                if (!qPresent[compQSel[c]]) return false;
                if (!dcPresent[compDcSel[c]]) return false;
                if (!acPresent[compAcSel[c]]) return false;
            }
            // entropy-coded bitstream reader with 0xFF00 stuffing
            struct BitReader {
                const uint8_t* d;
                size_t n;
                size_t byte = 0;
                int bit = 0;
                bool bad = false;
                int read(size_t bits) {
                    int v = 0;
                    for (size_t i = 0; i < bits; ++i) {
                        if (byte >= n) {
                            bad = true;
                            return 0;
                        }
                        while (d[byte] == 0xFF) {
                            if (byte + 1 >= n) {
                                bad = true;
                                return 0;
                            }
                            if (d[byte + 1] == 0x00) {
                                byte += 2;
                            } else {
                                // RSTn handled by the restart logic, any
                                // other marker ends the scan
                                bad = true;
                                return 0;
                            }
                            if (byte >= n) {
                                bad = true;
                                return 0;
                            }
                        }
                        int b = (d[byte] >> (7 - bit)) & 1;
                        v = (v << 1) | b;
                        if (++bit == 8) {
                            bit = 0;
                            ++byte;
                        }
                    }
                    return v;
                }
                void byteAlign() {
                    if (bit != 0) {
                        bit = 0;
                        ++byte;
                    }
                }
                void skipRestart() {
                    if (byte + 1 < n && d[byte] == 0xFF &&
                        d[byte + 1] >= 0xD0 && d[byte + 1] <= 0xD7)
                        byte += 2;
                }
            } br{scanData, scanSize, 0, 0, false};
            auto huffDecode = [&](const HuffTable& t) -> int {
                int code = 0;
                for (int l = 1; l <= 16; ++l) {
                    int b = br.read(1);
                    if (br.bad) return -1;
                    code = (code << 1) | b;
                    if (code >= t.minCode[l] && code <= t.maxCode[l]) {
                        int idx = t.valPtr[l] + code - t.minCode[l];
                        if (idx < 0 ||
                            static_cast<size_t>(idx) >= t.values.size())
                            return -1;
                        return t.values[static_cast<size_t>(idx)];
                    }
                }
                return -1;
            };
            auto extend = [&](int v, int bits) -> int {
                if (bits == 0) return 0;
                if (v < (1 << (bits - 1))) return v - (1 << bits) + 1;
                return v;
            };
            int hMax = 1, vMax = 1;
            for (int c = 0; c < comps; ++c) {
                if (hSamp[c] > hMax) hMax = hSamp[c];
                if (vSamp[c] > vMax) vMax = vSamp[c];
            }
            int mcusX = (width + hMax * 8 - 1) / (hMax * 8);
            int mcusY = (height + vMax * 8 - 1) / (vMax * 8);
            std::vector<std::vector<int16_t>> plane(static_cast<size_t>(comps));
            std::vector<int> planeW(static_cast<size_t>(comps)), planeH(static_cast<size_t>(comps));
            for (int c = 0; c < comps; ++c) {
                planeW[static_cast<size_t>(c)] = mcusX * hSamp[static_cast<size_t>(c)] * 8;
                planeH[static_cast<size_t>(c)] = mcusY * vSamp[static_cast<size_t>(c)] * 8;
                plane[static_cast<size_t>(c)].assign(
                    static_cast<size_t>(planeW[static_cast<size_t>(c)]) * static_cast<size_t>(planeH[static_cast<size_t>(c)]), 0);
            }
            static const int zz[64] = {
                0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
                12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
                35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
            // precomputed cos table for the IDCT
            static float ccos[8][8];
            static bool cosInit = false;
            if (!cosInit) {
                for (int u = 0; u < 8; ++u)
                    for (int x = 0; x < 8; ++x)
                        ccos[u][x] =
                            std::cos((2.f * static_cast<float>(x) + 1.f) * static_cast<float>(u) *
                                     3.14159265f / 16.f);
                cosInit = true;
            }
            const float halfSqrt2 = 0.70710678f;
            std::vector<int> pred(static_cast<size_t>(comps), 0);
            int restartCountdown = restartInterval;
            bool stop = false;
            int16_t block[64];
            float colPass[64];  // after horizontal 1D IDCT
            float pixel[64];    // final 8x8 samples
            for (int my = 0; my < mcusY && !stop; ++my) {
                for (int mx = 0; mx < mcusX && !stop; ++mx) {
                    if (restartInterval > 0 && restartCountdown == 0) {
                        br.byteAlign();
                        br.skipRestart();
                        if (br.bad) {
                            stop = true;
                            break;
                        }
                        std::fill(pred.begin(), pred.end(), 0);
                        restartCountdown = restartInterval;
                    }
                    if (restartInterval > 0) --restartCountdown;
                    for (int c = 0; c < comps && !stop; ++c) {
                        const uint8_t* q = qTables[compQSel[c]];
                        for (int by = 0; by < vSamp[c] && !stop; ++by) {
                            for (int bx = 0; bx < hSamp[c] && !stop; ++bx) {
                                std::fill(block, block + 64, 0);
                                // DC
                                int t = huffDecode(dcTables[compDcSel[c]]);
                                if (t < 0 || t > 15) {
                                    stop = true;
                                    break;
                                }
                                int diff = extend(br.read(static_cast<size_t>(t)), t);
                                if (br.bad) {
                                    stop = true;
                                    break;
                                }
                                pred[static_cast<size_t>(c)] += diff;
                                block[0] = static_cast<int16_t>(pred[static_cast<size_t>(c)] * q[0]);
                                // AC
                                int k = 1;
                                while (k < 64) {
                                    int rs = huffDecode(
                                        acTables[compAcSel[c]]);
                                    if (rs < 0) {
                                        stop = true;
                                        break;
                                    }
                                    int r = rs >> 4;
                                    int s = rs & 0x0F;
                                    if (s == 0) {
                                        if (r == 15) {
                                            k += 16;
                                            continue;
                                        }
                                        break;  // EOB
                                    }
                                    k += r;
                                    if (k > 63) {
                                        stop = true;
                                        break;
                                    }
                                    int v = extend(br.read(static_cast<size_t>(s)), s);
                                    if (br.bad) {
                                        stop = true;
                                        break;
                                    }
                                    block[static_cast<size_t>(zz[k])] =
                                        static_cast<int16_t>(v) * q[static_cast<size_t>(k)];
                                    ++k;
                                }
                                if (stop) break;
                                // separable IDCT (rows then columns)
                                for (int v = 0; v < 8; ++v) {
                                    for (int x = 0; x < 8; ++x) {
                                        float sum = 0.f;
                                        for (int u = 0; u < 8; ++u) {
                                            float cu =
                                                u == 0 ? halfSqrt2 : 1.f;
                                            sum += cu * block[v * 8 + u] *
                                                   ccos[u][x];
                                        }
                                        colPass[v * 8 + x] = 0.5f * sum;
                                    }
                                }
                                for (int y = 0; y < 8; ++y) {
                                    for (int x = 0; x < 8; ++x) {
                                        float sum = 0.f;
                                        for (int v = 0; v < 8; ++v) {
                                            float cv =
                                                v == 0 ? halfSqrt2 : 1.f;
                                            sum += cv * colPass[v * 8 + x] *
                                                   ccos[v][y];
                                        }
                                        pixel[y * 8 + x] =
                                            0.5f * sum + 128.f;
                                    }
                                }
                                int baseX = mx * hSamp[c] * 8 + bx * 8;
                                int baseY = my * vSamp[c] * 8 + by * 8;
                                for (int py = 0; py < 8; ++py) {
                                    int yIdx = baseY + py;
                                    if (yIdx >= planeH[static_cast<size_t>(c)]) break;
                                    for (int px = 0; px < 8; ++px) {
                                        int xIdx = baseX + px;
                                        if (xIdx >= planeW[static_cast<size_t>(c)]) break;
                                        float f = pixel[static_cast<size_t>(py) * 8 + static_cast<size_t>(px)];
                                        int iv =
                                            static_cast<int>(f + 0.5f);
                                        if (iv < 0) iv = 0;
                                        if (iv > 255) iv = 255;
                                        plane[static_cast<size_t>(c)][static_cast<size_t>(
                                                    yIdx) *
                                                    static_cast<size_t>(
                                                        planeW[static_cast<size_t>(c)]) +
                                                static_cast<size_t>(xIdx)] =
                                            static_cast<int16_t>(iv);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            // upsample (nearest) + color convert into RGBA
            out.width = width;
            out.height = height;
            out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0xFF);
            auto samplePlane = [&](int c, int fx, int fy) -> int {
                int pw = planeW[static_cast<size_t>(c)], ph = planeH[static_cast<size_t>(c)];
                int sx = static_cast<int>(
                    static_cast<double>(fx) * pw / width);
                int sy = static_cast<int>(
                    static_cast<double>(fy) * ph / height);
                if (sx >= pw) sx = pw - 1;
                if (sy >= ph) sy = ph - 1;
                if (sx < 0) sx = 0;
                if (sy < 0) sy = 0;
                return plane[static_cast<size_t>(c)][static_cast<size_t>(sy) * static_cast<size_t>(pw) + static_cast<size_t>(sx)];
            };
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    int r = 0, g = 0, b = 0;
                    if (comps == 1) {
                        int Y = samplePlane(0, x, y);
                        r = g = b = Y;
                    } else {
                        int Y = samplePlane(0, x, y);
                        int Cb = samplePlane(1, x, y) - 128;
                        int Cr = samplePlane(2, x, y) - 128;
                        r = static_cast<int>(Y + 1.402 * Cr);
                        g = static_cast<int>(Y - 0.344136 * Cb -
                                             0.714136 * Cr);
                        b = static_cast<int>(Y + 1.772 * Cb);
                    }
                    if (r < 0) r = 0;
                    if (r > 255) r = 255;
                    if (g < 0) g = 0;
                    if (g > 255) g = 255;
                    if (b < 0) b = 0;
                    if (b > 255) b = 255;
                    size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
                    out.rgba[dst] = static_cast<uint8_t>(r);
                    out.rgba[dst + 1] = static_cast<uint8_t>(g);
                    out.rgba[dst + 2] = static_cast<uint8_t>(b);
                    out.rgba[dst + 3] = 0xFF;
                }
            }
            return true;
        }
        pos += 2 + len;
    }
    return false;
}

class BuiltInThumbGenerator : public ThumbGenerator {
public:
    bool supports(const std::string& mime) const override {
        return mime == "image/png" || mime == "image/jpeg" ||
               mime == "image/gif";
    }

    bool decode(const uint8_t* data, size_t size, const std::string& mime,
                Image& out) override {
        if (mime == "image/png") return pngDecode(data, size, out);
        if (mime == "image/gif") return gifDecode(data, size, out);
        if (mime == "image/jpeg") return jpegDecode(data, size, out);
        return false;
    }

    bool encodePng(const Image& img, std::vector<uint8_t>& out) override {
        return pngEncode(img, out);
    }
};

}  // namespace

std::shared_ptr<ThumbGenerator> makeBuiltInThumbGenerator() {
    return std::make_shared<BuiltInThumbGenerator>();
}

}  // namespace thumb
}  // namespace metafs
