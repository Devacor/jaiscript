// 13  THE CAVE. The middle of the fold opens on the dark, and the cursor is the lamp we dive with: along a winding
// passage of blue-grey rock, between what hangs and what stands in it, through a crack hardly wider than we are, over an
// edge and down, and out into a hall with a lake in it. Something is measuring the place: lines of light lie across the
// rock and step on with the beat. The further in, the more of them, and the more of the light is theirs.

using math::vec2;
using math::vec4;

int CV_GRAIN = 4;              // places of the way baked for each unit of it
int CV_LONG = 124;
array<vec4> CV_WAY;            // for each: the middle x and y, the half width and height ...
array<vec2> CV_FLOOR;          // ... the floor, and how short a step is
array<float> CV_PATH;          // and where we go through it: x, y
array<float> CV_ROAD;          // how far in we are, 32 to a beat
array<vec4> CV_STONES;         // what hangs and stands in the passage, one to a cell of a grid: x, z, the two tips ...
array<float> CV_THICK;         // ... and how thick it is; behind them those of the hall, where the cells are wider
int CV_PILLARS = 16 * 44;
float CV_CELL = 1.5;
float CV_WIDE = 3.4;
float CV_HALL = 59.0;          // from here on the grid is the hall's
float CV_WATER = -16.4;        // the lake
float CV_T = 0.0;
float CV_BEAT = 0.0;
float CV_LX = 0.0;             // the lamp
float CV_LY = 0.0;
float CV_LZ = 0.0;
float CV_LAMP = 1.0;
float CV_AIR = 0.0;            // in the hall there is air to see: what is far is lost in it
float CV_HEAD = 1.0;           // the light we carry ourselves
float CV_LINES = 0.0;          // how much light the lines give: the thin of them ...
float CV_GLOW = 0.0;           // ... and what they throw on the rock beside them
float CV_TRIP = 0.0;           // 0: one cold blue, and straight. 1: all colours, and they bend
float CV_SWEEP = 0.0;          // how far they have moved
float CV_SPARSE = 1.0;         // 1: all of them are there, 2: every other one, 4: every fourth
float CV_SHIFT = 0.0;          // every one of them changes its colour on the way
float CV_CHASE = 0.0;          // the brighter ones run ahead of the others: where they are
float CV_WAVE = 0.0;           // how far from us the hall has been measured
float CV_LEFT = 0.0;           // the lines stay from here on: the echo that comes home leaves them behind it
float CV_PING = 0.0;           // a call goes out into the rock and comes back: how far it is ...
float CV_PING_K = 0.0;         // ... how bright ...
float CV_PING_WAY = 1.0;       // ... and which way it runs
float CV_DANCE = 0.0;          // on the beat the lines jump, every time in another figure
float CV_FIGURE = 0.0;
float CV_TEAR = 0.0;
float CV_DAY = 0.0;            // the light at the end

array<float> CV_PACE = [0.0, 4.6, 4.0, 3.0, 8.0, 2.7, 11.5, 1.9, 14.0, 2.2, 15.5, 3.2, 17.0, 3.9, 19.0, 2.9, 21.0, 2.1, 25.0, 3.4, 28.0, 4.6, 30.0, 7.0, 32.0, 14.0];
array<float> CV_MID_X = [0.0, 0.0, 5.0, 0.0, 11.0, 2.9, 17.0, -1.2, 23.0, -4.0, 29.0, -1.4, 34.0, 0.3, 39.0, 1.0, 46.0, 2.0, 54.0, 2.0, 62.0, 0.0, 88.0, 0.0, 96.0, 1.5, 106.0, 3.0, 124.0, 3.0];
array<float> CV_MID_Y = [0.0, 0.0, 8.0, -0.6, 16.0, 0.9, 23.0, 0.1, 30.0, -0.7, 38.0, 0.6, 44.0, 0.5, 47.5, -1.8, 53.0, -9.6, 57.0, -12.4, 63.0, -13.0, 84.0, -12.6, 93.0, -9.5, 102.0, -2.0, 112.0, 7.0, 124.0, 16.0];
array<float> CV_HALF_W = [0.0, 2.7, 7.0, 2.0, 13.0, 1.7, 19.0, 2.2, 25.0, 1.5, 29.5, 0.80, 34.0, 0.72, 37.5, 1.2, 41.0, 2.5, 46.0, 2.5, 53.0, 2.7, 58.0, 5.0, 64.0, 11.0, 80.0, 12.0, 87.0, 8.0, 94.0, 3.6, 103.0, 2.6, 124.0, 2.4];
array<float> CV_HALF_H = [0.0, 2.0, 7.0, 1.6, 13.0, 1.9, 19.0, 1.5, 25.0, 1.4, 29.5, 1.6, 34.0, 1.6, 37.5, 1.4, 41.0, 2.3, 46.0, 3.3, 53.0, 3.5, 58.0, 5.0, 64.0, 8.5, 80.0, 9.0, 87.0, 7.5, 94.0, 3.8, 103.0, 2.8, 124.0, 2.6];
array<float> CV_GO_X = [0.0, 0.0, 6.0, 0.4, 11.0, -0.5, 16.0, 0.5, 21.0, -0.5, 26.0, 0.3, 30.0, 0.0, 36.0, 0.0, 41.0, -0.5, 47.0, 0.3, 54.0, 0.0, 60.0, -1.5, 67.0, -4.2, 74.0, 0.5, 81.0, 3.6, 88.0, 0.5, 95.0, 0.0];
array<float> CV_GO_Y = [0.0, 0.1, 6.0, -0.3, 12.0, 0.4, 18.0, -0.2, 24.0, 0.2, 30.0, 0.2, 36.0, 0.0, 41.0, -0.3, 45.0, 0.6, 50.0, 0.4, 57.0, 0.0, 62.0, -1.4, 68.0, -2.2, 75.0, -1.0, 82.0, 0.8, 90.0, 0.4, 96.0, 0.0];
array<float> CV_ROLL = [0.0, -0.7, 3.0, 0.35, 6.0, -0.5, 8.5, 0.35, 10.0, 0.2, 12.0, 1.35, 14.0, 1.45, 15.8, 0.1, 17.5, -0.45, 19.5, 0.3, 22.0, -0.25, 25.0, 0.30, 28.0, -0.45, 30.0, 0.4, 32.0, 2.4];

float cave_along(float b) {
	float at = math::clamp(b * 32.0, 0.0, CV_ROAD.size() - 1.01);
	int i = cast<int>(at);
	return CV_ROAD[i] + (CV_ROAD[i + 1] - CV_ROAD[i]) * (at - i);
}

array<float> cave_place(float z) {
	float at = math::clamp(z, 0.0, CV_LONG - 1.0) * CV_GRAIN;
	int i = cast<int>(at);
	float f = at - i;
	i *= 2;
	return [CV_PATH[i] + (CV_PATH[i + 2] - CV_PATH[i]) * f, CV_PATH[i + 1] + (CV_PATH[i + 3] - CV_PATH[i + 1]) * f, z];
}

// one stone to a cell: a tip that hangs, a tip that stands, and never one in our way
void cave_stones(float cell, int across, int along, float from, float chance, float thick) {
	for (int j = 0; j < along; ++j) {
		for (int i = 0; i < across; ++i) {
			int seed = j * 211 + i * 17 + (from > 0.0 ? 9001 : 0);
			float x = (i - across / 2 + 0.5 + 0.44 * (hash1(seed) - 0.5)) * cell;
			float z = from + (j + 0.5 + 0.44 * (hash1(seed + 1) - 0.5)) * cell;
			auto stone = vec4(x, z, 1000.0, -1000.0);
			CV_THICK.push(thick * (0.7 + 0.8 * hash1(seed + 2)));
			vec4 way = CV_WAY[cast<int>(math::clamp(z, 0.0, CV_LONG - 1.0) * CV_GRAIN)];
			float a = (x - way.x) / way.z;
			if (z >= 1.0 && z <= CV_LONG - 2.0 && a >= -0.97 && a <= 0.97) {
				float round = way.w * math::sqrt(1.0 - a * a);
				float top = way.y + round;
				float low = math::max(way.y - round, math::max(CV_FLOOR[cast<int>(z * CV_GRAIN)].x, CV_WATER));
				float hang = hash1(seed + 3);
				float stand = hash1(seed + 4);
				float whole = top - low;
				auto we = cave_place(z);
				float near = math::abs(x - we[0]) / cell * (from > 0.0 ? 0.62 : 1.0);
				if (hang < chance) { stone.z = top - whole * (0.26 + 0.50 * hash1(seed + 5)); }
				if (stand < chance) { stone.w = low + whole * (0.16 + 0.40 * hash1(seed + 6)); }
				// some meet, and are pillars
				if (hash1(seed + 7) < 0.28 && near > 0.9) {
					stone.z = low + whole * 0.42;
					stone.w = low + whole * 0.46;
				}
				if (near < 1.0) {
					float room = from > 0.0 ? 1.2 : 0.36;
					stone.z = math::max(stone.z, we[1] + room);
					stone.w = math::min(stone.w, we[1] - room);
				}
			}
			CV_STONES.push(stone);
		}
	}
}

void bake_cave() {
	int n = CV_LONG * CV_GRAIN + 2;
	CV_WAY.resize(n);
	CV_FLOOR.resize(n);
	CV_PATH.resize(n * 2);
	for (int i = 0; i < n; ++i) {
		float z = i * 1.0 / CV_GRAIN;
		float x = track(CV_MID_X, z);
		float y = track(CV_MID_Y, z);
		float high = track(CV_HALF_H, z);
		float sx = (track(CV_MID_X, z + 0.5) - track(CV_MID_X, z - 0.5));
		float sy = (track(CV_MID_Y, z + 0.5) - track(CV_MID_Y, z - 0.5));
		CV_WAY[i] = vec4(x, y, track(CV_HALF_W, z), high);
		// a floor to dive over, but not in the crack, nor where it falls
		CV_FLOOR[i] = vec2(y - high * (0.60 + 0.6 * smooth(26.0, 30.0, z) * (1.0 - smooth(36.0, 40.0, z)) + 0.6 * smooth(44.0, 47.0, z)), 0.74 / math::sqrt(1.0 + sx * sx + sy * sy));
		CV_PATH[i * 2] = x + track(CV_GO_X, z);
		CV_PATH[i * 2 + 1] = y + track(CV_GO_Y, z);
	}
	CV_STONES = [];
	CV_THICK = [];
	cave_stones(CV_CELL, 16, 44, 0.0, 0.86, 1.0);
	cave_stones(CV_WIDE, 12, 20, CV_HALL, 0.66, 2.0);
	CV_ROAD = [0.0];
	float z = 1.0;
	for (int i = 0; i < 32 * 32 + 2; ++i) {
		CV_ROAD.push(z);
		z += track(CV_PACE, i / 32.0) / 32.0;
	}
}

// how far a place is from the rock. Under the water everything is there once more, upside down: that is all a mirror is
float cave(float x, float y, float z) {
	if (y < CV_WATER) { y = CV_WATER * 2.0 - y; }
	float at = z * CV_GRAIN;
	at = at < 0.0 ? 0.0 : (at > 494.0 ? 494.0 : at);
	int i = cast<int>(at);
	float f = at - i;
	vec4 way = CV_WAY[i];
	way += (CV_WAY[i + 1] - way) * f;
	vec2 under_us = CV_FLOOR[i];
	under_us += (CV_FLOOR[i + 1] - under_us) * f;
	float a = x - way.x;
	float b = y - way.y;
	float wide = way.z;
	float high = way.w;
	float floor = y - under_us.x;
	float ox = a / wide;
	float oy = b / high;
	float result = (1.0 - math::sqrt(ox * ox + oy * oy)) * (wide < high ? wide : high);
	// other ways lead off to the left and the right, as long as it is a passage
	if (z < 50.0) {
		float gate = z / 6.5;
		int which = cast<int>(gate);
		float off = (gate - which - 0.5) * 6.5;
		if ((which & 1) == 0 ? a > 0.0 : a < 0.0) {
			float rise = b + 0.1;
			float side = 0.95 - math::sqrt(off * off + rise * rise * 0.6);
			result = side > result ? side : result;
		}
	}
	result = result < floor ? result : floor;
	// far from any wall the grain of it does not matter
	float rough = 0.30 + wide * 0.055;
	if (result < rough * 1.7) {
		float rate = z > CV_HALL ? 8.0 : 15.0;
		float grain = noise((x + y * 0.63) * rate + 40.0, (z + y * 0.81) * rate);
		// it broke along its beds: every one stands out over the one below
		float shelf = y * 1.5 + grain * 2.2 + 64.0;
		shelf -= cast<int>(shelf);
		shelf = shelf < 0.72 ? shelf * 1.389 : (1.0 - shelf) * 3.571;
		result += (grain - 0.52) * rough * 2.4 + (shelf - 0.5) * rough * 0.42;
	}
	else { result -= rough * 0.8; }
	bool hall = z > CV_HALL;
	float cell = hall ? CV_WIDE : CV_CELL;
	float gx = x / cell + (hall ? 6.0 : 8.0);
	float gz = (hall ? z - CV_HALL : z) / cell;
	int cx = cast<int>(gx);
	int cz = cast<int>(gz);
	if (gx > 0.0 && gz > 0.0 && cx < (hall ? 12 : 16) && cz < (hall ? 20 : 44)) {
		int o = hall ? CV_PILLARS + cz * 12 + cx : cz * 16 + cx;
		vec4 stone = CV_STONES[o];
		float hx = x - stone.x;
		float hz = z - stone.y;
		float away = math::sqrt(hx * hx + hz * hz);
		float thick = CV_THICK[o];
		float over = y - stone.z;
		float under = stone.w - y;
		// the tip a point, and wider the further from it; flutes run down it, and rings round it
		float d = 1000.0;
		float fx = hx * 46.0 + cx * 31.0 + 80.0;
		float fy = hz * 46.0 + y * 7.0 + 230.0;
		// a smaller one or two beside it
		hx = (hx < 0.0 ? 0.0 - hx : hx) - 0.19 * cell;
		hz += 0.12 * cell;
		float beside = math::sqrt(hx * hx + hz * hz);
		if (over > -3.0) {
			d = over > 0.0 ? away - thick * (0.03 + over * (0.085 + over * 0.026)) : math::sqrt(away * away + over * over) - 0.03 * thick;
			float less = over - 0.55 * cell;
			float e = less > 0.0 ? beside - thick * (0.02 + less * 0.085) : math::sqrt(beside * beside + less * less) - 0.02 * thick;
			d = e < d ? e : d;
		}
		if (under > -3.0) {
			float e = under > 0.0 ? away - thick * (0.05 + under * (0.15 + under * 0.03)) : math::sqrt(away * away + under * under) - 0.05 * thick;
			d = e < d ? e : d;
			float less = under - 0.35 * cell;
			e = less > 0.0 ? beside - thick * (0.03 + less * 0.16) : math::sqrt(beside * beside + less * less) - 0.03 * thick;
			d = e < d ? e : d;
		}
		if (d < 0.16) { d += (noise(fx, fy) - 0.5) * 0.20 * thick; }
		d *= 0.86;
		// no further than a little into the next cell, which has a stone of its own
		gx -= cx + 0.5;
		gz -= cz + 0.5;
		gx = gx < 0.0 ? 0.0 - gx : gx;
		gz = gz < 0.0 ? 0.0 - gz : gz;
		float edge = (0.5 - (gx > gz ? gx : gz)) * cell + 0.22 * cell;
		d = d < edge ? d : edge;
		// and where it meets the rock it is the rock
		float soft = 0.30 - (d > result ? d - result : result - d);
		result = d < result ? d : result;
		if (soft > 0.0) { result -= soft * soft * 0.80; }
	}
	return result;
}

// how far a ray as wide as that gets, from `t` on, before it may have touched something
float cave_ahead(float u, float v, float wide, float t) {
	float dx = EYE[0] * u + EYE[3] * v + EYE[6];
	float dy = EYE[1] * u + EYE[4] * v + EYE[7];
	float dz = EYE[2] * u + EYE[5] * v + EYE[8];
	float il = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
	dx *= il;
	dy *= il;
	dz *= il;
	for (int i = 0; i < 46 && t < 34.0; ++i) {
		float z = EYE_Z + dz * t;
		float d = cave(EYE_X + dx * t, EYE_Y + dy * t, z);
		if (d < wide * t * 1.3) { break; }
		int at = cast<int>(z * CV_GRAIN);
		at = at < 0 ? 0 : (at > 494 ? 494 : at);
		t += d * CV_FLOOR[at].y;
	}
	t -= wide * t * 1.2;
	return t < 0.04 ? 0.04 : t;
}

// how far along a ray the rock is, from `t` on
float cave_hit(float dx, float dy, float dz, float t, float fine) {
	for (int i = 0; i < 10; ++i) {
		float d = cave(EYE_X + dx * t, EYE_Y + dy * t, EYE_Z + dz * t);
		if (d < fine * t || t > 34.0) { break; }
		t += d * 0.8;
	}
	return t;
}

void cave_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float beat = CV_BEAT;
	float time = CV_T;
	float day = CV_DAY;
	float lamp_k = CV_LAMP;
	float head_k = CV_HEAD;
	float fine = px / EYE_F;
	float airy = CV_AIR;
	float lamp_fall = 0.10 * (1.0 - airy) + 0.002;
	float lines_k = CV_LINES;
	float glow_k = CV_GLOW;
	float trip = CV_TRIP;
	float warp = 0.16 * trip;
	float sparse = CV_SPARSE;
	float shift = CV_SHIFT;
	float ping = CV_PING;
	float ping_k = CV_PING_K;
	float ping_way = CV_PING_WAY;
	float left = CV_LEFT;
	float dance = CV_DANCE;
	float figure = CV_FIGURE;
	float spread = airy > 0.5 ? 0.70 : 0.35;
	int cells = w / 2;
	int tick = cast<int>(time * 15.0);
	// on the beat some rows of the picture slip aside
	float slip = CV_TEAR > 0.02 && NOISE[((row / 2) * 37 + tick * 71) & 65535] > 0.62 ? (NOISE[((row / 2) * 91 + tick * 13 + 7000) & 65535] - 0.5) * CV_TEAR : 0.0;
	float mv = 1.0 - (row * 3 + 1.5) * 2.0 / h;
	float wide = 2.14 / h / EYE_F;
	float four = 0.05;
	for (int c = 0; c < cells; ++c) {
		// one ray goes ahead for four cells, then one for each
		if ((c & 3) == 0) { four = cave_ahead((c * 2 + 4.0 - w * 0.5) * px + slip, mv, wide * 3.0, 0.05); }
		float mu = (c * 2 + 1.0 - w * 0.5) * px + slip;
		float ahead = cave_ahead(mu, mv, wide, four);
		float dx = EYE[0] * mu + EYE[3] * mv + EYE[6];
		float dy = EYE[1] * mu + EYE[4] * mv + EYE[7];
		float dz = EYE[2] * mu + EYE[5] * mv + EYE[8];
		float il = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
		dx *= il;
		dy *= il;
		dz *= il;
		float mid = cave_hit(dx, dy, dz, ahead, fine);
		float nx = 0.0;
		float ny = 0.0;
		float nz = 0.0;
		float open = 1.0;
		float plane = 0.0;
		float low = 0.0;
		float tall = 1.0;
		// where two corners of a cell lie on the plane of its middle, all of it does
		bool even = false;
		if (mid < 34.0) {
			float qx = EYE_X + dx * mid;
			float qy = EYE_Y + dy * mid;
			float qz = EYE_Z + dz * mid;
			float d = cave(qx, qy, qz);
			float e = 0.016 + fine * mid * 1.2;
			nx = cave(qx + e, qy, qz) - d;
			ny = cave(qx, qy + e, qz) - d;
			nz = cave(qx, qy, qz + e) - d;
			float nl = 1.0 / math::sqrt(nx * nx + ny * ny + nz * nz + 0.000000001);
			nx *= nl;
			ny *= nl;
			nz *= nl;
			// in a corner less light arrives
			open = cave(qx + nx * 0.45, qy + ny * 0.45, qz + nz * 0.45) * 2.4;
			open = open < 0.10 ? 0.10 : (open > 1.0 ? 1.0 : open);
			float face = nx * dx + ny * dy + nz * dz;
			plane = face * mid;
			// from the floor there to the roof
			float at = qz * CV_GRAIN;
			int i = at < 0.0 ? 0 : (at > 494.0 ? 494 : cast<int>(at));
			vec4 way = CV_WAY[i];
			tall = way.y + way.w;
			low = math::max(way.y - way.w, CV_FLOOR[i].x);
			low = low < CV_WATER ? CV_WATER : low;
			tall = 0.95 / (tall - low);
			if (face < -0.10) {
				even = true;
				for (int side = -1; side < 2 && even; side += 2) {
					float u = mu + side * 0.5 * px;
					float v = mv + side * 2.0 / h;
					float ex = EYE[0] * u + EYE[3] * v + EYE[6];
					float ey = EYE[1] * u + EYE[4] * v + EYE[7];
					float ez = EYE[2] * u + EYE[5] * v + EYE[8];
					float under = nx * ex + ny * ey + nz * ez;
					if (under > -0.02) {
						even = false;
						break;
					}
					float t = plane / under;
					float off = cave(EYE_X + ex * t, EYE_Y + ey * t, EYE_Z + ez * t);
					float slack = fine * mid * 2.5;
					even = off < slack && off > 0.0 - slack;
				}
			}
		}
		float last = -1.0;
		float rock = 0.0;
		float fr = 0.0;
		float fg = 0.0;
		float fb = 0.0;
		for (int i = 0; i < 6; ++i) {
			int k = i / 2;
			int x = c * 2 + (i & 1);
			float u = (x + 0.5 - w * 0.5) * px + slip;
			float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
			dx = EYE[0] * u + EYE[3] * v + EYE[6];
			dy = EYE[1] * u + EYE[4] * v + EYE[7];
			dz = EYE[2] * u + EYE[5] * v + EYE[8];
			il = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
			dx *= il;
			dy *= il;
			dz *= il;
			float t = even ? plane / (nx * dx + ny * dy + nz * dz) : cave_hit(dx, dy, dz, ahead, fine);
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			if (t < 34.0) {
				float qx = EYE_X + dx * t;
				float qy = EYE_Y + dy * t;
				float qz = EYE_Z + dz * t;
				bool wet = qy < CV_WATER;
				float level = wet ? CV_WATER * 2.0 - qy : qy;
				float near = (last - t) / t;
				// the light on the rock is made for every other pixel, and lent to the one beside it if that is as far away
				if ((i & 1) == 0 || near < -0.05 || near > 0.05) {
					float gx = nx;
					float gy = ny;
					float gz = nz;
					float there = (mid - t) / t;
					if (there < -0.06 || there > 0.06) {
						float d = cave(qx, qy, qz);
						float e = 0.016 + fine * t * 1.2;
						gx = cave(qx + e, qy, qz) - d;
						gy = cave(qx, qy + e, qz) - d;
						gz = cave(qx, qy, qz + e) - d;
						float gl = 1.0 / math::sqrt(gx * gx + gy * gy + gz * gz + 0.000000001);
						gx *= gl;
						gy *= gl;
						gz *= gl;
					}
					// the grain of the rock is a relief of its own, looked at from the side it faces
					bool flat = gy > 0.72 || gy < -0.72;
					float ga = (flat ? qx : qz + qx * 0.35) * 34.0 + 700.0;
					float gb = (flat ? qz : level * 1.7) * 34.0 + 2100.0;
					float grit = noise(ga, gb);
					float da = noise(ga + 1.3, gb) - grit;
					float db = noise(ga, gb + 1.3) - grit;
					float bed = noise(level * 21.0 + grit * 9.0 + 200.0, qz * 1.6 + 30.0);
					float deep = 5.0 / (1.0 + t * 0.12);
					float bx = gx - (flat ? da : da * 0.35) * deep;
					float by = gy - (flat ? 0.0 : db) * deep;
					float bz = gz - (flat ? db : da) * deep;
					float bl = 1.0 / math::sqrt(bx * bx + by * by + bz * bz + 0.0001);
					bx *= bl;
					by *= bl;
					bz *= bl;
					rock = (0.22 + 1.15 * bed * bed) * (0.35 + 1.30 * grit);
					float kx = CV_LX - qx;
					float ky = CV_LY - qy;
					float kz = CV_LZ - qz;
					float d2 = kx * kx + ky * ky + kz * kz;
					float lamp = (bx * kx + by * ky + bz * kz) / math::sqrt(d2 + 0.0001);
					lamp = lamp > 0.0 ? lamp_k * lamp * (1.0 + 0.25 * beat) / (0.45 + d2 * 0.55 + d2 * d2 * lamp_fall) : 0.0;
					// what we carry shines from over our shoulder
					float head = 0.0 - (bx * (dx - EYE[0] * 0.55 - EYE[3] * 0.60) + by * (dy - EYE[1] * 0.55 - EYE[4] * 0.60) + bz * (dz - EYE[2] * 0.55 - EYE[5] * 0.60));
					head = head > 0.0 ? head_k * head / (1.0 + t * t * 0.06) : 0.0;
					float shine = head * head * head * grit;
					float sky = (0.016 + 0.012 * by) * open;
					fr = rock * (0.80 * sky + (0.085 * head + 0.34 * lamp) * open) + shine * 0.030;
					fg = rock * (1.05 * sky + (0.120 * head + 0.25 * lamp) * open) + shine * 0.042;
					fb = rock * (1.65 * sky + (0.185 * head + 0.19 * lamp) * open) + shine * 0.060;
				}
				last = t;
				r = fr;
				g = fg;
				b = fb;
				float up = (level - low) * tall;
				float face = 0.0 - (nx * dx + ny * dy + nz * dz);
				face = fine * 0.5 * t / ((face < 0.0 ? 0.0 : face) + 0.12);
				if (ping_k > 0.0) {
					// a call: a few loose lines, one behind the other, all as far from us as it has come
					float behind = (ping - t) * ping_way / (0.34 + 0.05 * ping);
					if (behind > -0.5 && behind < 3.5) {
						int which = cast<int>(behind + 0.5);
						float off = behind - which;
						off = off < 0.0 ? 0.0 - off : off;
						float core = 1.35 - off * (0.34 + 0.05 * ping) / face;
						core = core < 0.0 ? 0.0 : (core > 1.0 ? 1.0 : core);
						float halo = 1.0 - off * 2.0;
						halo = halo * halo * halo;
						float strong = ping_k * (1.0 - which * 0.24);
						float light = core * strong * 1.3 + halo * strong * (0.14 + rock * open * 2.2);
						// it leaves us red and comes home blue
						float cold = ping_way < 0.0 ? 1.0 : ping * 0.045;
						cold = cold > 1.0 ? 1.0 : cold;
						r += light * (1.0 - 0.92 * cold);
						g += light * (0.06 + 0.66 * cold);
						b += light * (0.20 + 0.80 * cold);
					}
				}
				// the scanlines: slices across the way, laid over everything that hangs and stands in it
				float far = 1.0;
				if (CV_WAVE < 900.0) {
					far = (CV_WAVE - t) * 0.6;
					far = far < 0.0 ? 0.0 : (far > 1.0 ? 1.0 : far);
				} else if (left > 0.0) {
					far = (t - left) * 0.8;
					far = far < 0.0 ? 0.0 : (far > 1.0 ? 1.0 : far);
				}
				if (lines_k * far > 0.0) {
					float at = qz - CV_SWEEP + 4096.0 + warp * math::sin(up * 5.0 + qx * 0.8 + time * 1.3);
					if (dance > 0.004) { at += dance * (math::sin(qx * 2.3 + up * 7.0 + figure) + 0.6 * math::sin(up * 17.0 - qx * 1.4 - figure * 1.7)); }
					float half = face * math::sqrt(1.02 - nz * nz);
					// too close together to tell apart: every other one goes, slowly
					float gap = spread;
					float coarse = (half * 12.0 + t * 0.07) / gap;
					coarse = coarse < sparse ? sparse : coarse;
					float fade = 0.0;
					if (coarse > 1.0) {
						coarse = math::log(coarse) * 1.4427;
						int skip = cast<int>(coarse);
						fade = coarse - skip;
						gap = gap * (1 << (skip > 6 ? 6 : skip));
					}
					float place = at / gap + 0.5;
					int which = cast<int>(place);
					float off = (place - which - 0.5) * 2.0;
					off = off < 0.0 ? 0.0 - off : off;
					// sharp in the middle, and the light dies away from it on both sides
					float core = 1.35 - off * gap * 0.5 / half;
					core = core < 0.0 ? 0.0 : (core > 1.0 ? 1.0 : core);
					float halo = 1.0 - off;
					halo = halo * halo * halo;
					halo = halo * halo;
					if ((which & 1) == 1) {
						core *= 1.0 - fade;
						halo *= 1.0 - fade;
					}
					// the brightness is handed on from line to line
					float run = CV_CHASE - which * gap * 0.11 + 512.0;
					run = 1.0 - (run - cast<int>(run));
					run = 0.45 + 1.25 * run * run * run;
					// red on the floor, then pink, violet, and cold blue under the roof, and each line drifts through them as it goes
					float hue = up + (0.14 + 0.26 * trip) * math::sin(which * gap * 0.55 - shift);
					hue = hue < 0.0 ? 0.0 : (hue > 1.0 ? 1.0 : hue);
					float cr = hue < 0.48 ? 1.0 : 1.0 - (hue - 0.48) * 1.85;
					float cg = hue < 0.62 ? 0.05 : 0.05 + (hue - 0.62) * 1.95;
					float cb = hue < 0.10 ? 0.06 : (hue > 0.54 ? 1.0 : 0.06 + (hue - 0.10) * 2.14);
					float strong = run * far;
					float light = core * strong * lines_k + halo * strong * glow_k * (0.12 + rock * open);
					float white = core * strong * lines_k * 0.05;
					r += light * cr + white;
					g += light * cg + white;
					b += light * cb + white;
				}
				if (wet) {
					// the lake: darker, and never quite still
					float still = 0.42 + 0.16 * math::sin(qx * 3.0 + qz * 7.0 + time * 5.0);
					r *= still;
					g *= still;
					b *= still * 1.25;
				}
			}
			// cold air between us and it
			float fog = t < 34.0 ? math::exp(t * -0.045) : 0.0;
			r = r * fog + (1.0 - fog) * (0.006 + 0.020 * airy);
			g = g * fog + (1.0 - fog) * (0.009 + 0.034 * airy);
			b = b * fog + (1.0 - fog) * (0.017 + 0.070 * airy);
			// the end of the way is daylight
			if (day > 0.0) {
				float white = (EYE_Z + dz * t - 90.0) * 0.05 + day - 1.0;
				white = white < 0.0 ? 0.0 : white;
				white = white * white * day;
				r += white * 1.6;
				g += white * 1.4;
				b += white * 1.25;
			}
			float by_lamp = (CV_LX - EYE_X) * dx + (CV_LY - EYE_Y) * dy + (CV_LZ - EYE_Z) * dz;
			by_lamp = by_lamp < 0.0 ? 0.0 : (by_lamp > t ? t : by_lamp);
			float ox = CV_LX - EYE_X - dx * by_lamp;
			float oy = CV_LY - EYE_Y - dy * by_lamp;
			float oz = CV_LZ - EYE_Z - dz * by_lamp;
			float halo = lamp_k * (0.010 + 0.006 * beat) / (0.03 + ox * ox + oy * oy + oz * oz);
			int o = (k * w + x) * 3;
			s[o] = r + halo * 1.0;
			s[o + 1] = g + halo * 0.60;
			s[o + 2] = b + halo * 0.28;
		}
	}
	sprites_strip(s, false);
}

class CaveShot : Shot {
	CaveShot() : Shot("the cave", 8, QUICK) {}

	void prepare(float t) override {
		float b = t / BEAT;
		CV_T = t;
		CV_BEAT = falloff(fract(b) * 3.2);
		float z = cave_along(b);
		float hall = smooth(18.5, 21.0, b);
		auto eye = cave_place(z);
		// the lamp swims ahead of us, and looks into things
		float lead = 2.3 + 2.6 * hall + 14.0 * smooth(27.5, 31.0, b);
		auto lamp = cave_place(z + lead);
		float swim = 0.16 + 0.9 * hall * (1.0 - smooth(27.0, 29.0, b));
		CV_LX = lamp[0] + swim * math::sin(b * 0.9);
		CV_LY = lamp[1] + swim * 0.7 * math::cos(b * 0.7) + 0.5 * hall;
		CV_LZ = z + lead;
		CV_LAMP = 1.0 + 7.0 * hall * (1.0 - 0.6 * smooth(28.0, 30.0, b));
		CV_HEAD = (1.0 + 1.6 * hall) * (1.0 - 0.75 * smooth(18.6, 19.4, b) * (1.0 - smooth(20.0, 21.5, b)));
		CV_AIR = hall * (1.0 - smooth(27.5, 29.5, b));
		// Twice we call and hear the rock answer, and where the second answer has passed the lines stay. From then on they
		// dance, and there are more and more of them. They go out with the fall, and one more call finds out how large the hall is
		CV_PING_K = 0.0;
		CV_LEFT = 0.0;
		if (b > 1.0 && b < 8.0) {
			float called = b < 5.0 ? b - 1.0 : b - 5.0;
			CV_PING_WAY = called < 1.5 ? 1.0 : -1.0;
			CV_PING = called < 1.5 ? 0.2 + 12.0 * math::pow(called / 1.5, 2.3) : 12.4 * math::pow(math::max(0.0, 3.0 - called) / 1.5, 2.3) - 0.2;
			CV_PING_K = called < 3.0 ? (CV_PING_WAY > 0.0 ? 1.0 : 0.62) * (b < 5.0 ? 0.85 : 1.15) : 0.0;
			if (b > 6.5) { CV_LEFT = CV_PING + 0.4; }
		}
		CV_TRIP = 0.85 * smooth(6.0, 15.0, b) + 0.15 * smooth(20.0, 24.0, b);
		float dark = (b < 6.5 ? 0.0 : 1.0) * (1.0 - smooth(18.4, 19.2, b) * (1.0 - smooth(19.98, 20.0, b)));
		CV_LINES = (0.85 + 0.35 * smooth(8.0, 15.0, b) + 0.30 * smooth(20.0, 22.0, b)) * (0.75 + 0.5 * CV_BEAT) * dark;
		CV_GLOW = (0.70 + 1.50 * smooth(8.0, 16.0, b) + 0.80 * smooth(20.0, 23.0, b)) * (0.70 + 0.6 * CV_BEAT) * dark;
		CV_WAVE = b < 20.0 || b > 24.0 ? 1000.0 : 1.0 + (b - 20.0) * 10.0;
		float part = fract(b);
		CV_FIGURE = math::ifloor(b) * 2.4;
		CV_DANCE = b < 8.0 ? 0.0 : (0.17 + 0.05 * smooth(8.0, 16.0, b) + 0.22 * hall) * smooth(0.0, 0.14, part) * falloff(part * 3.0) * 1.9;
		float stepped = math::ifloor(b) + smooth(0.0, 0.42, part);
		CV_SWEEP = 1.15 * stepped + 0.12 * b;
		CV_CHASE = 0.5 * stepped + 0.10 * b;
		CV_SHIFT = 0.55 * stepped + 0.35 * b;
		CV_SPARSE = 4.0 - 2.0 * smooth(8.0, 16.0, b) - 1.0 * smooth(21.0, 28.0, b);
		CV_TEAR = 0.16 * falloff(part * 7.0) * CV_TRIP * (math::ifloor(b) % 2 == 0 ? 1.0 : 0.35);
		CV_DAY = smooth(26.0, 31.5, b);
		float look_on = 1.7 + 2.2 * hall + 2.0 * smooth(28.0, 31.0, b);
		auto far = cave_place(z + look_on);
		auto turn = cave_place(z + look_on * 2.0);
		// it leans into its turns, and never holds quite still
		float lean = (eye[0] - far[0]) * 0.22 * (1.0 - hall);
		float gaze = hall * (1.0 - smooth(27.0, 30.0, b));
		look(eye[0] + 0.03 * math::sin(t * 2.3), eye[1] + 0.03 * math::cos(t * 1.9), z,
			(far[0] * 2.0 + turn[0]) * 0.3333 + gaze * 1.3 * math::sin(b * 0.55), (far[1] * 2.0 + turn[1]) * 0.3333 + gaze * (0.7 + 0.8 * math::sin(b * 0.45 + 1.0)), z + look_on * 1.3333,
			track(CV_ROLL, b) + lean, 0.86 - 0.05 * CV_BEAT - 0.16 * gaze);
		EXPOSURE = 1.5;
		GLOW = 0.40;
		KNEE = 0.55;
		SATURATION = 1.25 + 0.25 * CV_TRIP;
		SPLIT = 4.0 * CV_BEAT * CV_TRIP;
		WASH = b < 8.0 ? 0.8 * (1.0 - smooth(0.0, 0.9, b)) : 0.9 * smooth(30.8, 32.0, b);
		sprites_clear();
		auto c = see(CV_LX, CV_LY, CV_LZ);
		if (c[2] > 0.0) { sprite(2, c[0], c[1], 0.060 * c[2], 0.120 * c[2], 9.0, 6.2, 3.4, 1.0); }
		// what drifts in the beam
		for (int i = 0; i < 26; ++i) {
			float mz = z + 0.4 + fract(hash1(i * 5) - z * 0.13) * 7.7;
			auto p = cave_place(mz);
			float mx = p[0] + (hash1(i * 5 + 1) - 0.5) * 2.4 + 0.1 * math::sin(t * 0.7 + i);
			float my = p[1] + (hash1(i * 5 + 2) - 0.5) * 1.8 + 0.1 * math::cos(t * 0.6 + i * 2.0);
			auto m = see(mx, my, mz);
			if (m[2] <= 0.0) { continue; }
			float dx = mx - CV_LX;
			float dy = my - CV_LY;
			float dz = mz - CV_LZ;
			float k = 0.9 / (0.25 + dx * dx + dy * dy + dz * dz);
			sprite(1, m[0], m[1], 0.010 * m[2], 0.010 * m[2], k, k * 0.72, k * 0.45, 0.0);
		}
	}
	void paint(array<array<float>>& target) override { brush(target, Brush::CAVE); }
}
