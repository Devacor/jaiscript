// STARDUST: two suns stir thousands of sparks, on every core
using math::vec2, math::vec3, math::ivec3, math::from_angle;

int SPARKS = 4000;
float PULL = 0.4;                    // how heavy the suns are
float APART = 0.25;
float TRAIL = 0.9;                   // the light a frame keeps
vec3 SLOW = vec3(0.05, 0.22, 1.0);
vec3 FAST = vec3(1.0, 0.36, 0.04);

random dice(5);
class Spark {
	float reach = dice.next_float(0.3, 1.4);
	vec2 at = from_angle(dice.next_float(0.0, math::tau), reach);
	vec2 speed = math::perpendicular(at) * 0.6;

	void fall(vec2 sun) {
		vec2 way = sun - at;
		speed += way * (PULL / 60.0 / (way.length_squared() + 0.02));
	}
}

array<Spark> sparks;                 // not set here: an edit keeps them
array<vec3> light;
float now;
int COLS = term_cols();
int ROWS = term_rows();

ivec3 color(int x, int y) {
	vec3 glow = light[x + y * COLS];
	return cast<ivec3>(glow / (glow + 0.5) * 255.0);
}

bool frame() {
	now += 1.0 / 60.0;
	sparks.resize(SPARKS);
	light.resize(COLS * ROWS * 2);
	vec2 sun = from_angle(now, APART);
	parallel_for (auto& spark : sparks) {
		spark.fall(sun);
		spark.fall(-sun);
		spark.at += spark.speed / 60.0;
	}
	parallel_for (auto& spot : light) { spot *= TRAIL; }
	for (const auto& spark : sparks) {
		int x = math::ifloor(COLS / 2 + spark.at.x * ROWS);
		int y = math::ifloor(ROWS + spark.at.y * ROWS);
		if (x >= 0 && x < COLS && y >= 0 && y < ROWS * 2) {
			float haste = math::saturate(spark.speed.length() * 1.2 - 0.6);
			light[x + y * COLS] += math::mix(SLOW, FAST, haste) * 0.12;
		}
	}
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
