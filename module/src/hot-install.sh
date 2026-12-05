#!/system/bin/sh

# INFO: Executed by KernelSU after a hot install swapped the module directory.
#         Restarts the Zygisk monitor/daemon from the new binaries so an update
#         takes effect without a reboot. Zygote itself is not restarted.

set -e

MODDIR=/data/adb/modules/rezygisk
LOG_FILE=/data/adb/rezygisk/hot-install.log

log_msg() {
  printf '[%s] %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >>"$LOG_FILE" 2>/dev/null || true
  log -p i -t rezygisk-hot-install "$*" 2>/dev/null || true
}

monitor_pids() {
  pids="$(pidof zygisk-ptrace64 2>/dev/null || true)"
  if [ -z "$pids" ]; then pids="$(pidof zygisk-ptrace32 2>/dev/null || true)"; fi

  printf '%s' "$pids"
}

daemon_pids() {
  pids="$(pidof zygiskd64 2>/dev/null || true)"
  more="$(pidof zygiskd32 2>/dev/null || true)"
  if [ -n "$more" ]; then pids="$pids $more"; fi

  printf '%s' "$pids" | tr -s ' ' | sed 's/^ //; s/ $//'
}

start_monitor() {
  cd "$MODDIR"

  if [ -x ./bin/zygisk-ptrace64 ]; then
    bin=./bin/zygisk-ptrace64
  elif [ -x ./bin/zygisk-ptrace32 ]; then
    bin=./bin/zygisk-ptrace32
  else
    log_msg "No monitor binary found in $MODDIR/bin"

    return 1
  fi

  if command -v setsid >/dev/null 2>&1; then
    setsid "$bin" monitor >>"$LOG_FILE" 2>&1 </dev/null &
  else
    "$bin" monitor >>"$LOG_FILE" 2>&1 </dev/null &
  fi
}

send_reload() {
  if [ -x "$MODDIR/bin/zygisk-ptrace64" ]; then
    "$MODDIR/bin/zygisk-ptrace64" ctl reload >/dev/null 2>&1
  elif [ -x "$MODDIR/bin/zygisk-ptrace32" ]; then
    "$MODDIR/bin/zygisk-ptrace32" ctl reload >/dev/null 2>&1
  else
    return 1
  fi
}

try_reload() {
  attempt=0

  while [ "$attempt" -lt 3 ]; do
    if send_reload; then return 0; fi

    sleep 1
    attempt=$((attempt + 1))
  done

  return 1
}

wait_for_daemons() {
  before="$1"
  attempt=0

  while [ "$attempt" -lt 6 ]; do
    sleep 1
    after="$(daemon_pids)"
    if [ -n "$after" ] && [ "$after" != "$before" ]; then
      log_msg "Daemons after reload: $after"

      return 0
    fi
    attempt=$((attempt + 1))
  done

  return 1
}

mkdir -p /data/adb/rezygisk

log_msg "Hot install started"

# INFO: Keep the boot-time helper in sync with the freshly installed version.
if [ -f "$MODDIR/rezygisk.sh" ]; then
  mkdir -p /data/adb/service.d
  cp -f "$MODDIR/rezygisk.sh" /data/adb/service.d/rezygisk.sh
  chmod 755 /data/adb/service.d/rezygisk.sh
fi

MONITORS="$(monitor_pids)"
DAEMONS="$(daemon_pids)"
log_msg "Before restart: monitors ${MONITORS:-none}; daemons ${DAEMONS:-none}"

# INFO: Always restart the monitor. A daemon-only reload would keep the old
#         monitor binary and its cached module.prop header, so the new version
#         would not be reflected in the module list until the next boot.
if [ -n "$MONITORS" ]; then
  if [ -x "$MODDIR/bin/zygisk-ptrace64" ]; then
    "$MODDIR/bin/zygisk-ptrace64" ctl exit >/dev/null 2>&1 || true
  elif [ -x "$MODDIR/bin/zygisk-ptrace32" ]; then
    "$MODDIR/bin/zygisk-ptrace32" ctl exit >/dev/null 2>&1 || true
  fi

  sleep 1

  for pid in $MONITORS; do
    kill -9 "$pid" >/dev/null 2>&1 || true
  done
fi

for pid in $DAEMONS $(daemon_pids); do
  kill -9 "$pid" >/dev/null 2>&1 || true
done

# INFO: The old monitor rewrites module.prop with its cached header while
#         shutting down. Restore the clean file from the freshly installed
#         module before the new monitor reads it.
if [ -f "$MODDIR/module.prop.bak" ]; then
  cp -f "$MODDIR/module.prop.bak" "$MODDIR/module.prop"
fi

start_monitor || true
sleep 1
try_reload || true

if wait_for_daemons ""; then
  log_msg "Hot install complete"

  exit 0
fi

log_msg "Hot install finished, but no daemon is running (it will start on the next Zygote injection)"

exit 0
