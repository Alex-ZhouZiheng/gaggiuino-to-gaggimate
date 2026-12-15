#!/usr/bin/env bash
# Build the Gaggiuino port's firmware and publish it as a GitHub release of this repository.
#
#   scripts/release_gaggiuino.sh [--prerelease] [--notes FILE] <tag>      e.g. v1.10.0-gaggiuino.2
#
# The tag must be an annotated v* tag on a clean HEAD, so the firmware reports it as its version.
# Assets:
#   version.txt, display-firmware.bin, board-firmware.bin   read by the screen's built-in updater
#                                                           (board-firmware.bin is the dev controller build)
#   gaggimate-gaggiuino-*.bin, SHA256SUMS.txt               for people flashing by hand (see docs/gaggiuino-conversion.md)
#   gaggiuino-tools.zip                                     self-test, wireless and control-log tools (scripts/gaggiuino_*.py)
# GitHub's "latest" release never points at a pre-release, so the built-in updater only offers full releases.
set -euo pipefail

prerelease=()
notes=()
while [[ $# -gt 1 ]]; do
    case "$1" in
        --prerelease) prerelease=(--prerelease); shift ;;
        --notes) notes=(--notes-file "$2"); shift 2 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done
tag="${1:?usage: $0 [--prerelease] [--notes FILE] <tag>}"

cd "$(git rev-parse --show-toplevel)"
[[ -z "$(git status --porcelain)" ]] || { echo "working tree not clean" >&2; exit 1; }
[[ "$(git describe --tags --exact-match --match 'v*' HEAD 2>/dev/null)" == "$tag" ]] ||
    { echo "HEAD is not tagged $tag" >&2; exit 1; }

# embed_webui_pre.py stubs a missing bundle with one byte, and a screen flashed with that has no web UI.
webui=src/display/webassets/web_ui.bin
(( $(stat -c %s "$webui" 2>/dev/null || echo 0) > 100000 )) ||
    { echo "$webui is missing or a stub: run scripts/build_webui.sh" >&2; exit 1; }

for env in controller-gaggiuino controller-gaggiuino-dev display-sunton8048-gaggiuino; do
    pio run -e "$env"
done

out="out/release-$tag"
rm -rf "$out" && mkdir -p "$out"
b=.pio/build
d=$b/display-sunton8048-gaggiuino
cp "$b/controller-gaggiuino/firmware.bin" "$out/gaggimate-gaggiuino-controller.bin"
cp "$b/controller-gaggiuino-dev/firmware.bin" "$out/gaggimate-gaggiuino-controller-dev.bin"
cp "$d/firmware.bin" "$out/gaggimate-gaggiuino-display-sunton8048-app.bin"
esptool="$HOME/.platformio/packages/tool-esptoolpy/esptool.py"
boot_app0="$HOME/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
python3 "$esptool" --chip esp32s3 merge_bin -o "$out/gaggimate-gaggiuino-display-sunton8048-merged.bin" \
    --flash_mode keep --flash_freq keep --flash_size keep \
    0x0 "$d/bootloader.bin" 0x8000 "$d/partitions.bin" 0xe000 "$boot_app0" 0x10000 "$d/firmware.bin"

# Names the built-in updater (lib/OTA, src/display/plugins/WebUIPlugin.h) downloads.
echo "$tag" > "$out/version.txt"
cp "$out/gaggimate-gaggiuino-display-sunton8048-app.bin" "$out/display-firmware.bin"
cp "$out/gaggimate-gaggiuino-controller-dev.bin" "$out/board-firmware.bin"

# The self-test, wireless and control-log tools, for people who do not clone the repository.
python3 -m zipfile -c "$out/gaggiuino-tools.zip" scripts/gaggiuino_tools.py scripts/gaggiuino_selftest.py \
    scripts/gaggiuino_control_log.py

(cd "$out" && sha256sum gaggimate-gaggiuino-*.bin > SHA256SUMS.txt)
for f in "$out"/*.bin; do
    grep -aq "$tag" "$f" || { echo "$f does not carry version $tag" >&2; exit 1; }
done

repo="$(git remote get-url origin | sed -E 's#(git@github.com:|https://github.com/)##; s#\.git$##')"
git push origin "$tag"
gh release create "$tag" -R "$repo" --title "$tag" "${prerelease[@]}" "${notes[@]}" "$out"/*

# A published full release starts the Pages workflow. Match its run name and
# commit so a concurrent manual deployment or another tag cannot be mistaken for it.
if (( ${#prerelease[@]} == 0 )); then
    wait_for_pages() {
        local runs run_id attempt
        for ((attempt=0; attempt<12; attempt++)); do
            runs=$(gh run list -R "$repo" --workflow flasher-pages.yml --event release \
                --commit "$(git rev-parse HEAD)" --limit 50 --json databaseId,displayTitle) || return 1
            run_id=$(python3 -c '
import json, sys
title = "Screen flasher · " + sys.argv[1]
print(next((run["databaseId"] for run in json.load(sys.stdin) if run["displayTitle"] == title), ""))
' "$tag" <<< "$runs") || return 1
            if [[ -n "$run_id" ]]; then
                gh run watch "$run_id" -R "$repo" --exit-status
                return $?
            fi
            sleep 5
        done
        return 1
    }
    if wait_for_pages; then
        echo "Screen flasher: https://alex-zhouziheng.github.io/gaggiuino-to-gaggimate/"
    else
        echo "Warning: release published, but Pages deployment could not be confirmed. Check the Screen flasher workflow and Pages settings." >&2
    fi
fi
