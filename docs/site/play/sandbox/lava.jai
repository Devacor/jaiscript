// LAVA: blobs of wax rise, sink and melt together
using math::vec2, math::vec3, math::ivec3, math::mix, math::saturate;

int BLOBS = 7;
float SIZE = 0.05;
vec2 PULL = vec2(0.15, 0.6);         // toward the middle of the lamp
vec3 LAMP = vec3(0.12, 0.03, 0.30);
vec3 EMBER = vec3(1.0, 0.08, 0.30);
vec3 GOLD = vec3(1.0, 0.75, 0.10);

random dice(7);
class Blob {
	vec2 at = vec2(dice.next_float(-1.0, 1.0), dice.next_float(-0.9, 0.9));
	vec2 speed = vec2(dice.next_float(-0.3, 0.3), dice.next_float(-0.5, 0.5));
	float size = dice.next_float(0.5, 1.5);
	vec3 wax = mix(EMBER, GOLD, dice.next_float(0.0, 1.0));

	void move(float seconds) {
		speed -= at * PULL * (size * seconds);
		at += speed * seconds;
	}
}

array<Blob> blobs;                   // not set here: an edit keeps them
int COLS = term_cols();
int ROWS = term_rows();

ivec3 color(int x, int y) {
	vec2 here = vec2(x - COLS / 2, y - ROWS) / ROWS;
	float heat = 0.0;
	vec3 melt;
	for (const auto& blob : blobs) {
		float gap = math::distance_squared(here, blob.at) + 0.002;
		float near = SIZE * blob.size / gap;
		near *= near;
		heat += near;
		melt += blob.wax * near;
	}
	vec3 glow = LAMP * (1.5 + here.y) + melt * 0.4;
	float rim = saturate(1.6 - heat * 0.5);
	vec3 wax = melt / heat * (0.6 + here.y * 0.3 + rim * 0.5);
	vec3 seen = mix(glow, wax, saturate(heat * 3.0 - 2.4));
	return cast<ivec3>(math::min(seen, 1.0) * 255.0);
}

bool frame() {
	blobs.resize(BLOBS);
	for (auto& blob : blobs) { blob.move(1.0 / 60.0); }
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
