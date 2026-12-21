#!/usr/bin/env bash
# PRISM Live Studio
# Copyright (c) 2020-present NAVER Corp.
# GPL-2.0

set -euo pipefail

script_path="${BASH_SOURCE[0]}"
script_dir="${script_path%/*}"
if [[ "${script_dir}" == "${script_path}" ]]; then
    script_dir="."
fi
script_dir="$(cd "${script_dir}" && pwd)"
src_dir="$(cd "${script_dir}/../.." && pwd)"

themes_src="${src_dir}/prism-live-studio/themes"
themes_dest="${src_dir}/obs-studio/frontend/data/themes"

if [[ ! -d "${themes_src}" ]]; then
    echo "theme source directory not found: ${themes_src}" >&2
    exit 1
fi

mkdir -p "${themes_dest}"

cp -a "${themes_src}/." "${themes_dest}/"

echo "themes copied to ${themes_dest}"
