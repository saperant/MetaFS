#!/bin/bash
# MetaFS Development Setup Script
# This script initializes a development environment for MetaFS

set -euo pipefail

# Unset LD_LIBRARY_PATH to avoid conflicts with VSCode extension
unset LD_LIBRARY_PATH

# Load environment configuration
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"

# Source the environment file
source "$REPO_ROOT/.env"

echo "Setting up MetaFS development environment..."
echo "============================================"

# Create directories if they don't exist
echo "Creating directories..."
mkdir -p "$METAFS_ROOT"
mkdir -p "$METAFS_MOUNT"

# Build the project
echo ""
echo "Building MetaFS..."
cd "$REPO_ROOT"
make build

# Check if we need to initialize the database
echo ""
if [ ! -f "$METAFS_DB" ]; then
    echo "Initializing database at $METAFS_DB..."
    # Create a default volume
    echo "Creating default volume 'main'..."
    "$REPO_ROOT/build/src/mfs" volume create main
    echo "Database initialized with default volume 'main'."
else
    echo "Database already exists at $METAFS_DB"
    # Check if we have any volumes
    VOLUMES=$("$REPO_ROOT/build/src/mfs" volumes list 2>/dev/null | grep -o '"[^"]*"' | tr -d '"' || true)
    if [ -z "$VOLUMES" ]; then
        echo "No volumes found, creating default volume 'main'..."
        "$REPO_ROOT/build/src/mfs" volume create main
    else
        echo "Existing volumes: $VOLUMES"
    fi
fi

echo ""
echo "Development environment setup complete!"
echo "========================================="
echo ""
echo "To use MetaFS:"
echo "  1. Source the environment: source $REPO_ROOT/.env"
echo "  2. Use the CLI: $REPO_ROOT/build/src/mfs <command>"
echo "  3. Mount FUSE: $REPO_ROOT/scripts/mount-fuse.sh"
echo ""
echo "Environment variables set:"
echo "  METAFS_ROOT=$METAFS_ROOT"
echo "  METAFS_DB=$METAFS_DB"
echo "  METAFS_MOUNT=$METAFS_MOUNT"
