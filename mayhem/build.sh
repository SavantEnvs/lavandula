#!/usr/bin/env bash
#
# mayhem/build.sh — build this repo's fuzz harness(es). EDIT per repo.
#
# Runs inside the commit image (mayhem/Dockerfile) as `mayhem` in /mayhem. The base image
# (ghcr.io/savantenvs/base) already exports the build contract — use these, don't redefine:
#   CC, CXX             stock clang / clang++
#   LIB_FUZZING_ENGINE  -fsanitize=fuzzer   (link into each harness that has a LLVMFuzzer entry)
#   SANITIZER_FLAGS     -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
#                       (ASan + UBSan, both set to HALT — so Mayhem catches memory AND UB defects)
#   DEBUG_FLAGS         -g -gdwarf-3   (DWARF debug info — always on for fuzz/standalone builds,
#                       independent of the sanitizer off-switch; DWARF version must be < 4)
#   RUST_DEBUG_FLAGS    -C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3
#                       (thread through RUSTFLAGS on every cargo-fuzz build)
#   GO_DEBUG_FLAGS      -gcflags=all=-N -l
#                       (thread through go build / go-fuzz-build so the linked ELF keeps symbols)
#   SRC                 /mayhem (the repo source)
#
# Contract: build EVERYTHING here — one runnable binary per fuzz harness, AND the project's test
# suite (so mayhem/test.sh only has to RUN it, never compile). Keep it ADDITIVE (build upstream as
# upstream documents; don't edit upstream files). IMPORTANT: build the PROJECT ITSELF with
# $SANITIZER_FLAGS and $DEBUG_FLAGS (not just the harness) so the fuzzed code is instrumented
# AND carries DWARF < 4 symbols — otherwise ASan/UBSan only see the harness, not the library
# you're trying to find bugs in, and backtraces won't resolve project source lines. Build the TEST
# suite with the project's NORMAL flags (a clean, independent build) so test.sh stays an honest
# functional oracle and won't false-fail on benign UB. Leave the test binary/runner where test.sh
# expects it.
set -euo pipefail

# clang rejects SOURCE_DATE_EPOCH='' (empty) — it must be unset or a valid integer.
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

# Build knobs come from the ENVIRONMENT (overridable), with sane defaults — no if-statements,
# just parameter-expansion fallbacks. Default sanitizers are the base's ASan+UBSan (halting); override
# per build via the Dockerfile's `--build-arg SANITIZER_FLAGS="..."`.
# NB: SANITIZER_FLAGS uses `=` (no colon) on purpose — `=` only fills when the var is UNSET, so an
# explicit EMPTY value (`--build-arg SANITIZER_FLAGS=`) is honored and builds with NO sanitizers
# (useful when you want the program's natural crash / full backtrace, not an ASan report). The other
# knobs use `:=` (default on empty too). MAYHEM_JOBS sets build parallelism (falls back to nproc).
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
# DEBUG_FLAGS carries DWARF debug info INDEPENDENTLY of the sanitizer off-switch (so an empty
# SANITIZER_FLAGS still yields DWARF symbols). DWARF MUST be < 4 (Mayhem triage can't read >=4); clang-19's
# plain `-g` emits DWARF-5, so `-gdwarf-3` is explicit. Apply $DEBUG_FLAGS to the fuzz/harness/standalone
# builds (NOT the test/oracle build). Rust/Go carry the same intent via their language flags below.
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${RUST_DEBUG_FLAGS:=-C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3}"
: "${GO_DEBUG_FLAGS:=-gcflags=all=-N -l}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
# COVERAGE_FLAGS: empty by default → no effect on the normal oracle build. Set it via the Dockerfile's
# `--build-arg COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` to instrument the TEST
# build for source-coverage measurement (how much of the project the test suite actually exercises —
# a quality signal for the oracle; complements the anti-reward-hack sabotage check). APPEND it to the
# test build's compile+link flags in step 3 (NOT the fuzz build); after `test.sh` runs, merge with
# `llvm-profdata` and report with `llvm-cov`. Empty value is honored (`=`, not `:=`).
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS RUST_DEBUG_FLAGS GO_DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

# Upstream's makefile is one `gcc $(find src -name '*.c') -lsqlite3` line with -Werror and no library
# target, so build the same source set ourselves: every src/**/*.c except the CLI's src/main.c.
OUT="$SRC/mayhem/out"            # objects/archives (gitignored by mayhem/.gitignore)
mkdir -p "$OUT"
mapfile -t LIB_SRCS < <(find src -name '*.c' ! -path src/main.c | LC_ALL=C sort)
INC="-I$SRC/src/include"
LIBS="-lsqlite3 -lpthread -lm"

# build_lib <cc> <objdir> <archive> <flags...>: compile LIB_SRCS into a static archive.
build_lib() {
  local cc="$1" objdir="$2" archive="$3"; shift 3
  rm -rf "$objdir"; mkdir -p "$objdir"
  local objs=() n=0 f o
  for f in "${LIB_SRCS[@]}"; do
    o="$objdir/$(printf '%03d' "$n")_$(basename "${f%.c}").o"; n=$((n + 1))
    "$cc" "$@" $INC -c "$f" -o "$o" &
    objs+=("$o")
    while [ "$(jobs -rp | wc -l)" -ge "$MAYHEM_JOBS" ]; do wait -n; done
  done
  wait
  rm -f "$archive"; ar rcs "$archive" "${objs[@]}"
}

# 1) The project, sanitized + DWARF-3: once with libFuzzer's coverage instrumentation for the fuzzers,
#    once without it for the standalone reproducers (which link no libFuzzer runtime).
# shellcheck disable=SC2086
build_lib "$CC" "$OUT/obj-fuzz" "$OUT/liblavu_fuzz.a" $SANITIZER_FLAGS $DEBUG_FLAGS -O1 -fsanitize=fuzzer-no-link
# shellcheck disable=SC2086
build_lib "$CC" "$OUT/obj-standalone" "$OUT/liblavu_standalone.a" $SANITIZER_FLAGS $DEBUG_FLAGS -O1
# shellcheck disable=SC2086
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.c" -o "$OUT/lsan_off.o"
# shellcheck disable=SC2086
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/standalone_main.o"

# 2) libFuzzer harnesses, each linked twice: fuzzer + run-once standalone reproducer.
for h in fuzz_http_request fuzz_json fuzz_base64_decode fuzz_base64_encode fuzz_dotenv; do
  # shellcheck disable=SC2086
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS -O1 $INC $LIB_FUZZING_ENGINE "$SRC/mayhem/harnesses/$h.c" \
      "$OUT/lsan_off.o" "$OUT/liblavu_fuzz.a" $LIBS -o "$SRC/$h"
  # shellcheck disable=SC2086
  $CC $SANITIZER_FLAGS $DEBUG_FLAGS -O1 $INC "$SRC/mayhem/harnesses/$h.c" "$OUT/standalone_main.o" \
      "$OUT/lsan_off.o" "$OUT/liblavu_standalone.a" $LIBS -o "$SRC/$h-standalone"
done

# 3) Lavender schema compiler: its parser exit(1)s on an unexpected token, so it is a file-input
#    AFL target (afl-clang-fast, same sanitizers); an AFL target is its own reproducer.
# shellcheck disable=SC2086
build_lib afl-clang-fast "$OUT/obj-afl" "$OUT/liblavu_afl.a" $SANITIZER_FLAGS $DEBUG_FLAGS -O1
# shellcheck disable=SC2086
afl-clang-fast $SANITIZER_FLAGS $DEBUG_FLAGS -O1 $INC "$SRC/mayhem/harnesses/lavender_schema.c" \
    "$SRC/mayhem/lsan_off.c" "$OUT/liblavu_afl.a" $LIBS -o "$SRC/lavender_schema"

# 4) Upstream's own test suite (test/*.c, `make test`'s source set) with NORMAL flags — no
#    sanitizers — so mayhem/test.sh only runs it.
# shellcheck disable=SC2086
$CC -O1 $COVERAGE_FLAGS -Isrc "${LIB_SRCS[@]}" test/*.c $LIBS -o "$OUT/test_runner"
