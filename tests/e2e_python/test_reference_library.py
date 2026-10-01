#!/usr/bin/env python3
"""
MetaFS E2E Tests - Reference Library Workflow (US-23)

A reference library of PDFs and EPUBs stored once, full-text
searchable, and visible in every project that references it:
  US-23  full-text search over PDFs and EPUBs (built-in text
         extraction via pdftotext / unzip)
plus the saved-search project view over the shared references.
"""

import os
import sys
import json
import shutil
import struct
import zipfile

# Add this directory to the path so the harness import works both when
# run as a script and as a package module (python -m tests.e2e_python...)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from test_cli_operations import MetaFSTestHarness


def require_command(name):
    """Raise FileNotFoundError (skip the test) when a tool is missing."""
    if shutil.which(name) is None:
        raise FileNotFoundError(
            f"{name} is not installed; the built-in text provider for "
            "this format needs it")


def make_pdf(path, text):
    """A minimal valid single-page PDF with one text object."""
    stream = ("BT /F1 12 Tf 72 720 Td (%s) Tj ET" % text).encode()
    pdf = b"%PDF-1.4\n"
    pdf += b"1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
    pdf += b"2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
    pdf += (b"3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]"
            b"/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>endobj\n")
    pdf += (b"4 0 obj<</Length " + str(len(stream)).encode()
            + b">>stream\n" + stream + b"\nendstream endobj\n")
    pdf += b"5 0 obj<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>endobj\n"
    pdf += b"trailer<</Root 1 0 R>>\n%%EOF\n"
    with open(path, "wb") as f:
        f.write(pdf)


def make_epub(path, chapters):
    """A minimal EPUB (zip of XHTML chapters)."""
    with zipfile.ZipFile(path, "w") as z:
        for name, body in chapters:
            z.writestr(name, body)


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
# US-23: full-text search over PDFs
# =============================================================================

def test_us23_pdf_fulltext_search(harness):
    """"Which paper mentioned vapor barriers?" has an answer."""
    require_command("pdftotext")
    volume = "libvol"
    assert harness.create_volume(volume)

    paper = os.path.join(harness.temp_dir, "insulation.pdf")
    make_pdf(paper, "vapor barrier study of renovation walls")
    harness.put_file(volume, paper, "insulation.pdf")
    assert find_uid(harness, volume, "insulation.pdf")

    result = harness.run_cli(
        ["--volume", volume, "find", "fts:vapor"], check=False)
    assert "insulation.pdf" in result.stdout, \
        f"PDF full text not searchable: {result.stdout}"
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:barrier"], check=False)
    assert "insulation.pdf" in result.stdout, result.stdout
    # a word that is not in the document
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:concrete"], check=False)
    assert "insulation.pdf" not in result.stdout, result.stdout


# =============================================================================
# US-23: full-text search over EPUBs
# =============================================================================

def test_us23_epub_fulltext_search(harness):
    require_command("unzip")
    volume = "libvol2"
    assert harness.create_volume(volume)

    book = os.path.join(harness.temp_dir, "thesis-book.epub")
    make_epub(book, [
        ("ch1.xhtml",
         "<html><body><p>The methodology of survey papers</p></body></html>"),
        ("ch2.xhtml",
         "<html><body><p>Results and discussion of the study</p>"
         "</body></html>"),
    ])
    harness.put_file(volume, book, "thesis-book.epub")
    assert find_uid(harness, volume, "thesis-book.epub")

    # content of both chapters is searchable...
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:methodology"], check=False)
    assert "thesis-book.epub" in result.stdout, \
        f"EPUB full text not searchable: {result.stdout}"
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:discussion"], check=False)
    assert "thesis-book.epub" in result.stdout, result.stdout
    # ...but the markup itself is not indexed
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:xhtml"], check=False)
    assert "thesis-book.epub" not in result.stdout, result.stdout
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:body"], check=False)
    assert "thesis-book.epub" not in result.stdout, result.stdout


# =============================================================================
# US-23/US-20: shared reference material, visible per project
# =============================================================================

def test_reference_shared_across_projects(harness):
    """One copy of each paper; saved searches give the per-project view.

    Saved searches are the CLI-side project view (the directory views
    live in the FUSE adapter, see test_project_workflow.py).
    """
    require_command("pdftotext")
    volume = "sharevol"
    assert harness.create_volume(volume)

    refs = os.path.join(harness.temp_dir, "refs")
    os.makedirs(refs, exist_ok=True)
    make_pdf(os.path.join(refs, "vapor.pdf"),
             "vapor barrier reference for the renovation")
    make_pdf(os.path.join(refs, "survey.pdf"),
             "survey methodology reference for the thesis")

    # references live in one place
    result = harness.run_cli(
        ["--volume", volume, "mkdir", "refs"], check=False)
    result = harness.run_cli(
        ["--volume", volume, "find", "name:refs", "-j"], check=False)
    refs_uid = json.loads(result.stdout)[0]["uid"]

    harness.put_file(volume, os.path.join(refs, "vapor.pdf"),
                     "vapor.pdf", refs_uid)
    harness.put_file(volume, os.path.join(refs, "survey.pdf"),
                     "survey.pdf", refs_uid)

    # ...but are tagged into the projects that reference them
    vapor_uid = find_uid(harness, volume, "vapor.pdf")
    survey_uid = find_uid(harness, volume, "survey.pdf")
    harness.run_cli(["--volume", volume, "tag", "+proj/renovation",
                     vapor_uid])
    harness.run_cli(["--volume", volume, "tag", "+proj/thesis",
                     survey_uid])
    harness.run_cli(["--volume", volume, "tag", "+proj/thesis",
                     vapor_uid])

    # a saved search per project: the thesis view spans the shared
    # library without copying anything
    query = '{"tags": "proj/thesis"}'
    harness.run_cli(["--volume", volume, "search", "save", "thesis", query])
    result = harness.run_cli(
        ["--volume", volume, "search", "run", "thesis"], check=False)
    assert "survey.pdf" in result.stdout, result.stdout
    assert "vapor.pdf" in result.stdout, result.stdout

    # the renovation view sees only its own references
    harness.run_cli(["--volume", volume, "search", "save", "renovation",
                     '{"tags": "proj/renovation"}'])
    result = harness.run_cli(
        ["--volume", volume, "search", "run", "renovation"], check=False)
    assert "vapor.pdf" in result.stdout, result.stdout
    assert "survey.pdf" not in result.stdout, result.stdout

    # full text across the shared library, regardless of project
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:reference"], check=False)
    assert "vapor.pdf" in result.stdout, result.stdout
    assert "survey.pdf" in result.stdout, result.stdout


# =============================================================================
# US-23 (office documents): full-text search over DOCX
# =============================================================================

def test_us23_office_document_fulltext(harness):
    """Office documents are zip containers of XML: the built-in office
    provider extracts their text, so find fts: covers them."""
    require_command("unzip")
    volume = "officevol"
    assert harness.create_volume(volume)

    doc = os.path.join(harness.temp_dir, "notes.docx")
    with zipfile.ZipFile(doc, "w") as z:
        z.writestr("word/document.xml",
                   "<w:document><w:body><w:p>meeting notes about the "
                   "renovation budget</w:p></w:body></w:document>")
    harness.put_file(volume, doc, "notes.docx")
    assert find_uid(harness, volume, "notes.docx")

    result = harness.run_cli(
        ["--volume", volume, "find", "fts:budget"], check=False)
    assert "notes.docx" in result.stdout, \
        f"DOCX full text not searchable: {result.stdout}"
    # the markup is not indexed
    result = harness.run_cli(
        ["--volume", volume, "find", "fts:w:p"], check=False)
    assert "notes.docx" not in result.stdout, result.stdout


# =============================================================================
# Test Runner
# =============================================================================


def run_tests():
    print("=" * 70)
    print("MetaFS Python E2E Test Suite - Reference Library (US-23)")
    print("=" * 70)

    harness = MetaFSTestHarness()

    tests = [
        ("US-23: PDF full-text search",
         lambda: test_us23_pdf_fulltext_search(harness)),
        ("US-23: EPUB full-text search",
         lambda: test_us23_epub_fulltext_search(harness)),
        ("US-23: Office document (DOCX) full-text search",
         lambda: test_us23_office_document_fulltext(harness)),
        ("US-23/20: shared references, per-project views",
         lambda: test_reference_shared_across_projects(harness)),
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
