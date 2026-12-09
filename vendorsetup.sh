#!/bin/bash
# Copyright (C) 2026 The OpenUI Project
# SPDX-License-Identifier: Apache-2.0
#
# OpenUI (tucana): build environment that "source build/envsetup.sh" needs on this CLO tree, so that a fresh
# checkout builds with just "lunch openui_tucana-bp2a-userdebug" and "m". Anything already set in the
# environment wins: the values below are defaults only, so a build with its own environment does not change.
#
# - SDCLANG_CONFIG / SDCLANG_AE_CONFIG: CLO's Soong requires both. Unset, soong_ui turns them into the root of
#   the tree and soong_build fails ("read <tree>: is a directory"). These configs keep Snapdragon LLVM (a
#   proprietary toolchain that no module of the open tree asks for) off.
# - ALLOW_MISSING_DEPENDENCIES: Soong still stops on libcryptfs_hw (vendor/qcom/opensource/commonsys/cryptfs_hw),
#   asked for by modules this device does not install. To be dropped once that dependency is resolved.

openui_tucana_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export SDCLANG_CONFIG="${SDCLANG_CONFIG:-$openui_tucana_dir/build/sdclang.json}"
export SDCLANG_AE_CONFIG="${SDCLANG_AE_CONFIG:-$openui_tucana_dir/build/sdclang-ae.json}"
export ALLOW_MISSING_DEPENDENCIES="${ALLOW_MISSING_DEPENDENCIES:-true}"
unset openui_tucana_dir
