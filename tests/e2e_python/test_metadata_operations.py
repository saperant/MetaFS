#!/usr/bin/env python3
"""
MetaFS E2E Tests - Metadata and Query Operations
Tests metadata handling with real-world file types: JPEG images, MP3 songs, PDF books.
Uses CLI query syntax (key:value, key>value, key:start..end for ranges).
"""

import os
import sys
import tempfile
import shutil
import subprocess
import json

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from test_cli_operations import MetaFSTestHarness

mp3_header = b'ID3\x03\x00\x00\x00\x00'


class MetadataTestHarness(MetaFSTestHarness):
    """Extended harness for metadata operations with convenience methods."""
    
    def set_metadata(self, volume, uid, **kwargs):
        """Set metadata on an item using --key=value syntax."""
        args = ["--volume", volume, "meta"]
        for key, value in kwargs.items():
            args.extend([f"--{key}={value}"])
        args.append(uid)
        result = self.run_cli(args, check=False)
        return result

    def add_tag(self, volume, uid, tag):
        """Add a tag to an item."""
        result = self.run_cli([
            "--volume", volume,
            "tag", f"+{tag}", uid
        ], check=False)
        return result

    def query_items(self, volume, query_term, json_output=True):
        """Query items using CLI syntax.
        
        Supported syntax:
        - key:value - exact match
        - key>value - greater than
        - key>=value - greater than or equal
        - key<value - less than
        - key<=value - less than or equal
        - key:start..end - range (inclusive)
        - key:/pattern/ - regex match
        """
        args = ["--volume", volume, "find"]
        if query_term:
            args.append(query_term)
        if json_output:
            args.append("-j")
        result = self.run_cli(args, check=False)
        return result

    def get_item_meta(self, volume, uid, json_output=True):
        """Get metadata for a specific item."""
        args = ["--volume", volume, "meta"]
        if json_output:
            args.append("-j")
        args.append(uid)
        result = self.run_cli(args, check=False)
        return result


# ============================================================================
# JPEG Image Tests
# ============================================================================

def test_jpeg_image_metadata(harness):
    """Test JPEG images with custom metadata and queries."""
    print("\n=== Testing JPEG Image Metadata ===")
    
    volume = "photos"
    harness.create_volume(volume)
    
    # Create and upload a JPEG file
    jpeg_file = os.path.join(harness.temp_dir, "vacation.jpg")
    with open(jpeg_file, "wb") as f:
        f.write(b'\xff\xd8\xff\xe0\x00\x10JFIF\x00\x00\x00\x00\x00\x00\x00\x00')
        f.write(b'Mock JPEG content')
    
    result = harness.put_file(volume, jpeg_file, "vacation.jpg")
    assert result.returncode == 0, f"Failed: {result.stderr}"
    
    # Extract UID from output
    uid = result.stdout.split("uid=")[1].split()[0]
    print(f"  ✓ JPEG uploaded with UID: {uid[:16]}...")
    
    # Verify automatic metadata
    result = harness.get_item_meta(volume, uid)
    assert result.returncode == 0
    meta = json.loads(result.stdout)
    assert meta.get("name") == "vacation.jpg"
    assert meta.get("mime") == "image/jpeg"
    assert meta.get("size") > 0
    print(f"  ✓ Automatic metadata: mime={meta['mime']}, size={meta['size']}B")
    
    # Add custom metadata
    harness.set_metadata(volume, uid,
                         author="John Doe",
                         camera="Canon EOS R5",
                         date="2024-06-15")
    
    result = harness.get_item_meta(volume, uid)
    meta = json.loads(result.stdout)
    assert meta.get("author") == "John Doe"
    assert meta.get("camera") == "Canon EOS R5"
    print("  ✓ Custom metadata added and verified")
    
    # Add tags
    harness.add_tag(volume, uid, "photography")
    harness.add_tag(volume, uid, "vacation")
    print("  ✓ Tags added")
    
    # Query by mime type
    result = harness.query_items(volume, "mime:image/jpeg")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) >= 1
    print(f"  ✓ Query by mime type found {len(items)} JPEG(s)")
    
    # Query by custom metadata
    result = harness.query_items(volume, "author:John Doe")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) >= 1
    print(f"  ✓ Query by author found {len(items)} image(s)")
    
    return True


def test_jpeg_image_queries(harness):
    """Test advanced queries on JPEG images using range syntax."""
    print("\n=== Testing JPEG Image Range Queries ===")
    
    volume = "photo_library"
    harness.create_volume(volume)
    
    # Upload multiple JPEG images with different years
    for i in range(5):
        jpeg_file = os.path.join(harness.temp_dir, f"photo_{i}.jpg")
        with open(jpeg_file, "wb") as f:
            f.write(b'\xff\xd8\xff\xe0\x00\x10JFIF\x00')
            f.write(f"Photo {i} content".encode() * 100)
        
        result = harness.put_file(volume, jpeg_file, f"photo_{i}.jpg")
        assert result.returncode == 0
        uid = result.stdout.split("uid=")[1].split()[0]
        
        # Add metadata with different years
        year = 2020 + i
        harness.set_metadata(volume, uid, year=str(year))
    
    print(f"  ✓ Uploaded 5 JPEG images with years 2020-2024")
    
    # Query by exact year
    result = harness.query_items(volume, "year:2022")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 1
    print(f"  ✓ Found {len(items)} image from year 2022")
    
    # Query by year range (2022 to 2024 inclusive)
    result = harness.query_items(volume, "year:2022..2024")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 3  # 2022, 2023, 2024
    print(f"  ✓ Found {len(items)} images from 2022-2024 using range syntax")
    
    return True


# ============================================================================
# MP3 Audio Tests
# ============================================================================

def test_mp3_audio_metadata(harness):
    """Test MP3 files with metadata and queries."""
    print("\n=== Testing MP3 Audio Metadata ===")
    
    volume = "music"
    harness.create_volume(volume)
    
    # Upload MP3 files with different artists and genres
    for filename, artist, genre in [
        ("song1.mp3", "Artist One", "Rock"),
        ("song2.mp3", "Artist Two", "Jazz"),
        ("song3.mp3", "Artist One", "Rock"),
    ]:
        mp3_file = os.path.join(harness.temp_dir, filename)
        with open(mp3_file, "wb") as f:
            f.write(mp3_header)
            f.write(f"Mock MP3: {filename}".encode() * 50)
        
        result = harness.put_file(volume, mp3_file, filename)
        assert result.returncode == 0
        uid = result.stdout.split("uid=")[1].split()[0]
        
        harness.set_metadata(volume, uid, artist=artist, genre=genre)
    
    print(f"  ✓ Uploaded 3 MP3 files with metadata")
    
    # Query by artist
    result = harness.query_items(volume, "artist:Artist One")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 2
    print(f"  ✓ Found {len(items)} songs by Artist One")
    
    # Query by genre
    result = harness.query_items(volume, "genre:Rock")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 2
    print(f"  ✓ Found {len(items)} Rock songs")
    
    return True


def test_mp3_numeric_queries(harness):
    """Test numeric queries on MP3 duration metadata."""
    print("\n=== Testing MP3 Numeric Queries ===")
    
    volume = "music_numeric"
    harness.create_volume(volume)
    
    # Upload MP3 files with different durations
    for i, duration in enumerate([90, 180, 210, 300]):
        mp3_file = os.path.join(harness.temp_dir, f"track_{i}.mp3")
        with open(mp3_file, "wb") as f:
            f.write(mp3_header)
            f.write(f"Track {i}".encode() * int(duration / 2))
        
        result = harness.put_file(volume, mp3_file, f"track_{i}.mp3")
        assert result.returncode == 0
        uid = result.stdout.split("uid=")[1].split()[0]
        harness.set_metadata(volume, uid, duration=str(duration))
    
    print(f"  ✓ Uploaded 4 MP3 files with durations 90-300")
    
    # Query by exact duration
    result = harness.query_items(volume, "duration:180")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 1
    print(f"  ✓ Found {len(items)} song with duration 180")
    
    # Query by duration range
    result = harness.query_items(volume, "duration:150..250")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 2  # 180 and 210
    print(f"  ✓ Found {len(items)} songs with duration 150-250")
    
    return True


# ============================================================================
# PDF Book Tests
# ============================================================================

def test_pdf_book_metadata(harness):
    """Test PDF books with metadata and queries."""
    print("\n=== Testing PDF Book Metadata ===")
    
    volume = "library"
    harness.create_volume(volume)
    
    for filename, author, category, year in [
        ("book1.pdf", "Author A", "Fiction", "2020"),
        ("book2.pdf", "Author B", "Non-Fiction", "2019"),
        ("book3.pdf", "Author A", "Fiction", "2021"),
    ]:
        pdf_file = os.path.join(harness.temp_dir, filename)
        with open(pdf_file, "wb") as f:
            f.write(b'%PDF-1.4\n')
            f.write(f"Mock PDF: {filename}".encode() * 100)
        
        result = harness.put_file(volume, pdf_file, filename)
        assert result.returncode == 0
        uid = result.stdout.split("uid=")[1].split()[0]
        harness.set_metadata(volume, uid, author=author, category=category, year=year)
    
    print(f"  ✓ Uploaded 3 PDF books with metadata")
    
    # Query by author
    result = harness.query_items(volume, "author:Author A")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 2
    print(f"  ✓ Found {len(items)} books by Author A")
    
    # Query by category
    result = harness.query_items(volume, "category:Fiction")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 2
    print(f"  ✓ Found {len(items)} Fiction books")
    
    # Query by year
    result = harness.query_items(volume, "year:2020")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 1
    print(f"  ✓ Found {len(items)} book from 2020")
    
    return True


# ============================================================================
# Cross-Type Metadata Tests
# ============================================================================

def test_cross_type_metadata(harness):
    """Test metadata operations across different file types."""
    print("\n=== Testing Cross-Type Metadata ===")
    
    volume = "mixed_media"
    harness.create_volume(volume)
    
    # Upload files of different types
    files = [
        ("photo.jpg", b'\xff\xd8\xff\xe0\x00\x10JFIF\x00', "image/jpeg"),
        ("song.mp3", mp3_header, "audio/mpeg"),
        ("book.pdf", b'%PDF-1.4\n', "application/pdf"),
    ]
    
    for filename, header, expected_mime in files:
        filepath = os.path.join(harness.temp_dir, filename)
        with open(filepath, "wb") as f:
            f.write(header)
            f.write(f"Content of {filename}".encode() * 10)
        
        result = harness.put_file(volume, filepath, filename)
        assert result.returncode == 0
    
    print(f"  ✓ Uploaded {len(files)} files of different types")
    
    # Query by MIME type - JPEG
    result = harness.query_items(volume, "mime:image/jpeg")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 1
    print(f"  ✓ Found {len(items)} image file(s)")
    
    # Query by MIME type - MP3
    result = harness.query_items(volume, "mime:audio/mpeg")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 1
    print(f"  ✓ Found {len(items)} audio file(s)")
    
    # Query by MIME type - PDF
    result = harness.query_items(volume, "mime:application/pdf")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 1
    print(f"  ✓ Found {len(items)} PDF file(s)")
    
    # List all items
    result = harness.list_items(volume)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) == 3
    print(f"  ✓ All {len(items)} files listed")
    
    return True


# ============================================================================
# Metadata Management Tests
# ============================================================================

def test_metadata_update(harness):
    """Test updating metadata on existing items."""
    print("\n=== Testing Metadata Update ===")
    
    volume = "metadata_ops"
    harness.create_volume(volume)
    
    # Upload a file
    test_file = os.path.join(harness.temp_dir, "test.txt")
    with open(test_file, "w") as f:
        f.write("Test content for metadata update")
    
    result = harness.put_file(volume, test_file, "test.txt")
    assert result.returncode == 0
    uid = result.stdout.split("uid=")[1].split()[0]
    
    # Add initial metadata
    harness.set_metadata(volume, uid, author="Original Author", status="draft")
    
    # Verify initial metadata
    result = harness.get_item_meta(volume, uid)
    meta = json.loads(result.stdout)
    assert meta.get("author") == "Original Author"
    assert meta.get("status") == "draft"
    print("  ✓ Initial metadata set")
    
    # Update metadata
    harness.set_metadata(volume, uid, author="Updated Author", status="published")
    
    # Verify updated metadata
    result = harness.get_item_meta(volume, uid)
    meta = json.loads(result.stdout)
    assert meta.get("author") == "Updated Author"
    assert meta.get("status") == "published"
    print("  ✓ Metadata updated successfully")
    
    # Query by updated metadata
    result = harness.query_items(volume, "author:Updated Author")
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) >= 1
    print("  ✓ Updated metadata is queryable")
    
    return True


def test_metadata_on_multiple_fields(harness):
    """Test setting and querying multiple metadata fields."""
    print("\n=== Testing Multiple Metadata Fields ===")
    
    volume = "multi_field"
    harness.create_volume(volume)
    
    # Upload a file
    test_file = os.path.join(harness.temp_dir, "data.txt")
    with open(test_file, "w") as f:
        f.write("Data content")
    
    result = harness.put_file(volume, test_file, "data.txt")
    assert result.returncode == 0
    uid = result.stdout.split("uid=")[1].split()[0]
    
    # Set multiple metadata fields
    harness.set_metadata(volume, uid,
                         author="Test Author",
                         category="Dataset",
                         year="2024",
                         license="MIT")
    
    # Verify all fields
    result = harness.get_item_meta(volume, uid)
    meta = json.loads(result.stdout)
    assert meta.get("author") == "Test Author"
    assert meta.get("category") == "Dataset"
    # year may be stored as number or string
    year_value = meta.get("year")
    assert year_value == "2024" or year_value == 2024
    assert meta.get("license") == "MIT"
    print("  ✓ Multiple metadata fields set and verified")
    
    # Query by different fields
    for field, value in [("author", "Test Author"), ("category", "Dataset"), ("year", "2024")]:
        result = harness.query_items(volume, f"{field}:{value}")
        assert result.returncode == 0
        items = json.loads(result.stdout)
        assert len(items) >= 1
    print("  ✓ All fields are independently queryable")
    
    return True


# ============================================================================
# Histogram Tests
# ============================================================================

def test_histogram_operations(harness):
    """Test histograms over metadata keys (hist / find -H, spec: mfind -H)."""
    print("\n=== Testing Histograms ===")

    volume = "histograms"
    harness.create_volume(volume)

    # Upload files with different sizes
    for i, size in enumerate([100, 2000, 8000]):
        filepath = os.path.join(harness.temp_dir, f"hist_{i}.bin")
        with open(filepath, "wb") as f:
            f.write(b"x" * size)
        result = harness.put_file(volume, filepath, f"hist_{i}.bin")
        assert result.returncode == 0

    # `hist size:` (spec key: syntax, auto range): every item lands in a bucket
    result = harness.run_cli(["--volume", volume, "hist", "size:"], check=False)
    assert result.returncode == 0, f"hist failed: {result.stderr}"
    hist = json.loads(result.stdout)
    assert "buckets" in hist, f"no buckets in histogram: {hist}"
    total = sum(b.get("count", 0) for b in hist["buckets"])
    assert total == 3, f"expected 3 bucketed items, got {total}"
    print(f"  ✓ hist size: bucketed all {total} items")

    # find -H key: prints the same histogram
    result = harness.run_cli(
        ["--volume", volume, "find", "-H", "size:"], check=False)
    assert result.returncode == 0, f"find -H failed: {result.stderr}"
    hist2 = json.loads(result.stdout)
    total2 = sum(b.get("count", 0) for b in hist2.get("buckets", []))
    assert total2 == 3, f"expected 3 bucketed items, got {total2}"
    print(f"  ✓ find -H size: bucketed all {total2} items")

    # explicit range still works
    result = harness.run_cli(
        ["--volume", volume, "hist", "size", "0..10KB", "2"], check=False)
    assert result.returncode == 0
    hist3 = json.loads(result.stdout)
    total3 = sum(b.get("count", 0) for b in hist3["buckets"])
    assert total3 == 3, f"expected 3 bucketed items, got {total3}"
    print(f"  ✓ explicit range histogram bucketed all {total3} items")

    return True


# ============================================================================
# Tag Operations Tests
# ============================================================================

def test_tag_operations(harness):
    """Test tag management on items."""
    print("\n=== Testing Tag Operations ===")
    
    volume = "tag_test"
    harness.create_volume(volume)
    
    # Upload a file
    test_file = os.path.join(harness.temp_dir, "tagged.txt")
    with open(test_file, "w") as f:
        f.write("Tag test content")
    
    result = harness.put_file(volume, test_file, "tagged.txt")
    assert result.returncode == 0
    uid = result.stdout.split("uid=")[1].split()[0]
    
    # Add multiple tags
    for tag in ["test", "important", "sample"]:
        harness.add_tag(volume, uid, tag)
    print("  ✓ Multiple tags added")
    
    # Verify tags in metadata
    result = harness.get_item_meta(volume, uid)
    meta = json.loads(result.stdout)
    tags = meta.get("tags", [])
    tag_list = [t for t in tags if isinstance(t, str)] if isinstance(tags, list) else []
    assert len(tag_list) >= 1
    print(f"  ✓ Tags present in metadata: {tag_list}")
    
    return True


def test_tag_removal_and_clear(harness):
    """Regression: `mfs tag -tag` must actually remove the tag.

    The patch omitted the tags key when the result was empty, and
    itemMetaSet merges — so removing the LAST tag (or clearing with
    `=`) silently kept it. Hierarchical tags (with '/') were the
    visible case.
    """
    print("\n=== Testing Tag Removal and Clear ===")

    volume = "tag_remove_test"
    harness.create_volume(volume)

    test_file = os.path.join(harness.temp_dir, "removeme.txt")
    with open(test_file, "w") as f:
        f.write("removal test")
    result = harness.put_file(volume, test_file, "removeme.txt")
    assert result.returncode == 0
    uid = result.stdout.split("uid=")[1].split()[0]

    def tags_of():
        meta = json.loads(harness.get_item_meta(volume, uid).stdout)
        return meta.get("tags", [])

    # hierarchical tag: add, remove -> tags key must be gone entirely
    harness.add_tag(volume, uid, "projekti/X")
    assert "projekti/X" in tags_of()
    harness.run_cli(["--volume", volume, "tag", "-projekti/X", uid])
    assert "projekti/X" not in tags_of(), \
        f"tag not removed: {tags_of()}"
    assert "tags" not in json.loads(
        harness.get_item_meta(volume, uid).stdout), \
        "empty tags key must be removed"
    print("  ✓ hierarchical tag removed")

    # remove one of two leaves the other
    harness.add_tag(volume, uid, "keep")
    harness.add_tag(volume, uid, "drop")
    harness.run_cli(["--volume", volume, "tag", "-drop", uid])
    assert tags_of() == ["keep"], f"expected [keep], got {tags_of()}"
    print("  ✓ one of two removed")

    # `=` clears all tags (spec 3.2.3)
    harness.run_cli(["--volume", volume, "tag", "=", uid])
    assert "tags" not in json.loads(
        harness.get_item_meta(volume, uid).stdout), "clear-all failed"
    print("  ✓ clear-all (=) works")

    # list form: `mfs tag <item>`
    harness.add_tag(volume, uid, "visible")
    result = harness.run_cli(["--volume", volume, "tag", uid])
    assert "visible" in result.stdout, f"list form: {result.stdout!r}"
    print("  ✓ list form works")

    return True


def test_tag_directory(harness):
    """Directories are items with metadata: they can be tagged, and
    the .tags tree lists their contents."""
    print("\n=== Testing Directory Tagging ===")

    volume = "tag_dir_test"
    harness.create_volume(volume)

    # a folder with a file inside
    assert harness.run_cli(
        ["--volume", volume, "mkdir", "docs"]).returncode == 0
    doc = os.path.join(harness.temp_dir, "paper.txt")
    with open(doc, "w") as f:
        f.write("dir tag test")
    result = harness.run_cli(
        ["--volume", volume, "put", doc, "paper.txt", "--parent", "docs"])
    assert result.returncode == 0, f"put into folder failed: {result.stderr}"

    # tag the DIRECTORY by name
    result = harness.run_cli(["--volume", volume, "tag", "+research", "docs"])
    assert result.returncode == 0, f"tag folder failed: {result.stderr}"
    assert "research" in result.stdout, f"tag output: {result.stdout!r}"
    print("  ✓ directory tagged by name")

    # folder metadata by name works too
    result = harness.run_cli(
        ["--volume", volume, "meta", "--description=thesis", "docs"])
    assert result.returncode == 0, f"meta on folder failed: {result.stderr}"
    print("  ✓ folder metadata set")

    # the .tags tree lists the folder, and the folder's CONTENTS are
    # listable through the tag view
    result = harness.run_cli(["--volume", volume, "ls", ".tags/research"])
    assert "docs" in result.stdout, f".tags listing: {result.stdout!r}"
    result = harness.run_cli(
        ["--volume", volume, "ls", ".tags/research/docs"])
    assert "paper.txt" in result.stdout, \
        f"tagged folder contents: {result.stdout!r}"
    print("  ✓ .tags shows the folder and its contents")

    # find by tag returns the folder; untag works on folders too
    result = harness.run_cli(["--volume", volume, "find", "tags:research"])
    assert "docs" in result.stdout, f"find by tag: {result.stdout!r}"
    result = harness.run_cli(["--volume", volume, "tag", "-research", "docs"])
    assert result.returncode == 0 and "research" not in result.stdout, \
        f"untag folder: {result.stdout!r}"
    print("  ✓ find-by-tag and untag work on folders")

    return True


# ============================================================================
# Parent Folder Operations Tests
# ============================================================================

def test_parent_folder_with_put(harness):
    """Test --parent flag with put command for organizing files into folders."""
    print("\n=== Testing --parent Flag with put ===")
    
    volume = "parent_test"
    harness.create_volume(volume)
    
    # Create a folder
    result = harness.run_cli(["--volume", volume, "mkdir", "photos"], check=False)
    assert result.returncode == 0
    print("  ✓ Folder 'photos' created")
    
    # Get folder UID
    result = harness.list_items(volume)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    folder_uid = None
    for item in items:
        if item.get("name") == "photos":
            folder_uid = item.get("uid")
            break
    assert folder_uid is not None
    print(f"  ✓ Folder UID: {folder_uid[:16]}...")
    
    # Upload file to folder using --parent flag
    test_file = os.path.join(harness.temp_dir, "photo1.jpg")
    with open(test_file, "wb") as f:
        f.write(b'\xff\xd8\xff\xe0\x00\x10JFIF\x00')
        f.write(b'Test photo content')
    
    result = harness.run_cli([
        "--volume", volume,
        "put", test_file, "photo1.jpg",
        "--parent", folder_uid
    ], check=False)
    assert result.returncode == 0, f"Put with --parent failed: {result.stderr}"
    print("  ✓ File uploaded to folder using --parent flag")
    
    # List items in folder to verify
    result = harness.list_items(volume, parent_uid=folder_uid)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) >= 1
    found = any(item.get("name") == "photo1.jpg" for item in items)
    assert found, "File not found in folder"
    print(f"  ✓ File found in folder")
    
    return True


def test_parent_folder_with_mkdir(harness):
    """Test --parent flag with mkdir command for nested folders."""
    print("\n=== Testing --parent Flag with mkdir ===")
    
    volume = "nested_test"
    harness.create_volume(volume)
    
    # Create root folder
    result = harness.run_cli(["--volume", volume, "mkdir", "2024"], check=False)
    assert result.returncode == 0
    
    # Get root folder UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    root_uid = None
    for item in items:
        if item.get("name") == "2024":
            root_uid = item.get("uid")
            break
    assert root_uid is not None
    
    # Create nested folder using --parent
    result = harness.run_cli([
        "--volume", volume,
        "mkdir", "Q1",
        "--parent", root_uid
    ], check=False)
    assert result.returncode == 0, f"Mkdir with --parent failed: {result.stderr}"
    print("  ✓ Nested folder created using --parent flag")
    
    # Verify nested folder exists
    result = harness.list_items(volume, parent_uid=root_uid)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) >= 1
    found = any(item.get("name") == "Q1" for item in items)
    assert found, "Nested folder not found"
    print(f"  ✓ Nested folder found in parent")
    
    return True


def test_parent_flag_positional_fallback(harness):
    """Test that positional parent argument still works (backward compatibility)."""
    print("\n=== Testing Positional Parent Argument ===")
    
    volume = "compat_test"
    harness.create_volume(volume)
    
    # Create folder
    result = harness.run_cli(["--volume", volume, "mkdir", "documents"], check=False)
    assert result.returncode == 0
    
    # Get folder UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    folder_uid = None
    for item in items:
        if item.get("name") == "documents":
            folder_uid = item.get("uid")
            break
    assert folder_uid is not None
    
    # Upload file using positional parent argument (3rd positional arg)
    test_file = os.path.join(harness.temp_dir, "doc.txt")
    with open(test_file, "w") as f:
        f.write("Document content")
    
    result = harness.run_cli([
        "--volume", volume,
        "put", test_file, "doc.txt", folder_uid  # positional parent
    ], check=False)
    assert result.returncode == 0
    print("  ✓ Positional parent argument works (backward compatible)")
    
    # Verify file is in folder
    result = harness.list_items(volume, parent_uid=folder_uid)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    found = any(item.get("name") == "doc.txt" for item in items)
    assert found
    print("  ✓ File correctly placed in folder")
    
    return True


def test_smart_directories(harness):
    """Smart directories (.smartdirs.json): files appear under a
    virtual path in one directory per metadata key — Music/<artist>/
    <album>/<name> and Photos/<year>/<month>/<name>."""
    print("\n=== Testing Smart Directories ===")

    volume = "smart_dirs_test"
    harness.create_volume(volume)

    def put_with_meta(name, meta_pairs):
        path = os.path.join(harness.temp_dir, name)
        with open(path, "w") as f:
            f.write("content of " + name)
        result = harness.put_file(volume, path, name)
        assert result.returncode == 0
        uid = result.stdout.split("uid=")[1].split()[0]
        args = ["--volume", volume, "meta"]
        for key, value in meta_pairs:
            args.append(f"--{key}={value}")
        args.append(uid)
        r = harness.run_cli(args)
        assert r.returncode == 0, r.stderr

    put_with_meta("song.mp3", [("audio.artist", "The Band"),
                               ("audio.album", "First Album")])
    put_with_meta("photo.jpg", [("image.mtime", "1718454600")])

    cfg = os.path.join(harness.temp_dir, "sd.json")
    with open(cfg, "w") as f:
        json.dump({"Music": "audio.artist/audio.album",
                   "Photos": "image.mtime:%Y/image.mtime:%m"}, f)
    r = harness.run_cli(["--volume", volume, "put", cfg, ".smartdirs.json"])
    assert r.returncode == 0, r.stderr

    # the virtual roots appear at the volume root
    root = harness.run_cli(["--volume", volume, "ls"]).stdout.split()  # noqa: E501
    assert "Music" in root, f"Music missing from root: {root}"
    assert "Photos" in root, f"Photos missing from root: {root}"

    # levels walk the metadata values
    artists = harness.run_cli(["--volume", volume, "ls", "Music/"]).stdout.splitlines()
    assert artists == ["The Band"], f"artists wrong: {artists}"
    albums = harness.run_cli(["--volume", volume, "ls", "Music/The Band/"]).stdout.splitlines()
    assert albums == ["First Album"], f"albums wrong: {albums}"
    songs = harness.run_cli(
        ["--volume", volume, "ls", "Music/The Band/First Album/"]).stdout.splitlines()
    assert songs == ["song.mp3"], f"songs wrong: {songs}"

    # strftime-formatted numeric levels
    years = harness.run_cli(["--volume", volume, "ls", "Photos/"]).stdout.splitlines()
    assert years == ["2024"], f"years wrong: {years}"
    months = harness.run_cli(["--volume", volume, "ls", "Photos/2024/"]).stdout.splitlines()
    assert months == ["06"], f"months wrong: {months}"
    photos = harness.run_cli(["--volume", volume, "ls", "Photos/2024/06/"]).stdout.splitlines()
    assert photos == ["photo.jpg"], f"photos wrong: {photos}"

    # files resolve and fetch through the virtual tree
    out = os.path.join(harness.temp_dir, "fetched.mp3")
    r = harness.run_cli(["--volume", volume, "get",
                         "Music/The Band/First Album/song.mp3", out])
    assert r.returncode == 0, r.stderr
    with open(out) as f:
        assert f.read() == "content of song.mp3"

    # smart trees are read-only
    r = harness.run_cli(["--volume", volume, "mkdir", "Music/Nope"],
                        check=False)
    assert r.returncode != 0, "mkdir under a smart directory must fail"

    print("  ✓ virtual roots at the volume root")
    print("  ✓ Music/<artist>/<album>/<name> levels")
    print("  ✓ Photos/<year>/<month>/<name> levels (strftime)")
    print("  ✓ get through a smart path")
    print("  ✓ smart trees read-only")
    print("✓ Smart Directories PASSED")

    return True


def test_meta_keys_listing(harness):
    """`mfs meta --keys[=prefix]` lists the item's key paths so the
    user can see what --key= accepts (key completion)."""
    print("\n=== Testing meta --keys Listing ===")

    volume = "meta_keys_test"
    harness.create_volume(volume)

    test_file = os.path.join(harness.temp_dir, "keys.txt")
    with open(test_file, "w") as f:
        f.write("key listing")
    result = harness.put_file(volume, test_file, "keys.txt")
    assert result.returncode == 0
    uid = result.stdout.split("uid=")[1].split()[0]

    # a nested object key
    harness.run_cli(["--volume", volume, "meta",
                     "--location.city=Vienna", "--location.country=Austria",
                     uid])

    out = harness.run_cli(["--volume", volume, "meta", "--keys", uid]).stdout
    keys = out.split()
    assert "name" in keys, f"system key missing: {keys}"
    assert "location.city" in keys and "location.country" in keys, \
        f"nested keys missing: {keys}"
    assert keys == sorted(keys), f"keys not sorted: {keys}"

    # prefix filter
    filtered = harness.run_cli(
        ["--volume", volume, "meta", "--keys=location", uid]).stdout.split()
    assert filtered == ["location.city", "location.country"], \
        f"prefix filter wrong: {filtered}"

    print("✓ meta --keys Listing PASSED")

    return True


# ============================================================================
# Test Runner
# ============================================================================

def run_tests():
    """Run all metadata e2e tests."""
    tests = [
        # JPEG Tests
        ("JPEG Image Metadata", test_jpeg_image_metadata),
        ("JPEG Image Range Queries", test_jpeg_image_queries),
        
        # MP3 Tests
        ("MP3 Audio Metadata", test_mp3_audio_metadata),
        ("MP3 Numeric Queries", test_mp3_numeric_queries),
        
        # PDF Tests
        ("PDF Book Metadata", test_pdf_book_metadata),
        
        # Cross-Type Tests
        ("Cross-Type Metadata", test_cross_type_metadata),
        
        # Metadata Management
        ("Metadata Update", test_metadata_update),
        ("Multiple Metadata Fields", test_metadata_on_multiple_fields),

        # Histogram Tests
        ("Histograms", test_histogram_operations),
        
        # Tag Tests
        ("Tag Operations", test_tag_operations),
        ("Tag Removal and Clear", test_tag_removal_and_clear),
        ("Directory Tagging", test_tag_directory),
        ("Smart Directories", test_smart_directories),
        ("meta --keys Listing", test_meta_keys_listing),
        
        # Parent Folder Tests
        ("Parent Flag with put", test_parent_folder_with_put),
        ("Parent Flag with mkdir", test_parent_folder_with_mkdir),
        ("Positional Parent Fallback", test_parent_flag_positional_fallback),
    ]
    
    print("=" * 70)
    print("MetaFS Metadata and Query E2E Tests")
    print("=" * 70)
    
    harness = MetadataTestHarness()
    passed = 0
    failed = 0
    
    try:
        for name, test_func in tests:
            try:
                if test_func(harness):
                    passed += 1
                    print(f"\n✓ {name} PASSED")
                else:
                    failed += 1
                    print(f"\n✗ {name} FAILED")
            except Exception as e:
                failed += 1
                print(f"\n✗ {name} FAILED with exception: {e}")
                import traceback
                traceback.print_exc()
    finally:
        harness.cleanup()
    
    print("\n" + "=" * 70)
    print(f"Results: {passed} passed, {failed} failed")
    print("=" * 70)
    
    return failed == 0


if __name__ == "__main__":
    success = run_tests()
    sys.exit(0 if success else 1)
