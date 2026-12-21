#!/usr/bin/env bash
# Test the extracted desktop package with a fresh cache, offline and read-only.
set -euo pipefail
build=$(realpath "${1:?Usage: verify.sh BUILD_DIR DESKTOP.tar.gz}")
tmp=$(mktemp -d "$build/office-test.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
tar -xzf "${2:?Missing desktop archive}" -C "$tmp"
app=$(dirname "$(find "$tmp" -type f -name LyraLab -print -quit)")
test -x "$app/LyraLab"
test -x "$app/onlyoffice/converter/x2t"
cp "$build/bin/office_offline_test" "$app/"
bwrap --ro-bind /usr /usr --ro-bind /etc /etc --ro-bind /sys /sys \
    --symlink usr/bin /bin --symlink usr/lib /lib --symlink usr/lib /lib64 \
    --dev /dev --proc /proc --tmpfs /tmp --tmpfs /home --dir /home/test \
    --ro-bind "$app" /app --unshare-net --unshare-pid --clearenv \
    --setenv HOME /home/test --setenv PATH /usr/bin --setenv LANG C.UTF-8 \
    --setenv QT_QPA_PLATFORM offscreen --setenv QT_QPA_PLATFORMTHEME generic \
    --setenv QTWEBENGINE_CHROMIUM_FLAGS --disable-gpu --setenv QT_FORCE_STDERR_LOGGING 1 \
    --chdir /app -- /bin/bash -ec '
        test ! -e /opt/onlyoffice
        test ! -e "$HOME/.local/share/onlyoffice"
        for program in x2t allfontsgen; do
            deps=$(LD_LIBRARY_PATH=/app/onlyoffice/converter ldd -r "onlyoffice/converter/$program")
            if grep -E "undefined symbol|not found|/opt/" <<< "$deps"; then exit 1; fi
        done
        # Smoke-test the shipped application before exercising the same Office library.
        result=0
        timeout 3 ./LyraLab || result=$?
        test "$result" -eq 124
        for ext in docx xlsx pptx pdf; do
            ./office_offline_test "$ext"
            echo "$ext passed"
        done
    '
