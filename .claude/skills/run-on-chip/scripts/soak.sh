#!/bin/zsh
# Runs a load against the chip until SECONDS pass or the chip resets, and prints the outcome.
#
#   soak.sh LOG SECONDS COMMAND [ARGS...]
#
# LOG is the file uart.sh is logging into. COMMAND is the load, for example
#   ffmpeg -rtsp_transport tcp -i rtsp://<ip>/ -f null -
# Prints one of "survived Ns", "RESET after Ns" or "load exited after Ns", then the
# crash dump of a reset and the last lines the app logged.

log=$1 seconds=$2
shift 2
first_line=$(( $(wc -l < $log) + 1 ))

"$@" > ${log%.*}.load.out 2>&1 &
load=$!
start=$(date +%s)
outcome="survived ${seconds}s"

while (( $(date +%s) - start < seconds )); do
  sleep 2
  if tail -n +$first_line $log | grep -aq 'Reset cause\|Bootloader v'; then
    outcome="RESET after $(( $(date +%s) - start ))s"
    break
  fi
  if ! kill -0 $load 2>/dev/null; then
    outcome="load exited after $(( $(date +%s) - start ))s"
    break
  fi
done

pkill -P $load 2>/dev/null
kill $load 2>/dev/null
wait $load 2>/dev/null

echo $outcome
tail -n +$first_line $log | grep -a -A16 'Reset cause' | head -18
tail -n +$first_line $log | grep -a 'panic\|assert\|\] ' | tail -8
