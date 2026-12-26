// A picture of coloured light, two pixels by three to a terminal cell, sent as sextants.
// Figures and light are drawn in the stage's own units (columns across, height above the floor); the panel in pixels.

using math::vec2;
using math::vec3;

const float OUTLINE = 0.23;
const vec3 INK = vec3(0.035, 0.02, 0.06);
const vec3 SUNLIGHT = vec3(1.0, 0.56, 0.28);

// five by five, row by row
const map<string, string> LETTERS = {
    "A": ".###.#...#######...##...#", "B": "####.#...#####.#...#####.", "D": "####.#...##...##...#####.",
    "E": "######....####.#....#####", "F": "######....####.#....#....", "G": ".#####....#..###...#.####",
    "H": "#...##...#######...##...#", "I": "#####..#....#....#..#####", "J": "..###...#....#.#..#..##..",
    "K": "#...##..#.###..#..#.#...#", "L": "#....#....#....#....#####", "N": "#...###..##.#.##..###...#",
    "O": ".###.#...##...##...#.###.", "P": "####.#...#####.#....#....", "R": "####.#...#####.#..#.#...#",
    "S": ".#####.....###.....#####.", "T": "#####..#....#....#....#..", "U": "#...##...##...##...#.###.",
    "V": "#...##...##...#.#.#...#..", "W": "#...##...##.#.###.###...#", " ": ".........................", "!": "..#....#....#.........#..", ".": ".....................#..."
};

string utf8(int code) {
    if (code < 0x10000) { return `${to_char(224 + (code >> 12))}${to_char(128 + ((code >> 6) & 63))}${to_char(128 + (code & 63))}`; }
    return `${to_char(240 + (code >> 18))}${to_char(128 + ((code >> 12) & 63))}${to_char(128 + ((code >> 6) & 63))}${to_char(128 + (code & 63))}`;
}

// What a limb is covered with: one colour on the side that faces front, another down the back, stripes between them
class Coat {
    vec3 base;
    vec3 front;
    vec3 back;
    vec3 seam;                  // the line between front and base
    vec3 stripe;
    float stripes = 0.0;        // how many along the limb

    Coat(vec3 all) { base = all; front = all; back = all; seam = all; stripe = all; }
    Coat(vec3 b, vec3 f, vec3 k, vec3 line, vec3 dark, float count) {
        base = b; front = f; back = k; seam = line; stripe = dark; stripes = count;
    }

    vec3 at(float side, float along) {
        if (side > 0.45) { return front; }
        if (side > 0.2) { return seam; }
        if (side < -0.55) { return back; }
        return stripes > 0.0 && math::sin(along * stripes * 6.2832 + side * 1.2) > 0.45 ? stripe : base;
    }
}

class Canvas {
    int cols = 0;
    int rows = 0;
    int w = 0;                  // pixels
    int h = 0;
    float sx = 1.0;             // pixels to a unit of the stage; a sextant's pixel is taller than it is wide
    float sy = 1.0;
    float floor_y = 0.0;        // the pixel row of the floor under the fighters
    array<vec3> light = [];
    array<int> letter = [];     // the character in a cell, 0 where the picture shows
    array<vec3> ink = [];
    array<int> no_letters = [];
    array<string> sextants = [];
    bool flat = false;          // figures as bare silhouettes
    vec3 flat_color = INK;

    Canvas(int columns, int lines, float stage_width) {
        cols = columns;
        rows = lines;
        w = cols * 2;
        h = rows * 3;
        sx = w / stage_width;
        sy = sx * 0.75;
        floor_y = h - 5.6 * sy;
        light.resize(w * h, INK);
        ink.resize(cols * rows, INK);
        no_letters.resize(cols * rows, 0);
        letter = no_letters;
        for (int bits = 0; bits < 64; ++bits) {
            if (bits == 0)       { sextants.push(" "); }
            else if (bits == 21) { sextants.push(utf8(0x258C)); }
            else if (bits == 42) { sextants.push(utf8(0x2590)); }
            else if (bits == 63) { sextants.push(utf8(0x2588)); }
            else { sextants.push(utf8(0x1FB00 + bits - 1 - (bits > 21 ? 1 : 0) - (bits > 42 ? 1 : 0))); }
        }
    }

    float top() { return floor_y / sy; }
    vec2 pixel(vec2 at) { return vec2(at.x * sx, floor_y - at.y * sy); }
    vec2 place(int x, int y) { return vec2((x + 0.5) / sx, (floor_y - y - 0.5) / sy); }

    void begin(const array<vec3>& backdrop) {
        light = backdrop;
        letter = no_letters;
    }

    // a rounded limb from a to b, lit from the front and rimmed by the sun behind it; `front` points to its front side
    void limb(vec2 a, vec2 b, float ra, float rb, const Coat& coat, vec2 front = vec2(1.0, 0.0), float outline = OUTLINE) {
        float reach = math::max(ra, rb) + outline;
        vec2 low = pixel(vec2(math::min(a.x, b.x) - reach, math::max(a.y, b.y) + reach));
        vec2 high = pixel(vec2(math::max(a.x, b.x) + reach, math::min(a.y, b.y) - reach));
        int x0 = math::max(math::ifloor(low.x), 0);
        int x1 = math::min(math::ifloor(high.x), w - 1);
        int y1 = math::min(math::ifloor(high.y), h - 1);
        vec2 along = b - a;
        float length2 = math::max(math::dot(along, along), 0.0001);
        float grow = rb - ra;
        for (int y = math::max(math::ifloor(low.y), 0); y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                vec2 p = place(x, y) - a;
                float t = math::clamp(math::dot(p, along) / length2, 0.0, 1.0);
                vec2 off = p - along * t;
                float r = ra + grow * t;
                float d2 = math::dot(off, off);
                if (d2 >= (r + outline) * (r + outline)) { continue; }
                if (flat) {
                    light[y * w + x] = flat_color;
                } else if (d2 >= r * r) {
                    light[y * w + x] = INK;
                } else {
                    float round = math::sqrt(1.0 - d2 / (r * r));
                    float up = off.y / r;
                    float rim = (1.0 - round) * math::max(up + 0.25, 0.0);
                    light[y * w + x] = coat.at(math::dot(off, front) / r, t) * (0.62 + 0.38 * round + 0.2 * up) + SUNLIGHT * (rim * 0.45);
                }
            }
        }
    }

    // light added along a line, brightest on it
    void beam(vec2 a, vec2 b, float radius, vec3 color) {
        vec2 low = pixel(vec2(math::min(a.x, b.x) - radius, math::max(a.y, b.y) + radius));
        vec2 high = pixel(vec2(math::max(a.x, b.x) + radius, math::min(a.y, b.y) - radius));
        int x0 = math::max(math::ifloor(low.x), 0);
        int x1 = math::min(math::ifloor(high.x), w - 1);
        int y1 = math::min(math::ifloor(high.y), h - 1);
        vec2 along = b - a;
        float length2 = math::max(math::dot(along, along), 0.0001);
        for (int y = math::max(math::ifloor(low.y), 0); y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                vec2 p = place(x, y) - a;
                float t = math::clamp(math::dot(p, along) / length2, 0.0, 1.0);
                vec2 off = p - along * t;
                float near = 1.0 - math::dot(off, off) / (radius * radius);
                if (near > 0.0) { light[y * w + x] += color * (near * near); }
            }
        }
    }

    // a small round mark with no outline: an eye, a ring, a tooth
    void dot(vec2 at, float radius, vec3 color) {
        vec2 low = pixel(at + vec2(-radius, radius));
        vec2 high = pixel(at + vec2(radius, -radius));
        box(math::ifloor(low.x + 0.5), math::ifloor(low.y + 0.5), math::max(math::ifloor(high.x + 0.5), math::ifloor(low.x + 0.5) + 1),
            math::max(math::ifloor(high.y + 0.5), math::ifloor(low.y + 0.5) + 1), flat ? flat_color : color);
    }

    void glow(vec2 at, float radius, vec3 color) { beam(at, at, radius, color); }

    // a soft dark oval on the floor
    void shadow(vec2 at, vec2 size, float strength) {
        vec2 low = pixel(at + vec2(-size.x, size.y));
        vec2 high = pixel(at + vec2(size.x, -size.y));
        int x1 = math::min(math::ifloor(high.x), w - 1);
        for (int y = math::max(math::ifloor(low.y), 0); y <= math::min(math::ifloor(high.y), h - 1); ++y) {
            for (int x = math::max(math::ifloor(low.x), 0); x <= x1; ++x) {
                vec2 off = (place(x, y) - at) / size;
                float near = 1.0 - math::dot(off, off);
                if (near > 0.0) { light[y * w + x] *= 1.0 - strength * math::min(near * 2.0, 1.0); }
            }
        }
    }

    // the wet floor gives back what stands on it, between two columns of the stage
    void reflect(float from, float to, float strength) {
        int base = math::ifloor(floor_y) + 1;
        int x0 = math::max(math::ifloor(from * sx), 0);
        int x1 = math::min(math::ifloor(to * sx), w - 1);
        for (int y = base; y < h; ++y) {
            int back = (base - 1 - (y - base) * 3 / 2) * w;
            float k = strength * (1.0 - (y - base) / float(h - base));
            for (int x = x0; x <= x1; ++x) { light[y * w + x] = math::mix(light[y * w + x], light[back + x], k); }
        }
    }

    void box(int x0, int y0, int x1, int y1, vec3 color, float cover = 1.0) {
        for (int y = math::max(y0, 0); y < math::min(y1, h); ++y) {
            for (int x = math::max(x0, 0); x < math::min(x1, w); ++x) {
                light[y * w + x] = math::mix(light[y * w + x], color, cover);
            }
        }
    }

    // big letters around a point of the picture, `size` pixels to a dot, each as wide as it needs
    void word(string text, int x, int y, int size, vec3 color, float cover = 1.0) {
        int tall = math::max((size * 3 + 2) / 4, 1);
        array<int> starts = [];
        int wide = 0;
        for (int i = 0; i < text.size(); ++i) {
            string dots = LETTERS[text.substr(i, 1)];
            int first = 4;
            int last = 1;
            for (int d = 0; d < dots.size(); ++d) {
                if (dots[d] == '#') {
                    first = math::min(first, d % 5);
                    last = math::max(last, d % 5);
                }
            }
            first = math::min(first, last);
            starts.push(wide - first);
            wide += last - first + 2;
        }
        int left = x - (wide - 1) * size / 2;
        for (int pass = 0; pass < 2; ++pass) {
            int drop = pass == 0 ? math::max(size / 3, 1) : 0;
            for (int i = 0; i < text.size(); ++i) {
                string dots = LETTERS[text.substr(i, 1)];
                for (int d = 0; d < dots.size(); ++d) {
                    if (dots[d] != '#') { continue; }
                    int px = left + (starts[i] + d % 5) * size + drop;
                    int py = y + (d / 5 * 2 - 5) * tall / 2 + drop;
                    box(px, py, px + size, py + tall, pass == 0 ? INK : color, cover);
                }
            }
        }
    }

    void say(int col, int row, string text, vec3 color) {
        for (int i = 0; i < text.size(); ++i) {
            int cell = row * cols + col + i;
            if (col + i < 0 || col + i >= cols || row < 0 || row >= rows) { continue; }
            letter[cell] = int(text[i]);
            ink[cell] = color;
        }
    }

    // `shake` moves the whole picture by pixels; `tear` pulls its rows apart as a tape does when it is wound back
    array<string> develop(int shake_x, int shake_y, float tear) {
        array<int> lines = [];
        for (int row = 0; row < rows; ++row) { lines.push(row); }
        return parallel_transform(lines, [&](int row) { return sextant_row(row, shake_x, shake_y, tear); });
    }

    string sextant_row(int row, int shake_x, int shake_y, float tear) {
        string result = "";
        int ink_now = -1;
        int paper_now = -1;
        array<int> starts = [0, 0, 0];
        array<int> shifts = [0, 0, 0];
        for (int line = 0; line < 3; ++line) {
            int y = row * 3 + line;
            starts[line] = math::clamp(y + shake_y, 0, h - 1) * w;
            float pull = tear * (math::sin(y * 0.9 + tear * 40.0) + (y % 23 < 3 ? 2.0 : 0.0));
            shifts[line] = shake_x + math::ifloor(pull + 0.5);
        }
        array<vec3> six = [INK, INK, INK, INK, INK, INK];
        array<float> bright = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
        for (int col = 0; col < cols; ++col) {
            float darkest = 1000.0;
            float brightest = -1.0;
            for (int i = 0; i < 6; ++i) {
                int line = i / 2;
                vec3 c = light[starts[line] + math::clamp(col * 2 + (i & 1) + shifts[line], 0, w - 1)];
                float b = c.x * 0.3 + c.y * 0.59 + c.z * 0.11;
                six[i] = c;
                bright[i] = b;
                darkest = math::min(darkest, b);
                brightest = math::max(brightest, b);
            }
            int mark = letter[row * cols + col];
            float split = mark == 0 && brightest - darkest > 0.02 ? (darkest + brightest) * 0.5 : 1000.0;
            int bits = 0;
            int lit = 0;
            vec3 over = vec3(0.0, 0.0, 0.0);
            vec3 under = vec3(0.0, 0.0, 0.0);
            for (int i = 0; i < 6; ++i) {
                if (bright[i] > split) {
                    bits += 1 << i;
                    lit += 1;
                    over += six[i];
                } else {
                    under += six[i];
                }
            }
            int paper = packed(under / float(6 - lit));
            if (paper != paper_now) {
                result += `\x1b[48;2;${paper >> 16};${(paper >> 8) & 255};${paper & 255}m`;
                paper_now = paper;
            }
            if (mark != 0 || lit > 0) {
                int pen = packed(mark != 0 ? ink[row * cols + col] : over / float(lit));
                if (pen != ink_now) {
                    result += `\x1b[38;2;${pen >> 16};${(pen >> 8) & 255};${pen & 255}m`;
                    ink_now = pen;
                }
            }
            if (mark != 0) { result += to_char(mark); } else { result += sextants[bits]; }
        }
        return result;
    }

    int packed(vec3 c) {
        return (math::clamp(int(c.x * 255.0), 0, 255) << 16) + (math::clamp(int(c.y * 255.0), 0, 255) << 8) +
               math::clamp(int(c.z * 255.0), 0, 255);
    }
}
