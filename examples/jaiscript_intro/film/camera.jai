// The camera of the shots that stand in the world: x right, y up, z ahead.

float EYE_X = 0.0;
float EYE_Y = 1.0;
float EYE_Z = 0.0;
// right, up and forward; forward carries the focal length, so a pixel's ray is right * u + up * v + forward
array<float> EYE = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
float EYE_F = 1.0;

void look(float x, float y, float z, float tx, float ty, float tz, float roll, float focal) {
	EYE_X = x;
	EYE_Y = y;
	EYE_Z = z;
	EYE_F = focal;
	float fx = tx - x;
	float fy = ty - y;
	float fz = tz - z;
	float l = math::sqrt(fx * fx + fy * fy + fz * fz) + 0.000001;
	fx /= l;
	fy /= l;
	fz /= l;
	float rx = fz;
	float rz = 0.0 - fx;
	float rl = math::sqrt(rx * rx + rz * rz) + 0.000001;
	rx /= rl;
	rz /= rl;
	float ux = fy * rz;
	float uy = fz * rx - fx * rz;
	float uz = 0.0 - fy * rx;
	float c = math::cos(roll);
	float s = math::sin(roll);
	EYE = [rx * c + ux * s, uy * s, rz * c + uz * s, ux * c - rx * s, uy * c, uz * c - rz * s, fx * focal, fy * focal, fz * focal];
}

// a point on the screen: u, v and focal / distance; the last is 0 behind the camera
array<float> see(float x, float y, float z) {
	float dx = x - EYE_X;
	float dy = y - EYE_Y;
	float dz = z - EYE_Z;
	float c = (EYE[6] * dx + EYE[7] * dy + EYE[8] * dz) / (EYE_F * EYE_F);
	if (c < 0.02) { return [0.0, 0.0, 0.0]; }
	return [(EYE[0] * dx + EYE[1] * dy + EYE[2] * dz) / c, (EYE[3] * dx + EYE[4] * dy + EYE[5] * dz) / c, 1.0 / c];
}

// a curve through [when, how much, when, how much ...] at a time: it rests before the first and after the last, and
// passes the ones between without a stop
float track(const array<float>& k, float t) {
	int n = k.size();
	if (t <= k[0]) { return k[1]; }
	if (t >= k[n - 2]) { return k[n - 1]; }
	int i = 0;
	while (k[i + 2] <= t) { i += 2; }
	float t0 = k[i];
	float v0 = k[i + 1];
	float t1 = k[i + 2];
	float v1 = k[i + 3];
	float wide = t1 - t0;
	float m0 = i == 0 ? 0.0 : (v1 - k[i - 1]) / (t1 - k[i - 2]) * wide;
	float m1 = i + 4 >= n ? 0.0 : (k[i + 5] - v0) / (k[i + 4] - t0) * wide;
	float s = (t - t0) / wide;
	float s2 = s * s;
	float s3 = s2 * s;
	return v0 * (2.0 * s3 - 3.0 * s2 + 1.0) + m0 * (s3 - 2.0 * s2 + s) + v1 * (3.0 * s2 - 2.0 * s3) + m1 * (s3 - s2);
}
