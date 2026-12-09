#!/usr/bin/env bash
# Builds every libFuzzer target with ASan + UBSan and runs each for a while.
#
#   tools/fuzz/run.sh [seconds per target, default 60] [target ...]
#
# Needs clang++ with libFuzzer, zlib headers and python3. Work files go to
# tools/fuzz/work/ (ignored); a crash or leak lands in tools/fuzz/work/crashes/<target>/
# and makes the script exit non-zero. Keep a real find as a fixture of the
# module's own test suite (tools/<module>/fixtures/) once it is fixed.
set -euo pipefail

cd "$(dirname "$0")/../.."
SECONDS_PER_TARGET="${1:-60}"
shift || true
TARGETS=("$@")
[ ${#TARGETS[@]} -eq 0 ] && TARGETS=(zip dxbc tex serialized bundle netpolicy)

CXX="${CXX:-clang++}"
FLAGS=(-std=c++20 -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -I include -I extern/includes)
WORK=tools/fuzz/work
mkdir -p "$WORK/bin"

sources_for() {
  case "$1" in
    zip) echo "src/VivifyZip.cpp -lz" ;;
    dxbc) echo "src/VivifyDxbc.cpp" ;;
    tex) echo "src/VivifyTextureDecode.cpp" ;;
    serialized) echo "src/VivifySerializedFile.cpp" ;;
    bundle) echo "src/VivifyBundleConvert.cpp src/VivifySerializedFile.cpp src/VivifyDxbc.cpp src/VivifyTriangleTessellation.cpp src/VivifyGeometryLowering.cpp src/VivifyGeometryExpansion.cpp src/VivifyGeometryRouting.cpp" ;;
    netpolicy) echo "src/VivifyNetPolicy.cpp" ;;
    *) echo "unknown target $1" >&2; exit 2 ;;
  esac
}

seed() {
  local corpus="$WORK/corpus/$1"
  mkdir -p "$corpus"
  case "$1" in
    zip) python3 - "$corpus" <<'PY'
import io, os, sys, zipfile
out = sys.argv[1]
def mk(name, entries, method=zipfile.ZIP_DEFLATED):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", method) as z:
        for n, d in entries:
            z.writestr(n, d)
    open(os.path.join(out, name), "wb").write(b.getvalue())
mk("map", [("Info.dat", '{"_version":"2.1.0"}'), ("ExpertPlus.dat", '{"version":"3.3.0"}'), ("sub/x.vivify", b"\0" * 100)])
mk("stored", [("Info.dat", "x" * 50)], zipfile.ZIP_STORED)
mk("traversal", [("../evil", "x")])
mk("absolute", [("/tmp/evil", "x")])
PY
    ;;
    dxbc) cp tools/dxbc/fixtures/* "$corpus/" 2>/dev/null || true ;;
    bundle|serialized) python3 - "$corpus" <<'PY'
import os, sys
sys.path.insert(0, "tools/bundleconvert")
from mkbundle import build
for comp in (0, 1, 2, 3):
    build(os.path.join(sys.argv[1], "seed_%d.vivify" % comp), compression=comp, block_compression=comp, n_files=2, payload=4000)
PY
    ;;
    tex) printf '\x0a\x04\x00\x04\x00\x01\x00\x00AAAAAAAA' > "$corpus/dxt1" ;;
    netpolicy)
      printf 'https://repo.totalbs.dev/files/a.vivify' > "$corpus/ok"
      printf '{"id":"3a5f1","versions":[{"hash":"aaaa","downloadURL":"https://r2cdn.beatsaver.com/a.zip"}]}' \
        > "$corpus/beatsaver"
      ;;
  esac
}

status=0
for target in "${TARGETS[@]}"; do
  bin="$WORK/bin/fuzz_$target"
  # shellcheck disable=SC2046
  "$CXX" "${FLAGS[@]}" "tools/fuzz/fuzz_$target.cpp" $(sources_for "$target") -o "$bin"
  seed "$target"
  mkdir -p "$WORK/crashes/$target"
  echo "== fuzz_$target (${SECONDS_PER_TARGET}s)"
  # The bundle target may legitimately allocate up to the converter's 2 GiB
  # ceiling (LZMA has no ratio bound), so its memory limits sit above that.
  limits=(-rss_limit_mb=2048 -malloc_limit_mb=2048)
  [ "$target" = bundle ] && limits=(-rss_limit_mb=4096 -malloc_limit_mb=2200)
  if ! "$bin" "$WORK/corpus/$target" -max_total_time="$SECONDS_PER_TARGET" -timeout=10 -max_len=262144 \
      "${limits[@]}" -artifact_prefix="$WORK/crashes/$target/" -print_final_stats=1 \
      > "$WORK/fuzz_$target.log" 2>&1; then
    echo "FAIL fuzz_$target: see $WORK/fuzz_$target.log and $WORK/crashes/$target/"
    grep -E "ERROR|runtime error|SUMMARY" "$WORK/fuzz_$target.log" | head -5 || true
    status=1
  else
    grep -E "stat::number_of_executed_units" "$WORK/fuzz_$target.log" || true
  fi
done
exit $status
