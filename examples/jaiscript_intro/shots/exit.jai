// 19  EXIT. Among the stars stands the console the film began in, and the word is what a program printed. A new line, seven
// keys, and the screen is switched off the way screens used to be: the picture falls to a line, the line to a point, and the
// point stays a while after there is nothing left to see.

string LAST_WORD = "exit()";
float TUBE_AT = 7.0;           // the beat it is switched off on
float TB_S = 0.0;              // seconds since
array<array<float>> TB_SHEET;  // the last picture

// what is typed here, and when
coroutine Key closing_keys() {
	array<float> at = [4.0, 4.25, 4.5, 4.75, 5.25, 5.5];
	for (int i = 0; i < LAST_WORD.size(); ++i) { yield Key(at[i], LAST_WORD.substr(i, 1)); }
	yield Key(TUBE_AT, "enter");
}

array<float> LAST_AT;
void bake_exit() {
	LAST_AT = [];
	for (auto k : closing_keys()) { LAST_AT.push(k.beat); }
}

void tube_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float py = 2.0 / h;
	int pw = PAPER_W;
	int ph = PAPER_H;
	float since = TB_S;
	// the beam stops sweeping up and down first, then from side to side
	float fall = clamp01(since / 0.27);
	float high = math::max((1.0 - fall) * (1.0 - fall) * (1.0 - fall), 0.0001);
	float gain = 1.0 / math::sqrt(high + 0.02);
	float shut = clamp01((since - 0.22) / 0.36);
	float reach = 1.52 * (1.0 - shut) * (1.0 - shut) + 0.004;
	float line = since < 0.12 ? 0.0 : clamp01((since - 0.12) * 8.0) * (since < 0.58 ? 1.0 : falloff((since - 0.58) * 14.0));
	float dot = since < 0.50 ? 0.0 : clamp01((since - 0.50) * 12.0) * (0.10 + 0.90 * falloff((since - 0.62) * 1.9));
	if (since > 1.50) { dot = since < 1.56 ? 1.6 : 0.0; }
	float size = since < 0.62 ? 2.4 : 1.1 + 1.3 * falloff((since - 0.62) * 3.0);
	float glass = since > 1.56 ? 0.0 : 0.050 * falloff(since * 2.6);
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * py;
		for (int x = 0; x < w; ++x) {
			float u = (x + 0.5 - w * 0.5) * px;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float sv = v / high;
			if (fall < 1.0 && sv > -1.0 && sv < 1.0) {
				// so many of the picture's lines have come together in this one
				float su = u / (1.0 + 0.05 * fall);
				int ix = cast<int>((su / 1.5 * h + pw * 0.5));
				ix = ix < 0 ? 0 : (ix >= pw ? pw - 1 : ix);
				float each = py / high * 0.25;
				for (int i = 0; i < 4; ++i) {
					int iy = cast<int>((1.0 - sv - (i - 1.5) * each) * 0.5 * ph);
					iy = iy < 0 ? 0 : (iy >= ph ? ph - 1 : iy);
					int at = (iy * pw + ix) * 3;
					r += PAPER[at];
					g += PAPER[at + 1];
					b += PAPER[at + 2];
				}
				r *= 0.25 * gain;
				g *= 0.25 * gain;
				b *= 0.25 * gain;
				// and all of it turns the white of the tube
				float pale = (r + g + b) * 0.4 + 0.10 * fall;
				r += (pale * 0.92 - r) * fall;
				g += (pale * 1.00 - g) * fall;
				b += (pale * 1.10 - b) * fall;
			}
			if (line > 0.0) {
				float a = v / (py * 0.75);
				float e = (u < 0.0 ? 0.0 - u : u) - reach;
				e = e < 0.0 ? 1.0 : falloff(e * 40.0);
				a = line * e * falloff(a * a) * (3.0 + 6.0 * shut);
				r += a * 0.90;
				g += a * 1.00;
				b += a * 1.12;
			}
			if (dot > 0.0) {
				float dx = u / py;
				float dy = v / py;
				float d2 = dx * dx + dy * dy;
				float a = dot * (11.0 * falloff(d2 / (size * size) * 1.6) + 0.30 / (1.0 + d2 * 0.05));
				r += a * 0.92;
				g += a * 1.00;
				b += a * 1.10;
			}
			// the glass itself goes on glowing for a moment, less toward its edge
			float edge = 1.0 - (u * u * 0.40 + v * v * 0.55);
			edge = edge < 0.0 ? 0.0 : edge * glass;
			s[o] = r + edge * 0.60;
			s[o + 1] = g + edge * 0.85;
			s[o + 2] = b + edge * 1.00;
			o += 3;
		}
	}
}

class ExitShot : Shot {
	ExitShot() : Shot("exit()", 3, QUICK) {}

	int row = 4;                               // the cursor
	int col = 9;
	float struck = 9.0;

	void replay(float b) {
		row = b < 3.0 ? 4 : 5;
		col = b < 3.0 ? 9 : 5;
		struck = b < 2.0 ? 9.0 : (b < 3.0 ? b - 2.0 : b - 3.0);
		for (int i = 0; i < LAST_WORD.size() && LAST_AT[i] <= b + 0.001; ++i) {
			++col;
			struck = b - LAST_AT[i];
		}
	}

	// a light has come up from the tree with us, and is the cursor
	void cursor(float b) {
		float come = smooth(0.2, 2.0, b);
		float u = ((console_col() + 9 + 0.5) * 2.0 - COLS) * 0.5 / ROWS;
		float v = 1.0 - (console_row() + 4 + 0.5) * 2.0 / ROWS;
		float x = mixf(0.0, u, come);
		float y = mixf(-1.15, v, come) + 0.9 * come * (1.0 - come);
		float size = mixf(0.2, 0.5, come) / ROWS;
		float k = smooth(0.0, 0.4, b);
		sprite(0, x, y, 0.05 + 0.16 * come, 0.05 + 0.16 * come, 0.55 * k, 0.28 * k, 0.09 * k, 0.0);
		sprite(2, x, y, size, size * 2.0, 5.0 * k, 3.1 * k, 1.2 * k, k);
	}

	void prepare(float t) override {
		float b = t / BEAT;
		TUBE_OFF = b >= TUBE_AT;
		b = math::min(b, TUBE_AT - 0.001);
		replay(b);
		grown(48.0 + b);
		if (b < 2.0) { cursor(b); }
	}

	// what the console says, a cell at a time: letter(column, row, code point, colour)
	void console(float b, function<void(int, int, int, int)> letter) {
		int row0 = console_row();
		int col0 = console_col();
		// not before the word is small enough to leave them their room
		float come = smooth(1.5, 2.3, b);
		if (come <= 0.0) { return; }
		for (int l = 0; l <= row; ++l) {
			const string text = CONSOLE[l];
			if (l == 4 && b < 1.9) { continue; }
			int head = l == 0 ? 2 : (l == 1 || l == 4 ? 0 : 5);
			array<int> ink = ink_of(text.substr(head));
			int n = l < row ? text.size() : col;
			for (int i = 0; i < n; ++i) {
				if (text[i] == ' ') { continue; }
				float dx = (i - col) * 0.5;
				float dy = (l - row) * 1.0;
				float k = 0.38 + 0.62 / (1.0 + (dx * dx + dy * dy) * 0.012);
				float hot = l == row && l == 5 ? falloff((col - 1 - i) * 0.55 + struck * 3.0) : 0.0;
				int c = i < head ? mix_rgb(0, DIM_TEXT, k * 0.9) : ink_color(l == 0 ? 0 : ink[i - head], k);
				if (l == 4) {
					// it keeps the colours it had
					float hue = i * 0.6468 + 5.6 + 0.35;
					c = rgb(0.72 + 0.28 * math::cos(hue), 0.62 + 0.28 * math::cos(hue + 2.1), 0.72 + 0.28 * math::cos(hue + 4.2));
					hot = falloff((b - 1.9) * 2.5);
				}
				letter(col0 + i, row0 + l, cast<int>(text[i]), faint(mix_rgb(c, 0xFFF2D8, 0.8 * hot), l == 4 ? 1.0 : come));
			}
		}
		// while it waits it goes out every other beat
		bool lit = struck < 0.6 || cast<int>(b * 2.0) % 2 == 0;
		if (b >= 2.0 && lit) { letter(col0 + col, row0 + row, 0x2588, mix_rgb(AMBER, 0xFFF6E0, falloff(struck * 4.0))); }
	}

	void letter(float t) override {
		float b = t / BEAT;
		if (b >= TUBE_AT) { return; }
		replay(b);
		console(b, [](int col, int row, int cp, int color) { glyph(col, row, cp, color); });
	}

	// the last picture with its letters in it, as six dots to a letter: by the time one could tell, it has fallen
	void last_picture() {
		if (TB_SHEET.size() != ROWS || TB_SHEET[0].size() != COLS * 18 + 3) { TB_SHEET = make_strips(COLS, ROWS); }
		brush(TB_SHEET, Brush::GROWTH);
		fold_paper(TB_SHEET);
		int pw = PAPER_W;
		console(TUBE_AT - 0.001, [pw](int col, int row, int cp, int color) {
			if (col < 0 || col >= COLS || row < 0 || row >= ROWS) { return; }
			for (int i = 0; i < 6; ++i) {
				float on = 1.0;
				if (cp < 127) {
					int dots = 0;
					for (int x = (i & 1) * 2; x < (i & 1) * 2 + 3; ++x) {
						for (int y = i / 2 * 2; y < i / 2 * 2 + 3; ++y) { dots += (FONT[(cp - 32) * 5 + x] >> y) & 1; }
					}
					on = dots * 0.22;
				}
				int at = ((row * 3 + i / 2) * pw + col * 2 + (i & 1)) * 3;
				float r = (color >> 16) / 255.0;
				float g = ((color >> 8) & 255) / 255.0;
				float b = (color & 255) / 255.0;
				PAPER[at] += on * r * r * 0.9;
				PAPER[at + 1] += on * g * g * 0.9;
				PAPER[at + 2] += on * b * b * 0.9;
			}
		});
	}

	void paint(array<array<float>>& target) override {
		float b = SHOT_T / BEAT;
		if (b < TUBE_AT) { brush(target, Brush::GROWTH); return; }
		TB_S = (b - TUBE_AT) * BEAT;
		if (TB_S > 1.6) { brush(target, Brush::BLACK); return; }
		if (TB_S < 0.28) { last_picture(); }
		EXPOSURE = 1.2;
		GLOW = 0.30;
		KNEE = 0.6;
		brush(target, Brush::TUBE);
	}
}
