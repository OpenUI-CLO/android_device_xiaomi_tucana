#!/bin/bash
# Copyright (C) 2026 The OpenUI Project
# SPDX-License-Identifier: Apache-2.0
#
# OpenUI (tucana): build environment that "source build/envsetup.sh" needs on this CLO tree, so that a fresh
# checkout builds with just "lunch openui_tucana-bp2a-userdebug" and "m".
#
# - ALLOW_MISSING_DEPENDENCIES: Soong still stops on libcryptfs_hw (vendor/qcom/opensource/commonsys/cryptfs_hw),
#   asked for by modules this device does not install. A default only: a value already in the environment wins.
#   To be dropped once that dependency is resolved.
# - SDCLANG_CONFIG / SDCLANG_AE_CONFIG, which CLO's Soong requires, are set by
#   device/qcom/common/cuttlestone/vendorsetup.sh (sourced before this file); nothing to do here.
# - GOMEMLIMIT: soft memory limit that build/soong passes on to soong_build, so that the Go GC works harder
#   before the Soong analysis runs out of RAM. Default 90% of MemTotal; a value already in the environment wins.

export ALLOW_MISSING_DEPENDENCIES="${ALLOW_MISSING_DEPENDENCIES:-true}"
if [ -z "${GOMEMLIMIT:-}" ]; then
  _openui_mem_kb=$(awk '/^MemTotal:/ {print $2}' /proc/meminfo 2>/dev/null)
  [ -n "$_openui_mem_kb" ] && export GOMEMLIMIT="$((_openui_mem_kb * 9 / 10 / 1024))MiB"
  unset _openui_mem_kb
fi
