// 17  THE NAME. The point lets go of everything it took. The lights fly out, turn, and find their places; then the lamp
// goes behind them and shines through, each letter a pane of its own colour, and the beams stand in the air.

array<float> NAME_ART;
array<float> NAME_DOTS;        // places in the letters, x and y
string NAME = "JaiScript";
float NAME_MX = 4.95;          // the middle of the word
float NAME_MY = 0.70;
float NM_LX = 0.0;             // the lamp, behind it
float NM_LY = 0.0;
float NM_LZ = 2.0;
float NM_BEAM = 0.0;           // how strong the beams are
float NM_FACE = 0.0;           // and the letters
float NM_T = 0.0;
float NM_BEAT = 0.0;
float NM_WAVE = -10.0;         // light that runs through the word
float NM_RING = -1.0;          // the shell of the burst ...
float NM_RAYS = 0.0;           // ... and the rays from its middle
float NM_SKY = 0.0;
float NM_STARS = 0.0;
float NM_DEEP = 0.0;           // how far out in space it is
float NM_FLOOR = 1.0;          // how much of the word the floor shows

void bake_name() {
	NAME_ART = bake_lines([NAME]);
	NAME_DOTS = [];
	int w = NAME_ART.size() / ART_H;
	for (int y = 0; y < ART_H; ++y) {
		for (int x = 0; x < w; ++x) {
			if (NAME_ART[y * w + x] < -0.01) {
				NAME_DOTS.push((x + 0.5) / ART_DOTS - NAME_MX);
				NAME_DOTS.push(1.9 - (y + 0.5) / ART_DOTS - NAME_MY);
			}
		}
	}
}

void name_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float ex = EYE_X;
	float ey = EYE_Y;
	float ez = EYE_Z;
	float lx = NM_LX;
	float ly = NM_LY;
	float lz = NM_LZ;
	float beam = NM_BEAM;
	float face = NM_FACE;
	float beat = NM_BEAT;
	int art_w = NAME_ART.size() / ART_H;
	float floor_y = -1.55;
	float turn = NM_T * 0.35;
	float ground = NM_FLOOR;
	float deep = NM_DEEP;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
		for (int x = 0; x < w; ++x) {
			float u = (x + 0.5 - w * 0.5) * px;
			float dx = EYE[0] * u + EYE[3] * v + EYE[6];
			float dy = EYE[1] * u + EYE[4] * v + EYE[7];
			float dz = EYE[2] * u + EYE[5] * v + EYE[8];
			float il = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
			dx *= il;
			dy *= il;
			dz *= il;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float t = dz > 0.02 ? (0.0 - ez) / dz : 1000.0;
			float px0 = ex;
			float py0 = ey;
			float keep = 1.0;
			float t_floor = dy < -0.001 && ground > 0.0 ? (floor_y - ey) / dy : 1000.0;
			// the sky behind: a slow glow in the word's own colours, and stars
			if (NM_SKY > 0.0) {
				float sy = dy < 0.0 ? 0.0 - dy : dy;
				float cloud = noise(dx * 60.0 + 30.0 + NM_T * 1.2, sy * 60.0) * noise(dx * 110.0 - NM_T * 2.0, sy * 90.0 + 50.0);
				float hue = dx * 2.4 + turn;
				float a = NM_SKY * cloud * (t_floor < 900.0 ? 0.42 - 0.28 * ground : 0.42) * (1.0 + 0.4 * beat);
				float sr = 0.55 + 0.45 * math::cos(hue);
				float sg = 0.42 + 0.40 * math::cos(hue + 2.1);
				float sb = 0.80 + 0.30 * math::cos(hue + 4.2);
				if (deep > 0.0) {
					// out there it is violet, blue and sea green, in fewer and brighter clouds
					a *= 1.0 + deep * (cloud * 3.4 - 1.25);
					sr += (0.30 + 0.32 * math::cos(hue) - sr) * deep;
					sg += (0.20 + 0.22 * math::cos(hue + 2.6) - sg) * deep;
					sb += (0.86 + 0.22 * math::cos(hue + 4.2) - sb) * deep;
				}
				r += a * sr;
				g += a * sg;
				b += a * sb;
				float star = noise(dx * 1900.0, sy * 1900.0);
				if (star > 0.80) {
					star = (star - 0.80) * 9.0 * NM_STARS * (t_floor > 900.0 ? 1.0 : 1.0 - ground);
					r += star;
					g += star;
					b += star * 1.2;
				}
			}
			if (t_floor < t) {
				// a floor like black glass: the word once more, upside down
				keep = 0.34 * ground;
				px0 = ex;
				py0 = 2.0 * floor_y - ey;
				dy = 0.0 - dy;
			}
			if (t < 900.0 && t > 0.0) {
				// how deep the letters are: the pane is met at its front, then along its sides
				float hx = px0 + dx * t + NAME_MX;
				float hy = py0 + dy * t + NAME_MY;
				float flat = math::sqrt(dx * dx + dy * dy) + 0.001;
				float q = 0.0;
				for (int i = 0; i < 9; ++i) {
					float gx = (hx + dx * q) * 24.0;
					float gy = (1.9 - hy - dy * q) * 24.0;
					float d = 0.9;
					if (gx >= 0.0 && gy >= 0.0 && gx < art_w - 1.0 && gy < 52.0) {
						int ix = cast<int>(gx);
						int iy = cast<int>(gy);
						float fx = gx - ix;
						float fy = gy - iy;
						int at = iy * art_w + ix;
						float a = NAME_ART[at] + (NAME_ART[at + 1] - NAME_ART[at]) * fx;
						float c = NAME_ART[at + art_w] + (NAME_ART[at + art_w + 1] - NAME_ART[at + art_w]) * fx;
						d = a + (c - a) * fy;
					}
					if (d < 0.0) {
						float hue = gx * 0.0245 + turn;
						float cr = 0.58 + 0.50 * math::cos(hue);
						float cg = 0.42 + 0.40 * math::cos(hue + 2.1);
						float cb = 0.58 + 0.50 * math::cos(hue + 4.2);
						float run = gx * 0.041667 - NM_WAVE;
						run = run < 0.0 ? 0.0 - run : run;
						run = run < 1.3 ? 1.0 - run * 0.77 : 0.0;
						bool front = i == 0;
						float edge = d > -0.055 ? (d + 0.055) * 18.0 : 0.0;
						float a = face * keep * (front ? 1.35 + 1.5 * edge + 0.5 * beat + 3.0 * run * run : 0.30 + run);
						float pale = front ? 0.30 + 0.40 * edge + 0.5 * run : 0.0;
						r += a * (cr + (1.0 - cr) * pale);
						g += a * (cg + (0.95 - cg) * pale);
						b += a * (cb + (0.90 - cb) * pale);
						break;
					}
					q += d / flat + 0.004;
					if (q * dz > 0.42) { break; }
				}
			}
			if (beam > 0.0) {
				// the beams: each point of the air on this side asks which pane the lamp reaches it through
				float end = t < 900.0 ? t : 9.0;
				end = end > 12.0 ? 12.0 : end;
				if (t_floor < end) { end = t_floor; dy = 0.0 - dy; }
				float step = end / 18.0;
				float at_t = step * (0.2 + 0.6 * BAYER[((row * 3 + k) & 3) * 4 + (x & 3)] * 0.0625);
				float br = 0.0;
				float bg = 0.0;
				float bb = 0.0;
				for (int i = 0; i < 18; ++i) {
					float qx = ex + dx * at_t;
					float qy = ey + dy * at_t;
					float qz = ez + dz * at_t;
					at_t += step;
					if (qz > -0.05) { break; }
					float f = (0.0 - qz) / (lz - qz);
					float gx = (qx + (lx - qx) * f + NAME_MX) * 24.0;
					float gy = (1.9 - NAME_MY - qy - (ly - qy) * f) * 24.0;
					if (gx < 0.0 || gy < 0.0 || gx >= art_w || gy >= 53.0) { continue; }
					float d = NAME_ART[cast<int>(gy) * art_w + cast<int>(gx)];
					float through = 0.30 - d * 9.0;
					if (through <= 0.0) { continue; }
					through = through > 1.0 ? 1.0 : through;
					float kx = lx - qx;
					float ky = ly - qy;
					float kz = lz - qz;
					through *= 1.6 / (1.0 + (kx * kx + ky * ky + kz * kz) * 0.045);
					float hue = gx * 0.0245 + turn;
					br += through * (0.55 + 0.55 * math::cos(hue));
					bg += through * (0.36 + 0.37 * math::cos(hue + 2.1));
					bb += through * (0.55 + 0.55 * math::cos(hue + 4.2));
				}
				float a = beam * step * 0.42 * (1.0 + 0.5 * beat);
				r += br * a;
				g += bg * a;
				b += bb * a;
			}
			if (NM_RING >= 0.0) {
				float d = math::sqrt(u * u + v * v) - NM_RING;
				float wake = d < 0.0 ? math::exp(d * 5.0) : (d < 0.06 ? 1.0 - d * 16.0 : 0.0);
				float fade = 2.4 / (1.0 + NM_RING * NM_RING * 2.0);
				// rays of everything it took, each its own colour
				float around = math::atan2(v, u);
				float from = d + NM_RING;
				float ray = noise(around * 40.7437 + 128.0, NM_T * 7.0) * noise(around * 122.2310 + 384.0, 60.0 - NM_T * 11.0);
				ray = ray > 0.16 ? (ray - 0.16) * 3.2 : 0.0;
				ray = ray * ray * 26.0 * NM_RAYS / (0.12 + from) * (d < 0.0 ? 1.0 : (d < 0.5 ? 1.0 - d * 2.0 : 0.0));
				float hue = around * 2.0 + from * 1.8 - NM_T * 1.5;
				r += wake * fade * 1.0 + ray * (0.60 + 0.50 * math::cos(hue));
				g += wake * fade * 0.72 + ray * (0.42 + 0.40 * math::cos(hue + 2.1));
				b += wake * fade * 0.95 + ray * (0.62 + 0.50 * math::cos(hue + 4.2));
			}
			s[o] = r;
			s[o + 1] = g;
			s[o + 2] = b;
			o += 3;
		}
	}
	if (FIG_GAIN > 0.0) { lights_strip(s); }
	if (BRUSH == Brush::NAME) { sprites_strip(s, false); }
}

class NameShot : Shot {
	NameShot() : Shot("the name", 4, QUICK) {}

	void prepare(float t) override {
		float b = t / BEAT;
		NM_T = t;
		NM_FLOOR = 1.0;
		NM_DEEP = 0.0;
		NM_BEAT = falloff(fract(b) * 3.0);
		// the burst, the shell, and home by the end of the second bar
		NM_RING = b < 7.0 ? 0.03 + t * 1.3 + t * t * 0.6 : -1.0;
		NM_RAYS = falloff(b * 0.35) * (1.0 - smooth(4.0, 7.0, b));
		FIG_SPECTRUM = 1.0;
		fig_size(math::clamp(cast<int>(COLS * ROWS * 2.2 * DETAIL), 2400, 24000) / FIG_CHUNKS * FIG_CHUNKS);
		FIG_FROM = 5;
		FIG_TO = 6;
		FIG_T = t;
		FIG_DT = 0.045;
		FIG_WAVE = clamp01((b - 2.6) / 5.2);
		FIG_BEAT = NM_BEAT;
		FIG_OPEN = 1.0;
		FIG_CY = 0.0;
		FIG_WATER = -100.0;
		FIG_GAIN = b > 12.0 ? 0.0 : (5.0 + 9.0 * falloff(b * 0.8)) * (1.0 - 0.82 * smooth(3.0, 6.5, b)) * (1.0 - smooth(8.0, 11.0, b));
		NM_FACE = smooth(7.6, 8.05, b) * 0.62 * (1.0 + 0.9 * falloff(math::max(0.0, b - 8.0) * 0.8));
		NM_SKY = smooth(0.5, 9.0, b);
		NM_STARS = NM_SKY;
		AIR = 0.0;
		// the lamp goes behind the word and along it, and the beams swing over us
		float sweep = b - 8.0;
		NM_LX = (0.0 - 5.6 * math::cos(sweep * 0.3927));
		NM_LY = (0.55 * math::sin(sweep * 0.55));
		NM_LZ = 3.9 + 1.1 * math::sin(sweep * 0.3);
		NM_BEAM = 1.5 * smooth(7.8, 8.4, b) * (1.0 + 1.0 * falloff(math::max(0.0, b - 8.0) * 0.9));
		// light runs through the letters
		NM_WAVE = -2.0 + fract((b - 8.0) / 8.0) * 22.0;
		// from below and to one side, and then in to where something has begun to climb the letters
		float near = smooth(11.5, 15.8, b);
		float a = mixf(0.0, 0.50 * math::cos((b - 8.0) * 0.26), smooth(3.0, 8.0, b));
		float dist = mixf(7.6, 5.7 - 0.5 * math::sin(b * 0.3), smooth(4.0, 9.0, b));
		float high = mixf(0.0, 0.0 - 0.95 + 1.3 * smooth(9.0, 17.0, b), smooth(4.0, 8.0, b));
		auto e = growth_eye(b);
		look(mixf(math::sin(a) * dist * 0.9 - 0.3, e[0], near), mixf(high, e[1], near), mixf(0.0 - math::cos(a) * dist, e[2], near),
			mixf(math::sin(a) * 0.4, e[3], near), mixf(0.10, e[4], near), mixf(0.0, e[5], near), 0.10 * math::sin(b * 0.4) * smooth(3.0, 8.0, b) * (1.0 - smooth(13.0, 17.0, b)), 1.15);
		if (FIG_GAIN > 0.0) { figures_prepare(); }
		EXPOSURE = 1.35;
		SATURATION = 1.2;
		GLOW = 0.45;
		KNEE = 0.7;
		SPLIT = 5.0 * falloff(b * 0.8) + 4.0 * falloff(math::abs(b - 8.0) * 2.0);
		WASH = b < 0.25 ? 0.95 : 0.9 * falloff((b - 0.25) * 6.0);
		sprites_clear();
		petals_over(b);
		if (b > VINES_AT) {
			GR_LIGHT = 1.0;
			growth_prepare(b);
		}
	}

	// what the tree let go comes down through the beams
	void petals_over(float b) {
		float here = smooth(9.0, 11.0, b) * (1.0 - smooth(13.0, 16.0, b));
		if (here <= 0.0) { return; }
		for (int i = 0; i < 150 * DETAIL; ++i) {
			float x = (hash1(i + 40) - 0.5) * 13.0 + 0.5 * math::sin(NM_T * 0.9 + i);
			float z = -3.6 + 3.2 * hash1(i + 41);
			float y = 3.2 - fract(hash1(i + 42) + NM_T * (0.07 + 0.06 * hash1(i + 43))) * 5.0;
			auto p = see(x, y, z);
			if (p[2] <= 0.0 || p[2] > 1.4) { continue; }
			float flip = math::abs(math::sin(NM_T * 2.2 + i * 1.7));
			float k = (0.35 + 1.2 * flip) * here;
			float size = 0.050 * p[2];
			sprite(1, p[0], p[1], size * (0.45 + 0.75 * (1.0 - flip)), size * (0.45 + 0.75 * flip), 1.30 * k, 0.45 * k, 0.65 * k, here * 0.9);
		}
	}

	void paint(array<array<float>>& target) override { brush(target, SHOT_T / BEAT > VINES_AT ? Brush::GROWTH : Brush::NAME); }
}
