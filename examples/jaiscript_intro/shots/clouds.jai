// 8 to 11  THE CLOUDS. A sea of cloud with one rock in it, and one camera that comes in low over it, for four shots.
//
// What stays is a map, 256 units square and baked at the start: the lie of the cloud, its towers, the rock and the sun on
// them. What moves is a tile of billows, 64 units square, that is made again for every frame: they swell, split and sink
// by themselves. A ray walks down into both and gathers cloud until it can see no further.

using math::vec2;
using math::vec3;
using math::vec4;

int MAP_N = 1024;
array<vec4> MAP;               // a point's cloud, tower, rock and openness
array<float> SUNLIT;           // and the light on it
array<vec3> TOPS;              // four by four points of it as one: the highest cloud, tower and rock among them
array<vec2> BOIL;              // 256 x 256: how high the billow stands, and how much of the sun it takes
float CL_T = 0.0;              // the clouds' time
float CL_SX = 0.12;            // the way to the sun
float CL_SY = 0.17;
float CL_SZ = 0.978;
float CL_DAY = 1.0;            // how far the storm has cleared
float CL_TALL = 1.0;           // how far the towers have risen
float CL_WHITE = 0.0;          // inside a cloud
float CL_GREEN = 0.0;          // how far down the grass has come
float CL_VEINS = 0.0;          // the light in the rock, and how deep it has run
float CL_RUN = 0.0;
float ROCK_TOP = 2.7;
float LAMP3_X = 0.0;           // a lamp in the clouds: the cursor, or what it has set alight
float LAMP3_Y = 0.0;
float LAMP3_Z = 0.0;
float LAMP3_K = 0.0;
float LAMP3_WIDE = 1.0;
float BOLT_X = 0.0;            // lightning inside the cloud
float BOLT_Z = 0.0;
float BOLT_K = 0.0;
float SHOCK_R = 0.0;           // the ring that runs out from the rock when it breaks
float SHOCK_K = 0.0;

array<vec4> map_line(int j) {
	array<vec4> result;
	result.resize(MAP_N);
	float z = (j - MAP_N / 2) * 0.25;
	for (int i = 0; i < MAP_N; ++i) {
		float x = (i - MAP_N / 2) * 0.25;
		float d = math::sqrt(x * x + z * z);
		float aside = x < 0.0 ? 0.0 - x : x;
		float big = noise(x * 2.0, z * 2.0 + 30.0);
		float puff = noise(x * 7.0, z * 7.0) * 2.0 - 1.0;
		puff = puff < 0.0 ? 0.0 - puff : puff;
		float tower = noise(x * 3.0 + 41.0, z * 3.0 + 9.0) - 0.49;
		tower = tower > 0.0 ? tower * 62.0 * smooth(2.0, 12.0, aside) * smooth(12.0, 30.0, d) : 0.0;
		tower = tower / (1.0 + tower * 0.045);
		tower *= 0.75 + 0.6 * puff;
		float cloud = big * 5.0 - 4.0 + puff * 0.7 - 2.6 * (1.0 - smooth(3.0, 12.0, d));
		float rock = -30.0;
		if (d < 24.0) {
			float crag = noise(x * 11.0 + 11.0, z * 11.0 + 47.0);
			float out = d - 3.3 - 2.2 * (noise(x * 5.0 + 70.0, z * 5.0) - 0.5) * 2.0;
			rock = ROCK_TOP + 0.30 * (crag - 0.5) - 0.02 * d * d;
			if (out > 0.0) { rock -= out * (0.35 + 2.4 * crag) + 0.5 * smooth(0.0, 0.5, out); }
		} else {
			float peak = noise(x * 2.0 + 150.0, z * 2.0 + 20.0) - 0.60;
			if (peak > 0.0) { rock = peak * 90.0 * (0.4 + 1.1 * noise(x * 9.0, z * 9.0)) * smooth(9.0, 24.0, aside) - 1.0; }
		}
		result[i] = vec4(cloud, tower, rock, rock > cloud + tower + 1.0 ? 0.5 + 0.5 * smooth(-1.0, 4.0, rock) : 0.35 + puff * 0.7 + big * 0.35);
	}
	return result;
}

float map_top(int at) {
	vec4 m = MAP[at];
	return math::max(m.x + m.y + 1.0, m.z);
}

array<float> map_light(int j) {
	array<float> result;
	result.resize(MAP_N);
	int mask = MAP_N - 1;
	int up = ((j + 1) & mask) * MAP_N;
	int down = ((j - 1) & mask) * MAP_N;
	int here = j * MAP_N;
	for (int i = 0; i < MAP_N; ++i) {
		float h = map_top(here + i);
		float nx = (map_top(here + ((i - 1) & mask)) - map_top(here + ((i + 1) & mask))) * 2.0;
		float nz = (map_top(down + i) - map_top(up + i)) * 2.0;
		float facing = (nx * CL_SX + CL_SY + nz * CL_SZ) / math::sqrt(nx * nx + nz * nz + 1.0);
		float shade = 1.0;
		for (int k = 1; k < 13; ++k) {
			float q = k * (1.6 + k * 0.25);
			int qi = (i + cast<int>(CL_SX * q + 0.5)) & mask;
			int qj = (j + cast<int>(CL_SZ * q + 0.5)) & mask;
			shade = math::min(shade, 1.0 - (map_top(qj * MAP_N + qi) - h - CL_SY * q * 0.25) * 2.6 / (q * 0.25 + 0.6));
		}
		shade = math::max(shade, 0.0);
		vec4 m = MAP[here + i];
		bool stone = m.z > m.x + m.y + 1.0;
		result[i] = stone ? math::max(facing, 0.0) * shade : math::max(facing * 0.72 + 0.28, 0.0) * (0.18 + 0.82 * shade);
	}
	return result;
}

array<vec3> map_tops(int j) {
	array<vec3> result;
	for (int i = 0; i < MAP_N; i += 4) {
		vec3 top = vec3(-1000.0, -1000.0, -1000.0);
		for (int k = 0; k < 16; ++k) {
			vec4 m = MAP[(j * 4 + k / 4) * MAP_N + i + k % 4];
			top = math::max(top, vec3(m.x, m.y, m.z));
		}
		result.push(top);
	}
	return result;
}

// the map is made a strip at a time, first its shape, then its light; false once all of it is there
int MAP_DONE = 0;
bool map_step() {
	if (MAP_DONE == MAP_N * 2) { return false; }
	int from = MAP_DONE % MAP_N;
	array<int> lines;
	for (int j = from; j < from + 64; ++j) { lines.push(j); }
	if (MAP_DONE < MAP_N) {
		auto rows = parallel_transform(lines, map_line);
		for (const auto& r : rows) { MAP.append(r); }
	} else {
		auto rows = parallel_transform(lines, map_light);
		for (const auto& r : rows) { SUNLIT.append(r); }
	}
	MAP_DONE += 64;
	if (MAP_DONE == MAP_N) {
		lines = [];
		for (int j = 0; j < MAP_N / 4; ++j) { lines.push(j); }
		auto rows = parallel_transform(lines, map_tops);
		for (const auto& r : rows) { TOPS.append(r); }
	}
	return MAP_DONE < MAP_N * 2;
}

// Eight lines of billows at the clouds' time: round above, creased below, two sizes, each made of two fields of the baked
// noise that slide through one another. Along a line all points stand alike between the dots of a field, so what lies
// between four of them is weighed with the same weights, and a point of the slow fields hands half of its work to the next.
array<vec2> boil_part(int part) {
	float t = BOILED_AT[part] / 30.0;
	const int LINES = 11;                    // the light needs the three behind them
	array<float> high;
	high.resize(LINES * 257);
	float slide_a = t * 5.0;
	float slide_b = 91.0 - t * 4.0;
	float slide_c = 0.0 - t * 9.0;
	int xa = math::ifloor(slide_a);
	int xb = math::ifloor(slide_b);
	int xc = math::ifloor(slide_c);
	slide_a -= xa;
	slide_b -= xb;
	slide_c -= xc;
	for (int j = 0; j < LINES; ++j) {
		float z = part * 8 + j;
		float za = z - t;
		float zb = z + t * 3.0 + 57.0;
		float zc = z * 3.0 + 20.0;
		float zd = z * 3.0 + t * 11.0 + 71.0;
		int a0 = (math::ifloor(za) & 255) * 256;
		int a1 = (math::ifloor(za) + 1 & 255) * 256;
		int b0 = (math::ifloor(zb) & 255) * 256;
		int b1 = (math::ifloor(zb) + 1 & 255) * 256;
		int c0 = (math::ifloor(zc) & 255) * 256;
		int d0 = (math::ifloor(zd) & 255) * 256;
		int d1 = (math::ifloor(zd) + 1 & 255) * 256;
		za = fract(za);
		zb = fract(zb);
		zd = fract(zd);
		float a = NOISE[a0 + (xa & 255)];
		a += (NOISE[a1 + (xa & 255)] - a) * za;
		float b = NOISE[b0 + (xb & 255)];
		b += (NOISE[b1 + (xb & 255)] - b) * zb;
		int o = j * 257;
		for (int i = 0; i < 257; ++i) {
			int x = xa + i + 1 & 255;
			float next_a = NOISE[a0 + x];
			next_a += (NOISE[a1 + x] - next_a) * za;
			x = xb + i + 1 & 255;
			float next_b = NOISE[b0 + x];
			next_b += (NOISE[b1 + x] - next_b) * zb;
			float slow = a + (next_a - a) * slide_a + b + (next_b - b) * slide_b - 1.0;
			a = next_a;
			b = next_b;
			x = xc + i * 3 & 255;
			float c = NOISE[c0 + x];
			c += (NOISE[c0 + (x + 1 & 255)] - c) * slide_c;
			x = i * 3 + 133 & 255;
			float d = NOISE[d0 + x];
			high[o + i] = math::abs(slow) * 5.5 + math::abs(c + d + (NOISE[d1 + x] - d) * zd - 1.0) * 1.7;
		}
	}
	array<vec2> result;
	result.resize(8 * 256);
	for (int j = 0; j < 8; ++j) {
		int o = j * 257;
		for (int i = 0; i < 256; ++i) {
			// a step nearer to the sun: the difference is how the billow faces it
			int to = o + 514 + i;
			float there = (high[to] + high[to + 1]) * 0.2 + (high[to + 257] + high[to + 258]) * 0.3;
			result[j * 256 + i] = vec2(high[o + i], math::clamp(0.62 + (high[o + i] - there) * 1.5, 0.05, 1.7));
		}
	}
	return result;
}

array<array<vec2>> BOILED;    // the parts as they were last made ...
array<int> BOILED_AT;          // ... and for which thirtieth of a second

// a frame makes every other part anew, the next one the rest: a part is never more than a frame old
int BOIL_STEP = 2;             // every part is new again after so many thirtieths of a second
int BOIL_NOW = -1;             // the thirtieth it is, for pictures that share one sky; -1: the shot's own
void boil() {
	int step = BOIL_STEP;
	int now = BOIL_NOW >= 0 ? BOIL_NOW : math::itrunc(CL_T * 30.0 + 0.5);
	array<int> stale;
	for (int j = 0; j < 32; ++j) {
		if (BOILED.size() < 32) {
			BOILED.push([]);
			BOILED_AT.push(-1000);
		}
		int late = j % step;
		int due = (now + late) / step * step - late;
		if (BOILED_AT[j] == due) { continue; }
		BOILED_AT[j] = due;
		stale.push(j);
	}
	if (stale.size() == 0) { return; }
	auto parts = parallel_transform(stale, boil_part);
	for (int k = 0; k < stale.size(); ++k) { BOILED[stale[k]] = parts[k]; }
	BOIL = [];
	for (const auto& p : BOILED) { BOIL.append(p); }
}

// how high it stands at a point: for the camera and the light to stay above it
float map_height(float x, float z) {
	int i = (cast<int>(math::floor(x * 4.0)) + MAP_N / 2) & (MAP_N - 1);
	int j = (cast<int>(math::floor(z * 4.0)) + MAP_N / 2) & (MAP_N - 1);
	vec4 m = MAP[j * MAP_N + i];
	return math::max(m.x + m.y * CL_TALL + 1.4, m.z);
}

// ------------------------------------------------- where a ray begins ---
// Most of a ray's way leads through clear air, and two in five meet nothing at all. So the ground is walked once for each
// way over it, outward from the eye: for every steepness, how far off the first thing stands that reaches up to it. A
// pixel's ray begins there. Ways and steepnesses are told in the eye's own frame, as what lies aside and above for each
// step ahead; the picture's corners say between which.
array<float> FIRST;            // NW ways by NH steepnesses, the lowest first
int NW = 0;
int NH = 0;
float FIRST_AX = 0.0;          // ahead, over the ground
float FIRST_AZ = 1.0;
float FIRST_LEFT = 0.0;        // the first way, and how many there are to one
float FIRST_WAYS = 1.0;
float FIRST_LOW = 0.0;
float FIRST_STEEPS = 1.0;
float MAP_HIGH = 60.0;         // nothing on the map is higher

array<float> first_way(int way) {
	array<float> result;
	result.resize(NH, 1000000.0);
	float side = FIRST_LEFT + (way + 0.5) / FIRST_WAYS;
	float gx = (FIRST_AX + FIRST_AZ * side) * 4.0;
	float gz = (FIRST_AZ - FIRST_AX * side) * 4.0;
	float long = math::sqrt(1.0 + side * side);
	float ex = EYE_X * 4.0 + MAP_N / 2;
	float ez = EYE_Z * 4.0 + MAP_N / 2;
	float ey = EYE_Y;
	float drift = CL_T * 6.0;
	float tall = CL_TALL;
	float shock = SHOCK_K;
	int size = MAP_N;
	int mask = MAP_N - 1;
	float low = FIRST_LOW;
	float steeps = FIRST_STEEPS;
	int steeps_n = NH;
	float high_up = MAP_HIGH - ey;
	int met = 0;                           // the steepnesses below this one have their answer
	float before = 0.0;
	float z = 0.25 / long;
	while (z < 170.0) {
		float t = z * long;
		float qx = ex + gx * z;
		float qz = ez + gz * z;
		int iz = cast<int>(qz + 4096.0);
		int ix = cast<int>(qx + 4096.0);
		vec3 m = TOPS[(iz >> 2 & 255) * 256 + (ix >> 2 & 255)];
		if (t < FIRST_NEAR) {
			vec4 near = MAP[(iz & mask) * size + (ix & mask)];
			m = vec3(near.x, near.y, near.z);
		}
		float high = m.y * tall;
		int ib = cast<int>(qx + drift + 4096.0);
		vec2 billow = BOIL[(iz & 255) * 256 + (ib & 255)];
		float top = m.x + high + billow.x * (1.0 + high * 0.09);
		if (shock > 0.0) { top += shocked(qx, qz, shock); }
		top += 0.22 + t * 0.010;
		int reach = math::min(cast<int>(((math::max(top, m.z) + FIRST_SPARE * (1.0 + t * 0.04) - ey) / z - low) * steeps + 1.0), steeps_n);
		while (met < reach) {
			result[met] = before;
			++met;
		}
		// nothing further off can stand higher than what is met
		if (met == steeps_n || high_up < (low + met / steeps) * z) { break; }
		before = z;
		z += (FIRST_STEP + t * FIRST_STEP * 0.1) / long;
	}
	return result;
}

// the wall of cloud that runs out from the rock, and behind it the air swept clean for a while
float shocked(float qx, float qz, float shock) {
	float ox = (qx - 512.0) * 0.25;
	float oz = (qz - 512.0) * 0.25;
	float past = math::sqrt(ox * ox + oz * oz) - SHOCK_R;
	if (past < 0.0) { return shock * (4.6 * math::exp(past * 0.55) - 2.6); }
	return past < 2.0 ? shock * 2.0 * (1.0 - past * 0.5) : 0.0;
}

float FIRST_SPARE = 0.15;
float FIRST_STEP = 0.20;
float FIRST_NEAR = 12.0;

void first_clouds(int w, float h) {
	float ahead = math::sqrt(EYE[6] * EYE[6] + EYE[8] * EYE[8]) + 0.000001;
	FIRST_AX = EYE[6] / ahead;
	FIRST_AZ = EYE[8] / ahead;
	float left = 1000.0;
	float right = -1000.0;
	float low = 1000.0;
	float high = -1000.0;
	for (int i = 0; i < 4; ++i) {
		float u = (i % 2 * 2 - 1) * w * 0.75 / h;
		float v = i / 2 * 2 - 1;
		float dx = EYE[0] * u + EYE[3] * v + EYE[6];
		float dy = EYE[1] * u + EYE[4] * v + EYE[7];
		float dz = EYE[2] * u + EYE[5] * v + EYE[8];
		float on = math::max(dx * FIRST_AX + dz * FIRST_AZ, 0.05);
		float side = (dx * FIRST_AZ - dz * FIRST_AX) / on;
		left = math::min(left, side);
		right = math::max(right, side);
		low = math::min(low, dy / on);
		high = math::max(high, dy / on);
	}
	NW = w;
	NH = cast<int>(h);
	FIRST_LEFT = left;
	FIRST_WAYS = NW / (right - left);
	FIRST_LOW = low;
	FIRST_STEEPS = NH / (high - low);
	array<int> ways;
	for (int i = 0; i < NW; ++i) { ways.push(i); }
	auto parts = parallel_transform(ways, first_way);
	FIRST = [];
	for (const auto& p : parts) { FIRST.append(p); }
}

void clouds_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float ax = EYE[0]; float ay = EYE[1]; float az = EYE[2];
	float bx = EYE[3]; float by = EYE[4]; float bz = EYE[5];
	float cx = EYE[6]; float cy = EYE[7]; float cz = EYE[8];
	float sunx = CL_SX; float suny = CL_SY; float sunz = CL_SZ;
	float day = CL_DAY;
	float bright = 0.10 + 0.90 * day;
	float shade = 0.42 + 0.58 * day;
	float tall = CL_TALL;
	float white = CL_WHITE;
	float green = CL_GREEN;
	float veins = CL_VEINS;
	float run = CL_RUN;
	float ex = EYE_X * 4.0 + MAP_N / 2;
	float ez = EYE_Z * 4.0 + MAP_N / 2;
	float ey = EYE_Y;
	float lx = LAMP3_X * 4.0 + MAP_N / 2;
	float lz = LAMP3_Z * 4.0 + MAP_N / 2;
	float ly = LAMP3_Y;
	float lamp = LAMP3_K;
	float lamp_wide = 0.0625 / LAMP3_WIDE;
	float bolt_x = BOLT_X * 4.0 + MAP_N / 2;
	float bolt_z = BOLT_Z * 4.0 + MAP_N / 2;
	float bolt = BOLT_K;
	float shock = SHOCK_K;
	float drift = CL_T * 6.0;
	int size = MAP_N;
	int mask = MAP_N - 1;
	float ahead_x = FIRST_AX;
	float ahead_z = FIRST_AZ;
	float left = FIRST_LEFT;
	float ways = FIRST_WAYS;
	int last_way = NW - 2;
	float low = FIRST_LOW;
	float steeps = FIRST_STEEPS;
	int steeps_n = NH;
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
			float sun = dx * sunx + dy * suny + dz * sunz;
			sun = sun < 0.0 ? 0.0 : sun;
			float s2 = sun * sun;
			float s8 = s2 * s2 * s2 * s2;
			float s64 = s8 * s8 * s8 * s8;
			s64 *= s64;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float clear = 1.0;                 // how much is still seen through what was gathered
			float far = 0.0;                   // and how far away that is, weighted
			if (dy < 0.60) {
				float gx = dx * 4.0;
				float gz = dz * 4.0;
				// it begins where the first thing stands that is as high as it; past them all there is only sky
				float t = 0.25;
				float on = dx * ahead_x + dz * ahead_z;
				if (on > 0.06) {
					on = 1.0 / on;
					int way = cast<int>(((dx * ahead_z - dz * ahead_x) * on - left) * ways - 0.5);
					way = way < 0 ? 0 : (way > last_way ? last_way : way);
					int steep = cast<int>((dy * on - low) * steeps);
					steep = steep < 0 ? 0 : (steep < steeps_n ? steep : steeps_n - 1);
					int first = way * steeps_n + steep;
					float near = FIRST[first] < FIRST[first + steeps_n] ? FIRST[first] : FIRST[first + steeps_n];
					// what is close to the eye is met from the eye on: there the squares of the map would show
					t = near * on > 6.0 ? near * on : t;
				}
				t += 0.009 * BAYER[(row * 3 + k & 3) * 4 + (x & 3)];
				for (int i = 0; i < 58 && t < 170.0; ++i) {
					float qx = ex + gx * t;
					float qz = ez + gz * t;
					float y = ey + dy * t;
					int iz = cast<int>(qz + 4096.0);
					int at = (iz & mask) * size + (cast<int>(qx + 4096.0) & mask);
					vec4 m = MAP[at];
					int ib = cast<int>(qx + drift + 4096.0);
					vec2 billow = BOIL[(iz & 255) * 256 + (ib & 255)];
					float high = m.y * tall;
					float cloud = m.x + high + billow.x * (1.0 + high * 0.09);
					if (shock > 0.0) {
						cloud += shocked(qx, qz, shock);
					}
					if (y < m.z) {
						// stone
						float lit = SUNLIT[at] * bright;
						float open = m.w;
						if (t < 24.0) {
							float fx = math::floor(qx - 0.5);
							float fz = math::floor(qz - 0.5);
							int i0 = cast<int>(fx) & mask;
							int j0 = (cast<int>(fz) & mask) * size;
							int i1 = (i0 + 1) & mask;
							int j1 = ((cast<int>(fz) + 1) & mask) * size;
							fx = qx - 0.5 - fx;
							fz = qz - 0.5 - fz;
							float a = SUNLIT[j0 + i0];
							a += (SUNLIT[j0 + i1] - a) * fx;
							float c = SUNLIT[j1 + i0];
							c += (SUNLIT[j1 + i1] - c) * fx;
							lit = (a + (c - a) * fz) * bright;
						}
						float grain = noise(qx * 3.7, y * 23.0 + qz * 3.7);
						grain = 0.35 + 2.0 * grain * grain;
						grain *= 0.72 + 0.56 * noise(y * 13.0 + qx * 0.7, 7.0 + qz * 0.5);
						float moss = 0.0;
						bool summit = math::abs(qx - 512.0) < 24.0 && math::abs(qz - 512.0) < 24.0;
						float gold = 0.0;
						if (summit) {
							float deep = ROCK_TOP - y;
							moss = clamp01((green - deep + 1.4 * noise(qx * 1.9, qz * 1.9 + y * 5.0) - 0.7) * 2.5);
							// the light goes down into the rock before anything comes up out of it
							if (veins > 0.0 && deep < run) {
								float web = math::abs(noise(qx * 4.6 + 9.0, qz * 4.6 + y * 6.0) - 0.5) * 15.0;
								float fine = math::abs(noise(qx * 9.0 + 70.0, qz * 9.0 + y * 14.0) - 0.5) * 17.0;
								web = web < 1.0 ? (1.0 - web) * (1.0 - web) : 0.0;
								web += fine < 1.0 ? (1.0 - fine) * (1.0 - fine) * 0.6 : 0.0;
								gold = web * veins * (0.35 + 1.7 * falloff((run - deep) * 1.6));
							}
						}
						float glow = 0.0;
						if (lamp > 0.0) {
							float mx = lx - qx;
							float mz = lz - qz;
							float my = ly - y;
							glow = lamp * 0.35 / (0.5 + (mx * mx + mz * mz) * lamp_wide + my * my);
						}
						float back = summit ? smooth(ROCK_TOP - 1.2, ROCK_TOP - 4.5, y) * grain : 0.0;
						r += clear * ((0.150 + lit * 2.10 + glow) * grain * (0.42 - 0.20 * moss) * open + 0.125 * back + 2.5 * gold);
						g += clear * ((0.140 + lit * 1.15 + glow * 0.5) * grain * (0.33 + 0.24 * moss) * open + 0.080 * back + 0.72 * gold);
						b += clear * ((0.300 + lit * 0.62 + glow * 0.15) * grain * (0.34 - 0.18 * moss) * open + 0.150 * back + 0.07 * gold);
						far += clear * t;
						clear = 0.0;
						break;
					}
					float gap = y - cloud;
					float soft = 0.22 + t * 0.010;
					if (gap < soft) {
						float thick = (soft - gap) / (soft * 2.0);
						thick = thick > 1.0 ? 1.0 : thick;
						float step = 0.16 + t * 0.018;
						float a = thick * step * 3.4 / (0.4 + t * 0.03);
						a = a > 1.0 ? 1.0 : a;
						// blue in its hollows, white gold in the sun, and the sun shows through its edges
						float lit = SUNLIT[at] * billow.y * bright;
						float open = math::min(m.w * (0.45 + billow.x * 0.36), 1.3);
						float through = s8 * open * (1.6 - thick) * 0.9 * day;
						float cr = (0.030 + 0.115 * open) * shade + lit * 2.45 + through * 0.95;
						float cg = (0.045 + 0.125 * open) * shade + lit * 1.08 + through * 0.36;
						float cb = (0.185 + 0.285 * open) * shade + lit * 0.50 + through * 0.08;
						if (lamp > 0.0) {
							float mx = lx - qx;
							float mz = lz - qz;
							float my = ly - y;
							float glow = lamp / (0.5 + (mx * mx + mz * mz) * lamp_wide + my * my);
							cr += glow * 1.0;
							cg += glow * 0.46;
							cb += glow * 0.12;
						}
						if (bolt > 0.0) {
							float mx = bolt_x - qx;
							float mz = bolt_z - qz;
							float flash = bolt * (0.25 + open) / (1.0 + (mx * mx + mz * mz) * 0.0011);
							cr += flash * 0.70;
							cg += flash * 0.85;
							cb += flash * 1.20;
						}
						a *= clear;
						r += cr * a;
						g += cg * a;
						b += cb * a;
						far += a * t;
						clear -= a;
						if (clear < 0.04) { break; }
						t += step;
					} else { t += (gap - soft) * 0.5 + 0.14 + t * 0.014; }
				}
			}
			float seen = 1.0 - clear;
			far = seen > 0.0 ? far / seen : 0.0;
			float fog = far * far * 0.00011;
			fog = clear + seen * fog / (1.0 + fog);
			if (fog > 0.02) {
				// the sky: gold where it meets the cloud, then rose, then a deep clear blue
				float up = dy < 0.0 ? 0.0 : dy;
				float low = 1.0 / (1.0 + up * 6.0);
				low *= low;
				float low2 = low * low;
				float sr = 0.020 + 0.62 * low + 0.45 * low2 + s8 * 0.50 + s64 * 1.5;
				float sg = 0.060 + 0.13 * low + 0.36 * low2 + s8 * 0.20 + s64 * 0.95;
				float sb = 0.300 + 0.06 * low - 0.16 * low2 + s8 * 0.01 + s64 * 0.30;
				sr = sr * day + (1.0 - day) * (0.050 + 0.09 * low);
				sg = sg * day + (1.0 - day) * (0.058 + 0.10 * low);
				sb = sb * day + (1.0 - day) * (0.080 + 0.13 * low);
				if (clear > 0.05) {
					if (day > 0.0) {
						math::vec4 world = planet(dx, dy, dz, low);
						float keep = 1.0 - (1.0 - world.w) * day;
						sr = sr * keep + world.x * day;
						sg = sg * keep + world.y * day;
						sb = sb * keep + world.z * day;
					}
					if (dy > 0.03) {
						// high cloud, streaming
						float hx = dx / (dy + 0.12);
						float hz = dz / (dy + 0.12);
						float c = noise(hx * 15.0 + CL_T * 2.2, hz * 4.0 + 12.0) * 0.7 + noise(hx * 54.0 + CL_T * 5.0, hz * 11.0 + 12.0) * 0.3;
						c = c < 0.52 ? 0.0 : (c - 0.52) * 3.4;
						c = c > 1.0 ? 1.0 : c;
						c *= (dy > 0.17 ? 0.8 : (dy - 0.03) * 5.7) * bright;
						sr += (0.95 * day + 0.12 + s8 * 1.2 * day - sr) * c;
						sg += (0.36 * day + 0.13 + s8 * 0.7 * day - sg) * c;
						sb += (0.40 * day + 0.15 + s8 * 0.1 * day - sb) * c;
					}
					float disc = s64 * s64;
					disc *= disc;
					disc *= disc;
					disc *= disc;
					disc *= day;
					sr += disc * 40.0;
					sg += disc * 27.0;
					sb += disc * 12.0;
				}
				float in = seen > 0.0 ? (fog - clear) / seen : 0.0;
				r = r * (1.0 - in) + sr * fog;
				g = g * (1.0 - in) + sg * fog;
				b = b * (1.0 - in) + sb * fog;
			}
			if (white > 0.0) {
				float v2 = white * (0.75 + 0.5 * noise(u * 30.0 + CL_T * 60.0, v * 30.0 + ex));
				v2 = v2 > 1.0 ? 1.0 : v2;
				float glare = 0.35 + 0.65 * day;
				r += (0.95 * glare - r) * v2;
				g += (0.75 * glare - g) * v2;
				b += (0.76 * glare - b) * v2;
			}
			s[o] = r;
			s[o + 1] = g;
			s[o + 2] = b;
			o += 3;
		}
	}
}

// ------------------------------------------------------------ the planet ---
// a world with rings, low over the clouds, lit by the same sun

// It crosses the sky once, slowly, against the sun: from the right over the middle to the left, where it stands beside the
// tree. Its way is told from where we look, for we go round the tree and it would be behind the crown.
array<float> PL_WAY = [8.0, 0.56, 18.0, 0.46, 30.0, 0.16, 40.0, -0.16, 48.0, -0.42, 56.0, -0.56, 64.0, -0.67, 72.0, -0.69, 100.0, -0.69];
array<float> PL_HIGH = [8.0, 0.41, 40.0, 0.39, 48.0, 0.35, 56.0, 0.37, 66.0, 0.42, 100.0, 0.42];
float PL_SIN = 0.0;            // where it hangs: which way ...
float PL_COS = 1.0;
float PL_Y = 0.40;             // ... and how high
float PL_H = 0.92;
float PL_LIGHT_A = 0.80;       // and where its light comes from
float PL_LIGHT_B = 0.42;
array<float> PL_SPIN = [1.0, 0.0, 1.0, 0.0];   // how far the inner and the outer ring have turned, as cosine and sine

void hang_planet(float b) {
	float way = track(PL_WAY, b) - summit_turn(b) * smooth(30.0, 44.0, b);
	float high = track(PL_HIGH, b);
	PL_SIN = math::sin(way);
	PL_COS = math::cos(way);
	PL_Y = math::sin(high);
	PL_H = math::cos(high);
	float a = 0.08 - way;
	float k = 0.90 / math::sqrt(a * a + 0.12);
	PL_LIGHT_A = a * k;
	PL_LIGHT_B = 0.35 * k;
	PL_SPIN = [math::cos(b * 0.36), math::sin(b * 0.36), math::cos(b * 0.25), math::sin(b * 0.25)];
}

// its light in one direction of the sky, and in w how much of the sky is left behind it
math::vec4 planet(float dx, float dy, float dz, float low) {
	// the direction in the planet's own square: a across, b up, both in its radii
	float ahead = dx * PL_SIN + dz * PL_COS;
	float c = ahead * PL_H + dy * PL_Y;
	if (c < 0.55) { return math::vec4(0.0, 0.0, 0.0, 1.0); }
	float a = (dx * PL_COS - dz * PL_SIN) / c * 5.2;
	float b = (dy * PL_H - ahead * PL_Y) / c * 5.2;
	float air = 1.0 - 0.75 * low;
	// the rings lie in a plane tilted away from us
	float ra = a * 0.94 + b * 0.34;
	float rb = (b * 0.94 - a * 0.34) * 3.6;
	float out = math::sqrt(ra * ra + rb * rb);
	float ring = 0.0;
	float ring_r = 1.10;
	float ring_g = 0.72;
	float ring_b = 0.62;
	if (out > 1.35 && out < 2.5) {
		ring = 0.25 + 1.1 * noise(out * 90.0, 7.0);
		ring *= smooth(1.35, 1.45, out) * (1.0 - smooth(2.35, 2.5, out)) * (math::abs(out - 1.98) < 0.05 ? 0.15 : 1.0);
		// what lies in them goes round with them, the inner ones faster: arcs that are brighter, and paler or bluer
		int o = out < 1.98 ? 0 : 2;
		float u = (ra * PL_SPIN[o] - rb * PL_SPIN[o + 1]) / out;
		float v = (rb * PL_SPIN[o] + ra * PL_SPIN[o + 1]) / out;
		float arc = smooth(0.30, 0.68, noise(40.0 + u * 22.0 + out * 40.0, 80.0 + v * 22.0));
		float tint = smooth(0.30, 0.70, noise(150.0 + v * 15.0 + out * 60.0, 30.0 + u * 15.0)) - 0.5;
		ring *= 0.22 + 1.05 * arc;
		ring_r -= 0.42 * tint;
		ring_g -= 0.10 * tint;
		ring_b += 0.80 * tint;
	}
	float d2 = a * a + b * b;
	if (d2 > 1.0) {
		float halo = 0.05 / (d2 * d2);
		ring *= 0.60;
		return math::vec4((ring * ring_r + halo) * air, (ring * ring_g + halo * 0.8) * air, (ring * ring_b + halo * 1.4) * air, 1.0 - ring * 0.6);
	}
	bool before = rb < 0.0;                    // this half of the rings passes in front
	float c2 = math::sqrt(1.0 - d2);
	// lit from the sun's side
	float lit = a * PL_LIGHT_A - b * PL_LIGHT_B + c2 * 0.10;
	lit = lit < 0.0 ? 0.0 : lit;
	float shadow = math::abs(rb * 0.55 - 0.42 + b * 0.2) < 0.16 ? 0.35 : 1.0;
	float band = noise(b * 60.0 + 14.0 * (noise(a * 20.0 + CL_T * 1.5, b * 60.0) - 0.5) - a * 21.0, 90.0);
	float swirl = noise(a * 40.0 + CL_T * 2.0, b * 130.0);
	float tone = band * 0.75 + swirl * 0.25;
	float rim = (1.0 - c2) * (1.0 - c2);
	float r = lit * (0.55 + 1.10 * tone) * shadow + rim * lit * 0.6;
	float g = lit * (0.30 + 0.60 * tone) * shadow + rim * lit * 0.5;
	float l = lit * (0.42 + 0.35 * (1.0 - tone)) * shadow + rim * lit * 0.9;
	float soft = clamp01((1.0 - d2) * 14.0);
	if (before && ring > 0.0) {
		r += (ring * ring_r - r) * 0.75;
		g += (ring * ring_g - g) * 0.75;
		l += (ring * ring_b - l) * 0.75;
	}
	return math::vec4((r * 1.3 + 0.02) * soft * air, (g * 1.3 + 0.03) * soft * air, (l * 1.3 + 0.07) * soft * air, 1.0 - soft * (0.30 + 0.70 * clamp01(lit * 3.0)) * (1.0 - 0.55 * low));
}

// --------------------------------------------------------------- the road ---
// One road for the second edit, this shot, the tree and the third edit. `b` counts the beats since the city's mouth: the
// edit is 0 to 16, the clouds 16 to 44, the tree 44 to 84, the third edit from there to 100.

float summit_far(float b) {
	float k = clamp01(b / 44.0);
	// slow over the storm, fast through the towers, and in to the rock
	float way = 0.13 * smooth(0.0, 0.36, k) + 0.87 * smooth(0.30, 1.0, k) ;
	return 214.0 - 202.5 * way + 1.8 * smooth(54.0, 74.0, b);
}
float summit_turn(float b) { return -0.05 * math::sin(b * 0.16) * (1.0 - smooth(20.0, 44.0, b)) - 0.30 * smooth(36.0, 48.0, b) + 0.95 * smooth(48.0, 86.0, b) + 0.7 * smooth(84.0, 104.0, b); }

// How far the towers have risen, for all four shots: they heave in the storm, and stand up once it has cleared
float towers(float b) { return mixf(0.75 + 0.35 * math::sin(b * 0.5), 1.2 + 0.10 * math::sin(b * 0.3), smooth(SAVE_AT, SAVE_AT + 6.0, b)); }

void summit_view(float b) {
	CL_T = b * BEAT;
	boil();
	hang_planet(b);
	CL_WHITE = 1.0 - smooth(0.0, 3.0, b);
	CL_VEINS = 0.0;
	CL_GREEN = -0.9;
	CL_DAY = 1.0;
	CL_TALL = towers(b);
	BOLT_K = 0.0;
	SHOCK_K = 0.0;
	LAMP3_K = 0.0;
	LAMP3_WIDE = 1.0;
	float near = smooth(20.0, 44.0, b);
	float d = summit_far(b);
	float turn = summit_turn(b);
	float x = math::sin(turn) * d + 5.0 * math::sin(b * 0.23) * (1.0 - smooth(28.0, 42.0, b));
	float z = 0.0 - math::cos(turn) * d;
	// low over the crests, down into the hollows between them
	float swoop = 1.0 + math::cos((b - 16.0) * math::pi / 8.0);
	float y = 2.6 + 3.4 * smooth(0.0, 5.0, b) * (1.0 - 0.6 * smooth(14.0, 20.0, b)) + 1.8 * swoop * (1.0 - near) * smooth(8.0, 16.0, b) + 0.7 * near;
	float ground = -10.0;
	for (int i = 0; i < 4; ++i) { ground = math::max(ground, map_height(x, z + i * 1.5) + 1.3 - 0.4 * near); }
	y = y < ground ? ground : y;
	float aim = mixf(3.6 + 1.0 * math::sin(b * 0.2), 4.4, near) + 1.7 * smooth(48.0, 68.0, b);
	look(x, y, z, 8.0 * math::sin(b * 0.17) * (1.0 - near), aim, mixf(z + 60.0, 0.0, near), (0.16 * math::sin(b * 0.27) + 0.10 * math::sin(b * 0.53)) * (1.0 - near), mixf(0.98, 1.12, near));
	GLOW = 0.24;
	KNEE = 1.5;
	EXPOSURE = 1.25;
	SATURATION = 1.18;
}

// where the cursor is on the road: it carves through the crests, to one side and the other, and comes down on the rock
vec3 surf(float b) {
	float d = summit_far(b);
	float land = smooth(33.0, 44.0, b);
	float lead = mixf(6.5 + 1.8 * math::sin(b * 0.41), d, land * land);
	float side = (3.4 * math::sin(b * 0.52) + 1.0 * math::sin(b * 1.13)) * (1.0 - land);
	float turn = summit_turn(b);
	float x = math::sin(turn) * (d - lead) + math::cos(turn) * side + 5.0 * math::sin(b * 0.23) * (1.0 - smooth(28.0, 42.0, b));
	float z = 0.0 - math::cos(turn) * (d - lead) + math::sin(turn) * side;
	// it rides the lie of the cloud, not every step of a tower's side
	float ground = 0.0;
	for (int i = 0; i < 11; ++i) { ground += map_height(x, z + (i - 4) * 0.7) * (6 - math::abs(i - 5)) / 36.0; }
	return vec3(x, mixf(math::max(ground, 0.6), ROCK_TOP + 0.35 + 5.0 * (1.0 - land) * land, land), z);
}

void surfer(float b) {
	if (b < 1.0 || b > 48.0) { return; }
	float into = smooth(44.4, 46.0, b);
	float here = smooth(1.0, 3.0, b) * (1.0 - into);
	for (int i = 46; i >= 0; --i) {
		float q = b - i * 0.05;
		if (q < 0.3 || q > 44.0) { continue; }
		vec3 at = surf(q);
		auto p = see(at.x, at.y + 0.05, at.z);
		if (p[2] <= 0.0 || p[2] > 2.0) { continue; }
		float k = (1.0 - i / 47.0) * here;
		sprite(0, p[0], p[1], 0.34 * k * p[2] + 0.004, 0.24 * k * p[2] + 0.004, 1.5 * k, 0.62 * k, 0.12 * k, 0.35 * k);
	}
	vec3 at = surf(math::min(b, 44.0));
	LAMP3_X = at.x;
	LAMP3_Y = at.y + 0.3;
	LAMP3_Z = at.z;
	LAMP3_K = 1.5 * here * (1.0 + 0.4 * falloff(fract(b) * 4.0));
	LAMP3_WIDE = 1.6;
	auto p = see(at.x, at.y + 0.35 - 0.9 * into, at.z);
	if (p[2] <= 0.0) { return; }
	sprite(0, p[0], p[1], 1.9 * p[2], 1.9 * p[2], 0.40 * here, 0.20 * here, 0.06 * here, 0.0);
	sprite(2, p[0], p[1], 0.17 * p[2], 0.34 * p[2], 9.0 * here, 5.8 * here, 2.7 * here, here);
}

// birds: a loose crowd that flies as one, each a little late
void crowd(float t, float x, float y, float z, int count, float wide, float light) {
	for (int i = 0; i < count; ++i) {
		float a = hash1(i * 3 + 700);
		float c = hash1(i * 5 + 700);
		float e = hash1(i * 7 + 700);
		float late = a * 1.6;
		float ox = wide * (1.3 * math::sin((t - late) * 0.7 + c * 2.0) + 1.1 * (c - 0.5) + 0.5 * math::sin(t * 1.1 + i));
		float oy = wide * (0.30 * math::sin((t - late) * 0.9 + e * 3.0) + 0.42 * (e - 0.5));
		float oz = wide * (0.9 * math::cos((t - late) * 0.6 + a * 2.0) + 1.2 * (a - 0.5));
		auto p = see(x + ox, y + oy, z + oz);
		if (p[2] <= 0.0 || p[2] > 1.5) { continue; }
		bird(p[0], p[1], 0.30 * p[2], math::sin((t * (1.5 + 0.5 * a) + c) * math::tau), 0.05 * light, 0.04 * light, 0.07 * light, 0.9);
	}
}

void birds_over(float b) {
	float t = b * BEAT;
	// when the tree flowers they go up out of it, all ways at once
	if (b > 72.0) {
		float out = (b - 72.0) * BEAT;
		for (int i = 0; i < 150 * DETAIL; ++i) {
			float a = i * 2.39996;
			float speed = 1.3 + 2.4 * hash1(i + 200);
			float r = 0.8 + speed * out * (0.6 + 0.4 * hash1(i + 210));
			float beat = out * (1.5 + 0.4 * hash1(i + 9)) / BEAT + hash1(i) * 6.0;
			auto p = see(math::cos(a) * r, 6.0 + 1.2 * hash1(i + 230) + speed * out * (0.35 + 0.35 * hash1(i + 220)) + 0.15 * out * out, math::sin(a) * r);
			if (p[2] <= 0.0 || p[2] > 2.2) { continue; }
			float k = 1.25 * smooth(0.0, 0.15, out);
			bird(p[0], p[1], 0.27 * p[2], math::sin(beat * math::tau), 1.55 * k, 1.12 * k, 0.86 * k, math::min(1.0, k));
		}
		return;
	}
	if (b < 17.0 || b > 47.0) { return; }
	float there = smooth(30.0, 44.0, b);
	float z = 0.0 - (summit_far(b) - 15.0) * (1.0 - there);
	crowd(t, EYE_X * (1.0 - there) + 6.0 * math::cos(t * 0.5) * there, EYE_Y + 2.4 + 1.5 * there, z + 6.0 * math::sin(t * 0.5) * there, cast<int>(80 * DETAIL), 4.0, 1.0);
}

class CloudsShot : Shot {
	CloudsShot() : Shot("the clouds", 7, SLOW) {}

	void prepare(float t) override {
		float b = t / BEAT + 16.0;
		sprites_clear();
		summit_view(b);
		birds_over(b);
		surfer(b);
	}
	void paint(array<array<float>>& target) override { brush(target, Brush::CLOUDS); }
}

// ------------------------------------------------------------- the second ---
// Colour. The storm has none until the file says so; then it runs out from the word over everything there is.
class SecondEdit : EditShot {
	SecondEdit() : EditShot("second edit", 1) {}
	void behind(float t, float b) override {
		sprites_clear();
		summit_view(b);
		surfer(b);
		float after = b - SAVE_AT;
		CL_DAY = after < 0.0 ? 0.0 : smooth(0.0, 5.0, after);
		// lightning: at most one stroke in two beats, each with its afterglow, each inside its own cloud
		int stroke = math::ifloor(b * 0.5 + 0.25);
		float since = (fract(b * 0.5 + 0.25)) * 2.0;
		BOLT_K = after > 0.5 ? 0.0 : 5.5 * falloff(since * 4.0) + 2.0 * falloff(math::abs(since - 0.35) * 14.0);
		BOLT_X = EYE_X + 34.0 * (hash1(stroke * 5 + 3) - 0.5);
		BOLT_Z = EYE_Z + 16.0 + 26.0 * hash1(stroke * 7 + 1);
		EXPOSURE = after < 0.0 ? 0.85 : 0.95 + 0.35 * smooth(0.0, 2.0, after);
		if (after < 0.0) {
			SATURATION = 0.0;
			INKS = 0.30;
			return;
		}
		if (after < 4.5) {
			SATURATION = 0.0;
			INKS = 0.30;
			RING_U = SHOUT_X;
			RING_V = cursor_v();
			RING_R = 0.15 + after * 0.45 + after * after * 0.25;
			RING_LIGHT = 1.6 * (1.0 - smooth(2.0, 4.5, after));
		}
	}
	void paint(array<array<float>>& target) override { brush(target, Brush::CLOUDS); }
}
