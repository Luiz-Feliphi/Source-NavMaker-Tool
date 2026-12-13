#!/bin/sh
# Proves the engine's own NAV reader accepts what we write. Usage: run.sh [build-dir] [nav files...]
# Needs the Valve SDK at $NM_SDK (default C:/Users/banke/dev-ref/source-sdk-2013) and hl2_src-2018 at $NM_SDK2018
# (CS:S layout only); g++ and gcc from C:/gnuCompile/bin. Nothing from the SDK is copied into the project: the loading
# functions are cut out into the build folder at run time (extract.py).
# Without file arguments it uses the real files of the installed games (Garry's Mod, TF2) through the real-file test.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$HERE/../../.."
BUILD="${1:-build/main}"; [ $# -gt 0 ] && shift
SDK="${NM_SDK:-C:/Users/banke/dev-ref/source-sdk-2013}"; SDK18="${NM_SDK2018:-C:/Users/banke/dev-ref/hl2_src-2018}"
OUT="$ROOT/build/engine_reader"; mkdir -p "$OUT/in" "$OUT/rewritten"
PATH="/c/gnuCompile/bin:$PATH"; export PATH
python "$HERE/extract.py" "$SDK" "$SDK18" "$OUT/extracted.inc"
g++ -std=gnu++17 -O1 -w -fpermissive -static -I "$OUT" -I "$HERE" -o "$OUT/engine_reader.exe" "$HERE/engine_reader.cpp"
gcc -O1 -w -I "$ROOT/Core/include" -I "$ROOT/Tests" -o "$OUT/navtool.exe" "$HERE/navtool.c" \
    "$ROOT/Core/Serialization/navfile.c" "$ROOT/Core/Navigation/mesh.c" "$ROOT/Core/Common/common.c" -lm -lpthread
if [ $# -eq 0 ]; then
    rm -f "$OUT/in/"*.nav
    NM_NAV_DUMP="$OUT/in" "$ROOT/$BUILD/test_serialize_real_files.exe" > /dev/null
    set -- "$OUT/in/"*.nav
fi
for s in 0 1 2; do "$OUT/navtool.exe" synth $s "$OUT/in/synthetic_sub$s.nav"; done
fail=0; n=0
check() {   # file mode
    ours=$("$OUT/navtool.exe" checksum "$2" "$1"); theirs=$("$OUT/engine_reader.exe" "$2" "$1" 2>/dev/null) || theirs="$theirs (engine exit $?)"
    n=$((n+1))
    if [ "$ours" = "$theirs" ]; then echo "OK    $2 $(basename "$1"): ${ours#result=OK code=0 }"
    else echo "DIFF  $2 $(basename "$1")"; echo "  ours:   $ours"; echo "  engine: $theirs"; fail=$((fail+1)); fi
}
mode_of() { case "$(basename "$1")" in tf2__*|*_tf2.nav) echo tf;; synthetic_sub1*) echo cs;; synthetic_sub2*) echo tf;; *) echo base;; esac; }
for f in "$@" "$OUT/in/synthetic_sub0.nav" "$OUT/in/synthetic_sub1.nav" "$OUT/in/synthetic_sub2.nav"; do
    m=$(mode_of "$f")
    check "$f" "$m"                                                   # the file as it is
    r="$OUT/rewritten/$(basename "$f")"
    "$OUT/navtool.exe" rewrite "$f" "$r" && check "$r" "$m"           # and as our writer emits it
done
# Controls: the harness must notice damage, or "OK" above would mean nothing.
f=$(ls "$OUT/in/"*gm_flatgrass.nav "$OUT/in/"synthetic_sub0.nav 2>/dev/null | head -1)
head -c 3000 "$f" > "$OUT/in/control_truncated.bin"
"$OUT/engine_reader.exe" base "$OUT/in/control_truncated.bin" 2>/dev/null | grep -q "result=OK.*overflow=0" && { echo "FAIL  control: truncation not noticed"; fail=$((fail+1)); } || { echo "OK    control: a truncated file is not loaded by the engine code (error, overflow or crash)"; }
python -c "import sys;d=bytearray(open(sys.argv[1],'rb').read());d[200]^=0x40;open(sys.argv[2],'wb').write(d)" "$f" "$OUT/in/control_flipped.bin"
[ "$("$OUT/engine_reader.exe" base "$OUT/in/control_flipped.bin" 2>/dev/null | sed 's/.*checksum=//')" != "$("$OUT/engine_reader.exe" base "$f" 2>/dev/null | sed 's/.*checksum=//')" ] && echo "OK    control: a flipped bit changes the checksum" || { echo "FAIL  control: checksum blind to a changed byte"; fail=$((fail+1)); }
rm -f "$OUT/in/control_"*
echo "$n engine loads, $fail differences"
[ $fail -eq 0 ]
