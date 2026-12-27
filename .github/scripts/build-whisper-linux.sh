#!/usr/bin/env bash

set -euo pipefail

config="${1:-RelWithDebInfo}"
out_dir="${2:-.deps/whisper}"

project_root="$(realpath "$(dirname "${BASH_SOURCE[0]}")/../..")"
build_path="${project_root}/build_whisper"

cmake_args=(
  -DCMAKE_BUILD_TYPE="${config}"
  -DCMAKE_INSTALL_PREFIX="${project_root}/${out_dir}"
  -DCMAKE_INSTALL_LIBDIR=lib
  # Must match the flags of the linux-ci-x86_64 preset
  -DCMAKE_C_FLAGS="-march=x86-64 -mtune=generic"
  -DCMAKE_CXX_FLAGS="-march=x86-64 -mtune=generic"
  -DCMAKE_POSITION_INDEPENDENT_CODE=ON
  # Avoid symbol clashes with other plugins that bundle ggml
  -DCMAKE_C_VISIBILITY_PRESET=hidden
  -DCMAKE_CXX_VISIBILITY_PRESET=hidden
  -DCMAKE_VISIBILITY_INLINES_HIDDEN=ON
  -DBUILD_SHARED_LIBS=OFF
  -DWHISPER_BUILD_TESTS=OFF
  -DWHISPER_BUILD_EXAMPLES=OFF
  -DGGML_CCACHE=OFF
  -DGGML_NATIVE=OFF
  -DGGML_VULKAN=ON
)

cmake -S "${project_root}/deps/whisper.cpp" -B "${build_path}" "${cmake_args[@]}"
cmake --build "${build_path}" --parallel "$(nproc)"
cmake --install "${build_path}"

# whisper-config.cmake requires the bin directory even for static builds
mkdir -p "${project_root}/${out_dir}/bin"
