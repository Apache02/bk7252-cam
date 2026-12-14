#!/bin/zsh
# Runs uart_log.py in the background and talks to it.
#
#   uart.sh start PORT LOG   start logging PORT into LOG (stops a logger already running)
#   uart.sh stop             stop the logger and free the port
#   uart.sh send COMMAND     type COMMAND into the chip's shell
#
# State (the logger's PID and the command FIFO) lives in $RUN_ON_CHIP_DIR, which must be set.
# The logger is stopped by its PID, never by pkill -f: a pattern also matches the shell
# that runs this script.

: ${RUN_ON_CHIP_DIR:?set RUN_ON_CHIP_DIR to a scratch directory}
mkdir -p $RUN_ON_CHIP_DIR
pid_file=$RUN_ON_CHIP_DIR/uart_log.pid
fifo=$RUN_ON_CHIP_DIR/uart_cmd.fifo
here=${0:A:h}

stop() {
  [[ -f $pid_file ]] || return 0
  local pid=$(<$pid_file)
  kill $pid 2>/dev/null && while kill -0 $pid 2>/dev/null; do sleep 0.1; done
  rm -f $pid_file
}

case $1 in
  start)
    stop
    nohup python3 -I $here/uart_log.py $2 $3 $fifo >/dev/null 2>&1 &
    echo $! > $pid_file
    sleep 0.5
    ;;
  stop)
    stop
    ;;
  send)
    [[ -f $pid_file ]] || { echo "no logger running" >&2; exit 1; }
    printf '%s\n' "$2" > $fifo
    ;;
  *)
    echo "usage: uart.sh start PORT LOG | stop | send COMMAND" >&2
    exit 2
    ;;
esac
