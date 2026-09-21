#!/bin/bash
# MetaFS FUSE Unmount Script
# Unmounts the MetaFS FUSE filesystem

set -euo pipefail

# Unset LD_LIBRARY_PATH to avoid conflicts with VSCode extension
unset LD_LIBRARY_PATH

# Load environment configuration
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"

# Source the environment file
source "$REPO_ROOT/.env"

echo "Unmounting $METAFS_MOUNT..."

# Check if mounted (standard check)
if mountpoint -q "$METAFS_MOUNT" 2>/dev/null; then
    fusermount -u "$METAFS_MOUNT" 2>/dev/null || umount "$METAFS_MOUNT" 2>/dev/null
    echo "MetaFS unmounted from $METAFS_MOUNT"
    exit 0
fi

# Check for stale mount point (FUSE can leave directory in special state)
# This happens when mount fails or is interrupted
if [ -d "$METAFS_MOUNT" ] && ! mountpoint -q "$METAFS_MOUNT" 2>/dev/null; then
    # Try lazy unmount first
    fusermount -uz "$METAFS_MOUNT" 2>/dev/null || umount -l "$METAFS_MOUNT" 2>/dev/null || true
    sleep 0.5
    # Force remove and recreate the directory
    rmdir "$METAFS_MOUNT" 2>/dev/null || rm -rf "$METAFS_MOUNT"
    mkdir -p "$METAFS_MOUNT"
    echo "Stale mount point cleaned: $METAFS_MOUNT"
    exit 0
fi

# Not mounted and directory doesn't exist or is clean
if [ ! -d "$METAFS_MOUNT" ]; then
    echo "$METAFS_MOUNT does not exist."
    exit 0
fi

echo "$METAFS_MOUNT is not currently mounted."
