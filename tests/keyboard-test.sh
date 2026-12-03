#!/bin/bash
# keyboard-test.sh: banana-ui's on-screen keyboard (the game panel's Keys tile for a C64 or ZX Spectrum game, a virtual
# keyboard on /dev/uinput named "Banana on-screen keyboard") reaches a computer core in BananaFront as it did in
# RetroArch: its keys through the core's keyboard callback (VICE) and RETRO_DEVICE_KEYBOARD on the core's keyboard
# port (VICE port 0, Fuse's "Sinclair Keyboard" port 2), never as pad buttons or BananaFront's hotkeys (its F1 is the
# C64's F1, its Return isn't START). With tests/vkbd_tap.c and tests/testcore.c (make test builds them).
# Skipped (77) on a PC where /dev/uinput or the keyboard's event node can't be opened.
set -u
cd "$(dirname "$0")/.."
T=$(mktemp -d "${TMPDIR:-/tmp}/bf-kbd.XXXXXX")
TAP=
cleanup() { [ -n "$TAP" ] && kill "$TAP" 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
echo x > "$T/game.tst"
mkfifo "$T/taps" "$T/node"
./build/host/vkbd_tap < "$T/taps" > "$T/node" 2> "$T/tap.err" &
TAP=$!
exec 8> "$T/taps"
read -r -t 5 NODE < "$T/node" || NODE=
if [ -z "$NODE" ] || [ ! -r "$NODE" ]; then
    echo "skip keyboard test: no virtual keyboard to read (${NODE:-$(cat "$T/tap.err")})"
    exit 77
fi
# the game: 240 frames (4 s); the taps go in while it runs
TESTCORE_KEYBOARD=1 ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT="$NODE" ./build/host/bananafront --saves "$T/s" \
    --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 240 build/host/testcore.so "$T/game.tst" \
    < /dev/null > /dev/null 2> "$T/err" &
BF=$!
sleep 1
# l, Shift+2, x and a (BananaFront's pad keys on a keyboard: A and Y), Return, F1, up
for k in 38 S3 45 30 28 59 103; do echo "$k" >&8; sleep 0.2; done
wait $BF
echo q >&8; exec 8>&-; wait "$TAP" 2>/dev/null; TAP=
f=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; f=1; }
has() { grep -q "^testcore: $1\$" "$T/err"; }
has "keyboard_capability = 1" && ok "RETRO_DEVICE_KEYBOARD offered" || bad "no keyboard among the input devices"
grep -q "input: Banana on-screen keyboard" "$T/err" && ok "the on-screen keyboard opened" || bad "the keyboard wasn't opened: $(grep 'input:' "$T/err")"
has "kbcb down 108 char 108 mod 0" && has "kbcb up 108 char 0 mod 0" && ok "L: down and up through the callback" ||
    bad "L not through the callback: $(grep 'kbcb' "$T/err" | head -3)"
has "kbcb down 50 char 64 mod 1" && ok "Shift+2: the key with shift held" || bad "Shift+2: $(grep 'kbcb.* 50 ' "$T/err")"
has "kbcb down 304 char 0 mod 1" && ok "the left shift itself" || bad "left shift: $(grep 'kbcb.* 304 ' "$T/err")"
has "kbcb down 13 char 13 mod 0" && ok "Return" || bad "Return: $(grep 'kbcb.* 13 ' "$T/err")"
has "kbcb down 282 char 0 mod 0" && ok "F1 to the game, not the menu" || bad "F1: $(grep -E 'kbcb.* 282 |menu' "$T/err" | head -3)"
for port in 0 2; do
    has "kbstate port $port key 108 down" && has "kbstate port $port key 108 up" && ok "L held on port $port" || bad "L on port $port"
    has "kbstate port $port key 273 down" && ok "up arrow held on port $port" || bad "up arrow on port $port"
done
grep -q "^testcore: joypad 0x[1-9a-f]" "$T/err" && bad "a typed key pressed pad buttons: $(grep 'joypad' "$T/err" | head -3)" ||
    ok "no pad buttons from typing (x, a, Return, the arrow)"
[ $f = 0 ] || { echo "--- bananafront's log:"; grep -v '^testcore: kbstate' "$T/err" | tail -30; }
exit $f
