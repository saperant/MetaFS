# Database Container Testing with Testcontainers

This directory contains test infrastructure for testing MetaFS with PostgreSQL and MariaDB databases using [Testcontainers](https://testcontainers.org/).

## Overview

The `test_database_containers.py` module provides:

1. **Container Management**: Automatic startup and teardown of PostgreSQL and MariaDB containers
2. **Connection Management**: Automatic connection string generation
3. **Health Checks**: Waits for databases to be ready before running tests
4. **Isolation**: Each test run gets fresh containers with clean databases

## Requirements

### Docker
Ensure Docker is installed and running on your local machine:
```bash
docker --version
docker ps
```

### Python Packages
Install the required Python packages:
```bash
# Testcontainers (core dependency)
pip install testcontainers

# For PostgreSQL
pip install psycopg2-binary

# For MariaDB (choose one)
pip install mysql-connector-python
# or
pip install pymysql
```

### MetaFS Build
Build the MetaFS project to have the `mfs` CLI available:
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

## Running Tests

### Strict mode

The tests treat "PostgreSQL adapter not implemented in this build" as a
pass so they can run against any local build. Set
`METAFS_TEST_DB_STRICT=1` to make failures fail (the CI job does this,
since it builds with `-DMETAFS_WITH_POSTGRES=ON`):

```bash
METAFS_TEST_DB_STRICT=1 python3 tests/e2e_python/test_database_containers.py --db postgres
```

### Run all database container tests
```bash
python3 tests/e2e_python/test_database_containers.py
```

### Run PostgreSQL tests only
```bash
python3 tests/e2e_python/test_database_containers.py --db postgres
```

### Run MariaDB tests only
```bash
python3 tests/e2e_python/test_database_containers.py --db mariadb
```

## Test Categories

### Container Connectivity Tests
These tests verify that the containers can start and accept connections:
- `test_postgres_container_connectivity` - Tests PostgreSQL container startup
- `test_mariadb_container_connectivity` - Tests MariaDB container startup

These tests should pass immediately if Docker and the required Python packages are installed.

### MetaFS Integration Tests
These tests verify MetaFS functionality with each database backend:
- `test_postgres_volume_operations` - Volume operations with PostgreSQL
- `test_postgres_item_operations` - Item operations with PostgreSQL
- `test_mariadb_volume_operations` - Volume operations with MariaDB
- `test_mariadb_item_operations` - Item operations with MariaDB

**Note**: These tests will show warnings and skip until the PostgreSQL and MariaDB adapters are implemented in MetaFS (as per the architecture plan in `docs/plans/architecture.md`).

## Container Configuration

### PostgreSQL Container
- **Image**: `postgres:16-alpine` (lightweight Alpine-based image)
- **Default Port**: 5432 (mapped to a random host port)
- **Default Credentials**:
  - Username: `testuser`
  - Password: `testpass`
  - Database: `testdb`

### MariaDB Container
- **Image**: `mariadb:11.4-jammy` (Ubuntu Jammy-based image)
- **Default Port**: 3306 (mapped to a random host port)
- **Default Credentials**:
  - Username: `testuser`
  - Password: `testpass`
  - Database: `testdb`
  - Root Password: `rootpass`

## Environment Variables

The test harness sets up the following environment variables for MetaFS:

### For PostgreSQL
```bash
METAFS_DB=postgresql://testuser:testpass@localhost:<host_port>/testdb
```

### For MariaDB
```bash
METAFS_DB=mysql://testuser:testpass@localhost:<host_port>/testdb
```

## Architecture Integration

According to `docs/plans/architecture.md`, MetaFS is designed with Clean Architecture principles:

```
Adapters:
  - SqliteDatabase     (implemented)
  - PostgresDatabase   (planned)
  - MariaDbDatabase    (planned)
```

The database adapters should implement the following ports (from `src/core/ports/db/`):
- `ItemRepository.hpp` - Item CRUD operations
- `FtsRepository.hpp` - Full-text search indexing
- `UserRepository.hpp` - User management (network mode)
- `SessionRepository.hpp` - Session management (network mode)

### Shared Schema
All database backends should use the same schema (from `docs/plans/architecture.md`):

```sql
CREATE TABLE volumes (
  name     TEXT PRIMARY KEY,
  uid      TEXT NOT NULL,
  ctime    REAL NOT NULL,
  owner_id INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE items (
  uid     TEXT PRIMARY KEY,
  vol     TEXT NOT NULL,
  meta    TEXT NOT NULL,
  deleted INTEGER NOT NULL DEFAULT 0,
  UNIQUE (vol, uid)
);

CREATE TABLE fts (
  word TEXT NOT NULL,
  uid  TEXT NOT NULL,
  vol  TEXT NOT NULL,
  PRIMARY KEY (word, uid, vol)
);

CREATE TABLE users (
  id       INTEGER PRIMARY KEY AUTOINCREMENT,
  username TEXT NOT NULL UNIQUE,
  salt     BLOB NOT NULL,
  hash     BLOB NOT NULL,
  admin    INTEGER NOT NULL DEFAULT 0,
  enabled  INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE sessions (
  token      TEXT PRIMARY KEY,
  user_id    INTEGER NOT NULL,
  created_at REAL NOT NULL,
  expires_at REAL NOT NULL
);
```

## Expected Test Results

### Before PostgreSQL/MariaDB Adapters are Implemented
```
✓ PostgreSQL Container Connectivity PASSED
✓ MariaDB Container Connectivity PASSED
⊘ PostgreSQL Volume Operations SKIPPED (adapter not implemented)
⊘ PostgreSQL Item Operations SKIPPED (adapter not implemented)
⊘ MariaDB Volume Operations SKIPPED (adapter not implemented)
⊘ MariaDB Item Operations SKIPPED (adapter not implemented)

Results: 2 passed, 0 failed, 4 skipped
```

### After PostgreSQL/MariaDB Adapters are Implemented
All 6 tests should pass:
```
✓ PostgreSQL Container Connectivity PASSED
✓ MariaDB Container Connectivity PASSED
✓ PostgreSQL Volume Operations PASSED
✓ PostgreSQL Item Operations PASSED
✓ MariaDB Volume Operations PASSED
✓ MariaDB Item Operations PASSED

Results: 6 passed, 0 failed, 0 skipped
```

## Troubleshooting

### Docker Permission Denied
```
Got permission denied while trying to connect to the Docker daemon socket
```
Solution: Add your user to the docker group or run with sudo:
```bash
sudo usermod -aG docker $USER
newgrp docker
```

### Testcontainers Not Installed
```
ModuleNotFoundError: No module named 'testcontainers'
```
Solution: Install testcontainers:
```bash
pip install testcontainers
```

### psycopg2 Not Installed
```
ImportError: No module named 'psycopg2'
```
Solution: Install psycopg2:
```bash
pip install psycopg2-binary
```

### mysql-connector-python Not Installed
```
ImportError: No module named 'mysql'
```
Solution: Install one of the MySQL clients:
```bash
pip install mysql-connector-python
# or
pip install pymysql
```

### Container Pull Timeout
If containers take too long to pull or start, ensure your Docker daemon is running and you have a stable internet connection.

## CI Integration (Deferred)

As per requirements, GitHub CI integration for database container tests is **deferred** for now. These tests are designed for **local testing only**.

When ready to add to CI, consider:
1. GitHub Actions with Docker-in-Docker (DinD)
2. Service containers for PostgreSQL and MariaDB
3. Proper secrets management for database credentials
4. Test matrix to run against multiple database versions

## References

- [Testcontainers Documentation](https://testcontainers.org/modules/databases/)
- [MetaFS Architecture](docs/plans/architecture.md)
- [MetaFS Specification](docs/spec/README.md)
