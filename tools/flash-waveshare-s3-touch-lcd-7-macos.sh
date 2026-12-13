#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
output_dir="$repo_root/build/lcd7"
partitions_csv="$repo_root/src/devices/waveshare_s3_touch_lcd_7/partitions.csv"
app_partition_size=$((0x640000))
nvs_offset=$((0x9000))
nvs_size=$((0x5000))
port=""
erase_nvs=0
assume_yes=0

usage() {
  echo "Usage: $0 --port /dev/cu.wchusbserial... [--erase-nvs] [--yes]"
  echo "Writes the LCD-7 firmware without flashing a merged image; NVS is preserved by default."
}

while (($#)); do
  case "$1" in
    --port)
      (($# >= 2)) || { usage >&2; exit 2; }
      port="$2"
      shift 2
      ;;
    --erase-nvs)
      erase_nvs=1
      shift
      ;;
    --yes)
      assume_yes=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

if [[ -z "$port" || ! -e "$port" ]]; then
  echo "A connected serial device is required. Supply it with --port; check ports using: ls /dev/cu.*" >&2
  exit 1
fi
if ! command -v python3 >/dev/null 2>&1 ||
   ! python3 -m esptool version >/dev/null 2>&1; then
  echo "esptool is required. Install it with: python3 -m pip install esptool" >&2
  exit 1
fi

expected_hash="$(shasum -a 256 "$partitions_csv" | awk '{print $1}')"
marker="$output_dir/.lcd7-partition-table.sha256"
if [[ ! -f "$marker" || "$(cat "$marker")" != "$expected_hash" ]]; then
  echo "No verified LCD-7 build found. Run tools/build-waveshare-s3-touch-lcd-7-macos.sh first." >&2
  exit 1
fi

app_bin="$output_dir/HomeTiles.ino.bin"
bootloader_bin="$output_dir/HomeTiles.ino.bootloader.bin"
partitions_bin="$output_dir/HomeTiles.ino.partitions.bin"
for artifact in "$app_bin" "$bootloader_bin" "$partitions_bin"; do
  if [[ ! -f "$artifact" ]]; then
    echo "Expected build artifact is missing: $artifact" >&2
    exit 1
  fi
done
if [[ "$(uname -s)" == Darwin ]]; then
  app_size="$(stat -f%z "$app_bin")"
else
  app_size="$(stat -c%s "$app_bin")"
fi
if (( app_size > app_partition_size )); then
  echo "Firmware app is $app_size bytes; LCD-7 app partition is only $app_partition_size bytes." >&2
  exit 1
fi

backup_dir="$output_dir/nvs-backups"
mkdir -p "$backup_dir"
backup_file="$backup_dir/nvs-$(date '+%Y%m%d-%H%M%S')-$$.bin"
echo "Reading current NVS to $backup_file"
python3 -m esptool --chip esp32s3 --port "$port" --baud 921600 \
  read_flash "$nvs_offset" "$nvs_size" "$backup_file"

if (( assume_yes == 0 )); then
  echo "This will replace the bootloader, partition table, and HomeTiles app."
  echo "NVS will be preserved at 0x9000 unless --erase-nvs is specified."
  read -r -p "Continue flashing $port? [y/N] " answer
  case "$answer" in
    y|Y|yes|YES) ;;
    *) echo "Cancelled; NVS backup saved at $backup_file"; exit 1 ;;
  esac
fi

if (( erase_nvs == 1 )); then
  echo "Erasing NVS only, as requested."
  python3 -m esptool --chip esp32s3 --port "$port" --baud 921600 \
    erase_region "$nvs_offset" "$nvs_size"
fi

python3 -m esptool --chip esp32s3 --port "$port" --baud 921600 \
  write_flash \
  0x0 "$bootloader_bin" \
  0x8000 "$partitions_bin" \
  0x10000 "$app_bin"

echo "Flash complete. NVS backup: $backup_file"
