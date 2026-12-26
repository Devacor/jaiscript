// Rollback Duel: the whole game, a deterministic duel in 46 columns and 20 frames a second.
// All of its state lives here as ordinary program globals and classes; rollback_duel.jai checkpoints and rewinds it
// with script snapshot() scopes, and view.jai draws it.

using math::ivec2;

const int STAGE_W = 46;
const int MAX_HP = 100;
const int FALL_FRAMES = 30;     // the frames a knockout takes to play out

// Input bitmask
const int IN_LEFT  = 1;
const int IN_RIGHT = 2;
const int IN_JUMP  = 4;
const int IN_GUARD = 8;
const int IN_JAB   = 16;
const int IN_KICK  = 32;

enum Action { Idle, Walk, Jab, Kick, Guard, Hitstun, KO }

class Fighter {
    string name = "";
    ivec2 at = ivec2(10, 0);    // column on the stage, height above the floor
    int vy = 0;
    int hp = MAX_HP;
    int facing = 1;
    Action action = Action::Idle;
    int timer = 0;
    bool hit_done = false;
    int combo = 0;

    Fighter(string n, int start_x, int start_facing) {
        name = n;
        at.x = start_x;
        facing = start_facing;
    }

    bool busy() {
        return action == Action::Jab || action == Action::Kick ||
               action == Action::Hitstun || action == Action::KO;
    }
}

class Spark {
    ivec2 at;
    int ttl = 0;
    bool blocked = false;
    Spark(ivec2 where, int life, bool blk) { at = where; ttl = life; blocked = blk; }
}

int frame_num = 0;
int round_winner = 0; // 0 = fighting, 1 = P1, 2 = P2, 3 = draw
int ko_frame = 0;     // the frame that decided it
int hits_landed = 0;
int blocks_landed = 0;
int sparks_spawned = 0;
int hitstun_frames = 0;
Fighter p1 = Fighter("JAI", 14, 1);
Fighter p2 = Fighter("DEV", 30, -1);
array<Spark> sparks = [];

void new_round() {
    frame_num = 0;
    round_winner = 0;
    ko_frame = 0;
    hits_landed = 0;
    blocks_landed = 0;
    sparks_spawned = 0;
    hitstun_frames = 0;
    p1 = Fighter("JAI", 14, 1);
    p2 = Fighter("DEV", 30, -1);
    sparks = [];
}

// the last blow has landed and the loser lies still: nothing is left to happen
bool round_over() { return round_winner != 0 && frame_num - ko_frame >= FALL_FRAMES; }

int clamp_x(int x) { return math::clamp(x, 2, STAGE_W - 3); }

void update_fighter(Fighter& f, int input) {
    if (f.action == Action::KO) { return; }

    // Gravity & landing
    if (f.at.y > 0 || f.vy > 0) {
        f.at.y += f.vy;
        f.vy -= 1;
        if (f.at.y <= 0) { f.at.y = 0; f.vy = 0; }
    }

    if (f.timer > 0) {
        if (f.action == Action::Hitstun) { hitstun_frames += 1; }
        f.timer -= 1;
        if (f.timer == 0) {
            if (f.action == Action::Hitstun) { f.combo = 0; }
            f.action = Action::Idle;
            f.hit_done = false;
        }
        return;
    }

    // Start attacks or movement when idle/walking/guarding
    if ((input & IN_KICK) != 0 && f.at.y == 0) {
        f.action = Action::Kick;
        f.timer = 11; // 4 startup, 3 active, 4 recovery
        f.hit_done = false;
    } else if ((input & IN_JAB) != 0) {
        f.action = Action::Jab;
        f.timer = 7;  // 2 startup, 2 active, 3 recovery
        f.hit_done = false;
    } else if ((input & IN_GUARD) != 0 && f.at.y == 0) {
        f.action = Action::Guard;
    } else {
        int dx = 0;
        if ((input & IN_LEFT) != 0)  { dx -= 1; }
        if ((input & IN_RIGHT) != 0) { dx += 1; }
        if ((input & IN_JUMP) != 0 && f.at.y == 0) { f.vy = 3; }
        f.at.x = clamp_x(f.at.x + dx);
        f.action = (dx != 0) ? Action::Walk : Action::Idle;
    }
}

void resolve_attack(Fighter& atk, Fighter& def) {
    if (atk.hit_done) { return; }
    bool active = false;
    int reach = 0;
    int dmg = 0;
    int stun = 0;
    int push = 0;

    if (atk.action == Action::Jab && atk.timer <= 5 && atk.timer >= 4) {
        active = true; reach = 5; dmg = 10; stun = 5; push = 2;
    } else if (atk.action == Action::Kick && atk.timer <= 7 && atk.timer >= 5) {
        active = true; reach = 7; dmg = 20; stun = 8; push = 3;
    }
    if (!active) { return; }

    int dist = (def.at.x - atk.at.x) * atk.facing;
    if (dist >= 1 && dist <= reach && math::abs(def.at.y - atk.at.y) <= 2) {
        atk.hit_done = true;
        bool blocked = (def.action == Action::Guard && def.facing != atk.facing);
        int applied = blocked ? (dmg / 4) : dmg;
        def.hp = math::max(def.hp - applied, 0);
        def.at.x = clamp_x(def.at.x + atk.facing * (blocked ? 1 : push));
        if (blocked) {
            blocks_landed += 1;
        } else {
            hits_landed += 1;
        }
        if (def.hp == 0) {
            def.action = Action::KO;
            def.timer = 999;
        } else if (!blocked) {
            def.action = Action::Hitstun;
            def.timer = stun;
            def.combo += 1;
        }
        sparks.push(Spark(ivec2((atk.at.x + def.at.x) / 2, def.at.y + 1), 4, blocked));
        sparks_spawned += 1;
    }
}

void step(int in1, int in2) {
    frame_num += 1;
    if (round_winner != 0) { return; }

    // Auto-face when not mid-attack or stunned
    if (!p1.busy()) { p1.facing = (p2.at.x >= p1.at.x) ? 1 : -1; }
    if (!p2.busy()) { p2.facing = (p1.at.x >= p2.at.x) ? 1 : -1; }

    update_fighter(p1, in1);
    update_fighter(p2, in2);

    // Prevent fighters overlapping on the same column
    if (p1.at.x == p2.at.x && math::abs(p1.at.y - p2.at.y) <= 1) {
        p1.at.x = clamp_x(p1.at.x - 1);
        p2.at.x = clamp_x(p2.at.x + 1);
    }

    resolve_attack(p1, p2);
    resolve_attack(p2, p1);

    // Age hit sparks
    array<Spark> alive = [];
    for (const Spark& s : sparks) {
        if (s.ttl > 1) { alive.push(Spark(s.at, s.ttl - 1, s.blocked)); }
    }
    sparks = alive;

    if (p1.hp == 0 && p2.hp == 0) { round_winner = 3; }
    else if (p2.hp == 0) { round_winner = 1; }
    else if (p1.hp == 0) { round_winner = 2; }
    if (round_winner != 0) { ko_frame = frame_num; }
}

// Devacor's own mind: a pure function of the game's state, so the same past always leads to the same answer
int cpu_input() {
    int dx = p1.at.x - p2.at.x;
    int dist = math::abs(dx);
    int closer = dx < 0 ? IN_LEFT : IN_RIGHT;
    int away = dx < 0 ? IN_RIGHT : IN_LEFT;
    int mood = ((frame_num / 10) * 7 + p1.hp / 5 + p2.hp / 10 * 3) % 10;    // holds for half a second

    bool threatened = (p1.action == Action::Kick && dist <= 8) || (p1.action == Action::Jab && dist <= 6);
    if (threatened && mood < 6) { return IN_GUARD; }
    if (p1.at.y > 1 && dist <= 6) { return mood < 5 ? IN_JAB : away; }
    if (dist > 7) { return mood == 9 ? (closer | IN_JUMP) : closer; }
    if (dist > 5) {
        if (mood < 2) { return IN_KICK; }
        return mood < 8 ? closer : (mood == 8 ? IN_GUARD : away);
    }
    if (dist < 3) { return away; }
    if (mood < 5) { return frame_num % 14 == 0 ? IN_JAB : 0; }
    if (mood < 7) { return frame_num % 17 == 0 ? IN_KICK : 0; }
    return mood == 7 ? IN_GUARD : away;
}

int state_hash() {
    int h = 216613626;
    h = (h * 33) + frame_num;
    h = (h * 33) + p1.at.x * 131 + p1.at.y * 17 + p1.hp * 521 + cast<int>(p1.action) * 7 + p1.timer * 19 + p1.combo * 41;
    h = (h * 33) + p2.at.x * 137 + p2.at.y * 23 + p2.hp * 523 + cast<int>(p2.action) * 11 + p2.timer * 29 + p2.combo * 43;
    h = (h * 33) + sparks.size() * 97 + round_winner * 13 + hits_landed * 59 + blocks_landed * 61 + hitstun_frames * 67;
    for (const Spark& s : sparks) { h = ((h & 0x7FFFFFFF) * 33) + s.at.x * 31 + s.at.y * 7 + s.ttl; }
    return h & 0x7FFFFFFF;
}

// Serializes the ENTIRE simulation world so rollback tests compare whole state, not only a hash.
string whole_state_json() {
    map<string, var> world = {
        "frame_num": frame_num,
        "round_winner": round_winner,
        "ko_frame": ko_frame,
        "hits_landed": hits_landed,
        "blocks_landed": blocks_landed,
        "sparks_spawned": sparks_spawned,
        "hitstun_frames": hitstun_frames,
        "p1": p1,
        "p2": p2,
        "sparks": sparks
    };
    return to_json(world);
}
