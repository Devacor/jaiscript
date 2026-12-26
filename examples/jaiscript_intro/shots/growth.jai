// 18  THE GROWTH. A vine has climbed each letter of the name. Over the word the nine of them meet and twist into one trunk,
// and every three beats one of them sends out a branch, and at its end something is built that only that branch
// carries: a flower, a city, a figure, crystals, a planet, a clockwork, orbits, a lattice, each under the name of something the language has.
// We go slowly up with the tip of it, as close as we were to the word, into the canopy the nine open into; then faster,
// through the edge of the air, until there are only stars, and we float.
//
// All its beats are counted from where the name shot begins, for the vines start there and the tree is still there when
// exit() is typed.

using math::vec3;

enum Ink { VINE, LEAF, PETAL, SPECTRUM, WHITE, WINDOW, STEEL, THORN }
enum Form { STICK, LIGHT, BALL }

float VINES_AT = 12.0;         // the first of them is seen on this beat
int GROWN = 15;                // floats a part: from, to, thickness at both, when and for how long it grows, form, ink, hue, world, chance
array<float> GROWTH;
float GR_B = 0.0;              // the beat
float AIR = 0.0;               // the edge of the air: how bright, and how high it stands on the screen
float AIR_V = 0.0;
float GR_LIGHT = 1.0;          // how bright it stands
int GROW_SEED = 0;
float grow_chance() { ++GROW_SEED; return hash1(GROW_SEED * 11 + 3); }
vec3 any_way() { return vec3(grow_chance() - 0.5, grow_chance() - 0.5, grow_chance() - 0.5); }

int GROW_WORLD = -1;           // what is added now belongs to this world, in its own measure, or to none
void part(Form form, vec3 a, vec3 b, float ra, float rb, float born, float lasts, Ink ink, float hue) {
	GROWTH.append([a.x, a.y, a.z, b.x, b.y, b.z, ra, rb, born, lasts, cast<int>(form), cast<int>(ink), hue, GROW_WORLD, grow_chance()]);
}
void stick(vec3 a, vec3 b, float ra, float rb, float born, float lasts, Ink ink, float hue) { part(Form::STICK, a, b, ra, rb, born, lasts, ink, hue); }
void light(vec3 a, float r, float born, Ink ink, float hue) { part(Form::LIGHT, a, a, r, r, born, 0.6, ink, hue); }
// a ring of sticks round an axis, drawn in `lasts` beats
void hoop(vec3 middle, vec3 x, vec3 y, int sides, float thick, float born, float lasts, Ink ink, float hue, float hues) {
	for (int i = 0; i < sides; ++i) {
		float a = i * math::tau / sides;
		float c = (i + 1) * math::tau / sides;
		stick(middle + x * math::cos(a) + y * math::sin(a), middle + x * math::cos(c) + y * math::sin(c), thick, thick, born + lasts * i / sides, lasts / sides + 0.05, ink, hue + hues * i / sides);
	}
}
void leaf(vec3 at, vec3 way, float size, float born, float hue) {
	vec3 mid = at + way * size * 0.55;
	stick(at, mid, size * 0.05, size * 0.30, born, 0.5, Ink::LEAF, hue);
	stick(mid, at + way * size * 1.15 + vec3(0.0, size * -0.12, 0.0), size * 0.30, size * 0.03, born + 0.25, 0.4, Ink::LEAF, hue);
}
void little_flower(vec3 at, vec3 out, float size, float born, float hue) {
	vec3 x = math::normalize(math::cross(out, vec3(0.3, 1.0, 0.2)));
	vec3 y = math::cross(out, x);
	for (int i = 0; i < 5; ++i) {
		float a = i * math::tau / 5.0;
		vec3 way = x * math::cos(a) + y * math::sin(a) + out * 0.35;
		stick(at + way * size * 0.25, at + way * size * 0.80, size * 0.18, size * 0.36, born + 0.04 * i, 0.5, Ink::PETAL, hue);
	}
	part(Form::LIGHT, at + out * size * 0.5, at + out * size * 0.5, size * 0.42, size * 0.42, born + 0.3, 0.4, Ink::WINDOW, 0.0);
}

// ------------------------------------------------------------- what is built ---

// Every world is about as large as a ball of radius 1 round its middle, turns for itself and is built from the beat it is
// born on.
class World {
	vec3 home;
	float born = 0.0;
	float hue = 0.0;
	float size = 1.0;
	float turn = 0.35;         // radians a beat ...
	float tilt = 0.25;         // ... round an axis that leans toward us by this
	bool wheel = false;        // or, like a wheel, round the way it faces
	float edited = 0.0;        // so many beats after it was born an edit runs through it from the middle outward ...
	float undone = 0.0;        // ... or all it has done is undone
	float faces = 0.0;
	void build() {}
}

class Flower : World {
	Flower() { wheel = true; turn = 0.22; tilt = 0.35; edited = 2.0; }
	void build() override {
		for (int row = 0; row < 4; ++row) {
			int n = 7 + row * 2;
			float reach = 0.38 + 0.22 * row;
			for (int i = 0; i < n; ++i) {
				float a = (i + 0.5 * (row % 2)) * math::tau / n;
				vec3 way = vec3(math::cos(a), math::sin(a), -0.75 + 0.22 * row);
				stick(way * 0.10, way * reach, 0.03, 0.17 - 0.012 * row, born + 0.28 * (3 - row) + 0.02 * i, 0.7, Ink::PETAL, hue + 0.45 * row);
			}
		}
		light(vec3(0.0, 0.0, -0.35), 0.42, born + 0.8, Ink::WINDOW, 0.0);
	}
}

class City : World {
	City() { turn = 0.30; tilt = 0.42; }
	void build() override {
		hoop(vec3(0.0, -0.40, 0.0), vec3(1.0, 0.0, 0.0), vec3(0.0, 0.0, 1.0), 28, 0.030, born, 0.6, Ink::SPECTRUM, hue, 0.0);
		hoop(vec3(0.0, -0.44, 0.0), vec3(0.6, 0.0, 0.0), vec3(0.0, 0.0, 0.6), 18, 0.018, born + 0.2, 0.5, Ink::SPECTRUM, hue, 0.0);
		for (int i = 0; i < 24; ++i) {
			float r = 0.90 * math::sqrt((i + 0.5) / 24.0);
			float a = i * 2.39996;
			float x = r * math::cos(a);
			float z = r * math::sin(a);
			float high = (0.30 + 1.05 * grow_chance() * grow_chance()) * (1.25 - r);
			float when = born + 0.15 + 0.9 * r + 0.2 * grow_chance();
			stick(vec3(x, -0.40, z), vec3(x, -0.40 + high, z), 0.100, 0.080, when, 0.5, Ink::STEEL, hue);
			for (float y = 0.10; y < high; y += 0.17) {
				if (grow_chance() > 0.35) { light(vec3(x * 1.10, -0.40 + y, z * 1.10), 0.115, when + 0.4 + y, Ink::WINDOW, 0.0); }
			}
		}
	}
}

class Knot : World {
	Knot() { turn = 0.55; tilt = 0.6; }
	vec3 at(float a) { return vec3((2.0 + math::cos(3.0 * a)) * math::cos(2.0 * a), math::sin(3.0 * a) * 1.1, (2.0 + math::cos(3.0 * a)) * math::sin(2.0 * a)) * 0.34; }
	void build() override {
		int n = 96;
		for (int i = 0; i < n; ++i) { stick(at(i * math::tau / n), at((i + 1) * math::tau / n), 0.070, 0.070, born + 1.3 * i / n, 0.05, Ink::SPECTRUM, hue + 6.2832 * i / n); }
	}
}

class Crystals : World {
	Crystals() { turn = 0.25; tilt = 0.2; }
	void build() override {
		for (int i = 0; i < 17; ++i) {
			float a = i * 2.39996;
			float lean = 0.95 * math::sqrt(i / 17.0);
			vec3 way = math::normalize(vec3(math::cos(a) * lean, 1.0 - 0.45 * lean, math::sin(a) * lean));
			float long = 1.35 - 0.65 * lean + 0.25 * grow_chance();
			vec3 foot = vec3(way.x * 0.25, -0.55, way.z * 0.25);
			stick(foot, foot + way * long * 0.8, 0.10, 0.12, born + 0.07 * i, 0.45, Ink::SPECTRUM, hue + 0.25 * grow_chance());
			stick(foot + way * long * 0.8, foot + way * long, 0.12, 0.005, born + 0.07 * i + 0.4, 0.2, Ink::WHITE, hue);
		}
		// the lines of the cave go over them
		for (int i = 0; i < 6; ++i) {
			float r = 0.95 - 0.10 * i;
			hoop(vec3(0.0, -0.5 + 0.26 * i, 0.0), vec3(r, 0.0, 0.0), vec3(0.0, 0.0, r), 20, 0.012, born + 0.5 + 0.15 * i, 0.4, Ink::WHITE, hue, 0.0);
		}
	}
}

class Planet : World {
	Planet() { turn = 0.30; tilt = 0.45; }
	void build() override {
		part(Form::BALL, vec3(0.0, 0.0, 0.0), vec3(0.0, 0.0, 0.0), 0.60, 0.60, born, 0.8, Ink::SPECTRUM, hue);
		for (int i = 0; i < 4; ++i) {
			float r = 0.84 + 0.10 * i;
			hoop(vec3(0.0, 0.0, 0.0), vec3(r, 0.0, 0.0), vec3(0.0, 0.0, r), 44, 0.030 - 0.004 * i, born + 0.3 + 0.12 * i, 0.7, i == 1 ? Ink::WHITE : Ink::SPECTRUM, hue + 0.6 + 0.3 * i, 0.0);
		}
		part(Form::BALL, vec3(1.35, 0.28, 0.0), vec3(1.35, 0.28, 0.0), 0.12, 0.12, born + 1.0, 0.4, Ink::WHITE, hue);
	}
}

class Clockwork : World {
	Clockwork() { wheel = true; turn = 0.42; tilt = 0.30; }
	void cog(vec3 middle, float r, int teeth, float when, Ink ink) {
		hoop(middle, vec3(r, 0.0, 0.0), vec3(0.0, r, 0.0), teeth * 2, 0.050, when, 0.5, ink, hue, 0.0);
		hoop(middle, vec3(r * 0.35, 0.0, 0.0), vec3(0.0, r * 0.35, 0.0), 12, 0.035, when + 0.1, 0.4, ink, hue, 0.0);
		for (int i = 0; i < teeth; ++i) {
			float a = i * math::tau / teeth;
			vec3 way = vec3(math::cos(a), math::sin(a), 0.0);
			stick(middle + way * r, middle + way * (r + 0.15), 0.070, 0.050, when + 0.3 + 0.03 * i, 0.2, ink, hue);
			if (i % 2 == 0) { stick(middle + way * r * 0.35, middle + way * r, 0.030, 0.030, when + 0.2, 0.3, ink, hue); }
		}
	}
	void build() override {
		cog(vec3(0.0, 0.0, 0.0), 0.86, 16, born, Ink::SPECTRUM);
		cog(vec3(0.0, 0.0, -0.22), 0.44, 9, born + 0.4, Ink::WHITE);
		light(vec3(0.0, 0.0, -0.3), 0.30, born + 0.9, Ink::WINDOW, 0.0);
	}
}

class Orbits : World {
	Orbits() { turn = 0.80; tilt = 0.30; undone = 2.4; }
	void build() override {
		part(Form::BALL, vec3(0.0, 0.0, 0.0), vec3(0.0, 0.0, 0.0), 0.24, 0.24, born, 0.4, Ink::WHITE, hue);
		for (int i = 0; i < 4; ++i) {
			float a = i * math::pi / 4.0;
			vec3 x = vec3(math::cos(a), 0.0, math::sin(a));
			vec3 y = vec3(math::sin(a) * -0.45, 0.90, math::cos(a) * 0.45);
			hoop(vec3(0.0, 0.0, 0.0), x, y, 32, 0.020, born + 0.2 * i, 0.6, Ink::SPECTRUM, hue + 0.5 * i, 0.0);
			float where = 1.3 + 1.9 * i;
			light(x * math::cos(where) + y * math::sin(where), 0.20, born + 0.6 + 0.2 * i, Ink::WHITE, hue);
		}
	}
}

class Lattice : World {
	Lattice() { turn = 0.45; tilt = 0.55; }
	void build() override {
		for (int i = 0; i < 27; ++i) {
			vec3 at = vec3(i % 3 - 1.0, i / 3 % 3 - 1.0, i / 9 - 1.0) * 0.62;
			float when = born + 0.55 * math::length(at);
			light(at, 0.17, when, i == 13 ? Ink::WHITE : Ink::SPECTRUM, hue + 0.35 * (i % 3));
			if (i % 3 < 2) { stick(at, at + vec3(0.62, 0.0, 0.0), 0.022, 0.022, when + 0.1, 0.4, Ink::SPECTRUM, hue); }
			if (i / 3 % 3 < 2) { stick(at, at + vec3(0.0, 0.62, 0.0), 0.022, 0.022, when + 0.1, 0.4, Ink::SPECTRUM, hue + 0.5); }
			if (i / 9 < 2) { stick(at, at + vec3(0.0, 0.0, 0.62), 0.022, 0.022, when + 0.1, 0.4, Ink::SPECTRUM, hue + 1.0); }
		}
	}
}

// one to a letter, but for the last
array<World> WORLDS = [Flower(), City(), Knot(), Crystals(), Planet(), Clockwork(), Orbits(), Lattice()];
int WORLD = 14;                // floats a world now: where, its three axes with their size, the size, how far its edit has come (or, below 0, how fresh it is from being undone)
array<float> WORLD_NOW;

// ------------------------------------------------------------------ the tree ---

float FIRST_WORLD = 18.0;      // the beat the first of them is born on, and how many until the next
float WORLD_STEP = 3.0;
float CANOPY = 40.3;           // the beat the trunk opens on
float TRUNK_TOP = 15.2;
float world_high(int i) { return 3.7 + 1.5 * i; }
float world_way(int i) { return (i % 2 == 0 ? -1.0 : 1.0) * (1.32 + 0.22 * hash1(i + 590)); }
float world_out(int i) { return 2.20 + 0.20 * math::sin(math::pi * (i + 1.0) / 9.0); }
vec3 toward(float a) { return vec3(math::sin(a), 0.0, 0.0 - math::cos(a)); }

// the beat the tip of the trunk is at a height, and the other way round
array<float> TIP = [15.6, 1.05, 16.3, 1.90, 17.2, 3.30, 19.0, 4.60, 39.0, 14.7, 40.2, 15.2];
float tip_beat(float y) {
	float low = 15.6;
	float high = 40.2;
	for (int i = 0; i < 18; ++i) {
		float mid = (low + high) * 0.5;
		if (track(TIP, mid) < y) { low = mid; } else { high = mid; }
	}
	return low;
}

// how far from the middle a vine is, and on which side, on its way up
vec3 braid(int i, float y) {
	float gather = smooth(1.0, 3.6, y);
	float a = i * math::tau / 9.0 + (y - 1.0) * 1.25;
	float r = (0.34 - 0.017 * (y - 3.0)) * (1.0 + 0.28 * math::sin(a * 2.0 + i * 2.1));
	r = math::max(r, 0.08);
	vec3 in = vec3(math::cos(a) * r, y, math::sin(a) * r);
	float x = i * 1.1 + 0.55 - NAME_MX;
	vec3 out = vec3(x, y, 0.16 * math::sin(y * 4.0 + i));
	return out + (in - out) * gather;
}

void vine_on_letter(int i, float hue) {
	float x = i * 1.1 + 0.55 - NAME_MX;
	float begins = VINES_AT + 1.1 * hash1(i + 510);
	int n = 26;
	vec3 last = vec3(x + 0.1, -0.86, -0.25);
	for (int k = 1; k <= n; ++k) {
		float up = k * 1.0 / n;
		float a = i * 1.7 + up * (11.0 + 3.0 * hash1(i + 520));
		float wide = 0.38 + 0.05 * math::sin(up * 9.0 + i);
		vec3 at = vec3(x + wide * math::cos(a) * (1.0 - 0.6 * up * up), -0.86 + 1.9 * up, 0.30 * math::sin(a) * (1.0 - 0.5 * up * up));
		if (k == n) { at = braid(i, 1.04); }
		float when = begins + (15.6 - begins) * up;
		stick(last, at, 0.030 + 0.010 * up, 0.030 + 0.010 * up, when, (15.6 - begins) / n + 0.03, Ink::VINE, hue);
		vec3 out = math::normalize(vec3(math::cos(a), 0.45, math::sin(a) - 0.4) + any_way());
		if (k % 2 == 1) { stick(at, at + out * 0.10, 0.016, 0.002, when + 0.3, 0.25, Ink::VINE, hue); }
		if (k % 2 == 0) { leaf(at, out, 0.17 + 0.09 * grow_chance(), when + 0.2, hue); }
		if (k % 6 == 3 && at.z < 0.1) { little_flower(at + vec3(0.0, 0.0, -0.05), math::normalize(vec3(math::cos(a) * 0.5, 0.2, -1.0)), 0.15 + 0.05 * grow_chance(), when + 0.7 + 0.9 * grow_chance(), hue + 2.0 * grow_chance()); }
		last = at;
	}
}

// it unrolls from its foot, with a pair of leaves to every joint
void fern(vec3 at, vec3 way, float long, float born, float hue) {
	vec3 last = at;
	vec3 along = way;
	vec3 side = math::normalize(math::cross(way, vec3(0.15, 0.3, 1.0)));
	for (int k = 1; k <= 11; ++k) {
		along = math::normalize(along + vec3(way.x * 0.05, -0.115, 0.0));
		vec3 next = last + along * long / 11.0;
		float when = born + 0.11 * k;
		stick(last, next, 0.026 - 0.0018 * k, 0.024 - 0.0018 * k, when, 0.13, Ink::VINE, hue);
		float reach = long * 0.30 * math::sin(math::pi * (k + 1.0) / 13.0);
		vec3 out = math::normalize(side + along * 0.55);
		vec3 in = math::normalize(along * 0.55 - side);
		stick(next, next + out * reach, 0.036, 0.006, when + 0.12, 0.35, Ink::LEAF, hue);
		stick(next, next + in * reach, 0.036, 0.006, when + 0.12, 0.35, Ink::LEAF, hue);
		last = next;
	}
}

// two thin ones that run round all the others, against their turn, and have the thorns
void tendril(int which) {
	vec3 last = vec3(0.0, 0.0, 0.0);
	for (int k = 0; k < 92; ++k) {
		float y = 2.2 + 0.14 * k;
		float a = which * math::pi - 1.55 * y;
		float r = 0.50 - 0.010 * y + 0.06 * math::sin(y * 3.1 + which * 2.0);
		vec3 at = vec3(math::cos(a) * r, y, math::sin(a) * r);
		float when = tip_beat(y) + 0.9;
		if (k > 0) { stick(last, at, 0.036, 0.036, when, 0.12, Ink::VINE, which * 2.6 + 0.25 * y); }
		if (k % 2 == 0) { stick(at, at + math::normalize(vec3(at.x, 0.07, at.z)) * 0.15, 0.024, 0.002, when + 0.3, 0.3, Ink::THORN, 0.0); }
		if (k % 7 == 3) { leaf(at, math::normalize(vec3(at.x, 0.2, at.z)), 0.30, when + 0.3, which * 2.6); }
		last = at;
	}
}

// one that leaves a bough: up and outward, then over with its own weight, leaves all along it and mostly a flower at its end
void limb(vec3 at, vec3 way, float long, float thick, float born, float hue) {
	vec3 last = at;
	vec3 along = way;
	for (int k = 1; k <= 4; ++k) {
		along = math::normalize(along + any_way() * 0.7 + vec3(0.0, -0.10 * k, 0.0));
		vec3 next = last + along * long * 0.25;
		float when = born + 0.09 * k;
		stick(last, next, thick * (1.15 - 0.2 * k), thick * (0.95 - 0.2 * k), when, 0.12, Ink::VINE, hue);
		for (int l = 0; l < 3; ++l) { leaf(last + (next - last) * (0.4 + 0.3 * l), math::normalize(along * 0.6 + any_way() * 1.9), 0.27 + 0.30 * grow_chance(), when + 0.15 + 0.35 * grow_chance(), hue); }
		last = next;
	}
	if (grow_chance() < 0.42) { little_flower(last, math::normalize(along + vec3(0.0, 0.0, -1.1)), 0.26 + 0.30 * grow_chance(), born + 0.7 + 0.7 * grow_chance(), hue + 2.4 * grow_chance()); }
	else if (grow_chance() < 0.45) { light(last, 0.24, born + 0.7, Ink::WINDOW, 0.0); }
}

// a vine at the top of the trunk: it winds out over the others and carries its part of the canopy
void bough(int i, vec3 from, float hue) {
	float way = (i - 4) / 4.0;
	vec3 to = vec3(way * 8.4, TRUNK_TOP + 8.3 - 5.8 * way * way, 3.0 * (hash1(i + 660) - 0.45));
	int steps = math::abs(way) < 0.6 ? 15 : 12;
	vec3 last = from;
	for (int k = 1; k <= steps; ++k) {
		float s = 1.0 * k / steps;
		vec3 at = from + (to - from) * s + vec3(0.30 * math::sin(s * 8.0 + i * 2.1), math::sin(s * math::pi) * (1.3 - 1.7 * math::abs(way)) + 0.28 * math::sin(s * 11.0 + i * 1.7), 0.40 * math::sin(s * 9.0 + i)) * math::min(1.0, s * 3.0);
		float when = CANOPY + 1.14 * s;
		stick(last, at, 0.135 - 0.096 * s, 0.127 - 0.096 * s, when, 0.12, Ink::VINE, hue);
		last = at;
		if (k < 4) { continue; }
		// few near the trunk, where the boughs are to be seen, and wild shoots at the outside
		for (int j = 0; j < (k < 7 ? 1 : 2); ++j) { limb(at, math::normalize(any_way() * 1.5 + vec3(way * 0.35, 0.40, -0.05)), 1.0 + 1.3 * grow_chance(), 0.050, when + 0.05, hue); }
		if (k > 6 && k % 2 == 0) { limb(at, math::normalize(any_way() * 0.8 + vec3(way * 0.9, 0.75, -0.10)), 2.4 + 1.2 * grow_chance(), 0.062, when + 0.10, hue); }
		if (k % 4 == i % 4) {
			// what hangs down from it
			vec3 low = at;
			for (int l = 1; l <= 5; ++l) {
				vec3 next = low + vec3(0.16 * math::sin(l * 1.3 + i), -0.26 - 0.10 * grow_chance(), -0.04);
				stick(low, next, 0.024, 0.021, when + 0.25 + 0.10 * l, 0.12, Ink::VINE, hue);
				leaf(next, math::normalize(vec3(l % 2 == 0 ? 0.8 : -0.8, -0.35, -0.3)), 0.26 + 0.12 * grow_chance(), when + 0.35 + 0.10 * l, hue);
				low = next;
			}
		}
	}
}

void bake_growth() {
	GROWTH = [];
	GROW_SEED = 0;
	bake_labels();
	WORLD_NOW.resize(WORLDS.size() * WORLD);
	for (int i = 0; i < 9; ++i) {
		float hue = (i * 1.1 + 0.55) * 24.0 * 0.0245;
		vine_on_letter(i, hue);
		// up and round the others
		float forks_at = world_high(i) - 1.10;
		vec3 fork = braid(i, forks_at);
		vec3 last = braid(i, 1.04);
		int n = math::itrunc((TRUNK_TOP - 1.04) / 0.20);
		for (int k = 1; k <= n; ++k) {
			float y = 1.04 + (TRUNK_TOP - 1.04) * k / n;
			vec3 at = braid(i, y);
			float when = tip_beat(y - 0.2) + 0.40 * hash1(i + 530);
			float thick = 0.045 + 0.085 * smooth(1.0, 4.0, y) - 0.050 * smooth(5.0, 14.0, y);
			stick(last, at, thick, thick, when, tip_beat(y) - tip_beat(y - 0.2) + 0.05, Ink::VINE, hue);
			vec3 out = math::normalize(vec3(at.x, 0.12, at.z) + any_way() * 0.8);
			if (k % 3 == i % 3) { leaf(at, out, 0.24 + 0.16 * grow_chance(), when + 0.25, hue); }
			if (k % 4 == i % 4) { stick(at, at + math::normalize(vec3(at.x, 0.05, at.z)) * 0.19, 0.028, 0.002, when + 0.6, 0.3, Ink::THORN, hue); }
			if (k % 9 == i) { little_flower(at + out * 0.12, out, 0.18 + 0.10 * grow_chance(), when + 0.7, hue + 2.0 * grow_chance()); }
			last = at;
		}
		// and out, to what it carries
		bough(i, last, hue);
		if (i == WORLDS.size()) { break; }
		World& w = WORLDS[i];
		w.born = FIRST_WORLD + WORLD_STEP * i;
		w.hue = hue;
		w.faces = world_way(i) * 0.3;
		w.home = toward(world_way(i)) * world_out(i) + vec3(0.0, world_high(i), 0.0);
		vec3 to = w.home + vec3(0.0, -0.75, 0.0);
		vec3 from = fork;
		last = from;
		float begins = w.born - 1.0;
		for (int k = 1; k <= 10; ++k) {
			float s = k / 10.0;
			vec3 at = from + (to - from) * s + vec3(0.0, math::sin(s * math::pi) * -0.35, 0.0) + toward(world_way(i) + 1.57) * 0.18 * math::sin(s * 5.0);
			stick(last, at, 0.085 - 0.002 * k, 0.083 - 0.002 * k, begins + 0.09 * k, 0.11, Ink::VINE, hue);
			if (k % 2 == 0) {
				// twigs, with lights at their ends
				vec3 way = math::normalize(any_way() * 1.6 + vec3(0.0, 0.5, 0.0) + toward(world_way(i)) * 0.5);
				vec3 a = at;
				for (int j = 0; j < 4; ++j) {
					way = math::normalize(way + any_way() * 0.7);
					vec3 c = a + way * 0.30;
					stick(a, c, 0.040 - 0.008 * j, 0.032 - 0.008 * j, begins + 0.4 + 0.09 * k + 0.12 * j, 0.14, Ink::VINE, hue);
					leaf(c, math::normalize(way + any_way() * 1.5), 0.24 + 0.12 * grow_chance(), begins + 0.7 + 0.09 * k + 0.12 * j, hue);
					a = c;
				}
				if (k == 6) { little_flower(a, math::normalize(way), 0.26, w.born + 0.8, hue + 2.6); } else { light(a, 0.16, w.born + 0.6, Ink::SPECTRUM, hue + 0.8); }
			}
			last = at;
		}
		{
			for (int k = 0; k < 9; ++k) {
				vec3 way = math::normalize(any_way() + vec3(0.0, 0.12, 0.0));
				vec3 at = from + (to - from) * (0.10 + 0.55 * grow_chance()) + way * (0.30 + 0.45 * grow_chance());
				leaf(at, way, 0.30 + 0.20 * grow_chance(), w.born + 0.3 + 0.08 * k, hue);
				if (k % 5 == 2) { little_flower(at + way * 0.2, way, 0.24, w.born + 1.2 + 0.05 * k, hue + 2.0 * grow_chance()); }
			}
		}
		GROW_WORLD = i;
		w.build();
		GROW_WORLD = -1;
	}
	for (int i = 0; i < 2; ++i) { tendril(i); }
	for (int i = 0; i < 13; ++i) {
		// at the foot of the trunk, and wherever there is room between the branches
		float y = i < 3 ? 1.7 + 0.35 * i : 3.4 + 1.12 * (i - 3);
		float side = i % 2 == 0 ? 1.0 : -1.0;
		fern(vec3(side * 0.25, y, -0.22), math::normalize(vec3(side, 0.95, -0.35 - 0.3 * hash1(i + 670))), 1.25 + 0.5 * hash1(i + 680), tip_beat(y) + 0.8, 0.8 * i);
	}
	// what drifts in the air we rise through
	for (int i = 0; i < 260; ++i) {
		float y = i < 210 ? 1.4 + 15.6 * hash1(i + 600) : 17.0 + 5.0 * hash1(i + 600);
		vec3 at = toward(6.2832 * hash1(i + 980)) * (0.8 + 3.6 * hash1(i + 1360)) + vec3(0.0, y, 0.0);
		light(at, 0.030 + 0.045 * hash1(i + 1740), tip_beat(y) - 1.6 + (i < 210 ? 0.0 : 1.5), i % 3 == 0 ? Ink::WINDOW : Ink::SPECTRUM, 6.28 * hash1(i + 2120));
	}
	// over the air: lines while we are fast, and the slower we are the more they are points, and then they are stars
	for (int i = 0; i < 260; ++i) {
		float y = 27.0 + 33.0 * hash1(i + 2500);
		float slow = smooth(41.0, 54.0, y);
		float a = 6.2832 * hash1(i + 2800);
		if (y > 50.0) { a = (i % 2 == 0 ? 1.57 : -1.57) + 0.9 * (hash1(i + 2800) - 0.5); }
		vec3 at = toward(a) * (1.1 + 1.6 * slow + 4.2 * hash1(i + 3100)) + vec3(0.0, y, 0.0);
		float thin = 0.016 + 0.014 * hash1(i + 3400);
		part(Form::LIGHT, at, at + vec3(0.0, 0.02 + (2.2 + 2.6 * hash1(i + 3700)) * (1.0 - slow), 0.0), thin, thin, 41.0, 0.6, i % 4 == 0 ? Ink::SPECTRUM : Ink::WHITE, 1.4 + 1.1 * hash1(i + 4000));
	}
}

// ------------------------------------------------------------- on the screen ---

int SEEN = 11;                 // floats a part on the screen: two ends with their thickness, colour, how far, form
array<float> GR_DRAW;
array<int> GR_ORDER;

// a sixteenth of it, projected and lit
array<float> growth_part(int part) {
	array<float> result;
	int all = GROWTH.size() / GROWN;
	result.resize((all / 16 + 1) * SEEN);
	int n = 0;
	float b = GR_B;
	float ax = EYE[0]; float ay = EYE[1]; float az = EYE[2];
	float bx = EYE[3]; float by = EYE[4]; float bz = EYE[5];
	float cx = EYE[6]; float cy = EYE[7]; float cz = EYE[8];
	float f2 = EYE_F * EYE_F;
	float turn = NM_T * 0.35;
	int art_w = NAME_ART.size() / ART_H;
	for (int i = all * part / 16; i < all * (part + 1) / 16; ++i) {
		int o = i * GROWN;
		float age = b - GROWTH[o + 8];
		if (age <= 0.0) { continue; }
		float g = age / GROWTH[o + 9];
		g = g > 1.0 ? 1.0 : g;
		float x0 = GROWTH[o]; float y0 = GROWTH[o + 1]; float z0 = GROWTH[o + 2];
		float x1 = x0 + (GROWTH[o + 3] - x0) * g;
		float y1 = y0 + (GROWTH[o + 4] - y0) * g;
		float z1 = z0 + (GROWTH[o + 5] - z0) * g;
		float r0 = GROWTH[o + 6];
		float r1 = GROWTH[o + 7];
		int form = cast<int>(GROWTH[o + 10]);
		int world = cast<int>(GROWTH[o + 13]);
		float high = y0;
		float edit = 0.0;
		float fresh = 0.0;
		if (world >= 0) {
			int m = world * WORLD;
			if (WORLD_NOW[m + 13] > 0.0) {
				edit = (WORLD_NOW[m + 13] - math::sqrt(x1 * x1 + y1 * y1)) * 5.0;
				fresh = edit < 0.0 ? 0.0 : falloff(edit * 0.7);
				edit = clamp01(edit);
			} else {
				fresh = 0.0 - WORLD_NOW[m + 13];
			}
			float xw = WORLD_NOW[m] + x0 * WORLD_NOW[m + 3] + y0 * WORLD_NOW[m + 6] + z0 * WORLD_NOW[m + 9];
			float yw = WORLD_NOW[m + 1] + x0 * WORLD_NOW[m + 4] + y0 * WORLD_NOW[m + 7] + z0 * WORLD_NOW[m + 10];
			float zw = WORLD_NOW[m + 2] + x0 * WORLD_NOW[m + 5] + y0 * WORLD_NOW[m + 8] + z0 * WORLD_NOW[m + 11];
			float xe = WORLD_NOW[m] + x1 * WORLD_NOW[m + 3] + y1 * WORLD_NOW[m + 6] + z1 * WORLD_NOW[m + 9];
			float ye = WORLD_NOW[m + 1] + x1 * WORLD_NOW[m + 4] + y1 * WORLD_NOW[m + 7] + z1 * WORLD_NOW[m + 10];
			float ze = WORLD_NOW[m + 2] + x1 * WORLD_NOW[m + 5] + y1 * WORLD_NOW[m + 8] + z1 * WORLD_NOW[m + 11];
			x0 = xw; y0 = yw; z0 = zw;
			x1 = xe; y1 = ye; z1 = ze;
			r0 *= WORLD_NOW[m + 12];
			r1 *= WORLD_NOW[m + 12];
			high = WORLD_NOW[m + 1];
		} else if (z0 > 0.02 && y0 < 1.0 && y0 > -0.9) {
			// behind the word: what a letter covers is not there
			float s = EYE_Z / (EYE_Z - z0);
			int gx = cast<int>((EYE_X + (x0 - EYE_X) * s + NAME_MX) * 24.0);
			int gy = cast<int>((1.9 - NAME_MY - EYE_Y - (y0 - EYE_Y) * s) * 24.0);
			if (gx >= 0 && gx < art_w && gy >= 0 && gy < 53 && NAME_ART[gy * art_w + gx] < 0.0) { continue; }
		}
		x0 -= EYE_X; y0 -= EYE_Y; z0 -= EYE_Z;
		x1 -= EYE_X; y1 -= EYE_Y; z1 -= EYE_Z;
		float d0 = (cx * x0 + cy * y0 + cz * z0) / f2;
		float d1 = (cx * x1 + cy * y1 + cz * z1) / f2;
		if (d0 < 0.15 || d1 < 0.15) { continue; }
		// its colour, and the light that goes up through it with the beat
		int ink = cast<int>(GROWTH[o + 11]);
		float hue = GROWTH[o + 12] + turn + 2.6 * edit;
		float own = GROWTH[o + 14];
		float run = b * 0.5 - high * 0.13 + 16.0;
		run -= cast<int>(run);
		run = falloff((run < 0.5 ? run : 1.0 - run) * 14.0);
		float young = falloff(age * 1.6) + fresh;
		float pr = 0.58 + 0.50 * math::cos(hue);
		float pg = 0.42 + 0.40 * math::cos(hue + 2.1);
		float pb = 0.58 + 0.50 * math::cos(hue + 4.2);
		float r = 0.0;
		float gg = 0.0;
		float bb = 0.0;
		if (ink == 0) {
			// green at the word, and more and more of its letter's colour above it
			float c = (high - 0.6) * 0.30;
			c = c < 0.10 ? 0.10 : (c > 0.85 ? 0.85 : c);
			float k = 0.50 + 1.2 * run + 1.6 * young;
			r = (0.10 + (pr - 0.10) * c) * k;
			gg = (0.42 + (pg - 0.42) * c) * k;
			bb = (0.16 + (pb - 0.16) * c) * k;
		} else if (ink == 1) {
			float k = 0.36 + 0.60 * own + 0.4 * run + 0.9 * young;
			if (world < 0 && high > TRUNK_TOP) {
				// the crown is dark inside and light toward us and the sky
				float lit = 0.72 + (5.4 - d0) * 0.26 + (high - TRUNK_TOP - 2.5) * 0.08;
				k *= lit < 0.28 ? 0.28 : (lit > 1.5 ? 1.5 : lit);
			}
			r = (0.10 + 0.20 * pr) * k;
			gg = (0.62 + 0.10 * pg) * k;
			bb = (0.14 + 0.24 * pb) * k;
			r0 *= 0.4 + 0.6 * g;
			r1 *= 0.4 + 0.6 * g;
		} else if (ink == 2) {
			float k = 0.62 + 0.40 * own + 0.4 * run + 0.9 * young;
			r = (0.34 + 0.80 * pr) * k;
			gg = (0.05 + 0.52 * pg) * k;
			bb = (0.24 + 0.74 * pb) * k;
		} else if (ink == 3) {
			float k = 0.72 + 0.8 * run + 1.5 * young;
			r = pr * pr * 1.25 * k;
			gg = pg * pg * 1.55 * k;
			bb = pb * pb * 1.25 * k;
		} else if (ink == 4) {
			float k = 0.80 + 0.6 * run + 1.5 * young;
			r = (0.75 + 0.35 * pr) * k;
			gg = (0.78 + 0.25 * pg) * k;
			bb = (0.85 + 0.35 * pb) * k;
		} else if (ink == 5) {
			float k = 1.10 + 0.9 * run + 1.6 * young;
			r = 1.35 * k;
			gg = 0.80 * k;
			bb = 0.30 * k;
		} else if (ink == 7) {
			float k = 0.85 + 0.5 * run + young;
			r = 0.95 * k;
			gg = 0.62 * k;
			bb = 0.52 * k;
		} else {
			float k = 0.45 + 0.35 * own + 1.2 * young;
			r = (0.05 + 0.10 * pr) * k;
			gg = (0.13 + 0.12 * pg) * k;
			bb = (0.34 + 0.20 * pb) * k;
		}
		// what is far is fainter, and what is all but at the eye is not there yet
		float air = GR_LIGHT / (1.0 + d0 * d0 * 0.0007);
		float close = (d0 - 0.15) * 2.2;
		air *= close < 1.0 ? close : 1.0;
		if (ink == 0) {
			float tip = 0.25 + 0.75 * (age - GROWTH[o + 9]) * 1.4;
			r1 *= tip < 0.25 ? 0.25 : (tip > 1.0 ? 1.0 : tip);
			tip = 0.25 + 0.75 * age * 1.4;
			r0 *= tip > 1.0 ? 1.0 : tip;
		} else if (world < 0 && ink != 3) {
			// leaves and flowers that have become too small to be any are left out, one after another
			float room = r0 > r1 ? r0 : r1;
			room = (room / d0 * 60.0 - own) * 3.0 + 0.4;
			if (room <= 0.0) { continue; }
			room = room > 1.0 ? 1.0 : room;
			r0 *= room;
			r1 *= room;
		}
		if (form == 1) { r0 *= g; r1 *= g; }
		if (form == 2) { r0 *= g * (2.0 - g); r1 = r0; }
		float u0 = (ax * x0 + ay * y0 + az * z0) / d0;
		float v0 = (bx * x0 + by * y0 + bz * z0) / d0;
		float u1 = (ax * x1 + ay * y1 + az * z1) / d1;
		float v1 = (bx * x1 + by * y1 + bz * z1) / d1;
		r0 /= d0;
		r1 /= d1;
		// what no part of the picture shows nobody has to sort or paint
		float wide = (r0 > r1 ? r0 : r1) + 0.1;
		if ((v0 > v1 ? v0 : v1) + wide < -1.0 || (v0 < v1 ? v0 : v1) - wide > 1.0) { continue; }
		if ((u0 > u1 ? u0 : u1) + wide < 0.0 - WIDE || (u0 < u1 ? u0 : u1) - wide > WIDE) { continue; }
		result[n] = u0;
		result[n + 1] = v0;
		result[n + 2] = r0;
		result[n + 3] = u1;
		result[n + 4] = v1;
		result[n + 5] = r1;
		result[n + 6] = r * air;
		result[n + 7] = gg * air;
		result[n + 8] = bb * air;
		result[n + 9] = d0;
		result[n + 10] = form;
		n += SEEN;
	}
	result.resize(n);
	return result;
}

// where every world is now, and how it is turned
void turn_worlds(float b) {
	for (int i = 0; i < WORLDS.size(); ++i) {
		const World& w = WORLDS[i];
		float age = b - w.born;
		float edit = w.edited > 0.0 && age > w.edited ? (age - w.edited) * 1.1 : 0.0;
		if (w.undone > 0.0 && age > w.undone) {
			// back to the beat its snapshot was taken on, and on from there
			float back = smooth(0.0, 1.1, age - w.undone);
			edit = 0.0 - 0.8 * falloff((age - w.undone) * 1.6);
			age = age - w.undone < 1.1 ? mixf(w.undone, 0.3, back) : 0.3 + age - w.undone - 1.1;
		}
		float spin = w.turn * age + 0.5 * falloff(math::max(0.0, age) * 1.2);
		float s = w.size * (1.0 + 0.08 * falloff(fract(b) * 4.0));
		// it faces the way its branch goes; x is to its side, y up, z back to the trunk
		vec3 z = toward(w.faces) * -1.0;
		vec3 x = math::normalize(math::cross(vec3(0.0, 1.0, 0.0), z));
		vec3 y = vec3(0.0, 1.0, 0.0) * math::cos(w.tilt) - z * math::sin(w.tilt);
		z = z * math::cos(w.tilt) + vec3(0.0, 1.0, 0.0) * math::sin(w.tilt);
		vec3 a = x;
		vec3 c = y;
		vec3 e = z;
		if (w.wheel) {
			a = x * math::cos(spin) + y * math::sin(spin);
			c = y * math::cos(spin) - x * math::sin(spin);
		} else {
			a = x * math::cos(spin) + z * math::sin(spin);
			e = z * math::cos(spin) - x * math::sin(spin);
		}
		int o = i * WORLD;
		array<float> now = [w.home.x, w.home.y, w.home.z, a.x * s, a.y * s, a.z * s, c.x * s, c.y * s, c.z * s, e.x * s, e.y * s, e.z * s, s, edit];
		for (int k = 0; k < WORLD; ++k) { WORLD_NOW[o + k] = now[k]; }
	}
}

void growth_prepare(float b) {
	GR_B = b;
	turn_worlds(b);
	GR_DRAW = [];
	auto parts = parallel_transform(TREE_PARTS, growth_part);
	for (const auto& p : parts) { GR_DRAW.append(p); }
	far_first(GR_DRAW, SEEN, GR_ORDER);
}

void growth_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float py = 2.0 / h;
	float top = 1.0 - row * 3 * py;
	float bottom = top - 3.0 * py;
	int count = GR_ORDER.size();
	float half = w * 0.5;
	if (AIR > 0.0 && AIR_V > -2.2) {
		// the air lies round the world like a skin: under its edge blue, at its edge a bright line, over it soon nothing. The
		// world is large: its edge is hardly bent
		float round = 12.0;
		for (int k = 0; k < 3; ++k) {
			float y = top - (k + 0.5) * py - AIR_V + round;
			for (int x = 0; x < w; ++x) {
				float u = (x + 0.5 - half) * px;
				float d = math::sqrt(u * u + y * y) - round;
				float over = d > 0.0 ? falloff(d * 4.5) : 1.0;
				float in = d > 0.0 ? 0.0 : falloff(0.0 - d * 0.9);
				float skin = falloff((d > 0.0 ? d * 20.0 : d * -13.0)) * AIR;
				float dawn = falloff((u - 0.7) * (u - 0.7) * 2.0);
				int at = (k * w + x) * 3;
				s[at] += (0.04 * over + 0.05 * in + (0.75 + 0.9 * dawn) * skin) * AIR;
				s[at + 1] += (0.12 * over + 0.16 * in + 0.95 * skin) * AIR;
				s[at + 2] += (0.26 * over + 0.34 * in + (1.25 - 0.5 * dawn) * skin) * AIR;
			}
		}
	}
	for (int q = 0; q < count; ++q) {
		int o = GR_ORDER[q];
		float v0 = GR_DRAW[o + 1];
		float r0 = GR_DRAW[o + 2];
		float v1 = GR_DRAW[o + 4];
		float r1 = GR_DRAW[o + 5];
		float hi = v0 + r0 > v1 + r1 ? v0 + r0 : v1 + r1;
		float lo = v0 - r0 < v1 - r1 ? v0 - r0 : v1 - r1;
		if (lo - py > top || hi + py < bottom) { continue; }
		float u0 = GR_DRAW[o];
		float u1 = GR_DRAW[o + 3];
		float right = u0 + r0 > u1 + r1 ? u0 + r0 : u1 + r1;
		float left = u0 - r0 < u1 - r1 ? u0 - r0 : u1 - r1;
		int x0 = cast<int>((left - px) / px + half);
		int x1 = cast<int>((right + px) / px + half) + 1;
		x0 = x0 < 0 ? 0 : x0;
		x1 = x1 > w ? w : x1;
		if (x0 >= x1) { continue; }
		float du = u1 - u0;
		float dv = v1 - v0;
		float len2 = du * du + dv * dv;
		float il = len2 > 0.0000001 ? 1.0 / len2 : 0.0;
		float cr = GR_DRAW[o + 6];
		float cg = GR_DRAW[o + 7];
		float cb = GR_DRAW[o + 8];
		int form = cast<int>(GR_DRAW[o + 10]);
		for (int k = 0; k < 3; ++k) {
			float b = top - (k + 0.5) * py - v0;
			int at = (k * w + x0) * 3;
			for (int x = x0; x < x1; ++x) {
				float a = (x + 0.5 - half) * px - u0;
				float along = (a * du + b * dv) * il;
				along = along < 0.0 ? 0.0 : (along > 1.0 ? 1.0 : along);
				float ox = a - du * along;
				float oy = b - dv * along;
				float r = r0 + (r1 - r0) * along;
				float d = math::sqrt(ox * ox + oy * oy);
				if (form == 1) {
					// a light: it adds, and is gone at its edge
					float e = 1.0 - d / (r + py * 0.5);
					if (e > 0.0) {
						e = e * e * (r > py * 0.5 ? 1.0 : r / (py * 0.5));
						s[at] += cr * e;
						s[at + 1] += cg * e;
						s[at + 2] += cb * e;
					}
				} else {
					float cover = (r - d) / py + 0.5;
					float most = r * 2.2 / py;
					cover = cover > 1.0 ? 1.0 : cover;
					cover = cover > most ? most : cover;
					if (cover > 0.0) {
						// round: brightest where it faces the light over our left shoulder
						float lit = 1.0;
						if (r > py) {
							lit = 0.45 + 0.75 * (0.0 - ox * 0.55 + oy * 0.83 + r) / (2.0 * r);
							if (form == 2) {
								// a ball has bands, and a dark side
								float dark = (oy * 0.83 - ox * 0.55) / r + 0.35;
								dark = dark < 0.0 ? 0.04 : (dark > 1.0 ? 1.0 : 0.04 + dark);
								lit = dark * (0.85 + 0.25 * math::sin(oy / r * 11.0 + ox / r * 2.0));
							}
						}
						s[at] += (cr * lit - s[at]) * cover;
						s[at + 1] += (cg * lit - s[at + 1]) * cover;
						s[at + 2] += (cb * lit - s[at + 2]) * cover;
					}
				}
				at += 3;
			}
		}
	}
	sprites_strip(s, false);
	labels_strip(s);
}

// ---------------------------------------------------------------- the camera ---

// straight up, as close as it was to the word; the rest is no more than a breath
array<float> GC_FAR = [11.0, 5.4, 14.0, 5.0, 18.0, 5.0, 40.0, 5.2, 44.0, 5.6, 52.0, 5.7];
array<float> GC_LOOK = [11.0, 0.05, 14.5, 0.12, 15.5, 0.45, 16.5, 1.10, 17.5, 1.90, 18.5, 2.62, 21.0, 3.95, 39.0, 12.95, 40.0, 13.5, 41.0, 14.2, 42.0, 15.4, 43.0, 17.4, 43.5, 19.0, 44.0, 21.6, 44.5, 26.0, 45.0, 32.0, 45.5, 38.0, 46.0, 43.4, 46.6, 48.6, 47.3, 52.6, 48.2, 55.4, 49.2, 56.8, 50.5, 57.7, 60.0, 60.0];

array<float> growth_eye(float b) {
	float a = 0.16 * math::sin(b * 0.42) * (1.0 - smooth(41.0, 44.0, b));
	float far = track(GC_FAR, b);
	float y = track(GC_LOOK, b);
	return [math::sin(a) * far, y - 0.45 * smooth(14.0, 18.0, b), 0.0 - math::cos(a) * far, 0.0, y, 0.0];
}

// Over what a branch carries stands something the language has, and only its name: there is little time to read. The names
// are light like all the rest, so they ride with the tree and not from cell to cell
array<string> LABELS = ["hot reload", "serialization", "coroutines", "typesafe", "signals", "deterministic", "rollback", "parallel"];
float LABEL_SPEED = 16.0;      // letters a beat
float LABEL_OVER = 1.12;       // over the middle of what is there
float LABEL_TALL = 0.56;       // of a letter's unit
float LABEL_SLIM = 0.80;       // as wide as this of what the pen draws
int LABEL_H = 61;              // its dots from 1.9 over the line it stands on to the end of a tail
string LABEL_TEXT;
array<float> LABEL_PEN;        // where each letter of that begins, and where the last one ends
array<float> LABEL_ART;        // one after the other ...
array<int> LABEL_FROM;         // ... each from here ...
array<int> LABEL_WIDE;         // ... and so many dots wide
array<float> LABEL_NOW;        // each: where it begins, its baseline, its size, how many dots of it are there, and how plain

// a console gives every letter the same room; here a thin one takes less, from this far into its cell to that
array<float> letter_room(char c) {
	switch (c) {
		case 'i': return [0.34, 0.78];
		case 'l': return [0.34, 0.78];
		case 'r': return [0.12, 0.92];
		case 's': return [0.16, 0.94];
		case 't': return [0.04, 0.96];
		case 'f': return [0.04, 0.94];
		case ' ': return [0.0, 0.6];
		default: return [0.0, 1.1];
	}
}

array<float> label_line(int row) {
	int w = cast<int>(LABEL_PEN.back() * ART_DOTS);
	array<float> result;
	result.resize(w, 1.0);
	float y = 1.9 - (row + 0.5) / ART_DOTS;
	for (int j = 0; j < LABEL_TEXT.size(); ++j) {
		if (LABEL_TEXT[j] == ' ') { continue; }
		int from = math::max(0, cast<int>((LABEL_PEN[j] - 0.4) * ART_DOTS));
		int to = math::min(w, cast<int>((LABEL_PEN[j + 1] + 0.4) * ART_DOTS));
		float into = letter_room(LABEL_TEXT[j])[0] - LABEL_PEN[j];
		for (int i = from; i < to; ++i) {
			result[i] = math::min(result[i], pen_distance(LABEL_TEXT[j], (i + 0.5) / ART_DOTS + into, y) - 0.095);
		}
	}
	return result;
}

void bake_labels() {
	LABEL_ART = [];
	LABEL_FROM = [];
	LABEL_WIDE = [];
	LABEL_NOW.resize(LABELS.size() * 5);
	for (const string& text : LABELS) {
		LABEL_FROM.push(LABEL_ART.size());
		LABEL_TEXT = text;
		LABEL_PEN = [0.0];
		for (int j = 0; j < text.size(); ++j) {
			auto room = letter_room(text[j]);
			LABEL_PEN.push(LABEL_PEN[j] + room[1] - room[0] + 0.06);
		}
		array<int> rows;
		for (int y = 0; y < LABEL_H; ++y) { rows.push(y); }
		for (const auto& line : parallel_transform(rows, label_line)) { LABEL_ART.append(line); }
		LABEL_WIDE.push((LABEL_ART.size() - LABEL_FROM.back()) / LABEL_H);
	}
}

void set_labels(float b) {
	float px = 1.5 / (ROWS * 3);
	float py = 2.0 / (ROWS * 3);
	float edge = COLS * px - 3.0 * px;
	for (int i = 0; i < LABELS.size(); ++i) {
		const World& w = WORLDS[i];
		int o = i * 5;
		auto p = see(w.home.x, w.home.y + LABEL_OVER, w.home.z);
		LABEL_NOW[o + 3] = p[2] > 0.0 ? (b - w.born - 0.1) * LABEL_SPEED * LABEL_WIDE[i] / LABELS[i].size() : 0.0;
		// never so small that a letter closes up, never wider than its side of the tree, and clear of the trunk
		float trunk = 0.42 * p[2];
		float unit = LABEL_WIDE[i] * LABEL_SLIM / ART_DOTS;
		float size = math::min(math::max(p[2] * LABEL_TALL, py * 6.6), (edge - trunk) / unit);
		float wide = unit * size;
		float begins = p[0] - wide * 0.5;
		LABEL_NOW[o] = i % 2 == 0 ? math::max(math::min(begins, 0.0 - trunk - wide), 0.0 - edge) : math::min(math::max(begins, trunk), edge - wide);
		LABEL_NOW[o + 1] = p[1];
		LABEL_NOW[o + 2] = size;
		// two to read at a time: as the next but one comes, it goes
		LABEL_NOW[o + 4] = 1.0 - smooth(5.2, 7.0, b - w.born);
	}
}

void labels_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float py = 2.0 / h;
	float top = 1.0 - row * 3 * py;
	float half = w * 0.5;
	for (int i = 0; i < LABEL_FROM.size(); ++i) {
		float there = LABEL_NOW[i * 5 + 3];
		float plain = LABEL_NOW[i * 5 + 4];
		float size = LABEL_NOW[i * 5 + 2];
		float base = LABEL_NOW[i * 5 + 1];
		if (there <= 0.0 || plain <= 0.0 || top < base - 0.65 * size || top - 3.0 * py > base + 1.9 * size) { continue; }
		float begins = LABEL_NOW[i * 5];
		int art_w = LABEL_WIDE[i];
		float step = px * ART_DOTS / (size * LABEL_SLIM);
		int x0 = math::max(0, cast<int>(begins / px + half));
		int x1 = math::min(w, cast<int>(x0 + art_w / step) + 1);
		float sharp = size / py;
		for (int k = 0; k < 3; ++k) {
			float gy = (1.9 - (top - (k + 0.5) * py - base) / size) * ART_DOTS;
			if (gy < 0.0 || gy >= LABEL_H) { continue; }
			int line = LABEL_FROM[i] + cast<int>(gy) * art_w;
			int at = (k * w + x0) * 3;
			float gx = ((x0 + 0.5 - half) * px - begins) * ART_DOTS / (size * LABEL_SLIM);
			for (int x = x0; x < x1; ++x) {
				float typed = there - gx;
				if (typed <= 0.0) { break; }
				if (gx >= 0.0 && gx < art_w) {
					float d = LABEL_ART[line + cast<int>(gx)];
					float dim = d < 0.0 ? 1.0 : 1.0 - d * 2.6;
					if (dim > 0.0) {
						// what is behind it steps back
						dim = 1.0 - 0.72 * dim * plain;
						float cover = 0.5 - d * sharp;
						cover = cover < 0.0 ? 0.0 : (cover > 1.0 ? plain : cover * plain);
						float hot = 1.0 + 1.6 * falloff(typed * 0.015);
						s[at] = s[at] * dim * (1.0 - cover) + 2.10 * hot * cover;
						s[at + 1] = s[at + 1] * dim * (1.0 - cover) + 2.02 * hot * cover;
						s[at + 2] = s[at + 2] * dim * (1.0 - cover) + 1.86 * cover;
					}
				}
				gx += step;
				at += 3;
			}
		}
	}
}

// all of it at a beat
void grown(float b) {
	auto e = growth_eye(b);
	// its colours turn slower than the beats while there is something to read
	NM_T = (b < 44.0 ? 16.0 + (b - 16.0) / 1.4 : b - 8.0) * BEAT;
	NM_BEAT = falloff(fract(b) * 3.0) * (1.0 - 0.6 * smooth(16.0, 18.0, b) - 0.4 * smooth(42.0, 45.0, b));
	NM_RING = -1.0;
	NM_RAYS = 0.0;
	NM_WAVE = -2.0 + (b - 16.0) * 2.5;
	NM_FACE = 0.62;
	NM_FLOOR = 1.0 - smooth(15.5, 18.5, b);
	NM_DEEP = smooth(16.0, 20.0, b);
	NM_SKY = 1.0 - 0.6 * smooth(42.0, 44.5, b) + 0.35 * smooth(46.0, 49.0, b);
	NM_STARS = 1.0 - 0.8 * smooth(30.0, 42.0, b) + 1.0 * smooth(45.6, 48.5, b);
	AIR = smooth(35.0, 43.0, b);
	// over the highest flower
	AIR_V = (36.0 - e[4]) * 0.082;
	NM_BEAM = 1.5 * (1.0 - smooth(16.0, 20.0, b));
	FIG_GAIN = 0.0;
	look(e[0], e[1], e[2], e[3], e[4], e[5], 0.10 * math::sin(b * 0.4) * (1.0 - smooth(13.0, 17.0, b)) + 0.011 * (b - 44.0) * smooth(45.0, 49.0, b), 1.15);
	EXPOSURE = 1.35;
	SATURATION = 1.2;
	GLOW = 0.45;
	KNEE = 0.7;
	sprites_clear();
	GR_LIGHT = 1.0 - 0.25 * smooth(48.0, 51.0, b);
	growth_prepare(b);
	set_labels(b);
}

class GrowthShot : Shot {
	GrowthShot() : Shot("the growth", 8, QUICK) {}
	void prepare(float t) override { grown(t / BEAT + 16.0); }
	void paint(array<array<float>>& target) override { brush(target, Brush::GROWTH); }
}
