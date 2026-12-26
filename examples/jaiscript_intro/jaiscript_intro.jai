// A film about what two lines of code can turn on. Pure JaiScript, nothing beside it: every pixel and every note comes
// from this folder.
//
//   jaiscript jaiscript_intro.jai                       the film (q quits; n, space, arrows: shots; p: pause; f: full size; h: stats; u: uncapped)
//   jaiscript jaiscript_intro.jai -- music 0            silent
//   jaiscript jaiscript_intro.jai -- loop 1             again and again
//   jaiscript jaiscript_intro.jai -- stats 0            without the stats in the corner
//   jaiscript jaiscript_intro.jai -- shot 3             from shot 3
//   jaiscript jaiscript_intro.jai -- pix half           half blocks (or quad, sext) whatever the terminal says
//   jaiscript jaiscript_intro.jai -- color 256          the 256-colour cube (or 24) whatever the terminal says
//   jaiscript jaiscript_intro.jai -- frames 600         headless: frames at 1/30 s, their hash and what they cost
//   jaiscript jaiscript_intro.jai -- frames 48 every 137   ... every 137th frame: a hash over the whole film
//   jaiscript jaiscript_intro.jai -- bench 40           what each shot costs
//   jaiscript jaiscript_intro.jai -- still 63.5 dump P  one frame, as text, to P.txt
//   jaiscript jaiscript_intro.jai -- video DIR          every frame as text and the soundtrack, for a video
//   jaiscript jaiscript_intro.jai -- wav FILE           the soundtrack
//   also: w N, h N (cells) and from T (seconds), in every mode

import "film/screen.jai";
import "film/noise.jai";
import "film/live.jai";
import "film/film.jai";
import "film/sprites.jai";
import "film/camera.jai";
import "shots/prompt.jai";
import "shots/well.jai";
import "shots/splash.jai";
import "shots/figures.jai";
import "shots/edit.jai";
import "shots/city.jai";
import "shots/clouds.jai";
import "shots/tree.jai";
import "shots/fold.jai";
import "shots/cave.jai";
import "shots/hole.jai";
import "shots/name.jai";
import "shots/growth.jai";
import "shots/exit.jai";
import "shots/brush.jai";
import "sound/synth.jai";
import "sound/score.jai";
import "film/show.jai";

map<string, string> OPT;
for (int i = 0; i + 1 < args.size(); i += 2) { OPT[args[i]] = args[i + 1]; }
int opt_int(string k, int fallback) { return OPT.has(k) ? OPT[k].to_int() : fallback; }
float opt_float(string k, float fallback) { return OPT.has(k) ? OPT[k].to_float() : fallback; }

void boot(int cols, int rows) {
	screen_size(cols, rows);
	bake_noise();
	bake_font();
	live_boot();
	bake_prompt();
	bake_page(["shots/well.jai", "film/noise.jai", "shots/prompt.jai", "film/screen.jai"]);
	add_shot(make_shared<PromptShot>());
	add_shot(make_shared<LineShot>());
	bake_splash();
	add_shot(make_shared<WellShot>());
	add_shot(make_shared<SplashShot>());
	bake_edits();
	add_shot(make_shared<FirstEdit>());
	LIVE_AT[1] = FILM[4].start + SAVE_AT * SLOW;
	add_shot(make_shared<FiguresShot>());
	bake_city();
	add_shot(make_shared<CityShot>());
	add_shot(make_shared<SecondEdit>());
	LIVE_AT[2] = FILM[7].start + SAVE_AT * SLOW;
	add_shot(make_shared<CloudsShot>());
	plant();
	add_shot(make_shared<TreeShot>());
	add_shot(make_shared<ThirdEdit>());
	LIVE_AT[3] = FILM[10].start + SAVE_AT * SLOW;
	add_shot(make_shared<FoldShot>());
	bake_cave();
	add_shot(make_shared<CaveShot>());
	bake_spiral();
	bake_name();
	add_shot(make_shared<StripShot>());
	add_shot(make_shared<SpiralShot>());
	add_shot(make_shared<HoleShot>());
	add_shot(make_shared<NameShot>());
	bake_growth();
	add_shot(make_shared<GrowthShot>());
	bake_exit();
	add_shot(make_shared<ExitShot>());
}

int hash_text(int h, const string& s) {
	int n = s.size();
	for (int i = 0; i < n; ++i) { h = (h * 31 + s[i]) & 0xFFFFFFFF; }
	return h;
}

void run_headless() {
	int every = opt_int("every", 1);
	float from = opt_float("from", 0.0);
	int frames = opt_int("frames", 60);
	int hash = 0;
	int bytes = 0;
	time::stopwatch clock;
	float spent = 0.0;
	float least = 1000.0;
	for (int f = 0; f < frames; ++f) {
		clock.start();
		auto rows = film_frame(from + f * every / 30.0);
		float took = clock.elapsed();
		spent += took;
		least = math::min(least, took);
		for (const auto& r : rows) {
			hash = hash_text(hash, r);
			bytes += r.size();
		}
	}
	print(`${frames} frames ${COLS}x${ROWS} | hash ${hash} | ${bytes / frames / 1024} KB a frame`);
	print(`${spent * 1000.0 / frames:.2f} ms a frame, the fastest ${least * 1000.0:.2f}`);
}

// what a viewer's machine does: stretches of ten frames in a row, spread over each shot
void run_bench() {
	int stretches = math::max(1, opt_int("bench", 40) / 10);
	float total = 0.0;
	print("shot | fastest | middle | mean | nine of ten under | slowest | text");
	for (int s = 0; s < FILM.size(); ++s) {
		auto shot = FILM[s];
		time::stopwatch clock;
		array<float> took;
		int bytes = 0;
		float sum = 0.0;
		for (int k = 0; k < stretches; ++k) {
			int from = math::itrunc((shot.start + shot.seconds() * (k + 0.5) / stretches) * 30.0);
			// the first, coming from somewhere else, does not count
			auto first = film_frame(from / 30.0);
			for (int f = 1; f <= 10; ++f) {
				clock.start();
				auto rows = film_frame((from + f) / 30.0);
				took.push(clock.elapsed() * 1000.0);
				for (const auto& r : rows) { bytes += r.size(); }
			}
		}
		for (float ms : took) { sum += ms; }
		took.sort();
		int n = took.size();
		total += sum / n;
		print(`${s + 1} ${shot.name} | ${took[0]:.1f} ms | ${took[n / 2]:.1f} | ${sum / n:.1f} | ${took[n * 9 / 10]:.1f} | ${took[n - 1]:.1f} | ${bytes / n / 1024} KB`);
	}
	print(`all of them | ${total / FILM.size():.1f} ms`);
}

// where a stretch's time goes: getting ready, painting, developing (the fastest of each)
void run_parts() {
	float from = opt_float("parts", 0.0);
	array<float> least = [1000.0, 1000.0, 1000.0];
	time::stopwatch clock;
	for (int f = 0; f < 30; ++f) {
		float t = from + f / 30.0;
		screen_reset();
		SHOT = shot_at(t);
		auto shot = FILM[SHOT];
		BEAT = shot.beat;
		SHOT_T = t - shot.start;
		live_at(t);
		SATURATION = VIBRANCY ? 1.0 : 0.0;
		clock.start();
		shot.prepare(SHOT_T);
		least[0] = math::min(least[0], clock.elapsed());
		clock.start();
		shot.paint(STRIPS);
		least[1] = math::min(least[1], clock.elapsed());
		shot.letter(SHOT_T);
		clock.start();
		auto rows = develop();
		least[2] = math::min(least[2], clock.elapsed());
	}
	print(`${FILM[SHOT].name}: ready ${least[0] * 1000.0:.2f}, paint ${least[1] * 1000.0:.2f}, develop ${least[2] * 1000.0:.2f} ms`);
}

string soundtrack() {
	bake_tables();
	compose();
	return song_bytes();
}

void run_wav(string path) {
	time::stopwatch clock;
	clock.start();
	string song = soundtrack();
	if (!file::write(path, wav_head(song.size()) + song)) { print("cannot write " + path); }
	print(`${SCORE.size() / NOTE} notes, ${song.size() / 4.0 / RATE:.3f} seconds, made in ${clock.elapsed():.2f} s`);
}

void run_still() {
	auto rows = film_frame(opt_float("still", 0.0));
	string path = OPT.has("dump") ? OPT["dump"] : "still";
	if (!file::write(path + ".txt", rows.join("\n"))) { print("cannot write " + path); }
}

void run_video() {
	string dir = OPT["video"];
	int every = opt_int("every", 1);
	float from = opt_float("from", 0.0);
	int frames = OPT.has("frames") ? opt_int("frames", 0) : math::itrunc((film_seconds() - from) * 30.0 / every + 0.5);
	auto made = file::make_directories(dir);
	for (int f = 0; f < frames; ++f) {
		auto rows = film_frame(from + f * every / 30.0);
		string n = to_string(f);
		if (!file::write(dir + "/f_" + string::repeat("0", 5 - n.size()) + n + ".txt", rows.join("\n"))) { print("cannot write to " + dir); return; }
	}
	print(`${frames} frames -> ${dir}`);
	if (every == 1 && from == 0.0) { run_wav(dir + "/song.wav"); }
}

boot(opt_int("w", 120), opt_int("h", 40));
wear_options();
bool headless = OPT.has("frames") || OPT.has("bench") || OPT.has("parts") || OPT.has("still") || OPT.has("video");
while (headless && map_step()) { }
if (OPT.has("frames") && !OPT.has("video")) { run_headless(); }
else if (OPT.has("bench")) { run_bench(); }
else if (OPT.has("parts")) { run_parts(); }
else if (OPT.has("still")) { run_still(); }
else if (OPT.has("wav")) { run_wav(OPT["wav"]); }
else if (OPT.has("video")) { run_video(); }
else { run_show(); }
live_close();
