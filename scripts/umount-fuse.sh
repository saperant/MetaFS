#!/bin/bash
# MetaFS FUSE Unmount Script
# Unmounts the MetaFS FUSE filesystem

set -euo pipefail

# Load environment configuration
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"

# Source the environment file
source "$REPO_ROOT/.env"

echo "Unmounting $METAFS_MOUNT..."

# Check if mounted
if ! mountpoint -q "$METAFS_MOUNT"; then
    echo "$METAFS_MOUNT is not currently mounted."
    exit 0
fi

# Unmount the filesystem
fusermount -u "$METAFS_MOUNT" || umount "$METAFS_MOUNT"

echo "MetaFS unmounted from $METAFS_MOUNT"
