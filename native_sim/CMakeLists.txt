# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

if(CONFIG_BOARD_NATIVE_SIM AND CONFIG_FLASH_SIMULATOR)
  zephyr_library_named(app_native_sim)
  zephyr_library_sources(
    flash_sim.cpp
  )
endif()