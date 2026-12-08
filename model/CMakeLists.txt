# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

zephyr_library_named(model)

zephyr_library_sources(
	get_top_n.cpp
	model_ds_cnn_ops_micro.cpp
	output_postproc.cpp
)

zephyr_library_include_directories(
	.
)

add_dependencies(model zephyr_generated_headers)