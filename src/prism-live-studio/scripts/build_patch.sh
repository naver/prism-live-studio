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
patch_basename="obs-studio-changes"

if [[ ! -d "${obs_dir}" ]]; then
    echo "obs-studio directory not found: ${obs_dir}" >&2
    exit 1
fi

if ! git -C "${obs_dir}" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    echo "obs-studio is not a git work tree: ${obs_dir}" >&2
    exit 1
fi

mkdir -p "${patch_dir}"

if git -C "${obs_dir}" diff --quiet HEAD -- .; then
    echo "no tracked changes found in ${obs_dir}"
    exit 0
fi

patch_file=""
for ((index = 1; index <= 9999; index++)); do
    patch_prefix="$(printf "%04d" "${index}")"
    matches=("${patch_dir}/${patch_prefix}-"*.patch)
    if [[ ! -e "${matches[0]}" ]]; then
        patch_file="${patch_dir}/${patch_prefix}-${patch_basename}.patch"
        break
    fi
done

if [[ -z "${patch_file}" ]]; then
    echo "failed to find an unused patch name in ${patch_dir}" >&2
    exit 1
fi

git -C "${obs_dir}" diff --binary HEAD --output="${patch_file}" -- .

if ! git -C "${obs_dir}" apply --reverse --check "${patch_file}" >/dev/null 2>&1; then
    echo "created patch, but reverse check failed: ${patch_file}" >&2
    exit 1
fi

echo "created patch: ${patch_file}"
