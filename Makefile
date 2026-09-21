# MetaFS — helper Makefile wrapping the CMake build.
#
# The CMake build is the source of truth; this file only adds convenience
# targets so common tasks are one command from the repository root.

BUILD_DIR ?= build
BUILD_TYPE ?= Release
JOBS ?= $(shell nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

CMAKE ?= cmake
CTEST ?= ctest

.DEFAULT_GOAL := all
.PHONY: all configure build test check install clean distclean lint help \
         run serve web setup dev-setup dev-mount dev-umount dev-cli clean-dev uninstall

help: ## Show available targets
	@grep -hE '^[a-zA-Z_-]+:.*?## ' $(MAKEFILE_LIST) \
	  | awk 'BEGIN {FS = ":.*?## "}; {printf "  %-12s %s\n", $$1, $$2}'

$(BUILD_DIR)/CMakeCache.txt: configure

configure: ## Configure the CMake build (BUILD_TYPE=Debug|Release, defaults to Release)
	@unset LD_LIBRARY_PATH && $(CMAKE) -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: $(BUILD_DIR)/CMakeCache.txt ## Build everything
	@unset LD_LIBRARY_PATH && $(CMAKE) --build $(BUILD_DIR) --parallel $(JOBS)

all: build ## Build everything (default)

test: build ## Build, then run the unit tests
	$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure

check: test ## Alias for `make test`

install: build ## Install (honors DESTDIR and CMAKE_INSTALL_PREFIX)
	@unset LD_LIBRARY_PATH && $(CMAKE) --install $(BUILD_DIR)

# Uninstall target - removes installed files
# Default prefix is /usr/local, override with PREFIX=/path/to/prefix
PREFIX ?= /usr/local

uninstall: ## Uninstall binaries from PREFIX (default: /usr/local)
	@echo "Uninstalling MetaFS from $(PREFIX)..."
	@rm -f $(PREFIX)/bin/mfs $(PREFIX)/bin/metafs-server $(PREFIX)/bin/metafs-fuse $(PREFIX)/bin/metafs-web 2>/dev/null || true
	@rm -rf $(PREFIX)/include/metafs 2>/dev/null || true
	@rm -f $(PREFIX)/share/doc/metafs/architecture.md $(PREFIX)/share/doc/metafs/security.md $(PREFIX)/share/doc/metafs/milestones.md $(PREFIX)/share/doc/metafs/LICENSE 2>/dev/null || true
	@echo "Uninstalled."

clean: ## Remove build outputs, keep the CMake configuration
	$(CMAKE) --build $(BUILD_DIR) --target clean

distclean: ## Remove the entire build directory
	rm -rf $(BUILD_DIR)

run: build ## Run the mfs CLI (pass ARGS="..." for arguments)
	@unset LD_LIBRARY_PATH && $(BUILD_DIR)/src/mfs $(ARGS)

serve: build ## Start the network Access API server
	@unset LD_LIBRARY_PATH && $(BUILD_DIR)/src/metafs-server

web: build ## Start the web server
	@unset LD_LIBRARY_PATH && $(BUILD_DIR)/src/metafs-web

# Development targets
# These use the development configuration from .env (METAFS_ROOT, METAFS_DB, METAFS_MOUNT)
setup: $(BUILD_DIR)/src/mfs ## Setup development environment (create dirs, init DB and default volume)
	@echo "Setting up development environment..."
	@mkdir -p ~/.config/MetaFS
	@mkdir -p ~/MetaFS
	@if [ ! -f ~/.config/MetaFS/metafs.db ] || [ ! "$$(unset LD_LIBRARY_PATH && METAFS_ROOT=~/.config/MetaFS METAFS_DB=~/.config/MetaFS/metafs.db $(BUILD_DIR)/src/mfs volume list 2>/dev/null)" ]; then \
		unset LD_LIBRARY_PATH && METAFS_ROOT=~/.config/MetaFS METAFS_DB=~/.config/MetaFS/metafs.db $(BUILD_DIR)/src/mfs volume create main; \
	fi

dev-setup: setup ## Alias for setup

dev-cli: $(BUILD_DIR)/src/mfs ## Run CLI with development environment
	@unset LD_LIBRARY_PATH && METAFS_ROOT=~/.config/MetaFS METAFS_DB=~/.config/MetaFS/metafs.db $(BUILD_DIR)/src/mfs $(ARGS)

dev-mount: $(BUILD_DIR)/src/metafs-fuse ## Mount FUSE with development configuration
	@echo "Mounting MetaFS at ~/MetaFS..."
	@if [ ! -x "$(BUILD_DIR)/src/metafs-fuse" ]; then \
		echo "Error: metafs-fuse not built. FUSE3 development headers required."; \
		echo "On Fedora: sudo dnf install fuse3-devel"; \
		echo "On Debian: sudo apt-get install libfuse3-dev"; \
		echo "Then: make build"; \
		exit 1; \
	fi
	@unset LD_LIBRARY_PATH && METAFS_ROOT=~/.config/MetaFS METAFS_DB=~/.config/MetaFS/metafs.db $(BUILD_DIR)/src/metafs-fuse --volume=main ~/MetaFS

dev-umount: ## Unmount FUSE from ~/MetaFS
	@echo "Unmounting ~/MetaFS..."
	fusermount -u ~/MetaFS || umount ~/MetaFS || true

clean-dev: ## Remove development environment (DB and storage in ~/.config/MetaFS)
	@echo "Cleaning development environment..."
	@rm -rf ~/.config/MetaFS
	@rm -rf ~/MetaFS
	@echo "Development environment cleaned."

lint: ## Rebuild and fail if any compiler warnings appear
	@$(CMAKE) --build $(BUILD_DIR) --parallel $(JOBS) --clean-first 2>&1 \
	| grep -E 'warning:' && { echo 'FAIL: warnings found'; exit 1; } \
	|| echo 'no warnings'
