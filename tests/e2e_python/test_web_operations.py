#!/usr/bin/env python3
"""
MetaFS E2E Tests - Web Server Operations
Tests web server functionality: HTTP endpoints, JWT authentication, REST API
"""

import os
import sys
import tempfile
import shutil
import subprocess
import json
import time
import socket
import urllib.request
import urllib.error

# Add parent directory to path for imports
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


class WebTestHarness:
    """Test harness for MetaFS web server operations."""
    
    def __init__(self):
        self.temp_dir = tempfile.mkdtemp(prefix="metafs_web_e2e_")
        self.root_dir = os.path.join(self.temp_dir, "metafs_root")
        self.db_path = os.path.join(self.root_dir, "test.db")
        os.makedirs(self.root_dir, exist_ok=True)
        
        # Find binaries
        self.web_bin = self._find_binary("metafs-web")
        
        # Environment variables
        self.env = os.environ.copy()
        self.env["METAFS_ROOT"] = self.root_dir
        self.env["METAFS_DB"] = self.db_path
        self.env["LD_LIBRARY_PATH"] = "/usr/lib64"
        
        # Server state
        self.server_process = None
        self.server_port = 21081
        self.server_host = "127.0.0.1"
        self.base_url = f"http://{self.server_host}:{self.server_port}"
    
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
        """Start the metafs-web server."""
        if self.server_process is not None:
            return True
        
        cmd = [
            self.web_bin,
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
                raise RuntimeError(f"Web server failed to start: {stderr}")
            
            raise TimeoutError("Web server did not start within timeout")
            
        except Exception as e:
            self.stop_server()
            raise RuntimeError(f"Failed to start web server: {e}")
    
    def _is_port_open(self, host, port, timeout=1):
        """Check if a port is open."""
        try:
            with socket.create_connection((host, port), timeout=timeout):
                return True
        except (socket.timeout, ConnectionRefusedError, OSError):
            return False
    
    def stop_server(self):
        """Stop the metafs-web server."""
        if self.server_process is None:
            return
        
        try:
            self.server_process.terminate()
            self.server_process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.server_process.kill()
            self.server_process.wait()
        except Exception:
            pass
        finally:
            self.server_process = None
    
    def http_get(self, path, headers=None):
        """Send HTTP GET request."""
        url = f"{self.base_url}{path}"
        req = urllib.request.Request(url, headers=headers or {})
        try:
            with urllib.request.urlopen(req, timeout=30) as response:
                return {
                    "status": response.status,
                    "body": response.read().decode('utf-8'),
                    "headers": dict(response.headers)
                }
        except urllib.error.HTTPError as e:
            return {
                "status": e.code,
                "body": e.read().decode('utf-8'),
                "headers": dict(e.headers)
            }
        except Exception as e:
            return {
                "status": 0,
                "body": str(e),
                "headers": {}
            }
    
    def http_post(self, path, data=None, headers=None):
        """Send HTTP POST request."""
        url = f"{self.base_url}{path}"
        body = json.dumps(data).encode('utf-8') if data else b''
        req_headers = headers or {}
        req_headers['Content-Type'] = 'application/json'
        req = urllib.request.Request(
            url,
            data=body,
            headers=req_headers,
            method='POST'
        )
        try:
            with urllib.request.urlopen(req, timeout=30) as response:
                return {
                    "status": response.status,
                    "body": response.read().decode('utf-8'),
                    "headers": dict(response.headers)
                }
        except urllib.error.HTTPError as e:
            return {
                "status": e.code,
                "body": e.read().decode('utf-8'),
                "headers": dict(e.headers)
            }
        except Exception as e:
            return {
                "status": 0,
                "body": str(e),
                "headers": {}
            }


def test_web_server_startup(harness):
    """Test that the web server starts and responds on the configured port."""
    print("Testing web server startup...")
    try:
        harness.start_server()
        assert harness._is_port_open(harness.server_host, harness.server_port), \
            "Web server port is not open"
        print("✓ Web server started successfully")
        return True
    except Exception as e:
        print(f"✗ Web server startup failed: {e}")
        return False


def test_web_volumes_endpoint(harness):
    """Test GET / endpoint for listing volumes."""
    print("Testing web volumes endpoint...")
    harness.start_server()

    # GET / requires a JWT (security plan §1: all routes except /auth/*
    # and /ui are authenticated) — register and log in first
    harness.http_post("/auth/register", {
        "username": "voluser",
        "password": "volpass123"
    })
    response = harness.http_post("/auth/login", {
        "username": "voluser",
        "password": "volpass123"
    })
    token = json.loads(response["body"])["token"]

    # GET / should list volumes
    response = harness.http_get("/", headers={"Authorization": f"Bearer {token}"})
    assert response["status"] == 200, f"Expected 200, got {response['status']}"

    body = json.loads(response["body"])
    assert body.get("status") == 0, f"Expected status 0, got {body.get('status')}"
    assert "results" in body, "Missing 'results' in response"
    print(f"  ✓ GET / returned: {body}")

    print("✓ Web volumes endpoint passed")
    return True


def test_web_auth_register(harness):
    """Test POST /auth/register endpoint."""
    print("Testing web auth register...")
    harness.start_server()
    
    # Register a new user
    data = {
        "username": "webuser",
        "password": "webpass123"
    }
    response = harness.http_post("/auth/register", data)
    assert response["status"] == 200, f"Expected 200, got {response['status']}: {response['body']}"
    
    body = json.loads(response["body"])
    assert body.get("status") == 0, f"Expected status 0, got {body.get('status')}"
    print(f"  ✓ User registered successfully")
    
    print("✓ Web auth register passed")
    return True


def test_web_auth_login(harness):
    """Test POST /auth/login endpoint and JWT token."""
    print("Testing web auth login...")
    harness.start_server()
    
    # First register a user
    data = {
        "username": "loginuser",
        "password": "loginpass123"
    }
    response = harness.http_post("/auth/register", data)
    assert response["status"] == 200
    
    # Now login
    response = harness.http_post("/auth/login", {
        "username": "loginuser",
        "password": "loginpass123"
    })
    assert response["status"] == 200, f"Expected 200, got {response['status']}: {response['body']}"
    
    body = json.loads(response["body"])
    assert body.get("status") == 0, f"Expected status 0, got {body.get('status')}"
    assert "token" in body, "Missing 'token' in response"
    token = body["token"]
    assert len(token) > 0, "Token is empty"
    assert "username" in body, "Missing 'username' in response"
    print(f"  ✓ Login successful, token: {token[:16]}...")
    print(f"  ✓ Response: {body}")
    
    print("✓ Web auth login passed")
    return True


def test_web_create_volume(harness):
    """Test creating a volume via web server."""
    print("Testing web volume creation...")
    harness.start_server()
    
    # First register and login
    harness.http_post("/auth/register", {
        "username": "voluser",
        "password": "volpass123"
    })
    response = harness.http_post("/auth/login", {
        "username": "voluser",
        "password": "volpass123"
    })
    body = json.loads(response["body"])
    token = body["token"]
    
    # Create a volume (need to use CLI or direct Access API since web doesn't expose volume create)
    # For now, we'll use the CLI to create a volume, then verify via web
    from test_cli_operations import MetaFSTestHarness
    cli_harness = MetaFSTestHarness()
    cli_harness.root_dir = harness.root_dir
    cli_harness.db_path = harness.db_path
    cli_harness.env = harness.env
    
    try:
        cli_harness.create_volume("web_test_vol")
        
        # Now list via web
        auth_header = f"Bearer {token}"
        response = harness.http_get("/web_test_vol", headers={"Authorization": auth_header})
        assert response["status"] == 200, f"Expected 200, got {response['status']}: {response['body']}"
        print(f"  ✓ Volume accessed via web: {response['body']}")
        
    finally:
        cli_harness.cleanup()
    
    print("✓ Web volume creation test passed")
    return True


def test_web_items_endpoint(harness):
    """Test GET /{volume}/items endpoint."""
    print("Testing web items endpoint...")
    harness.start_server()
    
    # First register and login
    harness.http_post("/auth/register", {
        "username": "itemsuser",
        "password": "itemspass123"
    })
    response = harness.http_post("/auth/login", {
        "username": "itemsuser",
        "password": "itemspass123"
    })
    body = json.loads(response["body"])
    token = body["token"]
    auth_header = f"Bearer {token}"
    
    # Create a volume and add a file via CLI
    from test_cli_operations import MetaFSTestHarness
    cli_harness = MetaFSTestHarness()
    cli_harness.root_dir = harness.root_dir
    cli_harness.db_path = harness.db_path
    cli_harness.env = harness.env
    
    try:
        cli_harness.create_volume("items_vol")
        
        # Add a file
        test_file = os.path.join(harness.temp_dir, "test_items.txt")
        with open(test_file, "w") as f:
            f.write("Test content for web")
        
        cli_harness.put_file("items_vol", test_file, "test_items.txt")
        
        # List items via web
        response = harness.http_get("/items_vol/items", headers={"Authorization": auth_header})
        assert response["status"] == 200, f"Expected 200, got {response['status']}: {response['body']}"
        
        body = json.loads(response["body"])
        assert body.get("status") == 0, f"Expected status 0, got {body.get('status')}"
        assert "results" in body, "Missing 'results' in response"
        print(f"  ✓ Items endpoint returned: {json.dumps(body, indent=2)}")
        
    finally:
        cli_harness.cleanup()
    
    print("✓ Web items endpoint passed")
    return True


def test_web_find_filter(harness):
    """Test filtering items via web server."""
    print("Testing web find filter...")
    harness.start_server()
    
    # First register and login
    harness.http_post("/auth/register", {
        "username": "finduser",
        "password": "findpass123"
    })
    response = harness.http_post("/auth/login", {
        "username": "finduser",
        "password": "findpass123"
    })
    body = json.loads(response["body"])
    token = body["token"]
    auth_header = f"Bearer {token}"
    
    # Create a volume and add files via CLI
    from test_cli_operations import MetaFSTestHarness
    cli_harness = MetaFSTestHarness()
    cli_harness.root_dir = harness.root_dir
    cli_harness.db_path = harness.db_path
    cli_harness.env = harness.env
    
    try:
        cli_harness.create_volume("find_vol")
        
        # Add files with different metadata
        for i in range(3):
            test_file = os.path.join(harness.temp_dir, f"find_test_{i}.txt")
            with open(test_file, "w") as f:
                f.write(f"Content {i}")
            cli_harness.put_file("find_vol", test_file, f"find_test_{i}.txt")
        
        # Query via web with find filter
        # URL encode the JSON filter
        import urllib.parse
        filter_json = {"find": {"name": "find_test_1.txt"}}
        filter_str = json.dumps(filter_json)
        encoded_filter = urllib.parse.quote(filter_str)
        
        response = harness.http_get(
            f"/find_vol/items?{encoded_filter}",
            headers={"Authorization": auth_header}
        )
        assert response["status"] == 200, f"Expected 200, got {response['status']}: {response['body']}"
        
        body = json.loads(response["body"])
        assert body.get("status") == 0, f"Expected status 0, got {body.get('status')}"
        results = body.get("results", [])
        # Should find at least one matching file
        assert len(results) > 0, "No results found"
        print(f"  ✓ Find filter returned {len(results)} result(s)")
        
    finally:
        cli_harness.cleanup()
    
    print("✓ Web find filter passed")
    return True


def test_web_unauthorized_access(harness):
    """Test that unauthenticated access to protected endpoints is denied."""
    print("Testing web unauthorized access...")
    harness.start_server()
    
    # Try to access a volume endpoint without auth
    response = harness.http_get("/some_volume")
    assert response["status"] == 401, f"Expected 401, got {response['status']}"
    print(f"  ✓ Unauthorized access denied with status 401")
    
    # Try to access items without auth
    response = harness.http_get("/some_volume/items")
    assert response["status"] == 401, f"Expected 401, got {response['status']}"
    print(f"  ✓ Unauthorized items access denied")
    
    # Auth endpoints should work without auth header
    response = harness.http_post("/auth/register", {
        "username": "unauth_test_user",
        "password": "unauth_test_pass"
    })
    assert response["status"] == 200, f"Auth register should work: {response['status']}"
    print(f"  ✓ Auth endpoints accessible without prior auth")
    
    print("✓ Web unauthorized access test passed")
    return True


def test_web_tag_view_endpoints(harness):
    """Tag views over REST (US-20): /{vol}/tags, /{vol}/tags/{tag}
    and /{vol}/tree/{path} resolve the same views as the FUSE mount."""
    print("Testing web tag view endpoints...")
    harness.start_server()

    harness.http_post("/auth/register", {
        "username": "viewuser",
        "password": "viewpass123"
    })
    response = harness.http_post("/auth/login", {
        "username": "viewuser",
        "password": "viewpass123"
    })
    token = json.loads(response["body"])["token"]
    auth_header = f"Bearer {token}"

    from test_cli_operations import MetaFSTestHarness
    cli_harness = MetaFSTestHarness()
    cli_harness.root_dir = harness.root_dir
    cli_harness.db_path = harness.db_path
    cli_harness.env = harness.env

    try:
        cli_harness.create_volume("view_vol")

        song = os.path.join(harness.temp_dir, "view_song.mp3")
        with open(song, "w") as f:
            f.write("party song")
        cli_harness.put_file("view_vol", song, "song.mp3")
        result = cli_harness.run_cli(
            ["--volume", "view_vol", "find", "name:song.mp3", "-j"],
            check=False)
        uid = json.loads(result.stdout)[0]["uid"]
        cli_harness.run_cli(
            ["--volume", "view_vol", "tag", "+party", uid], check=False)

        cfg = os.path.join(harness.temp_dir, "views.json")
        with open(cfg, "w") as f:
            f.write('{"party": "PartyStuff"}')
        cli_harness.put_file("view_vol", cfg, ".tagviews.json")

        # the .tags tree
        response = harness.http_get("/view_vol/tags",
                                    headers={"Authorization": auth_header})
        assert response["status"] == 200, response["body"]
        body = json.loads(response["body"])
        names = [e["name"] for e in body["entries"]]
        assert "party" in names, body

        # the tagged items
        response = harness.http_get("/view_vol/tags/party",
                                    headers={"Authorization": auth_header})
        body = json.loads(response["body"])
        entries = body["entries"]
        assert any(e["name"] == "song.mp3" and e.get("uid") == uid
                   for e in entries), body

        # a configured view path
        response = harness.http_get("/view_vol/tree/PartyStuff",
                                    headers={"Authorization": auth_header})
        body = json.loads(response["body"])
        assert any(e["name"] == "song.mp3" for e in body["entries"]), body

        # the root listing includes the virtual entries
        response = harness.http_get("/view_vol/tree",
                                    headers={"Authorization": auth_header})
        body = json.loads(response["body"])
        names = [e["name"] for e in body["entries"]]
        assert ".tags" in names and "PartyStuff" in names, body

        # and a missing path is a clean 404
        response = harness.http_get("/view_vol/tags/nosuch",
                                    headers={"Authorization": auth_header})
        assert response["status"] == 404, response["body"]

        print("  ✓ tag view endpoints passed")
        return True
    finally:
        cli_harness.cleanup()


def test_web_datasets_endpoint(harness):
    """Test GET /{volume}/ endpoint for datasets."""
    print("Testing web datasets endpoint...")
    harness.start_server()
    
    # First register and login
    harness.http_post("/auth/register", {
        "username": "datasetuser",
        "password": "datasetpass123"
    })
    response = harness.http_post("/auth/login", {
        "username": "datasetuser",
        "password": "datasetpass123"
    })
    body = json.loads(response["body"])
    token = body["token"]
    auth_header = f"Bearer {token}"
    
    # Create a volume via CLI
    from test_cli_operations import MetaFSTestHarness
    cli_harness = MetaFSTestHarness()
    cli_harness.root_dir = harness.root_dir
    cli_harness.db_path = harness.db_path
    cli_harness.env = harness.env
    
    try:
        cli_harness.create_volume("dataset_vol")
        
        # Get datasets via web
        response = harness.http_get("/dataset_vol/", headers={"Authorization": auth_header})
        assert response["status"] == 200, f"Expected 200, got {response['status']}: {response['body']}"
        
        body = json.loads(response["body"])
        assert body.get("status") == 0, f"Expected status 0, got {body.get('status')}"
        assert "results" in body, "Missing 'results' in response"
        datasets = body.get("results", [])
        assert "items" in datasets, "Expected 'items' in datasets"
        assert "fs" in datasets, "Expected 'fs' in datasets"
        print(f"  ✓ Datasets endpoint returned: {datasets}")
        
    finally:
        cli_harness.cleanup()
    
    print("✓ Web datasets endpoint passed")
    return True


def run_tests():
    """Run all web e2e tests."""
    tests = [
        ("Web Server Startup", test_web_server_startup),
        ("Web Volumes Endpoint", test_web_volumes_endpoint),
        ("Web Auth Register", test_web_auth_register),
        ("Web Auth Login", test_web_auth_login),
        ("Web Create Volume", test_web_create_volume),
        ("Web Items Endpoint", test_web_items_endpoint),
        ("Web Find Filter", test_web_find_filter),
        ("Web Unauthorized Access", test_web_unauthorized_access),
        ("Web Datasets Endpoint", test_web_datasets_endpoint),
        ("Web Tag View Endpoints", test_web_tag_view_endpoints),
    ]
    
    print("=" * 60)
    print("MetaFS Web Server E2E Tests")
    print("=" * 60)
    
    harness = WebTestHarness()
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
