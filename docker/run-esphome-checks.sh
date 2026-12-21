#!/bin/sh
# Runs inside the esphome container. /src is the read-only checkout, /uc the read-only uc8119 checkout.
# Work happens on a copy in /work. tests/esphome/ok_*.yaml must validate (and compile unless SKIP_COMPILE=1),
# fail_*.yaml must fail with the text of their first-line "# expect:" comment.
set -u
rm -rf /work && mkdir -p /work/components /work/csv
cp -r /src/components/shelly_ht_display /work/components/
cp -r /uc/components/uc8119 /work/components/
cp /src/tests/esphome/*.yaml /work/
cp /src/_device_/csv/HTG3-stock.csv /work/csv/
cat > /work/secrets.yaml <<'S'
wifi_ssid: test
wifi_password: testtest1
api_key: "w4uFZeAQe+oc9a9XnqNJVWJ1gGwtlUWfqVAn1IkbBhg="
ota_password: test
S
cd /work
export ESPHOME_ESP_IDF_PREFIX=/cache/idf HOME=/cache/home
status=0
for f in ok_*.yaml; do
  if esphome config "$f" >/tmp/out.log 2>&1; then echo "PASS config $f"; else echo "FAIL config $f (should validate)"; tail -20 /tmp/out.log; status=1; fi
done
for f in fail_*.yaml; do
  want=$(sed -n '1s/^# expect: //p' "$f")
  if esphome config "$f" >/tmp/out.log 2>&1; then echo "FAIL config $f (should be rejected)"; status=1
  elif grep -q -F -- "$want" /tmp/out.log; then echo "PASS config $f ($want)"
  else echo "FAIL config $f: rejected, but without '$want'"; tail -20 /tmp/out.log; status=1; fi
done
if [ "${SKIP_COMPILE:-0}" != "1" ]; then
  for f in ok_*.yaml; do
    n=${f%.yaml}
    # One build directory per test: a shared one keeps the sdkconfig of the previous test and breaks the build
    export ESPHOME_DATA_DIR="/cache/data/$n"
    esphome compile "$f" >/tmp/c.log 2>&1
    if grep -q 'Successfully compiled' /tmp/c.log; then echo "PASS compile $n"
    else echo "FAIL compile $n"; grep -E 'rror' /tmp/c.log | head -15; tail -5 /tmp/c.log; status=1; fi
  done
fi
exit $status
