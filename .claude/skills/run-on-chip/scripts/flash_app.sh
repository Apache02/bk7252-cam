#!/bin/zsh
# Flashes an application image into the app partition and boots it, logging the UART.
#
#   flash_app.sh PORT IMAGE LOG
#
# IMAGE is a CRC-wrapped image (build/app_crc.bin). The logger is stopped while bkloader
# holds the port, then started again into LOG. bkloader leaves the chip in the bootloader
# shell after a flash, so `reboot` is sent to start the new app.

set -e
setopt pipefail
port=$1 image=$2 log=$3
here=${0:A:h}
repo=${here:h:h:h:h}

$here/uart.sh stop
# Another program on the port (a terminal left open) makes bkloader fail; say who it is.
if holder=$(fuser $port 2>/dev/null) && [[ -n $holder ]]; then
  echo "$port is held by: $(ps -o args= -p ${=holder} | head -1)" >&2
  exit 1
fi
if ! (cd $repo && tools/bkloader flash --port $port --speed 921600 $image) 2>&1 | tail -3; then
  echo "flash FAILED" >&2
  exit 1
fi
$here/uart.sh start $port $log
sleep 0.5
$here/uart.sh send reboot
