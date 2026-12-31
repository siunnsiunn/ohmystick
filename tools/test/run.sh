#!/bin/bash
# Checks the firmware's logic, its screens and its Wi-Fi link on a Linux computer; no stick needed.
#   sudo apt install gcc libmbedtls-dev zbar-tools; pip install cryptography pillow
#   tools/test/run.sh [folder for the pictures of all screens]
set -u
cd "$(dirname "$0")/../.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
OUT=${1:-$T/screens}; mkdir -p "$OUT"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
CC="gcc -std=gnu17 -g -O1 -Wall -Werror -Wno-unused -Wno-pointer-to-int-cast"

# ESP-IDF headers the sources ask for: each becomes the stand-in tools/sim/fake_idf.h
mkdir "$T/inc"
for h in $(grep -hoE '#include ["<][^">]+[">]' main/*.[ch] | sed -E 's/.*["<]([^">]+)[">]/\1/' | sort -u); do
  case $h in std*|string.h|errno.h|ctype.h|limits.h|math.h|assert.h|mbedtls/*|esp_partition.h) continue;; esac
  [ -e "main/$h" ] || { mkdir -p "$T/inc/$(dirname "$h")"; echo '#include "fake_idf.h"' > "$T/inc/$h"; }
done
UI="main/lcd.c main/zh_font.c main/screens.c main/statusbar.c main/diag.c main/apps.c main/timer.c main/view.c main/setup_util.c main/qrcodegen.c"
SIM="-DVOX_ENABLE_BLE_PRESENTER=1 -Imain -Itools/sim -I$T/inc"

b() { "$@" || touch "$T/failed"; }
b $CC $SAN -Imain -o "$T/msg"   tools/test/stick_msg_test.c &
b $CC $SAN -Imain -Itools/test/stub -o "$T/store" tools/test/store_test.c main/inbox.c main/take.c &
b $CC $SAN -Imain -o "$T/setup" tools/test/setup_test.c main/setup_util.c -lmbedcrypto &
b $CC -O2 $SIM -o "$T/view" tools/test/view_test.c $UI &
b $CC $SAN $SIM -o "$T/flow" tools/test/flow_test.c $UI &
b $CC $SAN $SIM -o "$T/draw" tools/sim/draw_all.c $UI &
b $CC $SAN $SIM -DFAKE_REALTIME -Itools/test/link -Itools/test/stub -o "$T/stick" tools/test/link/stick.c main/wifimic.c main/inbox.c main/take.c main/setup_util.c -lmbedcrypto -lpthread &
wait
[ -e "$T/failed" ] && { echo "does not compile"; exit 1; }

screens() {                                                      # all screens can be drawn, and a camera can read the setup code
  "$T/draw" "$OUT" || return 1
  want='WIFI:T:WPA;S:OHMYSTICK-3F2A;P:CEFHJKMNPTWX3479;;'
  got=$(zbarimg -q --raw "$OUT"/*-wifi-setup.ppm)
  [ "$got" = "$want" ] || { echo "the setup QR code reads \"$got\""; return 1; }
  echo "$(ls "$OUT"/*.ppm | wc -l) screens drawn, setup QR code readable"
}
t() { local n=$1; shift; if "$@" > "$T/$n.log" 2>&1; then echo ok > "$T/$n.res"; else echo FAILED > "$T/$n.res"; fi; }
t 1-messages "$T/msg" &
t 2-store "$T/store" &
t 3-setup "$T/setup" &
t 4-views "$T/view" &
t 5-flow "$T/flow" &
t 6-screens screens &
t 7-link python3 tools/test/link/link_test.py "$T/stick" &
t 8-winvoice python3 tools/winvoice/winvoice.py --selftest &
t 9-font python3 tools/font/gen_zh_font.py --check &
wait
bad=0
for r in "$T"/*.res; do
  n=$(basename "$r" .res); printf '== %s: %s\n' "$n" "$(cat "$r")"; tail -n 25 "$T/$n.log"
  [ "$(cat "$r")" = ok ] || bad=1
done
[ $bad = 0 ] && echo "ALL TESTS PASSED" || echo "TESTS FAILED"
exit $bad
