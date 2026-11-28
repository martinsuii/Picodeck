#!/usr/bin/env bash
# Remove generated build output. Source files are never touched.
#
#   scripts/clean.sh              remove firmware/app build dirs and artifacts
#   scripts/clean.sh --all        also remove companion node_modules/dist and
#                                 the Android build directory
#   scripts/clean.sh --dry-run    print what would be removed
#
# Runtime data is never removed: storefront/data/, companion/config.json and
# files on a mounted SD card are out of scope.

set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/.." && pwd)"

dry=0
all=0
for arg in "$@"; do
    case "$arg" in
        --dry-run|-n) dry=1 ;;
        --all)        all=1 ;;
        -h|--help)
            sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *)
            echo "error: unknown option: $arg" >&2
            exit 2
            ;;
    esac
done

run() {
    if [ "$dry" -eq 1 ]; then
        printf 'would remove: %s\n' "$@"
    else
        rm -rf -- "$@"
    fi
}

# Generated build directories (firmware, apps, WiFi test).
for d in \
    launcher/build \
    launcher/recovery/build \
    apps_sdk/build \
    wifi_link/build \
    wifi_module/build
do
    [ -e "$root/$d" ] && run "$root/$d"
done

# Firmware images and listing files. Only top-level files: never src/.
while IFS= read -r -d '' f; do
    run "$f"
done < <(find "$root/launcher" "$root/launcher/recovery" \
              -maxdepth 1 -type f \
              \( -name '*.uf2' -o -name '*.bin' -o -name '*.hex' \
                 -o -name '*.lst' -o -name '*.map' -o -name '*.siz' \
                 -o -name '*.sym' \) -print0 2>/dev/null)

# WiFi module release image.
while IFS= read -r -d '' f; do
    run "$f"
done < <(find "$root/wifi_module/dist" -maxdepth 1 -type f -name '*.uf2' \
              -print0 2>/dev/null)

# App build output (apps_sdk root + example folders).
while IFS= read -r -d '' f; do
    run "$f"
done < <(find "$root/apps_sdk" -maxdepth 1 -type f \
              \( -name 'app.bin' -o -name 'app.hex' -o -name 'app.lst' \
                 -o -name 'app.map' -o -name 'app.siz' -o -name 'app.sym' \) \
              -print0 2>/dev/null)

if [ -d "$root/apps_sdk/examples" ]; then
    while IFS= read -r -d '' f; do
        run "$f"
    done < <(find "$root/apps_sdk/examples" -maxdepth 2 -type f \
                  \( -name 'app.bin' -o -name '*.pap' \) -print0)
fi

if [ "$all" -eq 1 ]; then
    for d in \
        companion/node_modules \
        companion/dist \
        companion/android/build \
        companion/android/.gradle
    do
        [ -e "$root/$d" ] && run "$root/$d"
    done
fi

if [ "$dry" -eq 1 ]; then
    echo "dry run: nothing removed"
else
    echo "clean: generated build output removed"
    [ "$all" -eq 1 ] || echo "       (use --all to remove companion/node_modules and companion/dist)"
fi
