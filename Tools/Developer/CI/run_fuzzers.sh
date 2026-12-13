#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Runs every fuzz target in <build>/bin for <seconds> each, with a new seed
# each time so nightly runs explore different inputs. A crash leaves its input
# in test-results/fuzz/; copy it into Tests/Fuzz/Corpus/<Target>/ once fixed,
# so the normal test run replays it from then on.
#
#   Tools/Developer/CI/run_fuzzers.sh build/RelWithDebInfo-0.0.12 1800
set -uo pipefail

build="$1"
seconds="$2"
seed="$(date +%s)"
out="test-results/fuzz"
mkdir -p "$out"
failed=()

for target in NetworkPacketFuzz RpcCodecFuzz SnapshotWireFuzz GameplayCommandFuzz; do
  exe="$build/bin/$target"
  if [ ! -x "$exe" ]; then
    echo "::error::$target was not built"
    failed+=("$target (not built)")
    continue
  fi
  echo "::group::$target ($seconds s, seed $seed)"
  if ! "$exe" --seconds "$seconds" --seed "$seed" --crash-dir "$out" \
      "Tests/Fuzz/Corpus/$target" 2>&1 | tee "$out/$target.log"; then
    failed+=("$target")
  fi
  echo "::endgroup::"
done

{
  echo "## Fuzzing"
  echo
  echo "Each network decoder got $seconds s of malformed input (seed $seed)."
  if [ "${#failed[@]}" -eq 0 ]; then
    echo "No crash."
  else
    echo "**Crashed:** ${failed[*]}. The input that crashed is in the fuzz-results artifact."
  fi
} >> "${GITHUB_STEP_SUMMARY:-/dev/null}"

[ "${#failed[@]}" -eq 0 ]
