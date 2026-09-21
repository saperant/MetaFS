#!/bin/bash
# MetaFS FUSE Mount Script
# Mounts a MetaFS volume via FUSE

set -euo pipefail

# Unset LD_LIBRARY_PATH to avoid conflicts with VSCode extension
unset LD_LIBRARY_PATH

# Load environment configuration
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"

# Source the environment file
source "$REPO_ROOT/.env"

VOLUME=${1:-main}

FUSE_BIN="$REPO_ROOT/build/src/metafs-fuse"

# Ensure directories exist
mkdir -p "$METAFS_ROOT"
mkdir -p "$METAFS_MOUNT"

echo "Mounting MetaFS volume '$VOLUME' at $METAFS_MOUNT..."

# Check if mount point exists
if [ ! -d "$METAFS_MOUNT" ]; then
    echo "Error: Mount point $METAFS_MOUNT does not exist."
    echo "Run: mkdir -p $METAFS_MOUNT"
    exit 1
fi

# Check if already mounted
if mountpoint -q "$METAFS_MOUNT"; then
    echo "Error: $METAFS_MOUNT is already mounted."
    echo "Use: $SCRIPT_DIR/umount-fuse.sh to unmount first."
    exit 1
fi

# Check if metafs-fuse binary exists
if [ ! -x "$FUSE_BIN" ]; then
    echo "Error: FUSE binary not found at $FUSE_BIN"
    echo "FUSE3 development headers are required to build metafs-fuse."
    echo ""
    echo "On Fedora/RHEL/CentOS:"
    echo "  sudo dnf install fuse3-devel"
    echo ""
    echo "On Debian/Ubuntu:"
    echo "  sudo apt-get install libfuse3-dev"
    echo ""
    echo "Then rebuild:"
    echo "  cd $REPO_ROOT && make build"
    exit 1
fi

# Mount the filesystem
"$FUSE_BIN" --volume="$VOLUME" "$METAFS_MOUNT"

echo "MetaFS volume '$VOLUME' mounted at $METAFS_MOUNT"
echo "To unmount: $SCRIPT_DIR/umount-fuse.sh"
