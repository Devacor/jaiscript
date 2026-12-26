// What a frame of the duel looks like. Everything shown follows from the game's state, so winding the state back winds the
// picture back with it: the petals rise, the light returns to the fist, the fallen stands up.

import "duel.jai";
import "canvas.jai";
import "arena.jai";
import "fighters.jai";

using math::vec2;
using math::vec3;

const vec3 PALE = vec3(0.93, 0.90, 0.96);
const vec3 DIM = vec3(0.60, 0.54, 0.68);
const vec3 LIME = vec3(0.78, 0.92, 0.30);
const vec3 SKY = vec3(0.55, 0.64, 1.0);
const vec3 GOLD = vec3(1.0, 0.80, 0.34);

// what the replay knows and the game does not
class Panel {
    bool paused = false;
    int ring_len = 0;
    int ring_cap = 0;
    array<int> marks = [];          // for every frame in the ring: 1 a blow, 2 the last one
    int rollbacks = 0;
    int rollback_frames = 0;
    int rollback_us = 0;
    int wins1 = 0;
    int wins2 = 0;
    float now = 0.0;
    float wound_at = -10.0;         // when the tape last ran backwards
    string banner = "Fight! Space pauses, [ winds back, ] goes on a frame at a time.";
}

class View {
    Canvas canvas;
    array<vec3> dusk = [];
    array<vec3> blow = [];          // the arena at the instant of the last blow
    array<vec3> dark = [];          // and while the loser falls
    Jai jai = Jai(1);
    Devacor dev = Devacor(-1);
    float health1 = 0.0;            // the bars run up to the truth and down to it
    float health2 = 0.0;
    vec2 from1;                     // where the picture moves from, and since when
    vec2 from2;
    float from_time = 0.0;
    float since = 0.0;
    vec2 at1;
    vec2 at2;
    float time_shown = 0.0;
    float inward = 0.0;             // how far a corner pushes both of them back into the picture
    array<string> shown = [];
    int left = 1;
    int top = 1;

    View(int cols, int rows) : canvas(cols, rows, float(STAGE_W)) {
        dusk = paint_arena(canvas);
        for (const vec3& c : dusk) {
            float grey = c.x * 0.4 + c.y * 0.5 + c.z * 0.1;
            blow.push(math::mix(vec3(0.99, 0.80, 0.56), vec3(0.90, 0.36, 0.20), math::clamp(1.2 - grey * 2.0, 0.0, 1.0)));
            dark.push(math::mix(vec3(grey, grey, grey), c, 0.55) * 0.42);
        }
        left = math::max((term_cols() - cols) / 2 + 1, 1);
        top = math::max((term_rows() - rows) / 2 + 1, 1);
        cut();
    }

    // straight to the present, with nothing to move from
    void cut() {
        at1 = vec2(p1.at.x + 0.5, p1.at.y);
        at2 = vec2(p2.at.x + 0.5, p2.at.y);
        time_shown = frame_num;
        remember(-10.0);
    }

    // called before the game changes: the picture moves on from what it shows now
    void remember(float when) {
        from1 = at1;
        from2 = at2;
        from_time = time_shown;
        since = when;
    }

    string draw(const Panel& panel, float now, float pace, float dt) {
        float part = math::clamp((now - since) / pace, 0.0, 1.0);
        at1 = math::mix(from1, vec2(p1.at.x + 0.5, p1.at.y), part);
        at2 = math::mix(from2, vec2(p2.at.x + 0.5, p2.at.y), part);
        time_shown = math::mix(from_time, float(frame_num), part);
        float over = round_winner != 0 ? math::max(time_shown - ko_frame, 0.0) : -1.0;
        bool instant = over >= 0.0 && over < 2.0;

        float low = math::min(at1.x, at2.x) - STAND_BACK - 3.6;
        float high = math::max(at1.x, at2.x) + STAND_BACK + 3.6 - STAGE_W;
        inward = low < 0.0 ? -low : (high > 0.0 ? -high : 0.0);
        jai.move(p1, at1 + vec2(inward, 0.0), time_shown, over, dt);
        dev.move(p2, at2 + vec2(inward, 0.0), time_shown, over, dt);
        canvas.begin(instant ? blow : (over >= 0.0 ? dark : dusk));
        canvas.flat = instant;
        petals();
        if (p1.hp == 0) {
            jai.draw(canvas, time_shown);
            dev.draw(canvas, time_shown);
        } else {
            dev.draw(canvas, time_shown);
            jai.draw(canvas, time_shown);
        }
        if (p1.action == Action::Guard) { jai.draw_guard(canvas, time_shown); }
        if (p2.action == Action::Guard) { dev.draw_guard(canvas, time_shown); }
        if (over > 14.0) {
            float strength = math::min((over - 14.0) / 5.0, 1.0);
            if (p2.hp > 0) { dev.breathe(canvas, time_shown, strength); }
            if (p1.hp > 0) { leaves(strength); }
        }
        // the game stands still after the last blow; its light does not
        for (const Spark& s : sparks) { burst(s, over >= 0.0 ? over : 4.0 - s.ttl + part); }
        canvas.reflect(0.0, float(STAGE_W), 0.34);
        canvas.flat = false;

        health1 = math::mix(health1, float(p1.hp), 1.0 - math::exp(-dt * 4.0));
        health2 = math::mix(health2, float(p2.hp), 1.0 - math::exp(-dt * 4.0));
        bars(panel);
        words(over);
        foot(panel);

        float jolt = 0.0;
        for (const Spark& s : sparks) { jolt = math::max(jolt, over >= 0.0 ? 3.0 - over * 0.5 : s.ttl - 1.0 - part); }
        int shake_x = math::ifloor(math::sin(time_shown * 5.1) * jolt + 0.5);
        int shake_y = math::ifloor(math::cos(time_shown * 7.3) * jolt * 0.7 + 0.5);
        float tear = math::clamp(1.0 - (now - panel.wound_at) * 4.0, 0.0, 1.0) * 1.6;
        return changed(canvas.develop(shake_x, shake_y, tear));
    }

    // only the rows that are not on the screen yet
    string changed(const array<string>& rows) {
        string result = "";
        for (int row = 0; row < rows.size(); ++row) {
            if (row < shown.size() && shown[row] == rows[row]) { continue; }
            result += `\x1b[${top + row};${left}H` + rows[row];
        }
        shown = rows;
        return result + "\x1b[0m";
    }

    void petals() {
        for (int i = 0; i < 26; ++i) {
            float own = math::fmod(i * 0.6180339, 1.0);
            float t = time_shown * (0.055 + own * 0.05) + i * 7.3;
            float x = math::fmod(i * 17.31 + t * 1.6 + math::sin(t * 1.4 + i) * 1.4, STAGE_W + 4.0) - 2.0;
            float y = canvas.top() - math::fmod(i * 9.17 + t, canvas.top() + 3.0);
            canvas.dot(vec2(x, y), 0.13 + own * 0.12, math::mix(vec3(1.0, 0.62, 0.70), vec3(1.0, 0.84, 0.80), own));
        }
    }

    // Jai's: the wood answers, round and round
    void leaves(float strength) {
        for (int i = 0; i < 22; ++i) {
            float turn = i * 2.4 + time_shown * 0.11;
            float up = math::fmod(i * 0.73 + time_shown * 0.03, 1.0);
            vec2 at = jai.root + vec2(math::cos(turn) * (3.2 + up * 4.0), up * 17.0);
            canvas.glow(at, 0.95, vec3(0.12, 0.42, 0.10) * strength);
            canvas.dot(at, 0.24, math::mix(vec3(0.35, 0.95, 0.28), vec3(0.96, 0.95, 0.35), up));
        }
    }

    void burst(const Spark& s, float age) {
        float fade = 1.0 - age / 4.0;
        if (fade <= 0.0) { return; }
        vec2 at = vec2(s.at.x + 0.5 + inward, (s.at.y - 1) * 1.15 + 8.6);
        vec3 color = s.blocked ? vec3(0.45, 0.85, 1.0) : vec3(1.0, 0.72, 0.28);
        canvas.glow(at, 2.4 + age * 1.1, color * (fade * 1.1));
        if (age < 1.3) { canvas.glow(at, 1.9, vec3(1.0, 1.0, 0.92)); }
        int rays = s.blocked ? 7 : 11;
        for (int i = 0; i < rays; ++i) {
            vec2 way = math::from_angle(i * 6.2832 / rays + s.at.x * 0.7);
            float reach = (1.2 + age * (i % 2 == 0 ? 1.75 : 1.1));
            canvas.beam(at + way * (reach * 0.55), at + way * (reach + 0.8), 0.42, color * (fade * 1.6));
        }
    }

    // a bar drains from the edge of the picture towards the middle, as in any arcade
    void bar(int x0, int x1, float health, float ghost, bool from_left, bool alarm) {
        canvas.box(x0 - 2, 2, x1 + 2, 10, INK);
        for (int y = 3; y < 9; ++y) {
            for (int x = x0; x < x1; ++x) {
                float k = (from_left ? x1 - x : x - x0 + 1) * float(MAX_HP) / (x1 - x0);
                vec3 color = vec3(0.17, 0.08, 0.16);
                if (k <= health) {
                    color = math::mix(vec3(0.95, 0.28, 0.20), vec3(0.98, 0.84, 0.28), math::clamp(health / 60.0, 0.0, 1.0));
                    color *= (alarm ? 0.75 + 0.25 * math::sin(time_shown * 0.9) : 1.0);
                } else if (k <= ghost) {
                    color = vec3(0.95, 0.90, 0.86);
                }
                canvas.light[y * canvas.w + x] = color * (y == 3 ? 1.12 : (y >= 7 ? 0.72 : 0.95));
            }
        }
    }

    void bars(const Panel& panel) {
        int middle = canvas.w / 2;
        int reach = middle - 14;
        bar(middle - 10 - reach + 4, middle - 10, float(p1.hp), health1, true, p1.hp > 0 && p1.hp <= 25);
        bar(middle + 10, middle + 10 + reach - 4, float(p2.hp), health2, false, p2.hp > 0 && p2.hp <= 25);
        string score = `${panel.wins1}:${panel.wins2}`;
        canvas.say(canvas.cols / 2 - score.size() / 2, 1, score, PALE);
        canvas.say(4, 3, "JAI", LIME);
        canvas.say(8, 3, "jackodile", DIM);
        string who = "spectacular dragon";
        canvas.say(canvas.cols - 8 - who.size(), 3, who, DIM);
        canvas.say(canvas.cols - 7, 3, "DEV", SKY);
        if (p2.combo > 1) { canvas.say(4, 5, `${p2.combo} HITS`, GOLD); }
        if (p1.combo > 1) { canvas.say(canvas.cols - 10, 5, `${p1.combo} HITS`, GOLD); }
    }

    // big words stand under the lintel, over everybody's head
    void words(float over) {
        int x = canvas.w / 2;
        int y = canvas.h / 5 + 2;
        int size = math::max(canvas.w / 60, 2);
        if (over < 0.0) {
            float gone = math::clamp((time_shown - 14.0) / 5.0, 0.0, 1.0);
            if (gone < 1.0) { canvas.word("FIGHT!", x, y, size, GOLD, 1.0 - gone); }
            return;
        }
        float near = math::clamp((over - 3.0) / 4.0, 0.0, 1.0);
        float named = round_winner == 3 ? 0.0 : math::clamp((over - 17.0) / 4.0, 0.0, 1.0);
        if (near > 0.0 && named < 1.0) {
            int large = size * 3 / 2 + math::ifloor((1.0 - near) * (1.0 - near) * size * 4.0);
            canvas.word(round_winner == 3 ? "DOUBLE K.O." : "K.O.", x, y, round_winner == 3 ? size : large, vec3(1.0, 0.30, 0.20), near * (1.0 - named));
        }
        if (named > 0.0) { canvas.word(round_winner == 1 ? "JAI WINS" : "DEV WINS", x, y, size, round_winner == 1 ? LIME : SKY, named); }
    }

    // the ring as a strip of tape, the present at its right end; under it what just happened and the keys
    void foot(const Panel& panel) {
        int y = canvas.h - 9;
        canvas.box(0, y, canvas.w, canvas.h, INK, 0.72);
        int x0 = 4;
        int x1 = canvas.w - 4;
        bool winding = panel.now - panel.wound_at < 0.25;
        for (int x = x0; x < x1; ++x) {
            int frame = panel.ring_len - (x1 - 1 - x) * panel.ring_cap / (x1 - x0) - 1;
            vec3 color = vec3(0.16, 0.10, 0.20);
            if (frame >= 0) {
                int mark = panel.marks[frame];
                color = mark == 2 ? vec3(1.0, 0.25, 0.20) : (mark == 1 ? GOLD : vec3(0.24, 0.42, 0.62) * (frame % 20 == 0 ? 1.5 : 1.0));
            }
            if (x >= x1 - 2) { color = panel.paused ? PALE : vec3(0.45, 0.95, 0.55); }
            canvas.light[(y + 1) * canvas.w + x] = color;
            canvas.light[(y + 2) * canvas.w + x] = color * 0.8;
        }
        int row = canvas.rows - 2;
        string state = winding ? "<< REWIND" : (panel.paused ? "|| PAUSED" : "   LIVE  ");
        canvas.say(2, row, state, winding ? GOLD : (panel.paused ? PALE : vec3(0.45, 0.95, 0.55)));
        canvas.say(13, row, panel.banner, PALE);
        string facts = `frame ${frame_num}  hash ${state_hash()}  ring ${panel.ring_len}/${panel.ring_cap}`;
        if (panel.rollbacks > 0) { facts = `${panel.rollback_frames}-frame rollback ${panel.rollback_us} us  ` + facts; }
        string keys = "A D move  W jump  S guard  J jab  K kick  Space pause  [ ] frames  R late input  Q quit";
        int room = canvas.cols - 4;
        if (13 + panel.banner.size() + 2 + facts.size() <= room) { canvas.say(canvas.cols - 2 - facts.size(), row, facts, DIM); }
        canvas.say(2, row + 1, keys, DIM);
        if (13 + panel.banner.size() + 2 + facts.size() > room && keys.size() + 2 + facts.size() <= room) {
            canvas.say(canvas.cols - 2 - facts.size(), row + 1, facts, DIM);
        }
    }
}
