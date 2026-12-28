#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

usage() {
    echo "Usage: $0 <standalone-build-dir> <output.zip> [--legacy-dtb-migration]" >&2
    exit 2
}

[[ $# -ge 2 ]] || usage

assets=$(realpath "$1")
output=$(realpath -m "$2")
shift 2
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(realpath -m "${ANYKERNEL_WORK:-$root/../SAKURA_ANYKERNEL}")
template="$work/AnyKernel3"
repository=https://github.com/Madara273/AnyKernel3.git
branch=sakura-beyond-7.3
revision=a5ea66d34bc1c7c8ea25bacfb5c65953028622bd
for option in "$@"; do
    case "$option" in
        --legacy-dtb-migration) revision=24fbd1de7027421bd6db40020eb52a24d75077c9 ;;
        *) usage ;;
    esac
done

for file in Image dtb.img dtbo.img; do
    if [[ ! -s "$assets/$file" ]]; then
        echo "Missing standalone build artifact: $assets/$file" >&2
        exit 1
    fi
done

if [[ ! -e "$template/.git" ]]; then
    mkdir -p "$work"
    git clone --depth=1 --single-branch --branch "$branch" "$repository" "$template"
fi
if ! git -C "$template" cat-file -e "$revision^{commit}" 2>/dev/null; then
    git -C "$template" fetch --depth=1 "$repository" "$revision"
fi

stage=$(mktemp -d)
trap 'find "$stage" -depth -delete' EXIT
git -C "$template" archive "$revision" LICENSE META-INF anykernel.sh banner tools |
    tar -xf - -C "$stage"
install -m644 "$assets/Image" "$assets/dtbo.img" "$stage/"
install -m644 "$assets/dtb.img" "$stage/dtb"
install -m644 "$assets/dtb.img" "$stage/dtb.img"
(
    cd "$stage"
    zip -q -r payload.zip LICENSE META-INF anykernel.sh banner tools Image dtb dtb.img dtbo.img
    unzip -tqq payload.zip
)
mv -- "$stage/payload.zip" "$output"
