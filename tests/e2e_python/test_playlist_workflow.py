#!/usr/bin/env python3
"""
MetaFS E2E Tests - Playlist Workflow (persona P4, the Party DJ)

Exercises the DJ user stories in combination (see user_stories.md):
  US-24  party playlist with extracted MP3 metadata and duration
  US-35  find songs by tag, flag double-imported copies (dup)
  US-36  an ordered playlist (collect/uncollect/collection)
  US-37  playlist duration sanity check (total playing time)
"""

import os
import sys
import json
import struct
import shutil

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness


def make_mp3(path, title, artist, genre, seconds):
    """Craft a small MP3: an ID3v2.3 tag plus MPEG1 Layer III frames.

    The audio payload is sized so the CBR duration estimate
    (bytes * 8 / 128kbps) equals `seconds` — the same fixture shape the
    C++ extractor tests use.
    """
    def syncsafe(n):
        return bytes([n >> 21 & 0x7F, n >> 14 & 0x7F,
                      n >> 7 & 0x7F, n & 0x7F])

    frames = b""
    for frame_id, value in (("TIT2", title), ("TPE1", artist),
                            ("TCON", genre)):
        text = b"\x00" + value.encode("latin-1") + b"\x00"
        frames += (frame_id.encode() + struct.pack(">I", len(text))
                   + b"\x00\x00" + text)
    tag = b"ID3\x03\x00\x00" + syncsafe(len(frames)) + frames

    # MPEG1 Layer III, 128 kbps, 44.1 kHz, stereo
    audio = b"\xFF\xFB\x90\x00" + b"\x00" * (16000 * seconds)
    with open(path, "wb") as f:
        f.write(tag + audio)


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


def item_meta(harness, volume, name):
    """The full metadata of the live item with this name."""
    result = harness.run_cli(
        ["--volume", volume, "find", "name:" + name, "-j"], check=False)
    hits = json.loads(result.stdout)
    for item in hits:
        if item.get("name") == name:
            return item
    return {}


# =============================================================================
# US-24: party playlist songs carry extracted metadata
# =============================================================================

def test_us24_mp3_metadata_and_duration(harness):
    """ID3 title/artist/genre and audio.duration land in the metadata."""
    volume = "djvol"
    assert harness.create_volume(volume)

    song = os.path.join(harness.temp_dir, "nineties.mp3")
    make_mp3(song, "Summer Hit", "The Bands", "Pop", 2)
    harness.put_file(volume, song, "nineties.mp3")
    uid = find_uid(harness, volume, "nineties.mp3")
    assert uid, "song not stored"

    meta = item_meta(harness, volume, "nineties.mp3")
    audio = meta.get("audio", {})
    assert audio.get("title") == "Summer Hit", meta
    assert audio.get("artist") == "The Bands", meta
    assert audio.get("genre") == "Pop", meta

    # duration is extracted (2s) and matches smart-value ranges
    duration = float(audio.get("duration", 0))
    assert abs(duration - 2.0) < 0.1, f"duration: {duration}"
    result = harness.run_cli(
        ["--volume", volume, "find", "audio.duration:1..3"], check=False)
    assert "nineties.mp3" in result.stdout, result.stdout
    result = harness.run_cli(
        ["--volume", volume, "find", "audio.duration:5..8min"], check=False)
    assert "nineties.mp3" not in result.stdout, result.stdout

    # and by genre, without opening an audio player
    result = harness.run_cli(
        ["--volume", volume, "find", "audio.genre:Pop"], check=False)
    assert "nineties.mp3" in result.stdout, result.stdout


# =============================================================================
# US-35: find songs by tag, keep the library clean of duplicates
# =============================================================================

def test_us35_tag_and_duplicate_handling(harness):
    """All party songs are findable by tag; re-importing the same song
    does not duplicate storage (content-addressed dedup)."""
    volume = "dupvol"
    assert harness.create_volume(volume)

    src = os.path.join(harness.temp_dir, "imports")
    os.makedirs(src, exist_ok=True)
    make_mp3(os.path.join(src, "hit.mp3"), "Summer Hit", "The Bands",
             "Pop", 2)
    make_mp3(os.path.join(src, "other.mp3"), "Other Song", "The Bands",
             "Pop", 3)
    harness.put_file(volume, os.path.join(src, "hit.mp3"), "hit.mp3")
    harness.put_file(volume, os.path.join(src, "other.mp3"), "other.mp3")

    hit_uid = find_uid(harness, volume, "hit.mp3")
    harness.run_cli(["--volume", volume, "tag", "+party", hit_uid])

    # the tagged set finds the party songs regardless of folder
    result = harness.run_cli(
        ["--volume", volume, "find", "tag:party"], check=False)
    assert "hit.mp3" in result.stdout, result.stdout
    assert "other.mp3" not in result.stdout, result.stdout

    # re-importing the same song under another name: the uid is
    # decoupled from the content hash, so the copy is its own item and
    # the original keeps its name and tags; `dup` flags the pair as
    # content-identical so the DJ can clean the library up
    harness.run_cli(["--volume", volume, "mkdir", "backup"])
    result = harness.run_cli(
        ["--volume", volume, "find", "name:backup", "-j"], check=False)
    folder_uid = json.loads(result.stdout)[0]["uid"]
    harness.put_file(volume, os.path.join(src, "hit.mp3"),
                     "hit-copy.mp3", folder_uid)

    # both items are live; the original was not renamed or untagged
    assert find_uid(harness, volume, "hit.mp3") == hit_uid, \
        "re-import moved or renamed the original"
    copy_uid = find_uid(harness, volume, "hit-copy.mp3")
    assert copy_uid and copy_uid != hit_uid, \
        "the re-import should be its own item"
    result = harness.run_cli(
        ["--volume", volume, "find", "tag:party"], check=False)
    assert "hit.mp3" in result.stdout, "the original lost its tag"

    # dup flags the content-identical pair
    result = harness.run_cli(["--volume", volume, "dup"], check=False)
    assert result.returncode == 0, result.stderr
    assert "hit.mp3" in result.stdout and "hit-copy.mp3" in \
        result.stdout, f"duplicate pair not flagged: {result.stdout}"

    # the copy can be removed again and the library is clean
    harness.run_cli(["--volume", volume, "rm", copy_uid])
    result = harness.run_cli(["--volume", volume, "dup"], check=False)
    assert result.stdout.strip() == "", \
        f"unexpected duplicates after cleanup: {result.stdout}"


# =============================================================================
# US-36 + US-37: an ordered playlist with a duration sanity check
# =============================================================================

def test_us36_us37_ordered_playlist_with_duration(harness):
    """collect defines the playing order; collection shows it and the
    total playing time."""
    volume = "playlistvol"
    assert harness.create_volume(volume)

    src = os.path.join(harness.temp_dir, "songs")
    os.makedirs(src, exist_ok=True)
    make_mp3(os.path.join(src, "opener.mp3"), "Opener", "The Bands",
             "Pop", 2)
    make_mp3(os.path.join(src, "closer.mp3"), "Closer", "The Bands",
             "Pop", 3)
    harness.put_file(volume, os.path.join(src, "opener.mp3"), "opener.mp3")
    harness.put_file(volume, os.path.join(src, "closer.mp3"), "closer.mp3")

    opener_uid = find_uid(harness, volume, "opener.mp3")
    closer_uid = find_uid(harness, volume, "closer.mp3")
    assert opener_uid and closer_uid

    # the playlist is an item; the playing order is the collect order
    harness.run_cli(["--volume", volume, "mkdir", "setlist"])
    result = harness.run_cli(
        ["--volume", volume, "find", "name:setlist", "-j"], check=False)
    setlist_uid = json.loads(result.stdout)[0]["uid"]

    result = harness.run_cli(
        ["--volume", volume, "collect", setlist_uid, closer_uid,
         opener_uid], check=False)
    assert result.returncode == 0, result.stderr

    # collecting an existing member again keeps its position
    harness.run_cli(
        ["--volume", volume, "collect", setlist_uid, opener_uid,
         closer_uid], check=False)
    listing = harness.run_cli(
        ["--volume", volume, "collection", setlist_uid], check=False)
    lines = [line for line in listing.stdout.splitlines()
             if line.endswith(".mp3")]
    assert lines == ["closer.mp3", "opener.mp3"], \
        f"playing order not preserved: {lines}"

    # the total playing time is reported (2s + 3s = 5s)
    assert "duration 0m 5s" in listing.stdout, listing.stdout

    # removing a song keeps the order of the rest; empty removes the key
    result = harness.run_cli(
        ["--volume", volume, "uncollect", setlist_uid, closer_uid],
        check=False)
    assert result.returncode == 0, result.stderr
    listing = harness.run_cli(
        ["--volume", volume, "collection", setlist_uid], check=False)
    lines = [line for line in listing.stdout.splitlines()
             if line.endswith(".mp3")]
    assert lines == ["opener.mp3"], lines
    assert "duration 0m 2s" in listing.stdout, listing.stdout


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Playlist Workflow (P4)")
    print("=" * 70)

    harness = MetaFSTestHarness()

    tests = [
        ("US-24: MP3 metadata and duration",
         lambda: test_us24_mp3_metadata_and_duration(harness)),
        ("US-35: tag search and duplicate handling",
         lambda: test_us35_tag_and_duplicate_handling(harness)),
        ("US-36/37: ordered playlist with duration",
         lambda: test_us36_us37_ordered_playlist_with_duration(harness)),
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
