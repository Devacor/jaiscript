// SILK: colored light on a folded cloth
using math::vec2, math::vec3, math::ivec3, math::sin, math::cos;

float SPEED = 0.6;
int FOLDS = 6;
float SWIRL = 0.7;                // how far each fold bends
float ZOOM = 2.5;
vec3 HUE = vec3(0.0, 1.0, 2.2);   // red, green and blue

int COLS = term_cols();
int ROWS = term_rows();
float now;                        // not set here: an edit keeps it

ivec3 color(int x, int y) {
	vec2 p = vec2(x - COLS / 2, y - ROWS) * (ZOOM / ROWS);
	for (int i = 1; i <= FOLDS; ++i) {
		p.x += SWIRL / i * sin(i * p.y + now);
		p.y += SWIRL / i * cos(i * p.x + now * 0.7);
	}
	vec3 dye = HUE + p.x + p.y;
	vec3 wave = vec3(sin(dye.x), sin(dye.y), sin(dye.z));
	float light = 0.6 + 0.4 * sin(p.x * 2.0 - p.y);
	return cast<ivec3>((wave * 110.0 + 128.0) * light);
}

bool frame() {
	now += SPEED / 60.0;
	array<string> lines;
	lines.resize(ROWS);
	parallel_for (int row = 0; row < ROWS; ++row) {
		string line;
		for (int x = 0; x < COLS; ++x) {
			ivec3 a = color(x, row * 2);
			ivec3 b = color(x, row * 2 + 1);   // ▀ is two pixels: a over b
			line += `\x1b[38;2;${a.x};${a.y};${a.z};48;2;${b.x};${b.y};${b.z}m▀`;
		}
		lines[row] = line;
	}
	print("\x1b[H" + lines.join("\n"), skip_newline);
	return true;
}
