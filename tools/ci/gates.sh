#!/usr/bin/env bash
# The CI gates, one per argument, so the workflow can give each its own step and a
# local run can reproduce any of them:
#
#   BIN=build/bin tools/ci/gates.sh tests-interp tests-vm tests-vm-reference fuzz fuzz-vm-reference fuzz-order gloom old-reel crawler gatorquest embed-quickstart lsp lsp-latency spider selftest site checker-revision
#   tools/ci/gates.sh all
#
# BIN is the directory holding the built executables (default: build/bin under the
# repository root; a relative BIN is taken from the repository root too). FUZZ_ITERATIONS
# sets a fuzz run's program count (default 300) and FUZZ_CORPUS a directory it keeps divergent programs in. The milestone gates outside `all`
# (gloom-workers, gloom-long, timedemo, amalgamation, coverage, moves) are the battery's (tools/ci/battery.sh).
#
# The android gate cross-compiles the library and the suites with the Android NDK (libc++, the standard library Apple
# platforms use too; the 32-bit ABI catches pointer-size assumptions). It builds and runs nothing else, and skips with a
# message when no NDK is found. ANDROID_NDK_ROOT names the NDK (else ANDROID_NDK_HOME, ANDROID_NDK, or the newest ndk/
# under ANDROID_HOME, ANDROID_SDK_ROOT or the SDK's default home); ANDROID_ABIS the ABIs (default arm64-v8a armeabi-v7a);
# ANDROID_BUILD_DIR the build tree (default build-android, one directory per ABI; relative to the repository root).
#
# The wasm gate builds the engine as WebAssembly (tools/jaiscript_web, the site's Play pages) with Emscripten, a 32-bit
# libc++ target that runs, on WebAssembly threads (JAISCRIPT_WASM_THREADS), and plays GLOOM's (serial and on four workers),
# the crawler's and the old reel's shims headless under Node
# (tools/jaiscript_web/run_node.mjs) to the hashes the native gates expect, then runs tools/jaiscript_web/catches.jai, which
# needs the library's own catches and the browser's entropy and sleeps its way past its execution budget, and
# tools/ci/math_determinism.jai, whose hash of the math functions' results every platform prints. It skips with a message
# when no Emscripten SDK (EMSDK, else em++ on PATH) or no node is found. WASM_BUILD_DIR names the tree (default build-wasm).
#
# The two differentials: `fuzz` runs each program on the interpreter and the optimized VM, `fuzz-vm-reference` on the
# optimized VM and the VM in reference mode (engine::vm_reference_mode: every optimization off), so a divergence there is a
# bug of an optimized lane. `fuzz-order` runs the ordering band with call arguments. tests-vm-reference runs the suite with
# --backend=vm-reference.
#
# The coverage gate builds the suites with JAISCRIPT_VM_COVERAGE (the vm counts what each instruction runs and why) in a Release
# tree of its own and runs the two suites whose checks no other build compiles, Path Census and Normal Form, on the interpreter,
# the VM and the VM reference. COVERAGE_BUILD_DIR names the tree (default build-coverage, relative to the repository root).
#
# The moves gate builds the suites and the fuzzer with JAISCRIPT_STACK_MOVES (the vm's value stack moves at every push, the block it
# left filled) in a Release tree of its own and runs every suite on the VM and the VM reference and a short differential fuzz run: a pointer
# into the stack kept while script ran is a wrong answer there, or a write told on stderr, which fails the gate too. MOVES_BUILD_DIR names
# the tree (default build-moves).
#
# The asan gate builds its own Debug tree under AddressSanitizer (with UndefinedBehaviorSanitizer on GCC and Clang, at -O1;
# MSVC has no UBSan) and runs the suites on the interpreter and the VM, then a short differential fuzz run that must also
# report no crash. ASAN_BUILD_DIR names the tree (default build-asan, relative to the repository root) and FUZZ_ITERATIONS
# the fuzz count (default 100). With cl on PATH and no CXX set it builds with MSVC and copies the ASan runtime DLL beside the
# binaries. The interpreter's Debug suite runs for hours under it, so neither `all` nor the battery includes it.
#
# The clang gate builds the suites with Clang and runs them on the VM and the interpreter: Clang spells some names unlike MSVC
# (a function-local class is its bare name), so a suite green on MSVC can fail there. CLANG_CXX names clang++ (else clang++ on
# PATH, else Visual Studio's), CLANG_BUILD_DIR the tree (default build-clang), CLANG_BUILD_TYPE=Debug the build whose asserts see the VM's chained steps (MSVC's has none); it skips with a message when no clang++ is found.
#
# The checker-revision gate runs no binary: the committed include/jaiscript/detail/jaibite_checker_revision.hpp is the value
# tools/ci/checker_revision.py computes from the library's code in this checkout, after the generator's own checks.
#
# HASH_BACKENDS names the backends the runner's hash gates (gatorquest, timedemo) run (default "vm interp"; the per-change
# tier passes "vm" unless its interpreter tier is picked, tools/ci/targeted.sh). GLOOM, the old reel, the crawler and the
# quickstart link the library without the interpreter: their gates run the VM, and skip when HASH_BACKENDS leaves it out.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BIN="${BIN:-build/bin}"
case "$BIN" in
	/* | [A-Za-z]:*) ;;
	*) BIN="$ROOT/$BIN" ;;
esac

# The reference hashes each example prints for its deterministic headless run.
GLOOM_FRAME=7fecc09815bb64e0
GLOOM_STATE=3580805725
GLOOM_SHOWCASE_FRAME=1b6efa4fcae4e573
GLOOM_SHOWCASE_SEXT=858885a335d69102
GLOOM_SHOWCASE_HALF=e1e62cb65c9774fe
GLOOM_SHOWCASE_ASCII=d8e16c271412bf5d
GLOOM_SOUND="24 effects, 136535 bytes, bank 4270573572, 25 cues 1838541177"
GLOOM_SHIM_FRAMES=20918499
OLD_REEL_STREAM=04c2f0009cddf0e4
OLD_REEL_JULIA_STREAM=2006425744
CRAWLER_STATE=2459230215
CRAWLER_GOD_STATE=4133945146
CRAWLER_FRAMES=a36b9a559cf181a17c6d5d20ea7eadf7e0f6ae4c4c4682b70576dc1dd84916d1
CRAWLER_SMALL_FRAMES=6603814f43ca70b55e24cd901d97d94f709cc9f3b7c5d444f77cf9e2bb83ec2a
CRAWLER_WIDE_FRAMES=aa849fd242eeaeaf5a808184e13be3cfaaac7863bba5c6c1e92f3e0a6e936e9a
GATORQUEST_STATE=3218840367
GATORQUEST_TOUR_STATE=2752036546
GATORQUEST_TOUR_FRAMES=3186012716
GATORQUEST_TITLE_FRAMES=4000157523
GLOOM_LONG_FRAME=dfd969ed5a336dca
GLOOM_LONG_STATE=1503537018
TIMEDEMO_STATE=1746772898
TIMEDEMO_FRAME=3787136379
TIMEDEMO_SEXT_FRAME=3585595484
TIMEDEMO_SEXT_STATE=1790055606

# Deep-recursion tests outgrow Linux's 8 MB main-thread stack in Debug builds; the
# Windows binaries link a 128 MB stack, so match it where the shell allows.
ulimit -s 131072 2>/dev/null || true

. "$ROOT/tools/ci/python.sh"
# Python buffers a pipe's output, and the watchdog (jai_gate_run --idle) reads silence as a hang
export PYTHONUNBUFFERED=1

LOG="$(mktemp)"
trap 'rm -f "$LOG"' EXIT

run() {
	echo "+ $*"
	"$@"
}

# Runs the command with its output shown and a CR-stripped copy kept in $LOG, each line passed on as it ends: tr held a long run's
# progress lines in its pipe buffer, which a gate's watchdog took for silence
run_logged() {
	echo "+ $*"
	"$@" 2>&1 | awk '{ gsub(/\r/, ""); print; fflush() }' | tee "$LOG"
}

want() {
	grep -Eq -- "$2" "$LOG" || { echo "::error::$1"; exit 1; }
}

HASH_BACKENDS="${HASH_BACKENDS:-vm interp}"
hash_on() { case " $HASH_BACKENDS " in *" $1 "*) return 0 ;; *) return 1 ;; esac; }

# JAI_TEST_SHARD=i/n runs one shard of the suites (jaiscript_tests --shard; tools/ci/ci_lib.sh jai_suites); --progress prints a
# dot per test, the output the watchdog reads as progress. JAI_TEST_SHARDS=n runs a suite as n shards, each its own process
# and log, printed in shard order as they end (the Debug suites are single-threaded: a 4-vCPU runner takes them in a third of the
# time); JAI_TEST_AT_ONCE=k keeps at most k of them running (default all).
suite_run() {
	local backend="$1" shards="${JAI_TEST_SHARDS:-1}" at_once="${JAI_TEST_AT_ONCE:-${JAI_TEST_SHARDS:-1}}" dir i failed=0 pids=()
	if [ -n "${JAI_TEST_SHARD:-}" ] || [ "$shards" -le 1 ]; then
		run "$BIN/jaiscript_tests" --progress --backend="$backend" ${JAI_TEST_SHARD:+"--shard=$JAI_TEST_SHARD"}
		return
	fi
	dir="$(mktemp -d)"
	echo "+ $BIN/jaiscript_tests --progress --backend=$backend, shards 0..$((shards - 1)) of $shards, $at_once at once"
	for ((i = 0; i < shards + at_once; i++)); do
		if [ "$i" -ge "$at_once" ] && [ "$((i - at_once))" -lt "$shards" ]; then
			wait "${pids[$((i - at_once))]}" || failed=1
			echo "-- shard $((i - at_once))/$shards"
			tr -d '\r' < "$dir/$((i - at_once)).log"
		fi
		if [ "$i" -lt "$shards" ]; then
			"$BIN/jaiscript_tests" --progress --backend="$backend" "--shard=$i/$shards" > "$dir/$i.log" 2>&1 &
			pids+=($!)
		fi
	done
	rm -rf "$dir"
	[ "$failed" = 0 ] || { echo "::error::jaiscript_tests --backend=$backend: a shard failed"; return 1; }
}

gate_tests_interp() { suite_run interpreter; }
gate_tests_vm() { suite_run vm; }
gate_tests_vm_reference() { suite_run vm-reference; }

fuzz_run() {
	local corpus=()
	[ -n "${FUZZ_CORPUS:-}" ] && corpus=(--corpus "$FUZZ_CORPUS")
	run_logged "$BIN/jaiscript_fuzz" --seed-start 1 --iterations "${FUZZ_ITERATIONS:-300}" --max-depth 3 --timeout-ms 250 --isolate "${corpus[@]+"${corpus[@]}"}" "$@"
	want "fuzz: expected no new divergence" "new divergences: ?0\\b"
}

gate_fuzz() { fuzz_run; }
gate_fuzz_vm_reference() { fuzz_run --vm-reference; }

# The ordering band with call arguments (writing calls beside reads of what they write, three oracles: the backends, the
# metamorphic variant and the spec model), then the seeds past the band that once diverged
ORDER_SEEDS=(710115 710329 710548 710591 710665 710791 710960 760275 760410 760428 760626)
gate_fuzz_order() {
	fuzz_run --order-args
	local seed
	for seed in "${ORDER_SEEDS[@]}"; do
		run_logged "$BIN/jaiscript_fuzz" --seed "$seed" --order-args --max-depth 3 --timeout-ms 250 --isolate
		want "fuzz-order: expected no divergence at seed $seed" "new divergences: ?0\\b"
	done
}

vm_only() { hash_on vm || { echo "$1: its one backend is the VM, which HASH_BACKENDS leaves out; skipped"; return 1; }; }

# gloom_hashes <ticks> <workers> <frame hash> <STATE_HASH> [look [flags...]]: the reference look draws the frames the ports
# reproduce, the showcase look the game as played; both run the same simulation, so STATE_HASH is one number. The showcase
# look also builds its sound bank and counts the cues it would play, reported as GLOOM_SOUND.
gloom_hashes() {
	vm_only gloom || return 0
	cd "$ROOT/examples/gloom"
	local ticks="$1" workers="$2" frame="$3" state="$4" look="${5:-reference}"
	shift $(($# < 5 ? $# : 5))
	run_logged "$BIN/jai_gloom" --smoke --ticks "$ticks" --seed 666 --workers "$workers" --look "$look" --scripts "$ROOT/examples/gloom/scripts" "$@"
	want "gloom vm ($ticks ticks, $workers workers, $look look $*): expected frame hash $frame and STATE_HASH $state" "^vm +\\|.*\\| $frame +\\| $state\$"
	if [ "$look" = showcase ]; then want "gloom showcase: expected sound: $GLOOM_SOUND" "^sound: $GLOOM_SOUND\$"; fi
}

# the drag-drop shim on the runner, as played: its frames, its sound bank, the --dev hot-reload self-test in a scratch copy,
# and the respawn self-test (no checkpoint dies past the first floor)
gloom_shim() {
	vm_only gloom || return 0
	cd "$ROOT/examples/gloom"
	run_logged "$BIN/jaiscript" gloom.jai -- --smoke --ticks 300 --look showcase --truecolor
	want "gloom shim: expected frames $GLOOM_SHIM_FRAMES and STATE_HASH $GLOOM_STATE" "frames $GLOOM_SHIM_FRAMES \\| STATE_HASH: $GLOOM_STATE\$"
	want "gloom shim: expected sound: $GLOOM_SOUND" "^sound: $GLOOM_SOUND\$"
	if hash_on interp; then
		run_logged "$BIN/jaiscript" --backend=interp gloom.jai -- --smoke --ticks 300 --look showcase --truecolor
		want "gloom shim interp: expected frames $GLOOM_SHIM_FRAMES and STATE_HASH $GLOOM_STATE" "frames $GLOOM_SHIM_FRAMES \\| STATE_HASH: $GLOOM_STATE\$"
	fi
	local scratch
	scratch="$(mktemp -d)"
	cp -r "$ROOT/examples/gloom/gloom.jai" "$ROOT/examples/gloom/scripts" "$scratch/"
	(cd "$scratch" && run_logged "$BIN/jaiscript" gloom.jai -- --reload-test)
	rm -rf "$scratch"
	want "gloom shim: expected the hot-reload self-test to pass" "^RELOAD TEST: PASS"
	run_logged "$BIN/jaiscript" gloom.jai -- --respawn-test
	want "gloom shim: expected a death on the last floor to keep the arsenal brought to it" "^RESPAWN TEST: PASS"
}

gate_gloom() {
	gloom_hashes 300 0 "$GLOOM_FRAME" "$GLOOM_STATE"
	gloom_hashes 300 0 "$GLOOM_SHOWCASE_FRAME" "$GLOOM_STATE" showcase
	gloom_hashes 300 0 "$GLOOM_SHOWCASE_SEXT" "$GLOOM_STATE" showcase --pix sext
	gloom_hashes 300 0 "$GLOOM_SHOWCASE_HALF" "$GLOOM_STATE" showcase --pix half
	gloom_hashes 300 0 "$GLOOM_SHOWCASE_ASCII" "$GLOOM_STATE" showcase --ascii
	gloom_shim
}
gate_gloom_workers() {
	gloom_hashes 300 8 "$GLOOM_FRAME" "$GLOOM_STATE"
	gloom_hashes 300 8 "$GLOOM_SHOWCASE_FRAME" "$GLOOM_STATE" showcase
	gloom_hashes 300 8 "$GLOOM_SHOWCASE_SEXT" "$GLOOM_STATE" showcase --pix sext
}
gate_gloom_long() { gloom_hashes 600 0 "$GLOOM_LONG_FRAME" "$GLOOM_LONG_STATE"; }

# JaiDOOM's timedemo in half blocks and (its first 700 tics) in sextants, the game's own headless selftest (which loads
# jaidoom.jai, the entry point) and its presentation flowtest, where the checkout carries the example (it is optional)
gate_timedemo() {
	local dir="$ROOT/examples/jaidoom/scripts"
	[ -f "$dir/p10_timedemo.jai" ] || { echo "timedemo: examples/jaidoom is not in this checkout, skipped"; return 0; }
	cd "$dir"
	for backend in vm interp; do
		hash_on "$backend" || continue
		rm -rf ./.cache
		run_logged "$BIN/jaiscript" --no-pause --backend="$backend" p10_timedemo.jai -- 120x78
		want "timedemo $backend: expected STATE_HASH $TIMEDEMO_STATE" "STATE_HASH: $TIMEDEMO_STATE\\b"
		want "timedemo $backend: expected FRAME_HASH $TIMEDEMO_FRAME" "FRAME_HASH: $TIMEDEMO_FRAME\\b"
		rm -rf ./.cache
		run_logged "$BIN/jaiscript" --no-pause --backend="$backend" p10_timedemo.jai -- 120x78 sext tics 700
		want "timedemo sext $backend: expected STATE_HASH $TIMEDEMO_SEXT_STATE" "STATE_HASH: $TIMEDEMO_SEXT_STATE\\b"
		want "timedemo sext $backend: expected FRAME_HASH $TIMEDEMO_SEXT_FRAME" "FRAME_HASH: $TIMEDEMO_SEXT_FRAME\\b"
		rm -rf ./.cache
		run_logged "$BIN/jaiscript" --no-pause --backend="$backend" jaidoom.jai -- selftest
		want "jaidoom selftest $backend: expected ALL GREEN" "SELFTEST: ALL GREEN"
		rm -rf ./.cache
		run_logged "$BIN/jaiscript" --no-pause --backend="$backend" jaidoom.jai -- flowtest
		want "jaidoom flowtest $backend: expected ALL GREEN" "FLOWTEST: ALL GREEN"
	done
	rm -rf ./.cache
}

# source/jaiscript.cpp (the one-file build) includes every implementation file the library's CMake list names
gate_amalgamation() {
	local py
	py="$(jai_python)"
	run "$py" - "$ROOT" <<'PYEOF'
import re, sys, pathlib
root = pathlib.Path(sys.argv[1])
listed = set(re.findall(r"(?:implementation|interpreter)/[A-Za-z0-9_/]+\.cpp", (root / "source/CMakeLists.txt").read_text(encoding="utf-8", errors="replace")))
included = set(re.findall(r'#include\s+"((?:implementation|interpreter)/[A-Za-z0-9_/]+\.cpp)"', (root / "source/jaiscript.cpp").read_text(encoding="utf-8", errors="replace")))
separate = {"implementation/debug/connector.cpp", "implementation/debug/controller.cpp", "implementation/parallel_transform.cpp"}
missing = sorted(listed - included - separate)
if missing:
    print("::error::source/jaiscript.cpp must include every implementation file on the CMake list; missing: " + " ".join(missing))
    sys.exit(1)
print("amalgamation: every listed implementation file is included")
PYEOF
	local work
	work="$(mktemp -d)"
	cd "$work"
	run_logged "$BIN/embed_quickstart_one_file"   # the quickstart's host over source/jaiscript.cpp
	want "embed_quickstart_one_file: expected every check to hold" "^all checks passed\$"
	cd "$ROOT"
	rm -rf "$work"
}

gate_old_reel() {
	if vm_only old-reel; then
		run "$BIN/jai_old_reel" --smoke --expect "$OLD_REEL_STREAM"
	fi
	# the runner's presenter at a width the reel draws rows in parallel, through EIGHT's text cards: each backend's parallel
	# rows must reproduce the VM's serial frames, in both pixel modes
	cd "$ROOT/examples/old_reel"
	local pix serial
	for pix in sext half; do
		run_logged "$BIN/jaiscript" --backend=vm old_reel.jai -- frames 90 w 120 h 40 scene 0 pix "$pix" workers 0
		want "old-reel $pix serial: the text cards were not drawn" "rows serial \| pixels $pix \| text in [1-9][0-9]* frames"
		serial="$(grep -Eo 'stream hash [0-9]+' "$LOG")"
		for backend in vm interp; do
			hash_on "$backend" || continue
			run_logged "$BIN/jaiscript" --backend="$backend" old_reel.jai -- frames 90 w 120 h 40 scene 0 pix "$pix" workers 1
			want "old-reel $pix $backend: parallel rows did not reproduce the serial frames ($serial)" "$serial \|"
			want "old-reel $pix $backend: the rows did not run in parallel through the text cards" "rows parallel \| pixels $pix \| text in [1-9][0-9]* frames"
		done
	done
	# EIGHT's FOUR slide reloads scenes/live/spin_tweaked.jai while it runs, with parallel rows on
	for backend in vm interp; do
		hash_on "$backend" || continue
		run_logged "$BIN/jaiscript" --backend="$backend" old_reel.jai -- frames 40 w 120 h 40 scene 0 at 23.4 pix sext workers 1
		want "old-reel $backend: EIGHT did not reload its live module" "live reloads 1\$"
	done
	# the soundtrack's cues and the video frames
	vm_only old-reel || return 0
	local out="${TMPDIR:-/tmp}/old_reel_gate_$$"
	run_logged "$BIN/jaiscript" old_reel.jai -- midi "$out/cues"
	want "old-reel midi: expected one cue a scene" "^13 cues -> "
	run_logged "$BIN/jaiscript" old_reel.jai -- video "$out/video" every 10 frames 60
	want "old-reel video: expected six frames" "^video: 6 frames"
	rm -rf "$out"
}

gate_crawler() {
	if vm_only crawler; then
		run_logged "$BIN/jai_crawler" --smoke --seed 6 --turns 1500
		want "crawler vm: expected STATE_HASH $CRAWLER_STATE" "STATE_HASH: $CRAWLER_STATE\$"
		# hot reload keeps the run: the pilot re-runs every script each 100 turns (its first try, of a missing file, is
		# refused) and must play the same game, every animation frame built through the reloads and the death page drawn,
		# laid out for a 135x37 console as a player would see them
		run_logged "$BIN/jai_crawler" --smoke --seed 6 --turns 1500 --reload-every 100 --anim --screen 135x37
		want "crawler vm --reload-every: the reloads did not run" "hot reloads: [1-9][0-9]* kept the run, 1 refused"
		want "crawler vm --reload-every: a reload changed the run (expected STATE_HASH $CRAWLER_STATE)" "STATE_HASH: $CRAWLER_STATE\$"
		# tourist mode down to Vexadrach: floor 10, the boss's coroutine and the victory page, drawn
		run_logged "$BIN/jai_crawler" --god --smoke --seed 5 --turns 3000 --anim --screen 135x37
		want "crawler vm --god: expected Vexadrach slain and STATE_HASH $CRAWLER_GOD_STATE" "victory: true"
		want "crawler vm --god: expected STATE_HASH $CRAWLER_GOD_STATE" "STATE_HASH: $CRAWLER_GOD_STATE\$"
	fi
	# the runner shim draws every frame, the animations' in-between frames too: the cockpit at 135x37 through the floor 1
	# welcome, fights, spells, a level, the stairs and the reload sweep; the forward view alone at 80x24 in the 256-colour
	# cube with ASCII glyphs; and the cockpit at 200x60, whose rows build in parallel. Each backend draws the same streams.
	local work
	work="$(mktemp -d)"
	cd "$ROOT/examples/crawler"
	for backend in vm interp; do
		hash_on "$backend" || continue
		run_logged "$BIN/jaiscript" --backend="$backend" scripts/crawler.jai -- screen 135x37 colors 24 smoke seed 6 turns 200 anim reload-every 60 dump "$work/cockpit"
		want "crawler $backend cockpit frames: expected FRAME_HASH $CRAWLER_FRAMES" "FRAME_HASH: $CRAWLER_FRAMES "
		run_logged "$BIN/jaiscript" --backend="$backend" scripts/crawler.jai -- screen 80x24 colors 256 ascii smoke seed 6 turns 80 anim dump "$work/small"
		want "crawler $backend small frames: expected FRAME_HASH $CRAWLER_SMALL_FRAMES" "FRAME_HASH: $CRAWLER_SMALL_FRAMES "
		run_logged "$BIN/jaiscript" --backend="$backend" scripts/crawler.jai -- screen 200x60 colors 24 smoke seed 6 turns 60 anim dump "$work/wide"
		want "crawler $backend wide frames: the rows did not build in parallel" "rows parallel\$"
		want "crawler $backend wide frames: expected FRAME_HASH $CRAWLER_WIDE_FRAMES" "FRAME_HASH: $CRAWLER_WIDE_FRAMES "
	done
	rm -rf "$work"
}

lsp_test() {
	local exe="$BIN/jaiscript_lsp" py
	[ -f "$exe.exe" ] && exe="$exe.exe"
	py="$(jai_python)"
	run "$py" "$ROOT/tools/lsp/tests/lsp_test.py" --exe "$exe" "$@"
}

gate_lsp() {
	lsp_test --only fixtures
	lsp_test --only gatorquest
	lsp_test --only robustness
}

gate_lsp_latency() { lsp_test --only latency; }

# The tour and the title pages hash the terminal text of every capture they write: the renderer's gate. The tour's last
# stops hot-reload its own copy of the live tweak file, so the reload card and the seasons are covered too.
gate_gatorquest() {
	local shots
	cd "$ROOT/examples/gatorquest"
	shots="$(mktemp -d)"
	for backend in vm interp; do
		hash_on "$backend" || continue
		run_logged "$BIN/jaiscript" --backend="$backend" scripts/gatorquest.jai -- smoke ticks 2000 bots 2
		want "Gator Quest $backend: expected STATE_HASH $GATORQUEST_STATE" "STATE_HASH: $GATORQUEST_STATE\$"
		run_logged "$BIN/jaiscript" --backend="$backend" scripts/gatorquest.jai -- tour screen 150x44 out "$shots/tour_$backend"
		want "Gator Quest tour $backend: expected STATE_HASH $GATORQUEST_TOUR_STATE FRAME_HASH $GATORQUEST_TOUR_FRAMES" \
			"tour: done \(STATE_HASH $GATORQUEST_TOUR_STATE FRAME_HASH $GATORQUEST_TOUR_FRAMES\)\$"
		run_logged "$BIN/jaiscript" --backend="$backend" scripts/gatorquest.jai -- shot title out "$shots/title_$backend"
		want "Gator Quest title $backend: expected FRAME_HASH $GATORQUEST_TITLE_FRAMES" "\(FRAME_HASH $GATORQUEST_TITLE_FRAMES\)\$"
	done
	rm -rf "$shots"
}

android_ndk() {
	local candidate sdk
	for candidate in "${ANDROID_NDK_ROOT:-}" "${ANDROID_NDK_HOME:-}" "${ANDROID_NDK:-}"; do
		[ -n "$candidate" ] && [ -f "$candidate/build/cmake/android.toolchain.cmake" ] && { echo "$candidate"; return 0; }
	done
	for sdk in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "${LOCALAPPDATA:-}/Android/Sdk" "$HOME/Library/Android/sdk" "$HOME/Android/Sdk"; do
		[ -n "$sdk" ] || continue
		command -v cygpath > /dev/null 2>&1 && sdk="$(cygpath -u "$sdk")"
		[ -d "$sdk/ndk" ] || continue
		candidate="$(ls -d "$sdk"/ndk/*/ 2> /dev/null | sort -V | tail -n 1)"
		candidate="${candidate%/}"
		[ -n "$candidate" ] && [ -f "$candidate/build/cmake/android.toolchain.cmake" ] && { echo "$candidate"; return 0; }
	done
	return 1
}

gate_android() {
	local ndk build abi exe extra=()
	ndk="$(android_ndk)" || { echo "android: no Android NDK found (set ANDROID_NDK_ROOT), skipped"; return 0; }
	if ! command -v ninja > /dev/null 2>&1; then
		for exe in "$ndk"/../../cmake/*/bin/ninja "$ndk"/../../cmake/*/bin/ninja.exe; do
			[ -f "$exe" ] && extra+=("-DCMAKE_MAKE_PROGRAM=$exe") && break
		done
	fi
	command -v cygpath > /dev/null 2>&1 && ndk="$(cygpath -m "$ndk")"
	# CMake hands clang++ a short 8.3 name for a path with spaces, which no longer selects its C++ driver (libc++ goes unlinked)
	case "$ndk" in *" "*) extra+=("-DCMAKE_CXX_FLAGS=--driver-mode=g++") ;; esac
	build="${ANDROID_BUILD_DIR:-build-android}"
	case "$build" in /* | [A-Za-z]:*) ;; *) build="$ROOT/$build" ;; esac
	echo "android: NDK $ndk"
	for abi in ${ANDROID_ABIS:-arm64-v8a armeabi-v7a}; do
		run cmake -Wno-deprecated -S "$ROOT" -B "$build/$abi" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake" \
			"-DANDROID_ABI=$abi" -DANDROID_PLATFORM=android-21 -DJAISCRIPT_BUILD_EXAMPLES=OFF -DJAISCRIPT_BUILD_RUNNER=OFF \
			-DJAISCRIPT_BUILD_LSP=OFF -DJAISCRIPT_INSTALL=OFF "${extra[@]+"${extra[@]}"}" > /dev/null
		run cmake --build "$build/$abi" --target jaiscript jaiscript_tests
		echo "android $abi: the library and the suites build"
	done
}

emscripten_root() {
	if [ -n "${EMSDK:-}" ] && [ -f "$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake" ]; then
		echo "$EMSDK/upstream/emscripten"
		return 0
	fi
	local emxx
	emxx="$(command -v em++ 2> /dev/null)" || return 1
	emxx="$(cd "$(dirname "$emxx")" && pwd)"
	[ -f "$emxx/cmake/Modules/Platform/Emscripten.cmake" ] && echo "$emxx"
}

# wasm_setup: EMSCRIPTEN names the SDK's emscripten folder and PATH reaches its node; fails with WASM_MISSING saying what is not there
wasm_setup() {
	local node_bin
	EMSCRIPTEN="$(emscripten_root)" || { WASM_MISSING="no Emscripten SDK found (set EMSDK)"; return 1; }
	if [ -n "${EMSDK:-}" ]; then
		export EM_CONFIG="$EMSDK/.emscripten"
		for node_bin in "$EMSDK"/node/*/bin; do [ -d "$node_bin" ] && PATH="$node_bin:$PATH"; done
		PATH="$EMSCRIPTEN:$PATH"
	fi
	command -v node > /dev/null 2>&1 || { WASM_MISSING="no node found"; return 1; }
}

gate_wasm() {
	local emscripten build engine runner work
	wasm_setup || { echo "wasm: $WASM_MISSING, skipped"; return 0; }
	emscripten="$EMSCRIPTEN"
	build="${WASM_BUILD_DIR:-build-wasm}"
	case "$build" in /* | [A-Za-z]:*) ;; *) build="$ROOT/$build" ;; esac
	echo "wasm: Emscripten $emscripten"
	run cmake -Wno-deprecated -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
		"-DCMAKE_TOOLCHAIN_FILE=$emscripten/cmake/Modules/Platform/Emscripten.cmake" -DJAISCRIPT_BUILD_TESTS=OFF \
		-DJAISCRIPT_BUILD_EXAMPLES=OFF -DJAISCRIPT_BUILD_RUNNER=OFF -DJAISCRIPT_BUILD_SPIDER=OFF -DJAISCRIPT_BUILD_LSP=OFF \
		-DJAISCRIPT_INTERPRETER=OFF -DJAISCRIPT_INSTALL=OFF -DJAISCRIPT_WASM_THREADS=ON > /dev/null
	run cmake --build "$build" --target jaiscript_web_worker
	engine="$build/bin/jaiscript_web_worker.js"
	runner="$ROOT/tools/jaiscript_web/run_node.mjs"
	cd "$ROOT/examples/gloom"
	run_logged node "$runner" "$engine" gloom.jai --smoke --ticks 300 --look showcase --truecolor
	want "wasm gloom: expected frames $GLOOM_SHIM_FRAMES and STATE_HASH $GLOOM_STATE" "frames $GLOOM_SHIM_FRAMES \| STATE_HASH: $GLOOM_STATE\$"
	want "wasm gloom: expected sound: $GLOOM_SOUND" "^sound: $GLOOM_SOUND\$"
	run_logged node "$runner" "$engine" gloom.jai --smoke --ticks 300 --look showcase --truecolor --workers 4
	want "wasm gloom --workers 4: expected frames $GLOOM_SHIM_FRAMES and STATE_HASH $GLOOM_STATE" "frames $GLOOM_SHIM_FRAMES \| STATE_HASH: $GLOOM_STATE\$"
	cd "$ROOT/examples/crawler"
	run_logged node "$runner" "$engine" scripts/crawler.jai smoke seed 6 turns 1500
	want "wasm crawler: expected STATE_HASH $CRAWLER_STATE" "STATE_HASH: $CRAWLER_STATE\$"
	# JULIA's rows run through parallel_transform, whose borrows tag container pointers
	cd "$ROOT/examples/old_reel"
	run_logged node "$runner" "$engine" old_reel.jai scene 2 frames 20 pix sext
	want "wasm old reel: expected JULIA's stream hash $OLD_REEL_JULIA_STREAM" "stream hash $OLD_REEL_JULIA_STREAM \|"
	cd "$ROOT/tools/jaiscript_web"
	run_logged node "$runner" --budget 1 "$engine" catches.jai
	want "wasm catches: expected the library's own catches, an entropy-seeded random and sleeps that outlast the budget" "^-1 42 caught true\$"
	cd "$ROOT/tools/ci"
	run_logged node "$runner" "$engine" math_determinism.jai
	want "wasm math: expected the math functions' committed hash (tools/ci/math_determinism.jai)" "^portable math: PASS\$"
}

# The library's sources compile with GCC (it refuses code MSVC and Clang take; the clang gate builds them with Clang), the
# public headers (include/jaiscript less detail/, vm/, testing/ and net/openssl_tls.hpp, which needs OpenSSL's) each
# compile alone, the pages whose samples build a whole program compile with the includes they show
# (docs/site_tools/check_sample_includes.py), and tools/ci/host_warnings.cpp, a host file over the headers the embedding pages name, builds under
# -Wall -Wextra -Werror, and each case of tools/ci/must_not_compile.cpp fails to compile with its message: with HEADER_CXX, else with each of g++ and clang++ found (on Windows, Visual Studio's clang++ when
# none is on PATH). JAI_BUILD_JOBS sets the parallel compiles (default 4).
header_compilers() {
	local c vswhere install
	if [ -n "${HEADER_CXX:-}" ]; then echo "$HEADER_CXX"; return; fi
	for c in g++ clang++; do command -v "$c" > /dev/null 2>&1 && echo "$c"; done
	command -v clang++ > /dev/null 2>&1 && return
	vswhere="$(printenv 'ProgramFiles(x86)' 2>/dev/null)/Microsoft Visual Studio/Installer/vswhere.exe"
	[ -f "$vswhere" ] || return 0
	install="$("$vswhere" -latest -products '*' -property installationPath 2>/dev/null | tr -d '\r' | head -n 1)"
	[ -n "$install" ] && [ -f "$install/VC/Tools/Llvm/x64/bin/clang++.exe" ] && echo "$install/VC/Tools/Llvm/x64/bin/clang++.exe"
	return 0
}

# tools/ci/must_not_compile.cpp builds with no case, and with each case it names fails with that case's text
must_not_compile() {
	local cxx="$1" work="$2" source="$ROOT/tools/ci/must_not_compile.cpp" failed=0 number text cases=()
	mapfile -t cases < <(sed -n 's|^// must_not_compile \([0-9][0-9]*\): \(.*\)$|\1:\2|p' "$source" | tr -d '\r')
	[ "${#cases[@]}" -gt 0 ] || { echo "::error::tools/ci/must_not_compile.cpp names no case"; return 1; }
	printf '%s\n' 0 "${cases[@]%%:*}" | xargs -P "${JAI_BUILD_JOBS:-4}" -I{} "$BASH" -c \
		'"$1" -std=c++20 -I"$2" -fsyntax-only -DJAI_MUST_NOT_COMPILE="$3" "$4" > "$5/must_not_compile_$3.log" 2>&1; echo $? > "$5/must_not_compile_$3.rc"' \
		_ "$cxx" "$ROOT/include" {} "$source" "$work"
	if [ "$(cat "$work/must_not_compile_0.rc")" != 0 ]; then
		failed=1
		echo "::error::tools/ci/must_not_compile.cpp does not compile with no case ($cxx)"
		grep -m 3 -E "error" "$work/must_not_compile_0.log" | cut -c1-240
	fi
	for text in "${cases[@]}"; do
		number="${text%%:*}"; text="${text#*:}"
		if [ "$(cat "$work/must_not_compile_$number.rc")" = 0 ]; then
			failed=1
			echo "::error::must_not_compile case $number compiles with $cxx (expected: $text)"
		elif ! grep -qF "$text" "$work/must_not_compile_$number.log"; then
			failed=1
			echo "::error::must_not_compile case $number fails with $cxx without its text: $text"
			grep -m 3 -E "error" "$work/must_not_compile_$number.log" | cut -c1-240
		fi
	done
	return "$failed"
}

# clang_compiler: clang++ from CLANG_CXX, else PATH, else Visual Studio's; nothing when none is found
clang_compiler() {
	local vswhere install
	if [ -n "${CLANG_CXX:-}" ]; then echo "$CLANG_CXX"; return; fi
	command -v clang++ 2> /dev/null && return
	vswhere="$(printenv 'ProgramFiles(x86)' 2>/dev/null)/Microsoft Visual Studio/Installer/vswhere.exe"
	[ -f "$vswhere" ] || return 0
	install="$("$vswhere" -latest -products '*' -property installationPath 2>/dev/null | tr -d '' | head -n 1)"
	[ -n "$install" ] && [ -f "$install/VC/Tools/Llvm/x64/bin/clang++.exe" ] && echo "$install/VC/Tools/Llvm/x64/bin/clang++.exe"
	return 0
}

gate_clang() {
	local cxx build log
	cxx="$(clang_compiler)"
	[ -n "$cxx" ] || { echo "clang: no clang++ found (set CLANG_CXX), skipped"; return 0; }
	# CMake hands a compiler path with spaces over as an 8.3 name, which no longer selects clang++'s C++ driver: name it from PATH
	PATH="$(dirname "$cxx"):$PATH"
	build="${CLANG_BUILD_DIR:-build-clang}"
	case "$build" in /* | [A-Za-z]:*) ;; *) build="$ROOT/$build" ;; esac
	log="$(mktemp)"
	# on Windows the Visual Studio environment gives clang++ the MSVC headers and libraries
	. "$ROOT/tools/ci/ci_lib.sh"
	echo "clang: $("$cxx" --version | head -n 1 | tr -d '')"
	if ! jai_cmake "$log" -Wno-deprecated -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE="${CLANG_BUILD_TYPE:-Release}" -DCMAKE_C_COMPILER=clang 		-DCMAKE_CXX_COMPILER=clang++ -DJAISCRIPT_INSTALL=OFF || 		! jai_cmake "$log" --build "$build" --target jaiscript_tests jai_home_intrusive jai_home_external; then
		grep -aE "error:|ninja: error|CMake Error" "$log" | head -12 | cut -c1-240
		rm -f "$log"
		echo "::error::clang: the suites do not build with $cxx"
		exit 1
	fi
	rm -f "$log"
	BIN="$build/bin"
	suite_run vm
	suite_run interpreter
	echo "clang: the suites build with Clang and pass on the VM and the interpreter"
}

gate_headers() {
	local work compilers=() headers=() cxx failed=0 bad
	mapfile -t compilers < <(header_compilers)
	[ "${#compilers[@]}" -gt 0 ] || { echo "::error::headers: no g++ or clang++ found (set HEADER_CXX)"; exit 1; }
	mapfile -t headers < <(cd "$ROOT/include" && find jaiscript -name '*.hpp' ! -path 'jaiscript/detail/*' ! -path 'jaiscript/vm/*' \
		! -path 'jaiscript/testing/*' ! -name openssl_tls.hpp | sort)
	work="$(mktemp -d)"
	for cxx in "${compilers[@]}"; do
		if [[ "$(basename "$cxx")" == g++* ]]; then
			echo "headers: $cxx, the library's sources"
			bad="$(cd "$ROOT" && find source/implementation source/interpreter -name '*.cpp' | sort | xargs -P "${JAI_BUILD_JOBS:-4}" -I{} "$BASH" -c \
				'"$1" -std=c++20 -Iinclude -Isource -fsyntax-only "$2" > "$3/$(printf %s "$2" | tr / _).log" 2>&1 || echo "$2"' _ "$cxx" {} "$work")"
			for h in $bad; do
				failed=1
				echo "::error::$h does not compile with $cxx"
				grep -m 3 -E "error" "$work/$(printf %s "$h" | tr / _).log" | cut -c1-240
			done
		fi
		echo "headers: $cxx, ${#headers[@]} headers alone"
		bad="$(printf '%s\n' "${headers[@]}" | xargs -P "${JAI_BUILD_JOBS:-4}" -I{} "$BASH" -c \
			'printf "#include <%s>\n" "$2" | "$1" -std=c++20 -I"$3" -fsyntax-only -x c++ - > "$4/$(printf %s "$2" | tr / _).log" 2>&1 || echo "$2"' \
			_ "$cxx" {} "$ROOT/include" "$work")"
		if [ -n "$bad" ]; then
			failed=1
			for h in $bad; do
				echo "::error::$h does not compile alone with $cxx"
				grep -m 3 -E "error" "$work/$(printf %s "$h" | tr / _).log" | cut -c1-240
			done
		fi
		echo "headers: $cxx, the complete pages' C++ samples with the includes they show"
		if ! "$(jai_python)" "$ROOT/docs/site_tools/check_sample_includes.py" --cxx "$cxx" > "$work/samples.log" 2>&1; then
			failed=1
			echo "::error::a page's C++ samples need an include the page does not show ($cxx)"
			grep -A 6 "^FAIL" "$work/samples.log" | head -14 | cut -c1-240
		fi
		echo "headers: $cxx, the programs the headers reject"
		must_not_compile "$cxx" "$work" || failed=1
		echo "headers: $cxx, the host file under -Wall -Wextra -Werror"
		if ! "$cxx" -std=c++20 -I"$ROOT/include" -Wall -Wextra -Werror -O2 -c "$ROOT/tools/ci/host_warnings.cpp" -o "$work/host_warnings.o" > "$work/host.log" 2>&1; then
			failed=1
			echo "::error::tools/ci/host_warnings.cpp warns or fails with $cxx"
			grep -m 12 -E "warning|error" "$work/host.log" | cut -c1-240
		fi
	done
	rm -rf "$work"
	[ "$failed" = 0 ] || exit 1
	echo "headers: the library compiles with each g++, every public header compiles alone, the samples need no include their page hides, the host file builds warning-free and the rejected programs fail with their messages"
}

gate_embed_quickstart() {
	local work
	vm_only embed_quickstart || return 0
	work="$(mktemp -d)"
	cd "$work"
	run_logged "$BIN/embed_quickstart"
	want "embed_quickstart: expected every check to hold" "^all checks passed\$"
	cd "$ROOT"
	rm -rf "$work"
}

# jai_spider on a free port over a copy of its test app and of the guestbook example, and the runner's spider:: client
# against it, both backends
gate_spider() {
	local exe="$BIN/jai_spider" runner="$BIN/jaiscript" py
	[ -f "$exe.exe" ] && exe="$exe.exe"
	[ -f "$runner.exe" ] && runner="$runner.exe"
	py="$(jai_python)"
	run_logged "$py" "$ROOT/tools/jai_spider/tests/spider_test.py" --exe "$exe" --runner "$runner"
	want "spider: expected every check to hold" "^jai_spider: every check holds\$"
}

# The runner's built-in smoke tests (flags, file and -e modes, a scripted REPL session, the host file API)
gate_selftest() {
	cd "$ROOT"
	run "$BIN/jaiscript" --selftest
}

# The documentation site: links, structure, leakage and every sample on both backends (docs/site_tools/verify_site.py; it
# runs the host samples through jaiscript_tests beside the runner)
gate_site() {
	cd "$ROOT"
	run "$(jai_python)" docs/site_tools/verify_site.py --runner "$BIN/jaiscript"
}

# A .jaibite's checked-clean stamp is trusted under the checker revision that gave it; the revision is generated from the
# library's code, and a stale one is fixed by the command the failure names
gate_checker_revision() {
	local py
	py="$(jai_python)"
	run "$py" "$ROOT/tools/ci/checker_revision.py" --selftest
	run "$py" "$ROOT/tools/ci/checker_revision.py" --check
}

# switch_tree <gate> <tree> <option> <target>...: a Release tree of its own with a testing build's option on; its path in SWITCH_TREE
switch_tree() {
	local gate="$1" build="$2" option="$3" log pid
	shift 3
	case "$build" in /* | [A-Za-z]:*) ;; *) build="$ROOT/$build" ;; esac
	log="$(mktemp)"
	. "$ROOT/tools/ci/ci_lib.sh"
	{ jai_cmake "$log" -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-D$option=ON" -DJAISCRIPT_LTCG=OFF \
		-DJAISCRIPT_BUILD_EXAMPLES=OFF -DJAISCRIPT_BUILD_LSP=OFF -DJAISCRIPT_BUILD_SPIDER=OFF -DJAISCRIPT_INSTALL=OFF &&
		jai_cmake "$log" --build "$build" --target "$@" -j "${JAI_BUILD_JOBS:-4}"; } &
	pid=$!
	# the build writes its log, not this gate's output: a line a minute keeps the watchdog from reading the build as a hang
	while kill -0 "$pid" 2> /dev/null; do sleep 60; echo "$gate: building ($(tr -d '\r' < "$log" | grep -a '^\[' | tail -n 1 | cut -c1-40))"; done
	if ! wait "$pid"; then
		grep -aE "error C[0-9]+|error:|ninja: error|CMake Error" "$log" | head -12 | cut -c1-240
		rm -f "$log"
		echo "::error::$gate: the suites do not build with $option"
		exit 1
	fi
	rm -f "$log"
	SWITCH_TREE="$build"
}

gate_moves() {
	local build out backend
	switch_tree moves "${MOVES_BUILD_DIR:-build-moves}" JAISCRIPT_STACK_MOVES jaiscript_tests jaiscript_fuzz
	build="$SWITCH_TREE"
	out="$(mktemp)"
	for backend in vm vm-reference; do run "$build/bin/jaiscript_tests" --progress --backend="$backend" 2>&1 | tee -a "$out"; done
	run "$build/bin/jaiscript_fuzz" --regvm --isolate --iterations "${FUZZ_ITERATIONS:-300}" 2>&1 | tee -a "$out"
	if grep -aq "value stack was written after it moved" "$out"; then
		grep -a "value stack was written after it moved" "$out" | sort | uniq -c | head -20 | cut -c1-240
		rm -f "$out"
		echo "::error::moves: a pointer into the value stack was written through after the stack moved"
		exit 1
	fi
	rm -f "$out"
}

gate_coverage() {
	local build backend suite
	switch_tree coverage "${COVERAGE_BUILD_DIR:-build-coverage}" JAISCRIPT_VM_COVERAGE jaiscript_tests
	build="$SWITCH_TREE"
	for backend in interpreter vm vm-reference; do
		for suite in "Path Census" "Normal Form"; do run "$build/bin/jaiscript_tests" --progress --backend="$backend" "$suite"; done
	done
}

gate_asan() {
	local build msvc=0 dll
	build="${ASAN_BUILD_DIR:-build-asan}"
	case "$build" in /* | [A-Za-z]:*) ;; *) build="$ROOT/$build" ;; esac
	if [ -z "${CXX:-}" ] && command -v cl > /dev/null 2>&1; then
		msvc=1
		# CMake's MSVC Debug flags carry /RTC1, which /fsanitize=address refuses
		run cmake -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=cl -DCMAKE_C_COMPILER=cl \
			"-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc /fsanitize=address" "-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /fsanitize=address" \
			"-DCMAKE_CXX_FLAGS_DEBUG=/Zi /Ob0 /Od" "-DCMAKE_C_FLAGS_DEBUG=/Zi /Ob0 /Od" \
			-DJAISCRIPT_BUILD_EXAMPLES=OFF -DJAISCRIPT_BUILD_RUNNER=OFF -DJAISCRIPT_BUILD_LSP=OFF -DJAISCRIPT_BUILD_SPIDER=OFF -DJAISCRIPT_INSTALL=OFF
	else
		run cmake -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
			"-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
			"-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
			"-DCMAKE_CXX_FLAGS_DEBUG=-g -O1" "-DCMAKE_C_FLAGS_DEBUG=-g -O1" "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined" \
			-DJAISCRIPT_BUILD_EXAMPLES=OFF -DJAISCRIPT_BUILD_RUNNER=OFF -DJAISCRIPT_BUILD_LSP=OFF -DJAISCRIPT_BUILD_SPIDER=OFF -DJAISCRIPT_INSTALL=OFF
		# scripts can build strong cycles on purpose (a coroutine handle in its own receiver's field), so leaks are not errors here
		export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"
		export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"
	fi
	run cmake --build "$build" --target jaiscript_tests jaiscript_fuzz
	if [ "$msvc" = 1 ]; then
		dll="$(dirname "$(command -v cl)")/clang_rt.asan_dynamic-x86_64.dll"
		[ -f "$dll" ] || { echo "::error::asan: no $dll beside cl"; exit 1; }
		run cp -f "$dll" "$build/bin/"
	fi
	BIN="$build/bin"
	# ASan clears the stack an exception unwinds only on a stack of at most 64 MiB (__asan_handle_no_return); past that the
	# unwound frames stay poisoned and a later test reads them as a stack-use-after-scope
	ulimit -s 61440 2>/dev/null || true
	# a process under the checker keeps growing: short shards, a few at once, hold a 16 GB machine; one backend's finding hides no other's
	local JAI_TEST_SHARDS="${ASAN_TEST_SHARDS:-32}" JAI_TEST_AT_ONCE="${ASAN_TEST_AT_ONCE:-3}" red=0
	suite_run interpreter || red=1
	suite_run vm || red=1
	[ "$red" = 0 ] || exit 1
	FUZZ_ITERATIONS="${FUZZ_ITERATIONS:-100}"
	fuzz_run --timeout-ms 2000
	want "asan fuzz: expected no crash" "^crashes: +0\b"
}

# gates.sh --toolchain <gate>: what the gate finds on this machine beyond the CMake build, the part of a gate stamp's
# toolchain key only the gate knows (tools/ci/ci_lib.sh): the header compilers, the Emscripten SDK and its node
toolchain_of() {
	local cxx
	case "$1" in
		headers)
			while read -r cxx; do
				[ -n "$cxx" ] && printf 'cxx=%s:%s ' "$cxx" "$("$cxx" --version 2> /dev/null | head -n 1 | tr -d '\r')"
			done < <(header_compilers)
			;;
		clang)
			cxx="$(clang_compiler)"
			printf 'clang=%s' "${cxx:+$("$cxx" --version 2> /dev/null | head -n 1 | tr -d '')}"
			;;
		wasm)
			if ! wasm_setup; then printf 'emscripten=none'
			elif [ -f "$EMSCRIPTEN/emscripten-version.txt" ]; then printf 'emscripten=%s node=%s' "$(tr -d '\r\n"' < "$EMSCRIPTEN/emscripten-version.txt")" "$(node --version | tr -d '\r')"
			else printf 'emscripten=%s node=%s' "$(em++ --version 2> /dev/null | head -n 1 | tr -d '\r')" "$(node --version | tr -d '\r')"; fi
			;;
	esac
	echo
}
if [ "${1:-}" = --toolchain ]; then toolchain_of "${2:?usage: gates.sh --toolchain <gate>}"; exit 0; fi

ALL=(tests-interp tests-vm tests-vm-reference fuzz fuzz-vm-reference fuzz-order gloom old-reel crawler gatorquest embed-quickstart lsp lsp-latency spider selftest site checker-revision)
MILESTONE=(gloom-workers gloom-long timedemo amalgamation coverage moves)
CROSS=(android clang headers wasm)
SANITIZER=(asan)

[ "$#" -gt 0 ] || { echo "usage: $0 <gate>... (${ALL[*]} all; milestone: ${MILESTONE[*]}; cross: ${CROSS[*]}; sanitizer: ${SANITIZER[*]})" >&2; exit 2; }
[ "$1" = all ] && set -- "${ALL[@]}"

for gate in "$@"; do
	case "$gate" in
		tests-interp | tests-vm | tests-vm-reference | fuzz | fuzz-vm-reference | fuzz-order | gloom | old-reel | crawler | gatorquest | embed-quickstart | lsp | lsp-latency | spider | selftest | site | checker-revision) ;;
		gloom-workers | gloom-long | timedemo | amalgamation | coverage | moves | android | asan | clang | headers | wasm) ;;
		*) echo "unknown gate: $gate (${ALL[*]} all; milestone: ${MILESTONE[*]}; cross: ${CROSS[*]}; sanitizer: ${SANITIZER[*]})" >&2; exit 2 ;;
	esac
	echo "== gate: $gate"
	( "gate_${gate//-/_}" )
done
