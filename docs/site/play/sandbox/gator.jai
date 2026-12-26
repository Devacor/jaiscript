// GATOR AND CAKE: change spd, slices or what it says while it walks
using math::ivec3, math::vec2, math::vec3, math::sin, math::mix;

class Gator {
	int spd = 1;
	int slices = 3;
	void tick() {
		step_toward(cake, spd);
		if (beside(cake)) { slices--; say("Nom."); }
	}
}
Gator gator;                         // kept by every reload
void hot_reload_migrate(map<string, var> previous) {
	gator.spd = Gator().spd;           // the live gator takes the edit
	gator.slices = Gator().slices;
}

array<string> GATOR = [
	"                    ggg             ",
	"                   gwwkg            ",
	"         d  d  d  dgwwkgg        gg ",
	"       ggggggggggggggggggggggggggggg",
	"     ggggggggggggggggggggggggggggggg",
	"   gggggggggggggggggggggwmwmwmwmwmwm",
	"ddggggggggggggggggggggddddddddddddd ",
	" dddgggbbbbbbbbbbbbbggg             ",
	"      bbbbbbbbbbbbbb                ",
	"       ddd        ddd               ",
	"       dddd       dddd              "
];
array<string> SLICE = ["  y  ", "  y  ", "  m  ", "  m  ", "ppppp", "ppppp",
	"pwppw", "wsssw", "sssss", "wwwww", "sssss"];
map<char, ivec3> INK = {
	'g': ivec3(74, 190, 96), 'd': ivec3(38, 122, 66), 'b': ivec3(214, 236, 160),
	'w': ivec3(255, 255, 255), 'k': ivec3(20, 16, 36), 'm': ivec3(190, 40, 66),
	'p': ivec3(255, 150, 196), 's': ivec3(150, 92, 48), 'y': ivec3(255, 226, 99)
};
int WIDE = 74;
int GROUND = 37;
int cake;                            // where the first slice begins
float nose;                          // not set here: an edit keeps these
int chewing;
string words;

void step_toward(float target, int speed) {
	nose = math::min(math::max(nose + speed * 0.3, 0.0), target);
}
bool beside(float target) { return nose >= target; }
void say(string text) { words = text; chewing = 50; }

char ink(array<string>& art, int x, int y) {
	if (y < 0 || y >= art.size() || x < 0 || x >= art[y].size()) { return ' '; }
	return art[y][x];
}

ivec3 color(int x, int y) {
	if (y >= GROUND) { return ivec3(52, 180 - (y - GROUND) * 12, 72); }
	int tip = cast<int>(nose);
	if (chewing > 0) {
		float wide = words.size() / 2 + 3.5;
		float far = vec2((x - tip + wide) / wide, (y - 14.5) / 4.0).length();
		if (far < 1.0 || x == tip - 6 && y > 14 && y < 21) { return INK['w']; }
	}
	int across = x - tip + 36;       // where this pixel lies in GATOR
	int down = y - GROUND + 11;
	if (down > 8) { across += (tip + across / 15 * 2) % 4; } // feet stay put
	if (down < 6 && across > 24 && across < 36) {
		float open = math::saturate(1.0 - (cake - nose) / 14.0);
		if (chewing > 0) { open = math::abs(sin(chewing * 0.25)); }
		down += cast<int>(open * 0.6 * (across - 24));
		if (down > 5) { return INK['m']; }
	}
	char dye = ink(GATOR, across, down);
	if (x >= cake && x < WIDE - 3) { dye = ink(SLICE, (x - cake) % 5, down); }
	if (dye != ' ') { return INK[dye]; }
	if (y > 29 + 4 * sin(x * 0.11)) { return ivec3(64, 44, 98); }
	if (y > 25 + 5 * sin(x * 0.07 + 2.0)) { return ivec3(110, 62, 120); }
	if (vec2(x - 26, y - 21).length() < 9.5) { return INK['y']; }
	return cast<ivec3>(mix(vec3(60, 44, 120), vec3(255, 150, 110), y / 30.0));
}

bool frame() {
	cake = gator.slices > 0 ? WIDE - 3 - gator.slices * 5 : 999;
	if (chewing > 0) { --chewing; } else { gator.tick(); }
	if (nose > WIDE + 36) { nose = 0.0; gator = Gator(); }
	string picture = "\x1b[H";
	for (int y = 0; y < 44; y += 2) {
		for (int x = 0; x < WIDE; ++x) {
			ivec3 a = color(x, y);
			ivec3 b = color(x, y + 1);
			picture += `\x1b[38;2;${a.x};${a.y};${a.z};48;2;${b.x};${b.y};${b.z}m▀`;
		}
		picture += "\n";
	}
	int column = math::max(cast<int>(nose) - 2 - words.size(), 1);
	if (chewing > 0) { picture += `\x1b[8;${column}H\x1b[30;107m${words}`; }
	print(picture, skip_newline);
	return true;
}
