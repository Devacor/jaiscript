// 10  THE TREE. The light goes into the rock, the rock breaks and throws its fire over the clouds, and out of the wound
// grows what the light was: one function that calls itself. It flowers on one beat.

using math::vec3;

int LIMB = 10;                 // floats a limb: from, to, thickness, when it grows, for how long, thickness at its end
array<float> LIMBS;
int PUFF = 10;                 // floats a blossom: where, size, when, shade, which way it faces, chance
array<float> PUFFS;
int TREE_SEED = 0;
float chance() { ++TREE_SEED; return hash1(TREE_SEED * 7 + 5); }

void grow(vec3 at, vec3 way, float length, float thick, float beat, int level) {
	// a branch bends toward the light as it goes
	int parts = level == 0 ? 4 : (level > 4 ? 2 : 3);
	float speed = level == 0 ? 1.0 : 0.62;
	for (int i = 0; i < parts; ++i) {
		way = math::normalize(way + vec3((chance() - 0.5) * 0.42, (chance() - 0.30) * 0.30, (chance() - 0.5) * 0.42));
		vec3 to = at + way * (length / parts);
		float a = thick * (1.0 - 0.36 * i / parts);
		float b = thick * (1.0 - 0.36 * (i + 1) / parts);
		LIMBS.append([at.x, at.y, at.z, to.x, to.y, to.z, a, beat, speed, b]);
		at = to;
		beat += speed;
		if (level >= 4 && i > 0) { blossom(at, beat, 0.30); }
		if (level > 1 && i == 1 && chance() > 0.45) { grow(at, math::normalize(way + vec3(chance() - 0.5, 0.1, chance() - 0.5) * 1.9), length * 0.62, thick * 0.45, beat + 0.3, level + 2); }
	}
	if (level >= 6 || length < 0.16) {
		for (int i = 0; i < 3; ++i) { blossom(at, beat, 0.42); }
		return;
	}
	int arms = level == 0 ? 4 : (chance() > 0.55 ? 3 : 2);
	float turn = chance() * math::tau;
	for (int i = 0; i < arms; ++i) {
		float a = turn + i * math::tau / arms + (chance() - 0.5) * 0.7;
		float open = level == 0 ? 0.95 : 0.72;
		vec3 side = vec3(math::cos(a), 0.10, math::sin(a));
		grow(at, math::normalize(way * (level == 0 ? 0.62 : 0.80) + side * open), length * (0.70 + 0.16 * chance()), thick * (arms == 2 ? 0.66 : 0.58), beat + 0.1 * i, level + 1);
	}
}

void blossom(vec3 at, float beat, float spread) {
	float x = at.x + (chance() - 0.5) * spread * 2.0;
	float y = at.y + (chance() - 0.4) * spread * 1.6;
	float z = at.z + (chance() - 0.5) * spread * 2.0;
	PUFFS.append([x, y, z, 0.12 + 0.10 * chance(), beat, chance(), 0.0, 1.0, 0.0, chance()]);
}

void plant() {
	LIMBS = [];
	PUFFS = [];
	TREE_SEED = 40;
	grow(vec3(0.0, ROCK_TOP - 0.25, 0.0), vec3(0.05, 1.0, 0.0), 2.7, 0.36, 4.5, 0);
	// each blossom faces away from the middle of the crown
	float cx = 0.0;
	float cy = 0.0;
	float cz = 0.0;
	int n = PUFFS.size() / PUFF;
	for (int i = 0; i < n; ++i) {
		cx += PUFFS[i * PUFF] / n;
		cy += PUFFS[i * PUFF + 1] / n;
		cz += PUFFS[i * PUFF + 2] / n;
	}
	for (int i = 0; i < n; ++i) {
		vec3 out = vec3(PUFFS[i * PUFF] - cx, (PUFFS[i * PUFF + 1] - cy) * 1.3 + 0.3, PUFFS[i * PUFF + 2] - cz);
		out = math::normalize(out) * math::min(1.0, math::length(out) / 3.0);
		PUFFS[i * PUFF + 6] = out.x;
		PUFFS[i * PUFF + 7] = out.y;
		PUFFS[i * PUFF + 8] = out.z;
	}
}

// ------------------------------------------------------------- on the screen ---

float TREE_B = 0.0;            // the beat of the tree
float TREE_BURST = 23.0;       // when it flowers
float ERUPT = 5.0;             // the beat of the shot the rock breaks on
int DRAWN = 10;                // floats an item on screen: two ends with their radii, colour, how far
array<float> DRAW;
array<int> DRAW_ORDER;
array<int> TREE_PARTS = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15];

// what it does without any wind: each limb slowly, for itself
float sway(float x, float y, float z) {
	float up = y - ROCK_TOP;
	return up * up * (0.0060 * math::sin(TREE_B * 0.9 + x * 1.1 + z * 0.8) + 0.0045 * math::sin(TREE_B * 1.5 - x * 0.9 + z * 1.3 + y));
}

// The wind plays with it: a gust every two beats, no two as strong as each other. It comes from the right and takes its
// time to cross the crown. `side` is how far along its way a place is.
float gust_size(int i) { return 0.45 + 0.75 * hash1(i * 7 + 3); }
float gust(float side, float b) {
	float at = (b + ERUPT) * 0.5 - side * 0.16 + 8.0;
	int i = cast<int>(at);
	at -= i;
	return gust_size(i) * smooth(0.0, 0.16, at) * falloff(at * 3.4) * 1.7;
}
// how far it bends the wood at a place: the higher the further, and the later
float bent(float side, float up, float b) { return up * up * 0.017 * gust(side + 0.45 * up, b); }
// What a clump of leaves does with it, `late` beats after the wood: some take it full on, some hardly. It is pushed, and
// swings back past where it hung
float tossed(float side, float late, float own, float b) {
	return (0.45 + 1.0 * own) * (gust(side, b - late) - (0.25 + 0.30 * own) * gust(side, b - late - 0.65 - 0.35 * own));
}
float lateness(float x, float y, float z) { return 1.5 * noise(x * 1.5 + 40.0, y * 1.5 + z * 1.1 + 40.0); }
// how much of it there is to feel: twigs little, leaves half of it, blossom all
float windy(float b) { return 0.55 * smooth(4.0, 13.0, b) + 0.45 * smooth(TREE_BURST, TREE_BURST + 2.0, b); }

// a sixteenth of the tree, projected and lit
array<float> tree_part(int part) {
	array<float> result;
	int limbs = LIMBS.size() / LIMB;
	int puffs = PUFFS.size() / PUFF;
	result.resize((limbs / 16 + puffs / 16 + 2) * DRAWN);
	int n = 0;
	float b = TREE_B;
	float ax = EYE[0]; float ay = EYE[1]; float az = EYE[2];
	float bx = EYE[3]; float by = EYE[4]; float bz = EYE[5];
	float cx = EYE[6]; float cy = EYE[7]; float cz = EYE[8];
	float f2 = EYE_F * EYE_F;
	float age = smooth(4.0, 26.0, b);
	int few = DETAIL < 0.5 ? 3 : 1;
	float wind = windy(b);
	float time = b * BEAT;
	float wx = 0.0 - ax;
	float wz = 0.0 - az;
	float bigger = DETAIL < 0.5 ? 1.5 : 1.0;
	for (int i = limbs * part / 16; i < limbs * (part + 1) / 16; ++i) {
		if (few > 1 && LIMBS[i * LIMB + 6] < 0.05) { continue; }
		int o = i * LIMB;
		float born = LIMBS[o + 7];
		float g = (b - born) / LIMBS[o + 8];
		if (g <= 0.0) { continue; }
		g = g > 1.0 ? 1.0 : g;
		float x0 = LIMBS[o] + sway(LIMBS[o], LIMBS[o + 1], LIMBS[o + 2]) - EYE_X;
		float y0 = LIMBS[o + 1] - EYE_Y;
		float z0 = LIMBS[o + 2] - EYE_Z;
		float x1 = LIMBS[o] + (LIMBS[o + 3] - LIMBS[o]) * g - EYE_X;
		float y1 = y0 + (LIMBS[o + 4] - LIMBS[o + 1]) * g;
		float z1 = z0 + (LIMBS[o + 5] - LIMBS[o + 2]) * g;
		x1 += sway(x1 + EYE_X, y1 + EYE_Y, z1 + EYE_Z);
		float push = wind * bent(LIMBS[o] * wx + LIMBS[o + 2] * wz, LIMBS[o + 1] - ROCK_TOP, b);
		x0 += push * wx;
		z0 += push * wz;
		push = wind * bent((x1 + EYE_X) * wx + (z1 + EYE_Z) * wz, y1 + EYE_Y - ROCK_TOP, b);
		x1 += push * wx;
		z1 += push * wz;
		float d0 = (cx * x0 + cy * y0 + cz * z0) / f2;
		float d1 = (cx * x1 + cy * y1 + cz * z1) / f2;
		if (d0 < 0.1 || d1 < 0.1) { continue; }
		float grown = (0.25 + 0.75 * smooth(0.0, 9.0, b - born)) * (0.55 + 0.45 * age);
		// the light it took in still runs up through it
		float run = (b - born) * 0.55;
		float glow = 3.2 * falloff(run * 1.7) + 0.9 * falloff(math::abs(fract(b * 0.5 - born * 0.12) - 0.1) * 26.0) * (1.0 - smooth(22.0, 26.0, b));
		result[n] = (ax * x0 + ay * y0 + az * z0) / d0;
		result[n + 1] = (bx * x0 + by * y0 + bz * z0) / d0;
		result[n + 2] = LIMBS[o + 6] * grown / d0;
		result[n + 3] = (ax * x1 + ay * y1 + az * z1) / d1;
		result[n + 4] = (bx * x1 + by * y1 + bz * z1) / d1;
		result[n + 5] = LIMBS[o + 9] * grown * g / d1;
		result[n + 6] = 0.040 + 1.6 * glow;
		result[n + 7] = 0.020 + 0.85 * glow;
		result[n + 8] = 0.026 + 0.30 * glow;
		result[n + 9] = d0;
		n += DRAWN;
	}
	float to_burst = b - TREE_BURST;
	float against = (cx * CL_SX + cz * CL_SZ) / EYE_F;
	against = against < 0.0 ? 0.0 : against;
	for (int i = puffs * part / 16; i < puffs * (part + 1) / 16; i += few) {
		int o = i * PUFF;
		float luck = PUFFS[o + 9];
		float bud = b - PUFFS[o + 4] - 0.5;
		if (bud <= 0.0) { continue; }
		// a bud, then open, all within a beat of the burst, from the middle outward
		float open = to_burst * 1.6 - luck * 0.7;
		open = open < 0.0 ? 0.0 : (open > 1.0 ? 1.0 : open);
		open = open * open * (3.0 - 2.0 * open);
		float pop = open * (1.0 + 0.5 * falloff(math::abs(to_burst - 0.6) * 3.0));
		float size = PUFFS[o + 3] * ((bud > 1.0 ? 1.0 : bud) * 0.32 + 0.98 * pop);
		float y = PUFFS[o + 1];
		// every tuft is pushed and rustles for itself, in its own time, and what the gust has just reached shows its pale side
		float side = PUFFS[o] * wx + PUFFS[o + 2] * wz;
		float late = lateness(PUFFS[o], y, PUFFS[o + 2]) + 0.35 * luck;
		float swing = wind * tossed(side, late, PUFFS[o + 5], b);
		float blow = swing < 0.0 ? 0.0 : swing;
		float flutter = math::sin(time * (9.0 + 5.0 * luck) + luck * 61.0);
		float drift = 0.035 * wind * math::sin(time * (1.3 + 1.1 * PUFFS[o + 5]) + luck * 40.0);
		float push = wind * bent(side, y - ROCK_TOP, b) + 0.36 * swing + drift + (0.018 * wind + 0.085 * blow) * flutter;
		float x0 = PUFFS[o] + sway(PUFFS[o], y, PUFFS[o + 2]) + push * wx - EYE_X;
		float y0 = y + (0.014 * wind + 0.075 * blow) * math::sin(time * (11.0 + 4.0 * PUFFS[o + 5]) + luck * 97.0) - 0.05 * blow - EYE_Y;
		float z0 = PUFFS[o + 2] + push * wz - EYE_Z;
		float d0 = (cx * x0 + cy * y0 + cz * z0) / f2;
		if (d0 < 0.2) { continue; }
		float facing = PUFFS[o + 6] * CL_SX * 1.5 + PUFFS[o + 7] * (CL_SY + 0.55) + PUFFS[o + 8] * CL_SZ;
		float lit = facing < 0.0 ? 0.0 : facing;
		lit = lit * (0.55 + 0.9 * PUFFS[o + 5]);
		float inside = 1.0 - (PUFFS[o + 6] * PUFFS[o + 6] + PUFFS[o + 7] * PUFFS[o + 7] + PUFFS[o + 8] * PUFFS[o + 8]);
		inside = inside < 0.0 ? 0.0 : inside;
		// lit from behind, what stands out at the crown's edge glows through
		float edge = PUFFS[o + 6] * cx + PUFFS[o + 8] * cz;
		edge = edge < 0.0 ? 0.0 - edge : edge;
		edge = (1.0 - edge) * (1.0 - inside);
		lit += edge * edge * edge * edge * 1.1 * against;
		float pale = (0.05 * wind + 0.55 * blow) * (0.5 + 0.5 * flutter);
		lit += pale * (1.0 - 0.5 * inside);
		size *= 1.0 + 0.16 * blow * flutter;
		float dark = 0.22 + 0.78 * (1.0 - inside);
		float flash = 1.6 * open * falloff((to_burst < 0.0 ? 0.0 : to_burst) * 0.9);
		// leaf green before, blossom after
		float tone = PUFFS[o + 5];
		float r = (0.34 + 0.40 * tone * tone + lit * 2.7) * dark + flash;
		float g = (0.045 + 0.13 * tone * tone + lit * 1.45) * dark + flash * 0.55;
		float c = (0.17 + 0.20 * tone * tone + lit * 1.05) * dark + flash * 0.5;
		float gr = 0.05 + lit * 0.75;
		float gg = 0.09 + lit * 0.95;
		float gb = 0.03 + lit * 0.18;
		float u = (ax * x0 + ay * y0 + az * z0) / d0;
		float v = (bx * x0 + by * y0 + bz * z0) / d0;
		float rad = size * bigger / d0;
		result[n] = u;
		result[n + 1] = v;
		result[n + 2] = rad;
		result[n + 3] = u;
		result[n + 4] = v;
		result[n + 5] = rad;
		result[n + 6] = gr + (r - gr) * open;
		result[n + 7] = gg + (g - gg) * open;
		result[n + 8] = gb + (c - gb) * open;
		result[n + 9] = d0 - 0.12;
		n += DRAWN;
	}
	result.resize(n);
	return result;
}

void tree_prepare() {
	DRAW = [];
	auto parts = parallel_transform(TREE_PARTS, tree_part);
	for (const auto& p : parts) { DRAW.append(p); }
	far_first(DRAW, DRAWN, DRAW_ORDER);
}

// far ones first: a counting sort on 64 depths. The depth is the tenth float of each
void far_first(const array<float>& drawn, int each, array<int>& order) {
	int n = drawn.size() / each;
	float near = 1000.0;
	float far = 0.0;
	for (int i = 0; i < n; ++i) {
		float d = drawn[i * each + 9];
		near = d < near ? d : near;
		far = d > far ? d : far;
	}
	float k = 63.0 / (far - near + 0.001);
	array<int> count;
	count.resize(65);
	for (int i = 0; i < n; ++i) { count[cast<int>((far - drawn[i * each + 9]) * k) + 1] += 1; }
	for (int i = 1; i < 65; ++i) { count[i] += count[i - 1]; }
	order.resize(n);
	for (int i = 0; i < n; ++i) {
		int c = cast<int>((far - drawn[i * each + 9]) * k);
		order[count[c]] = i * each;
		count[c] += 1;
	}
}

void tree_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float py = 2.0 / h;
	float top = 1.0 - row * 3 * py;
	float bottom = top - 3.0 * py;
	// a pixel is 4 wide to 3... twice as wide as a third of a cell is high: measure in screen units, both ways alike
	int count = DRAW_ORDER.size();
	float half = w * 0.5;
	for (int q = 0; q < count; ++q) {
		int o = DRAW_ORDER[q];
		float v0 = DRAW[o + 1];
		float r0 = DRAW[o + 2];
		float v1 = DRAW[o + 4];
		float r1 = DRAW[o + 5];
		float hi = v0 + r0 > v1 + r1 ? v0 + r0 : v1 + r1;
		float lo = v0 - r0 < v1 - r1 ? v0 - r0 : v1 - r1;
		if (lo - py > top || hi + py < bottom) { continue; }
		float u0 = DRAW[o];
		float u1 = DRAW[o + 3];
		float right = u0 + r0 > u1 + r1 ? u0 + r0 : u1 + r1;
		float left = u0 - r0 < u1 - r1 ? u0 - r0 : u1 - r1;
		int x0 = cast<int>((left - px) / px + half);
		int x1 = cast<int>((right + px) / px + half) + 1;
		x0 = x0 < 0 ? 0 : x0;
		x1 = x1 > w ? w : x1;
		if (x0 >= x1) { continue; }
		float du = u1 - u0;
		float dv = v1 - v0;
		float len2 = du * du + dv * dv;
		float cr = DRAW[o + 6];
		float cg = DRAW[o + 7];
		float cb = DRAW[o + 8];
		for (int k = 0; k < 3; ++k) {
			float y = top - (k + 0.5) * py;
			int at = (k * w + x0) * 3;
			for (int x = x0; x < x1; ++x) {
				float u = (x + 0.5 - half) * px;
				float a = u - u0;
				float b = y - v0;
				float along = len2 > 0.0000001 ? (a * du + b * dv) / len2 : 0.0;
				along = along < 0.0 ? 0.0 : (along > 1.0 ? 1.0 : along);
				a -= du * along;
				b -= dv * along;
				float r = r0 + (r1 - r0) * along;
				float d = math::sqrt(a * a + b * b);
				float cover = (r - d) / py + 0.5;
				// thinner than a pixel is fainter
				float most = r * 2.2 / py;
				cover = cover > 1.0 ? 1.0 : cover;
				cover = cover > most ? most : cover;
				if (cover > 0.0) {
					s[at] += (cr - s[at]) * cover;
					s[at + 1] += (cg - s[at + 1]) * cover;
					s[at + 2] += (cb - s[at + 2]) * cover;
				}
				at += 3;
			}
		}
	}
	sprites_strip(s, false);
}

// how many gusts have gone by, the last of them as far as it has come
float gusts_until(float b) {
	float at = (b + ERUPT) * 0.5 + 8.0;
	int i = cast<int>(at);
	return i + smooth(0.0, 0.7, at - i);
}

// once it has flowered the wind takes some of it: once round the crown, then past the camera and out of the picture
void petals(float b) {
	int puffs = PUFFS.size() / PUFF;
	float since = b - TREE_BURST;
	if (since < 0.0) { return; }
	float cx = EYE_X;
	float cz = EYE_Z;
	float cd = math::sqrt(cx * cx + cz * cz);
	cx /= cd;
	cz /= cd;
	int count = cast<int>(760 * DETAIL);
	float wx = 0.0 - EYE[0];
	float wz = 0.0 - EYE[2];
	float blown = gusts_until(b);
	// these are still held: they turn over in the wind and stay where they are
	float time = b * BEAT;
	float wind = windy(b);
	for (int i = 0; i < count / 2; ++i) {
		int o = (i * 37 % puffs) * PUFF;
		float x = PUFFS[o];
		float y = PUFFS[o + 1];
		float z = PUFFS[o + 2];
		float side = x * wx + z * wz;
		float swing = tossed(side, lateness(x, y, z) + 0.35 * PUFFS[o + 9], PUFFS[o + 5], b);
		float blow = swing < 0.0 ? 0.0 : swing;
		float push = wind * bent(side, y - ROCK_TOP, b) + 0.38 * swing;
		float own = i * 2.399;
		x += PUFFS[o + 6] * 0.20 + push * wx;
		z += PUFFS[o + 8] * 0.20 + push * wz;
		y += PUFFS[o + 7] * 0.20 + 0.10 * blow * math::sin(time * 13.0 + own);
		auto p = see(x, y, z);
		if (p[2] <= 0.0) { continue; }
		float flip = math::sin(time * (3.0 + 2.0 * hash1(i + 5)) + own + 5.0 * blow);
		flip = flip < 0.0 ? 0.0 - flip : flip;
		float k = (0.25 + 1.5 * flip * (0.35 + 0.9 * blow)) * smooth(0.6, 2.0, since);
		float size = 0.055 * p[2];
		sprite(1, p[0], p[1], size * (0.5 + 0.7 * (1.0 - flip)), size * (0.5 + 0.7 * flip), 1.30 * k, 0.52 * k, 0.72 * k, 0.75 * smooth(0.6, 2.0, since));
	}
	for (int i = 0; i < count; ++i) {
		float life = hash1(i + 60) < 0.5 ? 8.0 : 10.0;
		// the first breath of wind takes many at once, and after it they keep coming
		float first = i * 3 < count ? 0.4 + 1.6 * hash1(i + 900) : 2.0 * math::ifloor(1.0 + 6.0 * hash1(i + 900)) + 0.5 * hash1(i + 1700);
		float age = since - first;
		if (age < 0.0) { continue; }
		int o = cast<int>(hash1(i + 4000 + cast<int>(age / life) * 977) * puffs) * PUFF;
		age = age - math::floor(age / life) * life;
		float s1 = age * BEAT;
		float loose = smooth(0.0, 2.0, age);
		// a whirl that opens as it goes
		float px = PUFFS[o];
		float pz = PUFFS[o + 2];
		float r = math::sqrt(px * px + pz * pz) + 0.6 * s1 * (0.3 + hash1(i + 31));
		float a = math::atan2(pz, px) + 0.85 * s1 * (0.6 + 0.6 * hash1(i + 77)) * loose;
		float turn = s1 * 2.4 + i;
		float toward = 0.42 * s1 * s1 * (0.25 + 0.9 * hash1(i + 33));
		float x = math::cos(a) * r + cx * toward + 0.2 * loose * math::sin(turn);
		float z = math::sin(a) * r + cz * toward + 0.2 * loose * math::cos(turn);
		float y = PUFFS[o + 1] - 0.20 * s1 + 0.9 * (hash1(i + 53) - 0.45) * s1 * 0.6 + 0.16 * math::cos(turn * 0.8);
		// each gust takes them along, and over once
		float along = 0.55 * (0.4 + 0.9 * hash1(i + 19)) * (blown - gusts_until(b - age)) * loose;
		float spin = gust(x * wx + z * wz, b) * loose;
		along += 0.30 * spin * math::sin(turn * 2.0);
		x += along * wx;
		z += along * wz;
		y += 0.34 * spin * math::cos(turn * 2.0) + 0.12 * spin;
		auto p = see(x, y, z);
		if (p[2] <= 0.0 || p[2] > 2.4) { continue; }
		float flip = math::abs(math::sin(turn * 1.6));
		float show = smooth(0.0, 0.5, age) * (1.0 - smooth(life - 1.0, life, age));
		float k = (0.50 + 1.4 * flip) * show;
		float size = 0.095 * p[2];
		sprite(1, p[0], p[1], size * (0.45 + 0.75 * (1.0 - flip)), size * (0.45 + 0.75 * flip), 1.30 * k, 0.42 * k, 0.55 * k, show);
	}
}

// the eruption: fire thrown out of the summit, each ember on its own arc, falling into the clouds
void embers(float b) {
	float since = (b - ERUPT) * BEAT;
	if (since < 0.0 || since > 9.0) { return; }
	int count = cast<int>(900 * DETAIL);
	for (int i = 0; i < count; ++i) {
		// most of them with the first blow, the rest in spurts on the beat
		float first = i % 5 < 3 ? 0.10 * hash1(i + 3) : (i % 8) * BEAT + 0.08 * hash1(i + 3);
		float age = since - first;
		if (age < 0.0) { continue; }
		float a = i * 2.39996 + hash1(i);
		float out = 0.6 + 6.5 * hash1(i + 11) * hash1(i + 12);
		float up = 6.0 + 7.5 * hash1(i + 13);
		float life = 2.2 + 1.8 * hash1(i + 17);
		if (age > life) { continue; }
		float cool = age / life;
		float x = math::cos(a) * (0.2 + out * age);
		float z = math::sin(a) * (0.2 + out * age);
		float y = ROCK_TOP + up * age - 3.1 * age * age;
		auto p = see(x, y, z);
		if (p[2] <= 0.0 || p[2] > 2.2) { continue; }
		// a streak as long as it is fast
		float before = age - 0.05;
		auto q = see(math::cos(a) * (0.2 + out * before), ROCK_TOP + up * before - 3.1 * before * before, math::sin(a) * (0.2 + out * before));
		float size = (0.055 + 0.07 * hash1(i + 19)) * p[2];
		float k = 4.0 * (1.0 - cool) * (1.0 - cool) + 0.4;
		float long = math::abs(p[1] - q[1]) * 0.5 + size;
		sprite(0, (p[0] + q[0]) * 0.5, (p[1] + q[1]) * 0.5, size * 1.6 + math::abs(p[0] - q[0]) * 0.5, long * 1.3, 2.4 * k, 1.00 * k * (1.0 - 0.7 * cool), 0.06 * k * (1.0 - cool), 0.3);
	}
	// the column of light it stands in at first
	float blow = falloff(since * 1.3);
	auto foot = see(0.0, ROCK_TOP, 0.0);
	auto head = see(0.0, ROCK_TOP + 26.0 * smooth(0.0, 0.5, since), 0.0);
	if (foot[2] > 0.0 && head[2] > 0.0) {
		sprite(0, foot[0], (foot[1] + head[1]) * 0.5, 0.9 * foot[2] * (0.4 + blow), (head[1] - foot[1]) * 0.75, 3.6 * blow, 1.9 * blow, 0.5 * blow, 0.0);
		sprite(0, foot[0], foot[1], 3.6 * foot[2], 2.4 * foot[2], 3.0 * blow, 1.2 * blow, 0.35 * blow, 0.0);
	}
}

// what the summit does at beat b of the tree, for this shot and the edit after it
void tree_view(float b) {
	sprites_clear();
	summit_view(b + 44.0);
	birds_over(b + 44.0);
	surfer(b + 44.0);
	float since = (b - ERUPT) * BEAT;
	// dusk, for as long as the rock burns
	CL_DAY = 1.0 - 0.90 * smooth(0.5, ERUPT - 0.5, b) * (1.0 - smooth(ERUPT + 6.0, ERUPT + 15.0, b));
	CL_VEINS = smooth(1.6, 2.0, b) * (1.0 - smooth(ERUPT + 3.0, ERUPT + 9.0, b)) * (1.0 + 1.6 * smooth(3.0, ERUPT, b));
	CL_RUN = 1.6 * math::max(0.0, b - 1.6);
	CL_GREEN = -0.9 + 2.0 * smooth(ERUPT + 2.0, ERUPT + 9.0, b) + 1.7 * smooth(ERUPT + 9.0, ERUPT + 22.0, b);
	if (since >= 0.0) {
		SHOCK_R = 2.0 + 17.0 * since;
		SHOCK_K = 1.15 * falloff(since * 0.42);
		SHOCK_K = SHOCK_K < 0.03 ? 0.0 : SHOCK_K;
		LAMP3_X = 0.0;
		LAMP3_Y = ROCK_TOP + 2.0;
		LAMP3_Z = 0.0;
		LAMP3_K = 15.0 * falloff(since * 0.6) + 6.0 * falloff(fract(b) * 3.0) * falloff(since * 0.35);
		LAMP3_WIDE = 9.0;
		LAMP3_K = LAMP3_K < 0.05 ? 0.0 : LAMP3_K;
		SPLIT = 5.0 * falloff(since * 2.0);
		EXPOSURE += 0.35 * falloff(since * 2.5);
		// the blow shakes the camera
		float shake = 0.05 * falloff(since * 2.2);
		EYE[6] += shake * math::sin(since * 83.0);
		EYE[7] += shake * math::sin(since * 71.0 + 1.0);
	} else {
		// it trembles before it goes
		float shake = 0.010 * smooth(2.0, ERUPT, b);
		EYE[6] += shake * math::sin(b * 60.0);
		EYE[7] += shake * math::sin(b * 47.0);
	}
	embers(b);
	float grown = b - ERUPT;
	petals(grown);
	TREE_B = grown;
	tree_prepare();
}

class TreeShot : Shot {
	TreeShot() : Shot("the tree", 10, SLOW) {}
	void prepare(float t) override { tree_view(t / BEAT); }
	void paint(array<array<float>>& target) override { brush(target, Brush::TREE); }
}

// -------------------------------------------------------------- the third ---
class ThirdEdit : EditShot {
	ThirdEdit() : EditShot("third edit", 2) {}
	void behind(float t, float b) override {
		// among the mirrors nobody sees how fast the clouds boil
		BOIL_STEP = b >= SAVE_AT + 2.0 ? 8 : 2;
		tree_view(b + 40.0);
		BOIL_STEP = 2;
		fold_view(b - SAVE_AT);
	}
	void paint(array<array<float>>& target) override {
		// from the second pair of mirrors on nothing of the picture itself is left
		if (SHOT_T >= (SAVE_AT + 2.0) * BEAT) {
			fold_tree(target);
			return;
		}
		brush(target, Brush::TREE);
		if (SHOT_T >= SAVE_AT * BEAT) { fold(target); }
	}
}
