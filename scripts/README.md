# MetaFS Development Scripts

This directory contains helper scripts for setting up and using MetaFS in a development environment.

## Quick Start

1. **Initial Setup** (first time only):
   ```bash
   # Build and initialize the development environment
   make setup
   
   # Or use the setup script directly
   ./scripts/setup-dev.sh
   ```

2. **Using the CLI**:
   ```bash
   # Option 1: Use the wrapper script
   ./scripts/mfs-dev <command> [args]
   
   # Option 2: Source the environment and run directly
   source .env
   ./build/src/mfs <command> [args]
   
   # Option 3: Use the Makefile target
   make dev-cli ARGS="<command> [args]"
   ```

3. **Mounting FUSE**:
   ```bash
   # Mount the filesystem
   ./scripts/mount-fuse.sh [volume_name]
   
   # Or use the Makefile target
   make dev-mount
   
   # Unmount the filesystem
   ./scripts/umount-fuse.sh
   
   # Or use the Makefile target
   make dev-umount
   ```

4. **Cleaning up development data**:
   ```bash
   # Remove development environment (DB, storage, mount point)
   ./scripts/clean-dev.sh
   
   # Or use the Makefile target
   make clean-dev
   ```

5. **Uninstalling system-wide binaries**:
   ```bash
   # Uninstall binaries installed via make install
   ./scripts/uninstall.sh [prefix]
   
   # Or use the Makefile target
   make uninstall PREFIX=/path/to/prefix
   
   # Default is /usr/local
   make uninstall
   ```

## Spec Conformance

Check the implementation against the extracted metafs.org specification
(`docs/spec/`):

```bash
python3 scripts/check_spec_conformance.py            # report
python3 scripts/check_spec_conformance.py --strict   # fail on drift from recorded expectations
```

See `docs/plans/spec-conformance.md` for the method and current status.

## Environment Variables

The development environment uses the following variables (defined in `.env`):

- `METAFS_ROOT` - Storage root directory (`~/.config/MetaFS`)
- `METAFS_DB` - SQLite database path (`~/.config/MetaFS/metafs.db`)
- `METAFS_MOUNT` - FUSE mount point (`~/MetaFS`)

## Makefile Targets

The Makefile includes several development-specific targets:

- `make setup` or `make dev-setup` - Setup development environment (build, create dirs, init DB)
- `make dev-cli ARGS="..."` - Run CLI with development environment
- `make dev-mount` - Mount FUSE with development configuration
- `make dev-umount` - Unmount FUSE
- `make clean-dev` - Remove development environment (DB, storage, mount point)
- `make uninstall PREFIX=/path` - Uninstall system-wide binaries (default: /usr/local)
- `make help` - Show all available targets

## Rebinding After Rebuild

After rebuilding the software (e.g., after code changes), you don't need to re-run the setup:

1. Rebuild:
   ```bash
   make build
   ```

2. Continue using the existing environment:
   ```bash
   # The existing database and configuration remain intact
   ./scripts/mfs-dev volumes list
   ```

3. If you want to reset everything:
   ```bash
   make clean-dev
   make setup
   
   # Or manually remove specific files
   rm -rf ~/.config/MetaFS/metafs.db
   make setup
   ```

## Configuration Location

All development data is stored in:
- **Configuration & Database**: `~/.config/MetaFS/`
  - `metafs.db` - SQLite database
  - Data storage directory
- **Mount Point**: `~/MetaFS`

These locations can be changed by editing the `.env` file.
