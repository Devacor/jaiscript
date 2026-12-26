// Where they fight: a shrine gate at dusk, painted once. Every row is its own job.

import "canvas.jai";

using math::vec2;
using math::vec3;

const float HORIZON = 3.1;

float smooth(float from, float to, float x) {
    float t = math::clamp((x - from) / (to - from), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

float ridge(float x, float seed, float rough) {
    return math::sin(x * 0.21 + seed) * 0.9 + math::sin(x * 0.53 + seed * 2.3) * 0.45 +
           math::sin(x * 1.7 + seed * 4.1) * 0.16 * rough + math::sin(x * 4.3 + seed) * 0.07 * rough;
}

vec3 sky(vec2 p, float top) {
    float up = math::clamp((p.y - HORIZON) / (top - HORIZON), 0.0, 1.0);
    vec3 color = math::mix(vec3(1.0, 0.52, 0.27), vec3(0.80, 0.22, 0.36), smooth(0.0, 0.34, up));
    color = math::mix(color, vec3(0.29, 0.11, 0.36), smooth(0.28, 0.66, up));
    color = math::mix(color, vec3(0.07, 0.045, 0.17), smooth(0.6, 1.0, up));

    float from_sun = math::distance(p, vec2(23.0, 11.6));
    color += vec3(0.55, 0.20, 0.08) * math::exp(-from_sun * from_sun * 0.007);
    if (from_sun < 7.4) {
        vec3 disc = math::mix(vec3(1.0, 0.33, 0.22), vec3(1.0, 0.86, 0.50), smooth(5.0, 18.5, p.y));
        color = math::mix(disc, color, smooth(7.15, 7.4, from_sun));
    }

    // long flat clouds, lit from below
    float drift = math::sin(p.x * 0.19 + p.y * 1.3) + math::sin(p.x * 0.07 - p.y * 2.1 + 1.7) + math::sin(p.x * 0.43 + p.y * 3.4) * 0.35;
    float band = smooth(0.75, 1.9, drift) * smooth(4.0, 7.0, p.y) * (1.0 - smooth(14.0, 24.0, p.y));
    return math::mix(color, vec3(0.93, 0.40, 0.33) * (1.1 - up * 0.8), band * 0.62);
}

vec3 hills(vec2 p, vec3 color) {
    float from_peak = math::abs(p.x - 35.5);
    float peak = HORIZON + 8.6 * math::exp(-from_peak * 0.125) - 0.4 + math::sin(p.x * 2.9) * 0.09;
    if (from_peak < 0.9) { peak = math::min(peak, HORIZON + 7.35); }
    if (p.y < peak) {
        vec3 slope = math::mix(vec3(0.62, 0.24, 0.40), vec3(0.34, 0.15, 0.38), smooth(3.0, 10.0, p.y));
        float snow = HORIZON + 5.3 + math::sin(p.x * 3.1) * 0.5 + math::sin(p.x * 7.3) * 0.25;
        color = p.y > snow ? vec3(0.98, 0.72, 0.66) * (p.x < 35.5 ? 1.0 : 0.72) : slope;
    }
    if (p.y < HORIZON + 1.9 + ridge(p.x, 0.4, 0.6)) { color = vec3(0.34, 0.12, 0.30); }
    if (p.y < HORIZON + 0.85 + ridge(p.x, 2.9, 2.6) * 0.75) { color = vec3(0.17, 0.065, 0.19); }
    return color;
}

// the gate: two leaning posts, a beam through them and a curved lintel over both
vec3 gate(vec2 p, vec3 color) {
    float side = math::abs(p.x - 23.0);
    float curve = side * side * 0.0085;
    vec3 wood = vec3(0.0, 0.0, 0.0);
    float post = side - 12.0 + p.y * 0.045;
    if (math::abs(post) < 0.92 && p.y < 19.0) {
        wood = vec3(0.60, 0.115, 0.10) * (0.55 + 0.75 * smooth(0.92, -0.92, post));
        if (p.y < HORIZON - 0.6) { wood = vec3(0.10, 0.05, 0.10); }
    }
    if (math::abs(p.y - 15.6) < 0.62 && side < 14.2) { wood = vec3(0.56, 0.105, 0.10) * (p.y > 15.95 ? 1.35 : 0.8); }
    if (side < 0.85 && p.y > 15.6 && p.y < 18.9) { wood = vec3(0.17, 0.10, 0.12); }
    if (math::abs(p.y - 19.2 - curve) < 0.75 && side < 16.4) { wood = vec3(0.64, 0.12, 0.10) * (p.y - 19.2 - curve > 0.3 ? 1.3 : 0.75); }
    if (math::abs(p.y - 20.35 - curve * 1.15) < 0.42 && side < 17.4) { wood = vec3(0.12, 0.06, 0.13); }
    if (wood.x == 0.0) { return color; }
    return wood + SUNLIGHT * (0.10 * math::exp(-side * 0.09));
}

vec3 ground(vec2 p) {
    float depth = HORIZON + 0.25 - p.y;
    float far = 1.0 / depth;
    float across = (p.x - 23.0) * far;
    float plank = across * 1.15 - math::floor(across * 1.15);
    vec3 color = math::mix(vec3(0.20, 0.085, 0.17), vec3(0.075, 0.04, 0.11), smooth(0.0, 6.5, depth));
    color *= 0.92 + 0.16 * math::sin(math::floor(across * 1.15) * 12.9);
    if (plank < 0.05 && depth > 1.2) { color *= 0.72; }

    // the sun and the posts, given back by the wet boards
    float streak = math::exp(-across * across * 3.0) * (0.55 + 0.45 * math::sin(p.y * 9.0 + math::sin(p.x * 1.1) * 1.5));
    color += vec3(0.95, 0.42, 0.22) * (streak * 0.50 * math::exp(-depth * 0.26));
    float posts = math::abs(math::abs(p.x - 23.0) - 12.2 - depth * 0.25);
    if (posts < 0.9) { color += vec3(0.16, 0.02, 0.02) * math::exp(-depth * 0.35); }
    return color;
}

vec3 lantern(vec2 p, float x, vec3 color) {
    vec2 off = p - vec2(x, 13.6);
    color += vec3(0.62, 0.26, 0.07) * math::exp(-math::dot(off, off) * 0.09);
    if (math::abs(off.x) < 0.09 && off.y > 1.7) { return INK; }
    vec2 round = off / vec2(1.25, 1.75);
    float near = math::dot(round, round);
    if (near < 1.0) {
        float rib = math::sin(off.y * 9.0) > 0.75 ? 0.78 : 1.0;
        color = math::mix(vec3(1.0, 0.86, 0.52), vec3(0.95, 0.42, 0.14), near) * rib;
    }
    if (math::abs(off.x) < 0.62 && math::abs(math::abs(off.y) - 1.75) < 0.22) { color = INK; }
    return color;
}

array<vec3> paint_arena(const Canvas& canvas) {
    array<int> lines = [];
    for (int y = 0; y < canvas.h; ++y) { lines.push(y); }
    float top = canvas.top();
    auto painted = parallel_transform(lines, [&](int y) {
        array<vec3> line = [];
        for (int x = 0; x < canvas.w; ++x) {
            vec2 p = canvas.place(x, y);
            vec3 color = p.y > HORIZON ? hills(p, sky(p, top)) : ground(p);
            color = lantern(p, 4.6, lantern(p, 41.4, gate(p, color)));
            vec2 corner = vec2(p.x / 23.0 - 1.0, 0.0);
            line.push(color * (1.0 - 0.28 * corner.x * corner.x * corner.x * corner.x));
        }
        return line;
    });
    array<vec3> result = [];
    for (const auto& line : painted) { for (const vec3& color : line) { result.push(color); } }
    return result;
}
