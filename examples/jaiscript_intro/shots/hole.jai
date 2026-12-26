// 14  THE STRIP, 15  THE SPIRAL and 16  THE HOLE. One scene fills the screen; it is a picture on a strip of film, and the
// strip runs on: every picture on it is a shot of this film, running. The strip bends, its end winds into a spiral, the
// middle grows heavy, light no longer goes straight, and the spiral is the disc round a black hole. It takes everything.

array<string> CLIP_SHOTS = ["the tree", "the figures", "the city", "the clouds", "the splash", "the cave", "the tree", "the well"];
array<float> CLIP_FROM = [16.4, 5.6, 7.6, 4.0, 1.0, 9.0, 2.6, 1.0];      // where each begins, in its shot ...
array<float> CLIP_LONG = [7.0, 12.0, 8.0, 11.0, 5.8, 5.2, 9.0, 8.0];     // ... and when it begins again
int CLIPS_N = 8;
array<array<float>> CLIP_PIX;  // what each shows now ...
array<int> CLIP_KEY;           // ... and which frame of it that is
array<int> CLIP_W;             // pixels of it
array<int> CLIP_H;
array<int> CLIP_OF;            // which one is shown in its place
array<int> CLIP_AT;            // where each begins in ...
array<float> CLIPS;            // ... all of them, flat
array<float> CLIP_GAIN;        // its light, times its own exposure

float FM_BEND = 0.01;          // how far the strip is bent: 0 is straight, 1 the spiral
float FM_LOOSE = 1.0;          // from one turn of it to the next, in widths of the strip
float FM_LONG = 1.0472;        // a picture and its frame, along the strip
float FM_RUN = 0.0;            // how far it has run, in pictures
float FM_UP = 0.0;             // the side of the spiral the strip is seen on at first

float HO_MASS = 0.0;           // 0: light goes straight
float HO_IN = 0.0;             // the disc, from here ...
float HO_OUT = 1000.0;         // ... to here
float HO_FIRE = 0.0;           // how far the pictures have become fire
float HO_T = 0.0;
float HO_BEAT = 0.0;
float HO_SKY = 0.0;

void bake_spiral() {
	CLIP_PIX = [];
	CLIP_KEY = [];
	CLIP_W = [];
	CLIP_H = [];
	CLIP_AT = [];
	CLIP_OF = [];
	CLIP_GAIN = [];
	for (int i = 0; i < CLIPS_N; ++i) {
		CLIP_PIX.push([0.0, 0.0, 0.0]);
		CLIP_KEY.push(-1);
		CLIP_W.push(1);
		CLIP_H.push(1);
		CLIP_AT.push(i * 3);
		CLIP_OF.push(i);
		CLIP_GAIN.push(1.0);
	}
	CLIPS = [];
	CLIPS.resize(CLIPS_N * 3);
}

// a shot into a picture of its own, of so many rows of cells and of the screen's shape
void picture(int i, int shot, float t, int rows, int at) {
	screen_reset();
	int was = SHOT;
	float was_t = SHOT_T;
	float was_beat = BEAT;
	int cols = math::max(8, COLS * rows / ROWS);
	DETAIL = math::clamp(rows * 1.0 * rows / (ROWS * ROWS), 0.30, 1.0);
	// the clouds of all of them boil by one clock, so that one sky does for three; in a small one nobody sees how fast
	BOIL_NOW = at;
	BOIL_STEP = DETAIL < 0.5 ? 8 : 4;
	auto small = make_strips(cols, rows);
	SHOT = shot;
	SHOT_T = t;
	BEAT = FILM[shot].beat;
	FILM[shot].prepare(t);
	FILM[shot].paint(small);
	DETAIL = 1.0;
	BOIL_STEP = 2;
	BOIL_NOW = -1;
	SHOT = was;
	SHOT_T = was_t;
	BEAT = was_beat;
	CLIP_GAIN[i] = EXPOSURE * 0.9;
	CLIP_W[i] = cols * 2;
	CLIP_H[i] = rows * 3;
	array<float> result;
	for (const auto& s : small) { result.append(array::slice(s, 0, cols * 18)); }
	CLIP_PIX[i] = result;
}

// The pictures from `first` to `last` on the strip at a time, that much of the screen in size; each is new in one of `every`
// frames, neighbours in different ones, and takes another size when its turn comes: any frame has as much to paint as any
// other. The one that comes into sight next is made once ahead of time, on its own turn, and past it the same ones are
// shown once more.
void clips_at(float t, int first, int last, float size, int every) {
	int frame = math::itrunc(t * 30.0 + 0.5);
	int run = last - first + 1;
	bool fresh = false;
	for (int n = first; n < first + CLIPS_N; ++n) {
		int i = (n + CLIPS_N) % CLIPS_N;
		CLIP_OF[i] = n <= last ? i : (first + (n - first) % run + CLIPS_N) % CLIPS_N;
		int at = math::max(0, frame - (frame + every - (n + every) % every) % every);
		bool made = CLIP_KEY[i] >= at && CLIP_KEY[i] <= frame;
		if (made || n > last + 1 || (n > last && (at < frame || at - CLIP_KEY[i] < 40))) { continue; }
		CLIP_KEY[i] = at;
		float part = n == 0 ? size : math::min(size, 0.5);
		picture(i, shot_index(CLIP_SHOTS[i]), CLIP_FROM[i] + fract(at / 30.0 / CLIP_LONG[i]) * CLIP_LONG[i], math::max(10, cast<int>(ROWS * part)), at);
		fresh = true;
	}
	if (!fresh) { return; }
	CLIPS = [];
	for (int i = 0; i < CLIPS_N; ++i) {
		CLIP_AT[i] = CLIPS.size();
		CLIPS.append(CLIP_PIX[i]);
	}
}

float HO_WIND = 0.0;           // how much further round the inner turns have run than the outer ones
float HO_ARMS = 0.0;           // where the disc's two arms stand, in turns
float HO_RUSH = 0.0;           // the seconds the fire has been going round for, at its own pace
float HO_BURN = 0.0;           // inside this the pictures have become fire
float HO_WHITE = 0.0;          // and how far the fire has come to white heat, from the inside out

void hole_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float mass = HO_MASS;
	float in = HO_IN;
	float out = HO_OUT;
	float fire = HO_FIRE;
	float beat = HO_BEAT;
	float bend = FM_BEND;
	float loose = FM_LOOSE;
	float wind = HO_WIND;
	float frames = 6.2831853 / (bend * FM_LONG);
	float up = 0.5 + FM_UP * 0.15915494;
	float turnover = HO_RUSH * 0.55;
	float age0 = (turnover - math::floor(turnover)) * 1.8;
	float seed0 = math::floor(turnover) * 71.0;
	float age1 = (turnover + 0.5 - math::floor(turnover + 0.5)) * 1.8;
	float seed1 = math::floor(turnover + 0.5) * 71.0 + 128.0;
	float white = HO_WHITE;
	float eye_far = 1.0 / (math::sqrt(EYE_X * EYE_X + EYE_Z * EYE_Z) + 0.0001);
	float fresh = age0 * 1.111 - 1.0;
	fresh = fresh < 0.0 ? 0.0 - fresh : fresh;
	// a line of light one pixel wide where the photons turn
	float fine = mass * 0.03 + px * 0.55 * math::sqrt(EYE_X * EYE_X + EYE_Y * EYE_Y + EYE_Z * EYE_Z) / EYE_F;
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
			float qx = EYE_X;
			float qy = EYE_Y;
			float qz = EYE_Z;
			float r = 0.0;
			float g = 0.0;
			float b = 0.0;
			float clear = 1.0;
			// the turning force on light: 1.5 times the square of its swing round the hole
			float hx = qy * dz - qz * dy;
			float hy = qz * dx - qx * dz;
			float hz = qx * dy - qy * dx;
			float swing = 1.5 * mass * (hx * hx + hy * hy + hz * hz);
			float close = 1000.0;
			for (int i = 0; i < 64; ++i) {
				float r2 = qx * qx + qy * qy + qz * qz;
				float dist = math::sqrt(r2);
				close = dist < close ? dist : close;
				if (dist < mass) { clear = 0.0; break; }
				float step = 0.0;
				if (mass == 0.0) { step = 100000.0; }
				else {
					step = dist * 0.16;
					// not over the disc's plane in one stride when near it
					if (dist > 24.0 && qx * dx + qy * dy + qz * dz > 0.0) { break; }
					float pull = 0.0 - swing / (r2 * r2 * dist) * step;
					dx += qx * pull;
					dy += qy * pull;
					dz += qz * pull;
				}
				float ny = qy + dy * step;
				if ((qy > 0.0 && ny <= 0.0) || (qy < 0.0 && ny >= 0.0)) {
					// through the plane of the disc
					float f = qy / (qy - ny);
					float ax = qx + dx * step * f;
					float az = qz + dz * step * f;
					float rad = math::sqrt(ax * ax + az * az) + 0.00001;
					if (rad > in && rad < out) {
						// how far round it is, half a turn either way from the side the strip came from
						float turn = up - math::atan2(az, ax) * 0.15915494;
						turn -= math::floor(turn);
						// the nearer, the faster: the turns wind up, until at the edge of the dark time itself stands
						float whirl = 1.0 / (rad * math::sqrt(rad) + 0.6);
						if (mass > 0.0 && rad > out * (0.86 + 0.28 * noise(turn * 256.0, rad * 3.0 + 30.0))) { qx += dx * step; qy = ny; qz += dz * step; continue; }
						float slow = mass > 0.0 ? 1.0 - mass * 0.985 / rad : 1.0;
						slow = slow > 0.0 ? math::sqrt(slow) : 0.0;
						float burnt = fire <= 0.0 ? 0.0 : (HO_BURN - rad) * 0.45;
						burnt = burnt < 0.0 ? 0.0 : (burnt > 1.0 ? 1.0 : burnt);
						float cr = 0.0;
						float cg = 0.0;
						float cb = 0.0;
						float thick = 1.0;
						if (burnt < 1.0) {
							float place = turn - 0.5 + wind * whirl;
							float p = math::log(rad * bend) * 1.55 / (bend * loose) - place + 0.5;
							float band = math::floor(p);
							float across = (p - band - 0.5) * loose + 0.5;
							float along = (place + band) * frames + FM_RUN;
							float tile = math::floor(along);
							float fx = along - tile;
							if (across < 0.0 || across > 1.0) { thick = 0.0; }
							else if (across < 0.10 || across > 0.90) {
								// the edge of the strip, with its holes
								float hole = along * 5.0;
								hole -= math::floor(hole);
								float edge = across < 0.5 ? across : 1.0 - across;
								bool punched = hole > 0.28 && hole < 0.72 && edge > 0.028 && edge < 0.076;
								cr = punched ? 0.55 + 0.6 * beat : 0.012;
								cg = punched ? 0.42 + 0.5 * beat : 0.010;
								cb = punched ? 0.62 + 0.6 * beat : 0.016;
							} else if (fx > 0.025 && fx < 0.975) {
								int which = CLIP_OF[(cast<int>(tile) + 80000) % CLIPS_N];
								int cw = CLIP_W[which];
								int ch = CLIP_H[which];
								int ix = cast<int>((fx - 0.025) * 1.0526316 * cw);
								int iy = cast<int>((0.90 - across) * 1.25 * ch);
								ix = ix >= cw ? cw - 1 : ix;
								iy = iy >= ch ? ch - 1 : (iy < 0 ? 0 : iy);
								int at = CLIP_AT[which] + (iy * cw + ix) * 3;
								float gain = CLIP_GAIN[which];
								cr = CLIPS[at] * gain;
								cg = CLIPS[at + 1] * gain;
								cb = CLIPS[at + 2] * gain;
								cr = cr > 3.0 ? 3.0 : cr;
								cg = cg > 3.0 ? 3.0 : cg;
								cb = cb > 3.0 ? 3.0 : cb;
							}
							// toward the middle it is brighter, and white in the end
							float hot = 0.06 / (0.02 + rad * rad * 0.8);
							cr += hot * 1.0;
							cg += hot * 0.74;
							cb += hot * 0.52;
						}
						if (fire > 0.0) {
							// fire: clouds of it that go round as planets do, the nearer the faster. What turns like that is soon
							// drawn out into rings, and a ring's turning is not seen: so it is carried for a while and then taken
							// afresh, twice over, one coming as the other goes
							float pace = (1.9 + 1.6 * white) * whirl * (0.25 + 0.75 * slow);
							float sink = rad * 34.0 + HO_T * 11.0;
							float coil = turn - math::log(rad) * 0.42;
							float thread = noise((coil + pace * age0) * 256.0 + seed0, sink) * (1.0 - fresh) + noise((coil + pace * age1) * 256.0 + seed1, sink + 91.0) * fresh;
							thread = thread * 0.72 + noise((turn + (wind + 2.7) * whirl) * 256.0 + 60.0, rad * 70.0 + HO_T * 14.0) * 0.28;
							thread = thread * thread * thread * 5.2;
							// two arms, wound the way it falls
							float arm = 0.5 + 0.5 * math::cos((turn + HO_ARMS - math::log(rad) * 0.62) * 12.566371);
							thread *= 0.50 + 1.15 * arm * arm;
							float heat = 3.6 / (rad + 0.4) + 0.25;
							float hue = HO_T * 0.9 + rad * 0.75;
							float fr = thread * heat * (0.50 + 0.46 * math::cos(hue));
							float fg = thread * heat * (0.20 + 0.18 * math::cos(hue + 1.3));
							float fb = thread * heat * (0.42 + 0.42 * math::cos(hue + 3.0));
							// before there is a hole the middle is white
							float core = (1.0 - mass) * 1.6 / (0.25 + rad * rad);
							core = core > 1.0 ? 1.0 : core;
							fr += (1.6 - fr) * core;
							fg += (1.25 - fg) * core;
							fb += (0.95 - fb) * core;
							cr += (fr - cr) * burnt;
							cg += (fg - cg) * burnt;
							cb += (fb - cb) * burnt;
							// white heat: as far out as it reaches, less far on the side that lies before the hole, and embers past it
							float glare = 0.0;
							float lift = 1.0;
							if (white > 0.0) {
								float front = (ax * EYE_X + az * EYE_Z) / rad * eye_far;
								front = front < 0.0 ? 0.0 : front * front;
								float hot = (white * out * 0.93 - rad - 2.6 * front * white) * 0.70;
								hot = hot < 0.0 ? 0.0 : (hot > 1.0 ? 1.0 : hot);
								glare = white * 6.0 - rad * 0.55;
								glare = glare < 0.0 ? 0.0 : (glare > 1.0 ? 1.0 : glare);
								// a thin sheet: the flatter one looks along it, the more there is of it
								float steep = dy * dy / (dx * dx + dy * dy + dz * dz);
								float band = (0.16 + 0.95 * (thread > 2.2 ? 2.2 : thread)) * (0.50 + 0.42 / (0.30 + 1.6 * steep)) * (0.70 + 1.1 / rad);
								// where there is less of it it is less hot
								hot *= band > 0.9 ? 1.0 : 0.35 + band * 0.72;
								// over and under the hole only the inner part of it is bright: a ring
								lift = (steep * 7.0 > 1.0 ? 1.0 : steep * 7.0) * (rad > 3.4 ? (rad - 3.4) * 0.34 : 0.0);
								lift = 1.0 - (lift > 0.92 ? 0.92 : lift) * white;
								band *= lift;
								cr += (band * (0.75 + 2.30 * hot) - cr) * glare;
								cg += (band * (0.22 + 1.30 * hot + 1.38 * hot * hot) - cg) * glare;
								cb += (band * (0.05 + 2.75 * hot * hot) - cb) * glare;
							}
							// the side that comes toward us is brighter and bluer, the one that goes redder; and all of it
							// reddens and goes out as it nears the edge
							float toward = (az * dx - ax * dz) / (rad * math::sqrt(dx * dx + dy * dy + dz * dz));
							float speed = 0.80 / math::sqrt(rad + 0.6);
							speed = (speed > 0.62 ? 0.62 : speed) * (1.0 - 0.72 * glare);
							float shift = 1.0 / (1.0 - speed * toward);
							float power = shift * shift * shift * 0.72;
							shift *= slow;
							float dim = slow * slow;
							cr *= 1.0 + (power * dim * (1.25 - 0.25 * shift) - 1.0) * fire;
							cg *= 1.0 + (power * dim * slow * (0.72 + 0.28 * shift) - 1.0) * fire;
							cb *= 1.0 + (power * dim * dim * (0.40 + 0.60 * shift) - 1.0) * fire;
							// what is inside the last orbit falls straight in, and there is little of it
							float lip = (rad - mass * 1.35) * 0.95;
							lip = lip > 1.0 ? 1.0 : (lip < 0.0 ? 0.0 : lip * lip);
							float rim = (out - rad) * 0.5;
							rim = rim > 1.0 ? 1.0 : rim;
							float veil = lip * rim * (0.45 + 0.5 * thread + 0.35 * glare) * (0.35 + 0.65 * lift);
							thick *= 1.0 + (veil - 1.0) * burnt * fire;
							thick = thick > 1.0 ? 1.0 : (thick < 0.0 ? 0.0 : thick);
						}
						r += cr * clear * thick;
						g += cg * clear * thick;
						b += cb * clear * thick;
						clear *= 1.0 - thick;
						if (clear < 0.03) { break; }
					}
				}
				if (mass == 0.0) { break; }
				qx += dx * step;
				qy = ny;
				qz += dz * step;
			}
			if (clear > 0.02 && HO_SKY > 0.0) {
				// the stars, wherever the light came from
				float nl = 1.0 / math::sqrt(dx * dx + dy * dy + dz * dz);
				float a = math::atan2(dz, dx) * 40.7437;
				float c = dy * nl * 90.0;
				float dust = noise((a < 0.0 ? 0.0 - a : a) * 0.5 + 40.0, c * 0.5) * noise(a * 1.0, c * 1.0 + 80.0);
				float star = noise(a * 41.0, c * 41.0);
				star = star > 0.80 ? (star - 0.80) * 14.0 : 0.0;
				float far = clear * HO_SKY;
				r += far * (dust * 0.16 + star * 0.9);
				g += far * (dust * 0.07 + star * 0.95);
				b += far * (dust * 0.30 + star * 1.2);
			}
			// the ring of light that went round before it got away
			if (mass > 0.0 && clear > 0.0) {
				float ring = (close - mass * 1.52) / fine;
				ring *= ring;
				ring = 1.0 / (1.0 + ring * ring) * fire * clear;
				r += ring * 2.6;
				g += ring * 2.1;
				b += ring * 1.8;
				if (white > 0.0 && close > mass) {
					// and the light that lies in the dust round it all
					float dusk = white * clear * math::exp((close - mass * 1.5) * -0.60);
					r += dusk * 0.15;
					g += dusk * 0.17;
					b += dusk * 0.32;
				}
			}
			s[o] = r;
			s[o + 1] = g;
			s[o + 2] = b;
			o += 3;
		}
	}
	sprites_strip(s, false);
}

array<float> ST_DIST = [0.0, 0.300, 0.7, 0.336, 2.4, 0.338, 4.4, 0.53, 8.0, 0.56, 12.0, 0.66, 15.0, 0.92, 18.0, 1.55, 21.0, 2.9, 24.0, 4.30, 27.0, 4.6];
array<float> ST_TILT = [2.4, 1.55, 5.0, 1.42, 8.0, 1.22, 12.0, 1.02, 16.0, 0.96, 20.0, 1.10, 24.0, 1.40, 27.0, 1.50];
array<float> ST_YAW = [2.4, 0.0, 5.0, 0.12, 8.0, -0.22, 12.0, -0.62, 16.0, -0.55, 20.0, -0.10, 24.0, 0.15, 30.0, 0.30, 60.0, 1.30];
array<float> ST_ROLL = [2.4, 0.0, 5.0, -0.05, 8.0, 0.09, 12.0, 0.26, 16.0, 0.10, 20.0, -0.20, 24.0, 0.10, 30.0, 0.60, 40.0, 0.0];

// how far the film has run, in pictures: it stands, it glides, and it does not stop getting faster
float film_run(float b) {
	float late = math::max(0.0, b - 14.0);
	float step = b < 22.0 ? 0.0 : 0.18 * (math::ifloor(b - 22.0) + smooth(0.0, 0.45, fract(b)));
	return 0.5 + 0.26 * (math::max(0.0, b - 2.4) - 0.9 * smooth(2.4, 4.6, b)) + 0.020 * late * late + step;
}

// The three shots are one: b counts from the first picture to the last of the hole, 60. `c` is the same in the hole's own
// count, which the spiral shares: 24 where the hole begins.
void film_view(float t, float b) {
	float c = b - 16.0;
	FM_RUN = film_run(b);
	float curl = track([9.0, 0.0, 14.0, 0.24, 19.0, 0.66, 24.0, 1.0], b);
	FM_BEND = math::exp((curl - 1.0) * 5.3);
	FM_LOOSE = 1.0 + 4.5 * (1.0 - smooth(13.0, 24.0, b));
	FM_LONG = mixf(WIDE * 0.516 / 0.95, 1.0472, smooth(15.0, 24.0, b));
	float dist = b < 27.0 ? track(ST_DIST, b) : mixf(4.6, 15.5, smooth(12.0, 25.0, c)) - 5.0 * smooth(27.0, 40.0, c);
	// at the end it takes the disc as well
	float take = smooth(39.2, 41.9, c);
	HO_BURN = 14.0 * smooth(18.5, 34.0, c);
	HO_OUT = c < 17.0 ? 1000000.0 : (mixf(60.0, 9.5, smooth(17.0, 28.0, c)) - 2.0 * smooth(28.5, 34.5, c)) * (1.0 - take) + 0.01;
	// what the camera sees of the strip decides how many pictures are painted, and how large: none once all of it is fire
	if (HO_OUT > HO_BURN - 2.23) {
		float seen = 0.348 / dist;
		// the first fills the screen; as it draws back it needs less and less of that, and the others never had it
		float size = b < 2.2 ? 1.0 : (seen > 0.74 ? 0.75 : (seen > 0.60 ? 0.5 : (b < 17.0 ? 0.3333 : 0.25)));
		// they come into sight one after the other, and the one before later. On the spiral five are enough, and once it
		// swirls they can stand still
		int here = math::ifloor(film_run(math::min(b, 17.0)));
		int ahead = b < 2.2 ? 0 : 1 + math::clamp(math::ifloor(b * 2.0 - 16.0), 0, 2);
		if (c < 18.0 || CLIP_KEY[(here + CLIPS_N) % CLIPS_N] < 0) {
			clips_at(t, b < 4.6 ? here : here - 1, here + ahead, size, b < 4.6 ? 2 : (b < 9.0 ? 3 : 5));
		}
	}
	screen_reset();
	HO_T = t - 8.0;
	HO_BEAT = falloff(fract(b) * 3.2) * smooth(2.0, 6.0, b);
	float heavy = smooth(17.0, 27.0, c);
	HO_FIRE = smooth(19.0, 27.0, c);
	HO_WHITE = smooth(30.6, 35.4, c) * (1.0 - smooth(40.6, 41.8, c));
	HO_WIND = 0.0;
	if (c > 16.0) {
		float w = c - 16.0;
		HO_WIND = 0.030 * w * w + 0.0016 * w * w * w + 14.0 * take * take;
	}
	HO_ARMS = 0.10 * c + 0.0045 * math::max(0.0, c - 20.0) * math::max(0.0, c - 20.0) + 1.6 * take * take;
	HO_RUSH = t * (1.0 + 0.030 * math::max(0.0, c - 24.0)) + 0.030 * math::max(0.0, c - 29.0) * math::max(0.0, c - 29.0) + 2.5 * take * take;
	HO_MASS = heavy <= 0.0 ? 0.0 : 0.02 + 0.98 * heavy;
	HO_MASS *= 1.0 - 0.999 * smooth(40.8, 42.6, c);
	HO_IN = HO_MASS * (1.0 - take);
	HO_SKY = b < 30.0 ? 0.55 * smooth(2.0, 5.0, b) * (1.0 - smooth(20.0, 24.0, b)) : smooth(14.0, 20.0, c) * (1.0 - 0.45 * HO_WHITE) * (1.0 - smooth(40.4, 42.2, c));
	// over the strip first; then over the middle of the spiral, down to its edge, then over it again
	FM_UP = -2.2;
	float tilt = c < 11.0 ? track(ST_TILT, b) : 1.50 - 1.32 * smooth(11.0, 27.0, c) + 0.26 * smooth(27.0, 31.0, c) - 0.30 * smooth(31.0, 35.2, c);
	// at last it is looked at from further and further away through a longer and longer lens: the space round it flattens
	float lens = 1.35 + 2.85 * smooth(27.0, 35.2, c);
	if (c > 27.0) { dist = mixf(15.5, 7.0 - 0.45 * smooth(35.0, 41.0, c), smooth(27.0, 35.2, c)) * lens / 1.35; }
	float round = FM_UP + math::pi + track(ST_YAW, b);
	float over = (1.0 - smooth(18.0, 24.0, b)) / FM_BEND;
	float tx = math::cos(FM_UP) * over;
	float tz = math::sin(FM_UP) * over;
	float roll = track(ST_ROLL, b) + 0.22 * smooth(22.0, 34.0, c);
	look(tx + math::cos(tilt) * math::cos(round) * dist, math::sin(tilt) * dist, tz + math::cos(tilt) * math::sin(round) * dist, tx, 0.0, tz, roll, lens);
	EXPOSURE = 1.25 + 0.25 * HO_BEAT;
	SATURATION = 1.3;
	GLOW = 0.34 + 0.16 * smooth(20.0, 28.0, c) - 0.12 * HO_WHITE;
	KNEE = 0.9 + 0.7 * HO_WHITE;
	SPLIT = 3.0 * HO_BEAT * smooth(18.0, 24.0, b) * (1.0 - smooth(14.0, 18.0, c));
	WASH = 0.95 * falloff(b * 5.0);
	FADE = 1.0 - smooth(41.6, 42.7, c);
	sprites_clear();
	// the light in the middle of it all, until it is too heavy to shine
	float shine = 1.0 - smooth(18.0, 23.0, c);
	if (shine > 0.0) {
		auto m = see(0.0, 0.0, 0.0);
		if (m[2] > 0.0) {
			sprite(0, m[0], m[1], 0.34, 0.34, 1.4 * shine, 0.85 * shine, 0.4 * shine, 0.0);
			sprite(2, m[0], m[1], 0.035, 0.07, 9.0 * shine, 6.4 * shine, 3.6 * shine, shine);
		}
	}
	// and what is left at the end of it: a point
	float point = smooth(41.0, 42.4, c) * (1.0 - smooth(43.2, 43.8, c));
	if (point > 0.0) {
		FADE = math::max(FADE, point);
		sprite(0, 0.0, 0.0, 0.10, 0.10, 2.5 * point, 2.2 * point, 1.9 * point, 0.0);
	}
}

class StripShot : Shot {
	StripShot() : Shot("the strip", 6, QUICK) {}
	void prepare(float t) override { film_view(t, t / BEAT); }
	void paint(array<array<float>>& target) override { brush(target, Brush::HOLE); }
}

class SpiralShot : Shot {
	SpiralShot() : Shot("the spiral", 4, QUICK) {}
	void prepare(float t) override { film_view(t + 12.0, t / BEAT + 24.0); }
	void paint(array<array<float>>& target) override { brush(target, Brush::HOLE); }
}

class HoleShot : Shot {
	HoleShot() : Shot("the hole", 5, QUICK) {}
	void prepare(float t) override { film_view(t + 20.0, t / BEAT + 40.0); }
	void paint(array<array<float>>& target) override { brush(target, Brush::HOLE); }
}
