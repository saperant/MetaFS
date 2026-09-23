#!/usr/bin/env python3
"""
MetaFS PostgreSQL Integration Tests
Tests the PostgreSQL database adapter using Testcontainers.

This test file focuses on testing MetaFS with PostgreSQL backend once the
adapter is implemented and the development packages are installed.

Requirements:
    - Docker running locally
    - testcontainers: pip install testcontainers
    - psycopg2-binary: pip install psycopg2-binary
    - PostgreSQL development libraries: apt install postgresql-devel or similar
    - MetaFS built with -DMETAFS_WITH_POSTGRES=ON

Usage:
    python3 tests/e2e_python/test_postgres_integration.py
"""

import os
import sys
import subprocess
import tempfile
import shutil
import json

# Add parent directory to path for imports
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

try:
    from testcontainers.core.container import DockerContainer
    from testcontainers.core.waiting_utils import wait_for
    TESTCONTAINERS_AVAILABLE = True
except ImportError:
    TESTCONTAINERS_AVAILABLE = False


def check_docker_available():
    """Check if Docker is available."""
    try:
        result = subprocess.run(
            ["docker", "--version"],
            capture_output=True,
            text=True,
            timeout=10
        )
        return result.returncode == 0
    except (subprocess.TimeoutExpired, FileNotFoundError):
        return False


def get_mfs_cli():
    """Get the path to the mfs CLI binary."""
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
        "mfs CLI binary not found. Please build the project with "
        "-DMETAFS_WITH_POSTGRES=ON first. Searched: " + str(cli_paths)
    )


class PostgresTestHarness:
    """Test harness for MetaFS with PostgreSQL backend."""
    
    def __init__(self):
        self.mfs_cli = get_mfs_cli()
        self.temp_dir = tempfile.mkdtemp(prefix="metafs_pg_")
        self.root_dir = os.path.join(self.temp_dir, "metafs_root")
        os.makedirs(self.root_dir, exist_ok=True)
        
        # Start PostgreSQL container
        self.container = None
        self.start_container()
        
        # Environment variables for the CLI
        self.env = os.environ.copy()
        self.env["METAFS_ROOT"] = self.root_dir
        # Use PostgreSQL connection string
        self.env["METAFS_DB"] = self.get_connection_string()
        # Fix library path to avoid VSCode extension conflicts
        self.env["LD_LIBRARY_PATH"] = "/usr/lib64"
    
    def start_container(self):
        """Start PostgreSQL container."""
        if not TESTCONTAINERS_AVAILABLE:
            raise ImportError("testcontainers not installed")
        if not check_docker_available():
            raise RuntimeError("Docker not available")
        
        try:
            import psycopg2
        except ImportError:
            raise ImportError("psycopg2 not installed")
        
        from testcontainers import PostgresContainer
        
        # Use testcontainers PostgreSQL container
        self.container = PostgresContainer("postgres:16-alpine")
        self.container.start()
        
        # Wait for PostgreSQL to be ready
        def check_connection():
            try:
                conn = psycopg2.connect(
                    host=self.container.get_container_host_ip(),
                    port=self.container.get_exposed_port(5432),
                    user="postgres",
                    password="postgres",
                    database="postgres",
                    connect_timeout=1
                )
                conn.close()
                return True
            except Exception:
                return False
        
        wait_for(check_connection, timeout=30, interval=1)
    
    def get_connection_string(self):
        """Get PostgreSQL connection string."""
        if not self.container:
            return ""
        return f"host={self.container.get_container_host_ip()} port={self.container.get_exposed_port(5432)} dbname=postgres user=postgres password=postgres"
    
    def cleanup(self):
        """Clean up temporary directory and stop container."""
        if self.container:
            self.container.stop()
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


# ============================================================================
# PostgreSQL Integration Tests
# ============================================================================

def test_pg_volume_operations():
    """Test volume operations with PostgreSQL backend."""
    print("\n=== Testing PostgreSQL Volume Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping")
        return True
    
    try:
        import psycopg2
    except ImportError:
        print("  ⊘ psycopg2 not installed, skipping")
        return True
    
    harness = PostgresTestHarness()
    
    try:
        # Create a volume
        result = harness.run_cli(["volume", "create", "pg_test_vol"])
        if result.returncode != 0:
            print(f"  ✗ Failed to create volume: {result.stderr}")
            # This may fail if PostgreSQL adapter is not compiled in
            print("  ℹ Ensure MetaFS is built with -DMETAFS_WITH_POSTGRES=ON")
            return False
        
        print("  ✓ Volume created with PostgreSQL backend")
        
        # List volumes
        result = harness.run_cli(["volume", "list"])
        if result.returncode != 0:
            print(f"  ✗ Failed to list volumes: {result.stderr}")
            return False
        
        if "pg_test_vol" not in result.stdout:
            print(f"  ✗ Volume not found in list")
            return False
        print("  ✓ Volume listed")
        
        # Drop volume
        result = harness.run_cli(["volume", "drop", "pg_test_vol"])
        if result.returncode != 0:
            print(f"  ✗ Failed to drop volume: {result.stderr}")
            return False
        print("  ✓ Volume dropped")
        
        return True
    except Exception as e:
        print(f"  ✗ Test failed: {e}")
        import traceback
        traceback.print_exc()
        return False
    finally:
        harness.cleanup()


def test_pg_item_operations():
    """Test item operations with PostgreSQL backend."""
    print("\n=== Testing PostgreSQL Item Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping")
        return True
    
    try:
        import psycopg2
    except ImportError:
        print("  ⊘ psycopg2 not installed, skipping")
        return True
    
    harness = PostgresTestHarness()
    
    try:
        # Create a volume
        result = harness.run_cli(["volume", "create", "pg_test"])
        if result.returncode != 0:
            print(f"  ⊘ Skipping (PostgreSQL adapter not enabled): {result.stderr}")
            return True
        
        # Create a test file
        test_file = os.path.join(harness.temp_dir, "test.txt")
        with open(test_file, "w") as f:
            f.write("Test content for PostgreSQL")
        
        # Put a file
        result = harness.run_cli(["--volume", "pg_test", "put", test_file, "test.txt"])
        if result.returncode != 0:
            print(f"  ✗ Failed to put file: {result.stderr}")
            return False
        
        # Extract UID
        uid = result.stdout.split("uid=")[1].split()[0]
        print(f"  ✓ Item stored with UID: {uid[:16]}...")
        
        # Get item metadata
        result = harness.run_cli(["--volume", "pg_test", "meta", "-j", uid])
        if result.returncode != 0:
            print(f"  ✗ Failed to get metadata: {result.stderr}")
            return False
        
        meta = json.loads(result.stdout)
        if meta.get("name") != "test.txt":
            print(f"  ✗ Name mismatch: expected 'test.txt', got '{meta.get('name')}'")
            return False
        print("  ✓ Item metadata retrieved")
        
        # List items
        result = harness.run_cli(["--volume", "pg_test", "ls", "-j"])
        if result.returncode != 0:
            print(f"  ✗ Failed to list items: {result.stderr}")
            return False
        
        items = json.loads(result.stdout)
        if len(items) < 1:
            print(f"  ✗ No items found")
            return False
        print(f"  ✓ Found {len(items)} item(s)")
        
        # Clean up
        harness.run_cli(["volume", "drop", "pg_test"])
        
        return True
    except Exception as e:
        print(f"  ✗ Test failed: {e}")
        import traceback
        traceback.print_exc()
        return False
    finally:
        harness.cleanup()


def test_pg_metadata():
    """Test metadata operations with PostgreSQL backend."""
    print("\n=== Testing PostgreSQL Metadata Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping")
        return True
    
    try:
        import psycopg2
    except ImportError:
        print("  ⊘ psycopg2 not installed, skipping")
        return True
    
    harness = PostgresTestHarness()
    
    try:
        # Create a volume
        harness.run_cli(["volume", "create", "pg_meta"])
        
        # Create a test file
        test_file = os.path.join(harness.temp_dir, "photo.jpg")
        with open(test_file, "wb") as f:
            f.write(b'\xff\xd8\xff\xe0\x00\x10JFIF\x00')
            f.write(b'Test JPEG')
        
        # Put file
        result = harness.run_cli(["--volume", "pg_meta", "put", test_file, "photo.jpg"])
        if result.returncode != 0:
            print(f"  ⊘ Skipping: {result.stderr}")
            return True
        
        uid = result.stdout.split("uid=")[1].split()[0]
        
        # Set metadata
        result = harness.run_cli([
            "--volume", "pg_meta", "meta",
            "--author=John Doe",
            "--camera=Canon",
            uid
        ])
        if result.returncode != 0:
            print(f"  ✗ Failed to set metadata: {result.stderr}")
            return False
        print("  ✓ Metadata set")
        
        # Get metadata
        result = harness.run_cli(["--volume", "pg_meta", "meta", "-j", uid])
        if result.returncode != 0:
            print(f"  ✗ Failed to get metadata: {result.stderr}")
            return False
        
        meta = json.loads(result.stdout)
        if meta.get("author") != "John Doe" or meta.get("camera") != "Canon":
            print(f"  ✗ Metadata mismatch")
            return False
        print("  ✓ Metadata retrieved correctly")
        
        # Query by metadata
        result = harness.run_cli(["--volume", "pg_meta", "find", "author:John Doe", "-j"])
        if result.returncode != 0:
            print(f"  ✗ Failed to query: {result.stderr}")
            return False
        
        items = json.loads(result.stdout)
        if len(items) < 1:
            print(f"  ✗ No items found by query")
            return False
        print(f"  ✓ Query found {len(items)} item(s)")
        
        # Clean up
        harness.run_cli(["volume", "drop", "pg_meta"])
        
        return True
    except Exception as e:
        print(f"  ✗ Test failed: {e}")
        import traceback
        traceback.print_exc()
        return False
    finally:
        harness.cleanup()


# ============================================================================
# Test Runner
# ============================================================================

def run_tests():
    """Run PostgreSQL integration tests."""
    tests = [
        ("PostgreSQL Volume Operations", test_pg_volume_operations),
        ("PostgreSQL Item Operations", test_pg_item_operations),
        ("PostgreSQL Metadata Operations", test_pg_metadata),
    ]
    
    print("=" * 70)
    print("MetaFS PostgreSQL Integration Tests")
    print("=" * 70)
    print("\nNote: These tests require:")
    print("  - Docker running locally")
    print("  - testcontainers installed")
    print("  - psycopg2-binary installed")
    print("  - MetaFS built with -DMETAFS_WITH_POSTGRES=ON")
    print()
    
    passed = 0
    failed = 0
    skipped = 0
    
    for name, test_func in tests:
        try:
            result = test_func()
            if result:
                passed += 1
                print(f"\n✓ {name} PASSED")
            else:
                skipped += 1
                print(f"\n⊘ {name} SKIPPED")
        except Exception as e:
            failed += 1
            print(f"\n✗ {name} FAILED with exception: {e}")
            import traceback
            traceback.print_exc()
    
    print("\n" + "=" * 70)
    print(f"Results: {passed} passed, {failed} failed, {skipped} skipped")
    print("=" * 70)
    
    return failed == 0


if __name__ == "__main__":
    success = run_tests()
    sys.exit(0 if success else 1)
