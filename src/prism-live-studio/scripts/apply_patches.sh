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

obs_dir="${src_dir}/obs-studio"
patch_dir="${src_dir}/prism-live-studio/patches"

if [[ ! -d "${obs_dir}" ]]; then
    echo "obs-studio directory not found: ${obs_dir}" >&2
    exit 1
fi

if [[ ! -d "${patch_dir}" ]]; then
    echo "patch directory not found: ${patch_dir}" >&2
    exit 1
fi

shopt -s nullglob
patches=("${patch_dir}"/*.patch)

if (( ${#patches[@]} == 0 )); then
    echo "no patch files found in ${patch_dir}"
    exit 0
fi

cd "${obs_dir}"

for patch in "${patches[@]}"; do
    patch_name="${patch##*/}"
    echo "applying ${patch_name}"

    if git apply --check "${patch}" >/dev/null 2>&1; then
        git apply "${patch}"
    elif git apply --reverse --check "${patch}" >/dev/null 2>&1; then
        echo "already applied ${patch_name}"
    else
        echo "failed to apply ${patch_name}" >&2
        exit 1
    fi
done

echo "all patches applied."
