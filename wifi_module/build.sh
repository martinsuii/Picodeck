#!/usr/bin/env bash
# Build the native WiFi module (core 1, game flash area).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
export PICO_SDK_PATH="${PICO_SDK_PATH:-/usr/share/pico-sdk}"
export PICO_BOARD="${PICO_BOARD:-pico_w}"
cmake -S "$here" -B "$here/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" \
    -DPICO_BOARD="$PICO_BOARD"
ninja -C "$here/build"

# Flash budget guard (game/WiFi module area).
"$here/../scripts/check_flash_budget.sh" wifi "$here/build/wifi_module.elf"

mkdir -p "$here/dist"
cp "$here/build/wifi_module.uf2" "$here/dist/PICODECK_wifimod_1.6.0.uf2"
# Make BOOTSEL drag-and-drop safe: point the bundled boot2 at recovery instead
# of overwriting the launcher's recovery boot chain.
python3 "$here/patch_boot2_uf2.py" "$here/dist/PICODECK_wifimod_1.6.0.uf2" --target 0x100FB000
arm-none-eabi-size "$here/build/wifi_module.elf"
echo "UF2: $here/dist/PICODECK_wifimod_1.6.0.uf2"
