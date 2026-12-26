// Rollback Duel: runs on both the standalone runner
// (`jaiscript examples/rollback_duel/rollback_duel.jai`) and the WASM Play page.
//
// Simulation state lives in program globals inside scripts/duel.jai; the checkpoint
// ring (`array<snapshot_scope>`), the recorded inputs and the view live as locals inside
// run_duel() / run_smoke(), so rolling back a scope rewinds only the game world and
// leaves the replay and the picture intact.

import "scripts/duel.jai";
import "scripts/view.jai";

const float FRAME_SECONDS = 0.05;
const int RING_FRAMES = 60 * 5;     // how far back the duel can be wound: fifteen seconds of play

void ring_push(array<snapshot_scope>& ring, int max_window) {
    if (max_window > 0) {
        while (ring.size() >= max_window) {
            ring[0].discard();
            ring.remove(0);
        }
    }
    ring.push(snapshot());
}

bool ring_rewind(array<snapshot_scope>& ring, int frames) {
    if (frames <= 0 || ring.size() < frames) { return false; }
    int target = ring.size() - frames;
    ring[target].rollback();
    while (ring.size() > target) {
        ring.pop();
    }
    return true;
}

void ring_clear(array<snapshot_scope>& ring) {
    for (int i = 0; i < ring.size(); ++i) {
        ring[i].discard();
    }
    ring.clear();
}

void run_smoke() {
    int total = 320;
    int max_window = 16;
    array<int> true_p1 = [];
    array<int> true_p2 = [];
    array<int> pred_p2 = [];

    // Deterministic pressure script: both fighters walk into range, trade jabs/kicks/guards,
    // spawn hit sparks (both clean hits and blocked hits), enter hitstun, and reach a KO.
    for (int f = 0; f < total; ++f) {
        int t1 = 0;
        int t2 = 0;
        if (f < 6) {
            t1 = IN_RIGHT;
            t2 = IN_LEFT;
        } else {
            int cyc = (f - 6) % 18;
            if (cyc >= 0 && cyc <= 4)      { t1 = IN_RIGHT; }
            else if (cyc == 5)             { t1 = IN_KICK; }
            else if (cyc == 16)            { t1 = IN_JAB; }
            else                           { t1 = 0; }

            int cyc2 = (f - 6) % 27;
            if (cyc2 == 0 || cyc2 == 1)    { t2 = IN_LEFT; }
            else if (cyc2 >= 8 && cyc2 <= 12) { t2 = IN_GUARD; }
            else if (cyc2 == 20)           { t2 = IN_JAB; }
            else                           { t2 = 0; }
        }
        true_p1.push(t1);
        true_p2.push(t2);
        pred_p2.push(t2);
    }
    // Inject four remote-input mispredictions discovered 6 frames late across the match
    array<int> mispredict_frames = [18, 72, 136, 210];
    pred_p2[18] = IN_JUMP;
    pred_p2[72] = IN_KICK;
    pred_p2[136] = IN_RIGHT;
    pred_p2[210] = 0;

    // 1. Clean ground-truth match inside one throwaway checkpoint
    string expected_json = "";
    int expected_hash = 0;
    {
        auto clean = snapshot();
        for (int f = 0; f < total; ++f) {
            step(true_p1[f], true_p2[f]);
        }
        expected_json = whole_state_json();
        expected_hash = state_hash();
        clean.rollback();
    }

    // 2. Sliding-window rollback run with three 6-frame misprediction corrections
    array<snapshot_scope> ring = [];
    int rb_count = 0;
    float total_rb_us = 0.0;
    for (int f = 0; f < total; ++f) {
        ring_push(ring, max_window);
        step(true_p1[f], pred_p2[f]);
        for (int mf : mispredict_frames) {
            if (f == mf + 5) {
                pred_p2[mf] = true_p2[mf];
                float t0 = time::engine_elapsed();
                if (!ring_rewind(ring, 6)) {
                    throw "Rollback ring underflow at frame " + to_string(f);
                }
                for (int rf = mf; rf <= f; ++rf) {
                    ring_push(ring, max_window);
                    step(true_p1[rf], pred_p2[rf]);
                }
                total_rb_us += (time::engine_elapsed() - t0) * 1000000.0;
                rb_count += 1;
            }
        }
    }
    ring_clear(ring);

    string actual_json = whole_state_json();
    int actual_hash = state_hash();
    int match = (actual_json == expected_json && actual_hash == expected_hash) ? 1 : 0;
    int ko = (round_winner != 0) ? 1 : 0;
    int avg_us = (rb_count > 0) ? cast<int>(total_rb_us / rb_count) : 0;
    print(`ROLLBACK_DUEL smoke: frames=${total} window=${max_window} rollbacks=${rb_count} avg_6f_rb_us=${avg_us} hits=${hits_landed} blocks=${blocks_landed} sparks=${sparks_spawned} hitstun=${hitstun_frames} ko=${ko} winner=${round_winner} p1_hp=${p1.hp} p2_hp=${p2.hp} STATE_HASH=${actual_hash} match=${match}`);

    if (match != 1) {
        throw "Rollback state diverged from clean run:\nexpected=" + expected_json + "\nactual=" + actual_json;
    }
    if (ko != 1 || hits_landed <= 0 || sparks_spawned <= 0 || hitstun_frames <= 0) {
        throw "Smoke run did not exercise full match (hits/sparks/hitstun/KO)";
    }

    // 3. A round ends when the loser lies still, so the ring that stops with it still holds the fight
    new_round();
    int f = 0;
    while (!round_over()) {
        ring_push(ring, RING_FRAMES);
        step(true_p1[f], true_p2[f]);
        f += 1;
    }
    int decided = ko_frame;
    if (!ring_rewind(ring, ring.size()) || round_winner != 0 || frame_num > decided + FALL_FRAMES - math::min(f, RING_FRAMES)) {
        throw `Winding back from the end of the round stopped at frame ${frame_num}, the knockout was frame ${decided}`;
    }
}

void run_duel() {
    // Local checkpoint ring and input log (untouched when a scope rolls back)
    array<snapshot_scope> ring = [];
    array<int> log_p1 = [];
    array<int> log_p2 = [];
    Panel panel;
    panel.ring_cap = RING_FRAMES;
    View view = View(math::clamp(term_cols(), 72, 132), math::clamp(term_rows() - 1, 27, 44));

    // plays one frame of the game with a checkpoint before it
    auto advance = [&](int in1, int in2) {
        ring_push(ring, RING_FRAMES);
        int blows = hits_landed + blocks_landed;
        step(in1, in2);
        log_p1.push(in1);
        log_p2.push(in2);
        panel.marks.push(round_winner != 0 && ko_frame == frame_num ? 2 : (hits_landed + blocks_landed > blows ? 1 : 0));
        while (log_p1.size() > RING_FRAMES) {
            log_p1.remove(0);
            log_p2.remove(0);
            panel.marks.remove(0);
        }
    };
    auto rewind = [&](int frames) -> bool {
        if (!ring_rewind(ring, frames)) { return false; }
        for (int i = 0; i < frames; ++i) {
            log_p1.pop();
            log_p2.pop();
            panel.marks.pop();
        }
        return true;
    };

    const string esc = "\x1b";
    print(esc + "[?25l" + esc + "[2J", skip_newline);
    bool paused = false;
    int pressed = 0;                // attack keys struck since the last frame of the game
    float started = time::engine_elapsed();
    float due = started;
    float drawn = started;
    while (true) {
        float now = time::engine_elapsed();
        bool step_once = false;
        bool quit = false;
        while (true) {
            string k = read_key();
            if (k == "") { break; }
            if (k == "esc" || k == "q") {
                quit = true;
            } else if (k == "enter") {
                if (round_winner == 1 || round_winner == 3) { panel.wins1 += 1; }
                if (round_winner == 2 || round_winner == 3) { panel.wins2 += 1; }
                ring_clear(ring);
                log_p1.clear();
                log_p2.clear();
                panel.marks.clear();
                new_round();
                view.cut();
                paused = false;
                panel.banner = "A new round. Space pauses it, and [ winds it back.";
            } else if (k == " " || k == "space") {
                if (paused && round_over()) {
                    panel.banner = "The round is over: hold [ to go back and change it, or press Enter for a new one.";
                } else {
                    paused = !paused;
                    panel.banner = paused ? "Paused: [ goes back a frame, ] goes on one, Space plays on from here." : "Playing on from here.";
                }
            } else if (k == "[" || k == ",") {
                paused = true;
                view.remember(now);
                if (rewind(1)) {
                    panel.wound_at = now;
                    panel.banner = "Wound back by snapshot() rollback. Space plays on from here, and the rest never happened.";
                } else {
                    panel.banner = "This is the oldest frame in the ring.";
                }
            } else if (k == "]" || k == ".") {
                paused = true;
                step_once = !round_over();
                panel.banner = step_once ? "One frame on, with a fresh snapshot() checkpoint." : "The round is over: hold [ to go back and change it.";
            } else if (k == "r" && ring.size() > 0) {
                // the last frames again, as if DEV's first input of them had been a kick that arrived late
                int back = math::min(ring.size(), 6);
                array<int> replay1 = array::slice(log_p1, log_p1.size() - back, log_p1.size());
                array<int> replay2 = array::slice(log_p2, log_p2.size() - back, log_p2.size());
                replay2[0] = IN_KICK;
                view.remember(now);
                float t0 = time::engine_elapsed();
                rewind(back);
                for (int i = 0; i < back; ++i) { advance(replay1[i], replay2[i]); }
                panel.rollback_us = cast<int>((time::engine_elapsed() - t0) * 1000000.0);
                panel.rollback_frames = back;
                panel.rollbacks += 1;
                panel.banner = `A late input: ${back} frames rolled back and played again.`;
            } else if (k == "j") { pressed = pressed | IN_JAB; }
            else if (k == "k")   { pressed = pressed | IN_KICK; }
            else if (k == "w" || k == "up") { pressed = pressed | IN_JUMP; }
        }
        if (quit) { break; }

        // the blow that decides the round is seen at half speed
        float pace = round_winner != 0 && frame_num - ko_frame < 14 ? FRAME_SECONDS * 2.0 : FRAME_SECONDS;
        if (step_once || (!paused && now >= due)) {
            int held = pressed;
            pressed = 0;
            if (key_down("a") || key_down("left"))  { held = held | IN_LEFT; }
            if (key_down("d") || key_down("right")) { held = held | IN_RIGHT; }
            if (key_down("w") || key_down("up"))    { held = held | IN_JUMP; }
            if (key_down("s") || key_down("down"))  { held = held | IN_GUARD; }
            view.remember(step_once ? now : due);
            advance(held, cpu_input());
            due = math::max(due + pace, now);
            if (!paused && round_over()) {
                paused = true;
                panel.banner = "Hold [ to go back and change it, or press Enter for a new round.";
            }
        }

        panel.paused = paused;
        panel.ring_len = ring.size();
        panel.now = now;
        print(view.draw(panel, now, pace, now - drawn), skip_newline);
        drawn = now;
        sleep(math::max(1.0 / 60.0 - (time::engine_elapsed() - now), 0.001));
    }

    ring_clear(ring);
    print(esc + "[0m" + esc + "[2J" + esc + "[H" + esc + "[?25h");
}

bool smoke_flag = false;
for (string a : args) {
    if (a == "--smoke") { smoke_flag = true; }
}
if (smoke_flag) {
    run_smoke();
} else {
    run_duel();
}
