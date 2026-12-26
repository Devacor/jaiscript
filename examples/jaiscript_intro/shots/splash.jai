// 4  THE SPLASH. The bottom of the well is black water. The light hits it, and time stops: a crown of water, ray-marched,
// lit from inside, with the camera running round it. The first edit is made over it while it hangs there.

float SPL_TIME = 0.0;          // the water's own clock, in seconds since the impact
float SPL_R = 1.0;             // the crown: its radius and height
float SPL_H = 1.0;
float SPL_FLASH = 0.0;         // light on the walls
float SPL_LIGHT = 1.0;         // the light in the middle
float SPL_LY = 0.4;            // and how high it stands
float SPL_FRONT = 1.0;         // how far the first ring on the water has run
float SPL_WALL = 8.0;          // half the well's width down here
int TINES = 17;
array<float> TINE_TOP;         // by angle, 1024 a turn: how high the crown stands, 0 to 1 ...
array<float> TINE_FAT;         // ... and how thick it is there
array<float> TINE_LEAN;        // and how far it leans out

void bake_splash() {
	TINE_TOP.resize(1024);
	TINE_FAT.resize(1024);
	TINE_LEAN.resize(1024);
	for (int i = 0; i < 1024; ++i) {
		float a = i * TINES / 1024.0;
		int k = cast<int>(a);
		float off = a - k - 0.5 + 0.22 * (hash1(k + 71) - 0.5);
		off = off < 0.0 ? 0.0 - off : off;
		float tine = clamp01(1.0 - off * 3.4);
		tine = tine * tine * (3.0 - 2.0 * tine);
		float tall = 0.70 + 0.30 * hash1(k + 7);
		TINE_TOP[i] = 0.44 + 0.05 * math::sin(i * math::tau / 1024.0 * 3.0) + (tall - 0.44) * tine * tine;
		TINE_FAT[i] = 0.022 + 0.030 * tine;
		TINE_LEAN[i] = 0.10 * math::sin(i * math::tau / 1024.0 * 2.0 + 1.0) + 0.06 * math::sin(i * math::tau / 1024.0 * 5.0);
	}
}

// how far a point is from the crown, about
float crown(float x, float y, float z) {
	float r = math::sqrt(x * x + z * z);
	int at = cast<int>(math::atan2(z, x) * 162.9747 + 1024.0) & 1023;
	float up = y / SPL_H;
	float lean = up * up;
	float side = r - SPL_R * (0.78 + 0.42 * lean + TINE_LEAN[at] * up);
	side = side < 0.0 ? 0.0 - side : side;
	float over = up - TINE_TOP[at];
	// a bead at the tip of every tine, and a foot where the sheet leaves the water
	float bead = over * 9.0 + 0.6;
	bead = bead < 0.0 ? 0.0 - bead : bead;
	float fat = TINE_FAT[at] + (bead < 1.0 && TINE_FAT[at] > 0.040 ? 0.035 * (1.0 - bead * bead) : 0.0) + (up < 0.16 ? (0.16 - up) * (0.16 - up) * 9.0 : 0.0);
	side -= fat;
	over = over * SPL_H * 0.7;
	return side > over ? side : over;
}

// the well's walls down here, with the source on them, along a ray that starts at (x, y, z)
float bottom_walls(float x, float y, float z, float dx, float dy, float dz) {
	float tx = dx > 0.0 ? (SPL_WALL - x) / dx : (dx < 0.0 ? (0.0 - SPL_WALL - x) / dx : 1000.0);
	float tz = dz > 0.0 ? (SPL_WALL - z) / dz : (dz < 0.0 ? (0.0 - SPL_WALL - z) / dz : 1000.0);
	bool side = tx < tz;
	float t = side ? tx : tz;
	float hy = y + dy * t;
	if (hy < 0.0 || hy > 40.0) { return 0.0; }
	float across = side ? (dx > 0.0 ? 0.0 - z - dz * t : z + dz * t) : (dz > 0.0 ? x + dx * t : 0.0 - x - dx * t);
	float ink = relief(cast<int>((across + SPL_WALL) * 5.0) + (side ? 0 : 130), 4000 - cast<int>(hy * 5.0));
	float d2 = SPL_WALL * SPL_WALL + across * across + (hy - 0.5) * (hy - 0.5);
	float ring = hy - SPL_FRONT * 1.6;
	ring = ring < 0.0 ? ring * -0.5 : ring * 2.0;
	float band = ring < 1.0 ? 1.0 - ring : 0.0;
	return (0.010 + ink * 0.45) * (SPL_LIGHT * 9.0 / d2 + SPL_FLASH * band * 1.2);
}

void splash_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float ax = EYE[0]; float ay = EYE[1]; float az = EYE[2];
	float bx = EYE[3]; float by = EYE[4]; float bz = EYE[5];
	float cx = EYE[6]; float cy = EYE[7]; float cz = EYE[8];
	float wide = SPL_R * 1.42 + 0.1;
	float tall = SPL_H * 1.05;
	float power = SPL_LIGHT;
	float ly = SPL_LY;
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
			float ex = EYE_X;
			float ey = EYE_Y;
			float ez = EYE_Z;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float keep = 1.0;                  // what the water has left of the light behind it
			for (int leg = 0; leg < 2; ++leg) {
				// how far it is to the water, or to nothing
				float end = dy < -0.0005 ? ey / (0.0 - dy) : 1000.0;
				bool wet = leg == 0 && dy < -0.0005;
				// the crown stands in a drum: from where the ray enters it to where it leaves
				float qa = dx * dx + dz * dz + 0.000001;
				float qb = ex * dx + ez * dz;
				float qc = ex * ex + ez * ez - wide * wide;
				float disc = qb * qb - qa * qc;
				if (disc > 0.0) {
					disc = math::sqrt(disc);
					float t = (0.0 - qb - disc) / qa;
					float out = (0.0 - qb + disc) / qa;
					if (dy > 0.0005 || dy < -0.0005) {
						float t0 = (tall - ey) / dy;
						float t1 = (0.0 - ey) / dy;
						t = t < (t0 < t1 ? t0 : t1) ? (t0 < t1 ? t0 : t1) : t;
						out = out > (t0 < t1 ? t1 : t0) ? (t0 < t1 ? t1 : t0) : out;
					}
					t = t < 0.02 ? 0.02 : t;
					out = out > end ? end : out;
					int hits = 0;
					int steps = leg == 0 ? 46 : 20;
					for (int i = 0; i < steps; ++i) {
						if (t >= out) { break; }
						float qx = ex + dx * t;
						float qy = ey + dy * t;
						float qz = ez + dz * t;
						float d = crown(qx, qy, qz);
						if (d < 0.006 + t * px * 0.35) {
							float e = 0.03;
							float nx = crown(qx + e, qy, qz) - d;
							float ny = crown(qx, qy + e, qz) - d;
							float nz = crown(qx, qy, qz + e) - d;
							float nl = 1.0 / math::sqrt(nx * nx + ny * ny + nz * nz + 0.0000001);
							float facing = (nx * dx + ny * dy + nz * dz) * nl;
							facing = facing < 0.0 ? 0.0 - facing : facing;
							float rim = 1.0 - facing;
							rim = rim * rim;
							float mx = 0.0 - qx;
							float my = ly - qy;
							float mz = 0.0 - qz;
							float d2 = mx * mx + my * my + mz * mz;
							// the light comes through the sheet, more where it is seen along its skin
							float through = power * (0.07 + 0.95 * rim) / (0.45 + d2 * 0.75);
							// a glint where the skin mirrors the light
							float hl = 1.0 / math::sqrt(d2 + 0.001);
							float hx = mx * hl - dx;
							float hy = my * hl - dy;
							float hz = mz * hl - dz;
							float half = (nx * hx + ny * hy + nz * hz) * nl / math::sqrt(hx * hx + hy * hy + hz * hz + 0.0001);
							half = half < 0.0 ? 0.0 - half : half;
							half *= half;
							half *= half;
							half *= half;
							half *= half * half;
							float glint = half * power * 2.6 / (0.5 + d2 * 0.4);
							float cold = 0.02 + 0.22 * rim * rim;
							r += keep * (through * 1.00 + glint * 1.3 + cold * 0.40);
							g += keep * (through * 0.50 + glint * 1.0 + cold * 0.62);
							b += keep * (through * 0.16 + glint * 0.7 + cold * 1.00);
							keep *= 0.62 - 0.30 * rim;
							++hits;
							if (hits > 2) { break; }
							t += 0.16;
							continue;
						}
						t += d * 0.62 + 0.006;
					}
				}
				if (!wet) {
					float wall = keep * bottom_walls(ex, ey, ez, dx, dy, dz);
					r += wall * 1.0;
					g += wall * 0.56;
					b += wall * 0.30;
					break;
				}
				// the water: rings run out over it, the light stands in it, and it mirrors the rest
				ex += dx * end;
				ez += dz * end;
				ey = 0.001;
				float out = math::sqrt(ex * ex + ez * ez) + 0.0001;
				float behind = SPL_FRONT - out;
				float slope = 0.0;
				if (behind > -0.4) {
					float calm = 1.0 / (1.0 + end * end * 0.012);
					slope = math::sin(behind * 7.5 + 0.6) * 0.17 * (behind < 0.0 ? 1.0 + behind * 2.5 : math::exp(behind * -0.30)) * calm;
				}
				float nx = 0.0 - slope * ex / out + 0.02 * (noise(ex * 9.0 + SPL_TIME * 3.0, ez * 9.0) - 0.5);
				float nz = 0.0 - slope * ez / out + 0.02 * (noise(ez * 9.0 + 70.0, ex * 9.0 - SPL_TIME * 3.0) - 0.5);
				float into = dx * nx + dy + dz * nz;
				float glance = 1.0 + into;
				glance = glance < 0.0 ? 0.0 : glance;
				float mirror = glance * glance;
				mirror = 0.05 + 0.85 * mirror * mirror * glance;
				float d2 = out * out + 0.10;
				float under = keep * power * (0.30 + 1.6 * (slope > 0.0 ? slope : 0.0) + 0.6 * (slope < 0.0 ? slope : 0.0)) / (0.35 + d2 * 0.9);
				r += under * 1.0;
				g += under * 0.42;
				b += under * 0.10;
				keep *= mirror;
				dx -= 2.0 * into * nx;
				dy -= 2.0 * into;
				dz -= 2.0 * into * nz;
				dy = dy < 0.01 ? 0.01 : dy;
			}
			s[o] = r;
			s[o + 1] = g;
			s[o + 2] = b;
			o += 3;
		}
	}
	sprites_strip(s, false);
}

// the drops that hang in the air: thrown off the crown, each on its own arc
array<float> drop_at(int i, float time) {
	float a = (i % TINES + 0.5 + 0.5 * (hash1(i * 3 + 1) - 0.5)) * math::tau / TINES;
	float out = 1.0 + 1.9 * hash1(i * 5 + 2);
	float up = 1.6 + 3.0 * hash1(i * 7 + 3);
	float rt = 0.75 + out * time * 1.45;
	return [math::cos(a) * rt, 0.15 + up * time - 0.95 * time * time, math::sin(a) * rt, 0.030 + 0.075 * hash1(i * 11 + 5) * hash1(i * 13 + 5)];
}


// round it, from down on the water to over its rim; `on` is how far the camera has gone over to the figures' own road
void splash_camera(float t, float on) {
	float hit = falloff(t * 2.2);
	float a = -0.7 + 2.9 * (1.0 - falloff(t * 0.55)) + t * 0.20;
	float high = 0.32 + 2.7 * smooth(1.6, 7.0, t);
	float dist = 4.6 - 0.8 * smooth(0.0, 4.0, t) - 0.8 * hit;
	float shake = 0.10 * falloff(t * 5.0);
	// what the figures' camera has at their first beat
	a = mixf(a, 0.6 + math::tau, on);
	high = mixf(high, 1.9 + 0.95 * math::sin(0.4), on);
	dist = mixf(dist, 4.1, on);
	look(math::cos(a) * dist, high + shake * math::sin(t * 71.0), math::sin(a) * dist, shake * math::sin(t * 57.0), mixf(0.85 - 0.30 * smooth(2.0, 7.0, t), 1.65, on), 0.0, 0.10 * math::sin(t * 0.6) * (1.0 - on), mixf(1.10, 1.15, on));
}

// t: seconds since the impact
void splash_view(float t) {
	float hit = falloff(t * 2.2);
	// a third of a second as it was, then slower and slower until it all but stands
	SPL_TIME = 0.16 + 0.62 * (1.0 - falloff(t * 2.1)) + 0.006 * t;
	float grow = 1.0 - falloff(SPL_TIME * 3.2);
	SPL_R = 0.25 + 1.25 * grow;
	SPL_H = 0.35 + 1.95 * grow * (1.0 - 0.1 * SPL_TIME);
	SPL_FRONT = 0.6 + SPL_TIME * 3.4 + t * 0.10;
	SPL_FLASH = 1.6 * hit;
	SPL_LIGHT = 1.0 + 3.0 * hit;
	SPL_LY = 0.45 + 0.05 * math::sin(t * 1.3);
	splash_camera(t, 0.0);
	EXPOSURE = 1.35;
	GLOW = 0.42;
	KNEE = 0.5;
	SPLIT = 5.0 * hit;
	sprites_clear();
	auto c = see(0.0, SPL_LY, 0.0);
	sprite(0, c[0], c[1], 0.9 * c[2], 0.9 * c[2], 0.35 * SPL_LIGHT, 0.17 * SPL_LIGHT, 0.05 * SPL_LIGHT, 0.0);
	sprite(2, c[0], c[1], 0.11 * c[2], 0.22 * c[2], 9.0, 5.8, 2.7, 1.0);
	for (int i = 0; i < 150; ++i) {
		auto d = drop_at(i, SPL_TIME);
		if (d[1] < 0.05) { continue; }
		auto p = see(d[0], d[1], d[2]);
		if (p[2] <= 0.0 || p[2] > 6.0) { continue; }
		float dist2 = d[0] * d[0] + d[2] * d[2] + (d[1] - SPL_LY) * (d[1] - SPL_LY);
		drop(p[0], p[1], d[3] * p[2], c[0], c[1], 4.5 * SPL_LIGHT / (0.8 + dist2));
	}
}

class SplashShot : Shot {
	SplashShot() : Shot("the splash", 3, SLOW) {}
	void prepare(float t) override {
		splash_view(t);
		WASH = 0.85 * falloff(t * 9.0);
	}
	void paint(array<array<float>>& target) override { brush(target, Brush::SPLASH); }
}
