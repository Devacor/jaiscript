// Jai, a jackodile, and Devacor, a spectacular dragon: how they stand, strike and fall, and what they look like.
// A figure is drawn from its Fighter alone; what it keeps between pictures (its pose, its tail) only makes it move smoothly.

import "duel.jai";
import "canvas.jai";

using math::vec2;
using math::vec3;

const float STAND_BACK = 2.5;

// the joints that matter, in the figure's own space: x to the front, y up from the floor, for a body eleven units tall
class Pose {
    vec2 hip = vec2(-0.2, 4.7);
    float lean = 0.12;                          // of the back, forward
    float nod = 0.0;                            // of the head, up
    float mouth = 0.0;
    vec2 near_hand = vec2(2.9, 6.5);
    vec2 far_hand = vec2(3.6, 7.5);
    vec2 near_foot = vec2(-1.9, 0.0);
    vec2 far_foot = vec2(1.9, 0.0);
}

Pose between(const Pose& a, const Pose& b, float k) {
    Pose result;
    result.hip = math::mix(a.hip, b.hip, k);
    result.lean = math::mix(a.lean, b.lean, k);
    result.nod = math::mix(a.nod, b.nod, k);
    result.mouth = math::mix(a.mouth, b.mouth, k);
    result.near_hand = math::mix(a.near_hand, b.near_hand, k);
    result.far_hand = math::mix(a.far_hand, b.far_hand, k);
    result.near_foot = math::mix(a.near_foot, b.near_foot, k);
    result.far_foot = math::mix(a.far_foot, b.far_foot, k);
    return result;
}

Pose standing(float time) {
    Pose result;
    float breath = math::sin(time * 0.32);
    result.hip.y += breath * 0.13;
    result.near_hand += vec2(math::cos(time * 0.32) * 0.18, breath * 0.22);
    result.far_hand += vec2(math::sin(time * 0.32 + 1.0) * 0.16, breath * 0.2);
    return result;
}

Pose walking(float time) {
    Pose result = standing(time);
    float step = time * 0.85;
    result.near_foot = vec2(math::cos(step) * 2.1, math::max(math::sin(step), 0.0) * 1.3);
    result.far_foot = vec2(-math::cos(step) * 2.1, math::max(-math::sin(step), 0.0) * 1.3);
    result.hip.y += math::abs(math::sin(step)) * 0.25;
    result.lean = 0.2;
    return result;
}

Pose jumping(int climb) {
    Pose result;
    result.hip = vec2(0.0, 5.0);
    result.near_foot = climb > 0 ? vec2(-1.5, 0.4) : vec2(-0.9, 1.7);
    result.far_foot = climb > 0 ? vec2(0.7, 1.9) : vec2(1.6, 1.0);
    result.near_hand = vec2(1.5, climb > 0 ? 9.2 : 8.2);
    result.far_hand = vec2(-1.6, 8.6);
    return result;
}

Pose jabbing(int timer) {
    Pose result;
    if (timer >= 6) {
        result.near_hand = vec2(-0.6, 7.4);
        result.lean = -0.05;
    } else if (timer >= 4) {
        result.near_hand = vec2(7.3, 7.6);
        result.far_hand = vec2(1.4, 6.2);
        result.hip = vec2(2.3, 4.4);
        result.near_foot = vec2(-1.2, 0.0);
        result.far_foot = vec2(4.2, 0.0);
        result.lean = 0.4;
        result.mouth = 0.7;
    }
    return result;
}

Pose kicking(int timer) {
    Pose result;
    if (timer >= 8) {
        result.near_foot = vec2(2.3, 3.7);
        result.far_foot = vec2(1.6, 0.0);
        result.lean = -0.05;
        result.hip = vec2(1.0, 5.0);
    } else if (timer >= 5) {
        result.near_foot = vec2(8.6, 6.3);
        result.far_foot = vec2(2.3, 0.0);
        result.near_hand = vec2(0.6, 7.0);
        result.far_hand = vec2(4.0, 7.6);
        result.hip = vec2(3.1, 5.2);
        result.lean = -0.55;
        result.mouth = 0.9;
    } else if (timer >= 3) {
        result.near_foot = vec2(3.6, 2.2);
        result.far_foot = vec2(1.6, 0.0);
        result.hip = vec2(1.2, 4.9);
        result.lean = -0.1;
    }
    return result;
}

Pose guarding() {
    Pose result;
    result.hip = vec2(-0.6, 4.2);
    result.lean = 0.02;
    result.nod = -0.12;
    result.near_hand = vec2(1.9, 8.2);
    result.far_hand = vec2(2.2, 6.6);
    result.near_foot = vec2(-2.2, 0.0);
    result.far_foot = vec2(1.7, 0.0);
    return result;
}

Pose reeling() {
    Pose result;
    result.hip = vec2(-0.9, 4.5);
    result.lean = -0.5;
    result.nod = 0.5;
    result.mouth = 1.0;
    result.near_hand = vec2(1.6, 5.4);
    result.far_hand = vec2(0.4, 9.2);
    return result;
}

// thrown off the feet, then flat on the back
Pose falling(float age) {
    Pose air;
    air.hip = vec2(0.0, 5.2);
    air.lean = -1.05;
    air.nod = 0.4;
    air.mouth = 1.0;
    air.near_hand = vec2(1.0, 8.3);
    air.far_hand = vec2(-0.4, 9.0);
    air.near_foot = vec2(3.4, 6.4);
    air.far_foot = vec2(3.7, 4.6);
    Pose down;
    down.hip = vec2(0.0, 1.05);
    down.lean = -1.5;
    down.nod = 0.1;
    down.mouth = 0.25;
    down.near_hand = vec2(-2.2, 0.5);
    down.far_hand = vec2(-5.6, 0.6);
    down.near_foot = vec2(4.0, 0.3);
    down.far_foot = vec2(3.2, 0.3);
    return between(air, down, math::clamp((age - 5.0) / 5.0, 0.0, 1.0));
}

Pose cheering(float time, float nod) {
    Pose result = standing(time);
    result.lean = -0.14;
    result.nod = nod;
    result.mouth = 1.0 + math::sin(time * 0.9) * 0.15;
    result.near_hand = vec2(2.6, 10.2);
    result.far_hand = vec2(-1.8, 6.2);
    result.hip.y = 5.0;
    return result;
}

// where a limb of two equal bones bends on its way from a to b
vec2 joint(vec2 a, vec2 b, float bone, float side) {
    vec2 way = b - a;
    float length = math::max(math::length(way), 0.01);
    float out = math::sqrt(math::max(bone * bone - length * length * 0.25, 0.0));
    return (a + b) * 0.5 + vec2(-way.y, way.x) * (side * out / length);
}

vec3 spectrum(float turn) {
    return vec3(0.55, 0.5, 0.55) + vec3(0.5, 0.45, 0.5) * vec3(math::cos(turn), math::cos(turn - 2.1), math::cos(turn + 2.1));
}

// What the two have in common: a body on jointed legs, a tail that follows it, and the light their blows leave behind
class Figure {
    float size = 1.2;
    float girth = 1.0;
    float triumph = 0.85;                       // how far up the head goes for a victory
    Coat body = Coat(INK);
    Coat arm = Coat(INK);
    Coat leg = Coat(INK);
    Coat paw = Coat(INK);
    Coat spine = Coat(INK);
    Pose pose;
    float turn = 1.0;                           // 1 looks right, -1 left, and in between it is turning round
    vec2 root = vec2(0.0, 0.0);
    vec2 hip = vec2(0.0, 0.0);
    vec2 chest = vec2(0.0, 0.0);
    array<vec2> tail = [];
    array<vec2> trail = [];
    bool striking = false;

    Figure(int facing) { turn = facing; }

    vec2 out(vec2 local) { return root + vec2(local.x * turn, local.y) * size; }
    vec2 dir(vec2 local) { return vec2(local.x * turn, local.y); }

    Pose wanted(const Fighter& f, float time, float over) {
        if (f.action == Action::KO) { return falling(over); }
        if (over > 14.0) { return cheering(time, triumph); }
        if (over > 6.0) { return walking(-time); }
        if (f.action == Action::Jab) { return jabbing(f.timer); }
        if (f.action == Action::Kick) { return kicking(f.timer); }
        if (f.action == Action::Hitstun) { return reeling(); }
        if (f.action == Action::Guard) { return guarding(); }
        if (f.at.y > 0) { return jumping(f.vy); }
        if (f.action == Action::Walk) { return walking(time); }
        return standing(time);
    }

    // `at` is the fighter's place between two frames of the game, `over` the frames since the last blow, `dt` seconds
    void move(const Fighter& f, vec2 at, float time, float over, float dt) {
        striking = over < 3.0 && ((f.action == Action::Jab && f.timer <= 6 && f.timer >= 3) ||
                                  (f.action == Action::Kick && f.timer <= 8 && f.timer >= 4));
        pose = between(pose, wanted(f, time, over), 1.0 - math::exp(-dt * (striking ? 48.0 : 20.0)));
        turn = math::mix(turn, float(f.facing), 1.0 - math::exp(-dt * 16.0));
        // they are wider than the game's columns: each stands a little behind its own, and strikes out of there
        root = vec2(at.x - turn * STAND_BACK, at.y * 1.15);
        if (f.action == Action::KO) {
            float flight = math::clamp(over / 10.0, 0.0, 1.0);
            float bounce = math::clamp((over - 10.0) / 5.0, 0.0, 1.0);
            root.x = math::clamp(root.x - f.facing * 5.5 * (1.0 - (1.0 - flight) * (1.0 - flight)), 10.0, STAGE_W - 10.0);
            root.y = root.y * (1.0 - flight) + 9.0 * flight * (1.0 - flight) + 3.0 * bounce * (1.0 - bounce);
        } else if (over > 6.0) {
            root.x -= turn * 7.0 * math::min((over - 6.0) / 8.0, 1.0);          // the winner makes room
        }
        hip = out(pose.hip);
        chest = out(pose.hip + math::rotate(vec2(0.0, 3.1), -pose.lean));
        swing_tail(time, dt);
        if (striking) { trail.push(f.action == Action::Jab ? out(pose.near_hand) : out(pose.near_foot)); }
        while (trail.size() > (striking ? 9 : 0)) { trail.remove(0); }
    }

    float tail_bone() { return 1.15 * size; }

    // every joint goes where its rest shape puts it from the one before, the further out the later
    void swing_tail(float time, float dt) {
        vec2 start = hip + dir(vec2(-0.7, 0.1)) * size;
        if (tail.size() == 0) { for (int i = 0; i < 9; ++i) { tail.push(start + dir(vec2(-1.0, -0.2)) * (i * tail_bone())); } }
        tail[0] = start;
        for (int i = 1; i < tail.size(); ++i) {
            float bend = -0.95 + i * 0.22 + math::sin(time * 0.16 - i * 0.55) * 0.24;
            vec2 rest = tail[i - 1] + dir(vec2(-math::cos(bend), math::sin(bend))) * tail_bone();
            vec2 at = math::mix(tail[i], rest, 1.0 - math::exp(-dt * (26.0 - i * 2.0)));
            at.y = math::max(at.y, 0.45);
            tail[i] = tail[i - 1] + math::normalize(at - tail[i - 1]) * tail_bone();
        }
    }

    void draw_leg(Canvas& canvas, vec2 toe, bool far) {
        vec2 seat = pose.hip + vec2(far ? 0.3 : -0.35, -0.3);
        float lifted = math::clamp((toe.y - 0.3) / 1.7, 0.0, 1.0);
        vec2 heel = toe + math::mix(vec2(-0.75, 1.35), math::normalize(seat - toe) * 1.45, lifted);
        vec2 knee = joint(seat, heel, 2.2, 1.0);
        vec2 ahead = dir(vec2(1.0, 0.25));
        float g = size * girth * (far ? 0.94 : 1.0);
        canvas.limb(out(heel), out(toe + vec2(0.1, 0.45)), 0.52 * g, 0.5 * g, leg, ahead);
        canvas.limb(out(toe + vec2(0.0, 0.42)), out(toe + math::mix(vec2(1.05, 0.38), vec2(0.45, 1.0), lifted)), 0.52 * g, 0.42 * g, paw);
        canvas.limb(out(knee), out(heel), 0.8 * g, 0.5 * g, leg, ahead);
        canvas.limb(out(seat), out(knee), 1.08 * g, 0.8 * g, leg, ahead);
        cuff(canvas, knee, vec2(-0.2, -1.0), g);
    }

    void draw_arm(Canvas& canvas, vec2 hand, bool far) {
        vec2 shoulder = pose.hip + math::rotate(vec2(far ? 0.6 : -0.45, 2.95), -pose.lean);
        vec2 elbow = joint(shoulder, hand, 2.15, -1.0);
        vec2 above = vec2(0.0, 1.0);
        float g = size * girth * (far ? 0.94 : 1.0);
        canvas.limb(out(shoulder), out(elbow), 0.74 * g, 0.55 * g, arm, above);
        canvas.limb(out(elbow), out(hand), 0.6 * g, 0.48 * g, arm, above);
        cuff(canvas, elbow, vec2(-0.5, -0.8), g);
        vec2 point = math::normalize(hand - elbow);
        canvas.limb(out(hand), out(hand + point * 0.4), 0.62 * g, 0.55 * g, paw);
        for (int claw = -1; claw <= 1; ++claw) {
            vec2 tip = math::rotate(point, claw * 0.55);
            canvas.limb(out(hand + tip * 0.7), out(hand + tip * 1.25), 0.2 * g, 0.08 * g, paw, vec2(1.0, 0.0), 0.12);
        }
    }

    void cuff(Canvas& canvas, vec2 at, vec2 hang, float g) {}
    void draw_tail(Canvas& canvas) {}
    void draw_back(Canvas& canvas) {}
    void draw_head(Canvas& canvas, vec2 at, vec2 ahead, vec2 up, float time) {}
    vec3 aura(float turn_of_it) { return vec3(1.0, 1.0, 1.0); }

    // spikes standing on a line, leaning back
    void spikes(Canvas& canvas, vec2 from, vec2 to, vec2 lean_back, int count, float tall, const Coat& coat) {
        for (int i = 0; i < count; ++i) {
            vec2 foot = math::mix(from, to, (i + 0.5) / count);
            canvas.limb(foot, foot + lean_back * tall, 0.34 * size, 0.06 * size, coat, vec2(1.0, 0.0), 0.2);
        }
    }

    void draw(Canvas& canvas, float time) {
        canvas.shadow(vec2(root.x, -0.1), vec2(4.2, 0.75) * size * (1.0 - math::min(root.y * 0.05, 0.5)), 0.6);
        draw_tail(canvas);
        draw_arm(canvas, pose.far_hand, true);
        draw_leg(canvas, pose.far_foot, true);
        draw_back(canvas);
        vec2 back = math::normalize(chest - hip);
        vec2 ahead = vec2(back.y, -back.x) * (turn >= 0.0 ? 1.0 : -1.0);
        float g = size * girth;
        canvas.limb(hip, chest, 1.2 * g, 1.55 * g, body, ahead);
        vec2 look = dir(math::rotate(vec2(1.0, 0.0), pose.nod - pose.lean * 0.6));
        vec2 up = vec2(-look.y, look.x) * (turn >= 0.0 ? 1.0 : -1.0);
        vec2 head = chest + (back * 1.9 + ahead * 0.75) * size;
        canvas.limb(chest + back * (0.7 * size), head, 0.95 * g, 0.78 * g, body, ahead);
        draw_leg(canvas, pose.near_foot, false);
        draw_head(canvas, head + up * (0.35 * size), look, up, time);
        draw_arm(canvas, pose.near_hand, false);
        for (int i = 1; i < trail.size(); ++i) {
            float k = i / float(trail.size());
            canvas.beam(trail[i - 1], trail[i], (0.5 + 1.1 * k) * size, aura(time * 0.5 + i * 0.6) * (0.75 * k));
        }
    }

    // the light held up in front of a guard
    void draw_guard(Canvas& canvas, float time) {
        vec2 centre = out(vec2(0.2, 5.6));
        for (int i = 0; i < 9; ++i) {
            float a0 = -1.15 + i * 0.255;
            vec2 from = centre + dir(math::from_angle(a0)) * vec2(3.9, 5.9) * size;
            vec2 to = centre + dir(math::from_angle(a0 + 0.255)) * vec2(3.9, 5.9) * size;
            canvas.beam(from, to, 0.75, aura(time * 0.4 + i * 0.5) * (0.65 + 0.25 * math::sin(time * 1.3 + i)));
        }
    }
}

const vec3 OLIVE = vec3(0.50, 0.44, 0.17);
const vec3 BARK = vec3(0.25, 0.20, 0.12);
const vec3 YELLOW = vec3(0.92, 0.74, 0.20);
const vec3 NOSE = vec3(0.133, 0.133, 0.189);
const vec3 FOREST = vec3(0.055, 0.20, 0.105);
const vec3 SILVER = vec3(0.93, 0.95, 1.0);

class Jai : Figure {
    Jai(int facing) : Figure(facing) {
        size = 1.04;
        girth = 0.92;
        body = Coat(OLIVE, YELLOW, BARK, YELLOW * 0.85, BARK * 1.25, 3.0);
        arm = Coat(OLIVE * 1.08, OLIVE * 1.08, YELLOW * 0.9, OLIVE, BARK * 1.2, 1.6);
        leg = Coat(OLIVE * 1.05, OLIVE * 1.2, BARK * 1.3, OLIVE, BARK * 1.2, 1.7);
        paw = Coat(FOREST);
        spine = Coat(BARK * 1.15);
    }

    vec3 aura(float turn_of_it) override {
        return math::mix(vec3(0.25, 0.95, 0.25), vec3(0.95, 0.95, 0.30), 0.5 + 0.5 * math::sin(turn_of_it * 1.7));
    }

    void draw_tail(Canvas& canvas) override {
        Coat ringed = Coat(OLIVE, YELLOW, BARK, YELLOW * 0.85, BARK, 0.0);
        Coat dark = Coat(BARK * 1.1, OLIVE, BARK * 0.9, OLIVE, BARK, 0.0);
        for (int i = tail.size() - 1; i > 0; --i) {
            vec2 way = math::normalize(tail[i - 1] - tail[i]);
            vec2 under = vec2(way.y, -way.x) * (turn >= 0.0 ? 1.0 : -1.0);
            float thick = (1.18 - i * 0.085) * size * girth;
            if (i >= 7) {
                vec3 tip = i == 8 ? vec3(0.80, 0.90, 1.0) : vec3(1.0, 0.92, 0.62);
                canvas.limb(tail[i - 1], tail[i], thick * 1.15, i == 8 ? 0.12 : thick * 1.05, Coat(tip, vec3(1.0, 0.86, 0.95), YELLOW, tip, tip, 0.0), under);
            } else {
                canvas.limb(tail[i - 1], tail[i], thick + 0.08, thick, i % 2 == 0 ? dark : ringed, under);
                spikes(canvas, tail[i - 1] - under * thick * 0.8, tail[i] - under * thick * 0.8, math::normalize(-under - way * 0.7), 1, 0.75 * size, spine);
            }
        }
    }

    void draw_back(Canvas& canvas) override {
        vec2 back = math::normalize(chest - hip);
        vec2 behind = vec2(-back.y, back.x) * (turn >= 0.0 ? 1.0 : -1.0);
        spikes(canvas, hip + behind * size * 0.8, chest + behind * size * 1.15, math::normalize(behind - back * 0.5), 3, 1.1 * size, spine);
        // the mane, down the neck and over the shoulders
        for (int i = 0; i < 5; ++i) {
            vec2 foot = chest + back * ((2.2 - i * 0.62) * size) + behind * (0.35 * size);
            canvas.limb(foot, foot + (behind * 1.75 - back * (0.35 + i * 0.12)) * size, 0.62 * size, 0.08, Coat(math::mix(OLIVE, BARK, i % 2 * 0.6)), vec2(1.0, 0.0), 0.22);
        }
    }

    void draw_ear(Canvas& canvas, vec2 at, vec2 tip, bool near) {
        canvas.limb(at, tip, 0.66 * size, 0.1, Coat(near ? OLIVE * 0.85 : BARK));
        if (near) {
            canvas.limb(math::mix(at, tip, 0.16), math::mix(at, tip, 0.72), 0.3 * size, 0.06, Coat(YELLOW * 0.85), vec2(1.0, 0.0), 0.0);
        }
    }

    void draw_head(Canvas& canvas, vec2 at, vec2 ahead, vec2 up, float time) override {
        float s = size;
        draw_ear(canvas, at + (up * 0.75 + ahead * 0.35) * s, at + (up * 2.75 + ahead * 0.25) * s, false);
        Coat face = Coat(OLIVE, OLIVE * 0.8, YELLOW, OLIVE, BARK, 0.0);
        vec2 hinge = at + (ahead * 0.55 - up * 0.45) * s;
        vec2 chin = at + (ahead * 2.55 - up * (0.62 + pose.mouth * 1.05)) * s;
        if (pose.mouth > 0.3) {
            canvas.limb(hinge + ahead * (0.3 * s), math::mix(hinge, chin, 0.86) + up * (0.3 * s), 0.42 * s, 0.24 * s, Coat(vec3(0.62, 0.28, 0.72)));
        }
        canvas.limb(hinge, chin, 0.5 * s, 0.27 * s, Coat(YELLOW));
        // cheek fur, over the neck
        canvas.limb(at - (ahead * 0.1 + up * 0.35) * s, at - (ahead * 1.2 + up * 1.15) * s, 0.7 * s, 0.1, Coat(YELLOW * 0.9), vec2(1.0, 0.0), 0.2);
        canvas.limb(at - ahead * (0.1 * s), at + ahead * (0.5 * s), 1.12 * s, 0.98 * s, face, up);
        vec2 nose = at + (ahead * 2.85 + up * 0.02) * s;
        canvas.limb(at + (ahead * 0.8 - up * 0.02) * s, nose, 0.78 * s, 0.43 * s, face, up);
        canvas.limb(nose + (ahead * 0.12 + up * 0.16) * s, nose + (ahead * 0.22 + up * 0.14) * s, 0.36 * s, 0.32 * s, Coat(NOSE), vec2(1.0, 0.0), 0.1);
        for (int i = 0; i < 3; ++i) { canvas.dot(at + (ahead * (1.35 + i * 0.55) - up * (0.56 - i * 0.07)) * s, 0.13 * s, vec3(1.0, 0.98, 0.88)); }
        canvas.dot(at + (ahead * 0.72 + up * 0.42) * s, 0.36 * s, vec3(0.42, 0.10, 0.07));
        canvas.dot(at + (ahead * 0.78 + up * 0.40) * s, 0.22 * s, vec3(1.0, 0.95, 0.25));
        vec2 ear = at + (up * 0.7 - ahead * 0.5) * s;
        vec2 tip = at + (up * 2.75 - ahead * 1.15) * s;
        draw_ear(canvas, ear, tip, true);
        canvas.dot(math::mix(ear, tip, 0.34) - ahead * (0.52 * s), 0.17 * s, SILVER);
        canvas.dot(math::mix(ear, tip, 0.56) - ahead * (0.42 * s), 0.17 * s, SILVER);
    }
}

const vec3 PERIWINKLE = vec3(0.42, 0.50, 0.98);
const vec3 CHARCOAL = vec3(0.185, 0.19, 0.285);
const vec3 WHITE = vec3(0.90, 0.92, 1.0);

class Devacor : Figure {
    Devacor(int facing) : Figure(facing) {
        size = 1.17;
        girth = 1.0;
        triumph = 0.32;
        body = Coat(PERIWINKLE, CHARCOAL * 1.25, CHARCOAL, WHITE, CHARCOAL * 1.2, 2.0);
        arm = Coat(PERIWINKLE, PERIWINKLE, PERIWINKLE * 0.8, PERIWINKLE, CHARCOAL * 1.2, 1.5);
        leg = Coat(PERIWINKLE, PERIWINKLE * 1.05, CHARCOAL * 1.3, PERIWINKLE, CHARCOAL * 1.2, 1.5);
        paw = Coat(CHARCOAL * 1.15);
        spine = Coat(CHARCOAL);
    }

    vec3 aura(float turn_of_it) override { return spectrum(turn_of_it); }

    void cuff(Canvas& canvas, vec2 at, vec2 hang, float g) override {
        for (int i = -1; i <= 1; ++i) {
            vec2 way = math::rotate(math::normalize(hang), i * 0.6);
            canvas.limb(out(at + way * 0.3), out(at + way * 1.35), 0.38 * g, 0.06, Coat(WHITE), vec2(1.0, 0.0), 0.16);
        }
    }

    void draw_tail(Canvas& canvas) override {
        Coat scales = Coat(PERIWINKLE * 0.95, PERIWINKLE * 0.8, CHARCOAL, PERIWINKLE, CHARCOAL * 1.2, 1.0);
        for (int i = tail.size() - 1; i > 0; --i) {
            vec2 way = math::normalize(tail[i - 1] - tail[i]);
            vec2 under = vec2(way.y, -way.x) * (turn >= 0.0 ? 1.0 : -1.0);
            float thick = (0.98 - i * 0.085) * size;
            if (i == 8) {
                for (int hair = -1; hair <= 1; ++hair) {
                    vec2 end = tail[i] + under * (hair * 0.75 * size) - way * (0.6 * size);
                    canvas.limb(tail[i - 1], end, 0.62 * size, 0.08, Coat(CHARCOAL * 1.1), vec2(1.0, 0.0), 0.2);
                }
                canvas.limb(tail[i - 1] - way * 0.5, tail[i], 0.16 * size, 0.05, Coat(WHITE), vec2(1.0, 0.0), 0.0);
            } else {
                canvas.limb(tail[i - 1], tail[i], thick + 0.08, thick, scales, under);
            }
        }
    }

    void draw_back(Canvas& canvas) override {
        vec2 back = math::normalize(chest - hip);
        vec2 behind = vec2(-back.y, back.x) * (turn >= 0.0 ? 1.0 : -1.0);
        spikes(canvas, hip + behind * size * 0.9, chest + back * size * 2.2 + behind * size * 0.75, math::normalize(behind - back * 0.85), 6, 1.25 * size, spine);
    }

    void draw_horn(Canvas& canvas, vec2 at, vec2 ahead, vec2 up, vec3 color) {
        float s = size;
        vec2 bend = at + (up * 0.95 - ahead * 1.15) * s;
        vec2 tip = bend + (up * 0.75 - ahead * 1.35) * s;
        canvas.limb(bend, tip, 0.27 * s, 0.05, Coat(color), up);
        canvas.limb(at, bend, 0.42 * s, 0.29 * s, Coat(color), up);
    }

    void draw_head(Canvas& canvas, vec2 at, vec2 ahead, vec2 up, float time) override {
        float s = size;
        draw_horn(canvas, at + (up * 1.0 + ahead * 0.25) * s, ahead, up, CHARCOAL * 0.9);
        Coat face = Coat(PERIWINKLE, CHARCOAL, PERIWINKLE * 0.85, PERIWINKLE, CHARCOAL, 0.0);
        vec2 hinge = at + (ahead * 0.45 - up * 0.5) * s;
        vec2 chin = at + (ahead * 1.95 - up * (0.72 + pose.mouth * 1.0)) * s;
        if (pose.mouth > 0.3) {
            canvas.limb(hinge + ahead * (0.3 * s), math::mix(hinge, chin, 0.8) + up * (0.34 * s), 0.44 * s, 0.24 * s, Coat(vec3(0.95, 0.36, 0.42)));
        }
        canvas.limb(hinge, chin, 0.5 * s, 0.32 * s, Coat(CHARCOAL * 1.25, WHITE, CHARCOAL * 1.25, WHITE, CHARCOAL, 0.0), up);
        canvas.limb(at - ahead * (0.15 * s), at + ahead * (0.45 * s), 1.08 * s, 0.98 * s, face, up);
        vec2 nose = at + (ahead * 2.15 - up * 0.12) * s;
        canvas.limb(at + (ahead * 0.75 - up * 0.08) * s, nose, 0.82 * s, 0.56 * s, face, up);
        canvas.limb(nose + up * (0.35 * s), nose + (up * 1.15 + ahead * 0.22) * s, 0.25 * s, 0.05, Coat(CHARCOAL), vec2(1.0, 0.0), 0.16);
        for (int i = 0; i < 2; ++i) { canvas.dot(at + (ahead * (1.35 + i * 0.7) - up * 0.62) * s, 0.13 * s, WHITE); }
        // the white cheek, in tufts
        for (int i = 0; i < 3; ++i) {
            canvas.limb(at + (ahead * 0.05 - up * (0.15 + i * 0.22)) * s, at - (ahead * (1.15 - i * 0.12) + up * (0.05 + i * 0.52)) * s, 0.42 * s, 0.06, Coat(WHITE), vec2(1.0, 0.0), 0.12);
        }
        vec2 ear = at + (up * 0.30 - ahead * 0.75) * s;
        vec2 ear_tip = at + (up * 0.55 - ahead * 2.5) * s;
        canvas.limb(ear, ear_tip, 0.42 * s, 0.06, Coat(CHARCOAL * 1.2));
        canvas.limb(math::mix(ear, ear_tip, 0.1), math::mix(ear, ear_tip, 0.7), 0.2 * s, 0.05, Coat(WHITE), vec2(1.0, 0.0), 0.0);
        canvas.dot(at + (ahead * 0.70 + up * 0.22) * s, 0.37 * s, INK);
        canvas.dot(at + (ahead * 0.78 + up * 0.18) * s, 0.24 * s, vec3(0.45, 1.0, 0.25));
        draw_horn(canvas, at + (up * 0.85 - ahead * 0.45) * s, ahead, up, CHARCOAL * 1.5);
    }

    // the winner's: fire in every colour there is, straight up
    void breathe(Canvas& canvas, float time, float strength) {
        vec2 back = math::normalize(chest - hip);
        vec2 look = dir(math::rotate(vec2(1.0, 0.0), pose.nod - pose.lean * 0.6));
        vec2 mouth = chest + back * (1.9 * size) + look * (3.1 * size);
        for (int i = 0; i < 14; ++i) {
            float k = math::fmod(time * 0.075 + i / 14.0, 1.0);
            vec2 sway = vec2(-look.y, look.x) * (math::sin(i * 2.4 + time * 0.35) * k * 1.9);
            canvas.glow(mouth + look * (k * 10.5) + sway, 0.55 + k * 2.3, spectrum(i * 0.9 + time * 0.1) * (strength * (1.0 - k) * 1.15));
        }
    }
}
