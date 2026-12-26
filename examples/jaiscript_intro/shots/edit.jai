// 5, 8 and 11  THE EDITS. An editor over the running world: the live file, as it is on disk, in a pane of dark glass. The
// cursor changes a value, saves, the file is imported again, and what it says is so. The world behind it never stops.

float SAVE_AT = 8.0;           // beats into an edit
array<array<float>> EDIT_AT;   // of each edit: the beats of its keys ...
array<array<string>> EDIT_KEYS;    // ... and the keys: a letter, "back", "save", or "to:N" for a place in the first line
array<array<float>> SHOUT_ART;     // what each edit says, as distances
array<string> SHOUTS = ["\"intensity\": 7", "\"vibrancy\": true", "\"groove\": 8"];

// the keys that turn one text into the next: for each value that differs, go there, delete it, type the new one
coroutine Key edit_keys(int k) {
	const string from = LIVE_TEXTS[k].split("\n")[0];
	const string to = LIVE_TEXTS[k + 1].split("\n")[0];
	array<string> names = ["\"intensity\": ", "\"vibrancy\": ", "\"groove\": "];
	array<string> olds;
	array<string> news;
	array<int> spots;
	for (const string& name : names) {
		int a = from.find(name) + name.size();
		int b = to.find(name) + name.size();
		string was = value_at(from, a);
		string now = value_at(to, b);
		if (was != now) {
			olds.push(was);
			news.push(now);
			spots.push(b);
		}
	}
	// walk there from the end of the line a word at a time, then a key a beat, or as fast as it has to be
	float room = SAVE_AT - 1.0;
	int col = from.size();
	float b = 1.25;
	int strokes = 0;
	for (int i = 0; i < olds.size(); ++i) { strokes += olds[i].size() + news[i].size(); }
	float step = olds.size() > 1 ? 0.5 : math::min(1.0, 4.0 / strokes);
	for (int i = 0; i < olds.size(); ++i) {
		int goal = spots[i] + olds[i].size();
		while (col != goal) {
			col = col > goal ? math::max(goal, col - 6) : math::min(goal, col + 7);
			yield Key(b, `to:${col}`);
			b += 0.25;
		}
		if (i == 0 && olds.size() == 1) { b = room - (strokes - 1) * step; }
		for (int j = 0; j < olds[i].size(); ++j) { yield Key(b, "back"); b += step; --col; }
		for (int j = 0; j < news[i].size(); ++j) { yield Key(b, news[i].substr(j, 1)); b += step; ++col; }
	}
	yield Key(SAVE_AT, "save");
}

string value_at(const string& line, int at) {
	int end = at;
	while (line[end] != ',' && line[end] != '}') { ++end; }
	return line.substr(at, end - at);
}

void bake_edits() {
	EDIT_AT = [];
	EDIT_KEYS = [];
	SHOUT_ART = [];
	for (int k = 0; k < 3; ++k) {
		array<float> at;
		array<string> names;
		for (auto key : edit_keys(k)) {
			at.push(key.beat);
			names.push(key.name);
		}
		EDIT_AT.push(at);
		EDIT_KEYS.push(names);
		SHOUT_ART.push(bake_lines([SHOUTS[k]]));
	}
}

class EditShot : Shot {
	int which = 0;
	EditShot(string a_name, int a_which) : Shot(a_name, 4, SLOW) { which = a_which; }

	string line = "";
	int col = 0;
	float struck = 9.0;
	bool saved = false;

	void replay(float b) {
		line = LIVE_TEXTS[which].split("\n")[0];
		col = line.size();
		struck = 9.0;
		saved = false;
		for (int i = 0; i < EDIT_AT[which].size() && EDIT_AT[which][i] <= b + 0.001; ++i) {
			struck = b - EDIT_AT[which][i];
			const string name = EDIT_KEYS[which][i];
			if (name == "save") { saved = true; }
			else if (name == "back") {
				--col;
				line = line.substr(0, col) + line.substr(col + 1);
			} else if (name.size() > 3) { col = name.substr(3).to_int(); }
			else {
				line = line.substr(0, col) + name + line.substr(col);
				++col;
			}
		}
	}

	// where the window stands, in cells
	int left = 0;
	int top = 0;
	int wide = 0;

	void window(float b) {
		wide = math::min(COLS - 2, 74);
		left = (COLS - wide) / 2;
		top = ROWS / 2 - 5;
		float open = smooth(0.0, 0.8, b);
		float gone = smooth(0.0, 0.6, b - SAVE_AT - 0.05);
		float half = 4.5 * open * (1.0 + 2.2 * gone);
		float broad = wide * 0.5 * (0.3 + 0.7 * open) * (1.0 + 0.6 * gone);
		PANE = [COLS * 0.5 - broad, ROWS / 2 - 0.5 - half, COLS * 0.5 + broad, ROWS / 2 - 0.5 + half];
		PANE_K = open * (1.0 - gone);
	}

	void letter(float t) override {
		float b = t / BEAT;
		replay(b);
		// the letters fade to black, so they are there only while the glass behind them is dark
		float k = smooth(0.7, 1.05, b) * (1.0 - smooth(SAVE_AT + 0.1, SAVE_AT + 0.6, b));
		if (k <= 0.3) { return; }
		int first = left + 7;
		int room = wide - 9;
		// a window too narrow for the line shows the end the cursor is at
		int skip = math::max(0, math::min(col - room + 14, line.size() - room + 1));
		put(left + 2, top + 1, "live.jai", mix_rgb(0, 0xC8CED8, k));
		string state = saved ? "saved, reloaded" : (b > 2.4 ? "edited" : "running");
		put(left + wide - 2 - state.size(), top + 1, state, mix_rgb(0, saved ? 0xFFD48A : 0x7C8694, k));
		array<string> text = [line, LIVE_TEXTS[which].split("\n")[1]];
		for (int l = 0; l < 2; ++l) {
			put(left + 3, top + 4 + l, to_string(l + 1), mix_rgb(0, 0x56606E, k));
			array<int> ink = ink_of(text[l]);
			int off = l == 0 ? skip : 0;
			for (int i = off; i < text[l].size() && i - off < room; ++i) {
				if (text[l][i] == ' ') { continue; }
				float hot = l == 0 && b > 2.0 ? falloff(math::abs(col - 0.5 - i) * 0.55) * (saved ? 1.0 : 0.75) : 0.0;
				glyph(first + i - off, top + 4 + l, cast<int>(text[l][i]), mix_rgb(0, mix_rgb(ink_color(ink[i], 0.92), 0xFFF2D8, hot), k));
			}
		}
		if (b > 1.0) { glyph(first + col - skip, top + 4, 0x2588, mix_rgb(0, mix_rgb(AMBER, 0xFFF6E0, falloff(struck * 4.0)), k)); }
	}
	// where the cursor stands on the screen, for what starts from it
	float cursor_u() {
		int first = left + 7;
		return (first + col + 0.5 - COLS * 0.5) / ROWS;
	}
	float cursor_v() { return 1.0 - (top + 4.5) * 2.0 / ROWS; }

	void prepare(float t) override {
		float b = t / BEAT;
		replay(b);
		window(b);
		SHOUT_X = cursor_u();
		behind(t, b);
		shout(which, b - SAVE_AT);
	}
	void behind(float t, float b) {}
}

// ------------------------------------------------------------- the shout ---
// On the save the line's new words leave the window: their outline, growing past the camera

float SHOUT_X = 0.0;
int SHOUT = -1;
float SHOUT_K = 0.0;           // how bright
float SHOUT_SIZE = 1.0;        // letters' units a screen unit

void shout(int which, float b) {
	SHOUT = b >= 0.0 && b < 3.0 ? which : -1;
	if (SHOUT < 0) { return; }
	float grow = 1.0 - falloff(b * 1.5);
	SHOUT_SIZE = 11.0 - 6.2 * grow - 1.4 * b;
	SHOUT_SIZE = SHOUT_SIZE < 0.35 ? 0.35 : SHOUT_SIZE;
	SHOUT_K = smooth(0.0, 0.15, b) * (1.0 - smooth(1.5, 3.0, b)) * 1.6;
}

void shout_strip(array<float>& s) {
	if (SHOUT < 0) { return; }
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float scale = SHOUT_SIZE;
	int art_w = SHOUT_ART[SHOUT].size() / ART_H;
	float mid = art_w * 0.5;
	float thin = scale * px * 1.1;
	float k0 = SHOUT_K;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
		float gy = (1.2 - v * scale) * 24.0;
		if (gy < 0.0 || gy >= ART_H) { o += w * 3; continue; }
		int line = cast<int>(gy) * art_w;
		for (int x = 0; x < w; ++x) {
			float gx = (x + 0.5 - w * 0.5) * px * scale * 24.0 + mid;
			if (gx >= 0.0 && gx < art_w) {
				float d = SHOUT_ART[SHOUT][line + cast<int>(gx)];
				float edge = d < 0.0 ? 0.0 - d : d;
				float a = 1.0 - edge / (0.05 + thin);
				a = a > 0.0 ? a * a * 3.0 : 0.0;
				a += d < 0.0 ? 0.25 : 0.10 / (1.0 + edge * edge * 60.0);
				a *= k0;
				float keep = d < 0.0 ? 1.0 - 0.5 * (k0 < 1.0 ? k0 : 1.0) : 1.0;
				s[o] = s[o] * keep + a * 1.00;
				s[o + 1] = s[o + 1] * keep + a * 0.62;
				s[o + 2] = s[o + 2] * keep + a * 0.30;
			}
			o += 3;
		}
	}
}

// ------------------------------------------------------------ the first ---
class FirstEdit : EditShot {
	FirstEdit() : EditShot("first edit", 0) {}
	void behind(float t, float b) override {
		float after = b - SAVE_AT;
		splash_view(7.2 + math::min(t, SAVE_AT * BEAT));
		if (after < 0.0) { return; }
		// the crown falls back into the water, and its lights stay up
		figures_view(after - 8.0);
		float drain = 1.0 - smooth(0.0, 2.4, after);
		SPL_H *= drain * drain;
		SPL_FRONT = 0.4 + after * 3.5;
		SPL_FLASH = 1.4 * falloff(after * 0.8);
		SPL_LIGHT = 1.3 + 3.0 * falloff(after * 1.5) + 1.2 * FIG_BEAT * smooth(1.0, 4.0, after);
		FIG_GAIN *= smooth(0.0, 0.5, after) * (1.0 + 1.2 * falloff(after));
		float ease = smooth(0.0, 8.0, after);
		splash_camera(7.2 + t, ease);
		figures_prepare();
		sprites_clear();
		auto c = see(0.0, mixf(0.6, FIG_CY, ease), 0.0);
		float k = 1.0 + 0.8 * FIG_BEAT + 2.0 * falloff(after * 2.0);
		sprite(0, c[0], c[1], 0.7 * c[2], 0.7 * c[2], 0.5 * k, 0.26 * k, 0.09 * k, 0.0);
		sprite(2, c[0], c[1], 0.09 * c[2], 0.18 * c[2], 9.0, 5.8, 2.7, 1.0);
	}
	void paint(array<array<float>>& target) override { brush(target, SHOT_T < SAVE_AT * BEAT || SHOT_T > (SAVE_AT + 2.4) * BEAT ? (SHOT_T < SAVE_AT * BEAT ? Brush::SPLASH : Brush::FIGURES) : Brush::IGNITE); }
}
