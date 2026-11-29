#!/usr/bin/env python3
"""Spec conformance sweep: check the implementation against docs/spec/.

The extracted metafs.org specification in docs/spec/ is the source of truth
(see docs/spec/README.md). This script encodes the automatable requirements
as a data-driven table (REQUIREMENTS below) and checks each one against the
source tree; when an mfs binary is available (--binary or build/src/mfs) it
also checks the CLI help output dynamically.

Usage:
    python3 scripts/check_spec_conformance.py [--strict] [--binary PATH]

Exit code is 0 unless --strict is given and any requirement's actual status
differs from its recorded expectation (a new gap, or a gap that got fixed and
the expectation was not updated).
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]

CLI = "src/adapters/cli/Cli.cpp"
SMART = "src/adapters/cli/SmartValues.cpp"
QUERY = "src/core/entities/Query.cpp"
ACCESS = "src/core/usecases/AccessService.cpp"
WEB = "src/adapters/web/WebServer.cpp"
CORE = "src/core"
EXTRACTORS = "src/adapters/extractors"
SRC = "src"
E2E = "tests/e2e_python"


def read_text(rel):
    return (REPO / rel).read_text(encoding="utf-8", errors="replace")


def read_dir(rel):
    parts = []
    for p in sorted((REPO / rel).rglob("*")):
        if p.is_file() and p.suffix in (".cpp", ".hpp", ".h", ".py", ".md"):
            parts.append(p.read_text(encoding="utf-8", errors="replace"))
    return "\n".join(parts)


def exists(rel):
    return (REPO / rel).exists()


# Each requirement: id, spec reference, human-readable requirement, kind,
# target, list of regex patterns (all must match), recorded expectation
# ("pass" or "gap"), and a note for documented deviations/gaps.
# Kinds:
#   file  - all patterns must match in the single file `target`
#   dir   - all patterns must match in the concatenated sources under `target`
#   cli   - subcommand dispatch in Cli.cpp + token in `mfs help` (if binary)
#   exists- path `target` must exist
REQUIREMENTS = [
    # --- CLI surface: handbook.md §3, quickreference.md Basics/Admin ---
    dict(id="C01", spec="handbook.md §3.1, quickref Basics",
         req="metafs volume create (mount & create)", kind="file", target=CLI,
         patterns=[r'sub == "create"'], expect="pass", note=""),
    dict(id="C02", spec="quickref Basics",
         req="metafs list volumes (-l/-a)", kind="file", target=CLI,
         patterns=[r'sub == "list"'], expect="pass", note=""),
    dict(id="C03", spec="quickref Basics (metafs -d)",
         req="metafs drop volume", kind="file", target=CLI,
         patterns=[r'sub == "drop"'], expect="pass", note=""),
    dict(id="C04", spec="handbook.md §3.2.1 mls",
         req="mls -> mfs ls", kind="cli", target="ls", expect="pass", note=""),
    dict(id="C05", spec="handbook.md §3.2.2 mfind",
         req="mfind -> mfs find", kind="cli", target="find", expect="pass", note=""),
    dict(id="C06", spec="handbook.md §3.2.4 mmeta",
         req="mmeta -> mfs meta", kind="cli", target="meta", expect="pass", note=""),
    dict(id="C07", spec="handbook.md §3.2.3 mtag",
         req="mtag -> mfs tag (+tag/-tag/=tags)", kind="cli", target="tag",
         expect="pass", note=""),
    dict(id="C08", spec="handbook.md §3.2.5 mrm",
         req="mrm -> mfs rm", kind="cli", target="rm", expect="pass", note=""),
    dict(id="C09", spec="handbook.md §3.2.6 mcp",
         req="mcp -> mfs cp", kind="cli", target="cp", expect="pass", note=""),
    dict(id="C10", spec="handbook.md §3.2.7 mdup",
         req="mdup -> mfs dup", kind="cli", target="dup", expect="pass", note=""),
    dict(id="C11", spec="handbook.md §3.2.8 mfsck",
         req="mfsck -> mfs fsck", kind="cli", target="fsck", expect="pass", note=""),
    dict(id="C12", spec="handbook.md §3.2.9 mfsinfo",
         req="mfsinfo -> mfs fsinfo", kind="cli", target="fsinfo", expect="pass",
         note=""),
    dict(id="C13", spec="handbook.md §3.2.10 mtrigger",
         req="mtrigger -> mfs trigger", kind="cli", target="trigger",
         expect="pass", note=""),
    dict(id="C14", spec="quickref Basics marc",
         req="marc -> mfs marc", kind="cli", target="marc", expect="pass", note=""),
    dict(id="C15", spec="quickref Basics/Admin (mfind -H)",
         req="histogram: mfs hist + find -H",
         kind="file", target=CLI,
         patterns=[r'cmd == "hist"', r'"-H"'], expect="pass", note=""),
    dict(id="C16", spec="quickref Basics (metabusy format)",
         req="metabusy format -> mfs busy format",
         kind="file", target=CLI,
         patterns=[r'cmd == "busy"', r'"format"'], expect="pass", note=""),
    dict(id="C17", spec="handbook.md §3 (item ops)",
         req="put/get/undelete/purge item ops",
         kind="file", target=CLI,
         patterns=[r'cmd == "put"', r'cmd == "get"', r'cmd == "undelete"',
                   r'cmd == "purge"'],
         expect="pass", note=""),
    dict(id="C18", spec="handbook.md §3 (tree/sync/versions)",
         req="mkdir/sync/versions subcommands",
         kind="file", target=CLI,
         patterns=[r'cmd == "mkdir"', r'cmd == "sync"', r'cmd == "versions"'],
         expect="pass", note=""),
    dict(id="C19", spec="quickref Basics (marc c/a/t/x +v/+z/+p)",
         req="marc ops c/a/t/x with v/z/p modifiers",
         kind="file", target=CLI,
         patterns=[r'base != "c" && base != "a" && base != "t" && base != "x"'],
         expect="pass", note=""),
    dict(id="C20", spec="quickref Basics (+z compression)",
         req="marc +z compression via Compressor port",
         kind="dir", target="src/adapters/compress",
         patterns=[r"ZlibCompressor"], expect="pass", note=""),
    dict(id="C21", spec="handbook.md §10 config / admin",
         req="login/users/quota admin subcommands",
         kind="file", target=CLI,
         patterns=[r'cmd == "login"', r'cmd == "users"', r'cmd == "quota"'],
         expect="pass", note=""),
    # --- mfind query syntax: handbook.md §3.2.2, quickreference.md ---
    dict(id="F01", spec="handbook.md §3.2.2.1, quickref Basics",
         req="mfind /term/ and /term/i regex (bare and key:/term/i)",
         kind="file", target=SMART,
         patterns=[r'"\$regex"', r'"\$options"'], expect="pass", note=""),
    dict(id="F02", spec="handbook.md §3.2.2.2",
         req="comparison operators > >= < <=",
         kind="file", target=SMART,
         patterns=[r'"\$gt"', r'"\$gte"', r'"\$lt"', r'"\$lte"'],
         expect="pass", note=""),
    dict(id="F03", spec="handbook.md §3.2.2.2 (key!=value)",
         req="!= not-equal operator",
         kind="file", target=SMART, patterns=[r'"\$ne"'], expect="pass",
         note=""),
    dict(id="F04", spec="handbook.md §3.2.2.2 (== verbatim)",
         req="== verbatim equality (no smart-value/regex interpretation)",
         kind="file", target=SMART, patterns=[r"rest\[0\] == '='"],
         expect="pass", note=""),
    dict(id="F05", spec="handbook.md §3.2.2.3 (size=1000..2000)",
         req="range expression value1..value2",
         kind="file", target=SMART, patterns=[r'find\("\.\."\)'], expect="pass",
         note=""),
    dict(id="F06", spec="handbook.md §3.2.2.3 (size=~10000)",
         req="about expression ~value (+/- margin)",
         kind="file", target=SMART, patterns=[r"s\[0\] == '~'"], expect="pass",
         note=""),
    dict(id="F07", spec="handbook.md §3.2.2 (mfind fts:...)",
         req="fts: full-text search key",
         kind="file", target=SMART, patterns=[r'"fts"'], expect="pass", note=""),
    dict(id="F08", spec="quickref Location/GPS (location:city=..,dist=..)",
         req="location queries: city/dist and lat/long via $near",
         kind="file", target=ACCESS,
         patterns=[r'"\$near"', r'"location"'], expect="pass", note=""),
    dict(id="F09", spec="handbook.md §3.2.2 options (-e, -i)",
         req="mfind -e/-ei regex flags",
         kind="file", target=CLI, patterns=[r'"-e"', r'"-ei"'], expect="pass",
         note=""),
    # --- smart values: quickreference.md Smart Values, handbook §3.2.2.4/5 ---
    dict(id="S01", spec="quickref Smart Values (dates, 200AD, 50BC)",
         req="absolute dates YYYY..YYYY/MM/DD HH:MM:SS incl. BC/AD",
         kind="file", target=SMART,
         patterns=[r"BC", r"AD", r"%Y/%m/%d"], expect="pass", note=""),
    dict(id="S02", spec="quickref Smart Values (relative timing)",
         req="relative timing '<n><unit> ago|ahead' with s..millenia units",
         kind="file", target=SMART,
         patterns=[r'\(ago\|ahead\)', r'"seconds"', r'"weeks"',
                   r'"months"', r'"years"', r'"decades"', r'"centuries"',
                   r'"millenia"'],
         expect="pass", note=""),
    dict(id="S03", spec="quickref Smart Values (storage KB..EB)",
         req="storage sizes KB/KiB..EB/EiB (1024^n)",
         kind="file", target=SMART,
         patterns=[r'\{"kb", 1024\.0\}', r'\{"eb",'],
         expect="pass", note=""),
    dict(id="S04", spec="quickref Smart Values (storage ZB..YB)",
         req="storage sizes ZB/ZiB..YB/YiB (1024^7, 1024^8)",
         kind="file", target=SMART,
         patterns=[r'\{"zb"', r'\{"yb"'],
         expect="pass", note="fixed in #37"),
    dict(id="S05", spec="quickref Smart Values (large numbers 1K..1.5Y)",
         req="large numbers K,M,G,T,P,E,Z,Y (1000^n)",
         kind="file", target=SMART,
         patterns=[r'\{"k", 1e3\}', r'\{"y", 1e24\}'], expect="pass", note=""),
    dict(id="S06", spec="quickref Smart Values (distances nm..pc)",
         req="distances nm..pc with exact meter factors",
         kind="file", target=SMART,
         patterns=[r"0\.0254", r"0\.3048", r"1609\.34", r"1852\.0",
                   r"149597870\.7", r"9\.4607e15", r"3\.0856776e16"],
         expect="pass", note=""),
    dict(id="S07", spec="quickref Smart Values misc (15.6% -> 0.156)",
         req="percent values {n}% -> n/100",
         kind="file", target=SMART, patterns=[r"/ 100\.0"], expect="pass",
         note=""),
    dict(id="S08", spec="quickref Smart Values (time durations ns..mil)",
         req="time durations ns..millenia in seconds",
         kind="file", target=SMART,
         patterns=[r"1e-9", r"1e-6", r"1e-3", r"1000 \* 365\.25 \* 86400"],
         expect="pass", note=""),
    # --- MQL operators: programming.md query table ---
    dict(id="Q01", spec="programming.md MQL table",
         req="MQL comparison operators $eq $gt $gte $lt $lte $ne",
         kind="file", target=QUERY,
         patterns=[r'"\$eq"', r'"\$gt"', r'"\$gte"', r'"\$lt"', r'"\$lte"',
                   r'"\$ne"'],
         expect="pass", note=""),
    dict(id="Q02", spec="programming.md MQL table",
         req="MQL logical operators $and $or $not $nor",
         kind="file", target=QUERY,
         patterns=[r'"\$and"', r'"\$or"', r'"\$not"', r'"\$nor"'],
         expect="pass", note=""),
    dict(id="Q03", spec="programming.md MQL table",
         req="MQL $exists", kind="file", target=QUERY, patterns=[r'"\$exists"'],
         expect="pass", note=""),
    dict(id="Q04", spec="programming.md MQL table",
         req="MQL $regex with $options",
         kind="file", target=QUERY,
         patterns=[r'"\$regex"', r'"\$options"'], expect="pass", note=""),
    # --- aggregation pipeline: programming.md ---
    dict(id="A01", spec="programming.md aggregation stages",
         req="aggregation stages $match $project $limit $skip $unwind $group "
             "$sample $sort",
         kind="file", target=ACCESS,
         patterns=[r'"\$match"', r'"\$project"', r'"\$limit"', r'"\$skip"',
                   r'"\$unwind"', r'"\$group"', r'"\$sample"', r'"\$sort"'],
         expect="pass", note=""),
    dict(id="A02", spec="programming.md accumulators",
         req="accumulators $sum $avg $min $max $push $addToSet",
         kind="file", target=ACCESS,
         patterns=[r'"\$sum"', r'"\$avg"', r'"\$min"', r'"\$max"', r'"\$push"',
                   r'"\$addToSet"'],
         expect="pass", note=""),
    dict(id="A03", spec="programming.md expression operators",
         req="expression operators $cmp $abs $add $subtract $multiply $divide "
             "$mod $pow $sqrt $ceil $floor $trunc $concat $substr $toLower "
             "$toUpper",
         kind="dir", target=CORE,
         patterns=[r'"\$cmp"', r'"\$abs"', r'"\$add"', r'"\$subtract"',
                   r'"\$multiply"', r'"\$divide"', r'"\$mod"', r'"\$pow"',
                   r'"\$sqrt"', r'"\$ceil"', r'"\$floor"', r'"\$trunc"',
                   r'"\$concat"', r'"\$substr"', r'"\$toLower"', r'"\$toUpper"'],
         expect="pass", note="expression operators completed in exprValue (#38)"),
    # --- REST API: rest-api.md ---
    dict(id="R01", spec="rest-api.md §2 volumes",
         req="GET / lists volumes", kind="file", target=WEB,
         patterns=[r"routeVolumes", r'cleanPath == "/"'], expect="pass",
         note=""),
    dict(id="R02", spec="rest-api.md §2.1 datasets",
         req="GET /{volume}/ lists datasets", kind="file", target=WEB,
         patterns=[r"routeDatasets"], expect="pass", note=""),
    dict(id="R03", spec="rest-api.md §3 filtering",
         req="items endpoint with find/sort/limit/skip/count",
         kind="file", target=WEB,
         patterns=[r"routeItems", r'"find"', r'"sort"', r'"limit"',
                   r'"skip"', r'"count"'],
         expect="pass", note=""),
    dict(id="R04", spec="rest-api.md §3.1 ($distinct)",
         req="$distinct on array keys in find",
         kind="dir", target=SRC, patterns=[r'"\$distinct"'],
         expect="pass", note="implemented in itemFind (spec gap R04, #39)"),
    dict(id="R05", spec="rest-api.md §4 content access",
         req="GET /{volume}/files/{uid} content (plus thumb/gallery)",
         kind="file", target=WEB,
         patterns=[r"routeContent", r"routeThumb", r"routeGallery"],
         expect="pass", note=""),
    dict(id="R06", spec="rest-api.md §5 authentication",
         req="POST /auth/login issues token",
         kind="file", target=WEB, patterns=[r'"/auth/login"'], expect="pass",
         note=""),
    # --- system keys: handbook.md §2, quickref Best Practice ---
    dict(id="K01", spec="handbook.md §2 / quickref Best Practice (system core)",
         req="system keys uid otime ctime mtime atime utime size hash mime "
             "name parent type tags mode",
         kind="dir", target=SRC,
         patterns=[r'"uid"', r'"otime"', r'"ctime"', r'"mtime"', r'"atime"',
                   r'"utime"', r'"size"', r'"hash"', r'"mime"', r'"name"',
                   r'"parent"', r'"type"', r'"tags"', r'"mode"'],
         expect="pass", note=""),
    dict(id="V01", spec="handbook.md §3.1 (volume name [a-z0-9_-])",
         req="volume names restricted to [a-z0-9_-], upper case mapped to "
             "lowercase",
         kind="file", target=ACCESS,
         patterns=[r"validVolumeName", r"c == '_' \|\| c == '-'",
                   r"std::tolower"],
         expect="pass",
         note="deviation: invalid names are rejected, not truncated"),
    # --- semantics layer: semantics.md §2.1 ---
    dict(id="E01", spec="semantics.md §2.1.1 locations",
         req="location.* handler keys (semantics.locations feed stores under "
             "semantics.locations)",
         kind="dir", target=SRC,
         patterns=[r'"location\.'], expect="pass",
         note="location.* implemented; semantics.locations text feed not"),
    dict(id="E02", spec="semantics.md §2.1.2 entities",
         req="semantic feed: semantics.entities (BuiltInTextSemantics, merged "
             "under semantics.* by itemAnalyze)",
         kind="file", target="src/adapters/extractors/BuiltInTextSemantics.cpp",
         patterns=[r'result\.set\("entities"'], expect="pass",
         note="built-in text feed (#40)"),
    dict(id="E03", spec="semantics.md §2.1.3 timings",
         req="semantic feed: semantics.timings (BuiltInTextSemantics)",
         kind="file", target="src/adapters/extractors/BuiltInTextSemantics.cpp",
         patterns=[r'result\.set\("timings"'], expect="pass",
         note="built-in text feed (#40)"),
    dict(id="E04", spec="semantics.md §2.1.4 quantities",
         req="semantic feed: semantics.quantities (BuiltInTextSemantics)",
         kind="file", target="src/adapters/extractors/BuiltInTextSemantics.cpp",
         patterns=[r'result\.set\("quantities"'], expect="pass",
         note="built-in text feed (#40)"),
    dict(id="E05", spec="semantics.md §2.1.5 sentiments",
         req="semantic feed: semantics.sentiments (BuiltInTextSemantics)",
         kind="file", target="src/adapters/extractors/BuiltInTextSemantics.cpp",
         patterns=[r'result\.set\("sentiments"'], expect="pass",
         note="built-in text feed (#40)"),
    dict(id="E06", spec="semantics.md §2.1.6 topics",
         req="semantic feed: semantics.topics (BuiltInTextSemantics)",
         kind="file", target="src/adapters/extractors/BuiltInTextSemantics.cpp",
         patterns=[r'result\.set\("topics"'], expect="pass",
         note="built-in text feed (#40)"),
    # --- best-practice metadata keys: quickref Best Practice ---
    dict(id="M01", spec="quickref Best Practice (image.*)",
         req="image.* extraction keys (handler 'image' -> image.width/"
             "height/mtime/... via ExtractionService dotted-key prefix)",
         kind="dir", target=EXTRACTORS,
         patterns=[r'return "image"', r'"width"', r'"height"', r"jpegExif"],
         expect="pass", note=""),
    dict(id="M02", spec="quickref Best Practice (text.*)",
         req="text.* keys via 'text.' prefix (text.author/title/...)",
         kind="dir", target=EXTRACTORS,
         patterns=[r'"text\."'], expect="pass", note=""),
    dict(id="M03", spec="quickref Audio & Video (durations)",
         req="audio/video handlers extract duration (audio.duration/"
             "video.duration)",
         kind="dir", target=EXTRACTORS,
         patterns=[r'return "audio"', r'return "video"', r'"duration"'],
         expect="pass", note=""),
    dict(id="M04", spec="quickref Location/GPS (location.city/country/lat/long)",
         req="location.city/country/lat/long keys",
         kind="dir", target=SRC,
         patterns=[r"location\.city", r"location\.country", r"location\.lat",
                   r"location\.long|\"lat\""],
         expect="pass", note=""),
    # --- test harness presence ---
    dict(id="T01", spec="milestones.md testing strategy",
         req="unit tests under tests/ (CTest)",
         kind="exists", target="tests/CMakeLists.txt", expect="pass", note=""),
    dict(id="T02", spec="milestones.md testing strategy",
         req="python e2e suites under tests/e2e_python/",
         kind="dir", target=E2E,
         patterns=[r"test_cli_operations", r"test_fuse_operations",
                   r"test_web_operations", r"test_network_operations"],
         expect="pass", note=""),
]


def check(req, help_text):
    kind = req["kind"]
    if kind == "exists":
        return exists(req["target"])
    if kind == "cli":
        sub = req["target"]
        src = read_text(CLI)
        if not re.search(r'(cmd|sub) == "%s"' % re.escape(sub), src):
            return False
        if help_text is not None and not re.search(
                r"\b%s\b" % re.escape(sub), help_text):
            return False
        return True
    text = read_text(req["target"]) if kind == "file" else read_dir(
        req["target"])
    return all(re.search(p, text) for p in req["patterns"])


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--strict", action="store_true",
                    help="exit 1 if any actual status differs from the "
                         "recorded expectation")
    ap.add_argument("--binary", default=None,
                    help="path to the mfs binary (default: build/src/mfs "
                         "if present)")
    args = ap.parse_args()

    binary = args.binary
    if binary is None:
        candidate = REPO / "build" / "src" / "mfs"
        binary = str(candidate) if candidate.exists() else None
    help_text = None
    if binary and Path(binary).exists():
        try:
            env = dict(os.environ)
            tmp = tempfile.mkdtemp(prefix="metafs-sweep-")
            env["METAFS_ROOT"] = tmp
            env["METAFS_DB"] = os.path.join(tmp, "m.db")
            out = subprocess.run([binary, "help"], capture_output=True,
                                 text=True, timeout=10, env=env)
            text = out.stdout + out.stderr
            if "commands:" in text:
                help_text = text
        except (OSError, subprocess.SubprocessError):
            help_text = None

    rows = []
    for req in REQUIREMENTS:
        actual = "pass" if check(req, help_text) else "gap"
        verdict = "ok" if actual == req["expect"] else "MISMATCH"
        rows.append((req, actual, verdict))

    print("| ID | Spec ref | Requirement | Status | Expected | Verdict |")
    print("|----|----------|-------------|--------|----------|---------|")
    for req, actual, verdict in rows:
        note = (" — " + req["note"]) if req["note"] else ""
        print("| %s | %s | %s | %s | %s | %s%s |" % (
            req["id"], req["spec"], req["req"], actual.upper(),
            req["expect"].upper(), verdict, note))
    n_pass = sum(1 for _, a, _ in rows if a == "pass")
    n_mismatch = sum(1 for _, _, v in rows if v == "MISMATCH")
    print()
    print("%d requirements: %d pass, %d gap, %d expectation mismatches"
          % (len(rows), n_pass, len(rows) - n_pass, n_mismatch))
    if help_text is None:
        print("(no mfs binary found; CLI rows checked statically against "
              "src/adapters/cli/Cli.cpp only)")
    if args.strict and n_mismatch:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
