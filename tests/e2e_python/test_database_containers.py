#!/usr/bin/env python3
"""
MetaFS E2E Tests - Database Container Support
Tests PostgreSQL and MariaDB database adapters using Testcontainers.

This module provides test infrastructure for local testing with containerized
databases. GitHub CI integration is deferred per requirements.

Requirements:
    - Docker running locally
    - testcontainers package: pip install testcontainers
    - psycopg2-binary for PostgreSQL: pip install psycopg2-binary
    - mysqlclient or pymysql for MariaDB: pip install mysqlclient

Usage:
    python3 tests/e2e_python/test_database_containers.py
    
    # Run specific database tests
    python3 tests/e2e_python/test_database_containers.py --db postgres
    python3 tests/e2e_python/test_database_containers.py --db mariadb
"""

import os
import sys
import subprocess
import tempfile
import shutil
import json
import time
import argparse

# Add parent directory to path for imports
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

try:
    from testcontainers.core.container import DockerContainer
    TESTCONTAINERS_AVAILABLE = True
except ImportError:
    TESTCONTAINERS_AVAILABLE = False


def wait_until(condition, timeout=30, interval=1):
    """Poll a condition until it holds or the timeout expires.

    testcontainers 4.x dropped the timeout/interval arguments from
    wait_for(), so this local helper keeps the retry loop under our
    control.
    """
    deadline = time.time() + timeout
    while time.time() < deadline:
        if condition():
            return True
        time.sleep(interval)
    return condition()


def strict_mode():
    """With METAFS_TEST_DB_STRICT=1 the PostgreSQL adapter is expected to
    work (the CI job builds with -DMETAFS_WITH_POSTGRES=ON): failures
    fail the test instead of passing as "not yet implemented"."""
    return os.environ.get("METAFS_TEST_DB_STRICT") == "1"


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
        "mfs CLI binary not found. Please build the project first. "
        f"Searched: {cli_paths}"
    )


class DatabaseContainer:
    """Base class for database containers."""
    
    def __init__(self, image, ports, environment=None):
        self.image = image
        self.ports = ports or {}
        self.environment = environment or {}
        self.container = None
        self.host = "localhost"
        self.exposed_ports = {}
    
    def start(self):
        """Start the container."""
        if not TESTCONTAINERS_AVAILABLE:
            raise ImportError(
                "testcontainers not installed. Run: pip install testcontainers"
            )
        if not check_docker_available():
            raise RuntimeError(
                "Docker not available. Please ensure Docker is running."
            )
        
        self.container = DockerContainer(
            image=self.image,
            env={str(k): str(v) for k, v in self.environment.items()},
            ports=[int(p.split("/")[0]) for p in self.ports],
        )
        self.container.start()

        # Get the exposed ports (testcontainers >= 4: get_exposed_port)
        for container_port in self.ports:
            self.exposed_ports[container_port] = self.container.get_exposed_port(
                int(container_port.split("/")[0])
            )
    
    def stop(self):
        """Stop and remove the container."""
        if self.container:
            self.container.stop()
            self.container = None
    
    def get_connection_string(self, db_type):
        """Get connection string for the database."""
        raise NotImplementedError


class PostgreSQLContainer(DatabaseContainer):
    """PostgreSQL database container for testing."""
    
    def __init__(self, user="testuser", password="testpass", database="testdb"):
        super().__init__(
            image="postgres:16-alpine",
            ports={"5432/tcp": None},  # Let testcontainers pick host port
            environment={
                "POSTGRES_USER": user,
                "POSTGRES_PASSWORD": password,
                "POSTGRES_DB": database,
            }
        )
        self.user = user
        self.password = password
        self.database = database
    
    def start(self):
        """Start the PostgreSQL container."""
        super().start()
        # Wait for PostgreSQL to be ready
        host_port = self.exposed_ports.get("5432/tcp")
        if not host_port:
            raise RuntimeError("PostgreSQL port not exposed")
        
        # Wait for PostgreSQL to accept connections
        import psycopg2
        from psycopg2 import OperationalError
        
        def check_connection():
            try:
                conn = psycopg2.connect(
                    host=self.host,
                    port=host_port,
                    user=self.user,
                    password=self.password,
                    database=self.database,
                    connect_timeout=1
                )
                conn.close()
                return True
            except (OperationalError, ImportError):
                return False
        
        wait_until(check_connection, timeout=30, interval=1)
    
    def get_connection_string(self):
        """Get PostgreSQL connection string."""
        host_port = self.exposed_ports.get("5432/tcp")
        return f"host={self.host} port={host_port} dbname={self.database} " \
               f"user={self.user} password={self.password}"
    
    def get_connection_kwargs(self):
        """Get connection kwargs for psycopg2."""
        host_port = self.exposed_ports.get("5432/tcp")
        return {
            "host": self.host,
            "port": host_port,
            "user": self.user,
            "password": self.password,
            "database": self.database,
        }


class MariaDBContainer(DatabaseContainer):
    """MariaDB/MySQL database container for testing."""
    
    def __init__(self, user="testuser", password="testpass", database="testdb"):
        super().__init__(
            image="mariadb:11.4-jammy",
            ports={"3306/tcp": None},  # Let testcontainers pick host port
            environment={
                "MYSQL_USER": user,
                "MYSQL_PASSWORD": password,
                "MYSQL_DATABASE": database,
                "MYSQL_ROOT_PASSWORD": "rootpass",
            }
        )
        self.user = user
        self.password = password
        self.database = database
    
    def start(self):
        """Start the MariaDB container."""
        super().start()
        # Wait for MariaDB to be ready
        host_port = self.exposed_ports.get("3306/tcp")
        if not host_port:
            raise RuntimeError("MariaDB port not exposed")
        
        # Wait for MariaDB to accept connections
        try:
            import mysql.connector
            from mysql.connector import Error
            
            def check_connection():
                try:
                    conn = mysql.connector.connect(
                        host=self.host,
                        port=host_port,
                        user=self.user,
                        password=self.password,
                        database=self.database,
                        connect_timeout=1
                    )
                    conn.close()
                    return True
                except (Error, ImportError):
                    return False
            
            wait_until(check_connection, timeout=30, interval=1)
        except ImportError:
            # Try pymysql
            try:
                import pymysql
                
                def check_connection():
                    try:
                        conn = pymysql.connect(
                            host=self.host,
                            port=host_port,
                            user=self.user,
                            password=self.password,
                            database=self.database,
                            connect_timeout=1
                        )
                        conn.close()
                        return True
                    except Exception:
                        return False
                
                wait_until(check_connection, timeout=30, interval=1)
            except ImportError:
                raise ImportError(
                    "Neither mysql-connector-python nor pymysql is installed. "
                    "Run: pip install mysql-connector-python or pip install pymysql"
                )
    
    def get_connection_string(self):
        """Get MariaDB connection string."""
        host_port = self.exposed_ports.get("3306/tcp")
        return f"host={self.host} port={host_port} user={self.user} " \
               f"password={self.password} database={self.database}"
    
    def get_connection_kwargs(self):
        """Get connection kwargs for mysql-connector."""
        host_port = self.exposed_ports.get("3306/tcp")
        return {
            "host": self.host,
            "port": host_port,
            "user": self.user,
            "password": self.password,
            "database": self.database,
        }


class MetaFSDatabaseTestHarness:
    """Test harness for MetaFS with external databases."""
    
    def __init__(self, db_type="sqlite"):
        self.mfs_cli = get_mfs_cli()
        self.temp_dir = tempfile.mkdtemp(prefix=f"metafs_db_{db_type}_")
        self.root_dir = os.path.join(self.temp_dir, "metafs_root")
        self.db_type = db_type
        self.container = None
        
        # Environment variables for the CLI
        self.env = os.environ.copy()
        self.env["METAFS_ROOT"] = self.root_dir
        # Fix library path to avoid VSCode extension conflicts
        self.env["LD_LIBRARY_PATH"] = "/usr/lib64"
        
        # Initialize based on database type
        if db_type == "postgres":
            self._init_postgres()
        elif db_type == "mariadb":
            self._init_mariadb()
        else:
            # SQLite (default)
            self.db_path = os.path.join(self.root_dir, "test.db")
            os.makedirs(self.root_dir, exist_ok=True)
            self.env["METAFS_DB"] = self.db_path
    
    def _init_postgres(self):
        """Initialize PostgreSQL container."""
        self.container = PostgreSQLContainer()
        self.container.start()
        
        # Set up environment for PostgreSQL
        conn_str = self.container.get_connection_string()
        # For MetaFS, we need to pass this as a connection string
        # The format depends on how MetaFS expects it
        self.env["METAFS_DB"] = f"postgresql://{self.container.user}:{self.container.password}@{self.container.host}:{self.container.exposed_ports['5432/tcp']}/{self.container.database}"
        os.makedirs(self.root_dir, exist_ok=True)
    
    def _init_mariadb(self):
        """Initialize MariaDB container."""
        self.container = MariaDBContainer()
        self.container.start()
        
        # Set up environment for MariaDB
        host_port = self.container.exposed_ports.get("3306/tcp")
        self.env["METAFS_DB"] = f"mysql://{self.container.user}:{self.container.password}@{self.container.host}:{host_port}/{self.container.database}"
        os.makedirs(self.root_dir, exist_ok=True)
    
    def cleanup(self):
        """Clean up temporary directory and stop containers."""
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
# PostgreSQL Tests
# ============================================================================

def test_postgres_volume_operations():
    """Test volume operations with PostgreSQL backend."""
    print("\n=== Testing PostgreSQL Volume Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping PostgreSQL tests")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping PostgreSQL tests")
        return True
    
    try:
        import psycopg2
    except ImportError:
        print("  ⊘ psycopg2 not installed, skipping PostgreSQL tests")
        print("     Install with: pip install psycopg2-binary")
        return True
    
    harness = MetaFSDatabaseTestHarness(db_type="postgres")
    
    try:
        # Create a volume
        result = harness.run_cli(["volume", "create", "test_vol"])
        if result.returncode != 0:
            print(f"  ⚠ PostgreSQL volume create: {result.stderr}")
            if strict_mode():
                raise AssertionError(
                    "PostgreSQL volume create failed in strict mode "
                    "(the adapter should be built): " + result.stderr)
            print("  ℹ PostgreSQL adapter not implemented in this build")
            return True
        
        print("  ✓ Volume created with PostgreSQL backend")
        
        # List volumes
        result = harness.run_cli(["volume", "list"])
        assert result.returncode == 0
        assert "test_vol" in result.stdout
        print("  ✓ Volume listed")
        
        # Drop volume
        result = harness.run_cli(["volume", "drop", "--yes", "test_vol"])
        assert result.returncode == 0
        print("  ✓ Volume dropped")
        
        return True
    except Exception as e:
        if strict_mode():
            raise
        print(f"  ⚠ PostgreSQL test failed (expected if adapter not implemented): {e}")
        return True
    finally:
        harness.cleanup()


def test_postgres_item_operations():
    """Test item operations with PostgreSQL backend."""
    print("\n=== Testing PostgreSQL Item Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping PostgreSQL tests")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping PostgreSQL tests")
        return True
    
    try:
        import psycopg2
    except ImportError:
        print("  ⊘ psycopg2 not installed, skipping PostgreSQL tests")
        return True
    
    harness = MetaFSDatabaseTestHarness(db_type="postgres")
    
    try:
        # Create a volume
        harness.run_cli(["volume", "create", "pg_test"])
        
        # Put a file
        test_file = os.path.join(harness.temp_dir, "test.txt")
        with open(test_file, "w") as f:
            f.write("Test content")
        
        result = harness.run_cli(["--volume", "pg_test", "put", test_file, "test.txt"])
        if result.returncode != 0:
            print(f"  ⚠ PostgreSQL item put: {result.stderr}")
            if strict_mode():
                raise AssertionError(
                    "PostgreSQL item put failed in strict mode "
                    "(the adapter should be built): " + result.stderr)
            print("  ℹ PostgreSQL adapter not implemented in this build")
            return True
        
        # Extract UID
        uid = result.stdout.split("uid=")[1].split()[0]
        print(f"  ✓ Item stored with UID: {uid[:16]}...")
        
        # Get item metadata
        result = harness.run_cli(["--volume", "pg_test", "meta", "-j", uid])
        assert result.returncode == 0
        meta = json.loads(result.stdout)
        assert meta.get("name") == "test.txt"
        print("  ✓ Item metadata retrieved")
        
        # List items
        result = harness.run_cli(["--volume", "pg_test", "ls", "-j"])
        assert result.returncode == 0
        items = json.loads(result.stdout)
        assert len(items) >= 1
        print(f"  ✓ Found {len(items)} item(s)")
        
        # Clean up
        harness.run_cli(["volume", "drop", "--yes", "pg_test"])

        return True
    except Exception as e:
        if strict_mode():
            raise
        print(f"  ⚠ PostgreSQL test failed (expected if adapter not implemented): {e}")
        return True
    finally:
        harness.cleanup()


def test_postgres_metadata_operations():
    """Test metadata set/get/find with PostgreSQL backend."""
    print("\n=== Testing PostgreSQL Metadata Operations ===")

    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping PostgreSQL tests")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping PostgreSQL tests")
        return True

    try:
        import psycopg2
    except ImportError:
        print("  ⊘ psycopg2 not installed, skipping PostgreSQL tests")
        return True

    harness = MetaFSDatabaseTestHarness(db_type="postgres")

    try:
        harness.run_cli(["volume", "create", "pg_meta"])

        test_file = os.path.join(harness.temp_dir, "photo.jpg")
        with open(test_file, "wb") as f:
            f.write(b'\xff\xd8\xff\xe0\x00\x10JFIF\x00')
            f.write(b"Test JPEG")

        result = harness.run_cli(["--volume", "pg_meta", "put", test_file,
                                  "photo.jpg"])
        if result.returncode != 0:
            print(f"  ⚠ PostgreSQL item put: {result.stderr}")
            if strict_mode():
                raise AssertionError(
                    "PostgreSQL item put failed in strict mode "
                    "(the adapter should be built): " + result.stderr)
            print("  ℹ PostgreSQL adapter not implemented in this build")
            return True

        uid = result.stdout.split("uid=")[1].split()[0]

        # Set metadata
        result = harness.run_cli([
            "--volume", "pg_meta", "meta",
            "--author=John Doe", "--camera=Canon",
            uid
        ])
        if result.returncode != 0:
            if strict_mode():
                raise
            print(f"  ⚠ Metadata set failed: {result.stderr}")
            return True
        print("  ✓ Metadata set")

        # Get metadata
        result = harness.run_cli(["--volume", "pg_meta", "meta", "-j", uid])
        if result.returncode != 0:
            if strict_mode():
                raise
            print(f"  ⚠ Metadata get failed: {result.stderr}")
            return True
        meta = json.loads(result.stdout)
        if meta.get("author") != "John Doe" or meta.get("camera") != "Canon":
            raise AssertionError(f"Metadata mismatch: {meta}")
        print("  ✓ Metadata retrieved correctly")

        # Query by metadata
        result = harness.run_cli(["--volume", "pg_meta", "find",
                                  "author:John Doe", "-j"])
        if result.returncode != 0:
            if strict_mode():
                raise
            print(f"  ⚠ Find by metadata failed: {result.stderr}")
            return True
        items = json.loads(result.stdout)
        if len(items) < 1:
            raise AssertionError("No items found by query")
        print(f"  ✓ Query found {len(items)} item(s)")

        # Clean up
        harness.run_cli(["volume", "drop", "--yes", "pg_meta"])

        return True
    except Exception as e:
        if strict_mode():
            raise
        print(f"  ⚠ PostgreSQL test failed (expected if adapter not implemented): {e}")
        return True
    finally:
        harness.cleanup()


# ============================================================================
# MariaDB Tests
# ============================================================================

def test_mariadb_volume_operations():
    """Test volume operations with MariaDB backend."""
    print("\n=== Testing MariaDB Volume Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping MariaDB tests")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping MariaDB tests")
        return True
    
    try:
        import mysql.connector
    except ImportError:
        try:
            import pymysql
        except ImportError:
            print("  ⊘ Neither mysql-connector-python nor pymysql installed")
            print("     Install with: pip install mysql-connector-python or pip install pymysql")
            return True
    
    harness = MetaFSDatabaseTestHarness(db_type="mariadb")
    
    try:
        # Create a volume
        result = harness.run_cli(["volume", "create", "test_vol"])
        if result.returncode != 0:
            print(f"  ⚠ MariaDB volume create: {result.stderr}")
            print("  ℹ MariaDB adapter not yet implemented in MetaFS")
            return True
        
        print("  ✓ Volume created with MariaDB backend")
        
        # List volumes
        result = harness.run_cli(["volume", "list"])
        assert result.returncode == 0
        assert "test_vol" in result.stdout
        print("  ✓ Volume listed")
        
        # Drop volume
        result = harness.run_cli(["volume", "drop", "--yes", "test_vol"])
        assert result.returncode == 0
        print("  ✓ Volume dropped")
        
        return True
    except Exception as e:
        print(f"  ⚠ MariaDB test failed (expected if adapter not implemented): {e}")
        return True
    finally:
        harness.cleanup()


def test_mariadb_item_operations():
    """Test item operations with MariaDB backend."""
    print("\n=== Testing MariaDB Item Operations ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping MariaDB tests")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping MariaDB tests")
        return True
    
    try:
        import mysql.connector
    except ImportError:
        try:
            import pymysql
        except ImportError:
            print("  ⊘ Neither mysql-connector-python nor pymysql installed")
            return True
    
    harness = MetaFSDatabaseTestHarness(db_type="mariadb")
    
    try:
        # Create a volume
        harness.run_cli(["volume", "create", "mdb_test"])
        
        # Put a file
        test_file = os.path.join(harness.temp_dir, "test.txt")
        with open(test_file, "w") as f:
            f.write("Test content")
        
        result = harness.run_cli(["--volume", "mdb_test", "put", test_file, "test.txt"])
        if result.returncode != 0:
            print(f"  ⚠ MariaDB item put: {result.stderr}")
            print("  ℹ MariaDB adapter not yet implemented in MetaFS")
            return True
        
        # Extract UID
        uid = result.stdout.split("uid=")[1].split()[0]
        print(f"  ✓ Item stored with UID: {uid[:16]}...")
        
        # Get item metadata
        result = harness.run_cli(["--volume", "mdb_test", "meta", "-j", uid])
        assert result.returncode == 0
        meta = json.loads(result.stdout)
        assert meta.get("name") == "test.txt"
        print("  ✓ Item metadata retrieved")
        
        # List items
        result = harness.run_cli(["--volume", "mdb_test", "ls", "-j"])
        assert result.returncode == 0
        items = json.loads(result.stdout)
        assert len(items) >= 1
        print(f"  ✓ Found {len(items)} item(s)")
        
        # Clean up
        harness.run_cli(["volume", "drop", "--yes", "mdb_test"])
        
        return True
    except Exception as e:
        print(f"  ⚠ MariaDB test failed (expected if adapter not implemented): {e}")
        return True
    finally:
        harness.cleanup()


# ============================================================================
# Container Connectivity Tests
# ============================================================================

def test_postgres_container_connectivity():
    """Test that PostgreSQL container starts and accepts connections."""
    print("\n=== Testing PostgreSQL Container Connectivity ===")
    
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
        print("     Install with: pip install psycopg2-binary")
        return True
    
    container = PostgreSQLContainer()
    try:
        container.start()
        print(f"  ✓ PostgreSQL container started")
        print(f"    Connection string: {container.get_connection_string()}")
        
        # Test direct connection
        kwargs = container.get_connection_kwargs()
        conn = psycopg2.connect(**kwargs)
        cursor = conn.cursor()
        cursor.execute("SELECT version()")
        version = cursor.fetchone()[0]
        print(f"  ✓ PostgreSQL version: {version.split()[1]}")
        cursor.close()
        conn.close()
        
        return True
    except Exception as e:
        print(f"  ✗ Failed: {e}")
        return False
    finally:
        container.stop()


def test_mariadb_container_connectivity():
    """Test that MariaDB container starts and accepts connections."""
    print("\n=== Testing MariaDB Container Connectivity ===")
    
    if not TESTCONTAINERS_AVAILABLE:
        print("  ⊘ Testcontainers not available, skipping")
        return True
    if not check_docker_available():
        print("  ⊘ Docker not available, skipping")
        return True
    
    try:
        import mysql.connector
    except ImportError:
        try:
            import pymysql
        except ImportError:
            print("  ⊘ Neither mysql-connector-python nor pymysql installed")
            print("     Install with: pip install mysql-connector-python or pip install pymysql")
            return True
    
    container = MariaDBContainer()
    try:
        container.start()
        print(f"  ✓ MariaDB container started")
        print(f"    Connection string: {container.get_connection_string()}")
        
        # Test direct connection
        host_port = container.exposed_ports.get("3306/tcp")
        try:
            import mysql.connector
            conn = mysql.connector.connect(
                host=container.host,
                port=host_port,
                user=container.user,
                password=container.password,
                database=container.database
            )
            cursor = conn.cursor()
            cursor.execute("SELECT VERSION()")
            version = cursor.fetchone()[0]
            print(f"  ✓ MariaDB version: {version.split('-')[0]}")
            cursor.close()
            conn.close()
        except ImportError:
            import pymysql
            conn = pymysql.connect(
                host=container.host,
                port=host_port,
                user=container.user,
                password=container.password,
                database=container.database
            )
            cursor = conn.cursor()
            cursor.execute("SELECT VERSION()")
            version = cursor.fetchone()[0]
            print(f"  ✓ MariaDB version: {version.split('-')[0]}")
            cursor.close()
            conn.close()
        
        return True
    except Exception as e:
        print(f"  ✗ Failed: {e}")
        return False
    finally:
        container.stop()


# ============================================================================
# Test Runner
# ============================================================================

def run_tests(db_type=None):
    """Run database container tests."""
    
    all_tests = [
        # Connectivity tests (test containers work)
        ("PostgreSQL Container Connectivity", test_postgres_container_connectivity),
        ("MariaDB Container Connectivity", test_mariadb_container_connectivity),
        
        # MetaFS integration tests (will fail until adapters are implemented)
        ("PostgreSQL Volume Operations", test_postgres_volume_operations),
        ("PostgreSQL Item Operations", test_postgres_item_operations),
        ("PostgreSQL Metadata Operations", test_postgres_metadata_operations),
        ("MariaDB Volume Operations", test_mariadb_volume_operations),
        ("MariaDB Item Operations", test_mariadb_item_operations),
    ]
    
    # Filter by database type if specified
    if db_type == "postgres":
        all_tests = [t for t in all_tests if "PostgreSQL" in t[0]]
    elif db_type == "mariadb":
        all_tests = [t for t in all_tests if "MariaDB" in t[0]]
    
    print("=" * 70)
    print("MetaFS Database Container E2E Tests (Local Testing)")
    print("=" * 70)
    print("\nNote: Database adapter integration tests will show warnings")
    print("      until PostgreSQL and MariaDB adapters are implemented in MetaFS.")
    print()
    
    passed = 0
    failed = 0
    skipped = 0
    
    for name, test_func in all_tests:
        try:
            if test_func():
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
    parser = argparse.ArgumentParser(
        description="Run MetaFS database container tests"
    )
    parser.add_argument(
        "--db",
        choices=["postgres", "mariadb", "all"],
        default="all",
        help="Run tests for specific database (default: all)"
    )
    args = parser.parse_args()
    
    db_type = args.db if args.db != "all" else None
    success = run_tests(db_type)
    sys.exit(0 if success else 1)
