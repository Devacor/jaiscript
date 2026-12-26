// DAWN FLIGHT: click the picture, then steer with the arrow keys
using math::vec2, math::vec3, math::ivec3;
using math::sin, math::abs, math::mix, math::saturate, math::from_angle;

float SPEED = 1.5;
float PEAKS = 1.6;                   // how tall the mountains are
float MIST = 0.9;                    // how deep the valleys lie in it
vec3 SUN = vec3(1.0, 0.62, 0.35);
vec3 CLOUD = vec3(0.66, 0.36, 0.56);
vec3 ROCK = vec3(0.20, 0.10, 0.34);
vec3 NIGHT = vec3(0.16, 0.12, 0.42);

int COLS = term_cols();
int ROWS = term_rows();
vec2 at;                             // not set here: an edit keeps it
float heading;
float height;

float ground(vec2 p) {
	float ridge = 1.0 - abs(sin(p.x * 0.7 + sin(p.y * 0.5)));
	float cross = 1.0 - abs(sin(p.y * 0.8 + sin(p.x * 0.9)));
	float rough = sin(p.x * 4.1 + p.y) * sin(p.y * 3.7 - p.x);
	return PEAKS * (ridge * cross + rough * 0.07);
}

ivec3 rgb(vec3 light) { return cast<ivec3>(math::min(light, 1.0) * 255.0); }

// A column of pixels: the sky, then hills from near to far, each drawn
// where it stands above those before it
array<ivec3> column(int x) {
	array<ivec3> result;
	float aside = heading + (x - COLS / 2) * 1.0 / COLS;
	for (int y = 0; y < ROWS * 2; ++y) {
		float up = y * 1.0 / ROWS;
		float sun = vec2(sin(aside), up * 0.75 - 0.4).length_squared();
		result.push(rgb(mix(NIGHT, SUN, saturate(up * 1.2)) + SUN * 0.01 / sun));
	}
	int drawn = ROWS * 2;
	for (float far = 0.4; far < 24.0; far *= 1.045) {
		vec2 spot = at + from_angle(aside, far);
		float hill = ground(spot);
		int top = cast<int>(ROWS * (0.6 + (height - hill) / far));
		if (top < drawn) {
			float slope = hill - ground(spot + vec2(0.15, 0.0));
			vec3 lit = ROCK + SUN * saturate(slope * 3.0);
			vec3 mist = mix(CLOUD, SUN, saturate(far / 12.0));
			float deep = saturate(MIST - hill / PEAKS * 1.5 + far / 24.0);
			ivec3 seen = rgb(mix(lit, mist, deep));
			for (; drawn > math::max(top, 0); --drawn) { result[drawn - 1] = seen; }
		}
	}
	return result;
}

array<array<ivec3>> columns;
ivec3 color(int x, int y) { return columns[x][y]; }

bool frame() {
	if (key_down("left")) { heading -= 0.02; }
	if (key_down("right")) { heading += 0.02; }
	if (key_down("up")) { height += 0.02; }
	if (key_down("down")) { height -= 0.02; }
	at += from_angle(heading, SPEED / 60.0);
	height = math::max(height, ground(at) + 0.5);
	columns.resize(COLS);
	parallel_for (int x = 0; x < COLS; ++x) { columns[x] = column(x); }
	array<string> lines;
	lines.resize(ROWS);
	parallel_for (int row = 0; row < ROWS; ++row) {
		string line;
		for (int x = 0; x < COLS; ++x) {
			ivec3 a = color(x, row * 2);
			ivec3 b = color(x, row * 2 + 1);
			line += `\x1b[38;2;${a.x};${a.y};${a.z};48;2;${b.x};${b.y};${b.z}m▀`;
		}
		lines[row] = line;
	}
	print("\x1b[H" + lines.join("\n"), skip_newline);
	return true;
}
