#!/usr/bin/env python3
"""
MetaFS E2E Tests - CLI Operations
Tests user stories US-1 through US-4, US-11 through US-14, US-17, US-18
"""

import os
import sys
import tempfile
import shutil
import subprocess
import json
import time
import hashlib

# Add parent directory to path for imports
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def get_mfs_cli():
    """Get the path to the mfs CLI binary."""
    # Look in build directory
    build_dir = os.path.join(os.path.dirname(__file__), "..", "..", "build")
    cli_paths = [
        os.path.join(build_dir, "mfs"),
        os.path.join(build_dir, "src", "mfs"),
        os.path.join(build_dir, "src", "adapters", "cli", "mfs"),
        "/usr/local/bin/mfs",
        "/usr/bin/mfs",
    ]
    
    for path in cli_paths:
        if os.path.exists(path) and os.access(path, os.X_OK):
            return path
    
    raise FileNotFoundError(
        "mfs CLI binary not found. Please build the project first. "
        f"Searched: {cli_paths}"
    )


class MetaFSTestHarness:
    """Test harness for MetaFS CLI operations."""
    
    def __init__(self):
        self.mfs_cli = get_mfs_cli()
        self.temp_dir = tempfile.mkdtemp(prefix="metafs_e2e_")
        self.root_dir = os.path.join(self.temp_dir, "metafs_root")
        self.db_path = os.path.join(self.root_dir, "test.db")
        os.makedirs(self.root_dir, exist_ok=True)
        
        # Environment variables for the CLI
        self.env = os.environ.copy()
        self.env["METAFS_ROOT"] = self.root_dir
        self.env["METAFS_DB"] = self.db_path
        # Fix library path to avoid VSCode extension conflicts
        self.env["LD_LIBRARY_PATH"] = "/usr/lib64"
    
    def cleanup(self):
        """Clean up temporary directory."""
        if os.path.exists(self.temp_dir):
            shutil.rmtree(self.temp_dir, ignore_errors=True)
    
    def run_cli(self, args, check=True, capture_output=True, input_data=None):
        """Run the mfs CLI with given arguments."""
        cmd = [self.mfs_cli] + args
        
        try:
            result = subprocess.run(
                cmd,
                env=self.env,
                capture_output=capture_output,
                text=True,
                input=input_data,
                timeout=30,
                check=check
            )
            return result
        except subprocess.TimeoutExpired:
            raise TimeoutError(f"CLI command timed out: {' '.join(cmd)}")
    
    def create_volume(self, name):
        """Create a volume."""
        result = self.run_cli(["volume", "create", name])
        return result.returncode == 0
    
    def drop_volume(self, name):
        """Drop a volume."""
        result = self.run_cli(["volume", "drop", "--yes", name], check=False)
        return result.returncode == 0
    
    def put_file(self, volume, src_path, dest_name, parent_uid="0"):
        """Put a file into a volume."""
        args = ["--volume", volume, "put", src_path, dest_name]
        if parent_uid != "0":
            args.append(parent_uid)
        result = self.run_cli(args, check=False)
        return result
    
    def get_file(self, volume, uid, dst_path):
        """Get a file from a volume."""
        result = self.run_cli(
            ["--volume", volume, "get", uid, dst_path],
            check=False
        )
        return result
    
    def list_items(self, volume, parent_uid="0", json_output=True):
        """List items in a volume."""
        args = ["--volume", volume, "ls"]
        if json_output:
            args.append("-j")
        if parent_uid != "0":
            args.append(parent_uid)
        result = self.run_cli(args, check=False)
        return result
    
    def find_items(self, volume, query, json_output=True):
        """Find items by query."""
        args = ["--volume", volume, "find"]
        if query:
            args.append(query)
        if json_output:
            args.append("-j")
        result = self.run_cli(args, check=False)
        return result
    
    def delete_item(self, volume, uid):
        """Delete an item (move to trash)."""
        result = self.run_cli(
            ["--volume", volume, "rm", uid],
            check=False
        )
        return result
    
    def purge_item(self, volume, uid):
        """Permanently delete an item."""
        result = self.run_cli(
            ["--volume", volume, "purge", uid],
            check=False
        )
        return result
    
    def trash_list(self, volume):
        """List items in trash."""
        result = self.run_cli(
            ["--volume", volume, "trash", "-j"],
            check=False
        )
        return result
    
    def undelete_item(self, volume, uid):
        """Undelete an item from trash."""
        result = self.run_cli(
            ["--volume", volume, "undelete", uid],
            check=False
        )
        return result
    
    def set_metadata(self, volume, uid, **kwargs):
        """Set metadata on an item."""
        args = ["--volume", volume, "meta"]
        for key, value in kwargs.items():
            args.append(f"--{key}={value}")
        args.append(uid)
        result = self.run_cli(args, check=False)
        return result
    
    def get_metadata(self, volume, uid):
        """Get metadata for an item."""
        result = self.run_cli(
            ["--volume", volume, "meta", uid, "-j"],
            check=False
        )
        return result
    
    def mkdir(self, volume, name, parent_uid="0"):
        """Create a directory."""
        args = ["--volume", volume, "mkdir", name]
        if parent_uid != "0":
            args.append(parent_uid)
        result = self.run_cli(args, check=False)
        return result
    
    def volume_info(self, volume):
        """Get volume information."""
        result = self.run_cli(
            ["volume", "info", volume, "-j"],
            check=False
        )
        return result
    
    def fsck(self, volume):
        """Run fsck on a volume."""
        result = self.run_cli(
            ["--volume", volume, "fsck", "-j"],
            check=False
        )
        return result


# =============================================================================
# Test Cases
# =============================================================================


def test_us1_add_file_via_cli(harness):
    """US-1: Add a file via CLI"""
    print("\n=== US-1: Add a file via CLI ===")
    
    # Setup
    volume = "test_us1"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create a test file
    test_file = os.path.join(harness.temp_dir, "test.txt")
    with open(test_file, "w") as f:
        f.write("Hello, MetaFS!")
    
    # Put the file
    result = harness.put_file(volume, test_file, "test.txt")
    assert result.returncode == 0, f"Failed to put file: {result.stderr}"
    
    # List items
    result = harness.list_items(volume)
    assert result.returncode == 0, f"Failed to list items: {result.stderr}"
    
    items = json.loads(result.stdout)
    assert len(items) == 1, f"Expected 1 item, got {len(items)}"
    assert items[0]["name"] == "test.txt", f"Expected name 'test.txt', got {items[0]['name']}"
    
    # Verify metadata
    uid = items[0]["uid"]
    result = harness.get_metadata(volume, uid)
    assert result.returncode == 0, f"Failed to get metadata: {result.stderr}"
    
    meta = json.loads(result.stdout)
    assert meta["name"] == "test.txt"
    assert meta["size"] == 14  # "Hello, MetaFS!" is 14 bytes
    
    print("✓ US-1 PASSED")


def test_us2_modify_file_via_cli(harness):
    """US-2: Modify a file via CLI"""
    print("\n=== US-2: Modify a file via CLI ===")
    
    # Setup
    volume = "test_us2"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create initial file
    test_file1 = os.path.join(harness.temp_dir, "test1.txt")
    with open(test_file1, "w") as f:
        f.write("Original content")
    
    result = harness.put_file(volume, test_file1, "doc.txt")
    assert result.returncode == 0, f"Failed to put initial file: {result.stderr}"
    
    # Get UID of original
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    original_uid = items[0]["uid"]
    
    # Modify file (put with same name)
    test_file2 = os.path.join(harness.temp_dir, "test2.txt")
    with open(test_file2, "w") as f:
        f.write("Updated content")
    
    result = harness.put_file(volume, test_file2, "doc.txt")
    assert result.returncode == 0, f"Failed to put updated file: {result.stderr}"
    
    # List items - should have only 1 (the new one)
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    assert len(items) == 1, f"Expected 1 item after replace, got {len(items)}"
    new_uid = items[0]["uid"]
    
    # UIDs should be different
    assert original_uid != new_uid, "Original and new UID should be different"
    
    # Original should be in trash
    result = harness.trash_list(volume)
    trash = json.loads(result.stdout)
    assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
    assert trash[0]["uid"] == original_uid, "Original file should be in trash"
    
    # Verify new content
    result = harness.get_file(volume, new_uid, 
                           os.path.join(harness.temp_dir, "retrieved.txt"))
    assert result.returncode == 0, f"Failed to get new file: {result.stderr}"
    
    with open(os.path.join(harness.temp_dir, "retrieved.txt"), "r") as f:
        content = f.read()
    assert content == "Updated content", f"Expected 'Updated content', got '{content}'"
    
    print("✓ US-2 PASSED")


def test_us3_delete_file_via_cli(harness):
    """US-3: Delete a file via CLI"""
    print("\n=== US-3: Delete a file via CLI ===")
    
    # Setup
    volume = "test_us3"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create a file
    test_file = os.path.join(harness.temp_dir, "test.txt")
    with open(test_file, "w") as f:
        f.write("To be deleted")
    
    result = harness.put_file(volume, test_file, "to_delete.txt")
    assert result.returncode == 0, f"Failed to put file: {result.stderr}"
    
    # Get UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    uid = items[0]["uid"]
    
    # Delete file
    result = harness.delete_item(volume, uid)
    assert result.returncode == 0, f"Failed to delete file: {result.stderr}"
    
    # File should not be in listing
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    assert len(items) == 0, f"Expected 0 items after delete, got {len(items)}"
    
    # File should be in trash
    result = harness.trash_list(volume)
    trash = json.loads(result.stdout)
    assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
    assert trash[0]["uid"] == uid, "Deleted file should be in trash"
    
    # Undelete file
    result = harness.undelete_item(volume, uid)
    assert result.returncode == 0, f"Failed to undelete file: {result.stderr}"
    
    # File should be back in listing
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    assert len(items) == 1, f"Expected 1 item after undelete, got {len(items)}"
    
    print("✓ US-3 PASSED")


def test_us4_permanently_delete_file(harness):
    """US-4: Permanently delete a file"""
    print("\n=== US-4: Permanently delete a file ===")
    
    # Setup
    volume = "test_us4"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create a file
    test_file = os.path.join(harness.temp_dir, "test.txt")
    with open(test_file, "w") as f:
        f.write("To be purged")
    
    result = harness.put_file(volume, test_file, "to_purge.txt")
    assert result.returncode == 0, f"Failed to put file: {result.stderr}"
    
    # Get UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    uid = items[0]["uid"]
    
    # Delete file (to trash)
    result = harness.delete_item(volume, uid)
    assert result.returncode == 0, f"Failed to delete file: {result.stderr}"
    
    # Verify in trash
    result = harness.trash_list(volume)
    trash = json.loads(result.stdout)
    assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
    
    # Purge file
    result = harness.purge_item(volume, uid)
    assert result.returncode == 0, f"Failed to purge file: {result.stderr}"
    
    # File should not be in trash
    result = harness.trash_list(volume)
    trash = json.loads(result.stdout)
    assert len(trash) == 0, f"Expected 0 items in trash after purge, got {len(trash)}"
    
    print("✓ US-4 PASSED")


def test_us8_create_nested_folders(harness):
    """US-8: Create nested folders"""
    print("\n=== US-8: Create nested folders ===")
    
    # Setup
    volume = "test_us8"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create first folder
    result = harness.mkdir(volume, "level1")
    assert result.returncode == 0, f"Failed to create level1: {result.stderr}"
    
    # Get UID of level1
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    level1_uid = items[0]["uid"]
    
    # Create level2 in level1 using parent UID
    result = harness.mkdir(volume, "level2", parent_uid=level1_uid)
    assert result.returncode == 0, f"Failed to create level2: {result.stderr}"
    
    # Get UID of level2 by listing level1's contents
    result = harness.list_items(volume, parent_uid=level1_uid)
    items = json.loads(result.stdout)
    # Filter to get level2's UID
    level2_uid = None
    for item in items:
        if item["name"] == "level2":
            level2_uid = item["uid"]
            break
    assert level2_uid is not None, "level2 folder not found"
    
    # Create level3 in level2
    result = harness.mkdir(volume, "level3", parent_uid=level2_uid)
    assert result.returncode == 0, f"Failed to create level3: {result.stderr}"
    
    # Verify hierarchy
    # level1 should be in root
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    names = [item["name"] for item in items]
    assert "level1" in names, "level1 should be in root"
    
    # level2 should be in level1
    result = harness.list_items(volume, parent_uid=level1_uid)
    assert result.returncode == 0, f"Failed to list level1: {result.stderr}"
    items = json.loads(result.stdout)
    names = [item["name"] for item in items]
    assert "level2" in names, "level2 should be in level1"
    
    # level3 should be in level2
    result = harness.list_items(volume, parent_uid=level2_uid)
    assert result.returncode == 0, f"Failed to list level2: {result.stderr}"
    items = json.loads(result.stdout)
    names = [item["name"] for item in items]
    assert "level3" in names, "level3 should be in level2"
    
    print("✓ US-8 PASSED")


def test_us11_set_custom_metadata(harness):
    """US-11: Set custom metadata"""
    print("\n=== US-11: Set custom metadata ===")
    
    # Setup
    volume = "test_us11"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create a file
    test_file = os.path.join(harness.temp_dir, "test.txt")
    with open(test_file, "w") as f:
        f.write("Metadata test")
    
    result = harness.put_file(volume, test_file, "meta_test.txt")
    assert result.returncode == 0, f"Failed to put file: {result.stderr}"
    
    # Get UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    uid = items[0]["uid"]
    
    # Set metadata
    result = harness.set_metadata(volume, uid, author="JohnDoe", rating="5", 
                                   description="Test file")
    assert result.returncode == 0, f"Failed to set metadata: {result.stderr}"
    
    # Verify metadata
    result = harness.get_metadata(volume, uid)
    assert result.returncode == 0, f"Failed to get metadata: {result.stderr}"
    
    meta = json.loads(result.stdout)
    assert meta.get("author") == "JohnDoe", f"Expected author 'JohnDoe', got {meta.get('author')}"
    # rating is stored as a number, not string
    assert meta.get("rating") == 5, f"Expected rating 5, got {meta.get('rating')}"
    assert meta.get("description") == "Test file", f"Expected description 'Test file', got {meta.get('description')}"
    
    print("✓ US-11 PASSED")


def test_us13_duplicate_filenames(harness):
    """US-13: Handle duplicate filenames"""
    print("\n=== US-13: Handle duplicate filenames ===")
    
    # Setup
    volume = "test_us13"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create first file
    test_file1 = os.path.join(harness.temp_dir, "file1.txt")
    with open(test_file1, "w") as f:
        f.write("Content 1")
    
    result = harness.put_file(volume, test_file1, "duplicate.txt")
    assert result.returncode == 0, f"Failed to put first file: {result.stderr}"
    
    # Get UID of first file
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    uid1 = items[0]["uid"]
    
    # Create second file with same name
    test_file2 = os.path.join(harness.temp_dir, "file2.txt")
    with open(test_file2, "w") as f:
        f.write("Content 2")
    
    result = harness.put_file(volume, test_file2, "duplicate.txt")
    assert result.returncode == 0, f"Failed to put second file: {result.stderr}"
    
    # Should only have 1 file with that name
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    assert len(items) == 1, f"Expected 1 file after duplicate, got {len(items)}"
    uid2 = items[0]["uid"]
    
    # UIDs should be different
    assert uid1 != uid2, "First and second file should have different UIDs"
    
    # First file should be in trash
    result = harness.trash_list(volume)
    trash = json.loads(result.stdout)
    assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
    assert trash[0]["uid"] == uid1, "First file should be in trash"
    
    # Verify second file content
    result = harness.get_file(volume, uid2,
                           os.path.join(harness.temp_dir, "retrieved.txt"))
    assert result.returncode == 0, f"Failed to get second file: {result.stderr}"
    
    with open(os.path.join(harness.temp_dir, "retrieved.txt"), "r") as f:
        content = f.read()
    assert content == "Content 2", f"Expected 'Content 2', got '{content}'"
    
    print("✓ US-13 PASSED")


def test_us14_special_characters_in_filename(harness):
    """US-14: Handle special characters in filenames"""
    print("\n=== US-14: Handle special characters in filenames ===")
    
    # Setup
    volume = "test_us14"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create file with special characters
    test_file = os.path.join(harness.temp_dir, "special.txt")
    with open(test_file, "w") as f:
        f.write("Special chars test")
    
    special_name = "file with spaces.txt"
    result = harness.put_file(volume, test_file, special_name)
    assert result.returncode == 0, f"Failed to put file with spaces: {result.stderr}"
    
    # List and verify
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    assert len(items) == 1, f"Expected 1 item, got {len(items)}"
    assert items[0]["name"] == special_name, f"Expected name '{special_name}', got {items[0]['name']}"
    
    uid = items[0]["uid"]
    
    # Get file back
    result = harness.get_file(volume, uid,
                           os.path.join(harness.temp_dir, "retrieved_spaces.txt"))
    assert result.returncode == 0, f"Failed to get file: {result.stderr}"
    
    with open(os.path.join(harness.temp_dir, "retrieved_spaces.txt"), "r") as f:
        content = f.read()
    assert content == "Special chars test", f"Expected 'Special chars test', got '{content}'"
    
    print("✓ US-14 PASSED")


def test_us15_large_file(harness):
    """US-15: Handle large files"""
    print("\n=== US-15: Handle large files ===")
    
    # Setup
    volume = "test_us15"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create a large file (1MB)
    test_file = os.path.join(harness.temp_dir, "large.txt")
    large_content = "x" * (1024 * 1024)  # 1MB
    with open(test_file, "w") as f:
        f.write(large_content)
    
    result = harness.put_file(volume, test_file, "large.txt")
    assert result.returncode == 0, f"Failed to put large file: {result.stderr}"
    
    # Get UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    uid = items[0]["uid"]
    
    # Verify metadata shows correct size
    result = harness.get_metadata(volume, uid)
    assert result.returncode == 0, f"Failed to get metadata: {result.stderr}"
    
    meta = json.loads(result.stdout)
    assert meta["size"] == 1024 * 1024, f"Expected size {1024*1024}, got {meta['size']}"
    
    # Get file back and verify
    retrieved_path = os.path.join(harness.temp_dir, "retrieved_large.txt")
    result = harness.get_file(volume, uid, retrieved_path)
    assert result.returncode == 0, f"Failed to get large file: {result.stderr}"
    
    # Verify size
    file_size = os.path.getsize(retrieved_path)
    assert file_size == 1024 * 1024, f"Expected file size {1024*1024}, got {file_size}"
    
    print("✓ US-15 PASSED")


def test_us17_fsck(harness):
    """US-17: Run fsck"""
    print("\n=== US-17: Run fsck ===")
    
    # Setup
    volume = "test_us17"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create some files
    for i in range(3):
        test_file = os.path.join(harness.temp_dir, f"test{i}.txt")
        with open(test_file, "w") as f:
            f.write(f"Content {i}")
        
        result = harness.put_file(volume, test_file, f"file{i}.txt")
        assert result.returncode == 0, f"Failed to put file {i}: {result.stderr}"
    
    # Run fsck
    result = harness.fsck(volume)
    assert result.returncode == 0, f"Failed to run fsck: {result.stderr}"
    
    fsck_result = json.loads(result.stdout)
    assert fsck_result.get("error_count") == 0, f"Expected 0 errors, got {fsck_result.get('error_count')}"
    assert fsck_result.get("item_count") == 3, f"Expected 3 items, got {fsck_result.get('item_count')}"
    
    print("✓ US-17 PASSED")


def test_us18_volume_info(harness):
    """US-18: View volume information"""
    print("\n=== US-18: View volume information ===")
    
    # Setup
    volume = "test_us18"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create files
    for i in range(5):
        test_file = os.path.join(harness.temp_dir, f"test{i}.txt")
        with open(test_file, "w") as f:
            f.write(f"Content {i}")
        
        result = harness.put_file(volume, test_file, f"file{i}.txt")
        assert result.returncode == 0, f"Failed to put file {i}: {result.stderr}"
    
    # Get volume info
    result = harness.volume_info(volume)
    assert result.returncode == 0, f"Failed to get volume info: {result.stderr}"
    
    info = json.loads(result.stdout)
    assert info.get("name") == volume, f"Expected volume name '{volume}', got {info.get('name')}"
    
    # Check that items count is present (might be called "items" or "item_count")
    items_count = info.get("items") or info.get("item_count")
    assert items_count is not None, f"Volume info should have items count: {info}"
    assert items_count >= 5, f"Expected at least 5 items, got {items_count}"
    
    print("✓ US-18 PASSED")


# =============================================================================
# Bug Detection Tests
# =============================================================================


def test_bug_duplicate_in_same_folder(harness):
    """BUG: Duplicate filenames in same folder should move old to trash"""
    print("\n=== BUG: Duplicate filenames in same folder ===")
    
    volume = "test_bug_duplicate"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create folder
    result = harness.mkdir(volume, "testdir")
    assert result.returncode == 0, f"Failed to create folder: {result.stderr}"
    
    # Get folder UID
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    folder_uid = items[0]["uid"]
    
    # Create first file in folder
    test_file1 = os.path.join(harness.temp_dir, "file1.txt")
    with open(test_file1, "w") as f:
        f.write("Content 1")
    
    # Note: CLI put doesn't support --parent yet, so we use the API via a workaround
    # For now, test at root level
    result = harness.put_file(volume, test_file1, "duplicate.txt")
    assert result.returncode == 0, f"Failed to put first file: {result.stderr}"
    
    # Get UID of first file
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    # Filter out the folder
    file_items = [item for item in items if item.get("type") != "folder"]
    uid1 = file_items[0]["uid"]
    
    # Create second file with same name
    test_file2 = os.path.join(harness.temp_dir, "file2.txt")
    with open(test_file2, "w") as f:
        f.write("Content 2")
    
    result = harness.put_file(volume, test_file2, "duplicate.txt")
    assert result.returncode == 0, f"Failed to put second file: {result.stderr}"
    
    # Should only have 1 file with that name
    result = harness.list_items(volume)
    items = json.loads(result.stdout)
    file_items = [item for item in items if item.get("type") != "folder"]
    assert len(file_items) == 1, f"Expected 1 file after duplicate, got {len(file_items)}"
    uid2 = file_items[0]["uid"]
    
    # UIDs should be different
    assert uid1 != uid2, "First and second file should have different UIDs"
    
    # First file should be in trash
    result = harness.trash_list(volume)
    trash = json.loads(result.stdout)
    assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
    assert trash[0]["uid"] == uid1, "First file should be in trash"
    
    print("✓ BUG TEST PASSED: Duplicate filenames handled correctly")


def test_bug_volume_info_key(harness):
    """BUG: volumeInfo might use different key names"""
    print("\n=== BUG: Volume info key consistency ===")
    
    volume = "test_bug_volinfo"
    assert harness.create_volume(volume), "Failed to create volume"
    
    # Create a file
    test_file = os.path.join(harness.temp_dir, "test.txt")
    with open(test_file, "w") as f:
        f.write("Test")
    
    result = harness.put_file(volume, test_file, "test.txt")
    assert result.returncode == 0, f"Failed to put file: {result.stderr}"
    
    # Get volume info
    result = harness.volume_info(volume)
    assert result.returncode == 0, f"Failed to get volume info: {result.stderr}"
    
    info = json.loads(result.stdout)
    
    # Check for both possible key names
    items_key = None
    for key in ["items", "item_count", "itemCount"]:
        if key in info:
            items_key = key
            break
    
    assert items_key is not None, f"Volume info should have items count key. Available keys: {list(info.keys())}"
    assert info[items_key] >= 1, f"Expected at least 1 item, got {info[items_key]}"
    
    print(f"✓ BUG TEST PASSED: Volume info uses key '{items_key}'")


def test_version_command(harness):
    """`mfs version` prints the build version with no storage configured."""
    print("\n=== mfs version ===")

    # Run with a deliberately unset environment: version must not need
    # METAFS_ROOT/METAFS_DB or a created storage root.
    env = {k: v for k, v in os.environ.items()
           if k not in ("METAFS_ROOT", "METAFS_DB")}
    result = subprocess.run([harness.mfs_cli, "version"], env=env,
                            capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, f"mfs version failed: {result.stderr}"
    import re
    assert re.match(r"^mfs \d+\.\d+\.\d+(-[\w.]+(\+[\w.]+)?)?\n$",
                   result.stdout), f"unexpected version output: {result.stdout!r}"
    print(f"✓ mfs version PASSED: {result.stdout.strip()}")


def test_name_and_auto_volume(harness):
    """Items can be addressed by name or path, and --volume is
    optional with a single volume."""
    print("\n=== name/path addressing and auto-volume ===")

    volume = "ux_vol"
    assert harness.create_volume(volume), "Failed to create volume"

    src = os.path.join(harness.temp_dir, "report.odt")
    with open(src, "w") as f:
        f.write("ux test content")

    # put without --volume (single-volume auto-pick)
    result = subprocess.run(
        [harness.mfs_cli, "put", src, "report.odt"],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, f"put without --volume failed: {result.stderr}"

    # tag by NAME, without --volume and without a uid
    result = subprocess.run(
        [harness.mfs_cli, "tag", "+projectX", "report.odt"],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, f"tag by name failed: {result.stderr}"
    assert "projectX" in result.stdout, f"unexpected tag output: {result.stdout}"

    # folder paths resolve too
    result = subprocess.run(
        [harness.mfs_cli, "mkdir", "docs"],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, f"mkdir failed: {result.stderr}"
    result = subprocess.run(
        [harness.mfs_cli, "put", src, "nested.odt", "--parent", "docs"],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, f"put --parent by name failed: {result.stderr}"
    result = subprocess.run(
        [harness.mfs_cli, "tag", "+inner", "docs/nested.odt"],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, f"tag by path failed: {result.stderr}"

    # get by name round-trips
    out = os.path.join(harness.temp_dir, "back.odt")
    result = subprocess.run(
        [harness.mfs_cli, "get", "report.odt", out],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, f"get by name failed: {result.stderr}"
    with open(out) as f:
        assert f.read() == "ux test content"

    # a second volume turns auto-pick into a clear error
    assert harness.create_volume("second_vol"), "Failed to create 2nd volume"
    result = subprocess.run(
        [harness.mfs_cli, "tag", "+x", "report.odt"],
        env=harness.env, capture_output=True, text=True, timeout=30
    )
    assert result.returncode != 0, "auto-pick must fail with 2 volumes"
    assert "--volume" in result.stderr, f"error must hint --volume: {result.stderr}"
    assert harness.drop_volume("second_vol")

    print("✓ name/path addressing and auto-volume PASSED")


def test_volume_drop_confirmation(harness):
    """`mfs volume drop` refuses without --yes in non-interactive runs."""
    print("\n=== volume drop confirmation ===")

    volume = "drop_confirm_test"
    assert harness.create_volume(volume), "Failed to create volume"
    src = os.path.join(harness.temp_dir, "x.txt")
    with open(src, "w") as f:
        f.write("x")
    result = harness.run_cli(["--volume", volume, "put", src, "x.txt"])
    assert result.returncode == 0

    # non-interactive drop without --yes must refuse and keep the volume
    result = harness.run_cli(["volume", "drop", volume], check=False)
    assert result.returncode != 0, "drop without --yes must fail"
    assert "--yes" in result.stderr, f"error must hint --yes: {result.stderr}"
    result = harness.run_cli(["volume", "list"])
    assert f"<{volume}>" in result.stdout, "volume must survive the refusal"
    print("  ✓ drop refused without --yes")

    # --yes drops it
    result = harness.run_cli(["volume", "drop", "--yes", volume],
                             check=False)
    assert result.returncode == 0, f"drop --yes failed: {result.stderr}"
    result = harness.run_cli(["volume", "list"])
    assert f"<{volume}>" not in result.stdout, "volume must be gone"
    print("  ✓ drop with --yes works")


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    """Run all e2e tests."""
    print("=" * 70)
    print("MetaFS Python E2E Test Suite")
    print("=" * 70)
    
    harness = MetaFSTestHarness()
    
    tests = [
        # User Stories
        ("US-1: Add file via CLI", test_us1_add_file_via_cli),
        ("US-2: Modify file via CLI", test_us2_modify_file_via_cli),
        ("US-3: Delete file via CLI", test_us3_delete_file_via_cli),
        ("US-4: Permanently delete file", test_us4_permanently_delete_file),
        ("US-8: Create nested folders", test_us8_create_nested_folders),
        ("US-11: Set custom metadata", test_us11_set_custom_metadata),
        ("US-13: Duplicate filenames", test_us13_duplicate_filenames),
        ("US-14: Special characters", test_us14_special_characters_in_filename),
        ("US-15: Large file", test_us15_large_file),
        ("US-17: Run fsck", test_us17_fsck),
        ("US-18: Volume info", test_us18_volume_info),
        
        # Bug detection tests
        ("BUG: Duplicate in same folder", test_bug_duplicate_in_same_folder),
        ("BUG: Volume info key", test_bug_volume_info_key),

        # Build version
        ("mfs version", test_version_command),

        # UX: name/path addressing, auto-volume
        ("name/path addressing + auto-volume", test_name_and_auto_volume),

        # Safety: volume drop confirmation
        ("volume drop confirmation", test_volume_drop_confirmation),
    ]
    
    passed = 0
    failed = 0
    skipped = 0
    
    for name, test_func in tests:
        try:
            # Create a new harness for each test to ensure isolation
            test_harness = MetaFSTestHarness()
            test_func(test_harness)
            test_harness.cleanup()
            passed += 1
        except AssertionError as e:
            print(f"✗ {name} FAILED: {e}")
            failed += 1
        except Exception as e:
            print(f"✗ {name} ERROR: {e}")
            failed += 1
        except KeyboardInterrupt:
            print(f"\n✗ {name} INTERRUPTED")
            failed += 1
            break
    
    harness.cleanup()
    
    print("\n" + "=" * 70)
    print(f"Results: {passed} passed, {failed} failed, {skipped} skipped")
    print("=" * 70)
    
    return failed == 0


if __name__ == "__main__":
    try:
        success = run_tests()
        sys.exit(0 if success else 1)
    except FileNotFoundError as e:
        print(f"ERROR: {e}")
        print("\nTo run these tests, you need to:")
        print("1. Build the MetaFS project")
        print("2. Ensure the 'mfs' CLI binary is in your PATH or in the build directory")
        sys.exit(1)
