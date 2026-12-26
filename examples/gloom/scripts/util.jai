// Small helpers: math, hashing, the palette intern, text padding. Free
// functions, the script's namespace of inline helpers. The palette tables stay
// globals because gloom_row_quad (render.jai) reads them as captured state
// inside a parallel_transform body, and captured reads admit only globals.

float TICK = 1.0 / 30.0; // fixed sim timestep; --smoke feeds exactly this dt

// FNV-1a, 32-bit lane inside an int64 (checked-overflow build: mask every round)
function mix32(int h, int v) -> int {
	int x = h ^ (v & 0xFFFFFFFF);
	x = x ^ ((v >> 32) & 0xFFFFFFFF);
	return ((x & 0xFFFFFFFF) * 16777619) & 0xFFFFFFFF;
}

// ---------------------------------------------------------- palette intern --
// Every color the game shows is minted at boot / map load through rgb_idx(),
// which interns exact 24-bit colors: pixel grids store small palette indices,
// the row builders emit the prebuilt escapes, and PAL_LUM feeds the
// quadrant/sextant bright/dark cell partition (the doom-cli trick: N pixels
// per cell, two colors chosen by luminosity). The escapes are 24-bit, or the
// nearest xterm-256 color on a terminal without 24-bit color.
map<int, int> PAL_KEYS = {}; // r<<16|g<<8|b -> index
array<string> PAL_FG = [];      // foreground escape per index
array<string> PAL_BG = [];      // background escape per index
array<int> PAL_LUM = [];     // 2r+3g+b per index
array<math::ivec3> PAL_RGB = [];  // red, green and blue per index
array<string> PAL_ASCII = [];   // --ascii: background, foreground and density character per index
array<string> PAL_ASCII_CHAR = [];  // --ascii: the density character alone

function rgb_idx(int r, int g, int b) -> int { return rgb_idx(math::ivec3(r, g, b)); }

function rgb_idx(math::ivec3 rgb) -> int {
	rgb = math::clamp(rgb, 0, 255);
	int key = math::dot(rgb, math::ivec3(65536, 256, 1));
	if (PAL_KEYS.has(key)) { return PAL_KEYS[key]; }
	int idx = PAL_FG.size();
	PAL_KEYS[key] = idx;
	int lum = math::dot(rgb, math::ivec3(2, 3, 1));
	PAL_FG.push(sgr_color(38, rgb));
	PAL_BG.push(sgr_color(48, rgb));
	PAL_LUM.push(lum);
	PAL_RGB.push(rgb);
	if (host_ascii) {
		string density = " .:-=+*#%@";
		string ch = density.substr(lum * 10 / 1536, 1);
		PAL_ASCII.push(sgr_color(48, rgb * 2 / 5) + sgr_color(38, rgb) + ch);
		PAL_ASCII_CHAR.push(ch);
	}
	return idx;
}

// in 64 bits, as the language ports compute it: a vec3's 32-bit product lands a step lower now and then
function dimmed(math::ivec3 rgb, float lum) -> math::ivec3 {
	return math::ivec3(math::itrunc(rgb.x * lum), math::itrunc(rgb.y * lum), math::itrunc(rgb.z * lum));
}

// a color as the art and the floors' themes list it: [r, g, b]
function rgb_of(const array<int>& listed) -> math::ivec3 { return math::ivec3(listed[0], listed[1], listed[2]); }

function sgr_color(int layer, math::ivec3 rgb) -> string {
	if (host_truecolor) { return `${esc}[${layer};2;${rgb.x};${rgb.y};${rgb.z}m`; }
	return `${esc}[${layer};5;${xterm256(rgb)}m`;
}

// the nearest of the 6x6x6 color cube and the 24-step gray ramp
function xterm256(math::ivec3 rgb) -> int {
	array<int> levels = [0, 95, 135, 175, 215, 255];
	math::ivec3 cube = math::ivec3(cube_step(rgb.x), cube_step(rgb.y), cube_step(rgb.z));
	math::ivec3 cube_rgb = math::ivec3(levels[cube.x], levels[cube.y], levels[cube.z]);
	int step = math::clamp(((rgb.x + rgb.y + rgb.z) / 3 - 3) / 10, 0, 23);
	int gray = 8 + step * 10;
	if (math::length_squared(rgb - gray) < math::distance_squared(rgb, cube_rgb)) { return 232 + step; }
	return 16 + math::dot(cube, math::ivec3(36, 6, 1));
}

function cube_step(int v) -> int {
	if (v < 48) { return 0; }
	if (v < 115) { return 1; }
	return (v - 35) / 40;
}

function col(string code, string text) -> string {
	return `${esc}[${code}m${text}${esc}[0m`;
}

// pad/truncate plain text to n columns
function pad_to(string s, int n) -> string {
	if (s.size() > n) { return s.substr(0, n); }
	return s + string::repeat(" ", n - s.size());
}

// smallest signed angle from a to b, in (-pi, pi]
function ang_diff(float a, float b) -> float {
	float d = b - a;
	while (d > 3.14159265) { d -= 6.2831853; }
	while (d < -3.14159265) { d += 6.2831853; }
	return d;
}

