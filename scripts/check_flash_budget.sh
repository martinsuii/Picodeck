#!/usr/bin/env bash
# Check that a build fits its flash partition.
#
#   scripts/check_flash_budget.sh launcher launcher/PICODECK.siz
#   scripts/check_flash_budget.sh recovery launcher/recovery/RECOVERY.siz
#   scripts/check_flash_budget.sh app apps_sdk/app.siz
#   scripts/check_flash_budget.sh wifi wifi_module/build/wifi_module.elf
#
# Accepts either an arm-none-eabi-size output (.siz) or an ELF file (the
# arm-none-eabi-size tool is run for ELF input). "Used" is text + data; bss
# lives in RAM and does not consume flash.
#
# Exit status: 0 fits, 1 does not fit or the input is missing.

set -euo pipefail

usage() {
    echo "usage: $0 <launcher|recovery|app|wifi> <file.siz|file.elf>" >&2
    exit 2
}

kind="${1:-}"
path="${2:-}"
[ -n "$kind" ] && [ -n "$path" ] || usage
[ -f "$path" ] || { echo "error: not found: $path" >&2; exit 1; }

# Partition size and warning headroom (bytes).
case "$kind" in
    launcher) limit=$((0x1B000)); warn=$((4096)); label="launcher (108 KB)" ;;
    recovery) limit=$((0x3000));  warn=$((1024)); label="recovery (12 KB)" ;;
    app)      limit=$((0x3F000)); warn=$((8192)); label="app slot (252 KB)" ;;
    wifi)     limit=$((0x9FF00)); warn=$((65536)); label="game/WiFi area (640 KB)" ;;
    *) usage ;;
esac

if [[ "$path" == *.elf ]]; then
    command -v arm-none-eabi-size >/dev/null 2>&1 || {
        echo "error: arm-none-eabi-size not found (needed for $path)" >&2
        exit 1
    }
    read -r text data _rest < <(arm-none-eabi-size "$path" | awk 'NR==2 {print $1, $2}')
else
    # .siz layout: header line, then "text data bss dec hex file".
    read -r text data _rest < <(awk 'NR==2 {print $1, $2}' "$path")
fi

if [ -z "${text:-}" ] || [ -z "${data:-}" ]; then
    echo "error: could not read sizes from $path" >&2
    exit 1
fi

used=$((text + data))
free=$((limit - used))
pct=$((used * 100 / limit))

printf '%-22s %8d B / %8d B (%2d%%)  free %8d B\n' \
    "$label" "$used" "$limit" "$pct" "$free"

if [ "$used" -gt "$limit" ]; then
    echo "ERROR: $kind image exceeds its partition by $((used - limit)) B" >&2
    exit 1
fi

if [ "$free" -lt "$warn" ]; then
    echo "WARNING: $kind image has only $free B free (warning threshold $warn B)" >&2
fi
