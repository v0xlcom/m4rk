#!/usr/bin/env bash
# Launches m4rk with a parallel log terminal (stays open after crash or exit).
set -euo pipefail

LIB_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/m4rk"
LOG_DIR="$LIB_DIR"
LOG_FILE="$LOG_DIR/m4rk.log"
REAL_BIN="${M4RK_REAL_BIN:-$HOME/.local/lib/m4rk/m4rk}"

if [[ "${M4RK_NO_LOG_TERM:-}" == "1" ]]; then
  exec "$REAL_BIN" "$@"
fi

if [[ ! -x "$REAL_BIN" ]]; then
  echo "m4rk binary not found: $REAL_BIN" >&2
  echo "Run: scripts/install-nemo.sh build/m4rk" >&2
  exit 1
fi

mkdir -p "$LOG_DIR"
{
  echo "======== m4rk $(date -Iseconds) pid=$$ args=$* ========"
} >>"$LOG_FILE"

open_log_terminal() {
  local log_q
  log_q=$(printf '%q' "$LOG_FILE")
  local inner="tail -n 120 -F $log_q 2>/dev/null || tail -f $log_q; echo; echo '--- m4rk ended (crash or quit); shell stays open ---'; exec bash -i"
  if command -v gnome-terminal >/dev/null 2>&1; then
    gnome-terminal --title="m4rk logs" -- bash -c "$inner" &
  elif command -v x-terminal-emulator >/dev/null 2>&1; then
    x-terminal-emulator -T "m4rk logs" -e bash -c "$inner" &
  else
    xterm -title "m4rk logs" -hold -e bash -c "$inner" &
  fi
}

open_log_terminal
sleep 0.15

export G_MESSAGES_DEBUG="${G_MESSAGES_DEBUG:-all}"
export M4RK_LOG_FILE="$LOG_FILE"

tile_m4rk_window() {
  local pid="$1"
  command -v til3 >/dev/null 2>&1 || return 0
  local i
  for i in $(seq 1 80); do
    if til3 --apply-last --pid "$pid" 2>/dev/null; then
      return 0
    fi
    sleep 0.1
  done
  return 1
}

run_m4rk() {
  if command -v stdbuf >/dev/null 2>&1; then
    stdbuf -oL -eL "$REAL_BIN" "$@" 2>&1 | tee -a "$LOG_FILE"
    return "${PIPESTATUS[0]}"
  fi
  "$REAL_BIN" "$@" 2>&1 | tee -a "$LOG_FILE"
  return "${PIPESTATUS[0]}"
}

if [[ "${M4RK_APPLY_TILE:-1}" == "1" ]]; then
  set -o pipefail
  run_m4rk "$@" &
  child=$!
  tile_m4rk_window "$child" || true
  wait "$child"
  exit $?
fi

set -o pipefail
run_m4rk "$@"
exit $?
