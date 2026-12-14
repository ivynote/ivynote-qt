# Thin wrapper around CMake; `make help` lists the targets.
BUILD_DIR   ?= build
BUILD_TYPE  ?= Release
GENERATOR   ?= Ninja
PREFIX      ?= /usr/local
CMAKE_FLAGS ?=
# Server binary for the integration tests, e.g. ../ivynote/ivynote
IVY_SERVER_BIN ?=

# AppImage / DMG use separate build trees and always configure them so changed
# version/dependency flags cannot silently reuse an old CMake cache.
APPIMAGE_BUILD_DIR ?= build-appimage
DMG_BUILD_DIR ?= build-macos
OUT_DIR ?= dist
TOOLS_DIR ?= $(CURDIR)/tools
export TOOLS_DIR
VERSION ?= $(shell sh packaging/linux/version.sh)
APPIMAGE_PREFIX_PATH ?= $(DEPS);$(QT_ROOT_DIR)
DMG_PREFIX_PATH ?= $(DEPS);$(QT_ROOT_DIR)
MACOS_ARCHS ?=
MACOS_DEPLOYMENT_TARGET ?= 12.0
UNAME_S := $(shell uname -s)

# Every build first syncs the shared render spec from ivynote into spec/render/
# and stamps spec/render/VERSION (see scripts/sync-render-spec.sh): ../ivynote if
# present, else ivynote@IVYNOTE_SPEC_REF from GitHub. Commit spec/render with
# your change. With CI set (or IVYNOTE_SPEC_SYNC=0) it only checks the committed
# copy against the stamp, so CI and release builds ship exactly what is committed.
IVYNOTE_SPEC_REF ?= main
export IVYNOTE_SPEC_REF

.PHONY: appimage-tools appimage dmg help build debug configure run test test-integration install clean rebuild sync-spec check-spec

help:
	@echo "make build              Release build in $(BUILD_DIR)/"
	@echo "make sync-spec          Sync spec/render from ivynote (every build does this first)"
	@echo "make check-spec         Check spec/render matches spec/render/VERSION"
	@echo "make appimage [VERSION=x.y.z]  Build, test and package Linux AppImage into $(OUT_DIR)/"
	@echo "make appimage-tools     Download missing AppImage packaging tools"
	@echo "make dmg [VERSION=x.y.z]       Build, test and package macOS DMG into $(OUT_DIR)/"
	@echo "make debug              Debug build in build-debug/"
	@echo "make run                Build and start the app"
	@echo "make test               Build and run all tests (integration skipped without IVY_SERVER_BIN)"
	@echo "make test-integration IVY_SERVER_BIN=/path/to/ivynote"
	@echo "make install PREFIX=..  Install the app (default $(PREFIX))"
	@echo "make clean / rebuild"

sync-spec:
	bash scripts/sync-render-spec.sh

check-spec:
	bash scripts/sync-render-spec.sh --check

$(BUILD_DIR)/CMakeCache.txt: | sync-spec
	cmake -S . -B $(BUILD_DIR) -G "$(GENERATOR)" -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
		-DCMAKE_INSTALL_PREFIX=$(PREFIX) -DCMAKE_EXPORT_COMPILE_COMMANDS=ON $(CMAKE_FLAGS)

configure: sync-spec $(BUILD_DIR)/CMakeCache.txt

build: configure
	cmake --build $(BUILD_DIR)

debug:
	$(MAKE) build BUILD_DIR=build-debug BUILD_TYPE=Debug

run: build
ifeq ($(UNAME_S),Darwin)
	./$(BUILD_DIR)/Ivynote.app/Contents/MacOS/Ivynote
else
	./$(BUILD_DIR)/ivynote
endif

test: build
	QT_QPA_PLATFORM=offscreen IVY_SECRETS_IN_FILE=1 IVY_SERVER_BIN=$(IVY_SERVER_BIN) ctest --test-dir $(BUILD_DIR) --output-on-failure

test-integration: build
	@test -n "$(IVY_SERVER_BIN)" || { echo "set IVY_SERVER_BIN=/path/to/ivynote"; exit 1; }
	QT_QPA_PLATFORM=offscreen IVY_SECRETS_IN_FILE=1 IVY_SERVER_BIN=$(IVY_SERVER_BIN) ctest --test-dir $(BUILD_DIR) -R integration --output-on-failure

install: build
	cmake --install $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR) build-debug

rebuild: clean build

appimage: sync-spec
	cmake -S . -B "$(APPIMAGE_BUILD_DIR)" -G "$(GENERATOR)" -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
		-DIVY_VERSION="$(VERSION)" -DCMAKE_PREFIX_PATH="$(APPIMAGE_PREFIX_PATH)" $(CMAKE_FLAGS)
	cmake --build "$(APPIMAGE_BUILD_DIR)"
	QT_QPA_PLATFORM=offscreen IVY_SECRETS_IN_FILE=1 ctest --test-dir "$(APPIMAGE_BUILD_DIR)" --output-on-failure
	packaging/linux/build-appimage.sh "$(APPIMAGE_BUILD_DIR)" "$(VERSION)" "$(OUT_DIR)"

appimage-tools:
	bash packaging/linux/prepare-appimage-tools.sh

dmg: sync-spec
	cmake -S . -B "$(DMG_BUILD_DIR)" -G "$(GENERATOR)" -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
		-DIVY_VERSION="$(VERSION)" -DCMAKE_PREFIX_PATH="$(DMG_PREFIX_PATH)" \
		-DCMAKE_OSX_DEPLOYMENT_TARGET="$(MACOS_DEPLOYMENT_TARGET)" \
		$(if $(MACOS_ARCHS),-DCMAKE_OSX_ARCHITECTURES="$(MACOS_ARCHS)") $(CMAKE_FLAGS)
	cmake --build "$(DMG_BUILD_DIR)"
	QT_QPA_PLATFORM=offscreen IVY_SECRETS_IN_FILE=1 ctest --test-dir "$(DMG_BUILD_DIR)" --output-on-failure
	packaging/macos/build-dmg.sh "$(DMG_BUILD_DIR)" "$(VERSION)" "$(OUT_DIR)"
