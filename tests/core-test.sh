#!/bin/bash
# core-test.sh: BananaFront answers the environment as RetroArch does (the experimental-bit commands included), and
# READ_CORE_MEMORY resolves the core's map; with tests/testcore.c (make test builds it)
set -u
cd "$(dirname "$0")/.."
T=$(mktemp -d "${TMPDIR:-/tmp}/bf-core.XXXXXX"); trap 'rm -rf "$T"' EXIT
echo x > "$T/game.tst"; mkfifo "$T/cmd"
ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null ./build/host/bananafront --saves "$T/s" --states "$T/st" \
    --shots "$T/sh" --config "$T/c" build/host/testcore.so "$T/game.tst" < "$T/cmd" > "$T/out" 2> "$T/err" &
exec 7> "$T/cmd"; sleep 0.5; echo "READ_CORE_MEMORY c100 8" >&7; sleep 0.3; echo QUIT >&7; sleep 0.5; exec 7>&-; wait
f=0
for q in pixel_format input_bitmasks support_achievements fastforwarding memory_maps; do
    grep -q "testcore: $q = 1" "$T/err" && echo "ok   $q answered" || { echo "FAIL $q not answered"; f=1; }
done
grep -q "^READ_CORE_MEMORY c100 54 45 53 54 43 4F 52 45$" "$T/out" && echo "ok   READ_CORE_MEMORY through the map" || { echo "FAIL memory: $(cat $T/out)"; f=1; }
# the map sent from the first retro_run (mGBA does that): READ_CORE_MEMORY and the companion export see it
mkfifo "$T/cmd2"
TESTCORE_LATE_MAPS=1 ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null ./build/host/bananafront --saves "$T/s" \
    --states "$T/st" --shots "$T/sh" --config "$T/c" build/host/testcore.so "$T/game.tst" < "$T/cmd2" > "$T/out2" 2> "$T/err2" &
exec 7> "$T/cmd2"; sleep 0.5; echo "READ_CORE_MEMORY c100 8" >&7; sleep 0.3; echo QUIT >&7; sleep 0.5; exec 7>&-; wait
grep -q "^READ_CORE_MEMORY c100 54 45 53 54 43 4F 52 45$" "$T/out2" && echo "ok   a map sent after the load is used" || { echo "FAIL late map: $(cat $T/out2)"; f=1; }
# a heavy core (9 ms frames: two never fit in a refresh) with a spike (22 ms) every 60 frames: each owed frame is caught up while the flip waits
TESTCORE_FRAME_MS=9 TESTCORE_SPIKE_EVERY=60 ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_FLOOR=0 \
    ./build/host/bananafront --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 420 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err3"
c=$(grep -o "END .*caught-up [0-9]*" "$T/err3" | grep -o "caught-up [0-9]*" | grep -o "[0-9]*$")
[ "${c:-0}" -ge 4 ] && echo "ok   a heavy core's owed frames caught up ($c)" || { echo "FAIL catch-up: $(grep END "$T/err3")"; f=1; }
# #219: Quick settings > Picture size is kept per system ($BANANAFRONT_DATA/picture.conf, scale.<system>) and the
# next start of any game of that system uses it, over the launcher's --scale; another system keeps the launcher's
mkdir -p "$T/d"; printf 'scale.gba = integer\nscale.snes = stretch\n' > "$T/d/picture.conf"
BANANAFRONT_DATA="$T/d" ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_NULL_HZ=0 ./build/host/bananafront \
    --system gba --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 5 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err4"
grep -q "picture size: integer (Quick settings, gba)" "$T/err4" && echo "ok   the saved picture size used at the next start" || { echo "FAIL saved picture size: $(grep -i 'picture size' "$T/err4")"; f=1; }
BANANAFRONT_DATA="$T/d" ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_NULL_HZ=0 ./build/host/bananafront \
    --system gb --scale integer --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 5 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err5"
grep -q "picture size: integer (the launcher's)" "$T/err5" && echo "ok   a system with none saved keeps the launcher's" || { echo "FAIL launcher's picture size: $(grep -i 'picture size' "$T/err5")"; f=1; }
# #359: Quick settings > Shader is kept per system in the same picture.conf, and the next start uses it over the
# launcher's --shader (Settings > Other systems > Shader's default); a saved "off" keeps the shader off for that
# system, another system keeps the launcher's
printf 'shader.gba = zfast-lcd\nshader.snes = off\nscale.gba = integer\n' > "$T/d/picture.conf"
BANANAFRONT_DATA="$T/d" ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_NULL_HZ=0 ./build/host/bananafront \
    --system gba --shader sharp-bilinear --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 5 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err7"
grep -q "shader: zfast-lcd (Quick settings, gba)" "$T/err7" && echo "ok   the saved shader used at the next start" || { echo "FAIL saved shader: $(grep -i 'shader:' "$T/err7")"; f=1; }
BANANAFRONT_DATA="$T/d" ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_NULL_HZ=0 ./build/host/bananafront \
    --system snes --shader sharp-bilinear --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 5 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err8"
grep -q "shader: off (Quick settings, snes)" "$T/err8" && echo "ok   a saved Off keeps the shader off" || { echo "FAIL saved shader Off: $(grep -i 'shader:' "$T/err8")"; f=1; }
BANANAFRONT_DATA="$T/d" ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_NULL_HZ=0 ./build/host/bananafront \
    --system gb --shader sharp-bilinear --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 5 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err9"
grep -q "shader: sharp-bilinear (the launcher's)" "$T/err9" && echo "ok   a system with no shader saved keeps the launcher's" || { echo "FAIL launcher's shader: $(grep -i 'shader:' "$T/err9")"; f=1; }
# a vertical arcade game (FinalBurn Neo, MAME): SET_ROTATION answered and the 64x48 picture shown turned, 48x64,
# its screenshot too; 0 leaves it as it is
pngsize() { od -An -tu1 -j16 -N8 "$1" | awk '{ printf "%dx%d", $3 * 256 + $4, $7 * 256 + $8 }'; }
for r in 1 0; do
    mkfifo "$T/cmdr$r"
    TESTCORE_ROTATION=$r ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null ./build/host/bananafront --saves "$T/s" \
        --states "$T/st" --shots "$T/shr$r" --config "$T/c" build/host/testcore.so "$T/game.tst" < "$T/cmdr$r" > /dev/null 2> "$T/errr$r" &
    exec 7> "$T/cmdr$r"; sleep 0.5; echo SCREENSHOT >&7; sleep 0.3; echo QUIT >&7; sleep 0.5; exec 7>&-; wait
done
grep -q "testcore: rotation = 1" "$T/errr1" && echo "ok   rotation answered" || { echo "FAIL rotation not answered"; f=1; }
shown=$(grep -o "the last [0-9]*x[0-9]*" "$T/errr1"); shot=$(pngsize "$(ls "$T"/shr1/*.png 2>/dev/null | head -n 1)" 2>/dev/null)
[ "$shown/$shot" = "the last 48x64/48x64" ] && echo "ok   a turned picture shown and saved turned" || { echo "FAIL turned picture: '$shown' '$shot'"; f=1; }
shown=$(grep -o "the last [0-9]*x[0-9]*" "$T/errr0"); shot=$(pngsize "$(ls "$T"/shr0/*.png 2>/dev/null | head -n 1)" 2>/dev/null)
[ "$shown/$shot" = "the last 64x48/64x48" ] && echo "ok   rotation 0 leaves the picture as it is" || { echo "FAIL rotation 0: '$shown' '$shot'"; f=1; }
# a computer's core (VICE, Fuse): its keyboard callback taken and RETRO_DEVICE_KEYBOARD among the devices (the on-screen
# keyboard's keys themselves: tests/test_input.c, and tests/keyboard-test.sh where /dev/uinput can be read)
TESTCORE_KEYBOARD=1 ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null BANANAFRONT_NULL_HZ=0 ./build/host/bananafront \
    --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" --frames 5 \
    build/host/testcore.so "$T/game.tst" < /dev/null > /dev/null 2> "$T/err6"
grep -q "testcore: keyboard_callback = 1" "$T/err6" && grep -q "testcore: keyboard_capability = 1" "$T/err6" &&
    echo "ok   a computer core's keyboard: callback taken, RETRO_DEVICE_KEYBOARD offered" ||
    { echo "FAIL keyboard: $(grep 'testcore: keyboard' "$T/err6")"; f=1; }
# fast-forward holds the clock's floor up (cpugov.c), but not while the game is paused; back up after
mkdir -p "$T/cpu"; echo "408000 816000 1416000 1992000" > "$T/cpu/scaling_available_frequencies"
echo schedutil > "$T/cpu/scaling_governor"; echo 408000 > "$T/cpu/scaling_min_freq"; echo 1992000 > "$T/cpu/scaling_max_freq"
mkfifo "$T/cmdf"
BANANAFRONT_CPUFREQ_DIR="$T/cpu" BANANAFRONT_DATA="$T/df" ASAN_OPTIONS=detect_leaks=0 BANANAFRONT_INPUT=/dev/null \
    ./build/host/bananafront --saves "$T/s" --states "$T/st" --shots "$T/sh" --config "$T/c" \
    build/host/testcore.so "$T/game.tst" < "$T/cmdf" > /dev/null 2> "$T/errf" &
exec 7> "$T/cmdf"; sleep 0.7; seen=""
for c in FAST_FORWARD PAUSE_TOGGLE PAUSE_TOGGLE FAST_FORWARD; do
    echo $c >&7; sleep 0.5
    [ "$(cat "$T/cpu/scaling_min_freq")" -ge 1416000 ] && seen="$seen high" || seen="$seen low"
done
echo QUIT >&7; sleep 0.5; exec 7>&-; wait
[ "$seen" = " high low high low" ] && echo "ok   fast-forward's clock let go in a pause" ||
    { echo "FAIL fast-forward's clock:$seen (high low high low)"; grep -i cpugov "$T/errf"; f=1; }
exit $f
