#!/usr/bin/env python3
"""
MetaFS E2E Tests - FUSE Mount Operations
Tests user stories US-5, US-6, US-7 via actual FUSE mount points
"""

import os
import sys
import tempfile
import shutil
import subprocess
import json
import time
import hashlib
import signal

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness, get_mfs_cli


def get_mfs_fuse():
    """Get the path to the metafs-fuse binary."""
    # Look in build directory
    build_dir = os.path.join(os.path.dirname(__file__), "..", "..", "build")
    fuse_paths = [
        os.path.join(build_dir, "metafs-fuse"),
        os.path.join(build_dir, "src", "metafs-fuse"),
        os.path.join(build_dir, "src", "bin", "metafs-fuse"),
        "/usr/local/bin/metafs-fuse",
        "/usr/bin/metafs-fuse",
    ]
    
    for path in fuse_paths:
        if os.path.exists(path) and os.access(path, os.X_OK):
            return path
    
    raise FileNotFoundError(
        "metafs-fuse binary not found. Please build with FUSE support. "
        f"Searched: {fuse_paths}"
    )


class FuseTestHarness:
    """Test harness for MetaFS FUSE operations."""
    
    def __init__(self):
        self.mfs_fuse = get_mfs_fuse()
        self.temp_dir = tempfile.mkdtemp(prefix="metafs_fuse_e2e_")
        self.root_dir = os.path.join(self.temp_dir, "metafs_root")
        self.db_path = os.path.join(self.root_dir, "test.db")
        self.mount_point = os.path.join(self.temp_dir, "mount")
        os.makedirs(self.root_dir, exist_ok=True)
        os.makedirs(self.mount_point, exist_ok=True)
        
        # Environment variables
        self.env = os.environ.copy()
        self.env["METAFS_ROOT"] = self.root_dir
        self.env["METAFS_DB"] = self.db_path
        # Fix library path to avoid VSCode extension conflicts
        self.env["LD_LIBRARY_PATH"] = "/usr/lib64"
        
        # FUSE process
        self.fuse_process = None
    
    def cleanup(self):
        """Clean up: unmount and remove temporary directory."""
        self.stop_fuse()
        if os.path.exists(self.temp_dir):
            shutil.rmtree(self.temp_dir, ignore_errors=True)
    
    def start_fuse(self, volume, timeout=10, foreground=True):
        """Start a FUSE mount for the given volume.

        With foreground=True the daemon runs with -f (no fork); with
        foreground=False it daemonizes the way a user mount does —
        libfuse forks, which is the path the fork/WAL regression test
        needs to exercise.
        """
        # Create volume first using CLI
        cli = get_mfs_cli()
        result = subprocess.run(
            [cli, "--volume", volume, "volume", "create", volume],
            env=self.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        if result.returncode != 0:
            raise RuntimeError(f"Failed to create volume: {result.stderr}")

        # Start FUSE mount
        cmd = [
            self.mfs_fuse,
            "--volume=" + volume,
            self.mount_point
        ]

        # Add -f (foreground)
        if foreground:
            cmd.extend(["-f"])

        self.fuse_process = subprocess.Popen(
            cmd,
            env=self.env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True
        )

        # Wait for the mount to be ready: the directory itself is always
        # listable, so "ls works" says nothing — require a real mount
        start_time = time.time()
        mounted = False
        while time.time() - start_time < timeout:
            if os.path.ismount(self.mount_point):
                mounted = True
                break
            # a daemonized mount's launcher process exits right after
            # the fork; only a foreground daemon exiting means failure
            if foreground and self.fuse_process.poll() is not None:
                _, stderr = self.fuse_process.communicate()
                raise RuntimeError(f"FUSE process exited early: {stderr}")
            time.sleep(0.1)
        
        if not mounted:
            self.stop_fuse()
            raise TimeoutError(f"FUSE mount did not become ready within {timeout}s")
        
        return True
    
    def stop_fuse(self):
        """Stop the FUSE mount."""
        if self.fuse_process is not None:
            try:
                # Try to gracefully terminate
                self.fuse_process.terminate()
                self.fuse_process.wait(timeout=5)
            except:
                try:
                    # Force kill
                    self.fuse_process.kill()
                    self.fuse_process.wait(timeout=5)
                except:
                    pass
            finally:
                self.fuse_process = None
        
        # Try to unmount if needed (fusermount3 first, then the lazy
        # fallback so a wedged daemon cannot leave a stale mount behind)
        for args in (["-u"], ["-u", "-z"]):
            try:
                result = subprocess.run(
                    ["fusermount"] + args + [self.mount_point],
                    capture_output=True,
                    timeout=5
                )
                if not os.path.ismount(self.mount_point):
                    break
            except Exception:
                pass
    
    def is_mounted(self):
        """Check if the mount point is active."""
        try:
            return os.path.ismount(self.mount_point)
        except:
            return False
    
    def write_file_via_fuse(self, path, content):
        """Write a file through the FUSE mount."""
        file_path = os.path.join(self.mount_point, path)
        with open(file_path, "w") as f:
            f.write(content)
        return file_path
    
    def read_file_via_fuse(self, path):
        """Read a file through the FUSE mount."""
        file_path = os.path.join(self.mount_point, path)
        with open(file_path, "r") as f:
            return f.read()
    
    def delete_file_via_fuse(self, path):
        """Delete a file through the FUSE mount."""
        file_path = os.path.join(self.mount_point, path)
        os.remove(file_path)
    
    def create_dir_via_fuse(self, path):
        """Create a directory through the FUSE mount."""
        dir_path = os.path.join(self.mount_point, path)
        os.makedirs(dir_path, exist_ok=True)
    
    def list_dir_via_fuse(self, path=""):
        """List contents of a directory through the FUSE mount."""
        dir_path = os.path.join(self.mount_point, path)
        try:
            return os.listdir(dir_path)
        except FileNotFoundError:
            return []


# =============================================================================
# Test Cases for FUSE Operations
# =============================================================================


def test_us5_add_file_via_fuse(harness):
    """US-5: Add a file via FUSE mount"""
    print("\n=== US-5: Add a file via FUSE ===")
    
    volume = "test_us5_fuse"
    
    # Start FUSE mount
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Write a file through FUSE
        test_content = "Hello from FUSE!"
        fuse_harness.write_file_via_fuse("test_file.txt", test_content)
        
        # Verify file exists and has correct content
        files = fuse_harness.list_dir_via_fuse()
        assert "test_file.txt" in files, f"File not found in FUSE mount: {files}"
        
        # Read back through FUSE
        content = fuse_harness.read_file_via_fuse("test_file.txt")
        assert content == test_content, f"Expected '{test_content}', got '{content}'"
        
        # Also verify through CLI that the file exists
        cli = get_mfs_cli()
        result = subprocess.run(
            [cli, "--volume", volume, "ls", "-j"],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI list failed: {result.stderr}"
        items = json.loads(result.stdout)
        assert len(items) == 1, f"Expected 1 item, got {len(items)}"
        assert items[0]["name"] == "test_file.txt"
        
        print("✓ US-5 PASSED")
    finally:
        fuse_harness.cleanup()


def test_us6_modify_file_via_fuse(harness):
    """US-6: Modify a file via FUSE mount"""
    print("\n=== US-6: Modify a file via FUSE ===")
    
    volume = "test_us6_fuse"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Create initial file
        fuse_harness.write_file_via_fuse("mod_file.txt", "Original content")
        
        # Modify file (write new content)
        fuse_harness.write_file_via_fuse("mod_file.txt", "Modified content")
        
        # Read back and verify
        content = fuse_harness.read_file_via_fuse("mod_file.txt")
        assert content == "Modified content", f"Expected 'Modified content', got '{content}'"
        
        # Verify through CLI
        cli = get_mfs_cli()
        result = subprocess.run(
            [cli, "--volume", volume, "ls", "-j"],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI list failed: {result.stderr}"
        items = json.loads(result.stdout)
        assert len(items) == 1, f"Expected 1 item, got {len(items)}"
        
        print("✓ US-6 PASSED")
    finally:
        fuse_harness.cleanup()


def test_us7_delete_file_via_fuse(harness):
    """US-7: Delete a file via FUSE mount"""
    print("\n=== US-7: Delete a file via FUSE ===")
    
    volume = "test_us7_fuse"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Create a file
        fuse_harness.write_file_via_fuse("del_file.txt", "To be deleted")
        
        # Verify it exists
        files = fuse_harness.list_dir_via_fuse()
        assert "del_file.txt" in files, f"File not found before delete: {files}"
        
        # Delete via FUSE
        fuse_harness.delete_file_via_fuse("del_file.txt")
        
        # Verify it's gone from FUSE mount
        files = fuse_harness.list_dir_via_fuse()
        assert "del_file.txt" not in files, f"File still exists after delete: {files}"
        
        # Verify it's in trash via CLI
        cli = get_mfs_cli()
        result = subprocess.run(
            [cli, "--volume", volume, "trash", "-j"],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI trash list failed: {result.stderr}"
        trash = json.loads(result.stdout)
        assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
        
        print("✓ US-7 PASSED")
    finally:
        fuse_harness.cleanup()


def test_us9_move_files_between_folders_via_fuse(harness):
    """US-9: Move files between folders via FUSE"""
    print("\n=== US-9: Move files between folders via FUSE ===")
    
    volume = "test_us9_fuse"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Create directories
        fuse_harness.create_dir_via_fuse("dir1")
        fuse_harness.create_dir_via_fuse("dir2")
        
        # Create file in dir1
        fuse_harness.write_file_via_fuse("dir1/move_file.txt", "Move me")
        
        # Verify file is in dir1
        dir1_files = fuse_harness.list_dir_via_fuse("dir1")
        assert "move_file.txt" in dir1_files, f"File not in dir1: {dir1_files}"
        
        # Move file to dir2 using rename
        import os
        os.rename(
            os.path.join(fuse_harness.mount_point, "dir1", "move_file.txt"),
            os.path.join(fuse_harness.mount_point, "dir2", "move_file.txt")
        )
        
        # Verify file is no longer in dir1
        dir1_files = fuse_harness.list_dir_via_fuse("dir1")
        assert "move_file.txt" not in dir1_files, f"File still in dir1: {dir1_files}"
        
        # Verify file is in dir2
        dir2_files = fuse_harness.list_dir_via_fuse("dir2")
        assert "move_file.txt" in dir2_files, f"File not in dir2: {dir2_files}"
        
        print("✓ US-9 PASSED")
    finally:
        fuse_harness.cleanup()


def test_fuse_and_cli_interoperability(harness):
    """Test that files created via FUSE are visible via CLI and vice versa"""
    print("\n=== FUSE-CLI Interoperability ===")
    
    volume = "test_interop_fuse"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        cli = get_mfs_cli()
        
        # Create file via CLI
        test_file_cli = os.path.join(fuse_harness.temp_dir, "cli_file.txt")
        with open(test_file_cli, "w") as f:
            f.write("Created via CLI")
        
        result = subprocess.run(
            [cli, "--volume", volume, "put", test_file_cli, "cli_file.txt"],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI put failed: {result.stderr}"
        
        # Verify file is visible via FUSE
        files = fuse_harness.list_dir_via_fuse()
        assert "cli_file.txt" in files, f"CLI-created file not visible via FUSE: {files}"
        
        # Read via FUSE
        content = fuse_harness.read_file_via_fuse("cli_file.txt")
        assert content == "Created via CLI", f"Content mismatch: {content}"
        
        # Create file via FUSE
        fuse_harness.write_file_via_fuse("fuse_file.txt", "Created via FUSE")

        # Verify file is visible via CLI. close() on the mount returns
        # before the daemon's release() callback has committed the item,
        # so poll briefly instead of asserting on the first listing.
        names = []
        deadline = time.time() + 5
        while time.time() < deadline:
            result = subprocess.run(
                [cli, "--volume", volume, "ls", "-j"],
                env=fuse_harness.env,
                capture_output=True,
                text=True,
                timeout=10
            )
            assert result.returncode == 0, f"CLI list failed: {result.stderr}"
            items = json.loads(result.stdout)
            names = [item["name"] for item in items]
            if "fuse_file.txt" in names:
                break
            time.sleep(0.2)
        assert "fuse_file.txt" in names, \
            f"FUSE-created file not visible via CLI: {names}"
        
        # Get file via CLI and verify content
        result = subprocess.run(
            [cli, "--volume", volume, "get", 
             items[[i for i, item in enumerate(items) if item["name"] == "fuse_file.txt"][0]]["uid"],
             os.path.join(fuse_harness.temp_dir, "retrieved.txt")],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI get failed: {result.stderr}"
        
        with open(os.path.join(fuse_harness.temp_dir, "retrieved.txt"), "r") as f:
            content = f.read()
        assert content == "Created via FUSE", f"Content mismatch: {content}"
        
        print("✓ FUSE-CLI Interoperability PASSED")
    finally:
        fuse_harness.cleanup()


def test_fuse_concurrent_reads(harness):
    """Regression: concurrent readers must not clobber each other.

    FuseAdapter::readFile used to dump the whole item to one shared
    temp file (/tmp/metafs-read.<pid>) per read; libfuse serves reads
    from several threads, so two simultaneous readers overwrote each
    other's dump — EIO or silently wrong bytes (broken images).
    """
    print("\n=== FUSE Concurrent Reads ===")

    import hashlib
    import threading

    volume = "test_concurrent_reads"
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"

        # Two distinct files, large enough to span many read blocks
        payloads = {}
        for name in ("reader_a.bin", "reader_b.bin"):
            payload = os.urandom(3 * 1024 * 1024)
            payloads[name] = payload
            src = os.path.join(fuse_harness.temp_dir, name)
            with open(src, "wb") as f:
                f.write(payload)
            result = subprocess.run(
                [get_mfs_cli(), "--volume", volume, "put", src, name],
                env=fuse_harness.env, capture_output=True, text=True,
                timeout=30
            )
            assert result.returncode == 0, f"put failed: {result.stderr}"

        results = []
        errors = []

        def read_and_hash(fname):
            try:
                with open(os.path.join(fuse_harness.mount_point, fname),
                          "rb") as f:
                    results.append((fname, hashlib.sha256(f.read()).hexdigest()))
            except Exception as e:  # noqa: BLE001 - collect and assert below
                errors.append((fname, str(e)))

        threads = [threading.Thread(target=read_and_hash, args=(n,))
                   for n in payloads for _ in range(2)]
        for t in threads:
            t.start()
        for t in threads:
            t.join(timeout=60)
        assert not errors, f"concurrent readers failed: {errors}"
        assert len(results) == len(payloads) * 2, \
            f"not all concurrent readers completed: {results}"

        for name, payload in payloads.items():
            expected = hashlib.sha256(payload).hexdigest()
            for fname, got in results:
                if fname != name:
                    continue
                assert got == expected, \
                    f"{name}: concurrent read corrupted the data " \
                    f"(got {got}, expected {expected})"

        print("✓ FUSE Concurrent Reads PASSED")
    finally:
        fuse_harness.cleanup()


def test_fuse_nested_directories(harness):
    """Test creating and using nested directories via FUSE"""
    print("\n=== FUSE Nested Directories ===")
    
    volume = "test_nested_fuse"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Create nested directory structure
        fuse_harness.create_dir_via_fuse("docs")
        fuse_harness.create_dir_via_fuse("docs/api")
        fuse_harness.create_dir_via_fuse("docs/api/v1")
        
        # Create file in nested directory
        fuse_harness.write_file_via_fuse("docs/api/v1/readme.md", "# API v1")
        
        # Verify structure
        root_files = fuse_harness.list_dir_via_fuse()
        assert "docs" in root_files, f"docs not in root: {root_files}"
        
        docs_files = fuse_harness.list_dir_via_fuse("docs")
        assert "api" in docs_files, f"api not in docs: {docs_files}"
        
        api_files = fuse_harness.list_dir_via_fuse("docs/api")
        assert "v1" in api_files, f"v1 not in api: {api_files}"
        
        v1_files = fuse_harness.list_dir_via_fuse("docs/api/v1")
        assert "readme.md" in v1_files, f"readme.md not in v1: {v1_files}"
        
        # Read file
        content = fuse_harness.read_file_via_fuse("docs/api/v1/readme.md")
        assert content == "# API v1", f"Content mismatch: {content}"
        
        print("✓ FUSE Nested Directories PASSED")
    finally:
        fuse_harness.cleanup()


def test_fuse_root_stat(harness):
    """The mount root reports the serving user and the volume ctime,
    not root/1970 (the zeroed stat of the old getattr)."""
    print("\n=== FUSE Root Stat ===")

    volume = "test_root_stat_fuse"

    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"

        st = os.stat(fuse_harness.mount_point)
        assert st.st_uid == os.getuid(), \
            f"root owner uid {st.st_uid}, expected {os.getuid()}"
        assert st.st_gid == os.getgid(), \
            f"root owner gid {st.st_gid}, expected {os.getgid()}"
        assert st.st_mtime > 0, f"root mtime not set: {st.st_mtime}"

        print("✓ FUSE Root Stat PASSED")
    finally:
        fuse_harness.cleanup()


# =============================================================================
# Bug Detection Tests for FUSE
# =============================================================================


def test_bug_fuse_duplicate_filenames(harness):
    """BUG: Duplicate filenames via FUSE should move old to trash"""
    print("\n=== BUG: FUSE Duplicate Filenames ===")
    
    volume = "test_bug_fuse_dup"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Create first file
        fuse_harness.write_file_via_fuse("duplicate.txt", "Content 1")
        
        # Replace with same name
        fuse_harness.write_file_via_fuse("duplicate.txt", "Content 2")
        
        # Read back - should have new content
        content = fuse_harness.read_file_via_fuse("duplicate.txt")
        assert content == "Content 2", f"Expected 'Content 2', got '{content}'"
        
        # Check trash via CLI - old file should be there
        cli = get_mfs_cli()
        result = subprocess.run(
            [cli, "--volume", volume, "trash", "-j"],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI trash list failed: {result.stderr}"
        trash = json.loads(result.stdout)
        assert len(trash) == 1, f"Expected 1 item in trash, got {len(trash)}"
        
        print("✓ BUG TEST PASSED: FUSE duplicate filenames handled correctly")
    finally:
        fuse_harness.cleanup()


def test_bug_fuse_special_characters(harness):
    """BUG: Special characters in filenames via FUSE"""
    print("\n=== BUG: FUSE Special Characters ===")
    
    volume = "test_bug_fuse_special"
    
    fuse_harness = FuseTestHarness()
    try:
        assert fuse_harness.start_fuse(volume), "Failed to start FUSE mount"
        
        # Create file with spaces
        special_name = "file with spaces.txt"
        fuse_harness.write_file_via_fuse(special_name, "Special content")
        
        # Verify it exists
        files = fuse_harness.list_dir_via_fuse()
        assert special_name in files, f"File with spaces not found: {files}"
        
        # Read it back
        content = fuse_harness.read_file_via_fuse(special_name)
        assert content == "Special content", f"Content mismatch: {content}"
        
        # Verify via CLI
        cli = get_mfs_cli()
        result = subprocess.run(
            [cli, "--volume", volume, "ls", "-j"],
            env=fuse_harness.env,
            capture_output=True,
            text=True,
            timeout=10
        )
        assert result.returncode == 0, f"CLI list failed: {result.stderr}"
        items = json.loads(result.stdout)
        names = [item["name"] for item in items]
        assert special_name in names, f"Special file not visible via CLI: {names}"
        
        print("✓ BUG TEST PASSED: FUSE special characters handled correctly")
    finally:
        fuse_harness.cleanup()


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    """Run all FUSE e2e tests."""
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - FUSE Operations")
    print("Note: Some tests may fail if /etc/fuse.conf doesn't have user_allow_other")
    print("=" * 70)
    
    # Basic CLI harness for environment (not used for FUSE tests directly)
    harness = MetaFSTestHarness()
    
    tests = [
        # User Stories
        ("US-5: Add file via FUSE", lambda: test_us5_add_file_via_fuse(harness)),
        ("US-6: Modify file via FUSE", lambda: test_us6_modify_file_via_fuse(harness)),
        ("US-7: Delete file via FUSE", lambda: test_us7_delete_file_via_fuse(harness)),
        ("US-9: Move files between folders via FUSE", lambda: test_us9_move_files_between_folders_via_fuse(harness)),
        
        # Interoperability
        ("FUSE-CLI Interoperability", lambda: test_fuse_and_cli_interoperability(harness)),
        ("FUSE Concurrent Reads", lambda: test_fuse_concurrent_reads(harness)),
        ("FUSE Nested Directories", lambda: test_fuse_nested_directories(harness)),
        ("FUSE Root Stat", lambda: test_fuse_root_stat(harness)),
        
        # Bug detection tests
        ("BUG: FUSE duplicate filenames", lambda: test_bug_fuse_duplicate_filenames(harness)),
        ("BUG: FUSE special characters", lambda: test_bug_fuse_special_characters(harness)),
    ]
    
    passed = 0
    failed = 0
    skipped = 0
    
    for name, test_func in tests:
        try:
            test_func()
            passed += 1
        except FileNotFoundError as e:
            print(f"⊘ {name} SKIPPED: {e}")
            skipped += 1
        except NotImplementedError as e:
            print(f"⊘ {name} SKIPPED: {e}")
            skipped += 1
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
        print("1. Build MetaFS with FUSE support (METAFS_BUILD_FUSE=ON)")
        print("2. Ensure the 'metafs-fuse' binary is in your PATH or in the build directory")
        print("3. Have FUSE support in your kernel")
        print("4. Have appropriate permissions (root or user namespace support)")
        sys.exit(1)
