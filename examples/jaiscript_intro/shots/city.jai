// 7  THE CITY. The other side of the last figure is a city on the inside of a cylinder: towers on every side, all of them
// pointing at you. The fall goes down into its streets, over the roofs and between the walls, across the middle upside down
// and into the streets on the other side. No two parts of it are built alike, nor are its gates, which open as you reach
// them: an iris, jaws, a lock with its tumblers, a clock's wheel. Then the lights go out; and they all come on again, from
// here to the far end, and the city is wrung into a whirlpool.
// A ray walks the streets by distances, a block at a time. One as wide as a cell goes ahead, and the six of the cell go on
// from where it touches something.

using math::vec2;

int BLOCKS_ROUND = 12;         // blocks round the cylinder, and rings of them before they come again
int BLOCKS_LONG = 64;
float CITY_R = 10.0;
float BLOCK = 5.6;             // a ring's length
array<float> CITY_BASE;        // how tall a tower is by nature, 0 to 1
array<float> CITY_TALL;        // and now, in units
array<float> CITY_HOT;         // how lately each ring has turned
array<float> CITY_TURN;        // how far each ring is turned from its place
array<int> CITY_STYLE;         // what each ring is built of: 0 blocks, 1 needles, 2 terraces
int FORM = 6;                  // floats a ring: how wide and long its towers are, where they step back and how far,
array<float> CITY_FORM;        // and how much of a plot is free on the way to the next tower, across and along
array<float> FORMS = [0.33, 0.34, 0.62, 0.70,  0.21, 0.20, 0.55, 0.50,  0.39, 0.39, 0.46, 0.66];
float CITY_TWIST = 0.0;        // radians a unit of length ahead of the eye
float CITY_WHIRL = 0.0;        // and more of them the further it is
float CITY_SPIN = 0.0;
float CITY_SWIRL = 0.0;        // how far the sight of it is wound round the drain, which is at this place on the screen
float CITY_DU = 0.0;
float CITY_DV = 0.0;
float CITY_CONE = 0.0;         // how much narrower it is, 30 units ahead
float CITY_POWER = 1.0;        // the lights: on, or out
float CITY_FRONT = -1000.0;    // up to here all the windows are lit
float CITY_TOP = 6.0;          // the tallest of them now
float CITY_T = 0.0;
float CITY_BEAT = 0.0;
float CITY_B = 0.0;
float CITY_LX = 0.0;           // the light
float CITY_LY = 0.0;
float CITY_LZ = 0.0;
float CITY_SMEAR = 0.0;        // how far the windows we rush past are drawn out into lines of light
float CITY_LIT = 1.0;          // and how much of it is left: the cloud takes it at the end
float CITY_WAVE = 0.0;         // where the last beat's wave of lit windows is
float CITY_CREST = 1.0;        // and how high it is
float CITY_END = 1000.0;       // where the cylinder opens into the grey

float city_x(float z) { return 9.0 * math::sin(z * 0.020) + 3.4 * math::sin(z * 0.045 + 1.0); }
float city_y(float z) { return 7.0 * math::cos(z * 0.023) - 7.0 + 2.4 * math::sin(z * 0.041); }
array<vec2> CITY_MID;          // the same, a place a unit, from this far before the first ring
int CITY_BEFORE = 160;

// the way down: how fast, on which side of the cylinder and how far from its middle, below nought on the other side
array<float> CITY_PACE = [0.0, 19.0, 2.5, 12.0, 6.0, 10.5, 8.2, 14.0, 10.0, 11.0, 13.6, 10.0, 14.8, 3.2, 15.8, 3.6, 16.7, 14.0, 19.0, 11.0, 22.0, 11.5, 25.0, 14.0, 28.0, 25.0];
array<float> CITY_SIDE = [0.0, -1.57, 2.6, -1.65, 4.2, -1.15, 5.7, -1.85, 7.4, -0.95, 9.4, -0.75, 10.8, -1.25, 12.4, -0.35, 14.0, -0.75, 16.0, -0.60, 18.0, 0.20, 20.0, 1.9, 22.0, 3.6, 24.0, 5.3, 26.0, 7.1, 28.0, 8.8];
array<float> CITY_OUT = [0.0, 0.0, 0.8, 0.4, 3.2, 6.5, 5.4, 7.0, 7.1, 6.3, 8.4, 0.0, 9.7, -6.4, 11.6, -7.0, 13.4, -6.3, 14.9, -2.4, 16.2, -1.2, 17.2, 1.4, 18.6, 6.3, 20.8, 7.0, 22.5, 6.2, 24.5, 4.6, 26.2, 2.0, 27.4, 0.0];
array<float> CITY_ROLL = [7.3, 0.0, 9.5, 3.14159, 16.4, 3.14159, 18.4, 6.28319];
array<float> ROAD;             // how far down the fall is, 32 to a beat
int ROAD_N = 28 * 32;
array<float> GATE_AT = [6.0, 8.0, 10.0, 12.0, 13.0, 14.0, 18.0, 20.0, 21.0, 22.0];     // the beats the gates are passed on
array<int> GATE_KIND = [0, 1, 2, 1, 1, 1, 3, 4, 4, 4];    // iris, jaws, tumblers, wheel, hoop
array<float> GATE_TILT = [0.0, 0.0, 0.0, 0.7854, 2.3562, 1.5708, 0.0, 0.0, 0.0, 0.0];
array<float> BEAMS_AT = [7.35, 8.8, 9.35, 10.75, 11.25, 11.6, 12.5, 13.5, 18.8, 19.35, 20.5, 21.5];   // and the bridges between them
int GATE = 8;                  // floats a gate: z, the middle of the opening, how far it is open and has turned, kind, tilt
int GATE_SEEN = 4;             // the nearest are drawn
array<float> GATES;
int GATES_NOW = 0;

float along(float b) {
	float at = math::clamp(b * 32.0, 0.0, ROAD_N - 1.0);
	int i = cast<int>(at);
	return ROAD[i] + (ROAD[i + 1] - ROAD[i]) * (at - i);
}
// the beat at which the fall comes by a place
float beat_of(float z) {
	int low = 0;
	int high = ROAD_N;
	while (high - low > 1) {
		int mid = (low + high) / 2;
		if (ROAD[mid] <= z) { low = mid; } else { high = mid; }
	}
	return (low + math::clamp((z - ROAD[low]) / (ROAD[high] - ROAD[low]), 0.0, 1.0)) / 32.0;
}

void bake_city() {
	CITY_BASE.resize(BLOCKS_ROUND * BLOCKS_LONG);
	CITY_TALL.resize(BLOCKS_ROUND * BLOCKS_LONG);
	CITY_TURN.resize(BLOCKS_LONG);
	CITY_HOT.resize(BLOCKS_LONG);
	CITY_STYLE.resize(BLOCKS_LONG);
	CITY_FORM.resize(BLOCKS_LONG * FORM);
	GATES.resize(GATE_SEEN * GATE);
	for (int i = 0; i < BLOCKS_ROUND * BLOCKS_LONG; ++i) {
		float own = hash1(i * 17 + 5);
		CITY_BASE[i] = 0.34 + 0.66 * own * own;
	}
	CITY_MID.resize(CITY_BEFORE + 640);
	for (int i = 0; i < CITY_MID.size(); ++i) { CITY_MID[i] = vec2(city_x(i - CITY_BEFORE), city_y(i - CITY_BEFORE)); }
	ROAD.resize(ROAD_N + 1);
	for (int i = 0; i < ROAD_N; ++i) { ROAD[i + 1] = ROAD[i] + track(CITY_PACE, (i + 0.5) / 32.0) / 32.0; }
}

void city_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float sector = 6.2831853 / BLOCKS_ROUND;
	float per = BLOCKS_ROUND / 6.2831853;
	float radius = CITY_R;
	float block = BLOCK;
	float open = radius - CITY_TOP;            // nothing stands this near to the axis
	float lx = CITY_LX; float ly = CITY_LY; float lz = CITY_LZ;
	float beat = CITY_BEAT;
	float grain = px * 1.2 / EYE_F;
	float time = CITY_T;
	float twist = CITY_TWIST;
	float whirl = CITY_WHIRL;
	float cone = CITY_CONE * 0.0333;
	float round = 62.831853 + CITY_SPIN;
	float power = CITY_POWER;
	float front = CITY_FRONT;
	float crest = CITY_CREST;
	float lit_by = CITY_LIT;
	// a wrung street is longer than it is deep: the steps shorten by as much
	float wrung = math::abs(twist) + math::abs(whirl) * 0.8;
	float swirl = CITY_SWIRL;
	float smear = CITY_SMEAR;
	int seen = GATES_NOW;
	float stride = 0.90 / math::sqrt(1.0 + radius * radius * wrung * wrung);
	float broad = 2.3 / h / EYE_F;     // half as wide as a cell, a unit away
	for (int c = 0; c < w / 2; ++c) {
		float ahead_of = 0.3;
		for (int ray = -1; ray < 6; ++ray) {
			bool first = ray < 0;
			float soft = first ? broad : 0.0;
			int x = c * 2 + (ray & 1);
			int k = ray / 2;
			float v = 1.0 - (row * 3 + (first ? 1.5 : k + 0.5)) * 2.0 / h;
			float u = (first ? c * 2 + 1.0 - w * 0.5 : x + 0.5 - w * 0.5) * px;
			float vv = v;
			float foam = 0.0;
			if (swirl > 0.0) {
				// the nearer to the drain, the further round
				float eu = u - CITY_DU;
				float ev = v - CITY_DV;
				float far = math::sqrt(eu * eu + ev * ev) + 0.0001;
				float wind = swirl / (far + 0.16);
				float cw = math::cos(wind);
				float sw = math::sin(wind);
				soft *= 1.0 + wind * far / (far + 0.16);       // a cell is drawn out as it is wound
				u = CITY_DU + eu * cw - ev * sw;
				vv = CITY_DV + eu * sw + ev * cw;
				// and what is on it runs together into threads of light, going down
				float a = (math::atan2(ev, eu) + wind) * 40.743665 + CITY_SPIN * 12.0 + 512.0;
				float down = math::log(far);
				float thread = noise(a * 1.0, down * 5.0 + time * 9.0) * noise(a * 2.0 + 31.0, down * 2.0 + time * 5.0 + 40.0);
				foam = (thread - 0.27) * 6.5 * swirl;
				foam = foam < 0.0 ? 0.0 : foam * foam * (0.4 + 0.5 / (far + 0.25));
			}
			float dx = EYE[0] * u + EYE[3] * vv + EYE[6];
			float dy = EYE[1] * u + EYE[4] * vv + EYE[7];
			float dz = EYE[2] * u + EYE[5] * vv + EYE[8];
			float il = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
			dx *= il;
			dy *= il;
			dz *= il;
			// a gate stands before all that is behind it
			float reach = 110.0;
			float gate = 0.0;
			float seam = 0.0;
			float lip = 0.0;
			for (int i = first ? seen : 0; i < seen; ++i) {
				int at = i * GATE;
				float tg = (GATES[at] - EYE_Z) / dz;
				if (tg <= 0.0 || tg >= reach) { continue; }
				float ax = EYE_X + dx * tg - GATES[at + 1];
				float ay = EYE_Y + dy * tg - GATES[at + 2];
				float wide = GATES[at + 3];
				float turned = GATES[at + 4];
				int kind = cast<int>(GATES[at + 5]);
				float fine = tg * 0.006;
				if (kind == 5) {
					// a bridge: two rails of light and what is between them
					float p = ay * GATES[at + 6] - ax * GATES[at + 7] - wide;
					p = p < 0.0 ? 0.0 - p : p;
					if (p > 0.30) { continue; }
					float q = (ax * GATES[at + 6] + ay * GATES[at + 7]) * 0.7 + 64.0;
					q -= cast<int>(q);
					reach = tg;
					gate = q < 0.14 ? 1.8 : 0.7;
					seam = p > 0.20 - fine ? 2.2 : 0.0;
					// somebody is crossing it
					q = (ax * GATES[at + 6] + ay * GATES[at + 7]) * 0.16 + turned * 3.0 + 64.0;
					q -= cast<int>(q);
					lip = p < 0.10 && q > 0.80 ? 0.9 : 0.0;
					continue;
				}
				float far = math::sqrt(ax * ax + ay * ay);
				if (kind == 4) {
					// a hoop of light
					float over = far - wide;
					over = over < 0.0 ? 0.0 - over : over;
					if (over > 0.24) { continue; }
					reach = tg;
					gate = 1.4;
					lip = over < 0.10 + fine ? 0.8 : 0.0;
					seam = 0.0;
					continue;
				}
				if (kind == 1) {
					// jaws: two halves with teeth that fit into each other
					float q = (ax * GATES[at + 6] + ay * GATES[at + 7]) * 0.26 + 64.0;
					float p = ay * GATES[at + 6] - ax * GATES[at + 7];
					q -= cast<int>(q);
					float side = q < 0.5 ? q - 0.25 : 0.75 - q;
					float tooth = side * 18.0;
					p -= tooth > 0.80 ? 0.80 : (tooth < -0.80 ? -0.80 : tooth);
					float over = (p < 0.0 ? 0.0 - p : p) - wide;
					if (over < 0.0) { continue; }
					reach = tg;
					float rib = over * 0.55;
					rib -= cast<int>(rib);
					gate = (p < 0.0 ? 0.75 : 1.15) * (rib < 0.10 + tg * 0.004 ? 1.9 : 1.0);
					lip = over < 0.15 + fine ? 1.0 : 0.0;
					// hazard stripes along the edge
					float stripe = (q + p * 0.2) * 5.0 + 16.0;
					stripe -= cast<int>(stripe);
					float paint = tg > 14.0 ? 0.0 : 1.0 - tg * 0.0714;
					gate *= over < 1.1 ? 1.0 + paint * (stripe < 0.5 ? 1.6 : -0.7) : 1.0;
					seam = over > 1.1 && over < 1.18 + fine ? 1.2 : 0.0;
					continue;
				}
				float angle = math::atan2(ay, ax);
				float over = far - wide;
				if (kind == 2) {
					// a lock: rings in rings, each with its slots, and each turned until they stand in one line
					if (over < 0.0) { continue; }
					int ring = cast<int>(over * 0.62);
					float in = over * 0.62 - ring;
					float a = angle * 0.4774648 + turned * (ring % 2 == 0 ? 1.0 + ring * 0.4 : -0.7 - ring * 0.5) + 64.0;
					a -= cast<int>(a);
					float slot = (a < 0.5 ? 0.5 - a : a - 0.5) * 2.094395 * far;
					float cut = 0.42 + 0.10 * ring;
					if (ring < 4 && slot < cut && in > 0.10) { continue; }
					reach = tg;
					gate = ring % 2 == 0 ? 0.70 : 1.25;
					lip = over < 0.14 + fine ? 1.0 : 0.0;
					seam = (in < 0.10 + tg * 0.003) || (ring < 4 && slot < cut + 0.10 + fine) ? 1.2 : 0.0;
					continue;
				}
				if (kind == 3) {
					// the wheel of a clock: teeth round the opening, windows in the wheel, and round it another that turns back
					float a = angle * 2.5464791 + turned * 3.0 + 64.0;
					a -= cast<int>(a);
					float bite = (a < 0.5 ? a : 1.0 - a) * 6.0 - 1.0;
					bite = bite < 0.0 ? 0.0 : (bite > 1.0 ? 1.0 : bite);
					over -= bite * 0.5;
					if (over < 0.0) { continue; }
					float spoke = angle * 1.2732395 + turned * 1.5 + 64.0;
					spoke -= cast<int>(spoke);
					spoke = (spoke < 0.5 ? 0.5 - spoke : spoke - 0.5) * 0.7853982 * far;
					float out = far - wide;
					if (out > 1.5 && out < 4.2 && far * 0.3926991 - spoke > 0.34) { continue; }
					float teeth = angle * 6.3661977 - turned * 5.0 + 128.0;
					teeth -= cast<int>(teeth);
					if (out > 5.4 && out < 5.9 + (teeth < 0.5 ? 0.6 : 0.0)) { continue; }
					reach = tg;
					gate = out > 5.4 ? 0.6 : 1.1;
					lip = over < 0.16 + fine ? 1.0 : 0.0;
					seam = (out > 1.38 - fine && out <= 1.5) || (out >= 4.2 && out < 4.32 + fine) || (out > 5.28 - fine && out <= 5.4) || (out > 6.5 && out < 6.62 + fine) ? 1.4 : 0.0;
					continue;
				}
				float a = (angle + turned) * 1.2732395 + 64.0;
				int leaf = cast<int>(a);
				a = (a - leaf - 0.5) * 0.7853982;
				// eight blades, each with one straight edge: together they leave an opening of eight sides
				over = far * math::cos(a) - wide;
				if (over < 0.0) { continue; }
				reach = tg;
				// ribs across the blades, and rivets of light round the opening
				float rib = far * math::cos(a) * 0.8;
				rib -= math::floor(rib);
				gate = (0.55 + 0.45 * (leaf % 2) + 0.35 * math::sin(a * 4.0)) * (rib < 0.12 + tg * 0.004 ? 1.9 : 1.0);
				lip = over < 0.16 + fine ? 1.0 : 0.0;
				seam = far * math::cos(a - 0.7853982) - wide;
				seam = seam < 0.0 ? 0.0 - seam : seam;
				seam = seam < 0.05 + fine ? 1.0 : 0.0;
			}
			float t = ahead_of;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float halo = 0.0;
			int hit = 0;
			float out = 0.0;
			float da = 0.0;
			float db = 0.0;
			float tall = 0.0;
			int cell = 0;
			int ring = 0;
			float qz = 0.0;
			int form_of = -1;
			float half_a = 0.0;
			float half_b = 0.0;
			float step_at = 0.0;
			float step_by = 0.0;
			float free_a = 0.0;
			float free_b = 0.0;
			float last_d = 0.0;
			float last_step = 0.0;
			for (int i = 0; i < 72; ++i) {
				float qx = EYE_X + dx * t;
				float qy = EYE_Y + dy * t;
				qz = EYE_Z + dz * t;
				float place = qz + CITY_BEFORE;
				int unit = cast<int>(place);
				vec2 mid = CITY_MID[unit];
				mid += (CITY_MID[unit + 1] - mid) * (place - unit);
				qx -= mid.x;
				qy -= mid.y;
				out = math::sqrt(qx * qx + qy * qy);
				float ahead = qz - EYE_Z;
				float slim_by = 1.0 + (ahead > 0.0 ? ahead * cone : 0.0);
				out *= slim_by;
				if (t > reach) { break; }
				if (out + t * soft < open - 0.3) { t += (open - out - t * soft) * 0.88 / slim_by; continue; }
				if (out > radius) { hit = 2; break; }
				float l = qz / block + 1024.0;
				int m = cast<int>(l);
				db = (l - m - 0.5) * block;
				ring = m & (BLOCKS_LONG - 1);
				float a = (math::atan2(qy, qx) + round + CITY_TURN[ring] + ahead * (twist + (ahead > 0.0 ? whirl * ahead / (ahead + 24.0) : 0.0))) * per;
				int j = cast<int>(a);
				da = (a - j - 0.5) * sector;
				j = j % BLOCKS_ROUND;
				cell = ring * BLOCKS_ROUND + j;
				tall = CITY_TALL[cell];
				if (ring != form_of) {
					form_of = ring;
					half_a = sector * CITY_FORM[ring * FORM];
					half_b = block * CITY_FORM[ring * FORM + 1];
					step_at = CITY_FORM[ring * FORM + 2];
					step_by = CITY_FORM[ring * FORM + 3];
					free_a = sector * CITY_FORM[ring * FORM + 4];
					free_b = block * CITY_FORM[ring * FORM + 5];
				}
				float ma = da < 0.0 ? 0.0 - da : da;
				float mb = db < 0.0 ? 0.0 - db : db;
				// the tower: a wedge that narrows toward the axis, with one setback
				float up = radius - out;
				float slim = up > tall * step_at ? step_by : 1.0;
				float sa = (ma - half_a * slim) * out;
				float sb = mb - half_b * slim;
				float su = up - tall;
				float d = sa > sb ? sa : sb;
				d = d > su ? d : su;
				if (slim == 1.0 && su < 0.0) {
					// under the setback, the upper part is nearer the axis: its distance is the ledge's
				} else if (d > 0.0 && up > tall * step_at) {
					float ledge = up - tall * step_at;
					float wa = (ma - half_a) * out;
					float wb = mb - half_b;
					float wd = wa > wb ? wa : wb;
					wd = wd > ledge ? wd : ledge;
					d = d < wd ? d : wd;
				}
				// no further than a little over the middle of the street: the next block has its own tower
				float edge = (free_a - ma) * out;
				float edge2 = free_b - mb;
				edge = edge < edge2 ? edge : edge2;
				if (d < 0.01 + t * grain) {
					if (first || d < 0.003) { hit = 1; break; }
					// near enough: from the last two distances it is known where the wall is, if it goes on that far
					float on = last_d > d ? d * last_step / (last_d - d) : d;
					last_step = (on < edge ? on : edge) + 0.001;
					last_d = d;
					t += last_step;
					continue;
				}
				last_d = d;
				d = d < edge ? d : edge;
				d = d < radius - out + 0.05 ? d : radius - out + 0.05;
				d = d * stride / slim_by - t * soft;
				if (first && d < 0.02 + t * soft * 0.5) { break; }
				last_step = d + 0.004;
				t += last_step;
			}
			if (first) {
				ahead_of = t;
				continue;
			}
			if (t >= reach) { t = reach; hit = gate > 0.0 ? 3 : 0; }
			float qx = EYE_X + dx * t;
			float qy = EYE_Y + dy * t;
			qz = EYE_Z + dz * t;
			float wake = front - qz;
			float now = wake < 0.0 ? 0.0 : falloff(wake * 0.07);       // how lately these windows have been lit
			wake = wake < 0.0 ? 0.0 : (wake > 3.0 ? 1.0 : wake * 0.333);
			float on = power > wake ? power : wake;
			float kx = lx - qx;
			float ky = ly - qy;
			float kz = lz - qz;
			float d2 = kx * kx + ky * ky + kz * kz;
			float lamp = lit_by * (7.0 + 5.0 * beat) / (1.5 + d2);
			float fog = math::exp(t * -0.044);
			// the wave of the beat runs down the city
			float wave = qz - CITY_WAVE;
			wave = wave < 0.0 ? 1.0 + wave * 0.045 : 1.0 - wave * 0.35;
			wave = wave < 0.0 ? 0.0 : wave;
			wave = wave * wave * crest + now * wake * 1.3;
			if (hit == 1) {
				float up = radius - out;
				float ma = da < 0.0 ? 0.0 - da : da;
				float mb = db < 0.0 ? 0.0 - db : db;
				float slim = up > tall * step_at + 0.03 ? step_by : 1.0;
				float sa = (ma - half_a * slim) * out;
				float sb = mb - half_b * slim;
				float su = up - tall;
				float ledge = up - tall * step_at;
				if ((su > sa && su > sb) || (ledge > -0.12 && ledge < 0.06 && slim == 1.0 && (ma > half_a * (step_by + 0.03) || mb > half_b * (step_by + 0.02)))) {
					// a roof, and the lamp on it
					float spot = math::sqrt(ma * out * ma * out + mb * mb);
					float lampy = su > sa && su > sb ? 1.0 - spot * spot * 60.0 : 0.0;
					lampy = lampy > 0.0 ? lampy * (0.8 + 3.0 * beat) * on : 0.0;
					// round the lamp a painted ring, and the edge of the roof
					float line = spot - 0.42;
					line = line < 0.0 ? 0.0 - line : line;
					float edge = (sa > sb ? sa : sb) + 0.09 + t * 0.010;
					float ink = (line < 0.035 + t * 0.004 && lampy >= 0.0 && su > sa && su > sb ? 0.55 : 0.0) + (edge > 0.0 ? 1.0 : 0.0);
					ink *= 0.35 + 0.65 * on;
					float tile = ((cast<int>(db * 2.0 + 16.0) + cast<int>(da * radius * 2.0 + 16.0)) & 1) * 0.3 + 0.7;
					r = (0.018 + lamp * 0.30) * tile + lampy * 1.6 + ink * (0.03 + 0.14 * wave) * (1.0 - 0.55 * wake);
					g = (0.036 + lamp * 0.18) * tile + lampy * 0.7 + ink * (0.10 + 0.34 * wave) * (1.0 - 0.55 * wake);
					b = (0.074 + lamp * 0.09) * tile + lampy * 0.2 + ink * (0.22 + 0.80 * wave) * (1.0 - 0.55 * wake);
				} else {
					// a wall: floors and windows, some of them lit; far ones run together to their mean
					bool long = sa > sb;
					float along = long ? db + 8.0 : da * radius + 8.0;
					int style = CITY_STYLE[ring];
					float fu = along * (style == 0 ? 1.75 : (style == 1 ? 3.2 : 0.55));
					float fv = up * (style == 0 ? 2.1 : (style == 1 ? 0.30 : 1.5)) + 0.2;
					int iu = cast<int>(fu);
					int iv = cast<int>(fv);
					fu -= iu;
					fv -= iv;
					int seed = (cell * 73 + iu * 131 + iv * 197 + (long ? 7 : 0)) & 1023;
					float dice = NOISE[(seed * 61) & 65535];
					float lit = dice > 0.60 - 0.12 * wave - 0.25 * wake ? 1.0 : 0.0;
					// brighter under the ceiling, and a bar down the middle
					float pane = fu > 0.16 && fu < 0.84 && fv > 0.20 && fv < 0.82 ? 0.55 + 0.75 * fv : 0.0;
					pane *= fu > 0.46 && fu < 0.54 && t < 9.0 ? 0.45 : 1.0;
					float cold = 0.0;
					if (style == 1) {
						// one light from the street to the roof, and something going up in it
						float lift = fv * 1.3 + iv * 1.3 - time * 0.9 + dice * 7.0 + 64.0;
						lift -= cast<int>(lift);
						pane = fu > 0.28 && fu < 0.72 ? 0.42 + (lift > 0.72 ? 1.5 : 0.0) : 0.0;
						lit = dice > 0.42 - 0.12 * wave - 0.25 * wake ? 1.0 : 0.0;
						cold = 1.0 - wake;
					} else if (style == 2) {
						// a floor is one long window
						pane = fv > 0.30 && fv < 0.74 && fu > 0.03 ? 0.90 : 0.0;
						lit = dice > 0.46 - 0.12 * wave - 0.25 * wake ? 1.0 : 0.0;
					}
					float blur = t * (0.036 + 0.034 * wake) - 0.2;
					blur = blur < 0.0 ? 0.0 : blur;
					blur = blur > 1.0 ? 1.0 : blur;
					float win = pane * lit * (0.15 + 1.35 * dice * dice) * (1.0 + swirl);
					if (smear > 0.0 && long) {
						float row_dice = NOISE[((cell % BLOCKS_ROUND * 41 + iv * 197 + (da > 0.0 ? 11 : 0)) * 61) & 65535];
						float drawn = fv > 0.20 && fv < 0.82 && row_dice > 0.42 ? (0.38 + 0.50 * fv) * (0.15 + 1.35 * row_dice * row_dice) * (1.0 + swirl) : 0.0;
						win += (drawn - win) * smear;
					}
					win += (0.09 + 0.12 * wake - win) * blur;
					win *= (0.50 + 2.0 * wave + 0.8 * wake) * on;
					// steel by the sky's own light, the lamp's on what faces it
					float face = long ? (da > 0.0 ? 1.0 : 0.30) : 0.10;
					float foot = 0.35 + 0.65 * (up / (tall + 0.01));
					r = 0.022 * face * foot + win * (1.55 - 1.30 * cold) + lamp * 0.42 * face;
					g = 0.040 * face * foot + win * (0.78 + 0.08 * cold) + lamp * 0.24 * face;
					b = 0.085 * face * foot + win * (0.26 + 1.30 * cold) + lamp * 0.11 * face;
					// a line of light up every edge
					float rim = sa > sb ? sb : sa;
					rim = rim > -0.07 - t * 0.012 ? 1.0 : 0.0;
					rim *= 0.35 + 0.65 * on;
					r += rim * (0.02 + 0.10 * wave);
					g += rim * (0.07 + 0.30 * wave);
					b += rim * (0.16 + 0.75 * wave);
				}
			} else if (hit == 2) {
				// the streets, with the traffic running down them
				float ma = da < 0.0 ? 0.0 - da : da;
				float mb = db < 0.0 ? 0.0 - db : db;
				float lane = sector * 0.5 - ma;
				float cars = fract(qz * 0.09 + (da > 0.0 ? time * 1.7 : 0.0 - time * 1.3) + cell % BLOCKS_ROUND * 0.37);
				cars = cars > 0.55 ? (cars - 0.55) * 2.2 : 0.0;
				float way = lane * radius < 0.42 ? cars * on : 0.0;
				r = 0.010 + lamp * 0.10 + (da > 0.0 ? way * 3.2 : way * 0.6);
				g = 0.013 + lamp * 0.06 + (da > 0.0 ? way * 1.2 : way * 1.2);
				b = 0.022 + lamp * 0.03 + (da > 0.0 ? way * 0.25 : way * 2.6);
				float cross = block * 0.5 - mb;
				if (cross < 0.16) {
					// the seam between two rings: it glows as they turn
					float rub = CITY_HOT[ring];
					r += (0.08 + 0.5 * wave) * on + rub * 2.4;
					g += (0.10 + 0.6 * wave) * on + rub * 1.3;
					b += (0.16 + 0.9 * wave) * on + rub * 0.5;
				}
			} else if (hit == 3) {
				r = gate * (0.022 + lamp * 0.26) + seam * (0.05 + 0.10 * beat) + lip * (1.5 + 2.2 * beat);
				g = gate * (0.034 + lamp * 0.15) + seam * (0.14 + 0.28 * beat) + lip * (0.80 + 1.2 * beat);
				b = gate * (0.060 + lamp * 0.07) + seam * (0.30 + 0.60 * beat) + lip * (0.26 + 0.5 * beat);
			}
			// the air: blue far away, warm round the light
			float hazy = 1.0 - fog;
			hazy = hazy * hazy * (0.8 + 0.5 * beat) * (0.10 + 0.90 * on) * (1.0 - swirl);
			r = r * fog + hazy * (0.055 + 0.30 * wake);
			g = g * fog + hazy * (0.115 + 0.07 * wake);
			b = b * fog + hazy * (0.225 - 0.16 * wake);
			float mid = (lx - EYE_X) * dx + (ly - EYE_Y) * dy + (lz - EYE_Z) * dz;
			mid = mid > t ? t : (mid < 0.0 ? 0.0 : mid);
			float ox = lx - EYE_X - dx * mid;
			float oy = ly - EYE_Y - dy * mid;
			float oz = lz - EYE_Z - dz * mid;
			halo = lit_by * 0.16 / (0.35 + ox * ox + oy * oy + oz * oz);
			// where the cylinder ends it is all cloud
			if (hit != 3 && EYE_Z + dz * t > CITY_END - 30.0) {
				float white = (EYE_Z + dz * t - CITY_END + 30.0) * 0.033;
				white = white > 1.0 ? 1.0 : white;
				r += (0.200 - r) * white;
				g += (0.196 - g) * white;
				b += (0.215 - b) * white;
			}
			foam *= hit == 3 ? 0.0 : lit_by;
			int o = (k * w + x) * 3;
			s[o] = r + halo * 1.0 + foam * 1.7;
			s[o + 1] = g + halo * 0.52 + foam * 0.95;
			s[o + 2] = b + halo * 0.18 + foam * 0.42;
		}
	}
	sprites_strip(s, false);
}

class CityShot : Shot {
	CityShot() : Shot("the city", 7, SLOW) {}

	// where the fall is at a beat
	array<float> place(float b) {
		float z = along(b);
		float a = track(CITY_SIDE, b);
		float r = track(CITY_OUT, b);
		return [city_x(z) + math::cos(a) * r, city_y(z) + math::sin(a) * r, z];
	}

	void rings(float b, float z) {
		float reach = 6.6 + 0.6 * smooth(4.0, 12.0, b);
		int beat_now = math::ifloor(b);
		float snap = smooth(0.0, 0.36, b - beat_now);
		CITY_TOP = 0.0;
		int first = math::ifloor(z / BLOCK) - 1 + 1024;
		for (int m = first; m < first + 24; ++m) {
			int k = m & 63;
			float at = (m - 1023.5) * BLOCK;
			// each has to be in its place by the beat before the fall is there
			float by = beat_of(at);
			float left = b < 7.0 || b > 15.0 ? 0.0 : math::clamp(math::floor(by - 0.7) - beat_now - snap, 0.0, 5.0);
			CITY_TURN[k] = left * 0.5236 * (m % 3 - 1.0) * (1.0 + m % 2);
			int style = by < 6.4 ? 0 : (by < 10.2 ? 1 : (by < 15.4 ? 2 : (by < 18.4 ? 0 : (by < 21.6 ? 1 : 0))));
			CITY_STYLE[k] = style;
			for (int i = 0; i < 4; ++i) { CITY_FORM[k * FORM + i] = FORMS[style * 4 + i]; }
			CITY_FORM[k * FORM + 4] = 0.98 - FORMS[style * 4];
			CITY_HOT[k] = left > 0.0 && m % 3 != 1 && b >= 8.0 ? falloff((b - beat_now) * 3.0) : 0.0;
			// roofs under the fall end just under it, and the ones on either side stand over it
			float a = track(CITY_SIDE, by);
			float r = track(CITY_OUT, by);
			if (r < 0.0) { a += math::pi; r = 0.0 - r; }
			float most = CITY_R - r - 0.75;
			float low = smooth(1.5, 5.0, r);
			for (int j = 0; j < BLOCKS_ROUND; ++j) {
				float off = fract((a / math::tau) - (j + 0.5) / BLOCKS_ROUND + 0.5) - 0.5;
				off = math::abs(off) * BLOCKS_ROUND;
				float own = fract(b * (j % 3 == 0 ? 0.5 : (j % 3 == 1 ? 1.0 : 2.0)) + hash1(j * 7 + k) * 0.25);
				float tall = CITY_BASE[k * BLOCKS_ROUND + j];
				if (off < 2.0) { tall = math::max(tall, 0.80 * low); }
				tall *= reach * (0.82 + 0.40 * falloff(own * 3.0));
				if (off < 1.0) { tall = math::min(tall, most + 6.0 * smooth(0.80, 1.0, off)); }
				if (by > 23.0) { tall = math::min(tall, most + 6.0 * (1.0 - smooth(23.0, 24.0, by))); }
				CITY_TALL[k * BLOCKS_ROUND + j] = tall;
				CITY_TOP = math::max(CITY_TOP, tall);
			}
		}
		for (int m = first; m < first + 24; ++m) {
			float most = 0.0;
			for (int by = -1; by < 2; ++by) { most = math::max(most, CITY_FORM[((m + by) & 63) * FORM + 1]); }
			CITY_FORM[(m & 63) * FORM + 5] = 0.98 - most;
		}
	}

	void gates(float b, float z) {
		int n = 0;
		for (int i = 0; i < GATE_AT.size() && n < 2; ++i) {
			float at = GATE_AT[i];
			float far = along(at) - z;
			if (far < 0.05 || far > 46.0) { continue; }
			// shut, until the light is through; and wide just as the eye is
			float open = 0.75 * smooth(17.0, 8.0, far) + 2.1 * smooth(9.0, 1.5, far);
			float turned = far * 0.09;
			int kind = GATE_KIND[i];
			// each ring of the lock falls into its place as we come
			if (kind == 2) { turned = 0.20 * math::max(0.0, at - 1.0 - math::floor(b) - smooth(0.0, 0.4, fract(b))); open += 0.35; }
			if (kind == 3) { turned = 0.0 - 0.12 * (math::floor(b * 2.0) + smooth(0.0, 0.5, fract(b * 2.0))); open += 0.4 * smooth(26.0, 14.0, far); }
			if (kind == 4) { open = 2.6; }
			hang(n, place(at), z + far, open, turned, kind, GATE_TILT[i]);
			++n;
		}
		for (int i = 0; i < BEAMS_AT.size() && n < GATE_SEEN; ++i) {
			float far = along(BEAMS_AT[i]) - z;
			if (far < 0.05 || far > 50.0) { continue; }
			// over us or under us, never where we go
			float tilt = track(CITY_SIDE, BEAMS_AT[i]) + math::pi * 0.5 + (hash1(i + 70) - 0.5) * 1.1;
			hang(n, place(BEAMS_AT[i]), z + far, i % 3 == 1 ? 1.5 : -1.35, b + i * 0.37, 5, tilt);
			++n;
		}
		GATES_NOW = n;
	}
	void hang(int n, array<float> at, float z, float open, float turned, int kind, float tilt) {
		GATES[n * GATE] = z;
		GATES[n * GATE + 1] = at[0];
		GATES[n * GATE + 2] = at[1];
		GATES[n * GATE + 3] = open;
		GATES[n * GATE + 4] = turned;
		GATES[n * GATE + 5] = kind;
		GATES[n * GATE + 6] = math::cos(tilt);
		GATES[n * GATE + 7] = math::sin(tilt);
	}

	void prepare(float t) override {
		float b = t / BEAT;
		CITY_B = b;
		CITY_T = t;
		CITY_BEAT = falloff(fract(b) * 3.5);
		float z = along(b);
		CITY_END = along(28.0) - 1.0;
		CITY_WAVE = z - 6.0 + fract(b * 0.5) * 90.0;
		CITY_CREST = 1.0 - smooth(14.0, 14.6, b) + 0.6 * smooth(19.0, 20.0, b);
		CITY_LIT = 1.0 - smooth(26.6, 27.9, b);
		// the lights fail, twice, and are out; and then they come on, one ring after another
		CITY_POWER = b < 14.5 ? 1.0 : (b < 14.62 ? 0.15 : (b < 14.75 ? 0.8 : (b < 14.84 ? 0.1 : (b < 14.9 ? 0.5 : 0.0))));
		CITY_FRONT = b < 16.0 ? -1000.0 : along(16.0) + 2.0 + 26.0 * (b - 16.0) + 16.0 * (b - 16.0) * (b - 16.0);
		float pull = smooth(22.0, 27.0, b);
		CITY_TWIST = 0.045 * smooth(16.5, 18.5, b) * math::sin((b - 16.5) * 0.9) * (1.0 - smooth(21.0, 23.0, b));
		CITY_WHIRL = 0.06 * pull;
		float late = math::max(0.0, b - 23.8);
		CITY_SPIN = 0.0 - 0.07 * late * late * late;
		CITY_SWIRL = 0.84 * smooth(21.6, 27.0, b);
		CITY_CONE = 0.9 * pull;
		CITY_SMEAR = 0.30 * smooth(17.0, 18.5, b) + 0.62 * smooth(21.0, 25.0, b);
		rings(b, z);
		gates(b, z);
		auto eye = place(b);
		auto lamp = place(beat_of(z + 9.0));
		auto far = place(beat_of(z + 14.0));
		// once it is a whirlpool the light goes down it ahead of us
		float gone = 30.0 * smooth(24.5, 27.5, b);
		CITY_LX = lamp[0] + 0.5 * math::sin(b * 1.3) + city_x(z + 9.0 + gone) - city_x(z + 9.0);
		CITY_LY = lamp[1] + 0.4 * math::cos(b * 1.7) + city_y(z + 9.0 + gone) - city_y(z + 9.0);
		CITY_LZ = z + 9.0 + gone;
		// down is where the nearest wall is; and it leans into its turns
		float lean = track(CITY_SIDE, b + 0.7) - track(CITY_SIDE, b - 0.2);
		float roll = track(CITY_SIDE, b) + math::pi * 0.5 + track(CITY_ROLL, b) + 0.55 * lean + 1.2 * (1.0 - smooth(0.0, 3.0, b));
		float mid = 0.42 * (1.0 - 0.3 * smooth(24.0, 26.0, b));
		float shake = 0.10 * pull + 0.05 * falloff(fract(b) * 5.0);
		float sx = shake * math::sin(t * 41.0);
		float sy = shake * math::cos(t * 37.0);
		look(eye[0], eye[1], z, far[0] + (city_x(z + 14.0) - far[0]) * mid + sx, far[1] + (city_y(z + 14.0) - far[1]) * mid + sy, z + 14.0,
			roll, 0.84 - 0.08 * CITY_BEAT - 0.16 * smooth(16.0, 17.0, b) * (1.0 - smooth(17.0, 19.0, b)) - 0.20 * pull);
		auto drain = see(city_x(z + 60.0), city_y(z + 60.0), z + 60.0);
		CITY_DU = drain[0];
		CITY_DV = drain[1];
		EXPOSURE = 1.35;
		GLOW = 0.42;
		KNEE = 0.45;
		SPLIT = 3.0 * CITY_BEAT * CITY_POWER + 5.0 * falloff((b - 16.0) * 1.6) * (b < 16.0 ? 0.0 : 1.0) + 2.0 * pull * CITY_BEAT;
		WASH = 0.9 * (1.0 - smooth(0.0, 0.9, b));
		sprites_clear();
		auto c = see(CITY_LX, CITY_LY, CITY_LZ);
		if (c[2] > 0.0) {
			float k = (1.0 + 0.6 * CITY_BEAT) * CITY_LIT;
			sprite(0, c[0], c[1], 1.6 * c[2], 1.6 * c[2], 0.6 * k, 0.31 * k, 0.10 * k, 0.0);
			sprite(2, c[0], c[1], 0.22 * c[2], 0.44 * c[2], 9.0 * CITY_LIT, 5.8 * CITY_LIT, 2.7 * CITY_LIT, CITY_LIT);
		}
	}
	void paint(array<array<float>>& target) override { brush(target, Brush::CITY); }
}
