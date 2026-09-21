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
         run serve web

help: ## Show available targets
	@grep -hE '^[a-zA-Z_-]+:.*?## ' $(MAKEFILE_LIST) \
	  | awk 'BEGIN {FS = ":.*?## "}; {printf "  %-12s %s\n", $$1, $$2}'

$(BUILD_DIR)/CMakeCache.txt: configure

configure: ## Configure the CMake build (BUILD_TYPE=Debug|Release, defaults to Release)
	$(CMAKE) -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: $(BUILD_DIR)/CMakeCache.txt ## Build everything
	$(CMAKE) --build $(BUILD_DIR) --parallel $(JOBS)

all: build ## Build everything (default)

test: build ## Build, then run the unit tests
	$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure

check: test ## Alias for `make test`

install: build ## Install (honors DESTDIR and CMAKE_INSTALL_PREFIX)
	$(CMAKE) --install $(BUILD_DIR)

clean: ## Remove build outputs, keep the CMake configuration
	$(CMAKE) --build $(BUILD_DIR) --target clean

distclean: ## Remove the entire build directory
	rm -rf $(BUILD_DIR)

run: build ## Run the mfs CLI (pass ARGS="..." for arguments)
	$(BUILD_DIR)/src/mfs $(ARGS)

serve: build ## Start the network Access API server
	$(BUILD_DIR)/src/metafs-server

web: build ## Start the web server
	$(BUILD_DIR)/src/metafs-web

lint: ## Rebuild and fail if any compiler warnings appear
	@$(CMAKE) --build $(BUILD_DIR) --parallel $(JOBS) --clean-first 2>&1 \
	| grep -E 'warning:' && { echo 'FAIL: warnings found'; exit 1; } \
	|| echo 'no warnings'
