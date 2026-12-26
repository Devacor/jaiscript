// P11 gate: every wall texture Freedoom's maps name is found (TEXTURE2 holds many of them), a wall whose
// texture is missing shows its stand-in at one height, however close you stand, and a distant monster in the
// open neither vanishes nor changes shape while the view turns.
// Run: jaiscript p11_walls.jai [-- wadname]

import "wad.jai";
import "map.jai";
import "vid.jai";
import "render.jai";
import "things.jai";
import "game.jai";

int FAILS = 0;

void check(bool ok, string what) {
	if (!ok) { FAILS += 1; }
	print(`  ${ok ? "ok   " : "FAIL "} ${what}`);
}

// the color of the middle pixel of a view straight at the wall seg `sg` from `away` units: always eye height on the wall
int eye_height_texel(int sg, float away) {
	math::vec2 start(VX_X[SG_V1[sg]], VX_Y[SG_V1[sg]]);
	math::vec2 along = math::vec2(VX_X[SG_V2[sg]], VX_Y[SG_V2[sg]]) - start;
	math::vec2 dir = math::normalize(along);
	math::vec2 eye = start + along * 0.5 + dir * 0.3 + math::vec2(dir.y, -dir.x) * away;
	if (sector_at(eye.x, eye.y) != SEG_FSEC[sg]) { return -1; }
	render_view(eye.x, eye.y, math::atan2(dir.x, -dir.y));
	return PIX[CENTERY * VW + CENTERX];
}

// the pixels monster m changes in a view from (x, y)
int monster_pixels(int m, float x, float y, float ang) {
	int state = MO_STATE[m];
	MO_STATE[m] = 0;
	render_view(x, y, ang);
	array<int> without = PIX;
	MO_STATE[m] = state;
	render_view(x, y, ang);
	int result = 0;
	for (int i = 0; i < PIX.size(); ++i) { if (PIX[i] != without[i]) { result += 1; } }
	return result;
}

int main() {
	string wad = args.size() > 0 ? args[0] : "freedoom1";
	if (!wad_load(wad_path(wad))) { print(`no ${wad}`); return 1; }
	vid_init(240, 160);
	int maps = 0;
	int missing = 0;
	for (int i = 0; i < NUM_LUMPS; ++i) {
		if (i + 1 >= NUM_LUMPS || LUMP_NAME[i + 1] != "THINGS" || !map_load(LUMP_NAME[i])) { continue; }
		if (maps == 0) { gfx_init(); }
		maps += 1;
		for (auto& names : [SD_MID, SD_TOP, SD_BOT]) {
			for (auto& name : names) { if (name != "-" && name != "" && tex_id(name) < 0) { missing += 1; } }
		}
	}
	check(maps > 0 && missing == 0, `the walls of ${maps} maps name ${missing} textures the game does not find`);

	map_load("E1M1");
	prepare_render();
	int tested = 0;
	int steady = 0;
	for (int sg = 0; sg < SEG_MIDT.size() && tested < 20; ++sg) {
		int sec = SEG_FSEC[sg];
		if (SEG_BSEC[sg] >= 0 || SE_CEILH[sec] - SE_FLOORH[sec] < 100 || SEG_LEN[sg] < 100.0) { continue; }
		SEG_MIDT[sg] = -1;
		SE_LIGHT[sec] = 255;
		EYE_Z = SE_FLOORH[sec] + 41.5;
		if (eye_height_texel(sg, 40.0) < 0) { continue; }
		tested += 1;
		int close = eye_height_texel(sg, 20.0);
		if (close == eye_height_texel(sg, 30.0) && close == eye_height_texel(sg, 40.0)) { steady += 1; }
	}
	check(tested == 20 && steady == tested, `${steady} of ${tested} walls keep their stand-in in place`);

	game_start_map("E1M1");
	int far = 0;
	int kept = 0;
	for (int m = 0; m < MO_X.size() && far < 12; ++m) {
		if (MO_HP[m] <= 0) { continue; }
		for (int a = 0; a < 16; ++a) {
			float ang = a * math::pi / 8.0;
			float x = MO_X[m] - math::cos(ang) * 900.0;
			float y = MO_Y[m] - math::sin(ang) * 900.0;
			EYE_Z = SE_FLOORH[sector_at(x, y)] + 41.0;
			if (!pos_ok(x, y) || !sight_clear(x, y, MO_X[m], MO_Y[m], EYE_Z)) { continue; }
			int least = monster_pixels(m, x, y, ang);
			int most = least;
			for (int k = 1; k <= 8; ++k) {
				int now = monster_pixels(m, x, y, ang + k * 0.004);
				least = math::min(least, now);
				most = math::max(most, now);
			}
			if (most < 12) { continue; }
			far += 1;
			if (least * 2 >= most) { kept += 1; }
			break;
		}
	}
	check(far == 12 && kept == far, `${kept} of ${far} distant monsters keep their shape while the view turns`);
	int imp = 29;                                     // seen across more than four steps and ledges
	EYE_Z = SE_FLOORH[sector_at(2129.0, 636.0)] + 41.0;
	int shown = 0;
	for (int k = -10; k <= 10; ++k) { if (monster_pixels(imp, 2129.0, 636.0, 2.31 + k * 0.022) >= 12) { shown += 1; } }
	check(shown == 21, `an imp in the open shows at ${shown} of 21 angles`);
	print(FAILS == 0 ? "P11 GATE: ALL GREEN" : `P11 GATE: ${FAILS} FAILURES`);
	return FAILS;
}

main()
