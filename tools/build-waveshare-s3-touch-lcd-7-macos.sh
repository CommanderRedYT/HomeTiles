#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
profile="waveshare_s3_touch_lcd_7"
output_dir="$repo_root/build/lcd7"
app_partition_size=$((0x640000))
flash_size=$((0x800000))
custom_partitions="$repo_root/src/devices/waveshare_s3_touch_lcd_7/partitions.csv"

if ! command -v arduino-cli >/dev/null 2>&1; then
  echo "arduino-cli is required. Install it with: brew install arduino-cli" >&2
  exit 1
fi

if [[ ! -f "$repo_root/partitions.csv" || ! -f "$custom_partitions" ]]; then
  echo "Project or LCD-7 partition table is missing." >&2
  exit 1
fi

partition_backup="$(mktemp "${TMPDIR:-/tmp}/hometiles-lcd7-partitions.XXXXXX")"
cp "$repo_root/partitions.csv" "$partition_backup"
restore_partitions() {
  cp "$partition_backup" "$repo_root/partitions.csv"
  rm -f "$partition_backup"
}
trap restore_partitions EXIT
trap 'exit 1' HUP INT TERM

mkdir -p "$output_dir"
rm -f "$output_dir/.lcd7-partition-table.sha256"
cp "$custom_partitions" "$repo_root/partitions.csv"

common_flags="-DHOMETILES_CI_TARGET -DDEVICE_WAVESHARE_S3_TOUCH_LCD_7 -DLV_CONF_INCLUDE_SIMPLE -I$repo_root -I$HOME/Arduino/libraries"
elf_flags="-Wl,-T,$repo_root/tools/s3-lvgl-iram/lvgl-iram.ld"

arduino-cli compile \
  --profile "$profile" \
  --export-binaries \
  --output-dir "$output_dir" \
  --build-property "compiler.c.extra_flags=$common_flags" \
  --build-property "compiler.cpp.extra_flags=$common_flags" \
  --build-property "compiler.c.elf.extra_flags=$elf_flags" \
  "$repo_root"

app_bin="$output_dir/HomeTiles.ino.bin"
merged_bin="$output_dir/HomeTiles.ino.merged.bin"
bootloader_bin="$output_dir/HomeTiles.ino.bootloader.bin"
partitions_bin="$output_dir/HomeTiles.ino.partitions.bin"
for artifact in "$app_bin" "$merged_bin" "$bootloader_bin" "$partitions_bin"; do
  if [[ ! -f "$artifact" ]]; then
    echo "Expected build artifact is missing: $artifact" >&2
    exit 1
  fi
done

file_size() {
  if [[ "$(uname -s)" == Darwin ]]; then
    stat -f%z "$1"
  else
    stat -c%s "$1"
  fi
}

app_size="$(file_size "$app_bin")"
merged_size="$(file_size "$merged_bin")"
if (( app_size > app_partition_size )); then
  echo "Firmware app is $app_size bytes; LCD-7 app partition is only $app_partition_size bytes." >&2
  exit 1
fi
if (( merged_size != flash_size )); then
  echo "Merged image is $merged_size bytes; expected $flash_size for the LCD-7's 8 MB flash." >&2
  exit 1
fi

shasum -a 256 "$custom_partitions" | awk '{print $1}' \
  > "$output_dir/.lcd7-partition-table.sha256"
echo "LCD-7 build ready: $output_dir"
echo "App: $app_size / $app_partition_size bytes"
echo "Merged image: $merged_size bytes (do not flash this full image; use the flash helper to preserve NVS)"
