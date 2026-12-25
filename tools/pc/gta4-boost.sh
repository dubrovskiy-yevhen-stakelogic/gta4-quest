#!/system/bin/sh
# Performance helper for GTA IV VR on Meta Quest 3 and 3S. Runs in the headset as the adb shell user.
#
# An app cannot raise the clock speeds itself, the adb shell can (debug.oculus.cpuLevel / gpuLevel). The helper does it
# only while the game runs. When the game exits, the system's own clock control returns. A headset restart stops it.
#
#   sh /data/local/tmp/gta4-boost.sh start | stop | status
#
# The GPU BOOST row of the VR menu writes <files>/boost.txt: 0 = off, 6 = GPU 6, 7 = GPU 7 with CPU 8. Anything else is
# automatic: GPU 7 with CPU 8 on battery, GPU 7 with CPU 5 on a wall charger. It steps down before the system's thermal
# limits, which would lower the display rate, and comes back a few degrees below them.

PACKAGE=io.github.gta4.quest
PROCESS=$PACKAGE:game
LEVEL_FILE=/sdcard/Android/data/$PACKAGE/files/boost.txt
PID_FILE=/data/local/tmp/gta4-boost.pid
gpu_set=
cpu_set=
step=7
next=0

is_helper() { case $(tr '\000' ' ' 2>/dev/null < "/proc/$1/cmdline") in *gta4-boost.sh*) return 0 ;; esac; return 1; }

running_pid() {
  p=$(cat "$PID_FILE" 2>/dev/null)
  case $p in ''|*[!0-9]*) return 1 ;; esac
  [ "$p" != "$$" ] && is_helper "$p" && echo "$p"
}

stop_helper() {
  kill "$1" 2>/dev/null
  n=0; while [ $n -lt 5 ] && is_helper "$1"; do sleep 1; n=$((n + 1)); done
  ! is_helper "$1"
}

set_levels() {
  if [ "$2" != "$gpu_set" ]; then setprop debug.oculus.gpuLevel "$2"; gpu_set=$2; fi
  if [ "$1" != "$cpu_set" ]; then setprop debug.oculus.cpuLevel "$1"; cpu_set=$1; fi
}

finish() {
  trap - TERM INT HUP
  set_levels '' ''
  setprop debug.gta4.boostd ''
  [ "$(cat "$PID_FILE" 2>/dev/null)" = "$$" ] && rm -f "$PID_FILE"
  exit 0
}

cpu_heat() {
  dumpsys thermalservice 2>/dev/null | sed -n '/Current temperatures from HAL/,/Current cooling devices/p' |
    awk -F'[=,]' '/mName=cpu/ {if ($2+0>m) m=$2+0} END {if (m>0) printf "%d", m}'
}

automatic() {  # sets step and charger, every 10 seconds
  now=$(date +%s)
  [ "$now" -lt "$next" ] && return
  next=$((now + 10))
  charger=; dumpsys battery 2>/dev/null | grep -q 'AC powered: true' && charger=1
  heat=$(cpu_heat)
  case $heat in ''|*[!0-9]*) return ;; esac
  if [ "$heat" -ge 90 ]; then step=0
  elif [ -n "$charger" ]; then [ "$heat" -lt 86 ] && step=7
  elif [ "$heat" -ge 88 ]; then [ "$step" = 7 ] && step=6
  elif [ "$heat" -lt 84 ]; then if [ "$step" = 0 ]; then step=6; else step=7; fi
  fi
}

run() {
  old=$(running_pid)
  echo $$ > "$PID_FILE"
  [ -n "$old" ] && stop_helper "$old"
  trap finish TERM INT HUP
  while [ "$(cat "$PID_FILE" 2>/dev/null)" = "$$" ]; do
    cpu=; gpu=
    if pidof "$PROCESS" >/dev/null 2>&1; then
      case $(tr -dc '0-9' < "$LEVEL_FILE" 2>/dev/null) in
        0) ;;
        6) gpu=6 ;;
        7) gpu=7; cpu=8 ;;
        *) automatic
           case $step in
             7) gpu=7; cpu=8; [ -n "$charger" ] && cpu=5 ;;
             6) [ -z "$charger" ] && gpu=6 ;;
           esac ;;
      esac
    fi
    set_levels "$cpu" "$gpu"
    setprop debug.gta4.boostd "$(date +%s)"
    sleep 2
  done
  finish
}

case ${1:-run} in
  run) run ;;
  start) setsid nohup sh "$0" run >/dev/null 2>&1 </dev/null & ;;
  stop) pid=$(running_pid); if [ -n "$pid" ]; then stop_helper "$pid" && echo 'helper: stopped'; else echo 'helper: not running'; fi ;;
  status)
    pid=$(running_pid)
    if [ -n "$pid" ]; then echo 'helper: running'; else echo 'helper: not running'; fi
    if pidof "$PROCESS" >/dev/null 2>&1; then echo 'game: running'; else echo 'game: not running'; fi
    echo "levels: CPU $(getprop debug.oculus.cpuLevel) GPU $(getprop debug.oculus.gpuLevel), hottest CPU sensor $(cpu_heat) C"
    ;;
  *) echo "usage: sh $0 start|stop|status"; exit 2 ;;
esac
