// The one parallel loop that paints. Every shot's strips go through it, so the workers are made ready once, for all of
// them, and no cut waits for it.

Brush BRUSH = Brush::BLACK;

void brush(array<array<float>>& target, Brush which) {
	BRUSH = which;
	if (which == Brush::CLOUDS || which == Brush::TREE) {
		int n = target[0].size();
		first_clouds(cast<int>(target[0][n - 2]), target[0][n - 1]);
	}
	parallel_for (auto& s : target) { paint_strip(s); }
}

void black_strip(array<float>& s) {
	int n = s.size() - 3;
	for (int i = 0; i < n; ++i) { s[i] = 0.0; }
}

void paint_strip(array<float>& s) {
	switch (BRUSH) {
		case Brush::IGNITE: splash_strip(s); lights_strip(s); break;
		case Brush::BLACK: black_strip(s); break;
		case Brush::PROMPT: prompt_strip(s); break;
		case Brush::LINE: line_strip(s); break;
		case Brush::WELL: well_strip(s); break;
		case Brush::SPLASH: splash_strip(s); break;
		case Brush::FIGURES: figures_strip(s); break;
		case Brush::CITY: city_strip(s); break;
		case Brush::CLOUDS: clouds_strip(s); sprites_strip(s, false); break;
		case Brush::TREE: clouds_strip(s); tree_strip(s); break;
		case Brush::FOLD: fold_strip(s); break;
		case Brush::PRESS: press_strip(s); return;
		case Brush::RELIEF: relief_strip(s); break;
		case Brush::CAVE: cave_strip(s); break;
		case Brush::HOLE: hole_strip(s); break;
		case Brush::NAME: name_strip(s); break;
		case Brush::GROWTH: name_strip(s); growth_strip(s); break;
		case Brush::TUBE: tube_strip(s); break;
		default: black_strip(s); break;
	}
	shout_strip(s);
}
