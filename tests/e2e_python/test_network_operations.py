#!/usr/bin/env python3
"""
MetaFS E2E Tests - Network Operations
Tests network mode functionality: server/client communication, authentication, remote operations
"""

import os
import sys
import tempfile
import shutil
import subprocess
import json
import time
import signal
import socket

# Add parent directory to path for imports
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


class NetworkTestHarness:
    """Test harness for MetaFS network operations."""
    
    def __init__(self):
        self.temp_dir = tempfile.mkdtemp(prefix="metafs_network_e2e_")
        self.root_dir = os.path.join(self.temp_dir, "metafs_root")
        self.db_path = os.path.join(self.root_dir, "test.db")
        os.makedirs(self.root_dir, exist_ok=True)
        
        # Find binaries
        self.mfs_cli = self._find_binary("mfs")
        self.server_bin = self._find_binary("metafs-server")
        
        # Environment variables
        self.env = os.environ.copy()
        self.env["METAFS_ROOT"] = self.root_dir
        self.env["METAFS_DB"] = self.db_path
        self.env["LD_LIBRARY_PATH"] = "/usr/lib64"
        
        # Server state
        self.server_process = None
        self.server_port = 21080
        self.server_host = "127.0.0.1"
        # Session token of the bootstrap admin (network mode requires
        # a token for everything except auth.register/login)
        self.token = None
    
    def _find_binary(self, name):
        """Find a MetaFS binary."""
        build_dir = os.path.join(os.path.dirname(__file__), "..", "..", "build")
        paths = [
            os.path.join(build_dir, name),
            os.path.join(build_dir, "src", name),
            os.path.join(build_dir, "src", "bin", name),
            "/usr/local/bin/" + name,
            "/usr/bin/" + name,
        ]
        for path in paths:
            if os.path.exists(path) and os.access(path, os.X_OK):
                return path
        raise FileNotFoundError(f"Binary {name} not found. Searched: {paths}")
    
    def cleanup(self):
        """Clean up temporary directory and stop server."""
        self.stop_server()
        if os.path.exists(self.temp_dir):
            shutil.rmtree(self.temp_dir, ignore_errors=True)
    
    def start_server(self, timeout=5):
        """Start the metafs-server."""
        if self.server_process is not None:
            return True
        
        cmd = [
            self.server_bin,
            "--bind", self.server_host,
            "--port", str(self.server_port),
            "--root", self.root_dir,
            "--db", self.db_path
        ]
        
        try:
            self.server_process = subprocess.Popen(
                cmd,
                env=self.env,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True
            )
            
            # Wait for server to start
            start_time = time.time()
            while time.time() - start_time < timeout:
                if self._is_port_open(self.server_host, self.server_port):
                    return True
                time.sleep(0.1)
            
            # Check if process is still running
            if self.server_process.poll() is not None:
                _, stderr = self.server_process.communicate()
                raise RuntimeError(f"Server failed to start: {stderr}")
            
            raise TimeoutError("Server did not start within timeout")
            
        except Exception as e:
            self.stop_server()
            raise RuntimeError(f"Failed to start server: {e}")
    
    def _is_port_open(self, host, port, timeout=1):
        """Check if a port is open."""
        try:
            with socket.create_connection((host, port), timeout=timeout):
                return True
        except (socket.timeout, ConnectionRefusedError, OSError):
            return False
    
    def stop_server(self):
        """Stop the metafs-server."""
        if self.server_process is None:
            return
        
        try:
            # Try graceful shutdown first
            self.server_process.terminate()
            self.server_process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            # Force kill if graceful shutdown fails
            self.server_process.kill()
            self.server_process.wait()
        except Exception:
            pass
        finally:
            self.server_process = None
    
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
    
    def ensure_auth(self):
        """Register the bootstrap admin and log in; returns the token.

        Network mode is authenticated (security plan): every RPC except
        auth.register/auth.login requires a session token.
        """
        if self.token:
            return self.token
        self.register_user("netadmin", "netpass123", admin=True)
        result = self.login("netadmin", "netpass123")
        output = (result.stdout or "") + (result.stderr or "")
        assert "token:" in output, f"login failed: {output}"
        self.token = output.split("token:")[-1].strip()
        return self.token

    def create_volume(self, name, token=None):
        """Create a volume via network (requires an authenticated user)."""
        if token is None:
            token = self.ensure_auth()
        result = self.run_cli([
            "--remote", f"{self.server_host}:{self.server_port}",
            "--token", token,
            "volume", "create", name
        ], check=False)
        return result.returncode == 0
    
    def register_user(self, username, password, admin=False):
        """Register a user via network."""
        result = self.run_cli([
            "--remote", f"{self.server_host}:{self.server_port}",
            "users", "register", username, password
        ] if not admin else [
            "--remote", f"{self.server_host}:{self.server_port}",
            "users", "register", username, password, "--admin"
        ], check=False)
        return result
    
    def login(self, username, password):
        """Login and get a token via network."""
        result = self.run_cli([
            "--remote", f"{self.server_host}:{self.server_port}",
            "login", username
        ], check=False, input_data=password + "\n")
        return result
    
    def put_file(self, volume, src_path, dest_name, parent_uid="0", token=None):
        """Put a file via network."""
        args = [
            "--remote", f"{self.server_host}:{self.server_port}",
            "--volume", volume,
            "put", src_path, dest_name
        ]
        if parent_uid != "0":
            args.extend(["--parent", parent_uid])
        if token:
            args.extend(["--token", token])
        result = self.run_cli(args, check=False)
        return result
    
    def list_items(self, volume, parent_uid="0", token=None):
        """List items via network."""
        args = [
            "--remote", f"{self.server_host}:{self.server_port}",
            "--volume", volume,
            "ls", "-j"
        ]
        if parent_uid != "0":
            args.append(parent_uid)
        if token:
            args.extend(["--token", token])
        result = self.run_cli(args, check=False)
        return result


def test_network_server_startup(harness):
    """Test that the server starts and responds on the configured port."""
    print("Testing server startup...")
    try:
        harness.start_server()
        assert harness._is_port_open(harness.server_host, harness.server_port), \
            "Server port is not open"
        print("✓ Server started successfully")
        return True
    except Exception as e:
        print(f"✗ Server startup failed: {e}")
        return False


def test_network_volume_operations(harness):
    """Test volume operations over network."""
    print("Testing network volume operations...")
    harness.start_server()
    token = harness.ensure_auth()

    # Create a volume
    result = harness.run_cli([
        "--remote", f"{harness.server_host}:{harness.server_port}",
        "--token", token,
        "volume", "create", "network_test"
    ], check=False)
    assert result.returncode == 0, f"Volume create failed: {result.stderr}"
    print("  ✓ Volume created")

    # List volumes
    result = harness.run_cli([
        "--remote", f"{harness.server_host}:{harness.server_port}",
        "--token", token,
        "volume", "list"
    ], check=False)
    assert result.returncode == 0, f"Volume list failed: {result.stderr}"
    assert "network_test" in result.stdout, "Volume not in list"
    print("  ✓ Volume listed")

    # Get volume info
    result = harness.run_cli([
        "--remote", f"{harness.server_host}:{harness.server_port}",
        "--token", token,
        "volume", "info", "network_test"
    ], check=False)
    assert result.returncode == 0, f"Volume info failed: {result.stderr}"
    info = json.loads(result.stdout)
    assert info.get("name") == "network_test", "Volume info incorrect"
    print("  ✓ Volume info retrieved")
    
    # Drop volume
    result = harness.run_cli([
        "--remote", f"{harness.server_host}:{harness.server_port}",
        "--token", token,
        "volume", "drop", "--yes", "network_test"
    ], check=False)
    assert result.returncode == 0, f"Volume drop failed: {result.stderr}"
    print("  ✓ Volume dropped")
    
    print("✓ Network volume operations passed")
    return True


def test_network_authentication(harness):
    """Test user authentication over network."""
    print("Testing network authentication...")
    harness.start_server()
    
    # Register a user
    result = harness.register_user("testuser", "testpass123")
    assert result.returncode == 0, f"User registration failed: {result.stderr}"
    print("  ✓ User registered")
    
    # Login (will prompt for password via stdin)
    result = harness.login("testuser", "testpass123")
    assert result.returncode == 0, f"Login failed: {result.stderr}"
    output = result.stdout.strip()
    assert "token:" in output, "Token not in output"
    token = output.split("token:")[-1].strip()
    assert len(token) > 0, "Token is empty"
    print(f"  ✓ Login successful, token: {token[:16]}...")
    
    # Verify token (using auth_verify - need to check if this is exposed in CLI)
    # For now, just check we can use the token in subsequent operations
    
    print("✓ Network authentication passed")
    return True


def test_network_file_operations(harness):
    """Test file operations over network."""
    print("Testing network file operations...")
    harness.start_server()

    # Register and login first: the volume must belong to this user
    harness.register_user("fileuser", "filepass123")
    login_result = harness.login("fileuser", "filepass123")
    token_line = login_result.stdout.strip()
    token = token_line.split("token:")[-1].strip()

    # Create a volume as that user
    assert harness.create_volume("file_test", token=token), "Volume create failed"

    # Create a temporary file to upload
    test_file = os.path.join(harness.temp_dir, "test_upload.txt")
    with open(test_file, "w") as f:
        f.write("Hello, MetaFS network!")
    
    # Put file via network
    result = harness.put_file("file_test", test_file, "uploaded.txt", token=token)
    assert result.returncode == 0, f"Put file failed: {result.stderr}"
    print("  ✓ File uploaded via network")
    
    # List items in volume
    result = harness.list_items("file_test", token=token)
    assert result.returncode == 0, f"List items failed: {result.stderr}"
    items = json.loads(result.stdout)
    assert len(items) > 0, "No items in volume"
    assert items[0].get("name") == "uploaded.txt", "Uploaded file not found"
    print("  ✓ File listed via network")
    
    print("✓ Network file operations passed")
    return True


def test_network_parent_flag(harness):
    """Test --parent flag works over network."""
    print("Testing --parent flag over network...")
    harness.start_server()
    
    # Register and login first: the volume must belong to this user
    harness.register_user("parentuser", "parentpass123")
    login_result = harness.login("parentuser", "parentpass123")
    token = login_result.stdout.strip().split("token:")[-1].strip()

    # Create a volume as that user
    assert harness.create_volume("parent_test", token=token), "Volume create failed"

    # Create a folder
    result = harness.run_cli([
        "--remote", f"{harness.server_host}:{harness.server_port}",
        "--volume", "parent_test",
        "--token", token,
        "mkdir", "myfolder"
    ], check=False)
    assert result.returncode == 0, f"Create folder failed: {result.stderr}"
    
    # Get folder UID from listing
    result = harness.list_items("parent_test", token=token)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    folder_uid = None
    for item in items:
        if item.get("name") == "myfolder":
            folder_uid = item.get("uid")
            break
    assert folder_uid is not None, "Folder not found"
    print(f"  ✓ Folder created with UID: {folder_uid}")
    
    # Put a file into the folder using --parent flag
    test_file = os.path.join(harness.temp_dir, "test_parent.txt")
    with open(test_file, "w") as f:
        f.write("File in folder")
    
    result = harness.run_cli([
        "--remote", f"{harness.server_host}:{harness.server_port}",
        "--volume", "parent_test",
        "--token", token,
        "put", test_file, "in_folder.txt",
        "--parent", folder_uid
    ], check=False)
    assert result.returncode == 0, f"Put file with --parent failed: {result.stderr}"
    print("  ✓ File uploaded to folder using --parent flag")
    
    # Verify file is in folder
    result = harness.list_items("parent_test", parent_uid=folder_uid, token=token)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    found = False
    for item in items:
        if item.get("name") == "in_folder.txt":
            found = True
            break
    assert found, "File not found in folder"
    print("  ✓ File found in correct folder")
    
    print("✓ Network --parent flag test passed")
    return True


def test_network_concurrent_operations(harness):
    """Test concurrent operations over network."""
    print("Testing concurrent network operations...")
    harness.start_server()
    
    # Register and login first: the volume must belong to this user
    harness.register_user("concurrentuser", "concurrentpass123")
    login_result = harness.login("concurrentuser", "concurrentpass123")
    token = login_result.stdout.strip().split("token:")[-1].strip()

    # Create a volume as that user
    assert harness.create_volume("concurrent_test", token=token), "Volume create failed"
    
    # Create multiple files concurrently
    processes = []
    for i in range(5):
        test_file = os.path.join(harness.temp_dir, f"concurrent_{i}.txt")
        with open(test_file, "w") as f:
            f.write(f"Content {i}")
        
        p = subprocess.Popen(
            [
                harness.mfs_cli,
                "--remote", f"{harness.server_host}:{harness.server_port}",
                "--volume", "concurrent_test",
                "--token", token,
                "put", test_file, f"file_{i}.txt"
            ],
            env=harness.env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True
        )
        processes.append(p)
    
    # Wait for all to complete
    results = []
    for p in processes:
        try:
            result = p.wait(timeout=30)
            stdout, stderr = p.communicate()
            results.append((result, stdout, stderr))
        except subprocess.TimeoutExpired:
            p.kill()
            results.append((-1, "", "timeout"))
    
    # Check all succeeded
    all_success = all(r[0] == 0 for r in results)
    assert all_success, f"Some concurrent operations failed: {results}"
    print(f"  ✓ {len(processes)} concurrent operations succeeded")
    
    # Verify all files exist
    result = harness.list_items("concurrent_test", token=token)
    assert result.returncode == 0
    items = json.loads(result.stdout)
    assert len(items) >= 5, f"Expected 5+ files, got {len(items)}"
    print(f"  ✓ All {len(items)} files present")
    
    print("✓ Concurrent network operations passed")
    return True


def run_tests():
    """Run all network e2e tests."""
    tests = [
        ("Network Server Startup", test_network_server_startup),
        ("Network Volume Operations", test_network_volume_operations),
        ("Network Authentication", test_network_authentication),
        ("Network File Operations", test_network_file_operations),
        ("Network Parent Flag", test_network_parent_flag),
        ("Network Concurrent Operations", test_network_concurrent_operations),
    ]
    
    print("=" * 60)
    print("MetaFS Network E2E Tests")
    print("=" * 60)
    
    harness = NetworkTestHarness()
    passed = 0
    failed = 0
    
    try:
        for name, test_func in tests:
            print(f"\n--- {name} ---")
            try:
                if test_func(harness):
                    passed += 1
                else:
                    failed += 1
                    print(f"✗ {name} FAILED")
            except Exception as e:
                failed += 1
                print(f"✗ {name} FAILED with exception: {e}")
                import traceback
                traceback.print_exc()
    finally:
        harness.cleanup()
    
    print("\n" + "=" * 60)
    print(f"Results: {passed} passed, {failed} failed")
    print("=" * 60)
    
    return failed == 0


if __name__ == "__main__":
    success = run_tests()
    sys.exit(0 if success else 1)
