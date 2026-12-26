// The show: the film on the wall clock, in a terminal, with its music and the keys.
//
// Until the music is ready the terminal says so at a prompt, in the very cells where the film's begins.

string ESC = "\x1b[";
array<string> LAST_ROWS;
int LEFT = 1;                  // the picture's corner, in the terminal's cells
int TOP = 1;
int TERM_W = 0;
int TERM_H = 0;
bool FULL = false;             // as large as the window lets it be, however long a frame takes
string SONG_BYTES = "";
string SONG_STREAM = "";       // where a web page has the finished song
int SONG_TAKE = 0;
var SONG_PLAYING = null;

// ------------------------------------------------------- which terminal ---

// what the terminal says it is (its answer to DA1), as numbers; empty when it does not say. Only Windows hands an
// answer to read_key
string terminal_says() {
	string result = "";
	print(ESC + "c", skip_newline);
	time::stopwatch clock;
	clock.start();
	while (clock.elapsed() < 0.4) {
		string k = read_key();
		if (k == "") { sleep(0.002); continue; }
		if (k == "c") { break; }
		if (k.size() == 1 && k != "[" && k != "?") { result += k; }
	}
	return ";" + result + ";";
}

// Sextants, unless the terminal is one whose letters are known not to have them: then half blocks, which every one of
// those has. 24-bit colour where the terminal says so, and on Windows, whose console has had it since 2016.
void meet_terminal() {
	bool windows = env_var("OS").find("Windows") == 0;
	BLOCKS = Blocks::SEXTANTS;
	TRUE_COLOR = true;
	if (windows) {
		// the old console window answers with a 1 (132 columns) and has neither 4 nor 14; no font it comes with has a sextant
		string says = OPT.has("pix") ? "" : terminal_says();
		if (says.find(";1;") >= 0 && says.find(";4;") < 0 && says.find(";14;") < 0) { BLOCKS = Blocks::HALVES; }
	} else {
		string term = env_var("TERM");
		if (env_var("TERM_PROGRAM") == "Apple_Terminal" || term == "linux" || env_var("XTERM_VERSION") != "") { BLOCKS = Blocks::HALVES; }
		string colors = env_var("COLORTERM");
		TRUE_COLOR = colors == "truecolor" || colors == "24bit" || term.find("direct") >= 0;
	}
	wear_options();
}

// what the command line says goes, in every mode
void wear_options() {
	if (OPT.has("pix")) { BLOCKS = OPT["pix"] == "half" ? Blocks::HALVES : (OPT["pix"] == "quad" ? Blocks::QUADRANTS : Blocks::SEXTANTS); }
	if (OPT.has("color")) { TRUE_COLOR = OPT["color"] != "256"; }
}

// the largest picture that fits, between 3 and 4.2 cells wide to one high, and of no more cells than one of `most` columns
// at 3 to 1 has, unless it is to be FULL
void fit(int most) {
	float w = term_cols();
	float h = term_rows();
	float shape = math::clamp(w / h, 3.0, 4.2);
	h = math::min(h, w / shape);
	w = h * shape;
	float over = math::sqrt(w * h / (most * most / 3.0));
	if (over > 1.0 && !FULL) {
		w /= over;
		h /= over;
	}
	int cols = OPT.has("w") ? opt_int("w", 120) : math::max(48, cast<int>(w + 0.01) / 2 * 2);
	int rows = OPT.has("h") ? opt_int("h", 40) : math::max(16, cast<int>(h + 0.01));
	screen_size(cols, rows);
	LEFT = math::max(1, (term_cols() - cols) / 2 + 1);
	TOP = math::max(1, (term_rows() - rows) / 2 + 1);
	LAST_ROWS = [];
	TERM_W = term_cols();
	TERM_H = term_rows();
}

// ------------------------------------------------------------- the music ---

void song_from(float t) {
	song_stop();
	if ((SONG_BYTES == "" && SONG_STREAM == "") || t >= film_seconds() - 0.1) { return; }
	string wav;
	if (SONG_STREAM != "") { wav = wav_stream(SONG_STREAM, t); }
	else {
		string rest = SONG_BYTES.substr(math::itrunc(t * RATE) * 4);
		wav = wav_head(rest.size()) + rest;
	}
	// two files in turn: the one that was playing may still be open
	SONG_TAKE = 1 - SONG_TAKE;
	string path = app_cache_dir("jai_reel") + `/take_${SONG_TAKE}.wav`;
	if (!file::write(path, wav)) { return; }
	SONG_PLAYING = load_sound(path);
	if (SONG_PLAYING != null) { auto began = SONG_PLAYING.play(); }
}

void song_stop() {
	if (SONG_PLAYING != null) { SONG_PLAYING.stop(); }
	SONG_PLAYING = null;
}

// the song is made once and kept: its name is what the sources that decide it hash to
void song_ready() {
	// making it in a browser takes half a minute: the web page has it made, and streams it
	string made = root_script_dir() + "/song.txt";
	if (file::exists(made)) {
		SONG_STREAM = file::read(made);
		return;
	}
	int h = hash_text(7, EXE);
	for (const string& name : ["sound/synth.jai", "sound/score.jai", "shots/prompt.jai", "shots/edit.jai", "shots/exit.jai", "film/noise.jai", "film/film.jai", "world/live.jai", "jaiscript_intro.jai"]) {
		h = hash_text(h, file::read(root_script_dir() + "/" + name));
	}
	string path = app_cache_dir("jai_reel") + "/song";
	if (file::exists(path + ".txt") && file::read(path + ".txt") == to_string(h)) { SONG_BYTES = file::read(path + ".pcm"); }
	if (SONG_BYTES.size() != math::itrunc(film_seconds() * RATE + 0.5) * 4) {
		SONG_BYTES = soundtrack();
		if (file::write(path + ".pcm", SONG_BYTES)) { auto kept = file::write(path + ".txt", to_string(h)); }
	}
}

string frame_text(const array<string>& rows) {
	string result = ESC + "?2026h";
	// of another size than the last: what that left goes with the same stroke
	if (LAST_ROWS.size() == 0) { result += `${ESC}0m${ESC}2J`; }
	for (int r = 0; r < rows.size(); ++r) {
		if (r < LAST_ROWS.size() && LAST_ROWS[r] == rows[r]) { continue; }
		result += `${ESC}${TOP + r};${LEFT}H` + rows[r];
	}
	LAST_ROWS = rows;
	return result + ESC + "?2026l";
}

// the last line typed in the film is this: the music stops, and the terminal is given back as it was
void exit() {
	song_stop();
	stop_sounds();
	for (int i = 0; i < 2; ++i) {
		string path = app_cache_dir("jai_reel") + `/take_${i}.wav`;
		if (file::exists(path)) { auto gone = file::remove(path); }
	}
	print(`${ESC}0m${ESC}0 q${ESC}?2026l${ESC}?1049l${ESC}?25h`, skip_newline);
}

// whatever happens, the terminal is given back
void run_show() {
	try { play(); }
	catch (e) {
		exit();
		throw;
	}
	exit();
}

void play() {
	print(`${ESC}?1049h${ESC}0m${ESC}2J${ESC}?25l`, skip_newline);
	meet_terminal();
	const int WIDEST = opt_int("most", 132);
	const int NARROWEST = math::min(72, WIDEST);
	int wide = WIDEST;                         // the picture's size now
	fit(wide);
	float t = opt_float("from", OPT.has("shot") ? FILM[math::clamp(opt_int("shot", 1), 1, FILM.size()) - 1].start : 0.0);
	bool loop = opt_int("loop", 0) == 1;
	bool music = opt_int("music", 1) == 1;
	print(ESC + "2J", skip_newline);
	print(`${ESC}${TOP + console_row()};${LEFT + console_col()}H${ESC}38;2;140;147;160m>${ESC}0m LOADING${ESC}1 q${ESC}?25h`, skip_newline);
	if (music) { song_ready(); }
	print(`${ESC}?25l${ESC}2J`, skip_newline);
	if (music) { song_from(t); }
	time::stopwatch clock;
	time::stopwatch cost;
	// the sound reaches the ear a little after it is asked for
	float late = opt_float("sync", 40.0) / 1000.0;
	float base = t;
	clock.start();
	bool frozen = false;
	bool stats = opt_int("stats", 1) == 1;
	bool uncapped = opt_int("uncapped", 0) == 1;    // as many frames as there is time for, instead of an even pace
	string seen = "";                          // what the stats say of the time: twice a second, so that it can be read
	int put_up = 0;                            // frames on the screen since ...
	float counted = 0.0;                       // ... this second of the clock that never stops ...
	float drawing = 0.0;                       // ... and the milliseconds they took
	time::stopwatch wall;
	wall.start();
	float ms = 20.0;
	int fps = 30;
	int shown = -1;
	int last_shot = -1;
	int behind = 0;
	array<int> kept_up;                        // for every shot, the largest size this machine is not known to fail it at
	kept_up.resize(FILM.size(), WIDEST);
	float to_spare = 0.0;                      // the seconds it has had time for more than forty frames of this size
	bool getting_ready = true;
	int tried = 0;
	float last_try = 0.0;
	array<float> trial = [1.0, 1.0];
	while (true) {
		string k = string::to_lower(read_key());
		if (k == "q" || k == "esc") { break; }
		int shot = shot_at(t);
		int go = -1;
		if (k == "n" || k == "right" || k == "space") { go = (shot + 1) % FILM.size(); }
		else if (k == "left") { go = math::max(0, shot - 1); }
		else if (k.size() == 1 && k[0] >= '1' && k[0] <= '9') { go = math::min(k.to_int(), FILM.size()) - 1; }
		else if (k == "0") { go = math::min(10, FILM.size()) - 1; }
		else if (k == "h") {
			stats = !stats;
			shown = -1;
		}
		else if (k == "u") {
			uncapped = !uncapped;
			shown = -1;
			put_up = 0;
			drawing = 0.0;
			counted = wall.elapsed();
		}
		else if (k == "f") {
			FULL = !FULL;
			fit(wide);
			shown = -1;
			behind = 0;
		}
		else if (k == "p") {
			frozen = !frozen;
			if (frozen) { song_stop(); }
			else {
				if (music) { song_from(t); }
				base = t;
				clock.start();
				put_up = 0;
				drawing = 0.0;
				counted = wall.elapsed();
			}
		}
		if (go >= 0) {
			t = FILM[go].start;
			base = t;
			shown = -1;
			if (music && !frozen) { song_from(t); }
			clock.start();
		}
		if (!frozen) { t = base + math::max(0.0, clock.elapsed() - late); }
		if (t >= film_seconds()) {
			if (!loop) { break; }
			t = 0.0;
			base = 0.0;
			if (music) { song_from(0.0); }
			clock.start();
		}
		// a shot this machine could not keep up with makes the next one smaller: at the cut nobody sees it
		if (shot_at(t) != last_shot) {
			int before = wide;
			if (behind > 45) {
				wide = math::max(NARROWEST, wide * 5 / 6);
				kept_up[last_shot] = wide;
			}
			last_shot = shot_at(t);
			wide = math::min(wide, kept_up[last_shot]);
			if (wide < before && !FULL) { fit(wide); }
			behind = 0;
			to_spare = 0.0;
			fps = 30;
			ms = 20.0;
		}
		// what later shots need is made while the first one types; another shot waits for it
		while (getting_ready && shot_at(t) > 0) { getting_ready = map_step(); }
		// one of thirty frames a second, or of sixty where they are cheap
		int frame = math::itrunc(t * 60.0 + 0.01) * fps / 60;
		if ((frozen || frame % 10 == 0) && (term_cols() != TERM_W || term_rows() != TERM_H)) {
			fit(wide);
			shown = -1;
		}
		if (frame * 60 / fps != shown || (uncapped && !frozen)) {
			shown = frame * 60 / fps;
			cost.start();
			CORNER = stats && seen != "" ? `${seen}${FULL ? "  full" : ""}  ${last_shot + 1} ${FILM[last_shot].name}` : "";
			auto rows = film_frame(uncapped ? t : shown / 60.0);
			print(frame_text(rows), skip_newline);
			float took = cost.elapsed() * 1000.0;
			++put_up;
			drawing += took;
			float since = wall.elapsed() - counted;
			if (!frozen && since >= 0.5) {
				string rate = `${math::itrunc(put_up / since + 0.5)} fps`;
				rate += uncapped ? " uncapped" : ` (max ${math::itrunc(1000.0 * put_up / drawing + 0.5)})`;
				seen = `${rate}  ${math::itrunc(drawing / put_up + 0.5)} ms`;
				// and it grows back a step at a time once there is room for it
				to_spare = put_up * 1000.0 > drawing * 40.0 ? to_spare + since : 0.0;
				if (to_spare > 3.0 && wide < WIDEST && !FULL && !getting_ready) {
					wide = math::min(WIDEST, wide * 6 / 5);
					kept_up[last_shot] = math::max(kept_up[last_shot], wide);
					fit(wide);
					shown = -1;
					behind = 0;
					to_spare = 0.0;
				}
				put_up = 0;
				drawing = 0.0;
				counted += since;
			}
			ms = ms * 0.92 + took * 0.08;
			if (took > 33.0) { ++behind; }
			fps = ms < 11.0 ? 60 : (ms > 14.0 ? 30 : fps);
		}
		if (getting_ready) {
			getting_ready = map_step();
		} else if (tried < 6 && !frozen && shot_at(t) == 0 && wall.elapsed() - last_try > 0.4) {
			// a picture this machine can draw in time: the two shots that cost most decide, and the next cut wears it
			cost.start();
			const array<int> HEAVY = [9, 12];
			auto r = film_frame(FILM[HEAVY[tried % 2]].start + 8.0 + tried / 30.0);
			trial[tried % 2] = math::min(trial[tried % 2], cost.elapsed());
			last_try = wall.elapsed();
			if (++tried == 6) {
				for (int i = 0; i < 2; ++i) {
					float over = trial[i] / 0.029;
					if (over > 1.0) { kept_up[HEAVY[i]] = math::max(NARROWEST, cast<int>(wide / math::sqrt(over))); }
				}
				kept_up[1] = math::min(kept_up[HEAVY[0]], kept_up[HEAVY[1]]);
			}
		}
		float next = frozen ? 0.03 : (shown / 60.0 + 1.0 / fps) + late - (base + clock.elapsed());
		if (next > 0.001 && (frozen || !uncapped)) { sleep(next); }
	}
}
