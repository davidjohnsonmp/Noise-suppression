#!/usr/bin/env bash
# Noise Suppression by Hiccup Audio
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Turns a finished build into dist/NoiseSuppression-<version>-macOS.pkg.
#
#   bash packaging/macos/build_pkg.sh <build folder> <output folder>
#
# The work is done by the installer script all Hiccup Audio plug-ins share, in
# hiccup-core, which CMake fetched into the build folder. The welcome and
# conclusion pages in packaging/macos/resources are this plug-in's own.
set -euo pipefail

build_dir="${1:?build folder}"
out_dir="${2:?output folder}"

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd "${script_dir}/../.." && pwd)"

if [[ ! -f "${build_dir}/hiccup-core-path.txt" ]]; then
    echo "Missing ${build_dir}/hiccup-core-path.txt. Configure and build with CMake first." >&2
    exit 1
fi
core_dir="$(cat "${build_dir}/hiccup-core-path.txt")"

exec bash "${core_dir}/packaging/macos/build_pkg.sh" \
    --project NoiseSuppression \
    --name "Noise Suppression" \
    --id noisesuppression \
    --project-dir "${repo_dir}" \
    "${build_dir}" "${out_dir}"
