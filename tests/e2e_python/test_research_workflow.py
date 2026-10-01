#!/usr/bin/env python3
"""
MetaFS E2E Tests - Research Workflow (persona P2, the PhD Researcher)

Exercises the researcher user stories (see user_stories.md):
  US-26  capture citation metadata from an identifier
  US-27  export citations to Zotero (BibTeX) and CSL JSON
  US-28  mark related papers (symmetric links)
  US-29  reusable literature searches (saved searches)
  US-30  no duplicate PDFs (content-addressed dedup)

Citation resolution normally talks to the network; here the admin
citation command (METAFS_CITE_CMD) is pointed at a stub so the suite
is hermetic — it exercises the full pipeline: command, JSON merge
under citation.*, export translators.
"""

import os
import sys
import json

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness

# Stub resolver: answers every identifier with the same record. A real
# install points METAFS_CITE_CMD at a DOI/arXiv/ISBN resolver.
CITE_STUB = (
    "printf '{\"doi\":\"10.1000/example\",\"title\":\"A Study\","
    "\"authors\":[\"A. Author\",\"B. Bee\"],\"year\":2024,"
    "\"type\":\"article\"}'"
)


def write_file(path, content):
    with open(path, "w") as f:
        f.write(content)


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


# =============================================================================
# US-26: capture citation metadata from a DOI
# =============================================================================

def test_us26_cite_from_identifier(harness):
    """Storing a paper and citing it fills citation.* without typing."""
    volume = "libvol"
    assert harness.create_volume(volume)
    harness.env["METAFS_CITE_CMD"] = CITE_STUB

    paper = os.path.join(harness.temp_dir, "study.pdf")
    write_file(paper, "%PDF-1.4 a study")
    harness.put_file(volume, paper, "study.pdf")
    uid = find_uid(harness, volume, "study.pdf")
    assert uid, "paper not stored"

    result = harness.run_cli(
        ["--volume", volume, "cite", uid, "10.1000/example"], check=False)
    assert result.returncode == 0, result.stderr

    result = harness.run_cli(
        ["--volume", volume, "find", "name:study.pdf", "-j"], check=False)
    citation = json.loads(result.stdout)[0].get("citation", {})
    assert citation.get("doi") == "10.1000/example", citation
    assert citation.get("title") == "A Study", citation
    assert citation.get("year") == 2024, citation
    assert "A. Author" in citation.get("authors", []), citation


# =============================================================================
# US-27: export to Zotero
# =============================================================================

def test_us27_bibtex_and_csl_export(harness):
    """BibTeX imports straight into Zotero; CSL JSON also available."""
    volume = "exportvol"
    assert harness.create_volume(volume)

    paper = os.path.join(harness.temp_dir, "survey.pdf")
    write_file(paper, "%PDF-1.4 survey paper")
    harness.put_file(volume, paper, "survey.pdf")
    uid = find_uid(harness, volume, "survey.pdf")
    assert uid
    harness.run_cli([
        "--volume", volume, "meta",
        "--citation.title=Deep Thoughts",
        "--citation.year=2024",
        "--citation.type=article",
        "--citation.authors[]=Ann Author",
        uid,
    ])

    # bibtex is the default format
    result = harness.run_cli(["--volume", volume, "export", uid],
                             check=False)
    assert result.returncode == 0, result.stderr
    assert "@article{author2024," in result.stdout, result.stdout
    assert "title = {Deep Thoughts}" in result.stdout, result.stdout
    assert "author = {Author, Ann}" in result.stdout, result.stdout
    assert "year = {2024}" in result.stdout, result.stdout

    result = harness.run_cli(
        ["--volume", volume, "export", uid, "--format=csl"], check=False)
    assert result.returncode == 0, result.stderr
    assert '"article-journal"' in result.stdout, result.stdout
    assert '"Deep Thoughts"' in result.stdout, result.stdout

    # unknown formats and a missing argument fail cleanly
    assert harness.run_cli(
        ["--volume", volume, "export", uid, "--format=ris"],
        check=False).returncode != 0
    assert harness.run_cli(
        ["--volume", volume, "export"], check=False).returncode != 0


# =============================================================================
# US-28: mark related papers
# =============================================================================

def test_us28_related_papers(harness):
    """Relate is symmetric: finding one paper surfaces the other."""
    volume = "relvol"
    assert harness.create_volume(volume)

    src = os.path.join(harness.temp_dir, "papers")
    os.makedirs(src, exist_ok=True)
    write_file(os.path.join(src, "first.pdf"), "first paper")
    write_file(os.path.join(src, "second.pdf"), "second paper")
    harness.put_file(volume, os.path.join(src, "first.pdf"), "first.pdf")
    harness.put_file(volume, os.path.join(src, "second.pdf"), "second.pdf")
    a = find_uid(harness, volume, "first.pdf")
    b = find_uid(harness, volume, "second.pdf")
    assert a and b

    result = harness.run_cli(["--volume", volume, "relate", a, b],
                             check=False)
    assert result.returncode == 0, result.stderr

    # symmetric: both directions list the other
    out = harness.run_cli(["--volume", volume, "related", a],
                          check=False).stdout
    assert "second.pdf" in out, out
    out = harness.run_cli(["--volume", volume, "related", b],
                          check=False).stdout
    assert "first.pdf" in out, out

    # and removing the link removes it on both sides
    assert harness.run_cli(
        ["--volume", volume, "unrelate", a, b], check=False).returncode == 0
    out = harness.run_cli(["--volume", volume, "related", a],
                          check=False).stdout
    assert "total 0" in out, out
    out = harness.run_cli(["--volume", volume, "related", b],
                          check=False).stdout
    assert "total 0" in out, out


# =============================================================================
# US-29: reusable literature searches
# =============================================================================

def test_us29_saved_searches(harness):
    """A saved search re-runs and tracks the library as it grows."""
    volume = "searchvol"
    assert harness.create_volume(volume)

    src = os.path.join(harness.temp_dir, "more")
    os.makedirs(src, exist_ok=True)
    write_file(os.path.join(src, "survey2021.pdf"), "survey 2021")
    write_file(os.path.join(src, "method.pdf"), "methodology 2021")
    write_file(os.path.join(src, "other.pdf"), "unrelated 2019")
    harness.put_file(volume, os.path.join(src, "survey2021.pdf"),
                     "survey2021.pdf")
    harness.put_file(volume, os.path.join(src, "method.pdf"), "method.pdf")
    harness.put_file(volume, os.path.join(src, "other.pdf"), "other.pdf")
    survey_uid = find_uid(harness, volume, "survey2021.pdf")
    method_uid = find_uid(harness, volume, "method.pdf")
    harness.run_cli(["--volume", volume, "tag", "+method/survey",
                     survey_uid])
    harness.run_cli(["--volume", volume, "tag", "+method/survey",
                     method_uid])

    harness.run_cli(["--volume", volume, "search", "save", "surveys",
                     '{"tags": "method/survey"}'])
    out = harness.run_cli(
        ["--volume", volume, "search", "run", "surveys"],
        check=False).stdout
    assert "survey2021.pdf" in out and "method.pdf" in out, out
    assert "other.pdf" not in out, out

    # the saved search tracks the library: a new tagged paper appears
    write_file(os.path.join(src, "late.pdf"), "late survey")
    harness.put_file(volume, os.path.join(src, "late.pdf"), "late.pdf")
    late_uid = find_uid(harness, volume, "late.pdf")
    harness.run_cli(["--volume", volume, "tag", "+method/survey", late_uid])
    out = harness.run_cli(
        ["--volume", volume, "search", "run", "surveys"],
        check=False).stdout
    assert "late.pdf" in out, out

    # and the listing knows it
    out = harness.run_cli(["--volume", volume, "search", "list"],
                          check=False).stdout
    assert "surveys" in out, out


# =============================================================================
# US-30: no duplicate PDFs
# =============================================================================

def test_us30_no_duplicate_papers(harness):
    """Importing a paper that is already in the library (even under a
    different filename) is flagged as a duplicate: the copy is its own
    item, the original keeps its name and metadata, and `dup` lets the
    researcher clean the library up."""
    volume = "dupvol"
    assert harness.create_volume(volume)

    src = os.path.join(harness.temp_dir, "imports")
    os.makedirs(src, exist_ok=True)
    write_file(os.path.join(src, "paper.pdf"), "the actual paper content")
    harness.put_file(volume, os.path.join(src, "paper.pdf"), "paper.pdf")
    first_uid = find_uid(harness, volume, "paper.pdf")
    assert first_uid

    # the same PDF arrives again under a different filename: a second
    # item, but the original is untouched
    harness.put_file(volume, os.path.join(src, "paper.pdf"),
                     "paper (copy).pdf")
    assert find_uid(harness, volume, "paper.pdf") == first_uid, \
        "re-import moved or renamed the original"
    copy_uid = find_uid(harness, volume, "paper (copy).pdf")
    assert copy_uid and copy_uid != first_uid

    # `dup` flags the pair regardless of the filename
    result = harness.run_cli(["--volume", volume, "dup"], check=False)
    assert result.returncode == 0, result.stderr
    assert "paper.pdf" in result.stdout, \
        f"duplicate paper not flagged: {result.stdout}"
    assert "paper (copy).pdf" in result.stdout, result.stdout

    # after removing the copy the library is clean again
    harness.run_cli(["--volume", volume, "rm", copy_uid])
    result = harness.run_cli(["--volume", volume, "dup"], check=False)
    assert result.stdout.strip() == "", \
        f"unexpected duplicates after cleanup: {result.stdout}"


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Research Workflow (P2)")
    print("=" * 70)

    harness = MetaFSTestHarness()

    tests = [
        ("US-26: citation metadata from an identifier",
         lambda: test_us26_cite_from_identifier(harness)),
        ("US-27: BibTeX / CSL export",
         lambda: test_us27_bibtex_and_csl_export(harness)),
        ("US-28: related papers (symmetric)",
         lambda: test_us28_related_papers(harness)),
        ("US-29: saved literature searches",
         lambda: test_us29_saved_searches(harness)),
        ("US-30: no duplicate PDFs",
         lambda: test_us30_no_duplicate_papers(harness)),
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
