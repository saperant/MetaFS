#!/bin/sh
# Line coverage of the unit test suite (gcov, no extra dependencies).
#
# Builds an instrumented tree in build-coverage/ (gitignored), runs ctest,
# and prints per-file line coverage for the product sources. src/core is
# the AGENTS.md coverage goal; the adapters below it are informative.
#
# Usage: scripts/coverage.sh [build-dir]
set -e

BUILD_DIR="${1:-build-coverage}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# allow absolute build dirs as well as names relative to the repo root
case "$BUILD_DIR" in
    /*) FULL="$BUILD_DIR" ;;
    *) FULL="$ROOT/$BUILD_DIR" ;;
esac

cmake -B "$FULL" -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_FLAGS="--coverage -O0 -g" >/dev/null
cmake --build "$FULL" --parallel >/dev/null
ctest --test-dir "$FULL" --output-on-failure >/dev/null

cd "$FULL"
rm -f ./*.gcov
for f in $(find . -name '*.gcda'); do gcov -l "$f" >/dev/null 2>&1; done

python3 - <<'EOF'
import glob, collections

stats = collections.defaultdict(lambda: [0, 0])
for g in glob.glob("*.gcov"):
    name = g.split("##")[-1].replace(".gcov", "")
    if "/" in name or not name.endswith(".cpp") or name.startswith("test_"):
        continue
    with open(g, errors="replace") as f:
        for line in f:
            parts = line.split(":", 2)
            if len(parts) < 3:
                continue
            tag = parts[0].strip()
            if tag.startswith("#####"):
                stats[name][1] += 1
            elif tag.isdigit() and tag != "0":
                stats[name][0] += 1
                stats[name][1] += 1

rows = sorted((100.0 * c / t, c, t, n) for n, (c, t) in stats.items() if t)
print(f"{'cov%':>6} {'covered':>8} {'total':>6}  file")
for pct, cov, tot, name in rows:
    print(f"{pct:6.1f} {cov:8d} {tot:6d}  {name}")
total = [(c, t) for _, c, t, _ in rows]
print(f"\nall product sources: "
      f"{100.0 * sum(c for c, _ in total) / sum(t for _, t in total):.1f}%")
EOF
