// Shared by the shots: noise, easing, the font of the walls and the font of the light.

using math::vec4;

float clamp01(float v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
float smooth(float a, float b, float v) {
	float t = (v - a) / (b - a);
	t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
	return t * t * (3.0 - 2.0 * t);
}
float mixf(float a, float b, float t) { return a + (b - a) * t; }
float fract(float v) { return v - math::floor(v); }
float falloff(float x) { return math::exp(0.0 - x); }

// a number of its own for every integer, 0 to 1
float hash1(int n) {
	int h = (n * 374761393 + 668265263) & 0xFFFFFFFF;
	h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF;
	return ((h ^ (h >> 16)) & 0xFFFFFF) / 16777216.0;
}
float hash2(int x, int y) { return hash1((x * 73856093 ^ y * 19349663) & 0xFFFFFFFF); }

// tiling value noise, baked once: 256 x 256, five octaves
array<float> NOISE;
array<vec4> NOISE_FIELD;       // for each point of it: the noise, how much more it is a step to the right, a step down, and both
array<float> noise_line(int y) {
	array<float> result;
	result.resize(256);
	for (int x = 0; x < 256; ++x) {
		float sum = 0.0;
		float amp = 0.5;
		int cells = 8;
		for (int o = 0; o < 5; ++o) {
			int size = 256 / cells;
			int cx = x / size;
			int cy = y / size;
			float fx = (x - cx * size) * 1.0 / size;
			float fy = (y - cy * size) * 1.0 / size;
			fx = fx * fx * fx * (fx * (fx * 6.0 - 15.0) + 10.0);
			fy = fy * fy * fy * (fy * (fy * 6.0 - 15.0) + 10.0);
			int nx = (cx + 1) % cells;
			int ny = (cy + 1) % cells;
			float a = hash2(cx + o * 97, cy + o * 57);
			float b = hash2(nx + o * 97, cy + o * 57);
			float c = hash2(cx + o * 97, ny + o * 57);
			float d = hash2(nx + o * 97, ny + o * 57);
			sum += amp * (a + (b - a) * fx + (c - a + (a - b - c + d) * fx) * fy);
			amp *= 0.5;
			cells *= 2;
		}
		result[x] = sum / 0.96875;
	}
	return result;
}

// the baked noise at any point, bilinear; one tile is 256 units
float noise(float x, float y) {
	float fx = math::floor(x);
	float fy = math::floor(y);
	vec4 field = NOISE_FIELD[(cast<int>(fy) & 255) * 256 + (cast<int>(fx) & 255)];
	fx = x - fx;
	return field.x + field.y * fx + (field.z + field.w * fx) * (y - fy);
}

void bake_noise() {
	array<int> lines;
	for (int y = 0; y < 256; ++y) { lines.push(y); }
	auto rows = parallel_transform(lines, noise_line);
	NOISE = [];
	for (const auto& r : rows) { NOISE.append(r); }
	NOISE_FIELD = [];
	for (int y = 0; y < 256; ++y) {
		for (int x = 0; x < 256; ++x) {
			float here = NOISE[y * 256 + x];
			float right = NOISE[y * 256 + (x + 1 & 255)] - here;
			float below = NOISE[(y + 1 & 255) * 256 + x] - here;
			NOISE_FIELD.push(vec4(here, right, below, NOISE[(y + 1 & 255) * 256 + (x + 1 & 255)] - here - right - below));
		}
	}
}

// ------------------------------------------------- the font of the walls ---
// 5 x 7 dots a glyph, five columns of hex, the low bit on top; space to tilde

string FONT_HEX = "0000000000" + "00005F0000" + "0007000700" + "147F147F14" + "242A7F2A12" + "2313086462" + "3649562050" + "0008070300"
	+ "001C224100" + "0041221C00" + "2A1C7F1C2A" + "08083E0808" + "0080703000" + "0808080808" + "0000606000" + "2010080402"
	+ "3E5149453E" + "00427F4000" + "7249494946" + "2141494D33" + "1814127F10" + "2745454539" + "3C4A494931" + "4121110907"
	+ "3649494936" + "464949291E" + "0000140000" + "0040340000" + "0008142241" + "1414141414" + "0041221408" + "0201590906"
	+ "3E415D594E" + "7C1211127C" + "7F49494936" + "3E41414122" + "7F4141413E" + "7F49494941" + "7F09090901" + "3E41415173"
	+ "7F0808087F" + "00417F4100" + "2040413F01" + "7F08142241" + "7F40404040" + "7F021C027F" + "7F0408107F" + "3E4141413E"
	+ "7F09090906" + "3E4151215E" + "7F09192946" + "2649494932" + "03017F0103" + "3F4040403F" + "1F2040201F" + "3F4038403F"
	+ "6314081463" + "0304780403" + "6159494D43" + "007F414141" + "0204081020" + "004141417F" + "0402010204" + "4040404040"
	+ "0003070800" + "2054547840" + "7F28444438" + "3844444428" + "384444287F" + "3854545418" + "00087E0902" + "18A4A49C78"
	+ "7F08040478" + "00447D4000" + "2040403D00" + "7F10284400" + "00417F4000" + "7C04780478" + "7C08040478" + "3844444438"
	+ "FC18242418" + "18242418FC" + "7C08040408" + "4854545424" + "04043F4424" + "3C4040207C" + "1C2040201C" + "3C4030403C"
	+ "4428102844" + "4C9090907C" + "4464544C44" + "0008364100" + "0000770000" + "0041360800" + "0201020402";
array<int> FONT;               // 95 glyphs x 5 columns

int hex_digit(char c) { return c >= 'A' ? c - 'A' + 10 : c - '0'; }
void bake_font() {
	FONT = [];
	for (int i = 0; i + 1 < FONT_HEX.size(); i += 2) { FONT.push(hex_digit(FONT_HEX[i]) * 16 + hex_digit(FONT_HEX[i + 1])); }
}

// ------------------------------------------------- the font of the light ---
// letters drawn with a round pen: how far a point is from the middle of the stroke. The baseline is at 0, the small
// letters stand 0.84 high, the tall ones 1.5


float seg(float x, float y, float ax, float ay, float bx, float by) {
	float dx = bx - ax;
	float dy = by - ay;
	float t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy + 0.000001);
	t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
	return math::hypot(x - ax - dx * t, y - ay - dy * t);
}
// part of a ring: from angle a0 counterclockwise by `sweep` radians
float arc(float x, float y, float cx, float cy, float r, float a0, float sweep) {
	float a = math::atan2(y - cy, x - cx) - a0;
	while (a < 0.0) { a += math::tau; }
	while (a > math::tau) { a -= math::tau; }
	if (a <= sweep) { return math::abs(math::hypot(x - cx, y - cy) - r); }
	float d0 = math::hypot(x - cx - r * math::cos(a0), y - cy - r * math::sin(a0));
	float d1 = math::hypot(x - cx - r * math::cos(a0 + sweep), y - cy - r * math::sin(a0 + sweep));
	return d0 < d1 ? d0 : d1;
}
float ring(float x, float y, float cx, float cy, float rx, float ry) {
	float k = math::hypot((x - cx) / rx, (y - cy) / ry);
	return math::abs(k - 1.0) * (rx < ry ? rx : ry);
}
float near(float a, float b) { return a < b ? a : b; }

float pen_distance(char c, float x, float y) {
	float p = math::pi;
	switch (c) {
		case 'a': return near(arc(x, y, 0.52, 0.42, 0.42, 0.0, p * 2.0), seg(x, y, 0.94, 0.0, 0.94, 0.84));
		case 'b': return near(arc(x, y, 0.56, 0.42, 0.42, 0.0, p * 2.0), seg(x, y, 0.14, 0.0, 0.14, 1.5));
		case 'c': return arc(x, y, 0.58, 0.42, 0.42, p * 0.27, p * 1.46);
		case 'd': return near(arc(x, y, 0.52, 0.42, 0.42, 0.0, p * 2.0), seg(x, y, 0.94, 0.0, 0.94, 1.5));
		case 'e': return near(arc(x, y, 0.56, 0.42, 0.42, 0.0, p * 1.75), seg(x, y, 0.16, 0.42, 0.97, 0.42));
		case 'f': return near(near(seg(x, y, 0.45, 0.0, 0.45, 1.2), arc(x, y, 0.75, 1.2, 0.3, p * 0.4, p * 0.6)), seg(x, y, 0.15, 0.82, 0.85, 0.82));
		case 'g': return near(near(arc(x, y, 0.52, 0.42, 0.42, 0.0, p * 2.0), seg(x, y, 0.94, -0.12, 0.94, 0.84)), arc(x, y, 0.56, -0.12, 0.38, p * 1.2, p * 0.8));
		case 'h': return near(near(seg(x, y, 0.16, 0.0, 0.16, 1.5), arc(x, y, 0.54, 0.46, 0.38, 0.0, p)), seg(x, y, 0.92, 0.0, 0.92, 0.46));
		case 'i': return near(seg(x, y, 0.56, 0.0, 0.56, 0.84), seg(x, y, 0.56, 1.27, 0.56, 1.28));
		case 'j': return near(near(seg(x, y, 0.68, -0.1, 0.68, 0.84), arc(x, y, 0.36, -0.1, 0.32, p * 1.3, p * 0.7)), seg(x, y, 0.68, 1.27, 0.68, 1.28));
		case 'k': return near(near(seg(x, y, 0.2, 0.0, 0.2, 1.5), seg(x, y, 0.2, 0.34, 0.86, 0.84)), seg(x, y, 0.46, 0.52, 0.92, 0.0));
		case 'l': return seg(x, y, 0.56, 0.0, 0.56, 1.5);
		case 'm': return near(near(near(seg(x, y, 0.10, 0.0, 0.10, 0.84), arc(x, y, 0.325, 0.61, 0.225, 0.0, p)), seg(x, y, 0.55, 0.0, 0.55, 0.61)), near(arc(x, y, 0.775, 0.61, 0.225, 0.0, p), seg(x, y, 1.0, 0.0, 1.0, 0.61)));
		case 'n': return near(near(seg(x, y, 0.16, 0.0, 0.16, 0.84), arc(x, y, 0.54, 0.46, 0.38, 0.0, p)), seg(x, y, 0.92, 0.0, 0.92, 0.46));
		case 'o': return arc(x, y, 0.55, 0.42, 0.42, 0.0, p * 2.0);
		case 'p': return near(arc(x, y, 0.56, 0.42, 0.42, 0.0, p * 2.0), seg(x, y, 0.14, -0.5, 0.14, 0.84));
		case 'r': return near(seg(x, y, 0.3, 0.0, 0.3, 0.84), arc(x, y, 0.68, 0.46, 0.38, p * 0.35, p * 0.65));
		case 's': return near(arc(x, y, 0.55, 0.63, 0.22, p * 0.15, p * 1.35), arc(x, y, 0.55, 0.2, 0.22, p * 1.15, p * 1.35));
		case 't': return near(near(seg(x, y, 0.45, 0.25, 0.45, 1.25), arc(x, y, 0.73, 0.25, 0.28, p, p * 0.6)), seg(x, y, 0.15, 0.84, 0.85, 0.84));
		case 'u': return near(near(seg(x, y, 0.92, 0.0, 0.92, 0.84), arc(x, y, 0.54, 0.38, 0.38, p, p)), seg(x, y, 0.16, 0.38, 0.16, 0.84));
		case 'v': return near(seg(x, y, 0.15, 0.84, 0.55, 0.0), seg(x, y, 0.95, 0.84, 0.55, 0.0));
		case 'w': return near(near(seg(x, y, 0.10, 0.84, 0.30, 0.0), seg(x, y, 0.30, 0.0, 0.55, 0.7)), near(seg(x, y, 0.55, 0.7, 0.80, 0.0), seg(x, y, 0.80, 0.0, 1.0, 0.84)));
		case 'x': return near(seg(x, y, 0.18, 0.84, 0.92, 0.0), seg(x, y, 0.92, 0.84, 0.18, 0.0));
		case 'y': return near(seg(x, y, 0.16, 0.84, 0.55, 0.0), seg(x, y, 0.94, 0.84, 0.34, -0.45));
		case 'z': return near(near(seg(x, y, 0.20, 0.84, 0.90, 0.84), seg(x, y, 0.90, 0.84, 0.20, 0.0)), seg(x, y, 0.20, 0.0, 0.90, 0.0));
		case '0': return ring(x, y, 0.55, 0.72, 0.42, 0.72);
		case '1': return near(seg(x, y, 0.6, 0.0, 0.6, 1.44), seg(x, y, 0.6, 1.44, 0.26, 1.16));
		case '3': return near(arc(x, y, 0.52, 1.09, 0.35, p * 1.5, p * 1.35), arc(x, y, 0.52, 0.37, 0.37, p * 1.15, p * 1.35));
		case '7': return near(seg(x, y, 0.17, 1.44, 0.93, 1.44), seg(x, y, 0.93, 1.44, 0.42, 0.0));
		case '8': return near(arc(x, y, 0.55, 1.09, 0.34, 0.0, p * 2.0), arc(x, y, 0.55, 0.38, 0.38, 0.0, p * 2.0));
		case 'H': return near(near(seg(x, y, 0.16, 0.0, 0.16, 1.46), seg(x, y, 0.94, 0.0, 0.94, 1.46)), seg(x, y, 0.16, 0.76, 0.94, 0.76));
		case 'J': return near(seg(x, y, 0.80, 0.40, 0.80, 1.46), arc(x, y, 0.46, 0.40, 0.34, p * 1.05, p * 0.95));
		case 'P': return near(near(seg(x, y, 0.2, 0.0, 0.2, 1.46), arc(x, y, 0.56, 1.10, 0.36, p * 1.5, p)), near(seg(x, y, 0.2, 1.46, 0.56, 1.46), seg(x, y, 0.2, 0.74, 0.56, 0.74)));
		case 'S': return near(arc(x, y, 0.55, 1.09, 0.36, p * 0.18, p * 1.32), arc(x, y, 0.55, 0.36, 0.37, p * 1.18, p * 1.32));
		case 'W': return near(near(seg(x, y, 0.08, 1.46, 0.30, 0.0), seg(x, y, 0.30, 0.0, 0.55, 1.1)), near(seg(x, y, 0.55, 1.1, 0.80, 0.0), seg(x, y, 0.80, 0.0, 1.02, 1.46)));
		case '"': return near(seg(x, y, 0.38, 1.46, 0.38, 1.14), seg(x, y, 0.72, 1.46, 0.72, 1.14));
		case '.': return seg(x, y, 0.55, 0.0, 0.55, 0.01);
		case '(': return arc(x, y, 1.25, 0.6, 0.95, p * 0.72, p * 0.56);
		case ')': return arc(x, y, -0.15, 0.6, 0.95, p * 1.72, p * 0.56);
		case '{': return near(near(arc(x, y, 0.85, 1.25, 0.25, p * 0.5, p * 0.5), seg(x, y, 0.6, 1.25, 0.6, 0.8)), near(near(seg(x, y, 0.6, 0.8, 0.36, 0.6), seg(x, y, 0.36, 0.6, 0.6, 0.4)), near(seg(x, y, 0.6, 0.4, 0.6, -0.05), arc(x, y, 0.85, -0.05, 0.25, p, p * 0.5))));
		case '}': return near(near(arc(x, y, 0.25, 1.25, 0.25, 0.0, p * 0.5), seg(x, y, 0.5, 1.25, 0.5, 0.8)), near(near(seg(x, y, 0.5, 0.8, 0.74, 0.6), seg(x, y, 0.74, 0.6, 0.5, 0.4)), near(seg(x, y, 0.5, 0.4, 0.5, -0.05), arc(x, y, 0.25, -0.05, 0.25, p * 1.5, p * 0.5))));
		case ';': return near(seg(x, y, 0.55, 0.6, 0.55, 0.61), seg(x, y, 0.55, 0.0, 0.42, -0.3));
		case '>': return near(seg(x, y, 0.25, 0.95, 0.85, 0.5), seg(x, y, 0.85, 0.5, 0.25, 0.05));
		case ',': return seg(x, y, 0.55, 0.0, 0.42, -0.3);
		case ':': return near(seg(x, y, 0.55, 0.65, 0.55, 0.66), seg(x, y, 0.55, 0.1, 0.55, 0.11));
		case '=': return near(seg(x, y, 0.2, 0.66, 0.9, 0.66), seg(x, y, 0.2, 0.3, 0.9, 0.3));
		case '/': return seg(x, y, 0.22, -0.1, 0.88, 1.4);
		case '_': return seg(x, y, 0.1, -0.15, 1.0, -0.15);
		case '-': return seg(x, y, 0.25, 0.5, 0.85, 0.5);
		default: return 1.0;
	}
}

// lines of text as one picture of distances: 24 dots a unit, 1.1 units a letter, each from 0.3 under its baseline to 1.9
// over it, which is a terminal's cell. Every dot knows its neighbours' strokes, so a ray can cross it in long steps; of
// several lines, the first comes again under the last
int ART_DOTS = 24;
int ART_H = 53;
float ART_LEAD = 53.0 / 24.0;  // from a line to the next
array<string> ART_TEXT;
array<float> art_line(int row) {
	int lines = ART_TEXT.size();
	int longest = 0;
	for (const string& line : ART_TEXT) { longest = math::max(longest, line.size()); }
	int w = cast<int>(longest * 1.1 * ART_DOTS);
	array<float> result;
	result.resize(w);
	float y = 1.9 - (row % ART_H + 0.5) / ART_DOTS;
	int first = lines > 1 && y > 0.6 ? -1 : 0;
	int last = lines > 1 && y < 0.6 ? 1 : 0;
	for (int i = 0; i < w; ++i) {
		float x = (i + 0.5) / ART_DOTS;
		int k = cast<int>(x / 1.1);
		float d = 1.2;
		for (int l = first; l <= last; ++l) {
			const string& text = ART_TEXT[(row / ART_H + l + lines) % lines];
			for (int j = k - 1; j <= k + 1; ++j) {
				if (j < 0 || j >= text.size() || text[j] == ' ') { continue; }
				float e = pen_distance(text[j], x - j * 1.1, y + l * ART_LEAD);
				d = e < d ? e : d;
			}
		}
		result[i] = d - 0.13;
	}
	return result;
}

array<float> bake_lines(array<string> text) {
	ART_TEXT = text;
	array<int> rows;
	for (int y = 0; y < ART_H * text.size(); ++y) { rows.push(y); }
	auto baked = parallel_transform(rows, art_line);
	array<float> result;
	for (const auto& r : baked) { result.append(r); }
	return result;
}
