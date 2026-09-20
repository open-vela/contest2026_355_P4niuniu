#!/bin/zsh
# ESP32-P4X openvela flash helper.
# Usage: tools/p4x_flash.sh [port]
#   port optional; auto-detects the single /dev/cu.usbmodem* if omitted.
# NOTE: opening the port resets the board (CHIP_USB_UART_RESET) -- expected.
set -e
TOP=/Users/lmt/openvela_P4X_NEW_2
PORT="$1"
if [ -z "$PORT" ]; then
  ports=(/dev/cu.usbmodem*(N))
  if [ ${#ports[@]} -eq 0 ]; then
    echo "ERROR: no /dev/cu.usbmodem* found -- plug the board in (full USB re-plug, wait 5s)" >&2
    exit 1
  fi
  if [ ${#ports[@]} -gt 1 ]; then
    echo "ERROR: multiple usbmodem ports found, pick one explicitly:" >&2
    printf '  %s\n' "${ports[@]}" >&2
    exit 1
  fi
  PORT="${ports[1]}"
fi
echo "Flashing $TOP/nuttx/nuttx.bin -> $PORT"
# Kill stale monitor processes first: a second opener on the port makes
# esptool fail with "multiple access on port".
for pid in $(lsof -t "$PORT" 2>/dev/null); do
  echo "killing stale holder: $pid"
  kill "$pid" 2>/dev/null
done
sleep 1
~/Library/Python/3.9/bin/esptool.py --chip esp32p4 --port "$PORT" --baud 921600 \
  write_flash 0x2000 "$TOP/nuttx/nuttx.bin"
echo "Done. Boot starts immediately; demo should be up in ~3s."
