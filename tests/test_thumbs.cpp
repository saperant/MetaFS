#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "adapters/thumbs/BuiltInThumbs.hpp"
#include "adapters/thumbs/CommandPosterProvider.hpp"
#include "core/entities/Item.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/ThumbService.hpp"
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 't', 'h', 'u', 'm', 'b', 'X', 'X', 'X',
                          'X', 'X', 'X', '\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

AuthContext adminCtx() {
    AuthContext ctx;
    ctx.username = "admin";
    ctx.isAdmin = true;
    return ctx;
}

// Build a valid 8-bit RGBA PNG of the given size with a red/green gradient.
std::vector<uint8_t> makePng(int width, int height) {
    std::vector<uint8_t> rgba;
    rgba.reserve(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            rgba.push_back(static_cast<uint8_t>(x * 255 / (width - 1)));
            rgba.push_back(static_cast<uint8_t>(y * 255 / (height - 1)));
            rgba.push_back(0x7F);
            rgba.push_back(0xFF);
        }
    thumb::Image img;
    img.width = width;
    img.height = height;
    img.rgba = rgba;
    std::vector<uint8_t> png;
    auto gen = thumb::makeBuiltInThumbGenerator();
    CHECK(gen->encodePng(img, png));
    return png;
}

[[maybe_unused]] std::vector<uint8_t> fileBytes(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::vector<uint8_t> data;
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    return data;
}

// minimal GIF: 2x2, 4-color global color table, LZW-coded indices
std::vector<uint8_t> makeGif() {
    std::vector<uint8_t> g = {'G', 'I', 'F', '8', '9', 'a',
                              0x02, 0x00, 0x02, 0x00,  // 2x2
                              0x81, 0x00, 0x00};       // GCT, 4 colors
    // global color table: red, green, blue, white
    g.insert(g.end(), {0xFF, 0x00, 0x00});
    g.insert(g.end(), {0x00, 0xFF, 0x00});
    g.insert(g.end(), {0x00, 0x00, 0xFF});
    g.insert(g.end(), {0xFF, 0xFF, 0xFF});
    // image descriptor at (0,0), 2x2, no LCT
    g.insert(g.end(), {0x2C, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02,
                      0x00, 0x00});
    // LZW: min code size 2 -> clear=4, eoi=5, first free=6, codeSize=3.
    // Emit clear, literal 0, literal 1, eoi (2 pixels; the remaining two
    // stay transparent). Two literal codes grow the dict to 7, so the code
    // size stays 3 for the eoi code.
    g.insert(g.end(), {0x02});  // LZW min code size
    // bit stream (LSB first): 100 000 100 010 011 011 101 -> see below
    // we construct it programmatically:
    {
        std::vector<int> codes = {4, 0, 1, 5};
        std::vector<uint8_t> bits;
        for (int c : codes)
            for (int b = 0; b < 3; ++b)
                bits.push_back((c >> b) & 1);
        while (bits.size() % 8 != 0) bits.push_back(0);
        std::vector<uint8_t> lzw;
        for (size_t i = 0; i < bits.size(); i += 8) {
            uint8_t v = 0;
            for (int b = 0; b < 8; ++b) v |= static_cast<uint8_t>(bits[i + static_cast<size_t>(b)] << b);
            lzw.push_back(v);
        }
        g.push_back(static_cast<uint8_t>(lzw.size()));
        g.insert(g.end(), lzw.begin(), lzw.end());
        g.push_back(0x00);  // block terminator
    }
    g.push_back(0x3B);  // trailer
    return g;
}

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    std::shared_ptr<ThumbService> thumbs;
    Fixture() : root(mkTempDir()) {
        sqlite = std::make_shared<db::SqliteDatabase>(root + "/test.db");
        storage = std::make_shared<storage::LocalStorage>(root + "/store");
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        thumbs = std::make_shared<ThumbService>(
            sqlite, storage, thumb::makeBuiltInThumbGenerator(), 16);
        access->setThumbService(thumbs);
        access->volumeCreate(adminCtx(), "v");
    }
    Json put(const std::string& name, const std::vector<uint8_t>& data,
             const std::string& mime) {
        return access->itemPut(adminCtx(), "v", "0", name, data.data(),
                               static_cast<int64_t>(data.size()), mime);
    }
};

}  // namespace

TEST(thumb_png_roundtrip_and_dimensions) {
    auto gen = thumb::makeBuiltInThumbGenerator();
    CHECK(gen->supports("image/png"));
    CHECK(gen->supports("image/jpeg"));
    CHECK(gen->supports("image/gif"));
    CHECK(gen->supports("image/webp"));
    CHECK(!gen->supports("text/plain"));

    std::vector<uint8_t> png = makePng(40, 20);
    thumb::Image img;
    CHECK(gen->decode(png.data(), png.size(), "image/png", img));
    CHECK_EQ(img.width, 40);
    CHECK_EQ(img.height, 20);
    CHECK_EQ(img.rgba.size(), size_t(40 * 20 * 4));
    // gradient corner checks
    CHECK_EQ(img.rgba[0], 0);           // top-left R
    CHECK_EQ(img.rgba[1], 0);           // top-left G
    CHECK_EQ(img.rgba[(39 * 4)], 255);  // top-right R
    CHECK_EQ(img.rgba[(19 * 40 * 4) + 1], 255);  // bottom-left G

    // malformed / truncated data must not decode
    std::vector<uint8_t> junk(png.begin(), png.begin() + 30);
    thumb::Image bad;
    CHECK(!gen->decode(junk.data(), junk.size(), "image/png", bad));
    CHECK(!gen->decode(nullptr, 0, "image/png", bad));
}

TEST(thumb_png_encode_produces_valid_png) {
    auto gen = thumb::makeBuiltInThumbGenerator();
    std::vector<uint8_t> png = makePng(16, 8);
    // signature + IHDR
    CHECK_EQ(png.size() > 57, true);
    CHECK_EQ(png[0], 0x89);
    CHECK_EQ(png[1], 0x50);
    // re-decode our own encoding
    thumb::Image img;
    CHECK(gen->decode(png.data(), png.size(), "image/png", img));
    CHECK_EQ(img.width, 16);
    CHECK_EQ(img.height, 8);
}

std::vector<uint8_t> gradientWebp() {
    return {
        0x52, 0x49, 0x46, 0x46, 0x32, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
        0x56, 0x50, 0x38, 0x4C, 0x25, 0x00, 0x00, 0x00, 0x2F, 0x06, 0x00, 0x01,
        0x00, 0xB9, 0x8C, 0xE8, 0x7F, 0xEC, 0x22, 0xA2, 0xFF, 0x01, 0x85, 0x6C,
        0x23, 0x40, 0xE7, 0x74, 0xFE, 0x76, 0xBF, 0xC1, 0xA0, 0x08, 0x04, 0x52,
        0x9C, 0xC0, 0x08, 0xC7, 0x04, 0x00, 0x4C, 0xD2, 0x17, 0x00};
}

std::vector<uint8_t> paletteWebp() {
    return {
        0x52, 0x49, 0x46, 0x46, 0x36, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
        0x56, 0x50, 0x38, 0x4C, 0x2A, 0x00, 0x00, 0x00, 0x2F, 0x07, 0xC0, 0x01,
        0x00, 0x1F, 0x20, 0x10, 0x48, 0xDA, 0x1F, 0x7A, 0x8D, 0xF9, 0x17, 0x10,
        0x14, 0xF9, 0x3F, 0xDA, 0xFC, 0x07, 0x5F, 0x24, 0x40, 0x41, 0xDB, 0x36,
        0x4C, 0x49, 0x96, 0x64, 0x49, 0xBE, 0x0D, 0x44, 0x44, 0xFF, 0xC3, 0xFC,
        0xD0, 0x07};
}

std::vector<uint8_t> alphaWebp() {
    return {
        0x52, 0x49, 0x46, 0x46, 0x90, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
        0x56, 0x50, 0x38, 0x4C, 0x84, 0x00, 0x00, 0x00, 0x2F, 0x27, 0x40, 0x07,
        0x10, 0xB9, 0x0A, 0x44, 0xF4, 0x3F, 0x76, 0x51, 0x88, 0xE8, 0x7F, 0xC0,
        0x68, 0xDB, 0x36, 0x93, 0x69, 0xFF, 0xEC, 0xFF, 0x37, 0x0C, 0x0E, 0x0E,
        0x29, 0x68, 0xDB, 0x46, 0xDA, 0x77, 0x67, 0xFE, 0xE4, 0x8A, 0xC7, 0x81,
        0x24, 0x49, 0xA6, 0x35, 0xCF, 0xB6, 0x6D, 0xBF, 0xF7, 0x6D, 0x5B, 0xF7,
        0x3F, 0xCF, 0x0F, 0x01, 0x49, 0xE2, 0xF3, 0xE8, 0xF9, 0x0F, 0x1A, 0xA6,
        0x60, 0xFE, 0x01, 0x40, 0x07, 0x0F, 0x12, 0xF4, 0xB0, 0xC1, 0x43, 0x1C,
        0x39, 0x54, 0xE8, 0x63, 0x86, 0x0D, 0x77, 0xFC, 0x08, 0x11, 0x4F, 0x1A,
        0x39, 0xCA, 0xA9, 0xA3, 0x45, 0x3F, 0xA3, 0x98, 0x60, 0x36, 0x8B, 0x58,
        0x61, 0x33, 0xBB, 0x38, 0xE0, 0x34, 0x97, 0xB8, 0xE1, 0x31, 0xAF, 0xF8,
        0xE0, 0x77, 0x16, 0xCA, 0x82, 0x2C, 0xFC, 0x2C, 0x6A, 0xA8, 0x1B, 0xAA,
        0x86, 0x72, 0xA4, 0xCD, 0x7E, 0x45, 0x59, 0x00};
}

TEST(thumb_gif_decode) {
    auto gen = thumb::makeBuiltInThumbGenerator();
    std::vector<uint8_t> gif = makeGif();
    thumb::Image img;
    CHECK(gen->decode(gif.data(), gif.size(), "image/gif", img));
    CHECK_EQ(img.width, 2);
    CHECK_EQ(img.height, 2);
    // decoded pixels: 0(red), 1(green); the rest stays transparent
    CHECK_EQ(img.rgba[0], 0xFF);  // R of red
    CHECK_EQ(img.rgba[3], 0xFF);  // A of red
    CHECK_EQ(img.rgba[4], 0x00);  // R of green
    CHECK_EQ(img.rgba[5], 0xFF);  // G of green
    CHECK_EQ(img.rgba[7], 0xFF);  // A of green
    CHECK_EQ(img.rgba[8], 0x00);  // R of pixel 2 (unset)
    CHECK_EQ(img.rgba[11], 0x00);// A of pixel 2 (transparent)
}

TEST(thumb_webp_decode_gradient) {
    auto gen = thumb::makeBuiltInThumbGenerator();
    std::vector<uint8_t> webp = gradientWebp();
    thumb::Image img;
    CHECK(gen->decode(webp.data(), webp.size(), "image/webp", img));
    CHECK_EQ(img.width, 7);
    CHECK_EQ(img.height, 5);
    size_t p00 = 0;
    CHECK_EQ(img.rgba[p00], 0);      // R(0,0)
    CHECK_EQ(img.rgba[p00 + 1], 0);  // G
    CHECK_EQ(img.rgba[p00 + 2], 0);  // B
    CHECK_EQ(img.rgba[p00 + 3], 0xFF);
    size_t p64 = (4 * 7 + 6) * 4;
    CHECK_EQ(img.rgba[p64], 240);
    CHECK_EQ(img.rgba[p64 + 1], 204);
    CHECK_EQ(img.rgba[p64 + 2], 194);
    CHECK_EQ(img.rgba[p64 + 3], 0xFF);
}

TEST(thumb_webp_decode_palette) {
    auto gen = thumb::makeBuiltInThumbGenerator();
    std::vector<uint8_t> webp = paletteWebp();
    thumb::Image img;
    CHECK(gen->decode(webp.data(), webp.size(), "image/webp", img));
    CHECK_EQ(img.width, 8);
    CHECK_EQ(img.height, 8);
    size_t p00 = 0;
    CHECK_EQ(img.rgba[p00], 255);      // R(0,0) red
    CHECK_EQ(img.rgba[p00 + 1], 0);
    CHECK_EQ(img.rgba[p00 + 2], 0);
    CHECK_EQ(img.rgba[p00 + 3], 0xFF);
    size_t p77 = (7 * 8 + 7) * 4;
    CHECK_EQ(img.rgba[p77], 255);      // R(7,7) yellow
    CHECK_EQ(img.rgba[p77 + 1], 255);
    CHECK_EQ(img.rgba[p77 + 2], 0);
    CHECK_EQ(img.rgba[p77 + 3], 0xFF);
}

TEST(thumb_webp_decode_alpha_and_lz77) {
    auto gen = thumb::makeBuiltInThumbGenerator();
    std::vector<uint8_t> webp = alphaWebp();
    thumb::Image img;
    CHECK(gen->decode(webp.data(), webp.size(), "image/webp", img));
    CHECK_EQ(img.width, 40);
    CHECK_EQ(img.height, 30);
    size_t p00 = 0;
    CHECK_EQ(img.rgba[p00 + 3], 128);  // (0+0)%3 == 0 -> alpha 128
    size_t p34 = (4 * 40 + 3) * 4;     // known ground truth
    CHECK_EQ(img.rgba[p34], 33);
    CHECK_EQ(img.rgba[p34 + 1], 50);
    CHECK_EQ(img.rgba[p34 + 2], 13);
    CHECK_EQ(img.rgba[p34 + 3], 255);
    size_t p1020 = (20 * 40 + 10) * 4;  // row 20 repeats row 5 (LZ77)
    CHECK_EQ(img.rgba[p1020], img.rgba[(5 * 40 + 10) * 4]);
    CHECK_EQ(img.rgba[p1020 + 1], img.rgba[(5 * 40 + 10) * 4 + 1]);
    CHECK_EQ(img.rgba[p1020 + 3], img.rgba[(5 * 40 + 10) * 4 + 3]);
}

TEST(thumb_webp_thumbnail_generated) {
    Fixture f;
    Json meta = f.put("pic.webp", alphaWebp(), "image/webp");
    CHECK(meta.getPath("thumb.hash").isString());
    CHECK_EQ(meta.getPath("thumb.width").asInt(0), 16);
    CHECK_EQ(meta.getPath("thumb.height").asInt(0), 12);
    std::vector<uint8_t> thumbData = f.storage->readAll(
        "v", meta.getPath("thumb.hash").asString());
    auto gen = thumb::makeBuiltInThumbGenerator();
    thumb::Image img;
    CHECK(gen->decode(thumbData.data(), thumbData.size(), "image/png", img));
    CHECK_EQ(img.width, 16);
    CHECK_EQ(img.height, 12);
}

TEST(thumb_service_generates_and_scales) {
    Fixture f;
    std::vector<uint8_t> png = makePng(40, 20);
    Json meta = f.put("photo.png", png, "image/png");
    // on-write trigger must have created the thumbnail metadata
    CHECK(meta.getPath("thumb.hash").isString());
    CHECK_EQ(meta.getPath("thumb.width").asInt(0), 16);
    CHECK_EQ(meta.getPath("thumb.height").asInt(0), 8);
    CHECK_EQ(meta.getPath("thumb.src").asString(""),
             std::string("/v/thumb/" + meta.get("uid").asString()));

    // the thumbnail object must be a decodable PNG
    std::vector<uint8_t> thumbData = f.storage->readAll(
        "v", meta.getPath("thumb.hash").asString());
    auto gen = thumb::makeBuiltInThumbGenerator();
    thumb::Image img;
    CHECK(gen->decode(thumbData.data(), thumbData.size(), "image/png", img));
    CHECK_EQ(img.width, 16);
    CHECK_EQ(img.height, 8);
    // scaled content: top-left pixel must match the source's top-left
    std::vector<uint8_t> orig = png;
    thumb::Image origImg;
    CHECK(gen->decode(orig.data(), orig.size(), "image/png", origImg));
    CHECK_EQ(img.rgba[0], origImg.rgba[0]);
    CHECK_EQ(img.rgba[1], origImg.rgba[1]);

    // small images are not scaled up
    Json small = f.put("tiny.png", makePng(8, 4), "image/png");
    CHECK_EQ(small.getPath("thumb.width").asInt(0), 8);
    CHECK_EQ(small.getPath("thumb.height").asInt(0), 4);
}

TEST(thumb_pad_to_square) {
    Fixture f;
    f.thumbs->setPadToSquare(true);
    std::vector<uint8_t> png = makePng(40, 20);
    Json meta = f.put("photo.png", png, "image/png");
    // aspect-fit 16x8, then centered on a 16x16 transparent canvas
    CHECK_EQ(meta.getPath("thumb.width").asInt(0), 16);
    CHECK_EQ(meta.getPath("thumb.height").asInt(0), 16);
    std::vector<uint8_t> thumbData = f.storage->readAll(
        "v", meta.getPath("thumb.hash").asString());
    auto gen = thumb::makeBuiltInThumbGenerator();
    thumb::Image img;
    CHECK(gen->decode(thumbData.data(), thumbData.size(), "image/png", img));
    CHECK_EQ(img.width, 16);
    CHECK_EQ(img.height, 16);
    // content rows: top-left pixel matches source (offset y = (16-8)/2 = 4)
    std::vector<uint8_t> orig = png;
    thumb::Image origImg;
    CHECK(gen->decode(orig.data(), orig.size(), "image/png", origImg));
    size_t contentStart = (4 * 16 + 0) * 4;
    CHECK_EQ(img.rgba[contentStart], origImg.rgba[0]);
    // padding rows above the content are transparent
    size_t padStart = (0 * 16 + 0) * 4;
    CHECK_EQ(img.rgba[padStart + 3], 0);
    CHECK_EQ(img.rgba[padStart], 0);

    // square sources stay unchanged in size
    Json sq = f.put("square.png", makePng(10, 10), "image/png");
    CHECK_EQ(sq.getPath("thumb.width").asInt(0), 10);
    CHECK_EQ(sq.getPath("thumb.height").asInt(0), 10);
}

TEST(video_poster_frame_via_provider) {
    Fixture f;
    // stub provider: "extracts" a fixed PNG frame for any video/*
    std::vector<uint8_t> frame = makePng(40, 20);
    std::string framePath = f.root + "/frame.png";
    std::FILE* fp = std::fopen(framePath.c_str(), "wb");
    std::fwrite(frame.data(), 1, frame.size(), fp);
    std::fclose(fp);
    auto pp = std::make_shared<thumb::CommandPosterProvider>(
        std::vector<std::string>{"video/*"}, "cat " + framePath);
    f.thumbs->setPosterProvider(pp);

    Json meta = f.put("clip.mp4", std::vector<uint8_t>{1, 2, 3, 4},
                      "video/mp4");
    CHECK(meta.getPath("thumb.hash").isString());
    CHECK_EQ(meta.getPath("thumb.width").asInt(0), 16);
    CHECK_EQ(meta.getPath("thumb.height").asInt(0), 8);
    std::vector<uint8_t> thumbData = f.storage->readAll(
        "v", meta.getPath("thumb.hash").asString());
    auto gen = thumb::makeBuiltInThumbGenerator();
    thumb::Image img;
    CHECK(gen->decode(thumbData.data(), thumbData.size(), "image/png", img));
    CHECK_EQ(img.width, 16);
    CHECK_EQ(img.height, 8);
}

TEST(pdf_page_preview_via_provider) {
    Fixture f;
    std::vector<uint8_t> frame = makePng(40, 20);
    std::string framePath = f.root + "/page1.png";
    std::FILE* fp = std::fopen(framePath.c_str(), "wb");
    std::fwrite(frame.data(), 1, frame.size(), fp);
    std::fclose(fp);
    auto pp = std::make_shared<thumb::CommandPosterProvider>(
        std::vector<std::string>{"application/pdf"},
        "cat " + framePath);
    f.thumbs->setPosterProvider(pp);

    Json meta = f.put("lecture.pdf", std::vector<uint8_t>{'%', 'P', 'D', 'F'},
                      "application/pdf");
    CHECK(meta.getPath("thumb.hash").isString());
    CHECK_EQ(meta.getPath("thumb.width").asInt(0), 16);
    CHECK_EQ(meta.getPath("thumb.height").asInt(0), 8);
    std::vector<uint8_t> thumbData = f.storage->readAll(
        "v", meta.getPath("thumb.hash").asString());
    auto gen = thumb::makeBuiltInThumbGenerator();
    thumb::Image img;
    CHECK(gen->decode(thumbData.data(), thumbData.size(), "image/png", img));
    CHECK_EQ(img.width, 16);
    CHECK_EQ(img.height, 8);

    // unrelated mimes are untouched even with a provider attached
    Json plain = f.put("note.txt", std::vector<uint8_t>{'h', 'i'},
                       "text/plain");
    CHECK(!plain.getPath("thumb.hash").isString());
}

TEST(video_without_provider_no_thumb) {
    Fixture f;
    Json meta = f.put("clip.mp4", std::vector<uint8_t>{1, 2, 3, 4},
                      "video/mp4");
    CHECK(!meta.getPath("thumb.hash").isString());
}

TEST(thumb_lazy_generation_and_item_thumb) {
    Fixture f;
    std::vector<uint8_t> png = makePng(40, 20);
    Json meta = f.put("photo.png", png, "image/png");
    std::string uid = meta.get("uid").asString();
    std::string thumbHash = meta.getPath("thumb.hash").asString();

    // itemThumb streams the stored thumbnail
    std::string out1;
    bool ok = f.access->itemThumb(adminCtx(), "v", uid,
                                  [&out1](const uint8_t* p, int64_t n) {
                                      out1.append(p, p + n);
                                  });
    CHECK(ok);
    CHECK(out1.size() > 57);
    CHECK_EQ((unsigned char)out1[0], 0x89);  // PNG signature

    // deleting the thumbnail object forces lazy regeneration
    f.storage->remove("v", thumbHash);
    std::string out2;
    ok = f.access->itemThumb(adminCtx(), "v", uid,
                             [&out2](const uint8_t* p, int64_t n) {
                                 out2.append(p, p + n);
                             });
    CHECK(ok);
    CHECK(out2 == out1);

    // non-image items have no thumbnail
    Json txt = f.put("note.txt", {'h', 'i'}, "text/plain");
    std::string out3;
    ok = f.access->itemThumb(adminCtx(), "v", txt.get("uid").asString(),
                             [&out3](const uint8_t* p, int64_t n) {
                                 out3.append(p, p + n);
                             });
    CHECK(!ok);
    CHECK(out3.empty());

    // manual volume-wide (re-)generation skips non-images
    Json report = f.access->itemThumbs(adminCtx(), "v", true, {});
    CHECK_EQ(report.get("thumbnailed").asInt(0), 1);   // photo.png
    CHECK_EQ(report.get("skipped").asInt(0), 1);       // note.txt
    CHECK_EQ(report.get("errors").size(), size_t(0));
}

TEST(thumb_non_admin_denied) {
    Fixture f;
    std::vector<uint8_t> png = makePng(10, 10);
    f.put("p.png", png, "image/png");
    AuthContext user;
    user.username = "eve";
    user.isAdmin = false;
    bool threw = false;
    try {
        f.access->itemThumbs(user, "v", true, {});
    } catch (const Error& e) {
        threw = true;
        CHECK_EQ(e.code() == Errc::Permission, true);
    }
    CHECK(threw);
}

TEST(thumb_volume_report_and_regeneration) {
    Fixture f;
    Json pngMeta = f.put("photo.png", makePng(40, 20), "image/png");
    std::string uid = pngMeta.get("uid").asString();
    Json txtMeta = f.put("note.txt", {'h', 'i'}, "text/plain");

    // unsupported mime is skipped, unknown uids land in the error report
    Json report = f.thumbs->thumbVolumeItems(
        "v", false, {uid, txtMeta.get("uid").asString(), "nosuchuid"});
    CHECK_EQ(report.get("thumbnailed").asInt(0), int64_t(1));
    CHECK_EQ(report.get("skipped").asInt(0), int64_t(1));
    Json errors = report.get("errors");
    CHECK_EQ(errors.size(), size_t(1));
    CHECK_EQ(errors.array()[0].get("uid").asString(), std::string("nosuchuid"));
    CHECK_EQ(errors.array()[0].get("error").asString(),
             std::string("no such item"));

    // regeneration replaces a stale thumb.hash with the fresh one
    Json patch = Json::makeObject();
    patch.setPath("thumb.hash",
                  Json(std::string(64, 'f')));
    f.access->itemMetaSet(adminCtx(), "v", uid, patch, {});
    Json again = f.thumbs->thumbVolumeItems("v", false, {uid});
    CHECK_EQ(again.get("thumbnailed").asInt(0), int64_t(1));
    Json meta = f.access->itemMeta(adminCtx(), "v", uid);
    CHECK(meta.getPath("thumb.hash").asString() != std::string(64, 'f'));
    CHECK(meta.getPath("thumb.hash").isString());
}

int main() { return metatest::runAll("thumbnails"); }
