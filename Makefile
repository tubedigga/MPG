# SPDX-License-Identifier: AGPL-3.0-only
# Sample Glitch on the sample-base runtime (submodule at base/).
# Requires: git submodule update --init, then ./scripts/build-sample-glitch.sh (Docker).
BASE_SRC := base/src
TARGET := build/sample-glitch
APP_SOURCES := $(wildcard src/*.cpp src/*/*.cpp src/*/*/*.cpp)
include base/base.mk
