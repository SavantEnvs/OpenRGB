#!/usr/bin/env bash
#
# mayhem/test.sh — run the OpenRGB known-answer self-test built by mayhem/build.sh (normal flags).
# Upstream ships no test suite; openrgb_selftest checks concrete values the core must produce: SDK
# binary and JSON device descriptions round-trip field by field, legacy .orp and .json profiles
# read back the exact controller written, and SettingsManager load/set/modify give the expected
# values. Each check prints PASS/FAIL <name>; a neutered program prints nothing and fails here.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SRC:=/mayhem}"
cd "$SRC"

emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

EXPECTED=13
runner="$SRC/build/mayhem-test/openrgb_selftest"
if [ ! -x "$runner" ]; then
  echo "test.sh: $runner missing — run mayhem/build.sh first" >&2
  emit_ctrf "openrgb-selftest" 0 "$EXPECTED"
  exit 1
fi

out=$("$runner" 2>&1); rc=$?
echo "$out"
passed=$(grep -c '^PASS ' <<<"$out" || true)
failed=$(grep -c '^FAIL ' <<<"$out" || true)
# Checks that never reported (crash, early exit, no-op) count as failures.
missing=$(( EXPECTED - passed - failed ))
[ "$missing" -gt 0 ] && failed=$(( failed + missing ))
[ "$rc" -ne 0 ] && [ "$failed" -eq 0 ] && failed=1
emit_ctrf "openrgb-selftest" "$passed" "$failed"
