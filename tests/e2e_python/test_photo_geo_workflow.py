#!/usr/bin/env python3
"""
MetaFS E2E Tests - Photo & Geo Workflow (personas P3/P6)

Exercises the photographer and traveler user stories (see
user_stories.md):
  US-31  bulk import with EXIF-style extraction (image dimensions)
  US-32  find photos by place (location: queries)
  US-33  thumbnails for contact sheets (mfs thumb)
  US-34  histograms over captured metadata (mfs hist)
  US-42  geo-tag by city name (location.city resolves to coordinates)
  US-43  region queries (location:city=Vienna,dist=200km)
  US-44  trip timeline (hist over creation times)

No external dependencies: real PNG/JPEG fixtures are crafted in-process,
and the city lookups run against the Geonames fallback table (a real
cities500 dump extends coverage, but is not required for these cities).
"""

import os
import sys
import json
import struct
import zlib

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness


def make_png(width, height, rgb=(255, 0, 0)):
    """A minimal valid 8-bit RGB PNG (decodable by the thumbnailer)."""
    def chunk(typ, data):
        out = struct.pack(">I", len(data)) + typ + data
        return out + struct.pack(">I", zlib.crc32(typ + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    row = b"\x00" + bytes(rgb) * width
    idat = zlib.compress(row * height)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
            + chunk(b"IDAT", idat) + chunk(b"IEND", b""))


def make_jpeg(width, height):
    """A minimal JPEG with an SOF0 frame carrying the dimensions (the
    same fixture shape the C++ extractor tests use)."""
    d = bytearray([0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x07,
                  0x4A, 0x46, 0x49, 0x46, 0x00,  # "JFIF\0"
                  0xFF, 0xC0, 0x00, 0x0B, 0x08,
                  (height >> 8) & 0xFF, height & 0xFF,
                  (width >> 8) & 0xFF, width & 0xFF,
                  0x01, 0x01, 0x11, 0x00,
                  0xFF, 0xD9])
    return bytes(d)


def write_bytes(path, data):
    with open(path, "wb") as f:
        f.write(data)


def find_uid(harness, volume, name):
    result = harness.run_cli(
        ["--volume", volume, "find", "name:" + name, "-j"], check=False)
    if result.returncode != 0:
        return None
    try:
        hits = json.loads(result.stdout)
    except ValueError:
        return None
    for item in hits:
        if item.get("name") == name:
            return item.get("uid")
    return None


def item_json(harness, volume, name):
    result = harness.run_cli(
        ["--volume", volume, "find", "name:" + name, "-j"], check=False)
    for item in json.loads(result.stdout):
        if item.get("name") == name:
            return item
    return {}


# =============================================================================
# US-31 + US-34: dimensions extracted, histograms over them
# =============================================================================

def test_us31_image_metadata_and_queries(harness):
    """Dimensions land in the metadata and are queryable."""
    volume = "photovol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "shoot")
    os.makedirs(work, exist_ok=True)
    write_bytes(os.path.join(work, "big.png"), make_png(3000, 2000, (9, 9, 9)))
    write_bytes(os.path.join(work, "small.png"), make_png(800, 600, (1, 1, 1)))
    harness.put_file(volume, os.path.join(work, "big.png"), "big.png")
    harness.put_file(volume, os.path.join(work, "small.png"), "small.png")

    meta = item_json(harness, volume, "big.png")
    image = meta.get("image", {})
    assert image.get("width") == 3000, meta
    assert image.get("height") == 2000, meta
    assert abs(image.get("megapixels", 0) - 6.0) < 0.01, meta

    # smart ranges find by dimensions and megapixels
    out = harness.run_cli(
        ["--volume", volume, "find", "image.width:2000..4000"],
        check=False).stdout
    assert "big.png" in out and "small.png" not in out, out
    out = harness.run_cli(
        ["--volume", volume, "find", "image.megapixels:5..8"],
        check=False).stdout
    assert "big.png" in out and "small.png" not in out, out

    # US-34: a histogram over the captured key buckets the values
    out = harness.run_cli(
        ["--volume", volume, "hist", "image.width"], check=False).stdout
    assert "3000" in out and "800" in out, out


# =============================================================================
# US-33: thumbnails for contact sheets
# =============================================================================

def test_us33_thumbnail_export(harness):
    """mfs thumb exports a decodable PNG thumbnail."""
    volume = "thumbvol"
    assert harness.create_volume(volume)

    photo = os.path.join(harness.temp_dir, "photo.png")
    write_bytes(photo, make_png(1200, 800))
    harness.put_file(volume, photo, "photo.png")
    uid = find_uid(harness, volume, "photo.png")
    assert uid

    # the on-write trigger already recorded thumbnail metadata
    meta = item_json(harness, volume, "photo.png")
    assert meta.get("thumb", {}).get("hash"), meta

    dst = os.path.join(harness.temp_dir, "contact.png")
    result = harness.run_cli(["--volume", volume, "thumb", uid, dst],
                             check=False)
    assert result.returncode == 0, result.stderr
    with open(dst, "rb") as f:
        assert f.read(8) == b"\x89PNG\r\n\x1a\n", "not a PNG"
    assert os.path.getsize(dst) > 0


# =============================================================================
# US-32 + US-42 + US-43: geo tagging and place queries
# =============================================================================

def test_us32_us42_us43_geo_queries(harness):
    """City names resolve to coordinates; location queries find items
    by place and by region."""
    volume = "geovol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "trip")
    os.makedirs(work, exist_ok=True)
    write_bytes(os.path.join(work, "lisbon.png"), make_png(64, 64, (1, 2, 3)))
    write_bytes(os.path.join(work, "tokyo.png"), make_png(64, 64, (4, 5, 6)))
    write_bytes(os.path.join(work, "journal.txt"), b"dear diary")
    harness.put_file(volume, os.path.join(work, "lisbon.png"), "lisbon.png")
    harness.put_file(volume, os.path.join(work, "tokyo.png"), "tokyo.png")
    harness.put_file(volume, os.path.join(work, "journal.txt"),
                     "journal.txt")
    lisbon_uid = find_uid(harness, volume, "lisbon.png")
    tokyo_uid = find_uid(harness, volume, "tokyo.png")
    journal_uid = find_uid(harness, volume, "journal.txt")
    assert lisbon_uid and tokyo_uid and journal_uid

    # US-42: tagging by city name resolves to coordinates (the Geonames
    # fallback table covers major cities without a cities500 dump)
    result = harness.run_cli(
        ["--volume", volume, "meta", "--location.city=Vienna", lisbon_uid],
        check=False)
    assert result.returncode == 0, result.stderr
    meta = item_json(harness, volume, "lisbon.png")
    location = meta.get("location", {})
    assert abs(location.get("lat", 0) - 48.208174) < 0.01, meta
    assert abs(location.get("long", 0) - 16.373819) < 0.01, meta

    # US-32: find photos by place
    result = harness.run_cli(
        ["--volume", volume, "meta", "--location.city=Tokyo", tokyo_uid],
        check=False)
    assert result.returncode == 0, result.stderr
    out = harness.run_cli(
        ["--volume", volume, "find", "location:Vienna"],
        check=False).stdout
    assert "lisbon.png" in out, out
    assert "tokyo.png" not in out, out
    out = harness.run_cli(
        ["--volume", volume, "find", "location:Tokyo"], check=False).stdout
    assert "tokyo.png" in out, out

    # US-43: region query — Vienna within 200km finds the Vienna item,
    # not the one in Tokyo
    out = harness.run_cli(
        ["--volume", volume, "find", "location:city=Vienna,dist=200km"],
        check=False).stdout
    assert "lisbon.png" in out, out
    assert "tokyo.png" not in out, out

    # an untagged journal note is not returned by place queries, but a
    # tagged one is (geo-tagging is not images-only)
    out = harness.run_cli(
        ["--volume", volume, "find", "location:Vienna"], check=False).stdout
    assert "journal.txt" not in out, out
    harness.run_cli(
        ["--volume", volume, "meta", "--location.city=Vienna", journal_uid])
    out = harness.run_cli(
        ["--volume", volume, "find", "location:Vienna"], check=False).stdout
    assert "journal.txt" in out, out


# =============================================================================
# US-44: trip timeline
# =============================================================================

def test_us44_timeline(harness):
    """Creation times are queryable and bucket into a timeline."""
    volume = "timevol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "days")
    os.makedirs(work, exist_ok=True)
    for i in range(3):
        write_bytes(os.path.join(work, "day%d.png" % i),
                    make_png(8, 8, (i * 40, 0, 0)))
        harness.put_file(volume, os.path.join(work, "day%d.png" % i),
                         "day%d.png" % i)
        uid = find_uid(harness, volume, "day%d.png" % i)
        assert uid
        meta = item_json(harness, volume, "day%d.png" % i)
        assert meta.get("otime"), "creation time missing"

    # relative-time smart values find recent items
    out = harness.run_cli(
        ["--volume", volume, "find", "otime:1dy ago.."], check=False).stdout
    for i in range(3):
        assert "day%d.png" % i in out, out

    # the histogram buckets creation times
    out = harness.run_cli(
        ["--volume", volume, "hist", "otime"], check=False).stdout
    assert out.strip(), "empty otime histogram"


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Photo & Geo Workflow (P3/P6)")
    print("=" * 70)

    harness = MetaFSTestHarness()

    tests = [
        ("US-31/34: image metadata, queries and histograms",
         lambda: test_us31_image_metadata_and_queries(harness)),
        ("US-33: thumbnail export",
         lambda: test_us33_thumbnail_export(harness)),
        ("US-32/42/43: geo tagging and place queries",
         lambda: test_us32_us42_us43_geo_queries(harness)),
        ("US-44: trip timeline",
         lambda: test_us44_timeline(harness)),
    ]

    passed = failed = skipped = 0
    for name, test_func in tests:
        print(f"\n► {name}")
        try:
            test_func()
            print(f"  ✓ passed")
            passed += 1
        except FileNotFoundError as e:
            print(f"  ⊘ SKIPPED: {e}")
            skipped += 1
        except AssertionError as e:
            print(f"  ✗ FAILED: {e}")
            failed += 1
        except Exception as e:
            print(f"  ✗ ERROR: {e}")
            failed += 1

    harness.cleanup()

    print("\n" + "=" * 70)
    print(f"Results: {passed} passed, {failed} failed, {skipped} skipped")
    print("=" * 70)

    return failed == 0


if __name__ == "__main__":
    try:
        sys.exit(0 if run_tests() else 1)
    except FileNotFoundError as e:
        print(f"ERROR: {e}")
        print("\nTo run these tests, you need the mfs binary in the "
              "build directory.")
        sys.exit(1)
