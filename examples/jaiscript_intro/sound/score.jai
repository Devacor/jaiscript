// The music, written for the pictures: D major by way of B minor, 100 beats a minute until the last edit and 120 after it.
// Five notes call all the way through, A D E F# and a fifth one. Each edit gives them another layer to stand on; the
// name has them whole, a tone higher than anything before it.

map<string, int> STEP = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11};

float hz(string name) {
	int s = STEP[name.substr(0, 1)];
	int at = 1;
	if (name[1] == '#') { ++s; ++at; }
	else if (name[1] == 'b') { --s; ++at; }
	int octave = name.substr(at).to_int();
	return 440.0 * math::pow(2.0, (s - 9 + SHIFT + (octave - 4) * 12) / 12.0);
}

float LOUD = 1.0;              // of the scene being written ...
float FROM = 0.0;              // ... the second its beats count from ...
int SHIFT = 0;                 // ... and the semitones it stands above where it is written

void add(float beat, float beats, int kind, float hz, float volume, float pan, float hall, array<float> own) {
	SCORE.append([FROM + beat * BEAT, beats * BEAT, kind, hz, volume * LOUD, pan, hall]);
	own.resize(NOTE - 7);
	SCORE.append(own);
}

// the players: when (in beats from the start of the film), how long, what, how loud
void piano(float b, float len, string n, float v, float pan = 0.0) { float f = hz(n); add(b, len, 0, f, v * 1.5, pan, 0.45, [0.55 * math::min(1.0, 500.0 / f), 5.0 + f * 0.006, 0.7 + f * 0.0016, 0.05]); add(b, len, 0, f * 2.001, v * 0.24, 0.0 - pan, 0.3, [0.2, 9.0, 2.5, 0.0]); }
void harp(float b, string n, float v, float pan = 0.0) { float f = hz(n); add(b, 1.6, 0, f, v * 1.9, pan, 0.6, [0.5 * math::min(1.0, 600.0 / f), 9.0, 3.0, 0.02]); }
void pluck(float b, float len, string n, float v, float pan = 0.0) { float f = hz(n); add(b, len, 0, f, v * 1.35, pan, 0.35, [0.9, 11.0, 7.0, 0.0]); }
void bass(float b, float len, string n, float v) { add(b, len, 0, hz(n), v * 1.35, 0.0, 0.05, [0.5, 6.0, 1.1, 0.02]); }
void celesta(float b, string n, float v, float pan = 0.0) { add(b, 0.4, 1, hz(n), v, pan, 0.8, [4.0, 0.28, 10.1, 0.10, 2.6]); }
void chime(float b, string n, float v, float pan = 0.0) { add(b, 1.0, 1, hz(n), v, pan, 0.9, [2.76, 0.45, 5.40, 0.25, 1.1]); }
void marimba(float b, string n, float v, float pan = 0.0) { add(b, 0.1, 1, hz(n), v, pan, 0.35, [3.98, 0.35, 9.6, 0.12, 7.5]); }
void strings(float b, float len, string n, float v, float pan = 0.0, float attack = 0.5, float swell = 0.0) { add(b, len, 2, hz(n), v, pan, 0.55, [0.62, attack, 0.9, 1.0, swell]); }
void choir(float b, float len, string n, float v, float pan = 0.0, float attack = 0.7, float swell = 0.0) { add(b, len, 2, hz(n), v, pan, 0.8, [2.0, attack, 1.2, 1.3, swell]); }
void horn(float b, float len, string n, float v, float pan = 0.0) { add(b, len, 2, hz(n), v, pan, 0.6, [0.40, 0.07, 0.35, 0.6, 0.0]); }
void flute(float b, float len, string n, float v, float pan = 0.0) { add(b, len, 2, hz(n), v, pan, 0.7, [0.05, 0.09, 0.30, 1.2, 0.0]); add(b, len, 3, hz(n) * 2.0, v * 0.10, pan, 0.5, [hz(n) * 2.0, 0.3, 0.05, 1.5, 0.0]); }
void timpani(float b, string n, float v) { add(b, 0.9, 1, hz(n), v, 0.0, 0.5, [1.5, 0.45, 2.3, 0.3, 3.2]); add(b, 0.1, 3, 300.0, v * 0.5, 0.0, 0.3, [120.0, 1.2, 0.002, 30.0, 0.0]); }
void kick(float b, float v) { add(b, 0.5, 4, 150.0, v * 1.3, 0.0, 0.03, [46.0, 30.0, 7.0, 0.15]); }
void snare(float b, float v) { add(b, 0.3, 3, 1900.0, v, 0.08, 0.35, [1500.0, 1.1, 0.001, 17.0, 0.45]); add(b, 0.2, 4, 330.0, v * 1.05, 0.0, 0.2, [175.0, 40.0, 19.0, 0.2]); }
void hat(float b, float v, float pan = 0.2) { add(b, 0.12, 3, 7000.0, v, pan, 0.12, [7500.0, 0.9, 0.001, 48.0, 1.0]); }
void cymbal(float b, float v) { add(b, 5.0, 3, 5200.0, v, 0.1, 0.5, [4200.0, 1.3, 0.003, 1.5, 0.8]); }
void boom(float b, float v) { add(b, 4.0, 4, 78.0, v * 0.76, 0.0, 0.25, [33.0, 5.0, 1.5, 0.12]); }
void tick(float b, bool on, float v) { add(b, 0.06, 1, on ? 1760.0 : 1320.0, v, 0.0, 0.25, [2.7, 0.5, 5.1, 0.3, 60.0]); }
void key(float b, float v, int which) { add(b, 0.05, 3, 1500.0 + 900.0 * hash1(which + 3), v, 0.25 * hash1(which + 60) - 0.12, 0.15, [700.0, 0.8, 0.001, 90.0, 0.35]); add(b, 0.06, 4, 190.0 + 40.0 * hash1(which), v * 0.88, 0.0, 0.1, [90.0, 40.0, 45.0, 0.0]); }
void wind(float b, float len, float from, float to, float v, float narrow = 0.5) { add(b, len, 3, from, v, 0.0, 0.4, [to, narrow, len * BEAT * 0.98, 6.0, 0.0]); }
void slide(float b, float len, float from, float to, float v) { add(b, len, 4, from, v, 0.0, 0.5, [to, 0.0, 0.2, 0.4]); }
// one that ends at the pitch it was sent to, and dies away on its way
void fall(float b, float len, float from, float to, float v, float fast, float decay, float hall = 0.4) { add(b, len, 4, from, v, 0.0, hall, [to, fast, decay, 0.12, 0.0]); }
void drop(float b, string n, float v, float pan = 0.0) { add(b, 0.4, 4, hz(n) * 0.72, v * 1.6, pan, 0.8, [hz(n) * 1.25, 14.0, 9.0, 0.1]); celesta(b, n, v * 0.8, pan); }

// several at once, spread from left to right
void pad(function who, float b, float len, string names, float v, float attack = 0.5, float swell = 0.0) {
	auto n = names.split(" ");
	for (int i = 0; i < n.size(); ++i) { who(b, len, n[i], v, n.size() > 1 ? 0.7 * (i * 1.0 / (n.size() - 1) - 0.5) * 2.0 * 0.6 : 0.0, attack, swell); }
}
// one after another, `step` beats apart; - waits
void line(function who, float b, float step, string names, float v) {
	auto n = names.split(" ");
	for (int i = 0; i < n.size(); ++i) { if (n[i] != "-") { who(b + i * step, n[i], v * (0.88 + 0.24 * hash1(i + 5)), 0.5 * math::sin(i * 1.9)); } }
}
// the first `n` of them
string first(string names, float n) { return array::slice(names.split(" "), 0, cast<int>(n)).join(" "); }
// a tune: name:beats, one after another
void tune(function who, float b, string text, float v) {
	for (const string& part : text.split(" ")) {
		auto p = part.split(":");
		float len = p[1].to_float();
		if (p[0] != "-") { who(b, len * 0.96, p[0], v, 0.0); }
		b += len;
	}
}

// the chords, low to high
map<string, string> CHORD = {
	"D": "D3 A3 D4 F#4", "Dhi": "A3 D4 F#4 A4", "A/C#": "C#3 A3 C#4 E4", "Bm": "B2 F#3 B3 D4", "G": "G2 D3 B3 D4", "A": "A2 E3 A3 C#4",
	"Em": "E3 B3 D4 G4", "D/F#": "F#2 D3 A3 D4", "F#m": "F#2 C#3 A3 C#4", "Bb": "Bb2 F3 Bb3 D4", "C": "C3 G3 C4 E4", "Asus": "A2 E3 A3 D4", "F#": "F#2 C#3 F#3 A#3"
};
map<string, string> ROOT = {"D": "D2", "Dhi": "D2", "A/C#": "C#2", "Bm": "B1", "G": "G1", "A": "A1", "Em": "E2", "D/F#": "F#1", "F#m": "F#1", "Bb": "Bb1", "C": "C2", "Asus": "A1", "F#": "F#1"};
map<string, string> ARP = {
	"D": "D4 A4 D5 F#5 A5 F#5 D5 A4", "A/C#": "C#4 A4 C#5 E5 A5 E5 C#5 A4", "Bm": "B3 F#4 B4 D5 F#5 D5 B4 F#4", "G": "G3 D4 B4 D5 G5 D5 B4 D4",
	"A": "A3 E4 A4 C#5 E5 C#5 A4 E4", "Em": "E4 B4 D5 G5 B5 G5 D5 B4", "D/F#": "F#3 D4 A4 D5 F#5 D5 A4 D4", "F#m": "F#3 C#4 A4 C#5 F#5 C#5 A4 C#4",
	"Bb": "Bb3 F4 Bb4 D5 F5 D5 Bb4 F4", "C": "C4 G4 C5 E5 G5 E5 C5 G4", "Asus": "A3 E4 A4 D5 E5 D5 A4 E4", "F#": "F#3 C#4 F#4 A#4 C#5 A#4 F#4 C#4"
};

// ---------------------------------------------------------------- the song ---

void compose() {
	SCORE = [];
	SONG = film_seconds();
	FROM = 0.0;
	SHIFT = 0;
	BEAT = SLOW;
	prompt_and_line();
	well_and_splash();
	figures_and_city();
	storm_and_clouds();
	rock_and_tree();
	FROM = 60 * 4 * SLOW;
	BEAT = QUICK;
	fold_and_cave();
	strip_and_hole();
	the_name();
	the_exit();
}

// the keys of an edit, a note of the call for each value typed, and the blow when it is saved
void typed(float b, int which, float loud) {
	array<string> call = ["A5", "D6", "E6", "F#6"];
	int n = 0;
	for (int i = 0; i < EDIT_AT[which].size(); ++i) {
		const string name = EDIT_KEYS[which][i];
		float at = b + EDIT_AT[which][i];
		if (name == "save") {
			boom(at, 0.85);
			kick(at, 0.7);
			cymbal(at, 0.20);
			add(at, 1.4, 3, 6000.0, 0.22, 0.0, 0.5, [300.0, 0.9, 0.003, 3.0, 0.2]);
			slide(at, 1.6, 1400.0, 90.0, 0.07);
			continue;
		}
		key(at, name.size() > 3 ? 0.30 * loud : 0.62 * loud, i);
		if (name.size() < 3) {
			chime(at, call[n % 4], 0.050 * loud, 0.3);
			piano(at, 1.5, call[n % 4].substr(0, call[n % 4].size() - 1) + "4", 0.16 * loud, 0.1);
			++n;
		}
	}
}

// 1 and 2: a clock, keys, and then the cursor runs along what they wrote
void prompt_and_line() {
	LOUD = 0.48;
	for (int i = 0; i < 20; ++i) { tick(i, i % 2 == 0, i < 3 ? 0.17 : 0.11); }
	array<string> hidden = ["D4", "A4", "D5", "E5", "F#5", "A5", "F#5", "E5"];
	int typed_keys = 0;
	int enters = 0;
	for (int i = 0; i < KEY_AT.size(); ++i) {
		float at = KEY_AT[i];
		if (KEY_NAME[i] == "enter") {
			key(at, 0.75, i);
			boom(at, 0.38 + 0.16 * enters);
			array<string> low = ["B2", "G2", "A2"];
			piano(at, 5.0, low[enters], 0.26);
			pad(strings, at, enters == 2 ? 2.0 : 5.0, enters == 0 ? "B2 F#3 D4" : (enters == 1 ? "G2 D3 B3 D4" : "A2 E3 A3 C#4"), 0.030 + 0.008 * enters, 0.2);
			line(harp, at, 0.125, enters == 0 ? "B3 D4 F#4 B4 D5 F#5" : (enters == 1 ? "G3 B3 D4 G4 B4 D5 G5" : "A3 C#4 E4 A4 C#5 E5 A5"), 0.09);
			++enters;
			continue;
		}
		key(at, 0.46, i);
		if (i % 2 == 0) { celesta(at, hidden[typed_keys % 8], 0.030, 0.2); ++typed_keys; }
	}
	pad(choir, 4.0, 9.0, "D3 F#3 A3", 0.020, 3.0, 0.5);
	for (int i = 0; i < 8; ++i) { bass(4.0 + i, 0.8, i % 4 < 2 ? "B1" : "G1", 0.12 + 0.01 * i); }
	for (int i = 0; i < 10; ++i) { bass(13.0 + i * 0.5, 0.4, i < 6 ? "G1" : "E2", 0.16 + 0.012 * i); }
	wind(18.0, 2.0, 300.0, 5000.0, 0.22);
	add(18.6, 1.4, 3, 5000.0, 0.06, 0.0, 0.3, [6500.0, 1.2, 0.8, 3.0, 0.9]);

	// along the letters, light through each of them
	LOUD = 0.68;
	float b = 20.0;
	cymbal(b, 0.13);
	boom(b, 0.5);
	groove(b, ["Bm", "G", "A"], 0.55, false);
	line(chime_soft, b, 0.5, "F#5 B5 D6 F#6 D6 B5 F#5 D5 G5 B5 D6 G6 D6 B5 G5 D5 A5 C#6 E6 A6 - - - -", 0.055);
	tune(horn, b, "F#4:2 B4:2 D5:3 B4:1 E5:2 C#5:1.8", 0.055);
	pad(choir, b, 4.0, CHORD["Bm"], 0.030, 0.3);
	pad(choir, b + 4.0, 4.0, CHORD["G"], 0.034, 0.3);
	pad(choir, b + 8.0, 3.6, CHORD["A"], 0.040, 0.3, 0.8);
	for (int i = 0; i < 12; ++i) { snare(b + 9.0 + i * 0.25, 0.03 + 0.012 * i); }
	slide(b + 10.0, 2.0, 300.0, 1500.0, 0.05);
}

// 3 and 4: the bells go down while everything else goes up; then the water, and time stands
void well_and_splash() {
	LOUD = 0.72;
	float b = 32.0;
	array<string> chords = ["Bm", "G", "Em", "F#"];
	boom(b, 0.7);
	cymbal(b, 0.12);
	for (int bar = 0; bar < 4; ++bar) {
		float at = b + bar * 4.0;
		string c = chords[bar];
		float grow = bar / 3.0;
		bool end = bar == 3;
		pad(strings, at, end ? 3.6 : 4.0, CHORD[c], 0.036 + 0.030 * grow, 0.2, 0.3);
		line(pluck_short, at, 0.25, end ? ARP[c] : ARP[c] + " " + ARP[c], 0.075 + 0.060 * grow);
		for (int i = 0; i < (end ? 4 : 8); ++i) { bass(at + i * 0.5, 0.4, ROOT[c], 0.24 + 0.10 * grow); }
		for (int i = 0; i < (end ? 2 : 4); ++i) { kick(at + i, 0.46 + 0.16 * grow); hat(at + i + 0.5, 0.06 + 0.04 * grow); }
		if (bar >= 1) { for (int i = 0; i < (end ? 8 : 16); ++i) { hat(at + i * 0.25, 0.030, -0.3); } }
		if (bar >= 1 && !end) { snare(at + 1.0, 0.14); snare(at + 3.0, 0.16); }
		if (!end) { line(celesta, at, 0.25, bar == 0 ? "F#6 D6 B5 F#5 D5 B4 F#4 D4 F#6 D6 B5 F#5 D5 B4 F#4 D4" : (bar == 1 ? "G6 D6 B5 G5 D5 B4 G4 D4 G6 D6 B5 G5 D5 B4 G4 D4" : "G6 E6 B5 G5 E5 B4 G4 E4 G6 E6 B5 G5 E5 B4 G4 E4"), 0.085); }
	}
	wind(b, 15.6, 300.0, 3200.0, 0.26, 0.6);
	tune(horn, b, "B4:2 D5:2 D5:2 E5:2 E5:2 G5:2 F#5:3", 0.050);
	slide(b + 14.0, 1.7, 1700.0, 150.0, 0.09);

	LOUD = 0.72;
	b = 48.0;
	DEEP = [(b + 0.25) * BEAT, (b + 1.9) * BEAT, 1.0];
	add(b, 2.4, 3, 6200.0, 0.62, 0.0, 0.6, [260.0, 0.9, 0.003, 1.5, 0.15]);
	boom(b, 1.0);
	kick(b, 0.8);
	pad(choir, b + 0.2, 7.6, "G2 D3 A3 B3 F#4", 0.070, 0.6);
	pad(strings, b + 2.0, 5.8, "D5 F#5 A5 B5", 0.016, 1.2, 0.5);
	// a note for a drop, each hanging where it is
	array<string> glass = ["D5", "F#5", "A5", "B5", "D6", "E6", "F#6", "A6", "B6", "D7"];
	for (int i = 0; i < 46; ++i) {
		float at = 0.6 + 8.6 * math::pow(hash1(i + 700), 1.3);
		drop(b + at, glass[cast<int>(hash1(i + 720) * 10.0)], 0.030 + 0.050 * hash1(i + 760), 1.3 * (hash1(i + 740) - 0.5));
	}
	tune(flute, b + 2.0, "A4:1 D5:1 E5:1 F#5:2 A5:1", 0.085);
	bass(b + 4.0, 3.6, "F#1", 0.24);
	pad(strings, b + 8.0, 4.0, CHORD["A"], 0.040, 0.8, 0.5);
	pad(choir, b + 8.0, 3.6, CHORD["A"], 0.040, 0.6, 0.5);
	bass(b + 8.0, 3.6, "A1", 0.26);
	line(harp, b + 8.0, 0.25, "A3 C#4 E4 A4 C#5 E5 A5 C#6 E5 A5 C#6 E6 A6 E6 C#6 A5", 0.08);
	for (int i = 0; i < 4; ++i) { boom(b + 4.0 + i * 2.0, 0.28); }
}

// 5 to 7: the first edit, the figures, and the city
void figures_and_city() {
	LOUD = 0.72;
	float b = 60.0;
	for (int i = 0; i < 8; ++i) { tick(b + i, i % 2 == 0, 0.12); boom(b + i, i % 2 == 0 ? 0.24 + 0.03 * i : 0.0); }
	for (int i = 0; i < 16; ++i) { bass(b + i * 0.5, 0.4, "B1", 0.13 + 0.010 * i); }
	pad(strings, b, 8.0, "B2 F#3 B3", 0.022, 1.0, 1.5);
	pad(strings, b + 4.0, 4.0, "D4 F#4", 0.020, 1.5, 2.0);
	line(harp, b + 4.0, 0.25, "B3 F#4 B4 D5 F#5 D5 B4 F#4 B3 F#4 B4 D5 F#5 B5 D6 F#6", 0.06);
	wind(b + 4.0, 3.95, 250.0, 6000.0, 0.26, 0.7);
	typed(b, 0, 1.0);
	groove(b + 8.0, ["Bm", "G"], 0.80, true);
	line(chime_soft, b + 8.0, 0.5, "F#5 B5 D6 F#6 B6 F#6 D6 B5 G5 B5 D6 G6 B6 G6 D6 B5", 0.050);
	tune(horn, b + 8.0, "F#5:3 E5:0.5 D5:0.5 B4:3 A4:0.5 B4:0.5", 0.060);

	// each figure takes the call further up
	b = 76.0;
	LOUD = 0.88;
	cymbal(b, 0.14);
	groove(b, ["D", "A", "Bm", "G", "D", "A/C#", "Em", "A", "F#"], 0.90, true);
	tune(theme, b, "A4:1 D5:1 E5:1 F#5:1 E5:2 C#5:2 D5:1 F#5:1 A5:1 F#5:1 D5:1.5 E5:0.5 B4:2", 0.056);
	tune(theme, b + 16.0, "A4:1 D5:1 E5:1 F#5:1 A5:2.5 G5:0.5 E5:1 G5:1.5 F#5:0.5 E5:1 G5:1 A5:1 C#6:1 A5:2 C#6:2 A#5:1.7", 0.062);
	for (int bar = 0; bar < 9; ++bar) { if (bar % 2 == 0) { chime(b + bar * 4.0, bar % 4 == 0 ? "D6" : "F#6", 0.10); cymbal(b + bar * 4.0, 0.06); } }
	for (int i = 0; i < 16; ++i) { snare(b + 32.0 + i * 0.25, 0.04 + 0.012 * i); }
	wind(b + 30.0, 5.9, 300.0, 7000.0, 0.30, 0.7);
	slide(b + 34.0, 1.9, 1800.0, 120.0, 0.07);

	// the city runs, until its lights fail; from the dark it comes back with everything
	b = 112.0;
	LOUD = 0.76;
	array<string> run = ["Bm", "Bm", "G", "A", "Bm", "G", "A"];
	map<string, string> feet = {"Bm": "B2 B2 D3 B2 F#3 B2 E3 D3", "G": "G2 G2 B2 G2 D3 G2 C#3 B2", "A": "A2 A2 C#3 A2 E3 A2 D3 C#3"};
	boom(b, 0.8);
	cymbal(b, 0.18);
	for (int bar = 0; bar < 7; ++bar) {
		float at = b + bar * 4.0;
		string c = run[bar];
		float grow = bar / 6.0;
		float until = bar == 3 ? 2.5 : 4.0;
		line(stab, at, 0.5, first(feet[c], until * 2.0), 0.19 + 0.05 * grow);
		pad(choir, at, until, CHORD[c], 0.026 + 0.034 * grow, 0.4, 0.2);
		pad(strings, at, until, CHORD[c], 0.022 + 0.022 * grow, 0.1);
		timpani(at, ROOT[c].substr(0, ROOT[c].size() - 1) + "2", 0.32);
		if (bar != 3) { timpani(at + 2.5, ROOT[c].substr(0, ROOT[c].size() - 1) + "2", 0.20); }
		line(pluck_short, at, 0.25, first(ARP[c] + " " + ARP[c], until * 4.0), 0.055 + 0.045 * grow);
		for (float i = 0.0; i < until; i += 0.25) { hat(at + i, cast<int>(i * 4.0) % 4 == 2 ? 0.070 : 0.030, 0.3); }
		for (float i = 0.0; i < until; i += 0.5) { bass(at + i, 0.4, ROOT[c], fract(i) < 0.1 ? 0.30 : 0.20); }
		for (float i = 0.0; i < until; i += 1.0) { kick(at + i, 0.52 + 0.10 * grow); }
		if (bar != 3) { kick(at + 2.5, 0.34); snare(at + 3.0, 0.20 + 0.05 * grow); }
		snare(at + 1.0, 0.18 + 0.05 * grow);
	}
	tune(horn, b + 8.0, "B4:1.5 D5:0.5 G5:2 E5:1.5 C#5:0.5 A4:0.4", 0.070);
	// a gate opens in front of us: its leaves, and the air we push through it
	for (float i : [6.0, 8.0, 10.0, 12.0, 13.0, 14.0, 18.0, 20.0, 21.0, 22.0]) {
		float side = cast<int>(i) % 4 < 2 ? -0.5 : 0.5;
		add(b + i, 0.6, 3, 240.0, 0.26, 0.0 - side, 0.5, [80.0, 0.8, 0.002, 6.0, 0.0]);
		add(b + i - 0.5, 1.1, 3, 500.0, 0.16, side * 0.5, 0.4, [2600.0, 0.7, 0.26, 7.0, 0.1]);
	}
	// the iris is blades
	add(b + 5.88, 0.4, 3, 3200.0, 0.15, -0.5, 0.4, [900.0, 0.6, 0.001, 12.0, 0.4]);
	// jaws let go of each other, tooth by tooth, and knock when they are open
	for (float i : [8.0, 12.0, 13.0, 14.0]) {
		for (int k = 0; k < 4; ++k) { key(b + i - 0.50 + k * 0.10, 0.30 + 0.12 * k, k); }
		add(b + i - 0.05, 0.5, 1, 146.83, 0.10, 0.0, 0.4, [1.48, 0.7, 2.9, 0.5, 6.0]);
		timpani(b + i, "D2", 0.26);
	}
	// the lock: one ring after another falls into its place, and the bolt goes back
	for (int k = 0; k < 4; ++k) { key(b + 6.35 + k, 0.55, k); add(b + 6.38 + k, 0.3, 1, 587.33 * (1.0 + 0.122 * k), 0.050, k % 2 == 0 ? -0.4 : 0.4, 0.5, [2.4, 0.5, 5.3, 0.3, 9.0]); }
	key(b + 9.5, 1.0, 7);
	timpani(b + 9.52, "A1", 0.36);
	// the clock is heard in the dark, before there is light to see it by
	for (float i = 14.75; i < 18.1; i += 0.5) { tick(b + i, fract(i) > 0.5, 0.10 + 0.03 * (i - 14.75)); }
	chime(b + 18.0, "D6", 0.10);
	// hoops ring
	for (int k = 0; k < 3; ++k) { chime(b + 20.0 + k, ["E6", "A6", "C#7"][k], 0.085, k * 0.5 - 0.5); }
	// under a bridge, and the next
	for (float i : [7.35, 8.8, 9.35, 10.75, 11.25, 11.6, 12.5, 13.5, 18.8, 19.35, 20.5, 21.5]) { add(b + i - 0.12, 0.3, 3, 900.0, 0.11, hash1(cast<int>(i * 20.0)) - 0.5, 0.3, [300.0, 0.8, 0.05, 14.0, 0.1]); }
	// the needles are glass, the terraces are not
	line(celesta, b + 6.0, 0.25, "F#6 B6 D7 B6 F#6 D6 B5 D6 G6 B6 D7 B6 G6 D6 B5 D6", 0.040);
	line(stab, b + 10.5, 0.5, "D4 - G4 A4 - C#4 E4", 0.060);
	// the rings turn on the beat, and fall into their places a little after it
	for (int i = 8; i < 14; ++i) {
		tick(b + i, i % 4 == 0, 0.10);
		add(b + i + 0.40, 0.4, 3, 1500.0, 0.15, i % 2 == 0 ? -0.5 : 0.5, 0.4, [700.0, 0.9, 0.001, 12.0, 0.4]);
	}
	// the current goes
	key(b + 14.5, 0.9, 4);
	fall(b + 14.5, 1.4, 420.0, 34.0, 0.22, 5.0, 2.5);
	fall(b + 14.5, 1.2, 1250.0, 60.0, 0.06, 5.0, 2.0);
	add(b + 14.5, 0.8, 3, 4000.0, 0.16, 0.2, 0.6, [160.0, 0.8, 0.002, 6.0, 0.2]);
	for (int i = 0; i < 6; ++i) { timpani(b + 15.25 + i * 0.125, "B1", 0.06 + 0.05 * i); }
	wind(b + 15.0, 0.98, 200.0, 5000.0, 0.26, 0.6);
	// and comes back, window by window
	cymbal(b + 16.0, 0.28);
	boom(b + 16.0, 0.8);
	pad(choir, b + 16.0, 4.0, "B3 D4 F#4 B4", 0.026, 0.03);
	line(harp, b + 16.0, 0.125, "D4 F#4 A4 D5 F#5 A5 D6 F#6 A6 D7 A6 F#6 D6 A5 F#5 D5", 0.11);
	for (int i = 0; i < 24; ++i) { celesta(b + 16.0 + i * 0.125, ["B5", "D6", "F#6", "A6", "B6", "D7"][(i * 5) % 6], 0.050 * (1.0 - i / 30.0), -0.8 + i / 15.0); }
	// the call, from tower to tower
	tune(theme, b + 16.0, "F#5:2 D5:1 E5:1 D5:1 G5:1 A5:1 B5:1 A5:3.6", 0.056);
	line(chime_soft, b + 20.0, 1.0, "A5 D6 E6 F#6 A6 - - -", 0.12);
	// the street goes round and down: the same stair from ear to ear, faster and faster
	float turn = 22.0;
	for (int i = 0; turn < 27.8; ++i) {
		harp(b + turn, ["A6", "E6", "C#6", "A5", "E5", "C#5"][i % 6], 0.040 + 0.010 * (turn - 22.0), 0.85 * math::sin(i * 1.0472));
		turn += 0.25 - 0.022 * (turn - 22.0);
	}
	add(b + 22.0, 5.9, 3, 160.0, 0.20, 0.0, 0.4, [700.0, 0.7, 2.6, 6.0, 0.0]);
	for (int i = 0; i < 20; ++i) { timpani(b + 24.0 + i / 6.0, "A2", 0.04 + 0.013 * i); }
	wind(b + 22.0, 5.9, 300.0, 6500.0, 0.27, 0.7);
}

// 8 and 9: a storm without colour, and all of it at once; then above the clouds
void storm_and_clouds() {
	LOUD = 0.68;
	float b = 140.0;
	boom(b, 0.7);
	pad(strings, b, 8.0, "B1 F#2 C3 F#3", 0.036, 0.8, 0.8);
	pad(choir, b, 8.0, "B2 F#3 G3", 0.030, 1.5, 1.2);
	for (int i = 0; i < 4; ++i) {
		// lightning, and its thunder
		float at = b + 1.5 + i * 2.0;
		add(at, 0.5, 3, 5000.0, 0.20 + 0.04 * i, hash1(i + 9) - 0.5, 0.5, [2500.0, 0.9, 0.001, 11.0, 0.6]);
		add(at + 0.15, 2.6, 3, 240.0, 0.42, 0.5 - hash1(i + 9), 0.6, [60.0, 0.8, 0.02, 1.8, 0.0]);
		boom(at + 0.15, 0.50);
	}
	for (int i = 0; i < 32; ++i) { bass(b + i * 0.25, 0.22, i % 8 == 6 ? "C2" : "B1", 0.13 + 0.006 * i); }
	line(stab, b + 4.0, 0.5, "B2 B2 C3 B2 F#3 B2 G3 F#3", 0.13);
	for (int i = 0; i < 24; ++i) { timpani(b + 5.0 + i / 8.0, "B2", 0.03 + 0.012 * i); }
	wind(b + 2.0, 5.95, 200.0, 6500.0, 0.34, 0.7);
	typed(b, 1, 1.2);
	// colour
	b = 148.0;
	LOUD = 0.80;
	cymbal(b, 0.24);
	band(b, ["D", "G"], 0.90);
	snares(b, 2, 0.16);
	pad(choir, b, 4.0, "D4 F#4 A4 D5", 0.060, 0.05);
	pad(choir, b + 4.0, 4.0, "D4 G4 B4 D5", 0.060, 0.2);
	line(harp, b, 0.125, "D4 F#4 A4 D5 F#5 A5 D6 F#6 A6 D7 A6 F#6 D6 A5 F#5 D5", 0.09);
	line(celesta, b, 0.5, "D6 F#6 A6 D7 A6 F#6 E6 D6 G6 B6 D7 B6 G6 D6 E6 F#6", 0.08);
	tune(theme, b, "A5:3 F#5:0.5 E5:0.5 F#5:2 D5:1 B4:1", 0.066);
	// above the clouds
	b = 156.0;
	LOUD = 0.96;
	band(b, ["Bm", "G", "A", "D/F#", "G", "Em", "Asus"], 0.95);
	snares(b, 6, 0.15);
	cymbal(b + 12.0, 0.12);
	tune(theme, b, "D5:1.5 E5:0.5 F#5:2 G5:1 F#5:1 E5:1 D5:1 E5:3 C#5:1 A4:1 D5:1 E5:1 F#5:1 B5:3 A5:1 G5:2 F#5:1 G5:1 A5:3.6", 0.064);
	wind(b, 9.0, 400.0, 3000.0, 0.16);
	wind(b + 14.0, 10.0, 3000.0, 500.0, 0.14);
	array<string> scale = ["D5", "E5", "F#5", "A5", "B5", "D6", "E6"];
	for (int i = 0; i < 28; ++i) { drop(b + i, scale[(i * 3) % 7], 0.050, 0.4 * math::sin(i * 2.0)); }
	pad(choir, b + 12.0, 4.0, "A3 D4 F#4 A4", 0.050, 0.3);
	pad(choir, b + 16.0, 4.0, "G3 D4 G4 B4", 0.055, 0.3);
	pad(choir, b + 20.0, 4.0, "G3 B3 E4 G4", 0.050, 0.3);
	pad(choir, b + 24.0, 4.0, "A3 D4 E4 A4", 0.045, 0.3);
}

// 10 and 11: the rock trembles and breaks, five bars up, and the flowers; then the last edit
void rock_and_tree() {
	LOUD = 0.92;
	float b = 184.0;
	pad(strings, b, 5.0, "D2 A2 Eb3", 0.045, 0.5, 1.6);
	chime(b, "D6", 0.12);
	piano(b, 4.0, "D3", 0.24);
	for (int i = 0; i < 30; ++i) { timpani(b + 1.25 + i * 0.125, "D2", 0.03 + 0.014 * i); }
	add(b + 1.0, 4.0, 3, 90.0, 0.50, 0.0, 0.4, [140.0, 0.7, 2.2, 6.0, 0.0]);
	wind(b + 1.0, 3.95, 150.0, 4500.0, 0.34, 0.7);
	slide(b + 2.0, 2.9, 60.0, 240.0, 0.10);
	// it breaks
	b = 189.0;
	boom(b, 1.0);
	boom(b + 0.08, 0.8);
	kick(b, 0.9);
	cymbal(b, 0.30);
	add(b, 5.0, 3, 5200.0, 0.55, 0.0, 0.6, [120.0, 0.9, 0.003, 0.9, 0.1]);
	pad(horn_pad, b, 3.0, "D3 A3 D4 F#4", 0.060, 0.03, 0.0);
	pad(choir, b, 3.0, "D3 A3 D4 A4", 0.060, 0.05);
	for (int i = 0; i < 40; ++i) { celesta(b + 0.2 + 5.0 * hash1(i + 900), ["D6", "F#6", "A6", "B6", "D7"][i % 5], 0.045 * (1.0 - i / 60.0), hash1(i + 950) * 1.4 - 0.7); }
	b = 192.0;
	array<string> rise = ["D", "F#m", "G", "Bb", "C"];
	for (int i = 0; i < 5; ++i) {
		float at = b + i * 4.0;
		string c = rise[i];
		float grow = i / 4.0;
		bool last = i == 4;
		line(harp, at, 0.5, ARP[c], 0.12);
		line(pluck_short, at, 0.25, last ? "C4 G4 C5 E5 G5 E5 C5 G4 C5 E5 G5 C6 E6 G6" : ARP[c] + " " + ARP[c], 0.06 + 0.05 * grow);
		pad(strings, at, last ? 3.4 : 4.0, CHORD[c], 0.032 + 0.030 * grow, 0.6, 0.4);
		if (i >= 1) { pad(choir, at, last ? 3.4 : 4.0, CHORD[c], 0.026 + 0.030 * grow, 0.6, 0.6); }
		bass(at, last ? 3.4 : 3.8, ROOT[c], 0.26);
		if (i >= 1) { for (int k = 0; k < (last ? 3 : 4); ++k) { kick(at + k, 0.34 + 0.20 * grow); } }
		if (i >= 2) { for (int k = 0; k < (last ? 14 : 16); ++k) { hat(at + k * 0.25, 0.035 + 0.03 * grow); } }
	}
	tune(horn, b, "A4:2 F#4:2 A4:2 C#5:2 B4:2 D5:2 D5:2 F5:2 E5:1 G5:2.4", 0.055);
	for (int i = 0; i < 21; ++i) { timpani(b + 16.0 + i / 6.0, "C2", 0.05 + 0.014 * i); snare(b + 16.0 + i / 6.0, 0.02 + 0.010 * i); }
	wind(b + 13.0, 6.6, 300.0, 7000.0, 0.34, 0.7);
	// it flowers
	LOUD = 0.98;
	b = 212.0;
	cymbal(b, 0.28);
	boom(b, 0.7);
	band(b, ["D", "A/C#", "Bm"], 1.05);
	snares(b, 3, 0.18);
	pad(choir, b, 4.0, "D4 F#4 A4 D5", 0.060, 0.05);
	pad(choir, b + 4.0, 4.0, "C#4 E4 A4 C#5", 0.060, 0.2);
	pad(choir, b + 8.0, 4.0, "B3 D4 F#4 B4", 0.060, 0.2);
	tune(theme, b, "A4:1 D5:1 E5:1 F#5:1 A5:2.5 F#5:0.5 E5:1 F#5:1.5 E5:0.5 D5:1 B4:1", 0.094);
	line(chime_soft, b, 1.0, "D6 A6 F#6 D6 E6 A6 C#6 E6 D6 F#6 B5 D6", 0.060);

	// the last edit: the tune waits on one chord
	b = 224.0;
	LOUD = 0.88;
	pad(strings, b, 8.0, "G2 D3 A3 B3 D4", 0.044, 0.3, 0.8);
	pad(choir, b + 2.0, 6.0, "D4 G4 A4", 0.034, 1.5, 1.6);
	for (int i = 0; i < 8; ++i) { kick(b + i, 0.46); tick(b + i + 0.5, true, 0.10); }
	for (int i = 0; i < 32; ++i) { bass(b + i * 0.25, 0.22, i < 16 ? "G1" : "A1", 0.16 + 0.006 * i); hat(b + i * 0.25, 0.024 + 0.0016 * i, i % 2 == 0 ? 0.3 : -0.3); }
	line(pluck_short, b, 0.25, "G3 D4 A4 B4 D5 B4 A4 D4 G3 D4 A4 B4 D5 G5 D5 B4 A3 E4 A4 D5 E5 D5 A4 E4 A3 E4 A4 D5 E5 A5 E5 D5", 0.10);
	for (int i = 0; i < 16; ++i) { snare(b + 6.0 + i * 0.125, 0.03 + 0.012 * i); }
	wind(b + 3.0, 4.95, 250.0, 8000.0, 0.34, 0.7);
	typed(b, 2, 1.2);
	// two mirrors, four, six, eight: twice as many notes each time
	b = 232.0;
	LOUD = 0.72;
	array<string> shard = ["D5 A5", "D5 A5 F#5 E5", "D5 A5 F#5 E5 D6 A5 F#5 B5", "D5 A5 F#5 E5 D6 A5 F#6 E6 A6 E6 F#6 D6 E6 A5 F#5 D5"];
	for (int i = 0; i < 4; ++i) {
		float at = b + i * 2.0;
		int n = 2 << i;
		line(marimba, at, 2.0 / n, shard[i], 0.24 - 0.03 * i);
		line(celesta, at + 1.0 / n, 2.0 / n, shard[i], 0.09);
		pad(choir, at, 2.0, i % 2 == 0 ? "B2 F#3 B3 D4" : "G2 D3 B3 D4", 0.040 + 0.008 * i, 0.05);
		pad(strings, at, 2.0, i % 2 == 0 ? "B2 F#3 D4 F#4" : "G2 D3 D4 G4", 0.034 + 0.008 * i, 0.05);
		boom(at, 0.45);
		kick(at, 0.6);
		kick(at + 1.0, 0.55);
		bass(at, 1.9, i % 2 == 0 ? "B1" : "G1", 0.30);
	}
	// the beat runs up to the quicker one
	float at = 4.0;
	float step = 0.5;
	while (at < 7.95) { snare(b + at, 0.05 + 0.035 * (at - 4.0)); at += step; step = math::max(0.10, step * 0.90); }
	wind(b + 3.0, 4.9, 300.0, 9000.0, 0.36, 0.7);
	// the wind in the leaves, from the right to the left, each gust as strong as the tree feels it
	for (int i = 7; i < 24; ++i) {
		float k = gust_size(i + 8) * (i < 14 ? 0.09 : 0.20);
		add(184.0 + i * 2.0 - 0.2, 0.9, 3, 900.0, k, 0.5, 0.3, [2600.0, 0.55, 0.12, 2.2, 0.0]);
		add(184.0 + i * 2.0 + 0.2, 1.3, 3, 2400.0, k * 0.8, -0.5, 0.3, [800.0, 0.55, 0.12, 1.8, 0.0]);
	}
}

// a call that runs out into the rock for a beat and a half, and is back after three
void sonar(float b, float k) {
	fall(b, 2.8, 1500.0, 1465.0, 0.120 * k, 0.8, 1.5, 0.95);
	fall(b, 2.8, 752.0, 734.0, 0.070 * k, 0.8, 1.9, 0.95);
	chime(b, "F#6", 0.070 * k, 0.0);
	add(b, 1.5, 3, 2400.0, 0.12 * k, 0.0, 0.8, [500.0, 0.6, 0.01, 2.4, 0.1]);
	fall(b + 1.5, 1.4, 1465.0, 1450.0, 0.022 * k, 0.8, 1.2, 0.95);
	wind(b + 1.6, 1.4, 500.0, 2600.0, 0.11 * k, 0.4);
	fall(b + 3.0, 2.2, 1465.0, 1425.0, 0.056 * k, 0.8, 1.9, 0.95);
	celesta(b + 3.0, "F#5", 0.060 * k, 0.5);
	celesta(b + 3.375, "F#5", 0.026 * k, -0.5);
}

// 12 and 13: the tune among mirrors, then what a cave leaves of it, until the cave opens
void fold_and_cave() {
	LOUD = 0.86;
	float b = 0.0;
	cymbal(b, 0.26);
	boom(b, 0.9);
	drive(b, ["Bm", "G", "D", "F#"], 0.95);
	// a canon: it answers itself half a beat later an octave up, and a beat and a half later an octave down
	tune(theme, b, "B4:1 D5:1 E5:1 F#5:1 D5:1 B4:1 A4:1 G4:1 A4:1 D5:1 E5:1 F#5:1 C#5:1 F#5:1 A#5:1 C#6:0.9", 0.055);
	tune(music_box, b + 0.5, "B5:1 D6:1 E6:1 F#6:1 D6:1 B5:1 A5:1 G5:1 A5:1 D6:1 E6:1 F#6:1 C#6:1 F#6:1 A#6:1 C#7:0.5", 0.10);
	tune(marimba_tune, b + 1.5, "B3:1 D4:1 E4:1 F#4:1 D4:1 B3:1 A3:1 G3:1 A3:1 D4:1 E4:1 F#4:0.4", 0.22);
	for (int i = 0; i < 24; ++i) { snare(b + 12.0 + i / 6.0, 0.04 + 0.010 * i); }
	wind(b + 10.0, 5.95, 300.0, 9000.0, 0.34, 0.7);

	// Two calls into the dark, and the walls giving them back. Then the drums come in, and the lines dance to them
	b = 16.0;
	LOUD = 0.92;
	boom(b, 1.0);
	add(b, 3.0, 3, 5000.0, 0.40, 0.0, 0.7, [140.0, 0.9, 0.003, 1.6, 0.1]);
	array<string> down = ["Bm", "G", "Em", "F#"];
	array<string> ping = ["F#5", "D5", "B4", "D5", "G5", "D5", "B4", "D5", "G5", "E5", "B4", "E5", "A#5", "F#5", "C#5", "F#5"];
	for (int bar = 0; bar < 4; ++bar) {
		float at = b + bar * 4.0;
		string c = down[bar];
		float near = bar / 3.0;
		pad(choir, at, 4.0, CHORD[c].split(" ")[0] + " " + CHORD[c].split(" ")[1], 0.034 + 0.010 * near, 0.5, 0.3);
		pad(strings, at, 4.0, CHORD[c], 0.018 + 0.030 * near, 0.4, 0.3);
		if (bar < 2) {
			sonar(at + 1.0, 1.25);
			timpani(at, ROOT[c].substr(0, ROOT[c].size() - 1) + "2", 0.26);
			bass(at, 3.6, ROOT[c], 0.22);
			drop(at + 0.55, bar == 0 ? "B6" : "F#6", 0.060, bar == 0 ? 0.6 : -0.6);
			drop(at + 3.4, bar == 0 ? "D7" : "E6", 0.045, bar == 0 ? -0.5 : 0.4);
			if (bar == 1) { for (int i = 0; i < 6; ++i) { snare(at + 3.0 + i / 6.0, 0.03 + 0.014 * i); } }
			continue;
		}
		line(marimba, at, 0.25, ARP[c] + " " + ARP[c], 0.080 + 0.060 * near);
		if (bar == 2) {
			boom(at, 0.7);
			cymbal(at, 0.18);
		}
		for (int i = 0; i < 4; ++i) {
			const string n = ping[bar * 4 + i];
			float side = i % 2 == 0 ? -0.6 : 0.6;
			chime(at + i, n, 0.110, 0.0);
			celesta(at + i + 0.375, n, 0.060, side);
			celesta(at + i + 0.750, n, 0.034, 0.0 - side);
			add(at + i, 0.7, 3, 900.0, 0.17, 0.0, 0.7, [3600.0, 0.35, 0.02, 7.0, 0.1]);
			kick(at + i, 0.52 + 0.12 * near);
			bass(at + i + 0.5, 0.45, ROOT[c], 0.30 + 0.08 * near);
			bass(at + i + 0.75, 0.22, ROOT[c], 0.18);
			hat(at + i + 0.5, 0.040 + 0.030 * near, side);
		}
		timpani(at, ROOT[c].substr(0, ROOT[c].size() - 1) + "2", 0.26);
		drop(at + 1.7 + hash1(bar + 40), ["B6", "D7", "E6", "F#6"][bar], 0.060, hash1(bar + 50) * 1.4 - 0.7);
	}
	tune(horn, b, "F#4:3 E4:1 D4:3 B3:1 E4:3 G4:1", 0.060);
	// a crack in the rock: two notes that hardly leave each other room
	pad(strings, b + 10.0, 4.0, "F#4 G4", 0.024, 1.0, 1.6);
	for (int i = 0; i < 24; ++i) { snare(b + 10.0 + i * 0.25, 0.018 + 0.0055 * i); }
	wind(b + 10.0, 5.95, 900.0, 4000.0, 0.22, 0.25);
	// over the edge, and nothing under it
	fall(b + 15.9, 3.4, 700.0, 48.0, 0.20, 1.9, 1.3);
	fall(b + 16.0, 3.2, 1050.0, 72.0, 0.10, 1.9, 1.3);
	add(b + 16.0, 2.6, 3, 2600.0, 0.40, 0.0, 0.7, [120.0, 0.7, 0.02, 1.8, 0.0]);
	fall(b + 16.0, 3.0, 78.0, 36.0, 0.36, 5.0, 2.2);
	fall(b + 18.6, 1.2, 70.0, 40.0, 0.24, 5.0, 4.5);
	drop(b + 18.9, "A6", 0.10, -0.4);
	drop(b + 19.4, "D7", 0.10, 0.5);
	DEEP.append([FROM + (b + 16.4) * BEAT, FROM + (b + 19.95) * BEAT, 0.04]);
	// how large it is. The tune twice as slow, so twice as large
	b = 36.0;
	LOUD = 0.85;
	cymbal(b, 0.34);
	boom(b, 1.0);
	kick(b, 0.9);
	timpani(b, "D2", 0.6);
	add(b, 5.0, 3, 6000.0, 0.34, 0.0, 0.9, [200.0, 0.9, 0.003, 1.0, 0.1]);
	array<string> hall = ["D", "G", "A"];
	for (int i = 0; i < 3; ++i) {
		float at = b + i * 4.0;
		string c = hall[i];
		pad(choir, at, 4.0, i == 0 ? "D3 A3 D4 F#4 A4 D5" : (i == 1 ? "G2 D3 B3 D4 G4 B4" : "A2 E3 C#4 E4 A4 C#5"), 0.056, 0.04);
		pad(strings, at, 4.0, CHORD[c], 0.044, 0.05);
		pad(horn_pad, at, 3.9, CHORD[c], 0.034, 0.04, 0.0);
		line(harp, at, 0.25, ARP[c] + " " + ARP[c], 0.090);
		bass(at, 3.8, ROOT[c], 0.38);
		if (i > 0) { cymbal(at, 0.14); boom(at, 0.5); }
	}
	line(celesta, b, 0.125, "D7 A6 F#6 D6 A5 F#5 D5 A4 D5 F#5 A5 D6 F#6 A6 D7 A6", 0.060);
	tune(theme, b, "A4:2 D5:2 E5:2 F#5:2 A5:2 C#6:1.7", 0.100);
	// up, to where the day is
	b = 44.0;
	for (int i = 0; i < 4; ++i) { kick(b + i, 0.60); bass(b + i + 0.5, 0.45, "A1", 0.34); hat(b + i + 0.5, 0.09); }
	line(pluck_short, b, 0.25, "A3 E4 A4 C#5 E5 C#5 A4 E4 A4 C#5 E5 A5 C#6 E6 A6 C#7", 0.11);
	for (int i = 0; i < 24; ++i) { snare(b + i / 6.0, 0.03 + 0.011 * i); }
	wind(b - 2.0, 5.95, 300.0, 9000.0, 0.34, 0.7);
}

// 14 to 16: a strip of film with every scene still playing, then all at once and round and round, and then down
void strip_and_hole() {
	LOUD = 0.86;
	float b = 48.0;
	// the shutter
	key(b, 1.0, 7);
	key(b + 0.16, 0.8, 9);
	add(b, 1.6, 3, 7000.0, 0.34, 0.0, 0.6, [400.0, 0.9, 0.002, 4.0, 0.3]);
	boom(b, 0.8);
	kick(b, 0.7);
	cymbal(b, 0.20);
	// the projector finds its speed, and is heard until there is more to hear
	float tooth = 1.0;
	for (int i = 0; tooth < 19.0; ++i) {
		add(b + tooth, 0.05, 3, i % 2 == 0 ? 2600.0 : 1900.0, 0.080 * smooth(1.0, 3.0, tooth) * (1.0 - smooth(14.0, 19.0, tooth)), 0.25, 0.10, [1200.0, 0.7, 0.001, 80.0, 0.3]);
		tooth += 0.1666667 + 0.12 * (1.0 - smooth(1.0, 3.5, tooth));
	}
	array<string> strip = ["D", "A/C#", "Bm", "D/F#"];
	for (int bar = 0; bar < 4; ++bar) {
		float from = b + bar * 4.0;
		string c = strip[bar];
		pad(strings, from, 4.0, CHORD[c], 0.038 + 0.004 * bar, 0.1);
		line(harp, from, 0.5, ARP[c], 0.085);
		bass(from, 1.9, ROOT[c], 0.30);
		bass(from + 2.0, 0.9, ROOT[c], 0.26);
		bass(from + 3.0, 0.9, ROOT[c], 0.26);
		if (bar == 0) { continue; }
		for (int i = 0; i < 4; ++i) { kick(from + i, 0.44 + 0.06 * bar); hat(from + i + 0.5, 0.060 + 0.010 * bar); }
		snare(from + 1.0, 0.09 + 0.03 * bar);
		snare(from + 3.0, 0.10 + 0.03 * bar);
	}
	// each scene brings its own: the tree the call, the figures their riff, the city its feet, the clouds their tune
	tune(theme, b, "A4:1 D5:1 E5:1 F#5:1.4", 0.060);
	line(chime_soft, b + 1.0, 1.0, "D6 F#6 A6", 0.060);
	for (float i : [0.0, 0.75, 1.5, 2.75, 4.0]) { for (const string& n : CHORD["A/C#"].split(" ")) { stab(b + 4.0 + i, n, 0.045, 0.0); } }
	tune(music_box, b + 5.0, "E6:0.5 C#6:0.5 A5:0.5 E6:0.5 C#6:0.5 A5:0.5", 0.10);
	line(stab, b + 8.0, 0.5, "B2 B2 D3 B2 F#3 B2 E3 D3", 0.24);
	line(pluck_short, b + 8.0, 0.25, ARP["Bm"] + " " + ARP["Bm"], 0.08);
	tune(flute, b + 12.0, "D5:1.5 E5:0.5 F#5:2", 0.120);
	for (int i = 0; i < 4; ++i) { drop(b + 12.0 + i, ["D6", "A5", "E6", "F#5"][i], 0.060, i % 2 == 0 ? 0.5 : -0.5); }
	array<string> glass = ["B5", "D6", "G6", "A6", "B6", "D7"];
	for (int i = 0; i < 14; ++i) { drop(b + 16.4 + 3.4 * hash1(i + 300), glass[i % 6], 0.055, 1.4 * hash1(i + 320) - 0.7); }
	// it bends, and there is more and more of it
	wind(b + 14.0, 9.9, 250.0, 7000.0, 0.34, 0.6);
	b = 64.0;
	LOUD = 0.84;
	cymbal(b, 0.20);
	boom(b, 0.6);
	drive(b, ["G", "A", "Bm", "D/F#"], 1.05);
	cymbal(b + 8.0, 0.30);
	boom(b + 8.0, 0.9);
	tune(theme, b, "B5:1.5 A5:0.5 G5:1 D5:1 E5:1.5 F#5:0.5 E5:1 C#5:1 D5:1 E5:1 F#5:1 B5:1 A5:3 F#5:1", 0.070);
	// the well's stairs, the drops of the splash, the clock
	array<string> stairs = ["F#6", "E6", "D6", "B5", "A5", "F#5", "E5", "D5", "B4", "A4", "F#4", "E4"];
	array<string> flat = ["F6", "D6", "C6", "Bb5", "F5", "D5", "C5", "Bb4", "F4", "D4", "C4", "Bb3"];
	array<string> bare = ["G6", "E6", "D6", "C6", "G5", "E5", "D5", "C5", "G4", "E4", "D4", "C4"];
	for (int i = 0; i < 96; ++i) {
		int down = i % 12;
		if (i == 64) { stairs = flat; }
		if (i == 80) { stairs = bare; }
		harp(b + i * 0.25, stairs[down], 0.030 + 0.045 * math::sin((down + 0.5) / 12.0 * math::pi), 0.7 * math::sin(i * 0.26));
		if (i % 4 == 2) { tick(b + i * 0.25, i % 8 == 2, 0.12); }
		if (i % 8 == 5) { drop(b + i * 0.25, stairs[(i * 5) % 7], 0.08, 0.7 * math::cos(i * 0.26)); }
	}
	// it grows heavy
	array<string> heavy = ["Bb", "C"];
	for (int i = 0; i < 2; ++i) {
		float at = b + 16.0 + i * 4.0;
		pad(strings, at, 4.0, CHORD[heavy[i]], 0.060, 0.1);
		pad(horn_pad, at, 4.0, CHORD[heavy[i]], 0.050, 0.1, 0.3);
		pad(choir, at, 4.0, CHORD[heavy[i]], 0.055, 0.2, 0.3);
		for (int k = 0; k < 4; ++k) { kick(at + k, 0.60); bass(at + k, 0.9, ROOT[heavy[i]], 0.34); if (i == 0) { snare(at + k + 0.5, 0.10); } }
		for (int k = 0; k < 8; ++k) { timpani(at + k * 0.5, i == 0 ? "Bb1" : "C2", 0.12 + 0.02 * k); }
		boom(at, 0.8);
	}
	tune(horn, b + 16.0, "D5:2 F5:2 E5:2 G5:1.9", 0.085);
	// the whirl: air that goes round, quicker the nearer it comes
	float turn = 16.0;
	for (int i = 0; turn < 41.0; ++i) {
		float quick = 0.75 - 0.52 * smooth(16.0, 36.0, turn);
		float side = 0.9 * math::sin(i * 1.5708);
		add(b + turn, quick * 2.2, 3, 260.0 + 26.0 * (turn - 16.0), 0.11 + 0.08 * smooth(16.0, 26.0, turn), side, 0.4, [180.0, 0.45, quick * BEAT, 4.0 / quick, 0.0]);
		turn += quick;
	}

	b = 88.0;
	LOUD = 0.78;
	array<string> low = ["B2 F#3 B3 D4", "G2 D3 B3 D4", "E2 B2 G3 B3 E4", "A2 E3 A3 C#4 E4"];
	array<string> brass = ["B1 F#2 B2", "G1 D2 G2", "E2 B2 E3", "A1 E2 A2 E3"];
	array<string> top = ["D5 F#5 B5", "D5 G5 B5", "E5 G5 B5 E6", "E5 A5 C#6 E6"];
	array<string> blow = ["B1", "G1", "E2", "A1"];
	array<string> whirl = ["B5 F#5 D5 B4 A5 F#5 D5 B4 F#5 D5 B4 F#4 E5 D5 B4 F#4", "B5 G5 D5 B4 A5 G5 D5 B4 G5 D5 B4 G4 F#5 D5 B4 G4", "E6 B5 G5 E5 D6 B5 G5 E5 B5 G5 E5 B4 F#5 G5 B5 D6", "E6 C#6 A5 E5 C#6 A5 E5 C#5 E6 C#6 A5 E5"];
	boom(b, 1.0);
	cymbal(b, 0.18);
	for (int i = 0; i < 4; ++i) {
		float at = b + i * 4.0;
		float len = i == 3 ? 3.2 : 4.0;
		pad(choir, at, len + 0.1, low[i], 0.070 + 0.006 * i, 0.4);
		pad(horn_pad, at, len, brass[i], 0.066 + 0.006 * i, 0.10, 0.2);
		pad(strings, at, len, top[i], 0.022 + 0.008 * i, 0.4);
		// a heart: two blows and a wait, and no wait any more when it is white
		array<float> beats = i < 2 ? [0.0, 0.5, 2.0, 2.5] : [0.0, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0];
		for (float k : beats) { boom(at + k, fract(k) < 0.1 && (i > 1 || k != 1.0) ? 0.70 : 0.42); timpani(at + k, blow[i], 0.32); }
		line(harp, at, 0.25, whirl[i], 0.070 + 0.006 * i);
	}
	tune(flute, b, "F#5:3 E5:1 D5:3 B4:1", 0.110);
	tune(theme, b + 8.0, "E5:1 G5:1 B5:1.5 A5:0.5 C#6:3.1", 0.064);
	// it heats, and at white heat it sings
	wind(b + 6.0, 5.4, 220.0, 5200.0, 0.26, 0.6);
	slide(b + 7.0, 4.4, 110.0, 659.0, 0.045);
	cymbal(b + 11.0, 0.24);
	for (int i = 0; i < 16; ++i) { celesta(b + 11.0 + i * 0.25, ["E6", "A6", "C#7", "E7"][(i * 3) % 4], 0.034 + 0.002 * i, 0.8 * math::sin(i * 0.9)); }
	// it takes the sound as well: everything slides down into it
	slide(b + 14.8, 3.6, 1318.0, 38.0, 0.110);
	slide(b + 15.0, 3.4, 880.0, 34.0, 0.090);
	slide(b + 15.2, 3.2, 659.0, 30.0, 0.085);
	slide(b + 15.2, 3.2, 2637.0, 45.0, 0.045);
	wind(b + 14.6, 3.6, 7000.0, 60.0, 0.46, 0.6);
	boom(b + 17.9, 0.5);
	chime(b + 18.3, "D7", 0.035);
}

// 17: all five notes, with everybody, a tone higher than anything before
void the_name() {
	SHIFT = 2;
	LOUD = 0.84;
	float b = 108.0;
	add(b, 6.0, 3, 7000.0, 0.70, 0.0, 0.7, [150.0, 0.9, 0.002, 0.8, 0.2]);
	boom(b, 1.0);
	kick(b, 1.0);
	cymbal(b, 0.36);
	pad(choir, b, 8.0, "D3 A3 D4 F#4 A4 D5", 0.072, 0.02);
	pad(horn_pad, b, 7.8, "D3 A3 D4 F#4", 0.050, 0.02, 0.3);
	pad(strings, b, 8.0, "D2 A2 D4 F#4 A4 D5", 0.050, 0.02, 0.3);
	bass(b, 7.5, "D1", 0.40);
	line(harp, b, 0.125, "D7 A6 F#6 D6 A5 F#5 D5 A4 F#4 D4 A3 D4 F#4 A4 D5 F#5 A5 D6 F#6 A6 D7 A6 F#6 D6 A5 F#5 D5 A4 D5 F#5 A5 D6 F#6 A6 D6 F#6 A6 D7", 0.11);
	tune(theme, b + 3.0, "A4:1 D5:1 E5:1 F#5:1.96", 0.080);
	for (int i = 0; i < 24; ++i) { float at = i / 6.0; snare(b + 4.0 + at, 0.03 + 0.012 * i); timpani(b + 4.0 + at, "A2", 0.05 + 0.014 * i); }
	wind(b + 3.5, 4.45, 300.0, 9000.0, 0.34, 0.7);
	// the name stands
	b = 116.0;
	LOUD = 0.95;
	cymbal(b, 0.36);
	cymbal(b + 8.0, 0.22);
	boom(b, 1.0);
	array<string> under = ["D", "A/C#", "Bm", "G", "D/F#", "Em", "F#m", "G", "A"];
	band(b, ["D", "A/C#"], 1.15);
	band(b + 8.0, ["Bm", "G"], 0.58);
	band(b + 16.0, ["D/F#", "Em"], 0.78);
	band(b + 24.0, ["F#m", "G"], 0.95);
	band(b + 32.0, ["A"], 1.15);
	snares(b, 2, 0.22);
	snares(b + 16.0, 5, 0.20);
	array<string> high = ["D4 F#4 A4 D5", "C#4 E4 A4 C#5", "B3 D4 F#4 B4", "B3 D4 G4 B4", "A3 D4 F#4 A4", "B3 E4 G4 B4", "A3 C#4 F#4 C#5", "B3 D4 G4 D5", "C#4 E4 A4 E5"];
	for (int i = 0; i < 9; ++i) {
		pad(choir, b + i * 4.0, 4.0, high[i], 0.066, 0.05);
		pad(horn_pad, b + i * 4.0, 3.9, CHORD[under[i]], 0.030, 0.04, 0.0);
	}
	tune(theme, b, "A5:3 F#5:0.5 D5:0.5 E5:1 F#5:1 A5:2 B5:2 A5:1 F#5:1 D5:1 E5:1 F#5:1 G5:1 A5:2 D6:1 A5:1 B5:1 A5:1 G5:1 E5:1 F#5:1 A5:1 C#6:2 D6:2 B5:1 G5:1 A5:2 B5:1 C#6:0.96", 0.098);
	line(celesta, b, 0.5, "D6 F#6 A6 D7 A6 F#6 D6 F#6 C#6 E6 A6 C#7 A6 E6 C#6 E6 B5 D6 F#6 B6 F#6 D6 B5 D6 B5 D6 G6 B6 G6 D6 B5 D6 A5 D6 F#6 A6 D7 A6 F#6 D6 B5 E6 G6 B6 E7 B6 G6 E6 C#6 F#6 A6 C#7 A6 F#6 C#6 A5 D6 G6 B6 D7 B6 G6 D6 B5 C#6 E6 A6 C#7 A6 C#7 E7 C#7", 0.095);
	line(chime_soft, b, 2.0, "D6 A6 C#6 A6 B5 F#6 G6 D6 F#6 A6 G6 B6 A6 C#6 B6 D6 A6 E6", 0.085);
	for (int i = 0; i < 12; ++i) { snare(b + 34.0 + i / 6.0, 0.04 + 0.018 * i); }
	wind(b + 32.5, 3.5, 300.0, 9000.0, 0.40, 0.7);
	the_growth(108.0);
	// and home: it opens, and we go up through it
	b = 152.0;
	LOUD = 0.86;
	cymbal(b, 0.34);
	boom(b, 1.0);
	kick(b, 0.9);
	timpani(b, "D2", 0.6);
	pad(choir, b, 3.2, "D3 A3 D4 F#4 A4 D5", 0.075, 0.03);
	pad(strings, b, 3.2, "D2 A2 D3 F#4 A4 D5 F#5", 0.050, 0.03);
	pad(horn_pad, b, 3.2, "D3 A3 D4 F#4", 0.050, 0.03, 0.0);
	theme(b, 3.0, "D6", 0.090, 0.0);
	bass(b, 3.4, "D1", 0.42);
	line(harp, b, 0.0833, "D3 A3 D4 F#4 A4 D5 F#5 A5 D6 F#6 A6 D7", 0.12);
	chime(b + 1.0, "D7", 0.10);
	tick(b + 1.0, true, 0.10);
	tick(b + 2.0, false, 0.08);
	tick(b + 3.0, true, 0.10);
	for (int i = 0; i < 22; ++i) { celesta(b + 0.15 + 3.0 * hash1(i + 1300), high[0].split(" ")[i % 4], 0.018 + 0.016 * hash1(i + 1330), 1.6 * hash1(i + 1360) - 0.8); }
	// the air falls behind, and there is none to hear anything in
	wind(b, 4.4, 9000.0, 240.0, 0.42, 0.6);
	for (int i = 0; i < 9; ++i) { wind(b - 0.2 + 0.27 * i, 0.34, 5200.0 - 400.0 * i, 900.0, 0.12 - 0.011 * i, 0.5); }
	line(chime_soft, b + 1.1, 0.25, "A6 D7 F#7 A7", 0.050);
	SHIFT = 0;
}

// what grows over the tune: nine vines, the trunk they become, and a sound for each class on the beat it is built on
void the_growth(float b) {
	array<string> climb = ["D5", "F#5", "A5", "D6", "F#6"];
	for (int i = 0; i < 9; ++i) {
		float at = b + VINES_AT + 1.1 * hash1(i + 510);
		float side = i / 4.0 - 1.0;
		for (int k = 0; k < 5; ++k) { harp(at + 0.11 * k, climb[(k + i) % 5], 0.050 + 0.008 * k, side * 0.7); }
		for (int k = 0; k < 6; ++k) { add(at + 0.55 * k + 0.3 * hash1(i * 7 + k), 0.10, 3, 3600.0, 0.040, side * 0.7, 0.2, [5200.0, 0.8, 0.02, 24.0, 0.7]); }
	}
	wind(b + 14.5, 4.5, 220.0, 2600.0, 0.22, 0.5);
	slide(b + 15.0, 3.0, hz("D2"), hz("D4"), 0.10);
	line(harp, b + 15.5, 0.125, "D4 F#4 A4 D5 B3 D4 F#4 B4 D4 F#4 B4 D5 F#4 B4 D5 F#5 B4 D5 F#5 B5", 0.075);
	for (int i = 0; i < 4; ++i) { key(b + 17.0 + 0.10 * i, 0.30, i); }
	float at = b + FIRST_WORLD;
	array<string> low = ["B2", "G2", "D2", "D2", "E2", "F#2", "G2", "G2"];
	for (int i = 0; i < 8; ++i) {
		float w = at + WORLD_STEP * i;
		// the keys its name is typed with, every other letter
		for (int k = 0; k < LABELS[i].size() / 2; ++k) { add(w + 0.1 + 2.0 * k / LABEL_SPEED, 0.05, 3, 1700.0 + 700.0 * hash1(i * 9 + k), 0.12, i % 2 == 0 ? -0.55 : 0.55, 0.15, [900.0, 0.8, 0.001, 90.0, 0.35]); }
		timpani(w, low[i], 0.18 + 0.03 * i);
	}
	// the flower opens, the city's floors light up, the knot is one string, the crystals ring
	line(celesta, at, 0.09, "F#5 B5 D6 F#6 B6 D7 F#7", 0.095);
	// and the edit that runs through it
	line(harp, at + 2.0, 0.07, "G5 B5 D6 G6 B6 D7 G7", 0.085);
	for (const string& n : ["G3", "B3", "D4", "G4"]) { stab(at + 3.0, n, 0.085, 0.4); stab(at + 3.5, n, 0.055, 0.4); stab(at + 4.0, n, 0.035, 0.4); }
	line(pluck_short, at + 6.0, 0.0833, "F#4 D5 A4 F#5 D5 A5 F#5 D6 A5 F#6 D6 A6 F#6 D6 A5 F#5", 0.105);
	line(chime_soft, at + 9.0, 0.125, "D7 F#6 A6 D7 F#7", 0.095);
	// the planet, the wheels, the orbits, the lattice
	boom(at + 12.0, 0.62);
	for (const string& n : ["E2", "B2", "G3"]) { horn(at + 12.0, 1.8, n, 0.075, -0.4); }
	for (int i = 0; i < 14; ++i) { tick(at + 15.0 + i * 0.125, i % 2 == 0, 0.15); }
	for (int i = 0; i < 6; ++i) { slide(at + 18.0 + i * 0.25, 0.5, hz("G4") * (1.0 + 0.25 * i), hz("G5") * (1.0 + 0.25 * i), 0.030); }
	// what was done is undone: the same, down again and all at once
	for (int i = 0; i < 6; ++i) { slide(at + 20.4 + (5 - i) * 0.12, 0.5, hz("G5") * (1.0 + 0.25 * i), hz("G4") * (1.0 + 0.25 * i), 0.034); }
	line(marimba_short, at + 21.0, 0.0833, "G4 B4 D5 G5 B4 D5 G5 B5 D5 G5 B5 D6 A5 C#6 E6 A6", 0.120);
	// the canopy opens: every leaf of it, and the chord it opens on
	for (int i = 0; i < 90; ++i) { add(b + CANOPY + 0.3 + 2.6 * hash1(i + 1400) * hash1(i + 1500), 0.06, 3, 3000.0 + 2600.0 * hash1(i + 1600), 0.055, 1.6 * hash1(i + 1700) - 0.8, 0.25, [5600.0, 0.9, 0.004, 30.0, 0.6]); }
	line(harp, b + 43.0, 0.0833, "A3 C#4 E4 A4 C#5 E5 A5 C#6 E6 A6 C#7 E7", 0.095);
}

// 19: the clock again and seven keys, the call under them, and the tube
void the_exit() {
	SHIFT = 2;
	LOUD = 0.60;
	float b = 156.0;
	line(harp, b, 0.125, "D7 A6 F#6 D6 A5 F#5 D5 A4 F#4 D4 A3 F#3 D3", 0.050);
	pad(choir, b - 1.0, 7.6, "D4 A4 D5 F#5", 0.026, 0.30);
	pad(strings, b - 1.0, 7.6, "D3 A3", 0.022, 0.30);
	piano(b + 2.0, 5.0, "D3", 0.22);
	piano(b + 2.0, 5.0, "A3", 0.12);
	for (int i = 2; i < 7; ++i) { tick(b + i, i % 2 == 0, 0.13); }
	key(b + 3.0, 0.60, 2);
	array<string> hidden = ["A4", "D5", "E5", "F#5", "A5", "D6"];
	for (int i = 0; i < LAST_WORD.size(); ++i) {
		key(b + LAST_AT[i], 0.62, i);
		celesta(b + LAST_AT[i], hidden[i], 0.075, 0.2);
	}
	SHIFT = 0;
	// off: the key, the coil letting go, and the whistle nobody noticed until it falls
	LOUD = 0.90;
	b += TUBE_AT;
	key(b, 1.0, 11);
	fall(b, 2.6, 150.0, 34.0, 0.80, 16.0, 3.6);
	add(b, 0.5, 3, 5200.0, 0.34, 0.0, 0.10, [500.0, 0.9, 0.001, 11.0, 0.4]);
	fall(b + 0.02, 2.6, 9400.0, 240.0, 0.075, 3.4, 1.4, 0.25);
	fall(b + 0.02, 1.6, 2100.0, 60.0, 0.10, 4.0, 2.6, 0.25);
	for (int i = 0; i < 26; ++i) {
		float at = 0.10 + 2.7 * hash1(i + 1200) * hash1(i + 1230);
		add(b + at, 0.03, 3, 5200.0, 0.10 * (1.0 - at / 3.0), hash1(i + 1260) - 0.5, 0.05, [3000.0, 0.8, 0.001, 160.0, 0.9]);
	}
	// the point goes
	fall(b + 3.0, 0.3, 1500.0, 420.0, 0.11, 30.0, 26.0);
	key(b + 3.0, 0.22, 5);
}


void pluck_short(float b, string n, float v, float pan) { pluck(b, 0.3, n, v, pan); }
void stab(float b, string n, float v, float pan) { add(b, 0.32, 2, hz(n), v * 0.55, pan * 0.4, 0.35, [0.85, 0.012, 0.10, 0.0, 0.0]); add(b, 0.32, 2, hz(n) * 2.0, v * 0.22, 0.0 - pan * 0.4, 0.35, [0.7, 0.012, 0.10, 0.0, 0.0]); }
void horn_pad(float b, float len, string n, float v, float pan, float attack, float swell) { add(b, len, 2, hz(n), v, pan, 0.6, [0.5, attack, 0.2, 0.4, swell]); }
void marimba_tune(float b, float len, string n, float v, float pan) { marimba(b, n, v, pan); }
void marimba_short(float b, string n, float v, float pan) { marimba(b, n, v, pan); }
void chime_soft(float b, string n, float v, float pan) { chime(b, n, v, pan); }
void music_box(float b, float len, string n, float v, float pan) { celesta(b, n, v, pan); }
// the tune when all of them have it
void theme(float b, float len, string n, float v, float pan) {
	float f = hz(n);
	horn(b, len, n, v, -0.15);
	add(b, len, 2, f, v * 0.75, 0.2, 0.6, [0.9, 0.05, 0.35, 1.2, 0.0]);
	add(b, len, 2, f * 0.5, v * 0.65, -0.25, 0.5, [0.7, 0.05, 0.35, 0.8, 0.0]);
	add(b, len, 2, f * 2.0, v * 0.18, 0.25, 0.7, [0.3, 0.06, 0.35, 1.2, 0.0]);
	piano(b, len, n, v * 1.2, 0.1);
}
// everything under the tune, a chord a bar
void band(float b, array<string> chords, float k) {
	for (int bar = 0; bar < chords.size(); ++bar) {
		float at = b + bar * 4.0;
		string c = chords[bar];
		pad(strings, at, 4.0, CHORD[c], 0.044 * k, 0.12);
		line(pluck_short, at, 0.25, ARP[c] + " " + ARP[c], 0.075 * k);
		line(harp, at, 0.5, ARP[c], 0.060 * k);
		for (int i = 0; i < 8; ++i) { bass(at + i * 0.5, 0.45, ROOT[c], (i % 2 == 0 ? 0.30 : 0.20) * k); }
		for (int i = 0; i < 4; ++i) {
			kick(at + i, 0.52 * k);
			hat(at + i + 0.5, 0.075 * k);
			hat(at + i + 0.25, 0.028 * k, -0.3);
			hat(at + i + 0.75, 0.028 * k, -0.3);
		}
		timpani(at, ROOT[c].substr(0, ROOT[c].size() - 1) + "2", 0.22 * k);
	}
}

void snares(float b, int bars, float v) { for (int i = 0; i < bars * 2; ++i) { snare(b + 1.0 + i * 2.0, v); } }

// the figures' and the line's: a riff that never lands where it is waited for
void groove(float b, array<string> chords, float k, bool full) {
	for (int bar = 0; bar < chords.size(); ++bar) {
		float at = b + bar * 4.0;
		string c = chords[bar];
		pad(strings, at, 4.0, CHORD[c], 0.036 * k, 0.12);
		line(pluck_short, at, 0.25, ARP[c] + " " + ARP[c], 0.090 * k);
		for (float i : [0.0, 0.75, 1.5, 2.0, 2.75, 3.5]) { bass(at + i, 0.5, ROOT[c], 0.32 * k); }
		for (int i = 0; i < 4; ++i) { kick(at + i, 0.55 * k); hat(at + i + 0.5, 0.080 * k); }
		if (!full) { continue; }
		line(harp, at, 0.5, ARP[c], 0.060 * k);
		for (float i : [0.0, 0.75, 1.5, 2.75]) { for (const string& n : CHORD[c].split(" ")) { stab(at + i, n, 0.040 * k, 0.0); } }
		for (int i = 0; i < 16; ++i) { hat(at + i * 0.25, 0.026 * k, -0.3); }
		snare(at + 1.0, 0.18 * k);
		snare(at + 3.0, 0.20 * k);
		pad(choir, at, 4.0, CHORD[c], 0.024 * k, 0.3);
	}
}

// what runs under the last minute: the bass between the beats, and the chord jumping with it
void drive(float b, array<string> chords, float k) {
	for (int bar = 0; bar < chords.size(); ++bar) {
		float at = b + bar * 4.0;
		string c = chords[bar];
		pad(strings, at, 4.0, CHORD[c], 0.040 * k, 0.08);
		line(pluck_short, at, 0.25, ARP[c] + " " + ARP[c], 0.090 * k);
		line(harp, at + 0.125, 0.25, ARP[c] + " " + ARP[c], 0.050 * k);
		for (int i = 0; i < 4; ++i) {
			kick(at + i, 0.66 * k);
			bass(at + i + 0.5, 0.45, ROOT[c], 0.40 * k);
			bass(at + i + 0.25, 0.22, ROOT[c], 0.22 * k);
			bass(at + i + 0.75, 0.22, ROOT[c], 0.22 * k);
			hat(at + i + 0.5, 0.100 * k);
			hat(at + i + 0.25, 0.034 * k, -0.3);
			hat(at + i + 0.75, 0.034 * k, -0.3);
			for (const string& n : CHORD[c].split(" ")) { stab(at + i + 0.5, n, 0.045 * k, 0.0); }
		}
		snare(at + 1.0, 0.22 * k);
		snare(at + 3.0, 0.24 * k);
		timpani(at, ROOT[c].substr(0, ROOT[c].size() - 1) + "2", 0.24 * k);
	}
}
