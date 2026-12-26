// 3  THE WELL. Under the line there is a shaft that turns as it goes down, and its walls are this film's own source. What
// the light passes stays lit.

int PAGE_W = 22;               // letters across a wall
array<int> PAGE;               // PAGE_W letters a line, the font's glyph numbers; + 256 x the colour of the word
int PAGE_LINES = 0;
array<int> INK_SUM;            // the ink above each dot in its column, so the ink of any stretch is one subtraction
array<string> KEYWORDS = ["float", "int", "void", "for", "if", "else", "return", "array", "class", "auto", "string", "bool", "import", "while", "override"];

// the source as wall paper: each line cut into walls' widths, words coloured as an editor colours them
void bake_page(array<string> files) {
	PAGE = [];
	for (const auto& f : files) {
		string text = string::replace(string::replace(file::read(root_script_dir() + "/" + f), "\r", ""), "\t", "  ");
		for (const auto& line : text.split("\n")) {
			if (line.size() == 0) { continue; }
			array<int> ink = ink_of(line);
			for (int from = 0; from < line.size(); from += PAGE_W) {
				for (int i = 0; i < PAGE_W; ++i) {
					int c = from + i < line.size() ? cast<int>(line[from + i]) - 32 : 0;
					PAGE.push(c <= 0 || c > 94 ? 0 : c + 256 * ink[from + i]);
				}
			}
		}
	}
	PAGE_LINES = PAGE.size() / PAGE_W;
	int rows = PAGE_LINES * 9;
	INK_SUM.resize(PAGE_W * 6 * (rows + 1));
	for (int d = 0; d < PAGE_W * 6; ++d) {
		int at = d * (rows + 1);
		int sum = 0;
		for (int line = 0; line < PAGE_LINES; ++line) {
			int bits = d % 6 < 5 ? FONT[(PAGE[line * PAGE_W + d / 6] & 255) * 5 + d % 6] : 0;
			for (int bit = 0; bit < 9; ++bit) {
				INK_SUM[at] = sum;
				++at;
				if (bit < 8) { sum += (bits >> bit) & 1; }
			}
		}
		INK_SUM[at] = sum;
	}
}

// 0 plain, 1 a keyword, 2 a number, 3 a comment, 4 a string, 5 a call
array<int> ink_of(string line) {
	array<int> result;
	int n = line.size();
	result.resize(n);
	int i = 0;
	while (i < n) {
		char c = line[i];
		if (c == '/' && i + 1 < n && line[i + 1] == '/') {
			while (i < n) { result[i] = 3; ++i; }
		} else if (c == '"') {
			result[i] = 4;
			++i;
			while (i < n && line[i] != '"') { result[i] = 4; ++i; }
			if (i < n) { result[i] = 4; ++i; }
		} else if (c >= '0' && c <= '9') {
			while (i < n && ((line[i] >= '0' && line[i] <= '9') || line[i] == '.')) { result[i] = 2; ++i; }
		} else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
			int from = i;
			while (i < n && ((line[i] >= 'a' && line[i] <= 'z') || (line[i] >= 'A' && line[i] <= 'Z') || line[i] == '_' || (line[i] >= '0' && line[i] <= '9'))) { ++i; }
			int ink = KEYWORDS.contains(line.substr(from, i - from)) ? 1 : (i < n && line[i] == '(' ? 5 : 0);
			for (int k = from; k < i; ++k) { result[k] = ink; }
		} else { ++i; }
	}
	return result;
}

array<float> INK_R = [0.75, 1.40, 0.16, 0.10, 1.10, 1.20];
array<float> INK_G = [0.72, 0.28, 0.90, 0.42, 0.62, 0.86];
array<float> INK_B = [0.95, 0.16, 1.60, 0.44, 0.10, 0.22];

float W_CAM = 0.0;             // how far down the camera is
float W_LIGHT = 0.0;           // and the light
float W_LX = 0.0;
float W_LY = 0.0;
float W_FLOOR = 0.0;           // where the shaft ends
float W_FOCAL = 1.0;
float W_BLUR = 0.0;            // how far the walls move while the shutter is open
array<float> W_AX;             // the camera's right, up and forward, each x y z
float W_KEEP = 0.0;            // the glow the light leaves in the letters
float W_POWER = 1.0;
float W_TURN = 0.0;            // how far the shaft turns, a unit down
float W_BEND = 0.0;            // and how far it swings aside

// the middle of the shaft at a depth, as seen from the camera's own
float well_x(float z) { return W_BEND * (math::sin(z * 0.11) - math::sin(W_CAM * 0.11)); }
float well_y(float z) { return W_BEND * (math::cos(z * 0.083) - math::cos(W_CAM * 0.083)); }

void well_strip(array<float>& s) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float ax = W_AX[0]; float ay = W_AX[1]; float az = W_AX[2];
	float bx = W_AX[3]; float by = W_AX[4]; float bz = W_AX[5];
	float cx = W_AX[6]; float cy = W_AX[7]; float cz = W_AX[8];
	int line_count = PAGE_LINES;
	float letters = PAGE_W * 0.5;       // a wall is two units wide
	int wall_w = PAGE_W;
	int dots = PAGE_W * 6;
	int rows = PAGE_LINES * 9;
	float blur = W_BLUR * letters * 4.5;
	float foot = px * W_FOCAL * letters * 4.5;
	float turn = W_TURN;
	int o = 0;
	for (int k = 0; k < 3; ++k) {
		float v = 1.0 - (row * 3 + k + 0.5) * 2.0 / h;
		for (int x = 0; x < w; ++x) {
			float u = (x + 0.5 - w * 0.5) * px;
			float dx = ax * u + bx * v + cx;
			float dy = ay * u + by * v + cy;
			float dz = az * u + bz * v + cz;
			// out to the wall: the shaft turns and swings with depth, so the way is found in a few steps, each to the wall
			// as it stands where the last step ended
			float t = 0.0;
			float hx = 0.0;
			float hy = 0.0;
			float z = W_CAM;
			float qx = 0.0;
			float qy = 0.0;
			float flat = math::sqrt(dx * dx + dy * dy) + 0.0001;
			float slope = 1.0 / (flat + (dz < 0.0 ? 0.0 - dz : dz) * (0.35 + W_BEND * 0.12));
			for (int i = 0; i < 16; ++i) {
				z = W_CAM + dz * t;
				float a = z * turn;
				float c = math::cos(a);
				float sn = math::sin(a);
				hx = dx * t - well_x(z);
				hy = dy * t - well_y(z);
				qx = hx * c + hy * sn;
				qy = hy * c - hx * sn;
				float wx = qx < 0.0 ? 0.0 - qx : qx;
				float wy = qy < 0.0 ? 0.0 - qy : qy;
				float gap = 1.0 - (wx > wy ? wx : wy);
				if (gap < 0.004) { break; }
				t += gap * slope * 1.15 + 0.001;
			}
			t = t > 60.0 ? 60.0 : t;
			float wx = qx < 0.0 ? 0.0 - qx : qx;
			float wy = qy < 0.0 ? 0.0 - qy : qy;
			bool side = wx > wy;
			int wall = side ? (qx > 0.0 ? 0 : 2) : (qy > 0.0 ? 1 : 3);
			float across = side ? (qx > 0.0 ? 0.0 - qy : qy) : (qy > 0.0 ? qx : 0.0 - qx);
			float wet = 1.0;
			if (z > W_FLOOR) {
				z = 2.0 * W_FLOOR - z;
				wet = 0.45;
			}
			// the letters here: all the ink that passes this pixel while the shutter is open
			float far = t * 0.42;
			float ly = (z * letters * 0.5 + wall * 137.0 + 4000.0) * 9.0;
			float long = blur + t * t * foot;
			ly = ly - math::floor(ly / rows) * rows;
			float ink = 0.0;
			float wide = t * px * letters * 1.5;
			float lx = (across + 1.0) * letters * 6.0 - wide;
			for (int m = 0; m < 2; ++m) {
				int dot = lx < 0.0 ? 0 : (lx >= dots ? dots - 1 : cast<int>(lx));
				int column = dot * (rows + 1);
				int y = cast<int>(ly);
				float before = INK_SUM[column + y] + (INK_SUM[column + y + 1] - INK_SUM[column + y]) * (ly - y);
				float to = ly + long;
				float after = 0.0;
				if (to >= rows) {
					to -= rows;
					after = INK_SUM[column + rows];
				}
				y = cast<int>(to);
				after += INK_SUM[column + y] + (INK_SUM[column + y + 1] - INK_SUM[column + y]) * (to - y);
				ink += (after - before) / long;
				lx += wide * 2.0;
			}
			ink *= 0.5;
			int col = cast<int>((across + 1.0) * letters);
			col = col < 0 ? 0 : (col >= wall_w ? wall_w - 1 : col);
			int kind = PAGE[(cast<int>((ly + long * 0.5) * 0.111111) % line_count) * wall_w + col] >> 8;
			// far letters are smaller than a pixel: their grey
			float grey = far > 1.0 ? 1.0 : far * far;
			ink += (0.22 - ink) * grey;
			float ex = W_LX - hx;
			float ey = W_LY - hy;
			float ez = W_LIGHT - z;
			float d2 = ex * ex + ey * ey + ez * ez;
			float lit = W_POWER / (d2 * math::sqrt(d2) + 0.10);
			// what it has passed keeps some of its light, and a band of it runs down ahead on the beat
			float since = ez;
			float own = since > 0.0 ? W_KEEP * math::exp(since * -0.42) : 0.0;
			float ahead = z - W_LIGHT - WELL_BAND;
			ahead = ahead < 0.0 ? 0.0 - ahead : ahead;
			own += ahead < 0.9 ? (0.9 - ahead) * WELL_BAND_K : 0.0;
			own += since > -0.35 && since < 0.35 ? (0.35 - (since < 0.0 ? 0.0 - since : since)) * 2.0 * W_POWER : 0.0;
			float stone = 0.008 + 0.05 * noise(across * 60.0 + wall * 50.0, z * 60.0);
			// the corners are dark
			float corner = (across < 0.0 ? 0.0 - across : across);
			corner = 1.0 - corner * corner * corner * corner * 0.75;
			float a = lit * stone * corner;
			float bright = ink * (lit * 0.5 + own * 1.5) * corner;
			s[o] = (a * 1.0 + bright * INK_R[kind]) * wet;
			s[o + 1] = (a * 0.56 + bright * INK_G[kind] * 0.86) * wet;
			s[o + 2] = (a * 0.24 + bright * INK_B[kind] * 0.72) * (wet < 1.0 ? wet * 1.3 : 1.0);
			o += 3;
		}
	}
	sprites_strip(s, false);
}

float WELL_BAND = 0.0;         // how far under the light the band is, and how bright
float WELL_BAND_K = 0.0;

class WellShot : Shot {
	WellShot() : Shot("the well", 4, SLOW) {}

	float depth(float t) { return 2.4 * t + 2.4 * t * t; }

	// a point of the shaft on the screen: x, y and how near (1 / distance), or nearness 0 behind the camera
	array<float> project(float x, float y, float z) {
		float rz = z - W_CAM;
		float a = W_AX[0] * x + W_AX[1] * y + W_AX[2] * rz;
		float b = W_AX[3] * x + W_AX[4] * y + W_AX[5] * rz;
		float c = W_AX[6] * x + W_AX[7] * y + W_AX[8] * rz;
		c /= W_FOCAL * W_FOCAL;
		if (c < 0.05) { return [0.0, 0.0, 0.0]; }
		return [a / c, b / c, 1.0 / c];
	}

	void prepare(float t) override {
		float len = seconds();
		float b = t / BEAT;
		W_LIGHT = depth(t);
		W_FLOOR = depth(len);
		float end = smooth(len - 2.0, len, t);
		float away = 2.5 - 0.7 * smooth(0.0, 3.0, t) + 1.4 * end;
		W_CAM = W_LIGHT - away;
		W_TURN = 0.17 * smooth(0.0, 2.5, t) * (1.0 - end);
		W_BEND = 0.9 * smooth(0.5, 3.0, t) * (1.0 - smooth(len - 3.0, len - 0.6, t));
		float mx = well_x(W_LIGHT);
		float my = well_y(W_LIGHT);
		W_LX = mx + 0.34 * math::sin(t * 3.1) * (1.0 - end) + 0.20 * end;
		W_LY = my + 0.30 * math::cos(t * 2.6) * (1.0 - end) - 0.15 * end;
		W_BLUR = (2.4 + 4.8 * t) / 30.0 * 0.36;
		W_KEEP = 0.60 + 0.45 * falloff(3.0 * fract(b));
		W_POWER = 1.0 + 0.6 * falloff(4.0 * fract(b));
		WELL_BAND = 1.0 + 11.0 * fract(b * 0.5 + 0.5);
		WELL_BAND_K = 1.3 * (1.0 - fract(b * 0.5 + 0.5)) * smooth(0.5, 2.0, b);
		// the camera looks down the shaft after the light, sways, and rolls as the fall quickens
		float roll = 0.5 * math::sin(t * 0.7) + 0.13 * t * smooth(1.0, 6.0, t) * (1.0 - smooth(len - 3.0, len, t));
		float yaw = mx / away * 0.55 + W_LX * 0.10;
		float pitch = my / away * 0.55 + W_LY * 0.10;
		float focal = 0.95 - 0.33 * smooth(2.0, len - 2.0, t) + 0.10 * falloff(fract(b) * 5.0) * smooth(4.0, 8.0, b);
		float cr = math::cos(roll);
		float sr = math::sin(roll);
		W_FOCAL = focal;
		W_AX = [cr, sr, 0.0 - yaw * cr - pitch * sr, 0.0 - sr, cr, yaw * sr - pitch * cr, yaw * focal, pitch * focal, focal];
		EXPOSURE = 1.45;
		GLOW = 0.40;
		KNEE = 0.8;
		FADE = smooth(-0.6, 0.5, b);
		SPLIT = 3.0 * smooth(3.0, 8.5, t);
		sprites_clear();
		// sparks it sheds, streaming past the camera
		for (int i = 0; i < 130; ++i) {
			float life = 0.8;
			float at = t + hash1(i) * life;
			float age = fract(at / life) * life;
			int born = math::ifloor(at / life);
			float t0 = t - age;
			if (t0 < 0.0) { continue; }
			float ang = hash1(i * 7 + born * 131) * math::tau;
			float speed = 0.3 + 0.9 * hash1(i * 13 + born * 17);
			float z = depth(t0) + age * (0.8 + t0 * 3.4);
			auto p = project(well_x(z) + math::cos(ang) * speed * age, well_y(z) + math::sin(ang) * speed * age, z);
			if (p[2] <= 0.0) { continue; }
			float k = (1.0 - age / life) * 1.8;
			float size = 0.012 * p[2];
			sprite(0, p[0], p[1], size, size, 3.0 * k, 1.5 * k, 0.5 * k, 0.0);
		}
		light_at(W_LIGHT, 1.0);
		// and the other light, coming up to meet it
		if (W_FLOOR > W_LIGHT) { light_at(2.0 * W_FLOOR - W_LIGHT, 0.6); }
	}

	void light_at(float z, float k) {
		auto p = project(W_LX, W_LY, z);
		if (p[2] <= 0.0) { return; }
		sprite(0, p[0], p[1], 0.60 * p[2], 0.60 * p[2], 0.7 * k, 0.36 * k, 0.12 * k, 0.0);
		sprite(2, p[0], p[1], 0.075 * p[2], 0.15 * p[2], 8.0 * k, 5.2 * k, 2.4 * k, 1.0);
	}

	void paint(array<array<float>>& target) override { brush(target, Brush::WELL); }
}
