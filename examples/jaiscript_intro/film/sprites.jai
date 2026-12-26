// Sprites: soft lights, discs and leaves over a picture. A shot fills the arrays on the main thread, then every strip
// draws the ones that touch it.

array<float> SP_X;             // the middle, in screen units: -1.5 to 1.5 across, 1 to -1 down
array<float> SP_Y;
array<float> SP_RX;            // half sizes
array<float> SP_RY;
array<float> SP_R;
array<float> SP_G;
array<float> SP_B;
array<float> SP_COVER;         // 0 adds its light, 1 hides what lies behind it
float SP_REACH = 1.0;          // how far out one is still kept, in screens
array<int> SP_KIND;            // 0 a glow, 1 a disc, 2 a cell of light, 3 a bird, 4 a drop of water
array<float> SP_WING;          // how high a bird holds its wings, -1 to 1; for a drop, the way to the light
array<float> SP_LEAN;

void sprites_clear() {
	SP_X = [];
	SP_Y = [];
	SP_RX = [];
	SP_RY = [];
	SP_R = [];
	SP_G = [];
	SP_B = [];
	SP_COVER = [];
	SP_KIND = [];
	SP_WING = [];
	SP_LEAN = [];
}

void sprite(int kind, float x, float y, float rx, float ry, float r, float g, float b, float cover) {
	if (y + ry < -1.0 * SP_REACH || y - ry > SP_REACH || x + rx < (0.0 - WIDE - 0.1) * SP_REACH || x - rx > (WIDE + 0.1) * SP_REACH) { return; }
	SP_X.push(x);
	SP_Y.push(y);
	SP_RX.push(rx);
	SP_RY.push(ry);
	SP_R.push(r);
	SP_G.push(g);
	SP_B.push(b);
	SP_COVER.push(cover);
	SP_KIND.push(kind);
	SP_WING.push(0.0);
	SP_LEAN.push(0.0);
}

void bird(float x, float y, float size, float wing, float r, float g, float b, float cover) {
	int before = SP_X.size();
	sprite(3, x, y, size, size, r, g, b, cover);
	if (SP_X.size() > before) { SP_WING[before] = wing; }
}

// a drop is a lens: dark in the middle, bright at its rim, and the light it bends gathers on the side away from the lamp
void drop(float x, float y, float size, float lamp_x, float lamp_y, float light) {
	int before = SP_X.size();
	sprite(4, x, y, size, size, light, light * 0.56, light * 0.22, 0.55);
	if (SP_X.size() > before) {
		float dx = x - lamp_x;
		float dy = y - lamp_y;
		float l = 1.0 / math::sqrt(dx * dx + dy * dy + 0.0001);
		SP_WING[before] = dx * l;
		SP_LEAN[before] = dy * l;
	}
}

// all of them, or with `wet` only over the water: under the camera's horizon
void sprites_strip(array<float>& s, bool wet) {
	int n = s.size();
	int row = cast<int>(s[n - 3]);
	int w = cast<int>(s[n - 2]);
	float h = s[n - 1];
	float px = 1.5 / h;
	float py = 2.0 / h;
	float top = 1.0 - row * 3 * py;
	float bottom = top - 3.0 * py;
	int count = SP_X.size();
	float hu = EYE[1];
	float hv = EYE[4];
	float hz = EYE[7] + 0.0015;
	for (int i = 0; i < count; ++i) {
		float cy = SP_Y[i];
		float ry = SP_RY[i];
		if (cy - ry - py > top || cy + ry + py < bottom) { continue; }
		float cx = SP_X[i];
		float rx = SP_RX[i];
		// never thinner than a pixel: what is smaller is fainter
		float thin = 1.0;
		if (rx < px * 0.6) { thin *= rx / (px * 0.6); rx = px * 0.6; }
		if (ry < py * 0.6) { thin *= ry / (py * 0.6); ry = py * 0.6; }
		float r = SP_R[i] * thin;
		float g = SP_G[i] * thin;
		float b = SP_B[i] * thin;
		float cover = SP_COVER[i] * thin;
		int kind = SP_KIND[i];
		int x0 = cast<int>((cx - rx) / px + w * 0.5);
		int x1 = cast<int>((cx + rx) / px + w * 0.5) + 1;
		x0 = x0 < 0 ? 0 : x0;
		x1 = x1 > w ? w : x1;
		for (int k = 0; k < 3; ++k) {
			float dy = (top - (k + 0.5) * py - cy) / ry;
			if (dy < -1.4 || dy > 1.4) { continue; }
			int o = (k * w + x0) * 3;
			float level = hz + hv * (top - (k + 0.5) * py);
			for (int x = x0; x < x1; ++x) {
				if (wet && level + hu * (x + 0.5 - w * 0.5) * px >= 0.0) { o += 3; continue; }
				float dx = ((x + 0.5 - w * 0.5) * px - cx) / rx;
				float a = 0.0;
				if (kind == 0) {
					float d = 1.0 - dx * dx - dy * dy;
					a = d > 0.0 ? d * d * d : 0.0;
				} else if (kind == 1) {
					float d = (1.0 - dx * dx - dy * dy) * rx / px;
					a = d > 1.0 ? 1.0 : (d > 0.0 ? d : 0.0);
				} else if (kind == 4) {
					float d = 1.0 - dx * dx - dy * dy;
					if (d > 0.0) {
						float ox = dx - SP_WING[i] * 0.45;
						float oy = dy - SP_LEAN[i] * 0.45;
						float spot = 1.0 - (ox * ox + oy * oy) * 4.0;
						spot = spot > 0.0 ? spot * spot * 1.6 : 0.0;
						ox = dx + SP_WING[i] * 0.6;
						oy = dy + SP_LEAN[i] * 0.6;
						float glint = 1.0 - (ox * ox + oy * oy) * 14.0;
						glint = glint > 0.0 ? glint * 1.2 : 0.0;
						float skin = 1.0 - d;
						skin = skin * skin * skin * 0.55 + 0.03;
						float soft = d * rx / px;
						soft = soft > 1.0 ? 1.0 : soft;
						float keep = 1.0 - soft * cover;
						s[o] = s[o] * keep + (r * (spot + glint + skin * 0.6) + skin * 0.04) * soft;
						s[o + 1] = s[o + 1] * keep + (g * (spot + glint * 1.4 + skin * 0.6) + skin * 0.07) * soft;
						s[o + 2] = s[o + 2] * keep + (b * (spot + glint * 2.2 + skin) + skin * 0.12) * soft;
					}
					o += 3;
					continue;
				} else if (kind == 3) {
					// two wings that bend at the elbow, thin toward the tips
					float span = dx < 0.0 ? 0.0 - dx : dx;
					float wing = SP_WING[i];
					float line = span < 0.45 ? span * wing * 1.1 : 0.5 * wing + (span - 0.45) * wing * 0.35;
					float off = dy - line + 0.05;
					off = off < 0.0 ? 0.0 - off : off;
					float thick = 0.20 * (1.05 - span);
					a = (thick - off) * ry / py + 0.5;
					float most = thick * 3.2 * ry / py;
					a = a > most ? most : a;
					a = span > 1.0 || a < 0.0 ? 0.0 : (a > 1.0 ? 1.0 : a);
				} else {
					float ax = (1.0 - (dx < 0.0 ? 0.0 - dx : dx)) * rx / px + 0.5;
					float ay = (1.0 - (dy < 0.0 ? 0.0 - dy : dy)) * ry / py + 0.5;
					ax = ax > 1.0 ? 1.0 : (ax < 0.0 ? 0.0 : ax);
					ay = ay > 1.0 ? 1.0 : (ay < 0.0 ? 0.0 : ay);
					a = ax * ay;
				}
				if (a > 0.0) {
					float keep = 1.0 - a * cover;
					s[o] = s[o] * keep + r * a;
					s[o + 1] = s[o + 1] * keep + g * a;
					s[o + 2] = s[o + 2] * keep + b * a;
				}
				o += 3;
			}
		}
	}
}
