#!/bin/bash
# MetaFS Uninstall Script
# Removes installed MetaFS binaries and files

set -euo pipefail

# Unset LD_LIBRARY_PATH to avoid conflicts with VSCode extension
unset LD_LIBRARY_PATH

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"

# Default prefix
PREFIX=${1:-/usr/local}

echo "Uninstalling MetaFS from $PREFIX..."

# Remove binaries
BIN_DIR="$PREFIX/bin"
echo "Removing binaries from $BIN_DIR..."
rm -f "$BIN_DIR/mfs" "$BIN_DIR/metafs-server" "$BIN_DIR/metafs-fuse" "$BIN_DIR/metafs-web" 2>/dev/null || true

# Remove headers
rm -rf "$PREFIX/include/metafs" 2>/dev/null || true

# Remove documentation
rm -f "$PREFIX/share/doc/metafs/architecture.md" \
      "$PREFIX/share/doc/metafs/security.md" \
      "$PREFIX/share/doc/metafs/milestones.md" \
      "$PREFIX/share/doc/metafs/LICENSE" 2>/dev/null || true

echo "MetaFS uninstalled from $PREFIX"
