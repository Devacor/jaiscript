// Plays a program that declares bool frame(): calls it 60 times a second until it answers false, and between frames
// applies whatever was saved to the program's file. The sandbox runs this for such a program, saving the editor to
// program.jai as you type. In a terminal: jaiscript live.jai -- silk.jai [frames to play]
extern function frame;
string PROGRAM = args.size() > 0 ? args[0] : "program.jai";
int FRAMES_TO_PLAY = args.size() > 1 ? args[1].to_int() : 0;
float SECONDS_A_FRAME = 1.0 / 60.0;

// News goes to the window's title, so it never stands in the picture
void tell(string a_news) { print(`\x1b]0;${a_news}\x07`, skip_newline); }

// One line, file:line:column: error: what is wrong. A rejected edit's listing has such lines; a run-time error knows its line
string reasonOf(var a_mistake) {
	string text = to_string(a_mistake);
	if (reflect::type_of(a_mistake) == "error" && !text.contains(": error: ")) {
		return `${PROGRAM}:${a_mistake.line}:1: error: ${text}`;
	}
	return text.split("\n").find(line => line.contains(": error: ")) ?? text;
}

import_recheck_interval(0.0);   // an edit lands in the very next frame
print("\x1b[?25l\x1b[2J", skip_newline);
time::stopwatch clock;
clock.start();
float due = 0.0;                // when the next frame starts, so that a sleep that runs over is made up for
bool loaded = false;
bool playing = true;
for (int played = 1; playing && (FRAMES_TO_PLAY == 0 || played <= FRAMES_TO_PLAY); ++played) {
	float started = clock.elapsed();
	try {
		if (import(PROGRAM)) {
			if (loaded) { tell(`reloaded in ${(clock.elapsed() - started) * 1000.0:.1f} ms at frame ${played}, without a restart`); }
			loaded = true;
		}
		if (loaded) { playing = frame(); }
	} catch (mistake) {
		tell(reasonOf(mistake));
	}
	due = math::max(due + SECONDS_A_FRAME, clock.elapsed() - SECONDS_A_FRAME);
	sleep(math::max(0.0001, due - clock.elapsed()));   // a late frame still sleeps: that is when an edit arrives
}
print("\x1b[0m\x1b[?25h");
