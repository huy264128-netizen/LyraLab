#!/usr/bin/env bash
# Materialize the pinned sources in build_tools' sibling layout.
# Run from the LyraLab repository root. Never build inside the submodules.
set -euo pipefail
if [[ $# != 1 || ( "$1" != --lock && ( -e "$1" || -L "$1" ) ) ]]; then
    echo "Usage: bash tools/onlyoffice/prepare.sh NEW_WORKSPACE" >&2
    exit 2
fi
dest=$1
base=third_party/onlyoffice
tree=$base/DesktopEditors

check_pin() {
    local repo=$1 module=$2 expected actual
    expected=$(git -C "$repo" rev-parse ":$module")
    actual=$(git -C "$repo/$module" rev-parse HEAD)
    if [[ "$expected" != "$actual" ]]; then
        echo "Submodule missing or at the wrong revision: $repo/$module" >&2
        exit 1
    fi
}

for name in DesktopEditors build_tools core-fonts document-templates; do
    check_pin . "$base/$name"
done
for name in core sdkjs web-apps dictionaries desktop-sdk; do
    check_pin "$tree" "$name"
    if ! git -C "$tree" diff --cached --quiet HEAD -- "$name"; then
        echo "DesktopEditors has a staged pin override: $name" >&2
        exit 1
    fi
done

if [[ "$dest" != --lock ]]; then mkdir -p -- "$dest"; fi
export_repo() {
    local repo=$1 name=${1##*/} sha
    sha=$(git -C "$repo" rev-parse HEAD)
    if [[ "$dest" != --lock ]]; then
        mkdir -- "$dest/$name"
        git -C "$repo" archive "$sha" | tar -xf - -C "$dest/$name"
    fi
    printf '%s %s\n' "$sha" "$name"
}

if [[ "$dest" != --lock ]]; then exec > "$dest/sources.lock"; fi
printf '%s DesktopEditors\n' "$(git -C "$tree" rev-parse HEAD)"
for name in build_tools core-fonts document-templates; do
    export_repo "$base/$name"
done
for name in core sdkjs web-apps dictionaries desktop-sdk; do
    export_repo "$tree/$name"
done
