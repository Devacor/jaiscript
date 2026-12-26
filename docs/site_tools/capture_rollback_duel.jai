// The pictures of Rollback Duel (capture_examples.py): the game's own fighters and screen after fixed hands of inputs.
// `kick` is a kick of Jai's that lands, `ko` what comes of standing still.
import "../../examples/rollback_duel/scripts/view.jai";

void capture(bool ko) {
	View view = View(120, 40);
	Panel panel;
	panel.ring_cap = 300;
	float now = 0.0;
	string picture = "";
	while (ko ? !round_over() : frame_num < 24 || p2.action != Action::Hitstun || p2.timer > 7) {
		view.remember(now);
		step(ko ? 0 : (math::abs(p2.at.x - p1.at.x) > 7 ? IN_RIGHT : IN_KICK), cpu_input());
		panel.marks.push(0);
		panel.ring_len += 1;
		for (int i = 0; i < 3; ++i) {
			now += 1.0 / 60.0;
			picture = view.draw(panel, now, 0.05, 1.0 / 60.0);
		}
	}
	for (int row = 0; row < view.shown.size(); ++row) { print(`\x1b[${row + 1};1H${view.shown[row]}`, skip_newline); }
}
capture(args.contains("ko"));
