#!/bin/bash
# MetaFS Development Environment Cleanup Script
# Removes the development environment (DB, storage, mount point)

set -euo pipefail

# Unset LD_LIBRARY_PATH to avoid conflicts with VSCode extension
unset LD_LIBRARY_PATH

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"

# Source the environment file to get paths
source "$REPO_ROOT/.env"

echo "Cleaning MetaFS development environment..."
echo "=========================================="

# Unmount if mounted
if mountpoint -q "$METAFS_MOUNT" 2>/dev/null; then
    echo "Unmounting $METAFS_MOUNT..."
    fusermount -u "$METAFS_MOUNT" || umount "$METAFS_MOUNT" || true
fi

# Remove development directories
echo "Removing $METAFS_ROOT..."
rm -rf "$METAFS_ROOT"

echo "Removing $METAFS_MOUNT..."
rm -rf "$METAFS_MOUNT"

echo ""
echo "Development environment cleaned."
echo "To recreate: $REPO_ROOT/scripts/setup-dev.sh"
