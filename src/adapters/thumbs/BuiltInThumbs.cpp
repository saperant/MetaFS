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

// ---- WebP (VP8L lossless) decoding, RFC 9649 section 3 ----
struct Vp8lBits {
    const uint8_t* d;
    size_t n;
    size_t pos = 0;
    int bit = 0;
    bool bad = false;

    uint32_t read(int count) {
        uint32_t v = 0;
        for (int i = 0; i < count; ++i) {
            if (pos >= n) {
                bad = true;
                return v;
            }
            v |= static_cast<uint32_t>((d[pos] >> bit) & 1) << i;
            if (++bit == 8) {
                bit = 0;
                ++pos;
            }
        }
        return v;
    }
};

struct HuffTree {
    int single = -1;
    std::vector<int32_t> counts;
    std::vector<int32_t> firstCode;
    std::vector<int32_t> firstIdx;
    std::vector<int32_t> syms;

    bool build(const std::vector<int>& lens) {
        counts.assign(16, 0);
        size_t total = 0;
        for (int len : lens) {
            if (len < 0 || len > 15) return false;
            if (len > 0) {
                ++counts[static_cast<size_t>(len)];
                ++total;
            }
        }
        if (total == 0) return false;
        if (total == 1) {
            for (size_t i = 0; i < lens.size(); ++i)
                if (lens[i] > 0) {
                    single = static_cast<int>(i);
                    break;
                }
            return true;
        }
        single = -1;
        int32_t space = 1 << 15;
        for (int len = 1; len <= 15; ++len)
            space -= counts[static_cast<size_t>(len)] << (15 - len);
        if (space != 0) return false;
        firstCode.assign(16, 0);
        firstIdx.assign(16, 0);
        int32_t code = 0;
        int32_t k = 0;
        for (int len = 1; len <= 15; ++len) {
            firstCode[static_cast<size_t>(len)] = code;
            firstIdx[static_cast<size_t>(len)] = k;
            code = (code + counts[static_cast<size_t>(len)]) << 1;
            k += counts[static_cast<size_t>(len)];
        }
        syms.assign(total, 0);
        std::vector<int32_t> next(16, 0);
        for (int len = 1; len <= 15; ++len)
            next[static_cast<size_t>(len)] = firstIdx[static_cast<size_t>(len)];
        for (size_t i = 0; i < lens.size(); ++i) {
            int len = lens[i];
            if (len > 0) {
                syms[static_cast<size_t>(next[static_cast<size_t>(len)])] =
                    static_cast<int32_t>(i);
                ++next[static_cast<size_t>(len)];
            }
        }
        return true;
    }

    int read(Vp8lBits& br) const {
        if (single >= 0) return single;
        int32_t code = 0;
        for (int len = 1; len <= 15; ++len) {
            code = (code << 1) | static_cast<int32_t>(br.read(1));
            if (br.bad) return -1;
            size_t l = static_cast<size_t>(len);
            if (counts[l] > 0 && code >= firstCode[l] &&
                code - firstCode[l] < counts[l])
                return static_cast<int>(
                    syms[static_cast<size_t>(firstIdx[l] +
                                            (code - firstCode[l]))]);
        }
        return -1;
    }
};

bool readHuffCode(Vp8lBits& br, size_t alphabet, std::vector<int>& lens,
                  HuffTree& tree) {
    lens.assign(alphabet, 0);
    static const int kOrder[19] = {17, 18, 0, 1, 2, 3,  4,  5,
                                   16, 6,  7, 8, 9, 10, 11, 12,
                                   13, 14, 15};
    if (br.read(1)) {
        int num = static_cast<int>(br.read(1)) + 1;
        int wide = static_cast<int>(br.read(1));
        int s = static_cast<int>(br.read(wide ? 8 : 1));
        if (br.bad || s < 0 || static_cast<size_t>(s) >= alphabet) return false;
        lens[static_cast<size_t>(s)] = 1;
        if (num == 2) {
            int s2 = static_cast<int>(br.read(8));
            if (br.bad || static_cast<size_t>(s2) >= alphabet) return false;
            lens[static_cast<size_t>(s2)] = 1;
        }
    } else {
        int numCodes = static_cast<int>(br.read(4)) + 4;
        std::vector<int> cl(19, 0);
        for (int i = 0; i < numCodes; ++i)
            cl[static_cast<size_t>(kOrder[i])] = static_cast<int>(br.read(3));
        HuffTree clTree;
        if (!clTree.build(cl)) return false;
        size_t maxSym = alphabet;
        if (br.read(1)) {
            int nbits = 2 + 2 * static_cast<int>(br.read(3));
            maxSym = 2 + static_cast<size_t>(br.read(nbits));
            if (maxSym > alphabet) return false;
        }
        int prev = 8;
        size_t sym = 0;
        while (sym < alphabet) {
            if (maxSym-- == 0) break;
            int c = clTree.read(br);
            if (c < 0) return false;
            if (c < 16) {
                lens[sym++] = c;
                if (c != 0) prev = c;
            } else {
                int slot = c - 16;
                int extra = (slot == 0) ? 2 : (slot == 1 ? 3 : 7);
                int off = (slot == 2) ? 11 : 3;
                int rep = static_cast<int>(br.read(extra)) + off;
                if (sym + static_cast<size_t>(rep) > alphabet) return false;
                int v = (c == 16) ? prev : 0;
                while (rep-- > 0) lens[sym++] = v;
            }
        }
    }
    if (br.bad) return false;
    return tree.build(lens);
}

struct HGroup {
    HuffTree green, red, blue, alpha, dist;
};

struct Vp8lTransform {
    int type = -1;
    int bits = 0;
    int xsize = 0;  // width before color-index bundling
    int ysize = 0;
    std::vector<uint32_t> data;
};

bool decodeVp8lStream(Vp8lBits& br, int xsize, int ysize, bool level0,
                      std::vector<uint32_t>& px);

bool readSubImage(Vp8lBits& br, int xsize, int ysize,
                  std::vector<uint32_t>& out) {
    return decodeVp8lStream(br, xsize, ysize, false, out);
}

int vp8lPrefixValue(int pref, Vp8lBits& br) {
    if (pref < 4) return pref + 1;
    int extra = (pref - 2) >> 1;
    int offset = (2 + (pref & 1)) << extra;
    return offset + static_cast<int>(br.read(extra)) + 1;
}

int vp8lMapDist(int code, int xsize) {
    static const int8_t kMap[120][2] = {
        {0, 1},   {1, 0},   {1, 1},   {-1, 1},  {0, 2},   {2, 0},
        {1, 2},   {-1, 2},  {2, 1},   {-2, 1},  {2, 2},   {-2, 2},
        {0, 3},   {3, 0},   {1, 3},   {-1, 3},  {3, 1},   {-3, 1},
        {2, 3},   {-2, 3},  {3, 2},   {-3, 2},  {0, 4},   {4, 0},
        {1, 4},   {-1, 4},  {4, 1},   {-4, 1},  {3, 3},   {-3, 3},
        {2, 4},   {-2, 4},  {4, 2},   {-4, 2},  {0, 5},   {3, 4},
        {-3, 4},  {4, 3},   {-4, 3},  {5, 0},   {1, 5},   {-1, 5},
        {5, 1},   {-5, 1},  {2, 5},   {-2, 5},  {5, 2},   {-5, 2},
        {4, 4},   {-4, 4},  {3, 5},   {-3, 5},  {5, 3},   {-5, 3},
        {0, 6},   {6, 0},   {1, 6},   {-1, 6},  {6, 1},   {-6, 1},
        {2, 6},   {-2, 6},  {6, 2},   {-6, 2},  {4, 5},   {-4, 5},
        {5, 4},   {-5, 4},  {3, 6},   {-3, 6},  {6, 3},   {-6, 3},
        {0, 7},   {7, 0},   {1, 7},   {-1, 7},  {5, 5},   {-5, 5},
        {7, 1},   {-7, 1},  {4, 6},   {-4, 6},  {6, 4},   {-6, 4},
        {2, 7},   {-2, 7},  {7, 2},   {-7, 2},  {3, 7},   {-3, 7},
        {7, 3},   {-7, 3},  {5, 6},   {-5, 6},  {6, 5},   {-6, 5},
        {8, 0},   {4, 7},   {-4, 7},  {7, 4},   {-7, 4},  {8, 1},
        {8, 2},   {6, 6},   {-6, 6},  {8, 3},   {5, 7},   {-5, 7},
        {7, 5},   {-7, 5},  {8, 4},   {6, 7},   {-6, 7},  {7, 6},
        {-7, 6},  {8, 5},   {7, 7},   {-7, 7},  {8, 6},   {8, 7}};
    if (code > 120) return code - 120;
    if (code < 1) return 1;
    int xi = kMap[code - 1][0];
    int yi = kMap[code - 1][1];
    int dist = xi + yi * xsize;
    return dist < 1 ? 1 : dist;
}

bool decodeVp8lStream(Vp8lBits& br, int xsize, int ysize, bool level0,
                      std::vector<uint32_t>& px) {
    if (xsize <= 0 || ysize <= 0 || xsize > 16384 || ysize > 16384)
        return false;
    std::vector<Vp8lTransform> transforms;
    if (level0) {
        while (br.read(1)) {
            Vp8lTransform t;
            t.type = static_cast<int>(br.read(2));
            t.xsize = xsize;
            t.ysize = ysize;
            if (t.type == 0 || t.type == 1) {
                t.bits = static_cast<int>(br.read(3)) + 2;
                int sw = (xsize + (1 << t.bits) - 1) >> t.bits;
                int sh = (ysize + (1 << t.bits) - 1) >> t.bits;
                if (!readSubImage(br, sw, sh, t.data)) return false;
            } else if (t.type == 2) {
                t.bits = 0;
            } else if (t.type == 3) {
                int cts = static_cast<int>(br.read(8)) + 1;
                if (!readSubImage(br, cts, 1, t.data)) return false;
                uint32_t acc = 0;
                for (size_t k = 0; k < t.data.size(); ++k) {
                    uint32_t cur = t.data[k];
                    uint32_t sum = 0;
                    for (int c = 0; c < 4; ++c) {
                        int shift = 24 - 8 * c;
                        int nv = static_cast<int>((acc >> shift) & 0xFF) +
                                 static_cast<int>((cur >> shift) & 0xFF);
                        sum |= static_cast<uint32_t>(nv & 0xFF) << shift;
                    }
                    t.data[k] = sum;
                    acc = sum;
                }
                t.bits = cts <= 2 ? 3 : (cts <= 4 ? 2 : (cts <= 16 ? 1 : 0));
                xsize = (xsize + (1 << t.bits) - 1) >> t.bits;
                if (xsize <= 0) return false;
            } else {
                return false;
            }
            transforms.push_back(t);
            if (br.bad) return false;
        }
    }
    int cacheBits = 0;
    if (br.read(1)) {
        cacheBits = static_cast<int>(br.read(4));
        if (cacheBits < 1 || cacheBits > 11) return false;
    }
    std::vector<uint32_t> huffImg;
    int huffBits = 0;
    int numGroups = 1;
    if (level0 && br.read(1)) {
        huffBits = static_cast<int>(br.read(3)) + 2;
        int hw = (xsize + (1 << huffBits) - 1) >> huffBits;
        int hh = (ysize + (1 << huffBits) - 1) >> huffBits;
        if (!readSubImage(br, hw, hh, huffImg)) return false;
        int maxGroup = 0;
        for (uint32_t v : huffImg) {
            int g = static_cast<int>((v >> 8) & 0xFFFF);
            if (g > maxGroup) maxGroup = g;
        }
        if (maxGroup > 1000) return false;
        numGroups = maxGroup + 1;
    }
    size_t cacheSize = cacheBits > 0 ? (1u << cacheBits) : 0;
    size_t greenAlphabet = 256 + 24 + cacheSize;
    std::vector<HGroup> groups(static_cast<size_t>(numGroups));
    std::vector<int> lens;
    for (int g = 0; g < numGroups; ++g) {
        HGroup& grp = groups[static_cast<size_t>(g)];
        if (!readHuffCode(br, greenAlphabet, lens, grp.green) ||
            !readHuffCode(br, 256, lens, grp.red) ||
            !readHuffCode(br, 256, lens, grp.blue) ||
            !readHuffCode(br, 256, lens, grp.alpha) ||
            !readHuffCode(br, 40, lens, grp.dist))
            return false;
    }
    if (br.bad) return false;
    size_t total = static_cast<size_t>(xsize) * static_cast<size_t>(ysize);
    px.assign(total, 0);
    std::vector<uint32_t> cache(cacheSize, 0);
    size_t i = 0;
    int x = 0;
    int y = 0;
    while (i < total) {
        const HGroup* grp = &groups[0];
        if (!huffImg.empty()) {
            int hw = (xsize + (1 << huffBits) - 1) >> huffBits;
            size_t hi = static_cast<size_t>(y >> huffBits) *
                            static_cast<size_t>(hw) +
                        static_cast<size_t>(x >> huffBits);
            if (hi >= huffImg.size()) return false;
            int g = static_cast<int>((huffImg[hi] >> 8) & 0xFFFF);
            if (g >= numGroups) return false;
            grp = &groups[static_cast<size_t>(g)];
        }
        int s = grp->green.read(br);
        if (s < 0 || br.bad) return false;
        if (s < 256) {
            int r = grp->red.read(br);
            int b = grp->blue.read(br);
            int a = grp->alpha.read(br);
            if (r < 0 || b < 0 || a < 0 || br.bad) return false;
            px[i] = (static_cast<uint32_t>(a) << 24) |
                    (static_cast<uint32_t>(r) << 16) |
                    (static_cast<uint32_t>(s) << 8) |
                    static_cast<uint32_t>(b);
        } else if (s < 280) {
            int len = vp8lPrefixValue(s - 256, br);
            int ds = grp->dist.read(br);
            if (ds < 0 || br.bad) return false;
            int dist = vp8lMapDist(vp8lPrefixValue(ds, br), xsize);
            if (dist < 1 || static_cast<size_t>(dist) > i) return false;
            if (i + static_cast<size_t>(len) > total)
                len = static_cast<int>(total - i);
            for (int k = 0; k < len; ++k) {
                px[i] = px[i - static_cast<size_t>(dist)];
                if (cacheBits > 0) {
                    size_t ci = static_cast<size_t>(
                        (0x1E35A7BDu * px[i]) >> (32 - cacheBits));
                    if (ci >= cacheSize) ci = 0;
                    cache[ci] = px[i];
                }
                ++i;
                if (++x == xsize) {
                    x = 0;
                    ++y;
                }
            }
            continue;
        } else {
            size_t ci = static_cast<size_t>(s) - 280;
            if (ci >= cacheSize) return false;
            px[i] = cache[ci];
        }
        if (cacheBits > 0) {
            size_t ci = static_cast<size_t>((0x1E35A7BDu * px[i]) >>
                                           (32 - cacheBits));
            if (ci >= cacheSize) ci = 0;
            cache[ci] = px[i];
        }
        ++i;
        if (++x == xsize) {
            x = 0;
            ++y;
        }
    }
    for (size_t ti = transforms.size(); ti-- > 0;) {
        const Vp8lTransform& tr = transforms[ti];
        if (tr.type == 2) {
            for (uint32_t& v : px) {
                uint32_t g = (v >> 8) & 0xFF;
                uint32_t rb = (v & 0x00FF00FFu) +
                              (((g << 16) | g) & 0x00FF00FFu);
                rb &= 0x00FF00FFu;
                v = (v & 0xFF00FF00u) | rb;
            }
        } else if (tr.type == 0) {
            int tw = (tr.xsize + (1 << tr.bits) - 1) >> tr.bits;
            std::vector<uint32_t> src(px);
            for (int yy = 0; yy < tr.ysize; ++yy)
                for (int xx = 0; xx < tr.xsize; ++xx) {
                    size_t idx = static_cast<size_t>(yy) *
                                    static_cast<size_t>(tr.xsize) +
                                static_cast<size_t>(xx);
                    uint32_t pred;
                    if (yy == 0 && xx == 0) {
                        pred = 0xFF000000u;
                    } else if (yy == 0) {
                        pred = px[idx - 1];
                    } else if (xx == 0) {
                        pred = px[idx - static_cast<size_t>(tr.xsize)];
                    } else {
                        int mode = static_cast<int>(
                            (tr.data[static_cast<size_t>(yy >> tr.bits) *
                                         static_cast<size_t>(tw) +
                                     static_cast<size_t>(xx >> tr.bits)] >>
                             8) & 0xF);
                        uint32_t L = px[idx - 1];
                        uint32_t T =
                            px[idx - static_cast<size_t>(tr.xsize)];
                        uint32_t TL = px[idx - static_cast<size_t>(tr.xsize) - 1];
                        uint32_t TR =
                            px[idx - static_cast<size_t>(tr.xsize) + 1];
                        auto avg = [](uint32_t a, uint32_t b) {
                            return (((a ^ b) & 0xFEFEFEFEu) >> 1) +
                                   (a & b);
                        };
                        auto clip = [](int v) {
                            return v < 0 ? 0 : (v > 255 ? 255 : v);
                        };
                        switch (mode) {
                            case 0: pred = 0xFF000000u; break;
                            case 1: pred = L; break;
                            case 2: pred = T; break;
                            case 3: pred = TR; break;
                            case 4: pred = TL; break;
                            case 5: pred = avg(avg(L, TR), T); break;
                            case 6: pred = avg(L, TL); break;
                            case 7: pred = avg(L, T); break;
                            case 8: pred = avg(TL, T); break;
                            case 9: pred = avg(T, TR); break;
                            case 10: pred = avg(avg(L, TL), avg(T, TR)); break;
                            case 11: {
                                int pa = 0;
                                int pb = 0;
                                for (int c = 0; c < 4; ++c) {
                                    int shift = 24 - 8 * c;
                                    int lv = static_cast<int>(
                                        (L >> shift) & 0xFF);
                                    int tv = static_cast<int>(
                                        (T >> shift) & 0xFF);
                                    int tlv = static_cast<int>(
                                        (TL >> shift) & 0xFF);
                                    int p = lv + tv - tlv;
                                    pa += (p > lv ? p - lv : lv - p);
                                    pb += (p > tv ? p - tv : tv - p);
                                }
                                pred = pa < pb ? L : T;
                                break;
                            }
                            case 12: {
                                uint32_t out = 0;
                                for (int c = 0; c < 4; ++c) {
                                    int shift = 24 - 8 * c;
                                    int lv = static_cast<int>(
                                        (L >> shift) & 0xFF);
                                    int tv = static_cast<int>(
                                        (T >> shift) & 0xFF);
                                    int tlv = static_cast<int>(
                                        (TL >> shift) & 0xFF);
                                    out |= static_cast<uint32_t>(
                                               clip(lv + tv - tlv))
                                           << shift;
                                }
                                pred = out;
                                break;
                            }
                            default: {
                                uint32_t av = avg(L, T);
                                uint32_t out = 0;
                                for (int c = 0; c < 4; ++c) {
                                    int shift = 24 - 8 * c;
                                    int avv = static_cast<int>(
                                        (av >> shift) & 0xFF);
                                    int tlv = static_cast<int>(
                                        (TL >> shift) & 0xFF);
                                    out |= static_cast<uint32_t>(
                                               clip(avv + (avv - tlv) / 2))
                                           << shift;
                                }
                                pred = out;
                                break;
                            }
                        }
                    }
                    uint32_t res = src[idx];
                    uint32_t out = 0;
                    for (int c = 0; c < 4; ++c) {
                        int shift = 24 - 8 * c;
                        int rv = static_cast<int>((res >> shift) & 0xFF);
                        int pv = static_cast<int>((pred >> shift) & 0xFF);
                        out |= static_cast<uint32_t>((rv + pv) & 0xFF)
                               << shift;
                    }
                    px[idx] = out;
                }
        } else if (tr.type == 1) {
            int tw = (tr.xsize + (1 << tr.bits) - 1) >> tr.bits;
            for (int yy = 0; yy < tr.ysize; ++yy)
                for (int xx = 0; xx < tr.xsize; ++xx) {
                    size_t idx = static_cast<size_t>(yy) *
                                    static_cast<size_t>(tr.xsize) +
                                static_cast<size_t>(xx);
                    uint32_t cte =
                        tr.data[static_cast<size_t>(yy >> tr.bits) *
                                     static_cast<size_t>(tw) +
                                 static_cast<size_t>(xx >> tr.bits)];
                    int g2r = static_cast<int>(cte & 0xFF);
                    int g2b = static_cast<int>((cte >> 8) & 0xFF);
                    int r2b = static_cast<int>((cte >> 16) & 0xFF);
                    auto delta = [](int tp, int c) {
                        int8_t ts = static_cast<int8_t>(tp);
                        int8_t cs = static_cast<int8_t>(c);
                        return (static_cast<int>(ts) * static_cast<int>(cs))
                               >> 5;
                    };
                    uint32_t v = px[idx];
                    int green = static_cast<int>((v >> 8) & 0xFF);
                    int red = static_cast<int>((v >> 16) & 0xFF);
                    int blue = static_cast<int>(v & 0xFF);
                    red = (red + delta(g2r, green)) & 0xFF;
                    blue = (blue + delta(g2b, green) +
                            delta(r2b, red)) &
                           0xFF;
                    px[idx] = (v & 0xFF00FF00u) |
                              (static_cast<uint32_t>(red) << 16) |
                              static_cast<uint32_t>(blue);
                }
        } else if (tr.type == 3) {
            size_t tableSize = tr.data.size();
            int reduced = (tr.xsize + (1 << tr.bits) - 1) >> tr.bits;
            int bpp = 8 >> tr.bits;
            std::vector<uint32_t> outPx(
                static_cast<size_t>(tr.xsize) *
                static_cast<size_t>(tr.ysize));
            for (int yy = 0; yy < tr.ysize; ++yy)
                for (int xx = 0; xx < tr.xsize; ++xx) {
                    uint32_t packed =
                        px[static_cast<size_t>(yy) *
                                static_cast<size_t>(reduced) +
                            static_cast<size_t>(xx >> tr.bits)];
                    int shift = (xx & ((1 << tr.bits) - 1)) * bpp;
                    uint32_t ci = ((packed >> 8) >> shift) &
                                  static_cast<uint32_t>((1 << bpp) - 1);
                    uint32_t c = ci < tableSize ? tr.data[ci] : 0;
                    outPx[static_cast<size_t>(yy) *
                               static_cast<size_t>(tr.xsize) +
                           static_cast<size_t>(xx)] = c;
                }
            px.swap(outPx);
        }
    }
    return !br.bad;
}

bool webpDecode(const uint8_t* data, size_t size, Image& out) {
    if (size < 12 || std::memcmp(data, "RIFF", 4) != 0 ||
        std::memcmp(data + 8, "WEBP", 4) != 0)
        return false;
    const uint8_t* vp8l = nullptr;
    size_t vp8lLen = 0;
    size_t pos = 12;
    while (pos + 8 <= size) {
        uint32_t len = static_cast<uint32_t>(data[pos + 4]) |
                       (static_cast<uint32_t>(data[pos + 5]) << 8) |
                       (static_cast<uint32_t>(data[pos + 6]) << 16) |
                       (static_cast<uint32_t>(data[pos + 7]) << 24);
        if (pos + 8 + len > size) break;
        if (std::memcmp(data + pos, "VP8L", 4) == 0) {
            vp8l = data + pos + 8;
            vp8lLen = len;
        }
        pos += 8 + len + (len & 1);
    }
    if (!vp8l || vp8lLen < 5 || vp8l[0] != 0x2F) return false;
    Vp8lBits br{vp8l + 1, vp8lLen - 1};
    int width = static_cast<int>(br.read(14)) + 1;
    int height = static_cast<int>(br.read(14)) + 1;
    br.read(1);
    if (br.read(3) != 0 || br.bad) return false;
    std::vector<uint32_t> px;
    if (!decodeVp8lStream(br, width, height, true, px)) return false;
    out.width = width;
    out.height = height;
    out.rgba.assign(px.size() * 4, 0);
    for (size_t i = 0; i < px.size(); ++i) {
        out.rgba[i * 4] = static_cast<uint8_t>((px[i] >> 16) & 0xFF);
        out.rgba[i * 4 + 1] = static_cast<uint8_t>((px[i] >> 8) & 0xFF);
        out.rgba[i * 4 + 2] = static_cast<uint8_t>(px[i] & 0xFF);
        out.rgba[i * 4 + 3] = static_cast<uint8_t>((px[i] >> 24) & 0xFF);
    }
    return true;
}

class BuiltInThumbGenerator : public ThumbGenerator {
public:
    bool supports(const std::string& mime) const override {
        return mime == "image/png" || mime == "image/jpeg" ||
               mime == "image/gif" || mime == "image/webp";
    }

    bool decode(const uint8_t* data, size_t size, const std::string& mime,
                Image& out) override {
        if (mime == "image/png") return pngDecode(data, size, out);
        if (mime == "image/gif") return gifDecode(data, size, out);
        if (mime == "image/jpeg") return jpegDecode(data, size, out);
        if (mime == "image/webp") return webpDecode(data, size, out);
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
