// The screen: a picture of linear light, three floats a pixel, six pixels a cell (Unicode sextants).
//
// The picture is an array of STRIPS, one a cell row: three pixel lines of w pixels, then the strip's own row, the
// picture's width and its height in pixels. A shot paints strips in parallel and never needs to know which screen it
// paints: the film's own, or one of the small ones the spiral is made of.
//
// develop() turns light into text: a glow spreads from what is bright, a film curve rolls the highlights off, and each
// cell keeps the two colours that tell its six pixels apart best. A terminal without sextants gets quadrants or half
// blocks from the same six pixels, one without 24-bit colour the 256-colour cube, dithered.

using math::vec3;

int COLS = 0;
int ROWS = 0;
float WIDE = 1.5;             // from the picture's middle to its side, where its middle to its top is 1
array<array<float>> STRIPS;

float DETAIL = 1.0;            // how much of its small things a shot has to draw: less in a small picture

enum Blocks { SEXTANTS, QUADRANTS, HALVES }
Blocks BLOCKS = Blocks::SEXTANTS;
bool TRUE_COLOR = true;

// the look of the frame, reset for each one
float EXPOSURE = 1.0;
float GLOW = 0.35;             // how much of the wide glow is added
float KNEE = 0.35;             // and how bright a cell is before it glows
float FADE = 1.0;
float WASH = 0.0;              // how far everything has gone into white
float BARS = 0.0;              // the letterbox: rows of black above and below, in cells
array<float> TINT = [1.0, 1.0, 1.0];
float SATURATION = 1.0;        // 0 is two inks, amber and steel; 1 is as painted
float INKS = 1.0;              // how strong the two inks are: 0 leaves grey
float SPLIT = 0.0;             // pixels red and blue drift apart at the picture's edge
float RING_U = 0.0;            // a wave of colour running out from a point: inside its radius the picture is as painted
float RING_V = 0.0;
float RING_R = -1.0;
float RING_LIGHT = 0.0;
array<float> PANE = [0.0, 0.0, 0.0, 0.0];   // a pane of dark glass: left, top, right, bottom in cells ...
float PANE_K = 0.0;            // ... and how far it is there

array<int> TXT;                // the text layer: a code point a cell (0 for none) ...
array<int> TXT_RGB;            // ... its colour ...
bool TXT_USED = false;
array<string> NUM;             // "0" to "255"
array<string> SEXT;            // the sextant glyphs, by TL | TR<<1 | ML<<2 | MR<<3 | BL<<4 | BR<<5
array<string> QUAD;            // the quadrants, by TL | TR<<1 | BL<<2 | BR<<3
array<int> MIX;                // for a colour of 5 bits a channel, 16 of the 256 colours whose mean it is, dark to light
string FG = "\x1b[38;2;";
string BG = "\x1b[48;2;";
array<float> BAYER = [0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0];

string utf8(int cp) {
	if (cp < 128) { return to_string(to_char(cp)); }
	if (cp < 2048) { return `${to_char(192 + (cp >> 6))}${to_char(128 + (cp & 63))}`; }
	if (cp < 65536) { return `${to_char(224 + (cp >> 12))}${to_char(128 + ((cp >> 6) & 63))}${to_char(128 + (cp & 63))}`; }
	return `${to_char(240 + (cp >> 18))}${to_char(128 + ((cp >> 12) & 63))}${to_char(128 + ((cp >> 6) & 63))}${to_char(128 + (cp & 63))}`;
}

array<array<float>> make_strips(int cols, int rows) {
	array<array<float>> result;
	for (int r = 0; r < rows; ++r) {
		array<float> s;
		s.resize(cols * 18 + 3);
		s[cols * 18] = r;
		s[cols * 18 + 1] = cols * 2;
		s[cols * 18 + 2] = rows * 3;
		result.push(s);
	}
	return result;
}

void bake_glyphs() {
	for (int i = 0; i < 256; ++i) { NUM.push(to_string(i)); }
	for (int b = 0; b < 64; ++b) {
		if (b == 0) { SEXT.push(" "); }
		else if (b == 21) { SEXT.push(utf8(0x258C)); }
		else if (b == 42) { SEXT.push(utf8(0x2590)); }
		else if (b == 63) { SEXT.push(utf8(0x2588)); }
		else { SEXT.push(utf8(0x1FB00 + b - 1 - (b > 21 ? 1 : 0) - (b > 42 ? 1 : 0))); }
	}
	for (int cp : [32, 0x2598, 0x259D, 0x2580, 0x2596, 0x258C, 0x259E, 0x259B, 0x2597, 0x259A, 0x2590, 0x259C, 0x2584, 0x2599, 0x259F, 0x2588]) { QUAD.push(utf8(cp)); }
}

void screen_size(int cols, int rows) {
	COLS = cols;
	ROWS = rows;
	WIDE = cols * 0.5 / rows;
	STRIPS = make_strips(cols, rows);
	TXT = [];
	TXT_RGB = [];
	TXT.resize(cols * rows);
	TXT_RGB.resize(cols * rows);
	if (NUM.size() == 0) { bake_glyphs(); }
}

void screen_reset() {
	EXPOSURE = 1.0;
	GLOW = 0.35;
	KNEE = 0.35;
	FADE = 1.0;
	BARS = 0.0;
	WASH = 0.0;
	TINT = [1.0, 1.0, 1.0];
	SATURATION = 1.0;
	SPLIT = 0.0;
	INKS = 1.0;
	RING_R = -1.0;
	RING_LIGHT = 0.0;
	PANE_K = 0.0;
	if (TXT_USED) { TXT.fill(0); }
	TXT_USED = false;
}

// ------------------------------------------------------------------- text ---

int rgb(float r, float g, float b) {
	int ir = r <= 0.0 ? 0 : (r >= 1.0 ? 255 : math::itrunc(r * 255.0));
	int ig = g <= 0.0 ? 0 : (g >= 1.0 ? 255 : math::itrunc(g * 255.0));
	int ib = b <= 0.0 ? 0 : (b >= 1.0 ? 255 : math::itrunc(b * 255.0));
	return ir * 65536 + ig * 256 + ib;
}

void glyph(int col, int row, int cp, int color) {
	if (col < 0 || col >= COLS || row < 0 || row >= ROWS) { return; }
	TXT[row * COLS + col] = cp;
	TXT_RGB[row * COLS + col] = color;
	TXT_USED = true;
}

// a colour that lets through what is behind the letter: `k` is how much of the letter is there
int faint(int color, float k) { return color + (cast<int>(255.0 * (1.0 - clamp01(k))) << 24); }

// spaces leave what lies under them
void put(int col, int row, string s, int color) {
	for (int i = 0; i < s.size(); ++i) {
		if (s[i] != ' ') { glyph(col + i, row, cast<int>(s[i]), color); }
	}
}

// ---------------------------------------------------------------- develop ---

// The glow: a tight one round the light and a wide one that fills the room, each a few box blurs, along the rows first
// and then along the columns, so that every row and every column is a job of its own
array<vec3> blur(const array<vec3>& line, int r) {
	int last = line.size() - 1;
	float k = 1.0 / (2 * r + 1);
	vec3 sum = line[0] * r;
	for (int i = 0; i <= r; ++i) { sum += line[math::min(i, last)]; }
	array<vec3> result;
	result.resize(last + 1);
	for (int i = 0; i <= last; ++i) {
		result[i] = sum * k;
		sum += line[math::min(i + r + 1, last)] - line[math::max(i - r, 0)];
	}
	return result;
}

// what of each cell of a row is bright enough to glow: its wide glow along the row, then its tight one
array<vec3> bright_row(array<float> s) {
	int w = cast<int>(s[s.size() - 2]);
	array<vec3> light;
	light.resize(w / 2);
	for (int c = 0; c < w / 2; ++c) {
		vec3 sum = vec3(0.0, 0.0, 0.0);
		for (int line = 0; line < 3; ++line) {
			int a = (line * w + c * 2) * 3;
			sum += vec3(s[a] + s[a + 3], s[a + 1] + s[a + 4], s[a + 2] + s[a + 5]);
		}
		light[c] = math::clamp(sum * 0.1666667 - vec3(KNEE, KNEE, KNEE), vec3(0.0, 0.0, 0.0), vec3(40.0, 40.0, 40.0));
	}
	int r = COLS / 17 + 1;
	auto result = blur(blur(blur(light, r), r), r);
	result.append(blur(light, 2));
	return result;
}

array<vec3> BRIGHT;            // the rows'
array<vec3> HALO;              // the glow, column by column
array<int> COLUMNS;

array<vec3> halo_column(int c) {
	array<vec3> wide;
	array<vec3> tight;
	for (int row = 0; row < ROWS; ++row) {
		wide.push(BRIGHT[row * 2 * COLS + c]);
		tight.push(BRIGHT[(row * 2 + 1) * COLS + c]);
	}
	int r = ROWS / 11 + 1;
	auto result = blur(blur(blur(wide, r), r), r);
	tight = blur(tight, 1);
	for (int row = 0; row < ROWS; ++row) { result[row] += tight[row] * 0.35; }
	return result;
}

// Sixteen of the 256 colours for each of one red's 32 x 32 colours: each is the nearest to what the ones before it have
// left over. What is left is counted in light (a byte squared), because that is what the eye adds up.
void mix_row(array<int>& part) {
	int red = part[0];
	array<int> levels = [0, 95, 135, 175, 215, 255];
	array<float> light;
	light.resize(16);
	for (int gb = 0; gb < 1024; ++gb) {
		float r = red * 8.226;
		float g = (gb >> 5) * 8.226;
		float b = (gb & 31) * 8.226;
		float wr = r * r;
		float wg = g * g;
		float wb = b * b;
		float er = 0.0;
		float eg = 0.0;
		float eb = 0.0;
		int o = gb * 16;
		for (int i = 0; i < 16; ++i) {
			float tr = wr + er * 0.9;
			float tg = wg + eg * 0.9;
			float tb = wb + eb * 0.9;
			tr = tr > 0.0 ? math::sqrt(tr) : 0.0;
			tg = tg > 0.0 ? math::sqrt(tg) : 0.0;
			tb = tb > 0.0 ? math::sqrt(tb) : 0.0;
			int cr = tr < 47.5 ? 0 : (tr > 235.0 ? 5 : cast<int>((tr - 35.0) / 40.0));
			int cg = tg < 47.5 ? 0 : (tg > 235.0 ? 5 : cast<int>((tg - 35.0) / 40.0));
			int cb = tb < 47.5 ? 0 : (tb > 235.0 ? 5 : cast<int>((tb - 35.0) / 40.0));
			cr = cr == 0 && tr >= 47.5 ? 1 : cr;
			cg = cg == 0 && tg >= 47.5 ? 1 : cg;
			cb = cb == 0 && tb >= 47.5 ? 1 : cb;
			float pr = levels[cr];
			float pg = levels[cg];
			float pb = levels[cb];
			float off = (pr - tr) * (pr - tr) * 3.0 + (pg - tg) * (pg - tg) * 4.0 + (pb - tb) * (pb - tb) * 2.0;
			int index = 16 + cr * 36 + cg * 6 + cb;
			int step = cast<int>(((tr * 3.0 + tg * 4.0 + tb * 2.0) / 9.0 - 3.0) / 10.0);
			step = step < 0 ? 0 : (step > 23 ? 23 : step);
			float grey = 8.0 + step * 10.0;
			if ((grey - tr) * (grey - tr) * 3.0 + (grey - tg) * (grey - tg) * 4.0 + (grey - tb) * (grey - tb) * 2.0 < off) {
				index = 232 + step;
				pr = grey;
				pg = grey;
				pb = grey;
			}
			er += wr - pr * pr;
			eg += wg - pg * pg;
			eb += wb - pb * pb;
			// into its place, dark to light
			float y = pr * pr * 0.21 + pg * pg * 0.72 + pb * pb * 0.07;
			int k = i;
			while (k > 0 && light[k - 1] > y) {
				light[k] = light[k - 1];
				part[o + k] = part[o + k - 1];
				--k;
			}
			light[k] = y;
			part[o + k] = index;
		}
	}
}

void bake_mix() {
	array<array<int>> parts;
	for (int r = 0; r < 32; ++r) {
		array<int> part;
		part.resize(1024 * 16);
		part[0] = r;
		parts.push(part);
	}
	parallel_for (auto& part : parts) { mix_row(part); }
	for (const auto& part : parts) { MIX.append(part); }
}

// a colour escape for a byte a channel, in the terminal's own terms; `dot` is one of 16 thresholds
string paint_code(bool back, int r, int g, int b, int dot) {
	if (TRUE_COLOR) { return (back ? BG : FG) + NUM[r] + ";" + NUM[g] + ";" + NUM[b] + "m"; }
	int at = (r * 31 + 127) / 255 * 1024 + (g * 31 + 127) / 255 * 32 + (b * 31 + 127) / 255;
	return (back ? "\x1b[48;5;" : "\x1b[38;5;") + NUM[MIX[at * 16 + dot]] + "m";
}

string develop_row(array<float> s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	int cols = w / 2;
	int rows = ROWS;
	float gain = EXPOSURE * FADE;
	float gr = gain * TINT[0];
	float gg = gain * TINT[1];
	float gb = gain * TINT[2];
	float glow = GLOW;
	float wash = WASH;
	int cell0 = row * cols;
	int above = math::max(row - 1, 0);
	int below = math::min(row + 1, rows - 1);
	bool text = TXT_USED;
	bool exact = TRUE_COLOR;
	Blocks blocks = BLOCKS;
	string result = "";
	int fg = -1;
	int bg = -1;
	array<float> lr = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
	array<float> lg = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
	array<float> lb = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
	array<float> ll = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
	// how much of this row the letterbox covers
	float edge = BARS - (row < rows - 1 - row ? row : rows - 1 - row);
	float whole = SATURATION;
	float inks = INKS;
	bool ringed = RING_R >= 0.0;
	float ring_y = 1.0 - (row + 0.5) * 2.0 / rows - RING_V;
	float pane = PANE_K > 0.0 && row >= PANE[1] && row < PANE[3] ? PANE_K : 0.0;
	for (int c = 0; c < cols; ++c) {
		int cl = c > 0 ? c - 1 : c;
		int cr = c + 1 < cols ? c + 1 : c;
		vec3 halo = HALO[c * rows + row] * glow;
		vec3 across = (HALO[cr * rows + row] - HALO[cl * rows + row]) * 0.125 * glow;
		vec3 down = (HALO[c * rows + below] - HALO[c * rows + above]) * 0.1666 * glow;
		float lmin = 1000.0;
		float lmax = -1.0;
		int apart = SPLIT == 0.0 ? 0 : cast<int>(SPLIT * (c * 2.0 / cols - 1.0) + 100.5) - 100;
		if (c * 2 + apart < 0 || c * 2 - apart < 0 || c * 2 + apart > w - 2 || c * 2 - apart > w - 2) { apart = 0; }
		apart *= 3;
		float full = whole;
		float crest = 0.0;
		if (ringed) {
			float ring_x = (c + 0.5 - cols * 0.5) / rows - RING_U;
			float past = RING_R - math::sqrt(ring_x * ring_x + ring_y * ring_y);
			full = past <= 0.0 ? whole : (past > 0.12 ? 1.0 : whole + (1.0 - whole) * past * 8.333);
			crest = past > -0.05 && past < 0.35 ? (past < 0.0 ? past * 20.0 + 1.0 : (0.35 - past) * 2.857) : 0.0;
			crest = crest * crest * RING_LIGHT;
		}
		float glass = pane > 0.0 && c >= PANE[0] && c < PANE[2] ? pane : 0.0;
		for (int i = 0; i < 6; ++i) {
			int line = i / 2;
			int side = i - line * 2;
			int at = (line * w + c * 2 + side) * 3;
			float sx = side * 2.0 - 1.0;
			float sy = line - 1.0;
			float r = (s[at + apart] + halo.x + across.x * sx + down.x * sy) * gr;
			float g = (s[at + 1] + halo.y + across.y * sx + down.y * sy) * gg;
			float b = (s[at + 2 - apart] + halo.z + across.z * sx + down.z * sy) * gb;
			if (full != 1.0) {
				// without vibrancy there are two inks, amber and steel
				float grey = r * 0.30 + g * 0.59 + b * 0.11;
				float warm = (r - b) * 0.5 * inks;
				float two = grey * (0.95 + 0.05 * (1.0 - inks)) + warm;
				r = two + (r - two) * full;
				two = grey * 0.96 - warm * 0.14;
				g = two + (g - two) * full;
				two = grey * 1.12 - warm * 1.25;
				b = two + (b - two) * full;
			}
			if (crest > 0.0) {
				r += (r * 1.5 + 0.5) * crest;
				g += (g * 1.5 + 0.4) * crest;
				b += (b * 1.5 + 0.3) * crest;
			}
			if (wash > 0.0) {
				float white = wash * wash * wash * 6.0;
				r += (1.35 - r) * wash + white;
				g += (1.20 - g) * wash + white * 0.93;
				b += (1.12 - b) * wash + white * 0.88;
			}
			if (glass > 0.0) {
				// what is behind the pane is dim, and nothing in it is bright enough to hide a letter
				float dim = 0.22 / (1.0 + (r + g + b) * 1.6);
				dim = 1.0 + (dim - 1.0) * glass;
				r = r * dim + 0.008 * glass;
				g = g * dim + 0.011 * glass;
				b = b * dim + 0.020 * glass;
			}
			r = r < 0.0 ? 0.0 : r;
			g = g < 0.0 ? 0.0 : g;
			b = b < 0.0 ? 0.0 : b;
			// what is far too bright for one colour leans to white, as film does
			float hot = (r + g + b) * 0.06;
			r = r + hot * (g + b) * 0.12;
			g = g + hot * (r + b) * 0.12;
			b = b + hot * (r + g) * 0.12;
			// a filmic shoulder with a soft toe, then the display's curve
			r = math::sqrt(r * (r + 0.02) / (r * (r + 0.62) + 0.14));
			g = math::sqrt(g * (g + 0.02) / (g * (g + 0.62) + 0.14));
			b = math::sqrt(b * (b + 0.02) / (b * (b + 0.62) + 0.14));
			float l = r * 0.3 + g * 0.59 + b * 0.11;
			lr[i] = r;
			lg[i] = g;
			lb[i] = b;
			ll[i] = l;
			lmin = l < lmin ? l : lmin;
			lmax = l > lmax ? l : lmax;
		}
		bool lettered = text && TXT[cell0 + c] != 0;
		if (blocks != Blocks::SEXTANTS && !lettered) {
			// the middle line belongs half to what is over it and half to what is under it
			for (int side = 0; side < 2; ++side) {
				lr[side] = (lr[side] * 2.0 + lr[side + 2]) * 0.33333;
				lg[side] = (lg[side] * 2.0 + lg[side + 2]) * 0.33333;
				lb[side] = (lb[side] * 2.0 + lb[side + 2]) * 0.33333;
				lr[side + 4] = (lr[side + 4] * 2.0 + lr[side + 2]) * 0.33333;
				lg[side + 4] = (lg[side + 4] * 2.0 + lg[side + 2]) * 0.33333;
				lb[side + 4] = (lb[side + 4] * 2.0 + lb[side + 2]) * 0.33333;
			}
			if (blocks == Blocks::HALVES) {
				for (int half = 0; half < 6; half += 4) {
					lr[half] = (lr[half] + lr[half + 1]) * 0.5;
					lg[half] = (lg[half] + lg[half + 1]) * 0.5;
					lb[half] = (lb[half] + lb[half + 1]) * 0.5;
					lr[half + 1] = lr[half];
					lg[half + 1] = lg[half];
					lb[half + 1] = lb[half];
				}
			}
			lmin = 1000.0;
			lmax = -1.0;
			for (int i = 0; i < 6; ++i) {
				if (i == 2 || i == 3) { continue; }
				ll[i] = lr[i] * 0.3 + lg[i] * 0.59 + lb[i] * 0.11;
				lmin = ll[i] < lmin ? ll[i] : lmin;
				lmax = ll[i] > lmax ? ll[i] : lmax;
			}
		}
		int bits = 0;
		float ar = 0.0;
		float ag = 0.0;
		float ab = 0.0;
		float br = 0.0;
		float bg2 = 0.0;
		float bb = 0.0;
		int na = 0;
		int nb = 0;
		float split = lmax - lmin > 0.018 ? (lmin + lmax) * 0.5 : 1000.0;
		for (int i = 0; i < 6; ++i) {
			if (blocks != Blocks::SEXTANTS && (i == 2 || i == 3) && !lettered) { continue; }
			if (ll[i] > split) {
				bits += 1 << i;
				ar += lr[i];
				ag += lg[i];
				ab += lb[i];
				na += 1;
			} else {
				br += lr[i];
				bg2 += lg[i];
				bb += lb[i];
				nb += 1;
			}
		}
		int dot = cast<int>(BAYER[(row & 3) * 4 + (c & 3)]);
		float dither = (dot + 0.5) * 0.0625;
		float shade = edge <= 0.0 ? 255.0 : (edge >= 1.0 ? 0.0 : 255.0 * (1.0 - edge));
		float kb = shade / nb;
		int ibr = cast<int>(br * kb + dither);
		int ibg = cast<int>(bg2 * kb + dither);
		int ibb = cast<int>(bb * kb + dither);
		ibr = ibr > 255 ? 255 : ibr;
		ibg = ibg > 255 ? 255 : ibg;
		ibb = ibb > 255 ? 255 : ibb;
		int cbg = ibr * 65536 + ibg * 256 + ibb;
		if (lettered) {
			// a letter stands on the mean of what is behind it, but for a single star
			if (na != 1) {
				float ka = shade / 6.0;
				ibr = cast<int>((ar + br) * ka);
				ibg = cast<int>((ag + bg2) * ka);
				ibb = cast<int>((ab + bb) * ka);
			}
			int ink = TXT_RGB[cell0 + c];
			if (ink > 0xFFFFFF) {
				float k = (ink >> 24) / 255.0;
				ink = cast<int>(((ink >> 16) & 255) * (1.0 - k) + (ibr > 255 ? 255 : ibr) * k) * 65536
					+ cast<int>(((ink >> 8) & 255) * (1.0 - k) + (ibg > 255 ? 255 : ibg) * k) * 256
					+ cast<int>((ink & 255) * (1.0 - k) + (ibb > 255 ? 255 : ibb) * k);
			}
			result += paint_code(true, ibr > 255 ? 255 : ibr, ibg > 255 ? 255 : ibg, ibb > 255 ? 255 : ibb, dot) + paint_code(false, ink >> 16, (ink >> 8) & 255, ink & 255, 8) + utf8(TXT[cell0 + c]);
			fg = -1;
			bg = -1;
			continue;
		}
		if (cbg != bg) {
			result += exact ? BG + NUM[ibr] + ";" + NUM[ibg] + ";" + NUM[ibb] + "m" : paint_code(true, ibr, ibg, ibb, dot);
			// in the cube the next cell's threshold is another, so its colour has to be asked for again
			bg = exact ? cbg : -1;
		}
		if (na == 0) {
			if (exact) {
				result += " ";
				continue;
			}
			// a flat cell mixes two of its sixteen, one from either end, as a checker
			result += paint_code(false, ibr, ibg, ibb, 15 - dot);
			fg = -1;
			// the thresholds' own turns from cell to cell are in it: together they make one checker of the whole picture
			int turn = blocks == Blocks::SEXTANTS ? c : (blocks == Blocks::HALVES ? row : row + c);
			result += blocks == Blocks::SEXTANTS ? SEXT[(turn & 1) == 1 ? 38 : 25] : QUAD[blocks == Blocks::HALVES ? ((turn & 1) == 1 ? 12 : 3) : ((turn & 1) == 1 ? 6 : 9)];
			continue;
		}
		float ka = shade / na;
		int iar = cast<int>(ar * ka + dither);
		int iag = cast<int>(ag * ka + dither);
		int iab = cast<int>(ab * ka + dither);
		iar = iar > 255 ? 255 : iar;
		iag = iag > 255 ? 255 : iag;
		iab = iab > 255 ? 255 : iab;
		int cfg = iar * 65536 + iag * 256 + iab;
		if (cfg != fg) {
			result += exact ? FG + NUM[iar] + ";" + NUM[iag] + ";" + NUM[iab] + "m" : paint_code(false, iar, iag, iab, 15 - dot);
			fg = exact ? cfg : -1;
		}
		result += blocks == Blocks::SEXTANTS ? SEXT[bits] : QUAD[(bits & 3) + ((bits >> 2) & 12)];
	}
	return result + "\x1b[0m";
}

array<string> develop() {
	if (!TRUE_COLOR && MIX.size() == 0) { bake_mix(); }
	BRIGHT = [];
	auto rows = parallel_transform(STRIPS, bright_row);
	for (const auto& r : rows) { BRIGHT.append(r); }
	if (COLUMNS.size() != COLS) {
		COLUMNS = [];
		for (int c = 0; c < COLS; ++c) { COLUMNS.push(c); }
	}
	auto columns = parallel_transform(COLUMNS, halo_column);
	HALO = [];
	for (const auto& column : columns) { HALO.append(column); }
	return parallel_transform(STRIPS, develop_row);
}
