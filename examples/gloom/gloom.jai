// GLOOM drag-drop shim for the standalone runner, no C++ host needed:
//
//     jaiscript.exe gloom.jai                        play (esc quits)
//     jaiscript.exe gloom.jai -- --smoke --ticks 300 headless parity self-test
//     jaiscript.exe gloom.jai -- --bench 300         autopilot + live render split
//     jaiscript.exe gloom.jai -- --dev               play, reloading tune.jai and the look as you edit them
//     jaiscript.exe gloom.jai -- --reload-test       headless hot-reload self-test (run it in a scratch copy)
//
// The runner provides the console (key_down, read_key, term_cols, term_rows,
// print) and the stdlib's time:: the clock. This file supplies the rest of the
// host contract of reference/README.md section 2 in script (the seeded_rng, host_log,
// itrunc, ifloor, utf8, esc and the host_* globals from args), imports
// scripts/main.jai and runs the frame loop gloom_host.cpp runs.

// ------------------------------------------------------- host API: globals --
string esc = "\x1b";
int host_seed = 666;
bool host_smoke = false;
int host_ticks = 2000;
int host_workers = -1;      // <= 0: the scripts run their serial loops
bool host_god = false;
string host_backend = "vm";  // label only; the real backend is the runner's --backend (before --)
int host_pix = 1;           // 0 half (1x2) | 1 quad (2x2) | 2 sext (2x3)
string host_look = "";      // showcase | reference; "" = reference under --smoke, else showcase
// 24-bit where the terminal says it takes it (COLORTERM, Windows Terminal), else xterm-256; --truecolor / --256color decide
bool host_truecolor = env_var("COLORTERM") == "truecolor" || env_var("COLORTERM") == "24bit" || env_var("WT_SESSION") != "";
bool host_ascii = false;    // --ascii for terminals without block glyphs
bool host_dev = false;      // --dev: the showcase look's scripts reload when they change
string host_sound_dir = ""; // where the showcase look writes its synthesized effects to play them; "" is silence

// --------------------------------------------------- host API: seeded_rng ---
// xorshift64* per gloom_host.hpp, the ONLY randomness (STATE_HASH folds
// state() every tick). s ^= s>>12; s ^= s<<25; s ^= s>>27; return s * M —
// all uint64. Script ints are checked int64: >> is arithmetic (mask after),
// << wraps (verified), and the M-multiply wraps via 16-bit limb products.
// Proven bit-exact against an independent wrap-arithmetic reference for
// seed 666 (state + first 6 raws) and by the smoke checkpoint table below.
class seeded_rng {
	int s = 0;

	seeded_rng(int seed) {
		s = seed != 0 ? seed : ((0x9E3779B9 << 32) | 0x7F4A7C15);
		for (int i = 0; i < 4; ++i) { step(); }
	}

	// one raw step: returns the uint64 bit pattern in an int64
	int step() {
		s = s ^ ((s >> 12) & 0x000FFFFFFFFFFFFF);
		s = s ^ (s << 25);
		s = s ^ ((s >> 27) & 0x0000001FFFFFFFFF);
		// s * 0x2545F4914F6CDD1D mod 2^64: limbs of the constant are
		// 0x2545 0xF491 0x4F6C 0xDD1D high->low
		int a0 = s & 0xFFFF;
		int a1 = (s >> 16) & 0xFFFF;
		int a2 = (s >> 32) & 0xFFFF;
		int a3 = (s >> 48) & 0xFFFF;
		int c0 = a0 * 0xDD1D;
		int c1 = a1 * 0xDD1D + a0 * 0x4F6C;
		int c2 = a2 * 0xDD1D + a1 * 0x4F6C + a0 * 0xF491;
		int c3 = a3 * 0xDD1D + a2 * 0x4F6C + a1 * 0xF491 + a0 * 0x2545;
		int r0 = c0 & 0xFFFF;
		c1 = c1 + (c0 >> 16);
		int r1 = c1 & 0xFFFF;
		c2 = c2 + (c1 >> 16);
		int r2 = c2 & 0xFFFF;
		c3 = c3 + (c2 >> 16);
		return r0 | (r1 << 16) | (r2 << 32) | ((c3 & 0xFFFF) << 48);
	}

	// unsigned mod: fold 2^63 back in when the bit pattern reads negative
	int next(int n) {
		if (n <= 0) { return 0; }
		int r = step();
		if (r >= 0) { return r % n; }
		int h = 0x4000000000000000 % n;
		int m = (h + h) % n;
		return ((r & 0x7FFFFFFFFFFFFFFF) % n + m) % n;
	}

	int roll(int lo, int hi) {
		if (hi <= lo) { return lo; }
		return lo + next(hi - lo + 1);
	}

	bool chance(int p) { return next(100) < p; }

	// (step() >> 11 logical) * 2^-53 — 53 bits, exact double
	float nextf() {
		return ((step() >> 11) & 0x001FFFFFFFFFFFFF) * (1.0 / 9007199254740992.0);
	}

	int state() { return s & 0x3FFFFFFFFFFFFFFF; }
}

// ------------------------------------------------------ host API: functions --
function host_log(string line) -> void { print(line); }
function itrunc(float v) -> int { return math::itrunc(v); }
function ifloor(float v) -> int { return math::ifloor(v); }

function utf8(int cp) -> string {
	if (cp < 0x80) { return "" + to_char(cp); }
	if (cp < 0x800) { return "" + to_char(0xC0 | (cp >> 6)) + to_char(0x80 | (cp & 0x3F)); }
	if (cp < 0x10000) { return "" + to_char(0xE0 | (cp >> 12)) + to_char(0x80 | ((cp >> 6) & 0x3F)) + to_char(0x80 | (cp & 0x3F)); }
	return "" + to_char(0xF0 | (cp >> 18)) + to_char(0x80 | ((cp >> 12) & 0x3F)) + to_char(0x80 | ((cp >> 6) & 0x3F)) + to_char(0x80 | (cp & 0x3F));
}

// ------------------------------------------------------------------ the game --
import "scripts/main.jai";

// ------------------------------------------------------------- the host pump --
bool SHIM_SMOKE = false;
int SHIM_BENCH = 0;
int SHIM_W = 0;
int SHIM_H = 0;
float SHIM_FPS = 30.0;
int SHIM_DUMP = -1;
bool SHIM_MUTE = false;
bool SHIM_RELOAD_TEST = false;
bool SHIM_RESPAWN_TEST = false;

// reference/README.md section 3.5 checkpoints and the 100- and 600-tick rows, keyed seed/god/ticks
var SMOKE_REF = {
	"666/0/100": 2414528911,
	"666/0/300": 3580805725,
	"666/0/600": 1503537018,
	"666/0/2000": 319812559,
	"666/0/3000": 4080154357,
	"666/0/16000": 3497451110,
	"7/0/3000": 1696980843,
	"99/0/3000": 1855347375,
	"4242/0/3000": 2848371116,
	"5/1/12000": 576425398
};

function shim_usage() -> void {
	print("gloom.jai - GLOOM on the standalone jaiscript runner (flags go after --)");
	print("  --seed N        run seed (default 666)");
	print("  --smoke         headless deterministic autoplay + checkpoint parity check");
	print("  --ticks N       smoke tick budget (default 2000); frames N / turns N = smoke too");
	print("  --bench N       N frames autopilot with live rendering, sim/draw split");
	print("  --fps N         frame pacing target (default 30)");
	print("  --w N / --h N   force console dimensions");
	print("  --god           god mode");
	print("  --pix MODE      half (1x2) | quad (2x2, default) | sext (2x3)");
	print("  --look L        showcase (default) | reference (the frames the ports draw; --smoke's default)");
	print("  --truecolor / --256color  24-bit or xterm-256 color (default: 24-bit where COLORTERM or Windows Terminal says so)");
	print("  --ascii         plain ASCII cells, for terminals without block glyphs");
	print("  --workers N     >0 enables the parallel_transform paths (default serial)");
	print("  --dump-frame N  smoke: dump frame N to gloom_frame_shim.txt");
	print("  --mute          no sound effects");
	print("  --dev           reload the showcase look's scripts (tune.jai and friends) when they change");
	print("  --reload-test   headless hot-reload self-test: edits scripts/tune.jai, so run it in a copy");
	print("  --respawn-test  headless self-test: a death on the last floor keeps the arsenal you brought");
	print("keys: w/s move  a/d strafe  left/right turn  space/ctrl fire  e use");
	print("      shift run  1/2/3 weapons  m automap  esc quit");
}

function shim_parse_args() -> int {
	int i = 0;
	while (i < args.size()) {
		var a = args[i];
		bool needs_value = a == "--seed" || a == "--ticks" || a == "ticks" || a == "--frames" || a == "frames"
			|| a == "--turns" || a == "turns" || a == "--bench" || a == "--fps" || a == "--w" || a == "--h"
			|| a == "--pix" || a == "--workers" || a == "--dump-frame" || a == "--backend" || a == "--look";
		if (needs_value && i + 1 >= args.size()) {
			print(`missing value for ${a}`);
			return 2;
		}
		if (a == "--smoke" || a == "smoke") { SHIM_SMOKE = true; }
		else if (a == "--god" || a == "god") { host_god = true; }
		else if (a == "--help" || a == "-h") { shim_usage(); return 0; }
		else if (a == "--seed") { i = i + 1; host_seed = args[i].to_int(host_seed); }
		else if (a == "--ticks" || a == "ticks") { i = i + 1; host_ticks = args[i].to_int(host_ticks); }
		else if (a == "--frames" || a == "frames" || a == "--turns" || a == "turns") {
			i = i + 1;
			host_ticks = args[i].to_int(host_ticks);
			SHIM_SMOKE = true;   // frames/turns N = the headless self-test
		}
		else if (a == "--bench") { i = i + 1; SHIM_BENCH = args[i].to_int(0); }
		else if (a == "--fps") { i = i + 1; SHIM_FPS = 1.0 * args[i].to_int(30); }
		else if (a == "--w") { i = i + 1; SHIM_W = args[i].to_int(0); }
		else if (a == "--h") { i = i + 1; SHIM_H = args[i].to_int(0); }
		else if (a == "--workers") { i = i + 1; host_workers = args[i].to_int(-1); }
		else if (a == "--dump-frame") { i = i + 1; SHIM_DUMP = args[i].to_int(-1); }
		else if (a == "--backend") { i = i + 1; host_backend = args[i]; }
		else if (a == "--truecolor") { host_truecolor = true; }
		else if (a == "--256color") { host_truecolor = false; }
		else if (a == "--ascii") { host_ascii = true; }
		else if (a == "--mute") { SHIM_MUTE = true; }
		else if (a == "--dev") { host_dev = true; }
		else if (a == "--reload-test") { SHIM_RELOAD_TEST = true; }
		else if (a == "--respawn-test") { SHIM_RESPAWN_TEST = true; }
		else if (a == "--look") {
			i = i + 1;
			host_look = args[i];
			if (host_look != "showcase" && host_look != "reference") {
				print(`unknown --look: ${host_look} (showcase|reference)`);
				return 2;
			}
		}
		else if (a == "--pix") {
			i = i + 1;
			var p = args[i];
			if (p == "half") { host_pix = 0; }
			else if (p == "quad") { host_pix = 1; }
			else if (p == "sext") { host_pix = 2; }
			else { print(`unknown --pix mode: ${p} (half|quad|sext)`); return 2; }
		}
		else {
			print(`unknown flag: ${a}`);
			shim_usage();
			return 2;
		}
		i = i + 1;
	}
	host_smoke = SHIM_SMOKE;
	if (host_look == "") { host_look = host_smoke ? "reference" : "showcase"; }
	if (!SHIM_SMOKE && !SHIM_RELOAD_TEST && !SHIM_RESPAWN_TEST && SHIM_BENCH == 0 && !SHIM_MUTE) { host_sound_dir = app_cache_dir("gloom") + "/sfx"; }
	return -1;   // keep going
}

// host run_smoke: fixed 100x40, dt = exactly TICK, autopilot, no frame blits
function shim_run_smoke() -> int {
	gloom_force_autopilot();
	gloom_boot(100, 40);
	float dt = 1.0 / 30.0;
	string pix_name = host_pix == 0 ? "half" : (host_pix == 2 ? "sext" : "quad");
	print(`gloom.jai --smoke: ${host_ticks} ticks @ 100x40, seed ${host_seed}, pix ${pix_name}, workers ${host_workers}`);
	time::stopwatch run;
	run.start();
	int frames_hash = 2166136261;
	for (int i = 0; i < host_ticks; ++i) {
		var text = gloom_frame(dt, "", 0.0, 0.0, 0.0);
		if (i == SHIM_DUMP) { auto _ = file::write("gloom_frame_shim.txt", text); }
		frames_hash = text_hash(frames_hash, crypto::sha256(text));
	}
	int total = cast<int>(run.elapsed() * 1000);
	float per_tick = 1.0 * total / host_ticks;
	int hash = gloom_state_hash();
	print(`total ${total} ms | ${per_tick:.3f} ms/tick | frames ${frames_hash} | STATE_HASH: ${hash}`);
	gloom_summary();
	string ref_key = `${host_seed}/${host_god ? 1 : 0}/${host_ticks}`;
	if (SMOKE_REF.has(ref_key)) {
		int expected = SMOKE_REF[ref_key];
		if (hash == expected) {
			print(`checkpoint parity: OK (matches the shared-host reference ${expected})`);
			return 0;
		}
		print(`checkpoint parity: MISMATCH (expected ${expected}, got ${hash})`);
		return 1;
	}
	print(`no reference checkpoint for seed ${host_seed} @ ${host_ticks} ticks (hash informational)`);
	return 0;
}

// the interactive/bench loop the C++ host ran (bench_frames 0 = play forever)
function shim_run_live(int bench_frames) -> int {
	// host console.size(): one col/row spare (no wrap/scroll), clamp 70-120 x 30-46
	int w = term_cols() - 1;
	int h = term_rows() - 1;
	if (w > 120) { w = 120; }
	if (h > 46) { h = 46; }
	if (w < 70) { w = 70; }
	if (h < 30) { h = 30; }
	if (SHIM_W > 0) { w = SHIM_W; }
	if (SHIM_H > 0) { h = SHIM_H; }
	bool bench = bench_frames > 0;
	if (bench) { gloom_force_autopilot(); }
	gloom_boot(w, h);
	print(esc + "[?1049h" + esc + "[?25l" + esc + "[2J" + esc + "[H", skip_newline);   // alt screen, hide cursor
	// steady pacing as gloom_host.cpp's frame_pacer: frames start on a grid of
	// deadlines, and a dt within a sixth of the period counts as exactly one period
	float period = 1.0 / SHIM_FPS;
	time::stopwatch clock;
	clock.start();
	float deadline = 0.0;
	float frame_start = 0.0;
	time::stopwatch split;
	float fps_ema = SHIM_FPS;
	float last_sim = 0.0;
	float last_draw = 0.0;
	float sim_sum = 0.0;
	float draw_sum = 0.0;
	int done = 0;
	while (true) {
		float now = clock.elapsed();
		float dt = now - frame_start;
		frame_start = now;
		if (math::abs(dt - period) < period / 6.0) { dt = period; }
		if (dt > 0.1) { dt = 0.1; }
		if (dt > 0.0001) { fps_ema = fps_ema * 0.92 + (1.0 / dt) * 0.08; }

		var key = bench ? "" : read_key();
		if (key == "esc") { break; }
		if (key == "space") { key = " "; }   // gloom_host's poll_key delivers space as " "

		split.start();
		var text = gloom_frame(dt, key, fps_ema, last_sim, last_draw);
		last_sim = split.delta() * 1000;
		print(esc + "[H" + text + esc + "[0m", skip_newline);
		last_draw = split.delta() * 1000;

		if (bench) {
			sim_sum += last_sim;
			draw_sum += last_draw;
			done = done + 1;
			if (done >= bench_frames) { break; }
		}
		if (gloom_wants_quit()) { break; }

		deadline += period;
		float after = clock.elapsed();
		if (after > deadline + period) { deadline = after; }
		else if (deadline > after) { sleep(deadline - after); }
	}
	print(esc + "[0m" + esc + "[?1049l" + esc + "[?25h", skip_newline);   // restore screen + cursor
	if (bench && done > 0) {
		float fr = 1.0 * done;
		print(`bench: ${done} frames @ ${w}x${h}`);
		print(`  sim   ${sim_sum / fr:.2f} ms/frame  (script tick + frame string)`);
		print(`  draw  ${draw_sum / fr:.2f} ms/frame  (console write)`);
		print(`  total ${(sim_sum + draw_sum) / fr:.2f} ms/frame`);
	}
	gloom_summary();
	return 0;
}

function shim_main() -> int {
	int parsed = shim_parse_args();
	if (parsed >= 0) { return parsed; }
	if (SHIM_RELOAD_TEST) {
		host_look = "showcase";
		gloom_force_autopilot();
		gloom_boot(100, 40);
		return dev_reload_test();
	}
	if (SHIM_RESPAWN_TEST) {
		gloom_boot(100, 40);
		return gloom_respawn_test();
	}
	if (SHIM_SMOKE) { return shim_run_smoke(); }
	return shim_run_live(SHIM_BENCH);
}

shim_main()
