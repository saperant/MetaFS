#!/usr/bin/env python3
"""
MetaFS E2E Tests - Backup & Recovery Workflow (personas P5/P7)

Exercises the backup-conscious user stories (see user_stories.md):
  US-39  portable offline backup (marc archive with metadata)
  US-40  integrity check after restore (fsck hash)
  US-45  two-machine delta sync (sync -r from either side converges)
  US-46  dedup across clients (same file from both machines)
  US-47  verify after a crash (fsck passes on a healthy volume)
  US-48  know your footprint (fsinfo, quota)

No external dependencies: CLI-only, single user, local mode.
"""

import os
import sys
import json

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness


def write_file(path, content):
    with open(path, "w") as f:
        f.write(content)


def bump_mtime(path, delta=2):
    """Move a file's mtime well past the present (delta sync compares
    at second granularity)."""
    t = int(os.path.getmtime(path)) + delta
    os.utime(path, (t, t))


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
    """The full metadata of the live item with this name, or {}."""
    result = harness.run_cli(
        ["--volume", volume, "find", "name:" + name, "-j"], check=False)
    for item in json.loads(result.stdout):
        if item.get("name") == name:
            return item
    return {}


def versions(harness, volume, names):
    """Snapshot of the version numbers of the named items."""
    out = {}
    for name in names:
        out[name] = item_json(harness, volume, name).get("version")
    return out


# =============================================================================
# US-39: portable offline backup
# =============================================================================

def test_us39_portable_backup(harness):
    """marc carries files and folders with all their metadata; the
    archive restores into a fresh volume."""
    volume = "bkvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "client")
    os.makedirs(os.path.join(work, "contracts"), exist_ok=True)
    write_file(os.path.join(work, "contracts", "deal.txt"),
               "the deal, verbatim\n" * 100)  # compressible
    write_file(os.path.join(work, "notes.txt"), "client notes")
    harness.run_cli(["--volume", volume, "mkdir", "client"])
    client_uid = json.loads(harness.run_cli(
        ["--volume", volume, "find", "name:client", "-j"],
        check=False).stdout)[0]["uid"]
    contracts_uid = None
    harness.put_file(volume, os.path.join(work, "notes.txt"), "notes.txt",
                     client_uid)
    harness.run_cli(["--volume", volume, "mkdir", "contracts", client_uid])
    result = harness.run_cli(
        ["--volume", volume, "find", "name:contracts", "-j"], check=False)
    contracts_uid = json.loads(result.stdout)[0]["uid"]
    harness.put_file(volume, os.path.join(work, "contracts", "deal.txt"),
                     "deal.txt", contracts_uid)

    deal_uid = find_uid(harness, volume, "deal.txt")
    notes_uid = find_uid(harness, volume, "notes.txt")
    assert deal_uid and notes_uid
    harness.run_cli(["--volume", volume, "tag", "+clientA", deal_uid])
    harness.run_cli(["--volume", volume, "meta", "--priority=high",
                     deal_uid])

    # the archive is a single portable compressed file outside the
    # volume (marc cz, US-39): the MARCZ magic and a size well below
    # the carried content prove compression is really applied
    archive = os.path.join(harness.temp_dir, "client.marc")
    result = harness.run_cli(
        ["--volume", volume, "marc", "cz", archive, client_uid],
        check=False)
    assert result.returncode == 0, result.stderr
    assert os.path.isfile(archive), "archive file not written"
    with open(archive, "rb") as f:
        assert f.read(6) == b"MARCZ\n", "archive is not compressed"
    assert os.path.getsize(archive) < 100 * len("the deal, verbatim\n"), \
        "compressed archive is not smaller than the raw content"

    # the table of contents lists what the archive carries
    result = harness.run_cli(
        ["--volume", volume, "marc", "t", archive], check=False)
    toc = json.loads(result.stdout)
    toc_names = {e.get("name") for e in toc}
    assert {"client", "contracts", "deal.txt", "notes.txt"} <= toc_names, \
        f"toc incomplete: {toc_names}"

    # restore into a fresh volume: content, tags and metadata survive
    assert harness.create_volume("restored")
    result = harness.run_cli(
        ["--volume", "restored", "marc", "x", archive], check=False)
    assert result.returncode == 0, result.stderr
    report = json.loads(result.stdout)
    assert report.get("errors") == [], report
    assert report.get("extracted", 0) >= 2, report

    restored_deal = find_uid(harness, "restored", "deal.txt")
    assert restored_deal, "deal.txt not restored"
    dst = os.path.join(harness.temp_dir, "deal-out.txt")
    harness.get_file("restored", restored_deal, dst)
    with open(dst) as f:
        assert f.read() == "the deal, verbatim\n" * 100

    result = harness.run_cli(
        ["--volume", "restored", "find", "tag:clientA"], check=False)
    assert "deal.txt" in result.stdout, "tags did not survive the archive"
    meta = item_json(harness, "restored", "deal.txt")
    assert meta.get("priority") == "high", \
        f"custom metadata did not survive: {meta}"


# =============================================================================
# US-40: integrity check after restore
# =============================================================================

def test_us40_integrity_after_restore(harness):
    """fsck verifies the restored volume before the originals are
    deleted: every pass reports zero errors."""
    volume = "integvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "integwork")
    os.makedirs(work, exist_ok=True)
    write_file(os.path.join(work, "scan.txt"), "scanned letters")
    write_file(os.path.join(work, "photo.txt"), "photo bytes")
    harness.put_file(volume, os.path.join(work, "scan.txt"), "scan.txt")
    harness.put_file(volume, os.path.join(work, "photo.txt"), "photo.txt")
    uids = [find_uid(harness, volume, "scan.txt"),
            find_uid(harness, volume, "photo.txt")]
    assert all(uids)

    archive = os.path.join(harness.temp_dir, "integ.marc")
    harness.run_cli(["--volume", volume, "marc", "c", archive] + uids)
    assert harness.create_volume("integrestored")
    harness.run_cli(["--volume", "integrestored", "marc", "x", archive])

    # every pass comes back clean on the freshly restored volume
    for passes in ([], ["data"], ["metadata"], ["hash"], ["orphan"]):
        args = ["--volume", "integrestored", "fsck"]
        if passes:
            args += passes
        result = harness.run_cli(args, check=False)
        assert result.returncode == 0, result.stderr
        report = json.loads(result.stdout)
        assert report.get("error_count", -1) == 0, \
            f"fsck {' '.join(passes)} found errors: {report}"


# =============================================================================
# US-45 + US-46: two-machine sync with cross-client dedup
# =============================================================================

def test_us45_us46_two_machine_sync(harness):
    """Laptop and desktop both sync into the volume: changes from
    either side are stored, a no-op sync from the same machine skips
    everything, and the same file coming from both machines stays a
    single item. Concurrent edits follow last-writer-wins (documented;
    conflict reporting is deferred — see docs/plans/milestones.md)."""
    volume = "syncvol"
    assert harness.create_volume(volume)

    laptop = os.path.join(harness.temp_dir, "laptop")
    desktop = os.path.join(harness.temp_dir, "desktop")
    os.makedirs(laptop, exist_ok=True)
    os.makedirs(desktop, exist_ok=True)
    write_file(os.path.join(laptop, "report.txt"), "report v1")
    write_file(os.path.join(laptop, "logo.txt"), "logo bytes")

    # laptop syncs first: both files stored
    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", laptop], check=False)
    assert "synced 2 file(s)" in result.stdout, result.stdout
    report_uid = find_uid(harness, volume, "report.txt")
    logo_uid = find_uid(harness, volume, "logo.txt")
    assert report_uid and logo_uid

    # edit on the laptop: only the changed file is re-stored. The uid
    # is the content hash, so the new revision gets a new uid and the
    # old one stays recoverable in the version chain
    write_file(os.path.join(laptop, "report.txt"), "report v2")
    bump_mtime(os.path.join(laptop, "report.txt"))
    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", laptop], check=False)
    assert "synced 1 file(s), 1 skipped" in result.stdout, result.stdout
    report_uid = find_uid(harness, volume, "report.txt")
    assert report_uid, "edited report not stored"

    # a no-op sync from the same machine skips everything and leaves
    # the stored items alone (versions unchanged)
    before = versions(harness, volume, ["report.txt", "logo.txt"])
    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", laptop], check=False)
    assert "synced 0 file(s), 2 skipped" in result.stdout, result.stdout
    after = versions(harness, volume, ["report.txt", "logo.txt"])
    assert before == after, \
        f"a no-op sync touched items: {before} -> {after}"

    # the desktop carries the same report (in sync, different local
    # mtime) plus a new invoice: syncing stores the invoice and
    # refreshes the report in place — the same content from the other
    # machine is one item, not a second copy
    write_file(os.path.join(desktop, "report.txt"), "report v2")
    write_file(os.path.join(desktop, "invoice.txt"), "invoice bytes")
    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", desktop], check=False)
    assert result.returncode == 0, result.stderr
    invoice_uid = find_uid(harness, volume, "invoice.txt")
    assert invoice_uid, "desktop-only file was not stored"
    assert find_uid(harness, volume, "report.txt") == report_uid, \
        "the shared file became a second item"

    # dedup across clients: no duplicate content anywhere
    result = harness.run_cli(["--volume", volume, "dup"], check=False)
    assert result.stdout.strip() == "", \
        f"unexpected duplicates: {result.stdout}"

    # whichever machine was used, the latest work is stored
    dst = os.path.join(harness.temp_dir, "report-out.txt")
    harness.get_file(volume, report_uid, dst)
    with open(dst) as f:
        assert f.read() == "report v2", "latest edit not stored"


# =============================================================================
# US-47: verify after an unplanned shutdown
# =============================================================================

def test_us47_verify_after_crash(harness):
    """fsck on a healthy volume comes back clean; a full run covers
    all passes at once."""
    volume = "crashvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "crashwork")
    os.makedirs(os.path.join(work, "sub"), exist_ok=True)
    write_file(os.path.join(work, "a.txt"), "alpha")
    write_file(os.path.join(work, "sub", "b.txt"), "bravo")
    harness.run_cli(["--volume", volume, "put", "-r", work])

    result = harness.run_cli(["--volume", volume, "fsck"], check=False)
    assert result.returncode == 0, result.stderr
    report = json.loads(result.stdout)
    assert report.get("error_count", -1) == 0, \
        f"fsck found errors on a healthy volume: {report}"
    assert report.get("item_count", 0) >= 3, report

    # trashed-but-not-purged items must not count as corruption either
    uid = find_uid(harness, volume, "a.txt")
    harness.delete_item(volume, uid)
    result = harness.run_cli(["--volume", volume, "fsck"], check=False)
    report = json.loads(result.stdout)
    assert report.get("error_count", -1) == 0, \
        f"trash flagged as corruption: {report}"


# =============================================================================
# US-48: know your footprint
# =============================================================================

def test_us48_footprint(harness):
    """fsinfo reports the stored item count and size; quota reports
    usage for the user."""
    volume = "footvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "footwork")
    os.makedirs(work, exist_ok=True)
    write_file(os.path.join(work, "data.txt"), "0123456789")  # 10 bytes
    harness.run_cli(["--volume", volume, "put", "-r", work])

    result = harness.run_cli(["--volume", volume, "fsinfo"], check=False)
    info = json.loads(result.stdout)
    assert info.get("items", 0) >= 1, info
    assert info.get("total_size", 0) >= 10, info

    result = harness.run_cli(["--volume", volume, "quota"], check=False)
    assert result.returncode == 0, result.stderr
    out = result.stdout
    assert "user:" in out, out
    assert "usage:" in out, out
    # the usage line carries a non-zero, human-readable amount
    usage = [line for line in out.splitlines()
             if line.startswith("usage:")]
    assert usage, out
    assert usage[0].split("usage:")[1].strip() not in ("", "0B"), out

    # the explicit <user> positional works too (and is not swallowed)
    user = [line for line in out.splitlines()
            if line.startswith("user:")][0].split("user:")[1].strip()
    result = harness.run_cli(
        ["--volume", volume, "quota", user], check=False)
    assert result.returncode == 0, result.stderr
    assert user in result.stdout, result.stdout


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Backup & Recovery (P5/P7)")
    print("=" * 70)

    harness = MetaFSTestHarness()

    tests = [
        ("US-39: portable offline backup (marc)",
         lambda: test_us39_portable_backup(harness)),
        ("US-40: integrity check after restore (fsck)",
         lambda: test_us40_integrity_after_restore(harness)),
        ("US-45/46: two-machine sync with dedup",
         lambda: test_us45_us46_two_machine_sync(harness)),
        ("US-47: verify after a crash (fsck)",
         lambda: test_us47_verify_after_crash(harness)),
        ("US-48: know your footprint (fsinfo, quota)",
         lambda: test_us48_footprint(harness)),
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
