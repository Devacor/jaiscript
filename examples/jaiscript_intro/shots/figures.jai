// 6  THE FIGURES. What the first edit lights: thousands of lights that fly geometry. Each knows its place in every
// figure; a figure hands over to the next as a wave through all of them, and each arrives on a downbeat.

int FIG_CHUNKS = 48;
array<array<float>> FIG;       // the lights in chunks; per light: u v (now), u v (a moment ago), size, r g b, and the mirror's v v
int FIG_STRIDE = 10;
int FIG_COUNT = 0;             // lights in all
int FIG_FROM = 0;              // the figure they come from, the one they go to, and how far the wave is
int FIG_TO = 0;
float FIG_WAVE = 0.0;
float FIG_T = 0.0;             // the figures' time
float FIG_DT = 0.02;           // and how long the shutter is open
float FIG_BEAT = 0.0;          // 1 on the beat, falling
float FIG_GAIN = 1.0;
float FIG_SPECTRUM = 0.0;      // 0: from steel to amber; 1: every colour there is
float FIG_WATER = 0.0;         // the height of the black water; below -50 there is none
float FIG_CY = 1.9;            // the middle of the figures
float FIG_OPEN = 1.0;          // how large they are
array<float> FIG_HARM = [0.0, 0.0, 0.0, 0.0];   // the four waves on the sphere
float FIG_SPIN = 0.0;          // the turn in the fourth dimension

void fig_size(int lights) {
	if (lights == FIG_COUNT) { return; }
	FIG_COUNT = lights;
	FIG = [];
	int each = lights / FIG_CHUNKS;
	for (int c = 0; c < FIG_CHUNKS; ++c) {
		array<float> chunk;
		chunk.resize(each * FIG_STRIDE + 1);
		chunk[each * FIG_STRIDE] = c;
		FIG.push(chunk);
	}
}


// the place of light i of n in a figure at a time: x, y, z and how warm it is, written to `at`
void figure_place(int which, int i, int n, float t, array<float>& at) {
	float tau = 6.2831853;
	float x = 0.0;
	float y = 0.0;
	float z = 0.0;
	float warm = 0.5;
	switch (which) {
		case 0: {
			// the crown of the splash, rising out of the water as sparks
			float a = i * 2.3999632;
			float k = (i * 1.0 / n);
			float up = k * 1.9;
			float r = 1.2 + 0.6 * k + 0.05 * math::sin(a * 3.0);
			x = math::cos(a) * r;
			z = math::sin(a) * r;
			y = up - FIG_CY + 0.1;
			warm = 1.0;
			break;
		}
		case 1: {
			// a ball that rings like a plate: four standing waves, one after another
			float k = (i + 0.5) / n;
			float cy = 1.0 - 2.0 * k;
			float sy = math::sqrt(1.0 - cy * cy);
			float a = i * 2.3999632 + t * 0.35;
			float ca = math::cos(a);
			float sa = math::sin(a);
			float c4 = ca * ca - sa * sa;                 // cos 2a
			float s4 = 2.0 * ca * sa;
			float c8 = c4 * c4 - s4 * s4;                 // cos 4a
			float wave = FIG_HARM[0] * (3.0 * cy * cy - 1.0) * 0.5
				+ FIG_HARM[1] * c4 * sy * sy * cy * 2.2
				+ FIG_HARM[2] * c8 * sy * sy * sy * sy
				+ FIG_HARM[3] * math::cos(8.0 * a) * sy * sy * sy * (0.4 + cy * cy * 2.0);
			float r = 1.35 * (1.0 + wave);
			x = ca * sy * r;
			z = sa * sy * r;
			y = cy * r;
			warm = 0.5 + wave * 1.4;
			break;
		}
		case 2: {
			// a rope of twelve strands, tied in a trefoil, the lights running along it
			int strand = i % 12;
			float s = (i * 1.0 / n) * tau + t * 0.30;
			float q = s * 3.0;
			float c2 = math::cos(s * 2.0);
			float s2 = math::sin(s * 2.0);
			float cq = math::cos(q);
			float sq = math::sin(q);
			float big = 1.25 + 0.52 * cq;
			float kx = big * c2;
			float ky = 0.62 * sq;
			float kz = big * s2;
			// round the rope: across it (outward) and up
			float w = strand * 0.5235988 + s * 9.0 - t * 1.4;
			float thick = 0.21 + 0.05 * FIG_BEAT;
			float oc = math::cos(w) * thick;
			float ou = math::sin(w) * thick;
			x = kx + (c2 * cq) * oc;
			z = kz + (s2 * cq) * oc;
			y = ky + sq * oc * 0.6 + ou;
			warm = 0.5 + 0.5 * math::sin(s * 2.0 + strand * 1.047 + t * 2.0);
			break;
		}
		case 3: {
			// a cube in four dimensions: 32 edges, turning through itself
			int edge = i % 32;
			int along = edge / 8;
			int corner = edge % 8;
			float f = fract((i / 32) * 32.0 / n + t * 0.16) * 2.0 - 1.0;
			float p0 = (corner & 1) * 2.0 - 1.0;
			float p1 = ((corner >> 1) & 1) * 2.0 - 1.0;
			float p2 = ((corner >> 2) & 1) * 2.0 - 1.0;
			float a = along == 0 ? f : p0;
			float b = along == 1 ? f : (along == 0 ? p0 : p1);
			float c = along == 2 ? f : (along < 2 ? p1 : p2);
			float d = along == 3 ? f : p2;
			// a beam, not a wire
			int lane = (i / 32) % 5;
			a += 0.028 * math::cos(lane * 1.2566 + f * 9.0);
			b += 0.028 * math::sin(lane * 1.2566 + f * 9.0);
			c += 0.028 * math::cos(lane * 1.2566 + f * 9.0 + 1.0);
			float cs = math::cos(FIG_SPIN + t * 0.55);
			float sn = math::sin(FIG_SPIN + t * 0.55);
			float a2 = a * cs - d * sn;
			d = a * sn + d * cs;
			cs = math::cos(t * 0.38 + 0.5);
			sn = math::sin(t * 0.38 + 0.5);
			float b2 = b * cs - c * sn;
			c = b * sn + c * cs;
			cs = math::cos(FIG_SPIN * 0.6 + t * 0.21);
			sn = math::sin(FIG_SPIN * 0.6 + t * 0.21);
			float c2 = c * cs - d * sn;
			d = c * sn + d * cs;
			float near = 1.75 / (2.55 - d);
			x = a2 * near;
			y = b2 * near;
			z = c2 * near;
			warm = 0.5 + d * 0.42;
			break;
		}
		case 5: {
			// everything the point let go of: shells of it, flying out
			float a = i * 2.3999632;
			float cy = 1.0 - 2.0 * (i + 0.5) / n;
			float sy = math::sqrt(1.0 - cy * cy);
			float own = fract(i * 0.7548776);
			float far = (0.25 + 1.0 * own * own + 0.10 * (i % 4)) * 5.2 * (1.0 - math::exp(t * -1.5));
			a += t * 0.5;
			x = math::cos(a) * sy * far * 1.4;
			y = cy * far;
			z = math::sin(a) * sy * far;
			warm = 0.5 + 0.5 * math::sin(math::atan2(y, x) * 1.0 + own * 1.5);
			break;
		}
		case 6: {
			// the name
			int dots = NAME_DOTS.size() / 2;
			int at_dot = (i * 7919) % dots;
			x = NAME_DOTS[at_dot * 2] + 0.03 * (fract(i * 0.6180339) - 0.5);
			y = NAME_DOTS[at_dot * 2 + 1] + 0.03 * (fract(i * 0.7548776) - 0.5);
			z = 0.42 * fract(i * 0.5698402);
			warm = 0.5 + 0.5 * math::sin(x * 1.4 + t * 1.5);
			break;
		}
		default: {
			// the fibres of a hypersphere: circles, each linked with every other, on tori inside tori
			int shell = i % 3;
			int fibres = 18 + shell * 6;
			int k = i / 3;
			int fibre = k % fibres;
			float s = (k / fibres) * fibres * 3.0 / n * tau + t * 0.5;
			float eta = 0.42 + shell * 0.36 + 0.10 * math::sin(t * 0.6 + shell);
			float phi = fibre * tau / fibres + t * 0.22;
			float a = math::cos(eta) * math::cos(s + phi);
			float b = math::cos(eta) * math::sin(s + phi);
			float c = math::sin(eta) * math::cos(s);
			float d = math::sin(eta) * math::sin(s);
			// turned in the fourth dimension, then laid out in three
			float cs = math::cos(FIG_SPIN);
			float sn = math::sin(FIG_SPIN);
			float a2 = a * cs - d * sn;
			d = a * sn + d * cs;
			float near = 0.95 / (1.18 - d);
			x = a2 * near;
			z = b * near;
			y = c * near;
			warm = shell * 0.42 + 0.10 * math::sin(phi * 3.0);
			break;
		}
	}
	at[0] = x * FIG_OPEN;
	at[1] = y * FIG_OPEN + FIG_CY;
	at[2] = z * FIG_OPEN;
	at[3] = warm;
}

// where light i is at a time: on its way between two figures
void figure_light(int i, int n, float t, float wave, array<float>& at, array<float>& other) {
	float w = 0.0;
	if (FIG_FROM != FIG_TO) {
		// the wave: neighbours leave together
		float late = fract(i * 0.6180339) * 0.25 + fract((i % 97) / 97.0) * 0.20;
		w = (wave - late) * 1.8181;
		w = w < 0.0 ? 0.0 : (w > 1.0 ? 1.0 : w);
		w = w * w * (3.0 - 2.0 * w);
	}
	if (w < 0.999) { figure_place(FIG_FROM, i, n, t, at); }
	if (w > 0.001) {
		figure_place(FIG_TO, i, n, t, other);
		// not straight across: swung round the middle, and out
		float m = w * (1.0 - w) * 4.0;
		float x = at[0] + (other[0] - at[0]) * w;
		float z = at[2] + (other[2] - at[2]) * w;
		if (w >= 0.999) { x = other[0]; z = other[2]; at[1] = other[1]; }
		float c = 1.0 - m * m * 0.25;
		float s = m * 0.7;
		at[0] = (x * c - z * s) * (1.0 + 0.25 * m);
		at[2] = (x * s + z * c) * (1.0 + 0.25 * m);
		at[1] += w >= 0.999 ? 0.0 : (other[1] - at[1]) * w + m * 0.35 * (fract(i * 0.7548776) - 0.5);
		at[3] = at[3] + (other[3] - at[3]) * w + m * 0.3;
	}
}

void figure_chunk(array<float>& s) {
	int each = s.size() / FIG_STRIDE;
	int chunk = cast<int>(s[each * FIG_STRIDE]);
	int n = FIG_COUNT;
	array<float> now = [0.0, 0.0, 0.0, 0.0];
	array<float> other = [0.0, 0.0, 0.0, 0.0];
	float ax = EYE[0]; float ay = EYE[1]; float az = EYE[2];
	float bx = EYE[3]; float by = EYE[4]; float bz = EYE[5];
	float cx = EYE[6]; float cy = EYE[7]; float cz = EYE[8];
	float back = 1.0 / (EYE_F * EYE_F);
	float gain = FIG_GAIN;
	int o = 0;
	for (int k = 0; k < each; ++k) {
		int i = k * FIG_CHUNKS + chunk;
		float size = 0.0;
		float u = 0.0;
		float v = 0.0;
		float mv = -9.0;
		for (int pass = 0; pass < 2; ++pass) {
			// the older place first, so what is left after the loop is the newer one
			figure_light(i, n, pass == 0 ? FIG_T - FIG_DT : FIG_T, FIG_WAVE, now, other);
			float x = now[0] - EYE_X;
			float y = now[1] - EYE_Y;
			float z = now[2] - EYE_Z;
			float c = (cx * x + cy * y + cz * z) * back;
			if (c < 0.08) { size = 0.0; break; }
			c = 1.0 / c;
			size = c;
			u = (ax * x + ay * y + az * z) * c;
			v = (bx * x + by * y + bz * z) * c;
			s[o + 2 - pass * 2] = u;
			s[o + 3 - pass * 2] = v;
			// its picture in the water
			if (pass == 1 && FIG_WATER > -50.0) {
				y = 2.0 * FIG_WATER - now[1] - EYE_Y;
				float d = (cx * x + cy * y + cz * z) * back;
				if (d > 0.08) {
					s[o + 8] = (ax * x + ay * y + az * z) / d;
					mv = (bx * x + by * y + bz * z) / d;
				}
			}
		}
		s[o + 4] = size;
		s[o + 9] = mv;
		float warm = now[3];
		warm = warm < 0.0 ? 0.0 : (warm > 1.0 ? 1.0 : warm);
		// near lights are bright, far ones sink into the dark
		float a = size * size * size * 9.0 * gain;
		a = a > 4.0 * gain ? 4.0 * gain : a;
		s[o + 5] = a * (0.10 + 1.15 * warm);
		s[o + 6] = a * (0.24 + 0.32 * warm);
		s[o + 7] = a * (0.85 - 0.72 * warm);
		if (FIG_SPECTRUM > 0.0) {
			float hue = warm * 6.2831853;
			s[o + 5] += (a * (0.62 + 0.55 * math::cos(hue)) - s[o + 5]) * FIG_SPECTRUM;
			s[o + 6] += (a * (0.46 + 0.44 * math::cos(hue + 2.1)) - s[o + 6]) * FIG_SPECTRUM;
			s[o + 7] += (a * (0.62 + 0.55 * math::cos(hue + 4.2)) - s[o + 7]) * FIG_SPECTRUM;
		}
		o += FIG_STRIDE;
	}
}

void figures_prepare() {
	parallel_for (auto& s : FIG) { figure_chunk(s); }
}

// the lights that touch this strip, each a short streak
void lights_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float top = row * 3;
	float across = h / 1.5;
	float half = h * 0.5;
	float mid = w * 0.5;
	float grain = h / 120.0;
	bool water = FIG_WATER > -50.0;
	for (const auto& f : FIG) {
		int end = f.size() - 1;
		for (int o = 0; o < end; o += FIG_STRIDE) {
			float size = f[o + 4];
			if (size <= 0.0) { continue; }
			float y = half - f[o + 1] * half - top;
			float y2 = half - f[o + 3] * half - top;
			float rad = size * 1.5 * grain;
			rad = rad < 0.9 ? 0.9 : (rad > 3.5 ? 3.5 : rad);
			float low = y < y2 ? y : y2;
			float high = y < y2 ? y2 : y;
			if (low - rad < 3.0 && high + rad > 0.0) {
				float x = mid + f[o] * across;
				float x2 = mid + f[o + 2] * across;
				float dx = x2 - x;
				float dy = y2 - y;
				float far = (dx < 0.0 ? 0.0 - dx : dx) + high - low;
				int dots = far < 1.2 ? 1 : (far > 14.0 ? 12 : cast<int>(far * 0.85) + 1);
				float part = 1.0 / dots;
				float bright = part / (rad * rad) * 1.3;
				for (int j = 0; j < dots; ++j) {
					float qx = x + dx * j * part;
					float qy = y + dy * j * part;
					if (qy - rad >= 3.0 || qy + rad <= 0.0 || qx < 1.0 - rad || qx > w + rad - 1.0) { continue; }
					int x0 = cast<int>(qx - rad + 0.5);
					int x1 = cast<int>(qx + rad + 0.5);
					x0 = x0 < 0 ? 0 : x0;
					x1 = x1 > w ? w : x1;
					for (int k = 0; k < 3; ++k) {
						float ey = qy - k - 0.5;
						ey = 1.0 - (ey < 0.0 ? 0.0 - ey : ey) / rad;
						if (ey <= 0.0) { continue; }
						int at = (k * w + x0) * 3;
						for (int c = x0; c < x1; ++c) {
							float ex = qx - c - 0.5;
							ex = 1.0 - (ex < 0.0 ? 0.0 - ex : ex) / rad;
							if (ex > 0.0) {
								float a = ex * ey * bright;
								s[at] += f[o + 5] * a;
								s[at + 1] += f[o + 6] * a;
								s[at + 2] += f[o + 7] * a;
							}
							at += 3;
						}
					}
				}
			}
			if (!water) { continue; }
			y = half - f[o + 9] * half - top;
			if (y < 0.0 || y >= 3.0) { continue; }
			// the water is never quite still: rows of it are shifted
			float x = mid + f[o + 8] * across + math::sin((y + top) * 0.55 + FIG_T * 5.0) * (0.6 + (y + top) * 0.012) * grain;
			if (x < 0.0 || x >= w) { continue; }
			int at = (cast<int>(y) * w + cast<int>(x)) * 3;
			s[at] += f[o + 5] * 0.30;
			s[at + 1] += f[o + 6] * 0.30;
			s[at + 2] += f[o + 7] * 0.34;
		}
	}
}

// the bottom of the well round them: black water, and the source on the walls
void figures_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
		for (int x = 0; x < w; ++x) {
			float u = (x + 0.5 - w * 0.5) * px;
			float dx = EYE[0] * u + EYE[3] * v + EYE[6];
			float dy = EYE[1] * u + EYE[4] * v + EYE[7];
			float dz = EYE[2] * u + EYE[5] * v + EYE[8];
			float ex = EYE_X;
			float ey = EYE_Y;
			float ez = EYE_Z;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float keep = 1.0;
			if (dy < -0.0005) {
				float t = ey / (0.0 - dy);
				ex += dx * t;
				ez += dz * t;
				ey = 0.001;
				float out = math::sqrt(ex * ex + ez * ez);
				float behind = SPL_FRONT - out;
				float ring = behind > 0.0 ? math::sin(behind * 5.0) * math::exp(behind * -0.35) : 0.0;
				float glow = SPL_LIGHT * (0.30 + 0.45 * ring) / (1.2 + out * out * 0.8);
				r = glow * 0.8;
				g = glow * 0.36;
				b = glow * 0.13;
				keep = 0.35;
				dy = 0.0 - dy + ring * 0.05;
			}
			float wall = keep * bottom_walls(ex, ey, ez, dx, dy, dz);
			s[o] = r + wall;
			s[o + 1] = g + wall * 0.60;
			s[o + 2] = b + wall * 0.42;
			o += 3;
		}
	}
	lights_strip(s);
	sprites_strip(s, false);
}

array<int> FIG_BEATS = [0, 8, 16, 24];     // when each figure has arrived

class FiguresShot : Shot {
	FiguresShot() : Shot("the figures", 9, SLOW) {}

	void prepare(float t) override {
		float b = t / BEAT;
		figures_view(b);
		// into the hole of the last one
		float dive = smooth(31.0, 36.0, b);
		dive *= dive;
		float a = 0.6 + b * 0.115 + 0.6 * math::sin(b * 0.13);
		float high = 1.9 + 0.95 * math::sin(b * 0.21 + 0.4) + 3.2 * smooth(27.0, 33.0, b);
		float dist = 4.1 - 0.8 * smooth(0.0, 6.0, b) - 0.35 * math::sin(b * 0.196) - 0.22 * FIG_BEAT;
		dist = mixf(dist, 0.02, smooth(30.0, 35.0, b));
		high = mixf(high, 1.6, dive);
		look(math::cos(a) * dist, high, math::sin(a) * dist, 0.0, FIG_CY - 0.25 * (1.0 - dive) - dive * 6.0, 0.0, 0.12 * math::sin(b * 0.17) + dive * 1.5, 1.15 - 0.45 * dive);
		figures_prepare();
		sprites_clear();
		auto c = see(0.0, FIG_CY, 0.0);
		if (c[2] > 0.0) {
			float k = 1.0 + 0.5 * FIG_BEAT;
			sprite(0, c[0], c[1], 0.55 * c[2], 0.55 * c[2], 0.5 * k, 0.26 * k, 0.09 * k, 0.0);
			sprite(2, c[0], c[1], 0.07 * c[2], 0.14 * c[2], 9.0, 5.8, 2.7, 1.0);
		}
		WASH = 0.9 * smooth(34.5, 35.5, b);
	}
	void paint(array<array<float>>& target) override { brush(target, Brush::FIGURES); }
}

// what the lights do at a beat of the shot; the edit before it calls this with beats below 0
void figures_view(float b) {
	fig_size(math::clamp(cast<int>(COLS * ROWS * 2.2 * DETAIL), 2400, 24000) / FIG_CHUNKS * FIG_CHUNKS);
	FIG_T = b * BEAT;
	FIG_DT = 0.045;
	FIG_BEAT = falloff(fract(b) * 4.0);
	int k = 0;
	while (k + 1 < FIG_BEATS.size() && b >= FIG_BEATS[k + 1] - 2.0) { ++k; }
	FIG_TO = k + 1;
	FIG_FROM = k;
	FIG_WAVE = clamp01((b - FIG_BEATS[k] + (k == 0 ? 6.0 : 2.0)) / (k == 0 ? 6.0 : 2.6));
	if (FIG_WAVE >= 1.0) { FIG_FROM = FIG_TO; }
	float ring = 0.30 + 0.24 * FIG_BEAT;
	FIG_HARM = [0.0, 0.0, 0.0, 0.0];
	int wave = math::clamp(cast<int>(math::max(b, 0.0) / 1.5), 0, 3);
	FIG_HARM[wave] = ring * math::cos((b - wave * 1.5) * 2.1);
	FIG_SPIN = b * 0.30 + 0.5 * smooth(0.0, 0.5, fract(b * 0.5)) + math::ifloor(b * 0.5) * 0.5;
	FIG_OPEN = 1.0 + 0.07 * FIG_BEAT + 1.0 * smooth(26.0, 34.0, b);
	FIG_SPECTRUM = 0.0;
	FIG_GAIN = 0.42 + 0.42 * FIG_BEAT;
	FIG_CY = 1.9;
	FIG_WATER = 0.0;
	SPL_LIGHT = 1.3 + 1.5 * FIG_BEAT;
	SPL_FLASH = 0.55 * (1.0 - fract(b * 0.25)) * smooth(0.0, 1.0, b);
	SPL_FRONT = 0.4 + fract(b * 0.25) * 11.0;
	EXPOSURE = 1.5;
	GLOW = 0.45;
	KNEE = 0.45;
}
