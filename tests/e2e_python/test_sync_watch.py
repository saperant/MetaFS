#!/usr/bin/env python3
"""
MetaFS E2E Tests - Directory Watcher (`mfs sync -r --watch`)

The watcher keeps a local directory in sync: files added or changed
while it runs are imported after the quiet period, new subdirectories
are watched too, and SIGINT stops it cleanly.
"""

import json
import os
import signal
import subprocess
import sys
import time

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness, get_mfs_cli


def wait_until(cond, timeout=20.0, what=""):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if cond():
            return True
        time.sleep(0.3)
    raise AssertionError(f"timed out waiting for {what}")


def root_items(harness, volume):
    out = harness.run_cli(["--volume", volume, "ls", "-j"]).stdout
    return {j["name"]: j for j in json.loads(out)}


def folder_items(harness, volume, path):
    # folder listing form prints the child names (not item objects)
    out = harness.run_cli(["--volume", volume, "ls", "-j", f"{path}/"]).stdout
    return set(json.loads(out))


def test_sync_watch(harness):
    print("\n=== Testing sync --watch ===")

    volume = "sync_watch_test"
    harness.create_volume(volume)

    src_dir = os.path.join(harness.temp_dir, "watched")
    os.makedirs(src_dir, exist_ok=True)
    with open(os.path.join(src_dir, "seed.txt"), "w") as f:
        f.write("seed content")

    log_path = os.path.join(harness.temp_dir, "watch.log")
    log = open(log_path, "w")
    try:
        cli = get_mfs_cli()
        proc = subprocess.Popen(
            [cli, "--volume", volume, "sync", "-r",
             "--watch", "--quiet=300", src_dir],
            env=harness.env, stdin=subprocess.DEVNULL,
            stdout=log, stderr=subprocess.STDOUT,
        )

        # initial import of the seed file
        wait_until(lambda: "seed.txt" in root_items(harness, volume),
                   what="initial import of seed.txt")

        # a new file is imported after the quiet period
        with open(os.path.join(src_dir, "added.txt"), "w") as f:
            f.write("added later")
        wait_until(lambda: "added.txt" in root_items(harness, volume),
                   what="import of added.txt")

        # a changed file is re-imported (size differs, so it is visible)
        with open(os.path.join(src_dir, "added.txt"), "w") as f:
            f.write("changed content, longer now")
        wait_until(
            lambda: root_items(harness, volume)
                    .get("added.txt", {}).get("size", 0) > 12,
            what="re-import of changed added.txt")

        # a new subdirectory with a file is watched and imported
        os.makedirs(os.path.join(src_dir, "sub"), exist_ok=True)
        with open(os.path.join(src_dir, "sub", "nested.txt"), "w") as f:
            f.write("nested file")
        wait_until(lambda: "sub" in root_items(harness, volume),
                   what="import of sub folder")
        wait_until(lambda: "nested.txt" in folder_items(harness, volume,
                                                       "sub"),
                   what="import of sub/nested.txt")

        # SIGINT stops the watcher cleanly
        proc.send_signal(signal.SIGINT)
        rc = proc.wait(timeout=15)
        assert rc == 0, f"watcher exited with {rc}"

        with open(log_path) as f:
            log_text = f.read()
        assert "watching" in log_text, f"no watch banner: {log_text}"

        print("  ✓ initial import while watch active")
        print("  ✓ new file imported after quiet period")
        print("  ✓ changed file re-imported")
        print("  ✓ new subdirectory watched")
        print("  ✓ SIGINT stops cleanly")
        print("✓ sync --watch PASSED")
        return True
    finally:
        if proc.poll() is None:
            proc.kill()
        log.close()


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Directory Watcher")
    print("=" * 70)

    harness = MetaFSTestHarness()
    tests = [
        ("sync --watch", test_sync_watch),
    ]

    passed = 0
    failed = 0
    for name, fn in tests:
        try:
            if fn(harness):
                passed += 1
                continue
            print(f"\n✗ {name} FAILED (no assertion raised but no success)")
            failed += 1
        except AssertionError as e:
            print(f"\n✗ {name} FAILED: {e}")
            failed += 1
        except Exception as e:
            print(f"\n✗ {name} INTERRUPTED: {e}")
            failed += 1

    harness.cleanup()

    print("\n" + "=" * 70)
    print(f"Results: {passed} passed, {failed} failed")
    print("=" * 70)

    return failed == 0


if __name__ == "__main__":
    sys.exit(0 if run_tests() else 1)
