#!/usr/bin/env bash
set -euo pipefail
scripts=$(realpath "$(dirname "$0")")
cd "$scripts/../.."
build=$(realpath "${1:?Usage: build.sh BUILD_DIR}")
work=$build/office-src-10
target=$build/bin/onlyoffice
base=third_party/onlyoffice
tree=$base/DesktopEditors
[[ $(uname -sm) == "Linux x86_64" ]] || exit 2
export JOBS=${JOBS:-6}

# Only initialize missing checkouts. Never switch a developer's existing checkout.
initialize() {
    local repo=$1
    shift
    for module in "$@"; do
        if [[ ! -e "$repo/$module/.git" ]]; then
            git -C "$repo" -c submodule.web-apps.url=https://github.com/ONLYOFFICE/web-apps.git \
                submodule update --init --checkout --depth 1 -- "$module"
        fi
    done
}
initialize . "$tree" "$base/build_tools" "$base/core-fonts" "$base/document-templates"
initialize "$tree" core sdkjs web-apps dictionaries desktop-sdk
if [[ -e "$work" ]]; then
    bash "$scripts/prepare.sh" --lock | diff -u "$work/sources.lock" - || {
        echo 'Office source pins changed. Choose a fresh CMake build directory.' >&2
        exit 1
    }
else
    bash "$scripts/prepare.sh" "$work"
fi
cd "$work"
if [[ -e "$target" ]]; then
    cmp sources.lock "$target/sources.lock"
    test -x "$target/converter/x2t"
    test -x "$target/converter/allfontsgen"
    echo "Using staged ONLYOFFICE runtime in $target"
    exit 0
fi

export PRODUCT_VERSION=$(cat build_tools/version)
export BUILD_NUMBER=0
(cd build_tools && python3 configure.py --module core --platform linux_64 --update 0 --config no_tests)
if [[ ! -e .web-built ]]; then
    python3 sdkjs/build/build.py --desktop
    (cd web-apps/translation && python3 merge_and_check.py)
    (cd web-apps/build && npm ci --no-audit --no-fund --fetch-retries=2 &&
        NODE_ENV=production ./node_modules/.bin/grunt)
    touch .web-built
fi
if [[ ! -e .deps-built ]]; then
    bash "$scripts/dependencies.sh"
    touch .deps-built
fi
python3 "$scripts/native.py" --jobs "$JOBS"
python3 "$scripts/stage.py" "$target"
