#!/usr/bin/env python3
"""
MetaFS E2E Tests - Project Workflow (persona P1, the Project Juggler)

Exercises the project-juggler user stories in combination (see
user_stories.md):
  US-19  tag items into projects (proj/thesis style hierarchical tags)
  US-20  reference material shared across projects (FUSE tag views:
         the .tags tree and .tagviews.json view paths)
  US-21  import an existing directory tree once (put -r, mtime kept)
  US-22  keep a working directory in sync (sync -r delta sync)
  US-25  recover an accidental overwrite (versions, trash, undelete)
plus the regression for the daemonized-mount fork/WAL fix: a mount
daemonized by libfuse must see writes made by other processes.
"""

import os
import sys
import json
import shutil
import tempfile
import subprocess

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness
from test_fuse_operations import FuseTestHarness


def write_file(path, content):
    with open(path, "w") as f:
        f.write(content)


def find_uid(harness, volume, name):
    """uid of the live item with this name, or None."""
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


# =============================================================================
# US-19: tag items into projects
# =============================================================================

def test_us19_project_tags(harness):
    """Items tagged proj/<name> are findable per project, across folders."""
    volume = "projvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "work")
    os.makedirs(os.path.join(work, "refs"), exist_ok=True)
    write_file(os.path.join(work, "refs", "paper.pdf"), "thesis content")
    write_file(os.path.join(work, "song.mp3"), "party song")
    harness.put_file(volume, os.path.join(work, "refs", "paper.pdf"),
                     "paper.pdf")
    harness.put_file(volume, os.path.join(work, "song.mp3"), "song.mp3")

    paper_uid = find_uid(harness, volume, "paper.pdf")
    song_uid = find_uid(harness, volume, "song.mp3")
    assert paper_uid and song_uid

    harness.run_cli(["--volume", volume, "tag", "+proj/thesis", paper_uid])
    harness.run_cli(["--volume", volume, "tag", "+proj/party", song_uid])

    result = harness.run_cli(
        ["--volume", volume, "find", "tag:proj/thesis"], check=False)
    assert "paper.pdf" in result.stdout, result.stdout
    assert "song.mp3" not in result.stdout, result.stdout

    result = harness.run_cli(
        ["--volume", volume, "find", "tag:proj/party"], check=False)
    assert "song.mp3" in result.stdout, result.stdout


# =============================================================================
# US-21: import an existing directory tree once
# =============================================================================

def test_us21_recursive_import(harness):
    """put -r imports a tree; mtimes survive the import."""
    volume = "importvol"
    assert harness.create_volume(volume)

    src = os.path.join(harness.temp_dir, "tree")
    os.makedirs(os.path.join(src, "a", "b"), exist_ok=True)
    write_file(os.path.join(src, "root.txt"), "root")
    write_file(os.path.join(src, "a", "one.txt"), "one")
    write_file(os.path.join(src, "a", "b", "two.txt"), "two")

    result = harness.run_cli(
        ["--volume", volume, "put", "-r", src], check=False)
    assert result.returncode == 0, result.stderr

    # the tree is there: folders via find, files via full-text or name
    for name in ("root.txt", "one.txt", "two.txt"):
        assert find_uid(harness, volume, name), f"missing {name}"

    # mtime preserved: the imported file keeps the source's timestamp
    src_path = os.path.join(src, "a", "one.txt")
    src_mtime = int(os.path.getmtime(src_path))
    result = harness.run_cli(
        ["--volume", volume, "find", "name:one.txt", "-j"], check=False)
    items = json.loads(result.stdout)
    stored_mtime = int(items[0].get("mtime", 0))
    assert abs(stored_mtime - src_mtime) <= 1, \
        f"mtime not preserved: {stored_mtime} vs {src_mtime}"


# =============================================================================
# US-22: keep a working directory in sync
# =============================================================================

def test_us22_delta_sync(harness):
    """sync -r re-uploads only changed files; a second run is a no-op."""
    volume = "syncvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "syncwork")
    os.makedirs(work, exist_ok=True)
    write_file(os.path.join(work, "draft.txt"), "draft v1")
    write_file(os.path.join(work, "data.txt"), "data")

    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", work], check=False)
    assert result.returncode == 0, result.stderr
    assert find_uid(harness, volume, "draft.txt")
    assert find_uid(harness, volume, "data.txt")

    # edit one file: only that one is re-stored (bump the mtime well
    # past the first write: delta sync compares at second granularity)
    draft = os.path.join(work, "draft.txt")
    write_file(draft, "draft v2")
    bumped = int(os.path.getmtime(draft)) + 2
    os.utime(draft, (bumped, bumped))
    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", work], check=False)
    assert result.returncode == 0, result.stderr
    uid = find_uid(harness, volume, "draft.txt")
    dst = os.path.join(harness.temp_dir, "out.txt")
    harness.get_file(volume, uid, dst)
    with open(dst) as f:
        assert f.read() == "draft v2", "synced file does not have v2 content"

    # a run with no changes reports nothing to do
    result = harness.run_cli(
        ["--volume", volume, "sync", "-r", work], check=False)
    assert result.returncode == 0, result.stderr
    assert "draft" not in result.stdout, \
        f"unchanged file re-synced: {result.stdout}"


# =============================================================================
# US-25: recover an accidental overwrite
# =============================================================================

def test_us25_version_recovery(harness):
    """An overwritten file keeps a recoverable prior revision."""
    volume = "vervol"
    assert harness.create_volume(volume)

    f1 = os.path.join(harness.temp_dir, "thesis.txt")
    write_file(f1, "final draft")
    harness.put_file(volume, f1, "thesis.txt")
    old_uid = find_uid(harness, volume, "thesis.txt")

    # overwrite with an accidental edit
    write_file(f1, "oops wrong content")
    harness.put_file(volume, f1, "thesis.txt")
    new_uid = find_uid(harness, volume, "thesis.txt")

    # the version chain links the revisions
    result = harness.run_cli(
        ["--volume", volume, "versions", new_uid], check=False)
    assert result.returncode == 0, result.stderr
    assert old_uid in result.stdout, \
        f"prior revision not in the chain: {result.stdout}"

    # the prior revision is recoverable from trash
    result = harness.trash_list(volume)
    assert old_uid in result.stdout, "prior revision not in trash"
    result = harness.undelete_item(volume, old_uid)
    assert result.returncode == 0, result.stderr


# =============================================================================
# US-20 + fork/WAL regression: tag views on a daemonized mount
# =============================================================================

def test_us20_tag_views_and_daemonized_mount():
    """Tag views on a real mount, daemonized like a user mount.

    Also the regression for the fork/WAL fix: writes made by the CLI
    (a separate process) while the mount is live must be visible to
    the daemonized mount immediately — before the fix, the SQLite
    connection carried across libfuse's fork() served a stale WAL
    snapshot forever.
    """
    fuse_harness = FuseTestHarness()
    cli = None
    try:
        volume = "viewvol"
        fuse_harness.start_fuse(volume, foreground=False)
        assert fuse_harness.is_mounted()

        # a CLI harness pointed at the same root as the mount
        cli = MetaFSTestHarness()
        cli.env = fuse_harness.env

        # a song and a reference paper, put via the CLI while the
        # daemonized mount is already running
        work = os.path.join(fuse_harness.temp_dir, "work")
        os.makedirs(work, exist_ok=True)
        write_file(os.path.join(work, "song.mp3"), "party song")
        write_file(os.path.join(work, "paper.pdf"), "thesis paper")
        cli.put_file(volume, os.path.join(work, "song.mp3"), "song.mp3")
        cli.put_file(volume, os.path.join(work, "paper.pdf"), "paper.pdf")

        # fork/WAL regression: fresh CLI writes are visible at once
        assert "song.mp3" in os.listdir(fuse_harness.mount_point), \
            "daemonized mount does not see a CLI write (fork/WAL bug?)"
        assert "paper.pdf" in os.listdir(fuse_harness.mount_point), \
            "daemonized mount does not see a CLI write (fork/WAL bug?)"

        # tag them into projects via the CLI, still while mounted
        song_uid = find_uid(cli, volume, "song.mp3")
        paper_uid = find_uid(cli, volume, "paper.pdf")
        cli.run_cli(["--volume", volume, "tag", "+party", song_uid])
        cli.run_cli(["--volume", volume, "tag", "+proj/thesis", paper_uid])

        # the .tags tree reflects the fresh tags
        assert os.path.isdir(os.path.join(fuse_harness.mount_point,
                                          ".tags"))
        assert "party" in os.listdir(
            os.path.join(fuse_harness.mount_point, ".tags")), \
            ".tags does not see a fresh CLI tag (fork/WAL bug?)"
        party = os.path.join(fuse_harness.mount_point, ".tags", "party")
        assert "song.mp3" in os.listdir(party)
        with open(os.path.join(party, "song.mp3")) as f:
            assert f.read() == "party song"

        # hierarchical tags nest
        thesis = os.path.join(fuse_harness.mount_point,
                             ".tags", "proj", "thesis")
        assert "paper.pdf" in os.listdir(thesis)

        # the view configuration appears while the mount is live
        cfg = os.path.join(fuse_harness.temp_dir, "views.json")
        write_file(cfg, '{"proj/thesis": "Projects/Thesis", '
                        '"party": "PartyStuff"}')
        cli.put_file(volume, cfg, ".tagviews.json")

        # mapped paths expose the tagged items without copying them
        view = os.path.join(fuse_harness.mount_point, "Projects", "Thesis")
        assert "paper.pdf" in os.listdir(view), \
            "view path did not appear after the config was put"
        with open(os.path.join(view, "paper.pdf")) as f:
            assert f.read() == "thesis paper"
        party_view = os.path.join(fuse_harness.mount_point, "PartyStuff")
        assert "song.mp3" in os.listdir(party_view)

        # tag views are read-only
        try:
            with open(os.path.join(party_view, "new.txt"), "w") as f:
                f.write("must fail")
            raise AssertionError("write through a tag view succeeded")
        except OSError as e:
            assert e.errno == 30, f"expected EROFS, got {e}"

        # the real tree still accepts writes (and the CLI sees them)
        with open(os.path.join(fuse_harness.mount_point, "notes.txt"),
                  "w") as f:
            f.write("via mount")
        assert find_uid(cli, volume, "notes.txt"), \
            "CLI did not see a write made through the mount"
    finally:
        fuse_harness.cleanup()
        if cli is not None:
            cli.cleanup()


# =============================================================================
# US-20 (CLI surface): tag-view paths in mfs ls
# =============================================================================

def test_us20_cli_tag_view_paths(harness):
    """The CLI resolves the same view paths as the FUSE mount: the
    .tags tree, configured view paths, and the .tags entry at root."""
    volume = "cliviewvol"
    assert harness.create_volume(volume)

    work = os.path.join(harness.temp_dir, "cliwork")
    os.makedirs(work, exist_ok=True)
    write_file(os.path.join(work, "song.mp3"), "party song")
    harness.put_file(volume, os.path.join(work, "song.mp3"), "song.mp3")
    uid = find_uid(harness, volume, "song.mp3")
    assert uid
    harness.run_cli(["--volume", volume, "tag", "+party", uid])
    cfg = os.path.join(harness.temp_dir, "views.json")
    write_file(cfg, '{"party": "PartyStuff"}')
    harness.put_file(volume, cfg, ".tagviews.json")

    # the root listing shows the virtual entries
    out = harness.run_cli(["--volume", volume, "ls"],
                           check=False).stdout
    assert ".tags" in out, out
    assert "PartyStuff" in out, out

    # the .tags tree
    out = harness.run_cli(["--volume", volume, "ls", ".tags"],
                          check=False).stdout
    assert "party" in out, out
    out = harness.run_cli(
        ["--volume", volume, "ls", ".tags/party"], check=False).stdout
    assert "song.mp3" in out, out

    # a configured view path, with and without a slash
    out = harness.run_cli(
        ["--volume", volume, "ls", "PartyStuff"], check=False).stdout
    assert "song.mp3" in out, out
    result = harness.run_cli(
        ["--volume", volume, "ls", "PartyStuff/song.mp3"], check=False)
    assert result.returncode == 0, result.stderr
    assert "song.mp3" in result.stdout, result.stdout

    # a missing path fails cleanly
    assert harness.run_cli(
        ["--volume", volume, "ls", ".tags/nosuch"],
        check=False).returncode != 0


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Project Workflow (P1)")
    print("=" * 70)

    harness = MetaFSTestHarness()

    tests = [
        ("US-19: project tags", lambda: test_us19_project_tags(harness)),
        ("US-21: recursive import (put -r)",
         lambda: test_us21_recursive_import(harness)),
        ("US-22: delta sync (sync -r)",
         lambda: test_us22_delta_sync(harness)),
        ("US-25: version recovery",
         lambda: test_us25_version_recovery(harness)),
        ("US-20: tag views + daemonized mount (fork/WAL regression)",
         test_us20_tag_views_and_daemonized_mount),
        ("US-20: tag-view paths in mfs ls",
         lambda: test_us20_cli_tag_view_paths(harness)),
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
        print("\nTo run these tests, you need to:")
        print("1. Build MetaFS (mfs binary in the build directory)")
        print("2. Build with FUSE support (METAFS_BUILD_FUSE=ON)")
        print("3. Have FUSE support in your kernel and fusermount")
        sys.exit(1)
