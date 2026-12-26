// 1  THE PROMPT and 2  THE LINE. A program is started and two lines are typed into it. The cursor is a lamp from the
// moment the program runs, and every letter stands in its light the moment it is there. Then the camera goes in.

string EXE = env_var("OS") == "Windows_NT" ? "jaiscript.exe" : "jaiscript";
string WELCOME = "// Welcome to JaiScript!  H: Toggle Stats  F: Full Screen  U: Uncap Frames";
array<string> CONSOLE;         // the lines of the terminal: a program, its greeting, the two that are code, what they print, and the last
array<float> CONSOLE_ART;      // all of them, for the lamp's shadows
array<float> LINE_ART;         // the two that are code
int DIM_TEXT = 0x8C93A0;
int AMBER = 0xFFB454;

class Key {
	float beat = 0.0;
	string name = "";
	Key(float a_beat, string a_name) { beat = a_beat; name = a_name; }
}

// what is typed, and when: the picture and the score both read it
coroutine Key opening_keys() {
	float b = 1.0;
	for (int i = 0; i < EXE.size(); ++i) { yield Key(b + i * 0.125, EXE.substr(i, 1)); }
	yield Key(3.0, "enter");
	auto lines = LIVE_TEXTS[0].split("\n");
	// the config in four breaths, each on the beat
	array<float> breath = [4.0, 6.0, 8.0, 10.5];
	int phrase = 0;
	int since = 0;
	const string first = lines[0];
	for (int i = 0; i < first.size(); ++i) {
		if (first[i] == '"' && (first[i - 1] == '{' || first[i - 1] == ' ') && phrase < 3) { ++phrase; since = 0; }
		yield Key(breath[phrase] + since * 0.125, first.substr(i, 1));
		++since;
	}
	yield Key(13.0, "enter");
	const string second = lines[1];
	for (int i = 0; i < second.size(); ++i) { yield Key(14.0 + i * 0.125, second.substr(i, 1)); }
	yield Key(18.0, "enter");
}

array<float> KEY_AT;           // the same, kept: every frame asks how far it is
array<string> KEY_NAME;

void bake_prompt() {
	KEY_AT = [];
	KEY_NAME = [];
	for (auto k : opening_keys()) {
		KEY_AT.push(k.beat);
		KEY_NAME.push(k.name);
	}
	auto lines = LIVE_TEXTS[0].split("\n");
	CONSOLE = ["> " + EXE, WELCOME, "jai> " + lines[0], "jai> " + lines[1], NAME, "jai> " + LAST_WORD];
	CONSOLE_ART = bake_lines(CONSOLE);
	LINE_ART = bake_lines([CONSOLE[2], CONSOLE[3]]);
}

int mix_rgb(int a, int b, float t) {
	float ar = (a >> 16) / 255.0; float ag = ((a >> 8) & 255) / 255.0; float ab = (a & 255) / 255.0;
	float br = (b >> 16) / 255.0; float bg = ((b >> 8) & 255) / 255.0; float bb = (b & 255) / 255.0;
	return rgb(ar + (br - ar) * t, ag + (bg - ag) * t, ab + (bb - ab) * t);
}

int ink_color(int ink, float k) {
	array<float> r = [0.90, 1.00, 1.00, 0.50, 0.62, 1.00];
	array<float> g = [0.90, 0.56, 0.78, 0.66, 0.88, 0.86];
	array<float> b = [0.94, 0.38, 0.36, 0.62, 0.98, 0.58];
	return rgb(r[ink] * k, g[ink] * k, b[ink] * k);
}

// where the console's first letter stands
int console_col() { return math::max(1, (COLS - CONSOLE[2].size()) / 2); }
int console_row() { return ROWS / 2 - 3; }

float LAMP_X = 0.0;            // the lamp, in the art's dots
float LAMP_Y = 0.0;
float LAMP = 0.0;
float LAMP_RING = 0.0;         // how far out the ring of the last enter is, in letters' heights, and how bright
float LAMP_RING_K = 0.0;
int TYPED_ROW = 0;             // letters after the cursor are not there yet
int TYPED_COL = 0;

class PromptShot : Shot {
	PromptShot() : Shot("the prompt", 5, SLOW) {}

	int row = 0;                               // the cursor
	int col = 2;
	float struck = 9.0;                        // beats since a key went down

	void replay(float b) {
		row = 0;
		col = 2;
		struck = 9.0;
		for (int i = 0; i < KEY_AT.size() && KEY_AT[i] <= b + 0.001; ++i) {
			struck = b - KEY_AT[i];
			if (KEY_NAME[i] != "enter") { ++col; }
			else if (row < 3) { row = math::max(2, row + 1); col = 5; }
		}
	}

	void prepare(float t) override {
		float b = t / BEAT;
		replay(b);
			float on = b < 3.0 ? 0.0 : 0.65 + 0.35 * falloff((b - 3.0) * 1.2);
		LAMP = on * (1.0 + 0.45 * falloff(struck * 5.0));
		LAMP_X = (col + 0.5) * 1.1 * ART_DOTS;
		LAMP_Y = (row + 0.45) * ART_H;
		TYPED_ROW = row;
		TYPED_COL = col;
		GLOW = 0.40 * smooth(3.0, 3.2, b);
		KNEE = 0.10;
		// the enters: at beats 3, 13 and 18, each stronger
		float since = b < 13.0 ? b - 3.0 : (b < 18.0 ? b - 13.0 : b - 18.0);
		LAMP_RING = since * 26.0;
		LAMP_RING_K = b < 3.0 ? 0.0 : (b < 13.0 ? 0.8 : (b < 18.0 ? 1.0 : 1.5)) * falloff(since * 0.8);
		if (b > 18.0) { line_view(b - 20.0); }
	}

	void paint(array<array<float>>& target) override {
		float b = SHOT_T / BEAT;
		brush(target, b > 18.0 ? Brush::LINE : (b > 3.0 ? Brush::PROMPT : Brush::BLACK));
	}

	void letter(float t) override {
		float b = t / BEAT;
		float fade = 1.0 - smooth(18.1, 18.9, b);
		if (fade <= 0.0) { return; }
		int row0 = console_row();
		int col0 = console_col();
		for (int l = 0; l <= row; ++l) {
			const string text = CONSOLE[l];
			int head = l == 0 ? 2 : (l == 1 ? 0 : 5);
			array<int> ink = ink_of(text.substr(head));
			int n = l < row ? text.size() : col;
			for (int i = 0; i < n; ++i) {
				if (text[i] == ' ') { continue; }
				float dx = (i - col) * 0.5;
				float dy = (l - row) * 1.0;
				float near = 1.0 / (1.0 + (dx * dx + dy * dy) * 0.012);
				// before there is a lamp the terminal has its own grey
				float k = b < 3.0 ? 0.86 : 0.38 + 0.62 * near;
				if (l == 1) { k = 0.66 + 0.34 * near; }
				float hot = b >= 3.0 && l == row ? falloff((col - 1 - i) * 0.55 + struck * 3.0) : 0.0;
				if (l == 1) { hot = falloff((b - 3.0) * 1.6); }
				int c = i < head ? mix_rgb(0, DIM_TEXT, k * 0.9) : ink_color(l == 0 ? 0 : ink[i - head], k);
				glyph(col0 + i, row0 + l, cast<int>(text[i]), mix_rgb(0, mix_rgb(c, 0xFFF2D8, 0.8 * hot), fade));
			}
		}
		// a terminal's cursor goes out every other beat, but not while keys go down
		bool lit = struck < 0.6 || b > 16.2 || cast<int>(b) % 2 == 0;
		if (lit) { glyph(col0 + col, row0 + row, 0x2588, mix_rgb(0, b < 3.0 ? 0xD8DCE4 : mix_rgb(AMBER, 0xFFF6E0, falloff(struck * 4.0)), fade)); }
	}
}

// ink of the film's source at a dot of a wide page: five columns of the well's paper side by side
float relief(int x, int y) {
	int dots = PAGE_W * 6;
	int rows = PAGE_LINES * 9;
	int sheet = x / dots;
	int at = (x - sheet * dots) * (rows + 1) + (y + sheet * 2205) % rows;
	return INK_SUM[at + 1] - INK_SUM[at];
}

// what is behind the letters: a wall with this film's source cut into it, in the light of the lamp, and the shadows the
// letters throw across it; the letters themselves are the terminal's own
void prompt_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float col_dots = 1.1 * ART_DOTS;
	int col0 = console_col();
	int row0 = console_row();
	int art_w = CONSOLE_ART.size() / (ART_H * CONSOLE.size());
	int art_h = ART_H * CONSOLE.size();
	float lamp = LAMP;
	float fine = w > 260 ? 240.0 / w : 1.0;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float y = (row + (k + 0.5) / 3.0 - row0) * ART_H;
		int py = cast<int>((row * 3 + k) * fine) + 90;
		for (int x = 0; x < w; ++x) {
			float dots = ((x + 0.5) * 0.5 - col0) * col_dots;
			float dx = LAMP_X - dots;
			float dy = LAMP_Y - y;
			float dist = math::sqrt(dx * dx + dy * dy) + 0.01;
			float u = dist / 24.0;
			dx /= dist;
			dy /= dist;
			// the relief: the edges that face the lamp are bright, the ones behind them dark
			int cx = cast<int>(x * fine) + 3;
			float ink = relief(cx, py);
			float edge = ink - relief(cx + (dx > 0.38 ? 1 : (dx < -0.38 ? -1 : 0)), py + (dy > 0.38 ? 1 : (dy < -0.38 ? -1 : 0)));
			float open = 1.0;
			float t = 2.0;
			for (int i = 0; i < 26; ++i) {
				if (t > dist - 14.0) { break; }
				float ax = dots + dx * t;
				float ay = y + dy * t;
				float d = 0.35;
				if (ay >= 0.0 && ay < art_h && ax >= 0.0 && ax < art_w) {
					int line = cast<int>(ay) / ART_H;
					// what is not typed yet stands in nobody's light
					if (line < TYPED_ROW || (line == TYPED_ROW && ax < TYPED_COL * col_dots - 4.0)) { d = CONSOLE_ART[cast<int>(ay) * art_w + cast<int>(ax)]; }
				}
				float soft = 0.55 + d * 7.0 / (0.4 + t * 0.022);
				open = soft < open ? soft : open;
				if (open <= 0.0) { open = 0.0; break; }
				t += (d > 0.05 ? d : 0.05) * 24.0;
			}
			float fall = lamp * 8.0 / (1.0 + u * u * 0.030);
			float a = fall * (0.05 + open * 0.95) * (0.055 + 0.030 * ink + 0.14 * edge);
			// every enter sends a ring of light over the wall
			float ring = u - LAMP_RING;
			float wake = ring < 0.0 ? 1.0 + ring * 0.09 : 1.0 - ring * 0.9;
			if (wake > 0.0) { a += LAMP_RING_K * wake * wake * (0.07 + 0.95 * ink + 0.5 * edge); }
			a = a < 0.0 ? 0.0 : a;
			float cold = 1.0 / (1.0 + u * u * 0.004);
			s[o] = a * 1.0;
			s[o + 1] = a * (0.62 - 0.06 * cold);
			s[o + 2] = a * (0.46 - 0.24 * cold);
			o += 3;
		}
	}
}

// ---------------------------------------------------------------- the line ---
// The two lines stand in the dark as letters cut from a plate, half a unit thick. For every pixel: the plate, then the
// haze between the eye and what it met, with the light's way to each point of the haze checked through the letters.

float LN_X = 0.0;              // the light
float LN_Y = 0.0;
float LN_Z = 0.0;
float LN_POWER = 1.0;
float LN_HAZE = 1.0;
float LN_B = 0.0;
int LINE_W = 0;

// how far the light has come along the first line, and when it passed a place on it
float run_x(float p) { return p < 2.0 ? mixf(27.0, 7.0, smooth(-0.6, 2.0, p)) : 7.0 + (CONSOLE[2].size() * 1.1 - 6.2) * smooth(1.0, 10.6, p) * smooth(1.6, 3.0, p); }

// p: beats since the camera is in it, from -2 on
void line_view(float p) {
	LN_B = p;
	LINE_W = LINE_ART.size() / (ART_H * 2);
	float col_f = 1.0 / ROWS / 1.1;            // a letter unit on the screen when it is the terminal's size
	float focal = 1.15;
	float far = focal / col_f;
	float home_x = (COLS * 0.5 - console_col()) * 1.1;
	float home_y = 1.9 - (ROWS * 0.5 - console_row() - 2.0) * ART_LEAD;
	float over = smooth(10.6, 12.0, p);
	float up = smooth(0.2, 1.8, p);
	LN_X = p < 0.0 ? mixf(24.5 * 1.1, run_x(0.0), smooth(-1.0, 0.0, p)) : run_x(p);
	LN_Y = mixf(0.0 - ART_LEAD + 0.55, 0.62, up) + 0.55 * math::sin(p * math::pi) * smooth(2.0, 3.0, p) * (1.0 - smooth(9.5, 10.5, p));
	// behind the plate, and through it to the front and back, two beats a time
	float weave = math::cos((p - 2.0) * math::pi * 0.5);
	LN_Z = 0.25 + smooth(-1.4, -0.2, p) * mixf(0.75, weave < -0.2 ? weave * 1.3 : 0.45 + weave * 0.35, smooth(2.0, 3.0, p) * (1.0 - smooth(9.0, 10.0, p)));
	if (p > 10.4) {
		float f = p - 10.4;
		LN_X += 1.6 * math::min(f, 1.0);
		LN_Y += 1.5 * f - 6.5 * f * f;
	}
	LN_POWER = 1.0 + 0.5 * falloff(fract(p) * 4.0);
	// the camera: from the terminal's own distance to an arm's length, then along with it
	float in = smooth(-2.0, 0.9, p);
	float dist = far * math::pow(6.2 / far, in);
	float chase = smooth(1.0, 3.6, p);
	float cx = mixf(mixf(home_x, LN_X - 1.0, smooth(-1.8, 0.4, p)), LN_X - 4.4 + 2.0 * math::sin(p * 0.8), chase);
	float cy = mixf(mixf(home_y, -0.3, in), 0.2 + 1.5 * math::sin(p * 0.9 + 2.0), chase) + over * 1.6;
	float cz = 0.0 - mixf(dist, 4.3 + 0.7 * math::sin(p * 0.7), chase);
	float tx = mixf(cx, LN_X + 1.6, chase);
	float ty = mixf(cy, 0.35, chase) - over * 7.5;
	float tz = mixf(0.0, 0.9, chase);
	look(cx, cy, cz, tx, ty, tz, (0.10 * math::sin(p * 0.8) - 0.06) * chase, focal);
	LN_HAZE = (1.0 + dist * 0.05) * smooth(-2.0, -0.8, p);
	EXPOSURE = 1.25;
	GLOW = 0.32;
	KNEE = 0.5;
	FADE = 1.0 - smooth(11.6, 12.0, p) * 0.9;
}

// the distance to the letters' edges at a point of the plate
float plate_at(float x, float y) {
	float px = x * 24.0;
	float py = (1.9 - y) * 24.0;
	if (px < 0.0 || py < 0.0 || px >= LINE_W - 1 || py >= 105.0) { return 0.9; }
	int ix = cast<int>(px);
	int iy = cast<int>(py);
	float fx = px - ix;
	float fy = py - iy;
	int at = iy * LINE_W + ix;
	float a = LINE_ART[at];
	float c = LINE_ART[at + LINE_W];
	float top = a + (LINE_ART[at + 1] - a) * fx;
	return top + (c + (LINE_ART[at + LINE_W + 1] - c) * fx - top) * fy;
}

void line_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float ax = EYE[0]; float ay = EYE[1]; float az = EYE[2];
	float bx = EYE[3]; float by = EYE[4]; float bz = EYE[5];
	float cx = EYE[6]; float cy = EYE[7]; float cz = EYE[8];
	float ex = EYE_X; float ey = EYE_Y; float ez = EYE_Z;
	float lx = LN_X; float ly = LN_Y; float lz = LN_Z;
	float power = LN_POWER;
	float haze = LN_HAZE;
	int art_w = LINE_W;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
		for (int x = 0; x < w; ++x) {
			float u = (x + 0.5 - w * 0.5) * px;
			float dx = ax * u + bx * v + cx;
			float dy = ay * u + by * v + cy;
			float dz = az * u + bz * v + cz;
			float il = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
			dx *= il;
			dy *= il;
			dz *= il;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float end = 60.0 + (ez < 0.0 ? 0.0 - ez : ez);
			// the plate of letters: into it from the front, then along the letters' distances
			if (dz > 0.02) {
				float t0 = (0.0 - ez) / dz;
				float t1 = (0.5 - ez) / dz;
				float flat = math::sqrt(dx * dx + dy * dy) + 0.001;
				float t = t0 > 0.0 ? t0 : 0.0;
				float grain = px * t / EYE_F * 0.7;
				grain = grain > 0.12 ? 0.12 : grain;
				for (int i = 0; i < 14; ++i) {
					float hx = ex + dx * t;
					float hy = ey + dy * t;
					float d = plate_at(hx, hy) - grain;
					if (d < 0.004) {
						end = t;
						bool front = i == 0;
						float nx = 0.0;
						float ny = 0.0;
						float nz = -1.0;
						if (!front) {
							nx = plate_at(hx + 0.04, hy) - plate_at(hx - 0.04, hy);
							ny = plate_at(hx, hy + 0.04) - plate_at(hx, hy - 0.04);
							float nl = 1.0 / math::sqrt(nx * nx + ny * ny + 0.00001);
							nx *= nl;
							ny *= nl;
							nz = 0.0;
						}
						float hz = ez + dz * t;
						float qx = lx - hx;
						float qy = ly - hy;
						float qz = lz - hz;
						float d2 = qx * qx + qy * qy + qz * qz;
						float ql = 1.0 / math::sqrt(d2 + 0.0001);
						float facing = (nx * qx + ny * qy + nz * qz) * ql;
						facing = facing < 0.0 ? 0.0 : facing;
						// a letter's rounded edge catches the light even from behind
						float rim = front && d > -0.05 ? (d + 0.05) * 14.0 : 0.0;
						float lit = power * (facing * 1.5 + rim * 0.5) / (0.35 + d2 * 0.5);
						// it keeps some of the light that went by
						float since = lx - hx;
						float own = LN_B > 1.8 && hy > -0.4 && since > 0.0 ? 0.10 + 0.55 * math::exp(since * -0.35) : 0.0;
						float hot = front ? (d > -0.075 ? (d + 0.075) * 20.0 : 0.0) : 0.8;
						own *= 0.10 + hot;
						r = 0.006 + lit * 1.0 + own * 1.05;
						g = 0.008 + lit * 0.58 + own * 0.50;
						b = 0.014 + lit * 0.27 + own * 0.14;
						break;
					}
					t += d / flat + 0.004;
					if (t > t1) { break; }
				}
			}
			// the haze. On the light's own side of the plate nothing is in its way, and the sum has a closed form; on the
			// other side each sample asks the letters whether the light gets through
			float kx = lx - ex;
			float ky = ly - ey;
			float kz = lz - ez;
			float mid = kx * dx + ky * dy + kz * dz;
			float off2 = kx * kx + ky * ky + kz * kz - mid * mid;
			float off = math::sqrt((off2 > 0.0 ? off2 : 0.0) + 0.05);
			float cut = dz > 0.0001 || dz < -0.0001 ? (0.25 - ez) / dz : 1000.0;
			cut = cut < 0.0 ? 1000.0 : (cut > end ? end : cut);
			bool ours = (ez - 0.25) * (lz - 0.25) > 0.0;      // the eye is on the light's side
			float d0 = ours ? cut : 0.0;                      // the stretch in the letters' shade
			float d1 = ours ? end : (cut < end ? cut : end);
			float far = math::atan((end - mid) / off);
			float here = math::atan((0.0 - mid) / off);
			float turn = math::atan(((ours ? d0 : d1) - mid) / off);
			float glow = (ours ? turn - here : far - turn) / off * 0.34;
			if (d1 > d0 + 0.01) {
				float a0 = ours ? turn : here;
				float step = ((ours ? far : turn) - a0) / 11.0;
				float a = a0 + step * (0.25 + 0.5 * ((x + k) & 1));
				float sum = 0.0;
				for (int i = 0; i < 11; ++i) {
					float t = mid + off * math::tan(a);
					a += step;
					float qz = ez + dz * t;
					float f = (0.25 - qz) / (lz - qz);
					float qx = ex + dx * t;
					float qy = ey + dy * t;
					float gx = (qx + (lx - qx) * f) * 24.0;
					float gy = (1.9 - qy - (ly - qy) * f) * 24.0;
					float open = 0.38;
					if (gx >= 0.0 && gy >= 0.0 && gx < art_w && gy < 106.0) {
						open = 0.30 + LINE_ART[cast<int>(gy) * art_w + cast<int>(gx)] * 7.0;
						open = open < 0.0 ? 0.0 : (open > 1.0 ? 1.0 : open);
					}
					// far beams hold together better than the air would let them
					sum += open * (0.6 + (t < 9.0 ? (9.0 - t) * 0.22 : 0.0));
				}
				glow += sum * step / off * 2.2;
			}
			glow *= power * haze * 0.11;
			glow = glow * glow / (glow + 0.16);      // thin air stays dark, so the beams stand out
			// the cursor itself, when nothing stands before it
			if (dz > 0.02 || dz < -0.02) {
				float t = (lz - ez) / dz;
				if (t > 0.0 && t < end) {
					float qx = ex + dx * t - lx;
					float qy = ey + dy * t - ly;
					qx = qx < 0.0 ? 0.0 - qx : qx;
					qy = qy < 0.0 ? 0.0 - qy : qy;
					float edge = 1.5 * EYE_F / (px * t);
					float cover = (0.275 - qx) * edge < (0.55 - qy) * edge ? (0.275 - qx) * edge : (0.55 - qy) * edge;
					cover += 0.5;
					cover = cover < 0.0 ? 0.0 : (cover > 1.0 ? 1.0 : cover);
					r += (9.0 - r) * cover;
					g += (5.8 - g) * cover;
					b += (2.7 - b) * cover;
				}
			}
			s[o] = r + glow * 1.0;
			s[o + 1] = g + glow * 0.50 + 0.0008;
			s[o + 2] = b + glow * 0.18 + 0.0022;
			o += 3;
		}
	}
}

class LineShot : Shot {
	LineShot() : Shot("the line", 3, SLOW) {}
	void prepare(float t) override { line_view(t / BEAT); }
	void paint(array<array<float>>& target) override { brush(target, Brush::LINE); }
}
