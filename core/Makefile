BINARY_NAME=dms
BINARY_NAME_INSTALL=duxinstall
BUILD_DIR=bin
SHELL_SRC=../quickshell
EMBED_DIR=build/shellembed/dist
CMAKE_BUILD=build
CMAKE_BUILD_ASAN=build-asan
QTRUNTIME ?= $(or $(QTBASE),0)
QTRUNTIME_SRC ?= ../dux-qt-runtime
QTRUNTIME_BUILD ?= build/dux-qt-runtime
QTRUNTIME_LIB = $(QTRUNTIME_BUILD)/src/libdux-qt-runtime.so.0
PREFIX ?= /usr/local
INSTALL_DIR=$(DESTDIR)$(PREFIX)/bin

.PHONY: all build dev build-distro duxinstall build-all sync-shell qtruntime clean-qtruntime test test-asan bench clean install install-duxinstall uninstall help

all: build

sync-shell:
	@test -e $(SHELL_SRC)/DCommon/Widgets/DIcon.qml || { echo "DCommon missing: run git submodule update --init"; exit 1; }
	@rm -rf $(EMBED_DIR)
	@mkdir -p $(EMBED_DIR)
	@tar -C $(SHELL_SRC) --exclude=.qmlls.ini --exclude-from=../scripts/shell-test-excludes.txt -chf - . | tar -C $(EMBED_DIR) -xf -
	@rm -rf $(EMBED_DIR)/.git* $(EMBED_DIR)/.github
	@rm -rf $(EMBED_DIR)/tests
	@find $(EMBED_DIR) -type d \( -name .claude -o -name .vscode \) -prune -exec rm -rf {} +
	@rm -f $(EMBED_DIR)/AGENTS.md $(EMBED_DIR)/qmlformat-all.sh
	@rm -f $(EMBED_DIR)/scripts/i18nsync.py $(EMBED_DIR)/scripts/build-vscode-vsix.sh $(EMBED_DIR)/scripts/qmllint-entrypoints.sh
	@rm -f $(EMBED_DIR)/scripts/spam-notifications.sh $(EMBED_DIR)/scripts/verify-notifications.sh
	@rm -f $(EMBED_DIR)/translations/*.py $(EMBED_DIR)/translations/WORKFLOW.md
	@cd $(EMBED_DIR) && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum | cut -c1-16 > .dankrev

ifeq ($(QTRUNTIME),0)
QTRUNTIME_DEP =
else
QTRUNTIME_DEP = qtruntime
endif

qtruntime:
	@test -f $(QTRUNTIME_SRC)/CMakeLists.txt || { echo "dux-qt-runtime missing: run git submodule update --init"; exit 1; }
	@cmake -S $(QTRUNTIME_SRC) -B $(QTRUNTIME_BUILD) -GNinja -DCMAKE_BUILD_TYPE=Release \
		-DDISTRIBUTOR=$(BINARY_NAME)-source -DGIT_REVISION=$$(git -C $(QTRUNTIME_SRC) rev-parse --short=8 HEAD 2>/dev/null || echo unknown)
	@cmake --build $(QTRUNTIME_BUILD)
	@mkdir -p $(BUILD_DIR)
	@strip --strip-unneeded -o $(BUILD_DIR)/libdux-qt-runtime.so.0 $(QTRUNTIME_LIB)

clean-qtruntime:
	@rm -rf $(QTRUNTIME_BUILD) $(BUILD_DIR)/libdux-qt-runtime.so.0

$(CMAKE_BUILD)/build.ninja: CMakeLists.txt tests/CMakeLists.txt
	@cmake -S . -B $(CMAKE_BUILD) -GNinja -DCMAKE_BUILD_TYPE=Release

build: $(CMAKE_BUILD)/build.ninja $(QTRUNTIME_DEP)
	@echo "Building $(BINARY_NAME) (C++20)..."
	@cmake --build $(CMAKE_BUILD) --target $(BINARY_NAME)
	@mkdir -p $(BUILD_DIR)
	@strip --strip-unneeded -o $(BUILD_DIR)/$(BINARY_NAME) $(CMAKE_BUILD)/$(BINARY_NAME)
	@echo "Build complete: $(BUILD_DIR)/$(BINARY_NAME)"

dev: build

build-distro: build

duxinstall: $(CMAKE_BUILD)/build.ninja
	@echo "Building $(BINARY_NAME_INSTALL) (C++20)..."
	@cmake --build $(CMAKE_BUILD) --target $(BINARY_NAME_INSTALL)
	@mkdir -p $(BUILD_DIR)
	@strip --strip-unneeded -o $(BUILD_DIR)/$(BINARY_NAME_INSTALL) $(CMAKE_BUILD)/$(BINARY_NAME_INSTALL)
	@echo "Build complete: $(BUILD_DIR)/$(BINARY_NAME_INSTALL)"

build-all: build duxinstall

test: $(CMAKE_BUILD)/build.ninja
	@cmake --build $(CMAKE_BUILD) --target dms duxinstall dms_cpp_tests
	@ctest --test-dir $(CMAKE_BUILD) --output-on-failure

test-asan:
	@cmake -S . -B $(CMAKE_BUILD_ASAN) -GNinja -DCMAKE_BUILD_TYPE=Debug -DDMS_ENABLE_ASAN=ON -DDMS_BUILD_BENCH=OFF
	@cmake --build $(CMAKE_BUILD_ASAN) --target dms duxinstall dms_cpp_tests
	@ctest --test-dir $(CMAKE_BUILD_ASAN) --output-on-failure

bench: $(CMAKE_BUILD)/build.ninja
	@cmake --build $(CMAKE_BUILD) --target dms_cpp_bench
	@./$(CMAKE_BUILD)/tests/dms_cpp_bench

clean:
	@rm -rf $(CMAKE_BUILD) $(CMAKE_BUILD_ASAN) $(BUILD_DIR)/$(BINARY_NAME) $(BUILD_DIR)/$(BINARY_NAME_INSTALL)

install: build
	@install -D -m 755 $(BUILD_DIR)/$(BINARY_NAME) $(INSTALL_DIR)/$(BINARY_NAME)

install-duxinstall: duxinstall
	@install -D -m 755 $(BUILD_DIR)/$(BINARY_NAME_INSTALL) $(INSTALL_DIR)/$(BINARY_NAME_INSTALL)

uninstall:
	@rm -f $(INSTALL_DIR)/$(BINARY_NAME) $(INSTALL_DIR)/$(BINARY_NAME_INSTALL)

help:
	@echo "C++20 DMS Core Targets: build, duxinstall, build-all, test, test-asan, bench, qtruntime, clean, install"
