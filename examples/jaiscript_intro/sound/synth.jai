// The orchestra: five kinds of voice, one hall, and a list of notes. Every sample is computed here, in ten-second pieces
// side by side; a piece starts two and a half seconds early so its hall is already ringing.

int RATE = 44100;
int PIECE = 441000;            // samples a piece
int EARLY = 110250;
int NOTE = 12;                 // floats a note: start, seconds held, kind, hz, volume, pan, hall, then five of its voice's own
array<float> SCORE;
float SONG = 0.0;              // seconds
array<float> DEEP;             // while the light is under water, so is the sound: from, to, and the seconds it takes to come up

int TABLE = 2048;
array<float> T_SINE;
array<float> T_SOFT;           // a few harmonics
array<float> T_RICH;           // a bowed string's many
array<float> T_VOICE;          // an open vowel
array<float> T_NOISE;

array<float> table_of(array<float> harmonics) {
	array<float> result;
	result.resize(TABLE);
	float peak = 0.0;
	for (int i = 0; i < TABLE; ++i) {
		float v = 0.0;
		for (int h = 0; h < harmonics.size(); ++h) { v += harmonics[h] * math::sin(math::tau * i * (h + 1) / TABLE + h * h * 0.37); }
		result[i] = v;
		peak = math::max(peak, math::abs(v));
	}
	for (int i = 0; i < TABLE; ++i) { result[i] = result[i] / peak; }
	return result;
}

void bake_tables() {
	T_SINE = table_of([1.0]);
	T_SOFT = table_of([1.0, 0.36, 0.16, 0.07, 0.03]);
	array<float> rich;
	for (int h = 1; h < 22; ++h) { rich.push(falloff(h * 0.07) / h); }
	T_RICH = table_of(rich);
	T_VOICE = table_of([1.0, 0.75, 0.62, 0.30, 0.10, 0.06, 0.09, 0.07, 0.03]);
	T_NOISE.resize(65536);
	for (int i = 0; i < 65536; ++i) { T_NOISE[i] = hash1(i + 77) * 2.0 - 1.0; }
}

// ------------------------------------------------------------------ voices ---
// Each adds its note to `mix` (left, right) and `hall`, for the samples from `s0` on.

// 0 struck and plucked: a bright table that dies fast over a soft one that does not. own: bright, its decay, soft's decay, knock
void struck(array<float>& mix, array<float>& hall, int s0, int n, int e) {
	float hz = SCORE[e + 3];
	float bright = SCORE[e + 7];
	float d1 = SCORE[e + 8];
	float d2 = SCORE[e + 9];
	float knock = SCORE[e + 10];
	int begin = cast<int>(SCORE[e] * RATE);
	float held = SCORE[e + 1];
	int last = begin + cast<int>((held + 0.5) * RATE);
	int a = begin > s0 ? begin : s0;
	int z = last < s0 + n ? last : s0 + n;
	if (a >= z) { return; }
	float t = (a - begin) * 1.0 / RATE;
	float step = hz * TABLE / RATE;
	float phase = (a - begin) * step;
	float e1 = bright * falloff(t * d1);
	float e2 = falloff(t * d2);
	float e3 = knock * falloff(t * 90.0);
	float m1 = falloff(d1 / RATE);
	float m2 = falloff(d2 / RATE);
	float m3 = falloff(90.0 / RATE);
	int off = begin + cast<int>(held * RATE);
	float left = SCORE[e + 4] * (1.0 - SCORE[e + 5]);
	float right = SCORE[e + 4] * (1.0 + SCORE[e + 5]);
	float send = SCORE[e + 4] * SCORE[e + 6];
	int mask = TABLE - 1;
	for (int i = a; i < z; ++i) {
		int p = cast<int>(phase) & mask;
		float v = T_RICH[p] * e1 + T_SOFT[p] * e2 + T_NOISE[(i * 3) & 65535] * e3;
		int since = i - begin;
		if (since < 90) { v *= since * 0.0111; }
		if (i > off) { float r = 1.0 - (i - off) * 2.0 / RATE; v *= r > 0.0 ? r * r : 0.0; }
		int k = (i - s0) * 2;
		mix[k] += v * left;
		mix[k + 1] += v * right;
		hall[i - s0] += v * send;
		phase += step;
		e1 *= m1;
		e2 *= m2;
		e3 *= m3;
	}
}

// 1 bells and bars: three tones of their own. own: second's ratio, its level, third's ratio, its level, decay
void bell(array<float>& mix, array<float>& hall, int s0, int n, int e) {
	float hz = SCORE[e + 3];
	float decay = SCORE[e + 11];
	int begin = cast<int>(SCORE[e] * RATE);
	int last = begin + cast<int>((SCORE[e + 1] + 5.5 / decay) * RATE);
	int a = begin > s0 ? begin : s0;
	int z = last < s0 + n ? last : s0 + n;
	if (a >= z) { return; }
	float t = (a - begin) * 1.0 / RATE;
	float step1 = hz * TABLE / RATE;
	float step2 = step1 * SCORE[e + 7];
	float step3 = step1 * SCORE[e + 9];
	float p1 = (a - begin) * step1;
	float p2 = (a - begin) * step2;
	float p3 = (a - begin) * step3;
	float e1 = falloff(t * decay);
	float e2 = SCORE[e + 8] * falloff(t * decay * 2.6);
	float e3 = SCORE[e + 10] * falloff(t * decay * 5.0);
	float m1 = falloff(decay / RATE);
	float m2 = falloff(decay * 2.6 / RATE);
	float m3 = falloff(decay * 5.0 / RATE);
	float left = SCORE[e + 4] * (1.0 - SCORE[e + 5]);
	float right = SCORE[e + 4] * (1.0 + SCORE[e + 5]);
	float send = SCORE[e + 4] * SCORE[e + 6];
	int mask = TABLE - 1;
	for (int i = a; i < z; ++i) {
		float v = T_SINE[cast<int>(p1) & mask] * e1 + T_SINE[cast<int>(p2) & mask] * e2 + T_SINE[cast<int>(p3) & mask] * e3;
		int since = i - begin;
		if (since < 60) { v *= since * 0.01667; }
		int k = (i - s0) * 2;
		mix[k] += v * left;
		mix[k + 1] += v * right;
		hall[i - s0] += v * send;
		p1 += step1;
		p2 += step2;
		p3 += step3;
		e1 *= m1;
		e2 *= m2;
		e3 *= m3;
	}
}

// 2 bowed, blown and sung: two detuned tables, one toward each ear. own: how rich (2 and over sings), attack, release, vibrato, swell
void sustained(array<float>& mix, array<float>& hall, int s0, int n, int e) {
	float hz = SCORE[e + 3];
	float rich = SCORE[e + 7];
	bool sung = rich >= 2.0;
	rich = sung ? rich - 2.0 : rich;
	float attack = SCORE[e + 8];
	float release = SCORE[e + 9];
	float vibrato = SCORE[e + 10];
	float swell = SCORE[e + 11];
	float held = SCORE[e + 1];
	int begin = cast<int>(SCORE[e] * RATE);
	int last = begin + cast<int>((held + release) * RATE);
	int a = begin > s0 ? begin : s0;
	int z = last < s0 + n ? last : s0 + n;
	if (a >= z) { return; }
	float step = hz * TABLE / RATE;
	float p1 = (a - begin) * step * 1.0023;
	float p2 = (a - begin) * step * 0.9977 + 700.0;
	float p3 = (a - begin) * step * 1.0004 + 1300.0;
	float left = SCORE[e + 4] * (1.0 - SCORE[e + 5]);
	float right = SCORE[e + 4] * (1.0 + SCORE[e + 5]);
	float send = SCORE[e + 4] * SCORE[e + 6];
	int mask = TABLE - 1;
	float gain = 0.0;
	float more = 0.0;
	float wide = vibrato * TABLE / 6.2832 * 0.16;
	for (int i = a; i < z; ++i) {
		if (i == a || (i & 63) == 0) {
			float t = (i - begin) * 1.0 / RATE;
			float at = t < attack ? t / attack : 1.0;
			gain = at * at * (3.0 - 2.0 * at);
			gain *= 1.0 + swell * (held > 0.0 ? (t < held ? t / held : 1.0) : 0.0);
			if (t > held) { float r = 1.0 - (t - held) / release; gain *= r > 0.0 ? r * r : 0.0; }
			more = wide * hz * 0.01 * math::sin(t * 33.0 + hz) * (t < 0.5 ? t * 2.0 : 1.0);
		}
		int i1 = cast<int>(p1 + more) & mask;
		int i2 = cast<int>(p2 - more) & mask;
		int i3 = cast<int>(p3 + more) & mask;
		float x = 0.0;
		float y = 0.0;
		if (sung) {
			float c = T_VOICE[i3] * 0.5;
			x = T_VOICE[i1] * 0.7 + c;
			y = T_VOICE[i2] * 0.7 + c;
		} else {
			float c = T_SOFT[i3] * (1.0 - rich) + T_RICH[i3] * rich;
			x = T_RICH[i1] * rich + T_SOFT[i1] * (1.0 - rich) * 0.6 + c * 0.6;
			y = T_RICH[i2] * rich + T_SOFT[i2] * (1.0 - rich) * 0.6 + c * 0.6;
		}
		x *= gain;
		y *= gain;
		int k = (i - s0) * 2;
		mix[k] += x * left;
		mix[k + 1] += y * right;
		hall[i - s0] += (x + y) * 0.5 * send;
		p1 += step * 1.0023;
		p2 += step * 0.9977;
		p3 += step * 1.0004;
	}
}

// 3 air: noise through a moving band. hz to own 1 over the note; own: hz at the end, how narrow, attack, decay (0: holds), high pass
void air(array<float>& mix, array<float>& hall, int s0, int n, int e) {
	float held = SCORE[e + 1];
	float hz0 = SCORE[e + 3];
	float hz1 = SCORE[e + 7];
	float narrow = SCORE[e + 8];
	float attack = SCORE[e + 9];
	float decay = SCORE[e + 10];
	float high = SCORE[e + 11];
	int begin = cast<int>(SCORE[e] * RATE);
	int last = begin + cast<int>((held + 0.06) * RATE);
	// a filter remembers, so the note always starts at its beginning
	int a = begin;
	int z = last < s0 + n ? last : s0 + n;
	if (a >= z || last <= s0) { return; }
	float left = SCORE[e + 4] * (1.0 - SCORE[e + 5]);
	float right = SCORE[e + 4] * (1.0 + SCORE[e + 5]);
	float send = SCORE[e + 4] * SCORE[e + 6];
	float low = 0.0;
	float band = 0.0;
	float f = 0.0;
	float gain = 0.0;
	int seed = cast<int>(SCORE[e] * 977.0) & 65535;
	for (int i = a; i < z; ++i) {
		int since = i - begin;
		if ((since & 31) == 0) {
			float t = since * 1.0 / RATE;
			float p = held > 0.0 ? t / held : 1.0;
			p = p > 1.0 ? 1.0 : p;
			f = 2.0 * math::sin(math::pi * hz0 * math::pow(hz1 / hz0, p) / RATE);
			f = f > 0.9 ? 0.9 : f;
			gain = t < attack ? (t / attack) * (t / attack) : falloff((t - attack) * decay);
			if (t > held) { gain *= 1.0 - (t - held) / 0.06; }
		}
		float x = T_NOISE[(since + seed + (since >> 16) * 7919) & 65535];
		low += f * band;
		float up = x - low - narrow * band;
		band += f * up;
		if (i < s0) { continue; }
		float v = (high > 0.0 ? up * high + band * (1.0 - high) : band) * gain;
		int k = (i - s0) * 2;
		mix[k] += v * left;
		mix[k + 1] += v * right;
		hall[i - s0] += v * send;
	}
}

// 4 a gliding tone: drums, drops, slides. hz to own 1, own: hz at the end, how fast it gets there (0: evenly over the note), decay, body
void glide(array<float>& mix, array<float>& hall, int s0, int n, int e) {
	float held = SCORE[e + 1];
	float hz0 = SCORE[e + 3];
	float hz1 = SCORE[e + 7];
	float fast = SCORE[e + 8];
	float decay = SCORE[e + 9];
	float body = SCORE[e + 10];
	int begin = cast<int>(SCORE[e] * RATE);
	int last = begin + cast<int>((held + 0.02) * RATE);
	int a = begin > s0 ? begin : s0;
	int z = last < s0 + n ? last : s0 + n;
	if (a >= z) { return; }
	float left = SCORE[e + 4] * (1.0 - SCORE[e + 5]);
	float right = SCORE[e + 4] * (1.0 + SCORE[e + 5]);
	float send = SCORE[e + 4] * SCORE[e + 6];
	int mask = TABLE - 1;
	for (int i = a; i < z; ++i) {
		float t = (i - begin) * 1.0 / RATE;
		float turns = fast > 0.0 ? hz1 * t + (hz0 - hz1) * (1.0 - math::exp(0.0 - t * fast)) / fast : hz0 * t + (hz1 - hz0) * t * t * 0.5 / held;
		int p = cast<int>(turns * TABLE) & mask;
		float v = T_SINE[p] + T_SOFT[p] * body;
		v *= math::exp(0.0 - t * decay) * (t < 0.003 ? t * 333.0 : 1.0);
		if (t > held) { v *= 1.0 - (t - held) * 50.0; }
		int k = (i - s0) * 2;
		mix[k] += v * left;
		mix[k + 1] += v * right;
		hall[i - s0] += v * send;
	}
}

// -------------------------------------------------------------------- the hall ---

array<int> HALL = [2143, 2399, 2801, 3079, 3371, 3607, 3923, 4201];

// one piece of the song as 16-bit stereo
string song_piece(int piece) {
	int from = piece * PIECE;
	int s0 = from > EARLY ? from - EARLY : 0;
	int skip = from - s0;
	int n = skip + PIECE;
	int total = math::itrunc(SONG * RATE + 0.5);
	if (s0 + n > total) { n = total - s0; }
	array<float> mix;
	array<float> hall;
	mix.resize(n * 2);
	hall.resize(n);
	int notes = SCORE.size() / NOTE;
	for (int i = 0; i < notes; ++i) {
		int e = i * NOTE;
		int kind = cast<int>(SCORE[e + 2]);
		if (SCORE[e] * RATE >= s0 + n) { continue; }
		if (kind == 0) { struck(mix, hall, s0, n, e); }
		else if (kind == 1) { bell(mix, hall, s0, n, e); }
		else if (kind == 2) { sustained(mix, hall, s0, n, e); }
		else if (kind == 3) { air(mix, hall, s0, n, e); }
		else { glide(mix, hall, s0, n, e); }
	}
	// eight echoes that feed each other, each a little darker every time round
	array<float> line;
	line.resize(8 * 8192);
	array<float> gain;
	array<float> dark;
	for (int k = 0; k < 8; ++k) {
		gain.push(math::pow(10.0, -3.0 * HALL[k] / (2.9 * RATE)));
		dark.push(0.0);
	}
	array<uint8> bytes;
	bytes.resize((n - skip) * 4);
	float ll = 0.0;
	float lr = 0.0;
	int next_deep = 0;
	int from_deep = -1;
	int to_deep = -1;
	int rise = 0;
	array<float> tap = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
	for (int i = 0; i < n; ++i) {
		float sum = 0.0;
		int at = i & 8191;
		for (int k = 0; k < 8; ++k) {
			float v = line[k * 8192 + ((at - HALL[k]) & 8191)];
			v = dark[k] + (v - dark[k]) * 0.62;
			dark[k] = v;
			v *= gain[k];
			tap[k] = v;
			sum += v;
		}
		float in = i >= 900 ? hall[i - 900] : 0.0;
		sum *= 0.25;
		for (int k = 0; k < 8; ++k) { line[k * 8192 + at] = tap[k] - sum + ((k & 1) == 0 ? in : 0.0 - in); }
		float x = mix[i * 2] + (tap[0] - tap[2] + tap[4] - tap[6]) * 0.42;
		float y = mix[i * 2 + 1] + (tap[1] - tap[3] + tap[5] - tap[7]) * 0.42;
		int s = s0 + i;
		while (s >= to_deep + rise && next_deep < DEEP.size()) {
			from_deep = cast<int>(DEEP[next_deep] * RATE);
			to_deep = cast<int>(DEEP[next_deep + 1] * RATE);
			rise = cast<int>(DEEP[next_deep + 2] * RATE);
			next_deep += 3;
		}
		if (s >= from_deep && s < to_deep + rise) {
			float open = s < to_deep ? 0.030 : 0.030 + 0.97 * (s - to_deep) / rise;
			ll += (x - ll) * open;
			lr += (y - lr) * open;
			x = ll * (s < to_deep ? 1.35 : 1.0);
			y = lr * (s < to_deep ? 1.35 : 1.0);
		} else {
			ll = x;
			lr = y;
		}
		if (i < skip) { continue; }
		// the last tenths of a second go down to nothing
		if (total - s < RATE / 2) {
			x *= (total - s) * 2.0 / RATE;
			y *= (total - s) * 2.0 / RATE;
		}
		// a soft ceiling
		x = x < -3.0 ? -3.0 : (x > 3.0 ? 3.0 : x);
		y = y < -3.0 ? -3.0 : (y > 3.0 ? 3.0 : y);
		x = x * (27.0 + x * x) / (27.0 + 9.0 * x * x);
		y = y * (27.0 + y * y) / (27.0 + 9.0 * y * y);
		int a = cast<int>(x * 32000.0);
		int b = cast<int>(y * 32000.0);
		int o = (i - skip) * 4;
		bytes[o] = a & 255;
		bytes[o + 1] = (a >> 8) & 255;
		bytes[o + 2] = b & 255;
		bytes[o + 3] = (b >> 8) & 255;
	}
	return string::from_bytes(bytes);
}

string wav_head(int bytes) {
	binary::writer w;
	w.bytes("RIFF");
	w.int32(36 + bytes);
	w.bytes("WAVEfmt ");
	w.int32(16);
	w.int16(1);
	w.int16(2);
	w.int32(RATE);
	w.int32(RATE * 4);
	w.int16(4);
	w.int16(16);
	w.bytes("data");
	w.int32(bytes);
	return w.to_string();
}

// a WAV file without samples: the web page plays the address it names, from t on, while it downloads
string wav_stream(string address, float t) {
	if (address.size() % 2 == 1) { address += " "; }
	binary::writer w;
	w.bytes("RIFF");
	w.int32(16 + address.size());
	w.bytes("WAVEstrm");
	w.int32(4 + address.size());
	w.int32(math::itrunc(t * 1000.0));
	w.bytes(address);
	return w.to_string();
}

// the whole song's samples, from what the score holds
string song_bytes() {
	array<int> pieces;
	int total = math::itrunc(SONG * RATE + 0.5);
	for (int p = 0; p * PIECE < total; ++p) { pieces.push(p); }
	return parallel_transform(pieces, song_piece).join("");
}
