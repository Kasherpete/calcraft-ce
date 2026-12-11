#!/usr/bin/env bash
# Builds the benchmark / verification harness (bench.c) against a copy of src/ and runs it in CEmu.
#
# Usage: utils/bench/run_bench.sh [out_dir] [extra CFLAGS...]
#   utils/bench/run_bench.sh /tmp/bench -DBENCH_VIEWS=100                    timings only
#   utils/bench/run_bench.sh /tmp/bench -DFILL_REFERENCE -DBENCH_VIEWS=100   + compare with fill_ref.c
#   WORLD=dense utils/bench/run_bench.sh ...                                 another world preset (make_world.py)
#   SHOTS=14                                                                 screenshots (2 s apart)
# The results are on the last screenshot (out_dir/shots/tNN.png, printed at the end). The
# reference is slow: 100 views need about 14 screenshots, timings alone about 7.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$(realpath -m "${1:-/tmp/wireframe_bench}")"
shift || true
rm -rf "$OUT"; mkdir -p "$OUT"
cp -r "$ROOT/src" "$ROOT/font" "$ROOT/makefile" "$OUT/"
mkdir -p "$OUT/utils"; cp "$ROOT/utils/gen_relocs.py" "$OUT/utils/"
cp "$ROOT/utils/bench/bench.c" "$OUT/src/main.c"
python3 "$ROOT/utils/make_world.py" "$OUT/WORLD.8xv" --preset "${WORLD:-test}"
# the cells make_world.py moves the world by (its margin()): the harness positions are world cells
ORIGIN=$(cd "$ROOT/utils" && python3 -c "import make_world as m; w = m.PRESETS['${WORLD:-test}'](); print(f'-DORIGIN_X={m.margin(w.size_x) * m.CHUNK} -DORIGIN_Z={m.margin(w.size_z) * m.CHUNK}')")
echo "CFLAGS += -DPROFILE=1 -Wno-shift-negative-value $ORIGIN $*" >> "$OUT/makefile"
(cd "$OUT" && make -j4 build 2>&1 | grep -iE "warning|error" || true)
PRG="$OUT/bin/$(sed -n "s/^NAME = //p" "$ROOT/makefile").8xp"
test -f "$PRG"
FILES="$OUT/WORLD.8xv" SHOTS=${SHOTS:-7} "$ROOT/utils/run_cemu.sh" "$PRG" "$OUT/shots" > /dev/null
ls "$OUT"/shots/t*.png | tail -1
