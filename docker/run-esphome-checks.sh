#!/bin/sh
# Runs inside the esphome container, started by docker/check.sh or docker/check.ps1.
# /src is the read-only checkout, /uc the read-only uc8119 checkout, /cache the cache volume.
#
# Targets (arguments, default: all):
#   config         tests/esphome/ok_*.yaml and the published examples must validate, fail_*.yaml must be
#                  rejected with the text of their first-line "# expect:" comment
#   display_retry  tests/host: runs the component against a simulated display
#   everything else is compiled: ok_*, example_usb, example_battery, example_docu
set -u
COMPILE="ok_full_deep_sleep ok_minimal_no_time example_usb example_battery example_docu"
[ $# -gt 0 ] || set -- config display_retry $COMPILE
# Same toolchain directories as the entrypoint of the image
export ESPHOME_ESP_IDF_PREFIX=/cache/idf ESPHOME_HOST_PREFIX=/cache/host HOME=/cache/home
mkdir -p "$HOME" /tmp/log

W=/work/esp
rm -rf /work && mkdir -p $W/components $W/csv
cp -r /src/components/shelly_ht_display $W/components/
cp -r /uc/components/uc8119 $W/components/
cp /src/tests/esphome/*.yaml $W/
cp /src/_device_/csv/HTG3-stock.csv $W/csv/
cat > $W/secrets.yaml <<'S'
wifi_ssid: test
wifi_password: testtest1
api_key: "w4uFZeAQe+oc9a9XnqNJVWJ1gGwtlUWfqVAn1IkbBhg="
S
# The published examples, with the components of this checkout instead of the ones on GitHub
python3 - $W <<'P' || exit 1
import re, sys
local = "external_components:\n  - source:\n      type: local\n      path: components\n\n"
for name, path in (("usb", "_device_/config.yaml"), ("battery", "_device_/battery-deep-sleep.yaml"), ("docu", "docu/esphome.yaml")):
    text = open(f"/src/{path}", encoding="utf-8").read()
    text, n = re.subn(r"(?m)^external_components:\n(?:[ \t].*\n|[ \t]*\n)+", local, text)
    if n != 1:
        sys.exit(f"{path}: no external_components block found")
    open(f"{sys.argv[1]}/example_{name}.yaml", "w", encoding="utf-8").write(text)
P

check_config() {
  rc=0
  cd $W
  for f in ok_*.yaml example_*.yaml; do
    if esphome config "$f" >/tmp/log/out 2>&1; then echo "PASS config $f"
    else echo "FAIL config $f (should validate)"; tail -20 /tmp/log/out; rc=1; fi
  done
  for f in fail_*.yaml; do
    want=$(sed -n '1s/^# expect: //p' "$f")
    if esphome config "$f" >/tmp/log/out 2>&1; then echo "FAIL config $f (should be rejected)"; rc=1
    elif grep -q -F -- "$want" /tmp/log/out; then echo "PASS config $f ($want)"
    else echo "FAIL config $f: rejected, but without '$want'"; tail -20 /tmp/log/out; rc=1; fi
  done
  return $rc
}

check_display_retry() {
  H=/work/host; log=/tmp/log/display_retry
  mkdir -p $H/components
  cp -r /src/components/shelly_ht_display /src/tests/host/components/uc8119 $H/components/
  cp /src/tests/host/display_retry.yaml $H/
  cd $H
  export ESPHOME_DATA_DIR=$H/data
  if ! esphome compile display_retry.yaml >$log 2>&1; then echo "FAIL compile display_retry"; tail -40 $log; return 1; fi
  program=$(find $H/data/build -type f -name program | head -1)
  timeout 60 "$program" >$log 2>&1
  if grep -q '^TEST PASS' $log; then echo "PASS display_retry: $(grep '^TEST PASS' $log)"
  else echo "FAIL display_retry"; tail -40 $log; return 1; fi
}

check_compile() {
  n=$1; log=/tmp/log/$n
  if [ ! -f "$W/$n.yaml" ]; then echo "FAIL unknown target: $n"; return 1; fi
  cd $W
  # One build directory per test: a shared one keeps the sdkconfig of the previous test and breaks the build
  export ESPHOME_DATA_DIR="/cache/data/$n"
  esphome compile "$n.yaml" >$log 2>&1
  if grep -q 'Successfully compiled' $log; then echo "PASS compile $n"
  else echo "FAIL compile $n"; grep -E 'rror' $log | head -15; tail -5 $log; return 1; fi
}

run() {
  case "$1" in
    config) check_config ;;
    display_retry) check_display_retry ;;
    *) check_compile "$1" ;;
  esac || touch /tmp/failed
}

# With an empty cache the first compile installs the toolchain: let it finish before the others start
rm -f /tmp/failed
warm=0; [ -d /cache/idf/frameworks ] && warm=1
for t in "$@"; do
  case "$t" in
    config | display_retry) (run "$t") & ;;
    *) if [ $warm = 0 ]; then (run "$t"); warm=1; else (run "$t") & fi ;;
  esac
done
wait
[ ! -e /tmp/failed ]
