#include "adapters/extractors/BuiltInAudioFormats.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace metafs {
namespace extract {
namespace {

uint32_t rd32le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

uint64_t rd64le(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i)
        v = (v << 8) | static_cast<uint64_t>(p[i]);
    return v;
}

uint32_t rd32be(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
           static_cast<uint32_t>(p[2]) << 8 | static_cast<uint32_t>(p[3]);
}

uint64_t rd64be(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<uint64_t>(p[i]);
    return v;
}

void setTag(Json& patch, const std::string& key, const std::string& value) {
    if (!value.empty()) patch.set(key, value);
}

// ---- WAV (RIFF/WAVE): duration from the fmt and data chunks ----

class WavExtractor : public Extractor {
public:
    std::string name() const override { return "audio"; }
    bool applies(const std::string& mime) const override {
        return mime == "audio/x-wav" || mime == "audio/wav" ||
               mime == "audio/wave";
    }
    Json extract(const uint8_t* d, size_t n,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        if (n < 44 || std::memcmp(d, "RIFF", 4) != 0 ||
            std::memcmp(d + 8, "WAVE", 4) != 0)
            return patch;
        // walk the chunks: "fmt " carries byteRate, "data" the payload
        uint32_t byteRate = 0;
        uint64_t dataSize = 0;
        size_t pos = 12;
        while (pos + 8 <= n) {
            uint32_t size = rd32le(d + pos + 4);
            if (std::memcmp(d + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= n) {
                byteRate = rd32le(d + pos + 16);  // byte 8 of the chunk
            } else if (std::memcmp(d + pos, "data", 4) == 0) {
                // the declared size may be capped by the actual payload
                dataSize = std::min<uint64_t>(size,
                                              n - (pos + 8));
            }
            pos += 8 + size + (size & 1);  // chunks are word-aligned
            if (size == 0) break;           // a zero-size chunk cannot advance
        }
        if (byteRate > 0 && dataSize > 0)
            patch.set("duration",
                      static_cast<double>(dataSize) /
                          static_cast<double>(byteRate));
        return patch;
    }
};

// ---- FLAC: STREAMINFO duration + VORBIS_COMMENT tags ----

class FlacExtractor : public Extractor {
public:
    std::string name() const override { return "audio"; }
    bool applies(const std::string& mime) const override {
        return mime == "audio/flac" || mime == "audio/x-flac";
    }
    Json extract(const uint8_t* d, size_t n,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        if (n < 8 || std::memcmp(d, "fLaC", 4) != 0) return patch;
        // metadata blocks: 1 byte type|0x80-last, 3 bytes size
        size_t pos = 4;
        bool last = false;
        while (!last && pos + 4 <= n) {
            uint8_t header = d[pos];
            last = (header & 0x80) != 0;
            uint8_t type = header & 0x7F;
            size_t size = (static_cast<size_t>(d[pos + 1]) << 16) |
                          (static_cast<size_t>(d[pos + 2]) << 8) |
                          static_cast<size_t>(d[pos + 3]);
            if (pos + 4 + size > n) break;
            const uint8_t* body = d + pos + 4;
            if (type == 0 && size >= 18) {
                // STREAMINFO: after 10 bytes of block/frame sizes, one
                // 64-bit big-endian bit field — 20 bits sample rate,
                // 3 bits channels-1, 5 bits bps-1, 36 bits total samples
                uint64_t packed = rd64be(body + 10);
                uint32_t sampleRate =
                    static_cast<uint32_t>(packed >> 44) & 0xFFFFF;
                uint64_t totalSamples = packed & 0xFFFFFFFFFULL;
                if (sampleRate > 0 && totalSamples > 0)
                    patch.set("duration", static_cast<double>(totalSamples) /
                                              static_cast<double>(sampleRate));
            } else if (type == 4) {
                parseVorbisComment(body, size, patch);
            }
            pos += 4 + size;
        }
        return patch;
    }

private:
    // Vorbis comments: 32-bit LE vendor length, vendor, 32-bit LE count,
    // then "KEY=value" entries with 32-bit LE lengths
    static void parseVorbisComment(const uint8_t* p, size_t n,
                                   Json& patch) {
        auto le32 = [&](size_t off) {
            return off + 4 <= n ? rd32le(p + off) : 0;
        };
        size_t pos = 0;
        uint32_t vendorLen = le32(0);
        pos = 4 + static_cast<size_t>(vendorLen);
        if (pos + 4 > n) return;
        uint32_t count = le32(pos);
        pos += 4;
        for (uint32_t i = 0; i < count && pos + 4 <= n; ++i) {
            uint32_t len = le32(pos);
            pos += 4;
            if (pos + len > n) break;
            std::string entry(reinterpret_cast<const char*>(p + pos), len);
            pos += len;
            auto eq = entry.find('=');
            if (eq == std::string::npos) continue;
            std::string key = entry.substr(0, eq);
            std::string value = entry.substr(eq + 1);
            for (char& c : key)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            if (key == "TITLE") setTag(patch, "title", value);
            else if (key == "ARTIST") setTag(patch, "artist", value);
            else if (key == "ALBUM") setTag(patch, "album", value);
            else if (key == "GENRE") setTag(patch, "genre", value);
            else if (key == "DATE") setTag(patch, "year", value);
            else if (key == "TRACKNUMBER")
                setTag(patch, "track", value);
        }
    }
};

// ---- Ogg Vorbis / Opus: ident header + comment tags, duration from
// the last page's granule position (a byte scan for page headers)

class OggExtractor : public Extractor {
public:
    std::string name() const override { return "audio"; }
    bool applies(const std::string& mime) const override {
        return mime == "application/ogg" || mime == "audio/ogg" ||
               mime == "audio/vorbis" || mime == "audio/opus" ||
               mime == "audio/x-opus";
    }
    Json extract(const uint8_t* d, size_t n,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        if (n < 27 || std::memcmp(d, "OggS", 4) != 0) return patch;
        // page header: magic(4) version(1) headerType(1) granule(8)
        // serial(4) sequence(4) crc(4) segmentCount(1) segmentTable
        int sampleRate = 0;
        uint64_t maxGranule = 0;
        size_t pos = 0;
        int pageIndex = 0;
        while (pos + 27 <= n && std::memcmp(d + pos, "OggS", 4) == 0) {
            uint64_t granule = rd64le(d + pos + 6);
            if (granule > maxGranule) maxGranule = granule;
            uint8_t segs = d[pos + 26];
            size_t segTable = pos + 27;
            if (segTable + segs > n) break;
            // the page payload is the sum of ALL lacing values: a
            // value < 255 ends a packet, but the page can carry more
            // packets after it
            size_t payloadLen = 0;
            for (uint8_t i = 0; i < segs; ++i)
                payloadLen += d[segTable + i];
            const uint8_t* payload = d + segTable + segs;
            if (payloadLen > static_cast<size_t>(d + n - payload)) break;
            if (pageIndex == 0 && payloadLen >= 11) {
                // identification header: sample rate
                if (std::memcmp(payload, "\x01vorbis", 7) == 0)
                    sampleRate = static_cast<int>(rd32le(payload + 12));
                else if (std::memcmp(payload, "OpusHead", 8) == 0)
                    sampleRate = 48000;  // granule is always 48 kHz
            } else if (pageIndex == 1) {
                // comment header: the tags
                if (payloadLen >= 7 &&
                    std::memcmp(payload, "\x03vorbis", 7) == 0)
                    parseCommentTags(payload + 7, payloadLen - 7, patch);
                else if (payloadLen >= 8 &&
                         std::memcmp(payload, "OpusTags", 8) == 0)
                    parseCommentTags(payload + 8, payloadLen - 8, patch);
            }
            ++pageIndex;
            pos = static_cast<size_t>(payload - d) + payloadLen;
        }
        if (sampleRate > 0 && maxGranule > 0)
            patch.set("duration",
                      static_cast<double>(maxGranule) /
                          static_cast<double>(sampleRate));
        return patch;
    }

private:
    // comment header body (after the magic): 32-bit LE vendor length +
    // vendor, count, then "KEY=value" entries with 32-bit LE lengths
    static void parseCommentTags(const uint8_t* p, size_t n, Json& patch) {
        if (n < 8) return;
        uint32_t vendorLen = rd32le(p);
        if (static_cast<size_t>(vendorLen) > n) return;
        size_t pos = 4 + static_cast<size_t>(vendorLen);
        if (pos + 4 > n) return;
        uint32_t count = rd32le(p + pos);
        pos += 4;
        for (uint32_t i = 0; i < count && pos + 4 <= n; ++i) {
            uint32_t len = rd32le(p + pos);
            pos += 4;
            if (pos + len > n) break;
            std::string entry(reinterpret_cast<const char*>(p + pos), len);
            pos += len;
            auto eq = entry.find('=');
            if (eq == std::string::npos) continue;
            std::string key = entry.substr(0, eq);
            std::string value = entry.substr(eq + 1);
            for (char& c : key)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            if (key == "TITLE") setTag(patch, "title", value);
            else if (key == "ARTIST") setTag(patch, "artist", value);
            else if (key == "ALBUM") setTag(patch, "album", value);
            else if (key == "GENRE") setTag(patch, "genre", value);
            else if (key == "DATE") setTag(patch, "year", value);
            else if (key == "TRACKNUMBER") setTag(patch, "track", value);
        }
    }
};

// ---- M4A / MP4 audio: duration from the mvhd atom ----

class Mp4AudioExtractor : public Extractor {
public:
    std::string name() const override { return "audio"; }
    bool applies(const std::string& mime) const override {
        return mime == "audio/mp4" || mime == "audio/m4a" ||
               mime == "video/mp4";
    }
    Json extract(const uint8_t* d, size_t n,
                 const std::string& mime) const override {
        (void)mime;
        Json patch = Json::makeObject();
        size_t payloadSize = 0;
        const uint8_t* mvhd = findAtom(d, n, "mvhd", &payloadSize);
        if (!mvhd || payloadSize < 4) return patch;
        // mvhd payload: version(1) flags(3), then (v0) creation(4)
        // modification(4) timescale(4) duration(4); v1 uses 8-byte times
        uint8_t version = mvhd[0];
        uint32_t timescale = 0;
        uint64_t duration = 0;
        if (version == 0 && payloadSize >= 20) {
            timescale = rd32be(mvhd + 12);
            duration = rd32be(mvhd + 16);
        } else if (version == 1 && payloadSize >= 32) {
            timescale = rd32be(mvhd + 20);
            duration = rd64be(mvhd + 24);
        }
        if (timescale > 0 && duration > 0)
            patch.set("duration",
                      static_cast<double>(duration) /
                          static_cast<double>(timescale));
        return patch;
    }

private:
    // Depth-first walk of the atom tree; returns the payload of the
    // first atom with the given 4CC and its payload size.
    static const uint8_t* findAtom(const uint8_t* d, size_t n,
                                   const char* name,
                                   size_t* payloadSize) {
        size_t cur = 0;
        while (cur + 8 <= n) {
            size_t size = rd32be(d + cur);
            if (size == 0) size = n - cur;  // extends to the end
            if (size < 8 || cur + size > n) return nullptr;
            const uint8_t* type = d + cur + 4;
            if (std::memcmp(type, name, 4) == 0) {
                *payloadSize = size - 8;
                return d + cur + 8;
            }
            // descend into the container atoms that can hold mvhd
            if (std::memcmp(type, "moov", 4) == 0 ||
                std::memcmp(type, "udta", 4) == 0 ||
                std::memcmp(type, "trak", 4) == 0) {
                const uint8_t* sub =
                    findAtom(d + cur + 8, size - 8, name, payloadSize);
                if (sub) return sub;
            }
            cur += size;
        }
        return nullptr;
    }
};

}  // namespace

std::vector<std::shared_ptr<Extractor>> makeAudioFormatExtractors() {
    std::vector<std::shared_ptr<Extractor>> out;
    out.push_back(std::make_shared<WavExtractor>());
    out.push_back(std::make_shared<FlacExtractor>());
    out.push_back(std::make_shared<OggExtractor>());
    out.push_back(std::make_shared<Mp4AudioExtractor>());
    return out;
}

}  // namespace extract
}  // namespace metafs
