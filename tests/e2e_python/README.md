# MetaFS Python E2E Test Suite

This directory contains Python-based end-to-end tests for MetaFS that test the system through actual CLI operations (and potentially FUSE mounts in the future).

## User Stories

The tests are based on user stories documented in `user_stories.md`. Each test corresponds to one or more user stories.

## Test Categories

1. **CLI Operations** (`test_cli_operations.py`):
   - File operations: add, modify, delete, purge
   - Folder operations: create, nested hierarchies
   - Metadata operations: set, get, query
   - Maintenance: fsck, volume info
   - Edge cases: duplicates, special characters, large files

2. **FUSE Operations** (`test_fuse_operations.py`):
   - Mount/unmount filesystem
   - File operations through mount point (add, modify, delete)
   - Directory operations through mount point
   - FUSE-CLI interoperability
   - Nested directory structures
   - Bug regression tests for FUSE-specific issues

3. **Network Operations** (`test_network_operations.py`):
   - Server startup and connectivity
   - Volume operations via network (create, list, drop, info)
   - User authentication (register, login, JWT tokens)
   - File operations via network (put, get, list)
   - Parent flag support via network
   - Concurrent operations

4. **Web Server Operations** (`test_web_operations.py`):
   - HTTP server startup
   - REST API endpoints (GET /, GET /{volume}/, GET /{volume}/items)
   - JWT authentication flow (POST /auth/register, POST /auth/login)
   - Query/filter operations via web
   - Authorization enforcement (401 for unauthenticated access)
   - Datasets endpoint

5. **Metadata Operations** (`test_metadata_operations.py`):
   - JPEG images: metadata, MQL queries, custom fields
   - MP3 audio: metadata, duration queries, smart values
   - PDF books: metadata, categorical queries
   - Cross-type: mixed file types, type-based queries
   - Metadata management: update, remove, tags
   - Histograms: size distributions (`hist key:`, `find -H`, ranges)

6. **Bug Regression Tests**:
   - Tests for specific bugs that have been fixed
   - Ensures bugs don't reappear
7. **Project Workflow** (`test_project_workflow.py`, persona P1):
   - Project tags (US-19), recursive import (US-21), delta sync (US-22)
   - Version recovery after an accidental overwrite (US-25)
   - FUSE tag views on a daemonized mount: the `.tags` tree and
     `.tagviews.json` view paths (US-20)
   - Regression for the daemonized-mount fork/WAL fix: CLI writes made
     while the mount is live must be visible to the mount

8. **Playlist Workflow** (`test_playlist_workflow.py`, persona P4):
   - MP3 metadata and duration extraction (US-24)
   - Tag search and content-addressed duplicate handling (US-35)
   - Ordered playlists with a total-duration report (US-36, US-37)

9. **Reference Library** (`test_reference_library.py`, US-23):
   - Full-text search over PDFs (needs `pdftotext`) and EPUBs
     (needs `unzip`); skips with a message when the tool is missing
   - Shared references visible per project via saved searches
10. **Backup & Recovery** (`test_backup_recovery.py`, personas P5/P7):
    - Portable offline backup with `marc` (content, tags and metadata
      survive the archive round-trip into a fresh volume) (US-39)
    - Integrity after restore: every `fsck` pass reports zero errors
      (US-40)
    - Two-machine delta sync with cross-client dedup, honest about the
      last-writer-wins conflict model (US-45, US-46)
    - `fsck` after a crash; trash must not count as corruption (US-47)
    - Footprint: `fsinfo` and `quota`, including the positional
      `<user>` argument (US-48)

11. **Research Workflow** (`test_research_workflow.py`, persona P2):
    - Citation metadata from an identifier via the admin citation
      command, pointed at a stub here so the suite needs no network
      (US-26)
    - BibTeX (imports straight into Zotero) and CSL JSON export (US-27)
    - Symmetric related papers, saved literature searches that track
      the growing library, and single-copy imports (US-28, US-29, US-30)

12. **Photo & Geo Workflow** (`test_photo_geo_workflow.py`, P3/P6):
    - Image dimensions extracted and queryable with smart ranges;
      histograms over captured keys (US-31, US-34)
    - Thumbnail export as a decodable PNG (US-33)
    - Geo tagging by city name against the Geonames fallback table,
      place and region queries, geo-tagged notes, trip timeline via
      `hist otime` and relative-time smart values (US-32, US-42,
      US-43, US-44)

## Running Tests

### Prerequisites

1. Python 3.6+
2. MetaFS built and installed (or built with `mfs` binary in build directory)
3. Required Python packages (none currently, standard library only)

### Running

```bash
# Run CLI tests
python3 test_cli_operations.py

# Run FUSE tests
python3 test_fuse_operations.py

# Run network tests
python3 test_network_operations.py

# Run web server tests
python3 test_web_operations.py

# Run metadata tests
python3 test_metadata_operations.py

# Run all Python e2e tests
python3 test_cli_operations.py && \
  python3 test_fuse_operations.py && \
  python3 test_network_operations.py && \
  python3 test_web_operations.py && \
  python3 test_metadata_operations.py && \
  python3 test_project_workflow.py && \
  python3 test_playlist_workflow.py && \
  python3 test_reference_library.py && \
  python3 test_backup_recovery.py && \
  python3 test_research_workflow.py && \
  python3 test_photo_geo_workflow.py

# Run specific test module
python3 -m pytest test_cli_operations.py::test_us1_add_file_via_cli -v

# With verbose output
python3 test_cli_operations.py 2>&1 | tee test_results.log
```

### Environment Variables

The tests use temporary directories and environment variables:
- `METAFS_ROOT`: Storage root (set automatically by test harness)
- `METAFS_DB`: SQLite database path (set automatically by test harness)

### Prerequisites

**CLI Tests**:
- MetaFS built (produces `mfs` binary)

**FUSE Tests**:
- MetaFS built with FUSE support (`-DMETAFS_BUILD_FUSE=ON`)
- `metafs-fuse` binary available
- FUSE support in kernel
- Appropriate permissions (root or user namespace support)
- `fusermount` utility available

**Network Tests**:
- MetaFS built (produces `metafs-server` binary)
- OpenSSL available (for crypto operations)
- Free port (default: 21080)

**Web Server Tests**:
- MetaFS built with web support (`-DMETAFS_BUILD_WEB=ON`)
- `metafs-web` binary available
- OpenSSL available (for JWT and TLS)
- Free port (default: 21081)

## Test Development

### Adding a New Test

1. Create a new test function following the pattern:
   ```python
   def test_usX_description(harness):
       """US-X: User story description"""
       # Setup
       volume = "test_unique_name"
       harness.create_volume(volume)
       
       # Test operations
       # ...
       
       # Assertions
       assert condition, "Error message"
       
       print("✓ Test PASSED")
   ```

2. Add the test to the `tests` list in `run_tests()`

### Test Structure

- Each test should create its own volume to avoid conflicts
- Use the `harness` object for all MetaFS operations
- Cleanup is handled automatically by the test harness
- Tests should be independent (no dependencies between tests)

## Bug Fixes Found

The following bugs were discovered and fixed through these tests:

1. **Bug in mfs_main.cpp line 38**: `opts.authEnabled = !remote.empty();` was setting authEnabled to `true` for local mode when it should be `false`. Fixed by setting it explicitly to `false` for LocalAccessApi.
2. **Bug in Cli.cpp printItems**: JSON output wasn't a proper array. Fixed to output a JSON array.
3. **Bug in Cli.cpp cmdTrash**: Didn't handle `-j` flag for JSON output. Fixed to handle the flag.
4. **Bug in Cli.cpp cmdMkdir**: Didn't strip flags from argument. Fixed to strip `--parent` flag.
5. **Bug in FUSE adapter**: Files written via FUSE mount were not persisting to database because the `fuse_open` callback didn't handle `O_CREAT` flag and the `fuse_release` callback didn't create new files. Fixed by:
   - Handling `O_CREAT` flag in `fuse_open` to allow file creation
   - Storing write buffer by path for non-existent files in `writeFile`
   - Handling both existing and new files in `fuse_release`

## Known Issues

1. CLI `put` command doesn't support `--parent` flag yet, limiting nested folder testing
2. CLI `mkdir` command doesn't support `--parent` flag yet
3. FUSE tests may fail if `/etc/fuse.conf` doesn't have `user_allow_other` set (requires root to modify)

## Future Enhancements

- [ ] FUSE mount/unmount tests
- [ ] Concurrent operation tests
- [ ] Performance benchmarks
- [ ] Network mode tests (--remote flag)
- [ ] Authentication tests
- [ ] Stress tests with many files
