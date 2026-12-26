// The film: one shot after another on the music's clock. A shot is a function of its own time and of nothing before it,
// so any frame can be asked for on its own, at any size: that is how the keys jump, how the stills are taken and how
// the spiral near the end plays the whole film again inside itself.

float SLOW = 0.6;              // seconds a beat: 100 a minute until the last edit ...
float QUICK = 0.5;             // ... and 120 from there on
float BEAT = 0.6;              // of the shot on screen

enum Brush { BLACK, PROMPT, LINE, WELL, SPLASH, IGNITE, FIGURES, CITY, CLOUDS, TREE, FOLD, PRESS, RELIEF, CAVE, HOLE, NAME, GROWTH, TUBE }
extern function brush;         // brush(strips, which): shots/brush.jai

class Shot {
	string name = "";
	int bars = 1;
	float beat = 0.6;
	float start = 0.0;
	Shot(string a_name, int a_bars, float a_beat) { name = a_name; bars = a_bars; beat = a_beat; }

	float seconds() { return bars * 4 * beat; }
	void prepare(float t) {}                       // the uniforms and the look of the frame at t
	void paint(array<array<float>>& target) {}     // the picture
	void letter(float t) {}                        // the text over it
}

array<shared_ptr<Shot>> FILM;
int SHOT = 0;                  // the one on screen
float SHOT_T = 0.0;
string CORNER = "";            // what stands in the upper left corner: the live show's frame counter, and nothing headless
bool TUBE_OFF = false;         // the last shot has switched the screen off, and what stands on it goes with it

float film_seconds() {
	float result = 0.0;
	for (auto& s : FILM) { result += s.seconds(); }
	return result;
}

void add_shot(shared_ptr<Shot> s) {
	s.start = film_seconds();
	FILM.push(s);
}

int shot_index(string name) {
	for (int i = 0; i < FILM.size(); ++i) { if (FILM[i].name == name) { return i; } }
	return 0;
}

int shot_at(float t) {
	int result = 0;
	for (int i = 0; i < FILM.size(); ++i) {
		if (t >= FILM[i].start - 0.0001) { result = i; }
	}
	return result;
}

// a few letters on smoked glass: what is behind them is dimmed, so they read over the clouds as over the dark
void corner() {
	int line = COLS * 6;
	for (int c = 0; c < CORNER.size() + 2 && c < COLS; ++c) {
		// one dark tone a cell, so that nothing of the picture stands between the words
		for (int i = c * 6; i < c * 6 + 3; ++i) {
			float sum = 0.0;
			for (int k = 0; k < 3; ++k) { sum += STRIPS[0][k * line + i] + STRIPS[0][k * line + i + 3]; }
			for (int k = 0; k < 3; ++k) {
				STRIPS[0][k * line + i] = sum * 0.05;
				STRIPS[0][k * line + i + 3] = sum * 0.05;
			}
		}
	}
	put(1, 0, CORNER, 0x8A929E);
}

array<string> film_frame(float t) {
	screen_reset();
	SHOT = shot_at(t);
	auto shot = FILM[SHOT];
	BEAT = shot.beat;
	SHOT_T = t - shot.start;
	live_at(t);
	SATURATION = VIBRANCY ? 1.0 : 0.0;
	SHOUT = -1;
	TUBE_OFF = false;
	parallel_spinup();
	shot.prepare(SHOT_T);
	// intensity is how hard the picture glows, and how hard it beats
	GLOW *= 0.90 + 0.02 * INTENSITY;
	EXPOSURE *= 1.0 + 0.012 * INTENSITY * falloff(fract(SHOT_T / BEAT + 0.001) * 3.0);
	shot.paint(STRIPS);
	shot.letter(SHOT_T);
	if (CORNER != "" && !TUBE_OFF) { corner(); }
	return develop();
}
