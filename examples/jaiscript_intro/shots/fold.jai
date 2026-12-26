// 12  THE FOLD. The last edit's answer: the picture itself is folded, between as many mirrors as `groove` says, and falls
// into its own middle without end. Whatever was painted is the paper. Then it stands up: what is bright on the paper is
// high, what is dark is low, and we fly over it, down between the petals and in.

array<float> PAPER;            // the picture that is folded, flat: rgb, line after line
array<array<float>> SHEET;     // what it is painted on, once nothing of it is seen but the fold
int PAPER_W = 0;
int PAPER_H = 0;
float FOLD_K = 0.0;            // 0 is the picture as it was, 1 is all fold
float FOLD_SIDES = 8.0;        // mirrors
float FOLD_TURN = 0.0;         // the mirrors' turn, and the paper's under them
float FOLD_SLIDE = 0.0;
float FOLD_FALL = 0.0;         // how far it has fallen, in levels
float FOLD_U = 0.0;            // what lies in the middle, on the paper
float FOLD_V = 0.0;
float FOLD_HUE = 0.0;          // how far the colours are turned, and by how much more a level
float FOLD_BEAT = 0.0;

int FL_W = 48;                 // the relief, one half of a petal: so many places across ...
int FL_H = 348;                // ... and out from the middle, each a little further than the one before
float FL_FROM = -4.0;
float FL_STEP = 57.0;
array<array<float>> FL_STRIPS;
array<float> FL;               // red, green, blue and how high
array<float> FL_LOW;           // the paper once more, small and soft: how bright it is there
int FL_LOW_W = 0;
int FL_LOW_H = 0;
float FL_AT = 0.0;             // beats since the save
float FL_RISE = 0.0;           // how far it has stood up
float FL_LAMP = 0.0;           // where the light comes from

void fold_paper(const array<array<float>>& from) {
	PAPER_H = from.size() * 3;
	PAPER_W = cast<int>(from[0][from[0].size() - 2]);
	int line = PAPER_W * 9;
	PAPER = [];
	for (const auto& s : from) { PAPER.append(array::slice(s, 0, line)); }
}

// two thirds of the picture's size: the mirrors never show more of it at once
array<array<float>> sheet() {
	int cols = COLS * 2 / 3;
	int rows = ROWS * 2 / 3;
	if (SHEET.size() != rows || SHEET[0].size() != cols * 18 + 3) { SHEET = make_strips(cols, rows); }
	return SHEET;
}

// fold what has just been painted: another pass over the strips
void fold(array<array<float>>& target) {
	if (FOLD_K <= 0.0) { return; }
	fold_paper(target);
	brush(target, Brush::FOLD);
}

array<float> FL_DOWN = [2.0, 0.0, 5.0, 0.42, 8.0, 0.82, 11.0, 0.92, 14.0, 0.62, 17.0, 0.88, 20.0, 0.60, 24.0, 0.05];
array<float> FL_ROUND = [2.0, 0.0, 8.0, 0.55, 12.0, 1.35, 16.0, 2.30, 20.0, 3.30, 24.0, 4.40];
array<float> FL_AWAY = [2.0, 1.75, 5.0, 1.90, 8.0, 1.95, 11.0, 1.80, 14.0, 1.95, 17.0, 1.45, 20.0, 1.60, 24.0, 0.80];
array<float> FL_SIDE = [2.0, 0.0, 5.0, 0.20, 8.0, -0.25, 11.0, 0.28, 14.0, -0.15, 17.0, -0.32, 20.0, 0.15, 24.0, 0.0];
array<float> FL_PAST = [2.0, 0.0, 8.0, 0.12, 14.0, 0.05, 17.0, 0.15, 22.0, 0.0];
array<float> FL_BANK = [2.0, 0.0, 5.0, -0.12, 8.0, 0.16, 11.0, -0.20, 14.0, 0.15, 17.0, 0.22, 20.0, -0.10, 24.0, -1.2];

// the tree, seen by nobody but the mirrors
void fold_tree(array<array<float>>& target) {
	auto paper = sheet();
	brush(paper, Brush::TREE);
	fold_paper(paper);
	fold_soften();
	if (FL_STRIPS.empty()) {
		for (int i = 0; i < FL_H / 6; ++i) {
			array<float> s;
			s.resize(FL_W * 24 + 1);
			s[FL_W * 24] = i;
			FL_STRIPS.push(s);
		}
	}
	brush(FL_STRIPS, Brush::PRESS);
	FL = [];
	for (const auto& s : FL_STRIPS) { FL.append(array::slice(s, 0, FL_W * 24)); }
	flower_view(FL_AT);
	brush(target, Brush::RELIEF);
}

// First we look straight at it. Then it stands up under us, we go down between the petals while they turn, and up, and in.
// The picture on the paper has a camera of its own, so this one is set after it.
void flower_view(float b) {
	float down = track(FL_DOWN, b);
	float away = track(FL_AWAY, b);
	float past = track(FL_PAST, b);
	FL_LAMP = 1.5 + 0.9 * math::sin(b * 0.32);
	look(track(FL_SIDE, b), 0.0 - away * math::sin(down), 0.0 - away * math::cos(down), 0.0, past, -0.16 * FL_RISE * math::sin(down), track(FL_BANK, b), 1.75);
}

// how bright the paper is, four places to one
void fold_soften() {
	FL_LOW_W = PAPER_W / 4;
	FL_LOW_H = PAPER_H / 4;
	FL_LOW.resize(FL_LOW_W * FL_LOW_H);
	int line = PAPER_W * 3;
	int o = 0;
	for (int y = 0; y < FL_LOW_H; ++y) {
		int at = y * 4 * line;
		for (int x = 0; x < FL_LOW_W; ++x) {
			float sum = PAPER[at] + PAPER[at + 1] + PAPER[at + 7] + PAPER[at + 9] + PAPER[at + 11];
			int below = at + line * 2;
			sum += PAPER[below] + PAPER[below + 1] + PAPER[below + 7] + PAPER[below + 9] + PAPER[below + 11];
			sum *= 0.1;
			FL_LOW[o] = sum / (sum + 0.40);
			at += 12;
			++o;
		}
	}
}

// Six rings of half a petal, folded and pressed. All other petals are this one, turned and mirrored.
void press_strip(array<float>& s) {
	int row = cast<int>(s[s.size() - 1]) * 6;
	int pw = PAPER_W;
	int ph = PAPER_H;
	int lw = FL_LOW_W;
	int lh = FL_LOW_H;
	float half = pw * 0.5;
	float sx = ph / 1.5;
	float sy = ph * 0.5;
	float wedge = 3.1415927 / FOLD_SIDES;
	int o = 0;
	for (int k = 0; k < 6; ++k) {
		// a level is a factor of 2.2; two of them are on the paper at once, the one coming as the other goes
		float level = (FL_FROM + (row + k) / FL_STEP) * 1.2683 - FOLD_FALL;
		float base = math::floor(level);
		float part = level - base;
		float mix = part * part * (3.0 - 2.0 * part);
		array<float> way;
		for (int side = 0; side < 2; ++side) {
			// every level turns the colours a little further: red to green to blue
			float hue = FOLD_HUE * (1.0 + 0.6 * (base + side + FOLD_FALL));
			float c = math::cos(hue);
			float sn = math::sin(hue) * 0.57735;
			float m = (1.0 - c) * 0.33333;
			way.append([side == 0 ? 1.0 - mix : mix, 0.42 * math::exp((side == 0 ? part : part - 1.0) * 0.7885), FOLD_SLIDE + (base + side) * 0.9, c + m, m - sn, m + sn]);
		}
		// petals stand over the gaps of the ring inside them
		float ring = math::cos(level * 3.1415927);
		for (int i = 0; i < FL_W; ++i) {
			float a = wedge * i / (FL_W - 1.0);
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float high = 0.0;
			for (int side = 0; side < 12; side += 6) {
				float weight = way[side];
				float q = way[side + 1];
				float turn = a + way[side + 2];
				float qx = half + (FOLD_U + math::cos(turn) * q) * sx - 0.5;
				float qy = sy - (FOLD_V + math::sin(turn) * q) * sy - 0.5;
				// over an edge of the paper it goes on as in a mirror
				qx = qx < 0.0 ? 0.0 - qx : qx;
				qy = qy < 0.0 ? 0.0 - qy : qy;
				qx = qx > pw - 1.0 ? 2.0 * (pw - 1.0) - qx : qx;
				qy = qy > ph - 1.0 ? 2.0 * (ph - 1.0) - qy : qy;
				qx = qx < 0.0 ? 0.0 : (qx > pw - 1.002 ? pw - 1.002 : qx);
				qy = qy < 0.0 ? 0.0 : (qy > ph - 1.002 ? ph - 1.002 : qy);
				int ix = cast<int>(qx);
				int iy = cast<int>(qy);
				float fx = qx - ix;
				float fy = qy - iy;
				int at = (iy * pw + ix) * 3;
				int below = at + pw * 3;
				float w00 = (1.0 - fx) * (1.0 - fy) * weight;
				float w10 = fx * (1.0 - fy) * weight;
				float w01 = (1.0 - fx) * fy * weight;
				float w11 = fx * fy * weight;
				float pr = PAPER[at] * w00 + PAPER[at + 3] * w10 + PAPER[below] * w01 + PAPER[below + 3] * w11;
				float pg = PAPER[at + 1] * w00 + PAPER[at + 4] * w10 + PAPER[below + 1] * w01 + PAPER[below + 4] * w11;
				float pb = PAPER[at + 2] * w00 + PAPER[at + 5] * w10 + PAPER[below + 2] * w01 + PAPER[below + 5] * w11;
				float same = way[side + 3];
				float next = way[side + 4];
				float past = way[side + 5];
				r += pr * same + pg * next + pb * past;
				g += pr * past + pg * same + pb * next;
				b += pr * next + pg * past + pb * same;
				qx = qx * 0.25 - 0.375;
				qy = qy * 0.25 - 0.375;
				qx = qx < 0.0 ? 0.0 : (qx > lw - 1.002 ? lw - 1.002 : qx);
				qy = qy < 0.0 ? 0.0 : (qy > lh - 1.002 ? lh - 1.002 : qy);
				ix = cast<int>(qx);
				iy = cast<int>(qy);
				fx = qx - ix;
				fy = qy - iy;
				at = iy * lw + ix;
				float over = FL_LOW[at] + (FL_LOW[at + 1] - FL_LOW[at]) * fx;
				at += lw;
				float under = FL_LOW[at] + (FL_LOW[at + 1] - FL_LOW[at]) * fx;
				high += (over + (under - over) * fy) * weight;
			}
			// folded paper is deeper in colour than flat
			float dark = r + g + b;
			dark = dark < 0.0 ? 0.0 : dark;
			float bright = dark / (dark + 0.9);
			dark = bright * 1.25;
			s[o] = r < 0.0 ? 0.0 : r * dark;
			s[o + 1] = g < 0.0 ? 0.0 : g * dark;
			s[o + 2] = b < 0.0 ? 0.0 : b * dark;
			s[o + 3] = high * 0.62 + bright * 0.14 + 0.13 * (1.0 + ring * math::cos(3.1415927 * i / (FL_W - 1.0)));
			o += 4;
		}
	}
}

// How high the relief is over a place. It grows with the way from the middle, as everything here does, so it looks the
// same however far we have fallen.
float flower_high(float x, float y, float per) {
	float d2 = x * x + y * y + 0.00000001;
	float a = (math::atan2(y, x) + FOLD_TURN) * per + 64.0;
	a -= cast<int>(a);
	a = (a > 0.5 ? 1.0 - a : a) * 2.0 * (FL_W - 1.01);
	float out = (math::log(d2) * 0.5 - FL_FROM) * FL_STEP;
	out = out < 0.0 ? 0.0 : (out > FL_H - 1.01 ? FL_H - 1.01 : out);
	int ia = cast<int>(a);
	int io = cast<int>(out);
	float fa = a - ia;
	int at = (io * FL_W + ia) * 4 + 3;
	float near = FL[at] + (FL[at + 4] - FL[at]) * fa;
	at += FL_W * 4;
	float far = FL[at] + (FL[at + 4] - FL[at]) * fa;
	float d = math::sqrt(d2);
	return (near + (far - near) * (out - io)) * d / (1.0 + d * 0.55) * FL_RISE;
}

// the flower lies in the plane z = 0 and stands up towards us
void relief_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float per = FOLD_SIDES / 6.2831853;
	float wedge = 6.2831853 / FOLD_SIDES;
	float rise = FL_RISE;
	float height = 0.0 - EYE_Z;
	float slope = 0.95 * rise;
	float fine = px / EYE_F * 0.7;
	float lx = math::cos(FL_LAMP);
	float ly = math::sin(FL_LAMP);
	float lz = 0.62;
	float pulse = FOLD_BEAT;
	int cells = w / 2;
	float mv = 1.0 - (row * 3 + 1.5) * 2.0 / h;
	for (int c = 0; c < cells; ++c) {
		// the way to the relief, once for a cell ...
		float mu = (c * 2 + 1.0 - w * 0.5) * px;
		float dx = EYE[0] * mu + EYE[3] * mv + EYE[6];
		float dy = EYE[1] * mu + EYE[4] * mv + EYE[7];
		float dz = EYE[2] * mu + EYE[5] * mv + EYE[8];
		float mid = 0.0;
		if (rise > 0.0 && dz > 0.02) {
			float side = math::sqrt(dx * dx + dy * dy) * slope + dz;
			mid = height > 1.4 * rise ? (height - 1.4 * rise) / dz : 0.0;
			for (int i = 0; i < 18; ++i) {
				float gap = height - dz * mid - flower_high(EYE_X + dx * mid, EYE_Y + dy * mid, per);
				if (gap < fine * mid * 2.0) { break; }
				mid += gap / side;
			}
		}
		float found = height - dz * mid;
		float shade = 1.0;
		for (int i = 0; i < 6; ++i) {
			int k = i / 2;
			int x = c * 2 + (i & 1);
			float u = (x + 0.5 - w * 0.5) * px;
			float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
			dx = EYE[0] * u + EYE[3] * v + EYE[6];
			dy = EYE[1] * u + EYE[4] * v + EYE[7];
			dz = EYE[2] * u + EYE[5] * v + EYE[8];
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float t = 100.0;
			if (dz > 0.02) {
				if (rise > 0.0) {
					// ... and the rest of it for each of its pixels
					t = (height - found) / dz;
					float side = math::sqrt(dx * dx + dy * dy) * slope + dz;
					for (int j = 0; j < 5; ++j) {
						float gap = height - dz * t - flower_high(EYE_X + dx * t, EYE_Y + dy * t, per);
						if (gap < fine * t * 1.2 && gap > fine * t * -1.2) { break; }
						t += gap / side;
					}
				} else { t = height / dz; }
				float qx = EYE_X + dx * t;
				float qy = EYE_Y + dy * t;
				float dist = math::sqrt(qx * qx + qy * qy) + 0.0001;
				float a = (math::atan2(qy, qx) + FOLD_TURN) * per + 64.0;
				a -= cast<int>(a);
				bool turned = a > 0.5;
				a = turned ? 1.0 - a : a;
				float fa = a * 2.0 * (FL_W - 1.01);
				float level = math::log(dist);
				float fo = (level - FL_FROM) * FL_STEP;
				fo = fo < 0.0 ? 0.0 : (fo > FL_H - 1.01 ? FL_H - 1.01 : fo);
				int ia = cast<int>(fa);
				int io = cast<int>(fo);
				fa -= ia;
				fo -= io;
				int at = (io * FL_W + ia) * 4;
				int below = at + FL_W * 4;
				float w00 = (1.0 - fa) * (1.0 - fo);
				float w10 = fa * (1.0 - fo);
				float w01 = (1.0 - fa) * fo;
				float w11 = fa * fo;
				r = FL[at] * w00 + FL[at + 4] * w10 + FL[below] * w01 + FL[below + 4] * w11;
				g = FL[at + 1] * w00 + FL[at + 5] * w10 + FL[below + 1] * w01 + FL[below + 5] * w11;
				b = FL[at + 2] * w00 + FL[at + 6] * w10 + FL[below + 2] * w01 + FL[below + 6] * w11;
				if (rise > 0.0) {
					float h00 = FL[at + 3];
					float h10 = FL[at + 7];
					float h01 = FL[below + 3];
					float h11 = FL[below + 7];
					float high = h00 * w00 + h10 * w10 + h01 * w01 + h11 * w11;
					// how it leans, outwards and round, and from that in x and y
					float grow = 1.0 / (1.0 + dist * 0.55);
					float outward = rise * grow * (high * grow + ((h01 - h00) * (1.0 - fa) + (h11 - h10) * fa) * FL_STEP);
					float around = rise * grow * ((h10 - h00) * (1.0 - fo) + (h11 - h01) * fo) * per * 2.0 * (FL_W - 1.0);
					around = turned ? 0.0 - around : around;
					float ex = qx / dist;
					float ey = qy / dist;
					float nx = 0.0 - (outward * ex - around * ey);
					float ny = 0.0 - (outward * ey + around * ex);
					float nl = 1.0 / math::sqrt(nx * nx + ny * ny + 1.0);
					if (i == 0 || i == 3) {
						// what stands between it and the light
						float reach = dist * 0.16;
						float over = flower_high(qx + lx * reach, qy + ly * reach, per) - high * dist * grow * rise - lz * reach * 0.75;
						shade = over > 0.0 ? 1.0 - over / (reach * 0.35) : 1.0;
						shade = shade < 0.0 ? 0.0 : shade;
					}
					float lamp = (nx * lx + ny * ly + lz) * nl * 0.85;
					lamp = lamp > 0.0 ? lamp * shade : 0.0;
					float cool = (0.55 - (nx * lx + ny * ly) * 0.45) * nl;
					cool = cool > 0.0 ? cool : 0.0;
					// deep between the petals little light arrives
					float deep = 0.30 + 1.05 * high;
					deep = deep > 1.0 ? 1.0 : deep;
					// the fibres of a petal run out along it
					float fibre = noise((fa + ia) * 6.0 + 30.0, level * 9.0 + 600.0) + 0.5 * noise((fa + ia) * 15.0 + 90.0, level * 21.0 + 300.0);
					deep *= 0.52 + 0.64 * fibre;
					float gloss = lamp * lamp;
					gloss *= gloss * gloss;
					float lr = (1.80 * lamp + 0.34 * cool) * deep;
					float lg = (1.55 * lamp + 0.36 * cool) * deep;
					float lb = (1.38 * lamp + 0.62 * cool) * deep;
					float lit = rise > 0.4 ? 1.0 : rise * 2.5;
					r = r * (1.0 + (lr - 1.0) * lit) + gloss * 0.10 * lit;
					g = g * (1.0 + (lg - 1.0) * lit) + gloss * 0.09 * lit;
					b = b * (1.0 + (lb - 1.0) * lit) + gloss * 0.08 * lit;
				}
				// the mirrors' edges catch light on the beat, and rings of it run out over everything
				a *= wedge;
				float seam = (a < wedge * 0.25 ? a : wedge * 0.5 - a) * dist / (px / EYE_F * t);
				seam = seam < 1.6 ? (1.6 - seam) * 0.625 : 0.0;
				float ring = math::sin((level - pulse * 1.4) * 9.0);
				ring = ring > 0.75 ? (ring - 0.75) * 4.0 : 0.0;
				float edge = (seam * 0.55 * (1.0 - 0.6 * rise) + ring * 0.22) * (0.25 + pulse);
				r += edge * 1.0;
				g += edge * 0.75;
				b += edge * 0.95;
				float haze = rise * (1.0 - math::exp(0.0 - t * t * 0.055));
				r += (0.50 - r) * haze;
				g += (0.20 - g) * haze;
				b += (0.42 - b) * haze;
			} else {
				// over the edge of it the evening the tree stands in
				float up = 1.0 - (dz + 0.02) * 1.6;
				up = 1.0 / (up * up * up);
				r = 0.030 + 0.47 * up;
				g = 0.018 + 0.18 * up;
				b = 0.110 + 0.31 * up;
				float star = hash2(x + 400, row * 3 + k);
				if (star > 0.9965) {
					star = (star - 0.9965) * 285.0 * (1.0 - up);
					r += star;
					g += star * 0.9;
					b += star * 1.1;
				}
			}
			int o = (k * w + x) * 3;
			s[o] = r;
			s[o + 1] = g;
			s[o + 2] = b;
		}
	}
}

void fold_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	int pw = PAPER_W;
	int ph = PAPER_H;
	float half = pw * 0.5;
	float sx = ph / 1.5;
	float sy = ph * 0.5;
	float amount = FOLD_K;
	float wedge = 6.2831853 / FOLD_SIDES;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
		for (int x = 0; x < w; ++x) {
			float u = (x + 0.5 - w * 0.5) * px;
			float dist = math::sqrt(u * u + v * v) + 0.0001;
			float a = (math::atan2(v, u) + FOLD_TURN) / wedge + 64.0;
			a = a - math::floor(a);
			a = (a > 0.5 ? 1.0 - a : a) * wedge;
			// a level is a factor of 2.2; two of them are on the paper at once, the one coming as the other goes
			float level = math::log(dist) * 1.2683 - FOLD_FALL;
			float base = math::floor(level);
			float part = level - base;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float mix = part * part * (3.0 - 2.0 * part);
			for (int side = 0; side < 2; ++side) {
				float weight = side == 0 ? 1.0 - mix : mix;
				float q = 0.42 * math::exp((side == 0 ? part : part - 1.0) * 0.7885);
				float turn = FOLD_SLIDE + (base + side) * 0.9;
				float fu = FOLD_U + math::cos(a + turn) * q;
				float fv = FOLD_V + math::sin(a + turn) * q;
				fu = u + (fu - u) * amount;
				fv = v + (fv - v) * amount;
				float qx = half + fu * sx - 0.5;
				float qy = sy - fv * sy - 0.5;
				// over an edge of the paper it goes on as in a mirror
				qx = qx < 0.0 ? 0.0 - qx : qx;
				qy = qy < 0.0 ? 0.0 - qy : qy;
				qx = qx > pw - 1.0 ? 2.0 * (pw - 1.0) - qx : qx;
				qy = qy > ph - 1.0 ? 2.0 * (ph - 1.0) - qy : qy;
				qx = qx < 0.0 ? 0.0 : (qx > pw - 1.002 ? pw - 1.002 : qx);
				qy = qy < 0.0 ? 0.0 : (qy > ph - 1.002 ? ph - 1.002 : qy);
				int ix = cast<int>(qx);
				int iy = cast<int>(qy);
				float fx = qx - ix;
				float fy = qy - iy;
				int at = (iy * pw + ix) * 3;
				int below = at + pw * 3;
				float w00 = (1.0 - fx) * (1.0 - fy) * weight;
				float w10 = fx * (1.0 - fy) * weight;
				float w01 = (1.0 - fx) * fy * weight;
				float w11 = fx * fy * weight;
				float pr = PAPER[at] * w00 + PAPER[at + 3] * w10 + PAPER[below] * w01 + PAPER[below + 3] * w11;
				float pg = PAPER[at + 1] * w00 + PAPER[at + 4] * w10 + PAPER[below + 1] * w01 + PAPER[below + 4] * w11;
				float pb = PAPER[at + 2] * w00 + PAPER[at + 5] * w10 + PAPER[below + 2] * w01 + PAPER[below + 5] * w11;
				// every level turns the colours a little further: red to green to blue
				float hue = FOLD_HUE * (1.0 + 0.6 * (base + side + FOLD_FALL));
				float c = math::cos(hue);
				float sn = math::sin(hue) * 0.57735;
				float m = (1.0 - c) * 0.33333;
				r += pr * (c + m) + pg * (m - sn) + pb * (m + sn);
				g += pr * (m + sn) + pg * (c + m) + pb * (m - sn);
				b += pr * (m - sn) + pg * (m + sn) + pb * (c + m);
			}
			// folded paper is deeper in colour than flat
			float dark = r + g + b;
			dark = dark < 0.0 ? 0.0 : dark;
			dark = 1.0 + (dark / (dark + 0.9) * 1.25 - 1.0) * amount;
			r *= dark;
			g *= dark;
			b *= dark;
			// the mirrors' edges catch light on the beat, and rings of it run out
			float seam = (a < wedge * 0.25 ? a : wedge * 0.5 - a) * dist / px;
			seam = seam < 1.6 ? (1.6 - seam) * 0.625 : 0.0;
			float ring = math::sin((math::log(dist) - FOLD_BEAT * 1.4) * 9.0);
			ring = ring > 0.75 ? (ring - 0.75) * 4.0 : 0.0;
			float edge = amount * (seam * 0.55 + ring * 0.22) * (0.25 + FOLD_BEAT);
			s[o] = (r < 0.0 ? 0.0 : r) + edge * 1.0;
			s[o + 1] = (g < 0.0 ? 0.0 : g) + edge * 0.75;
			s[o + 2] = (b < 0.0 ? 0.0 : b) + edge * 0.95;
			o += 3;
		}
	}
}

// the fold at beats since the save, in the slow beat and then in the quick one
void fold_view(float b) {
	// it closes a pair of mirrors at a time
	float step = b < 0.0 ? 0.0 : b;
	int pairs = math::clamp(math::ifloor(step * 0.5) + 1, 1, GROOVE / 2);
	FOLD_SIDES = pairs * 2.0;
	FOLD_K = smooth(0.0, 1.2, b);
	FOLD_BEAT = falloff(fract(b) * 3.0);
	FOLD_TURN = 0.16 * step + 0.10 * (math::ifloor(step) + smooth(0.0, 0.4, fract(step))) + 1.5708;
	FOLD_SLIDE = 0.55 + 0.05 * step;
	FOLD_FALL = 0.045 * step + 0.0075 * step * step;
	FOLD_HUE = 0.55 * smooth(2.0, 12.0, b) * math::sin(b * 0.22);
	SATURATION = 1.18 + 0.35 * smooth(0.0, 4.0, b);
	FOLD_U = 0.02;
	FOLD_V = 0.22;
	FL_AT = b;
	FL_RISE = smooth(2.0, 5.0, b) * (1.0 + 0.22 * FOLD_BEAT);
	FOLD_TURN += track(FL_ROUND, b);
}

class FoldShot : Shot {
	FoldShot() : Shot("the fold", 4, QUICK) {}
	void prepare(float t) override {
		float b = t / QUICK;
		// the world under it goes on at its own pace
		BEAT = SLOW;
		BOIL_STEP = 8;
		tree_view(56.0 + t / SLOW);
		BOIL_STEP = 2;
		BEAT = QUICK;
		fold_view(8.0 + b);
		FOLD_FALL += 0.02 * b + 0.012 * b * b;
		EXPOSURE += 0.35 * FOLD_BEAT;
		SPLIT = 1.0 + 3.0 * FOLD_BEAT;
		WASH = 0.8 * smooth(14.9, 16.0, b);
	}
	void paint(array<array<float>>& target) override { fold_tree(target); }
}
