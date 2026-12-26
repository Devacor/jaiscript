// The live file. world/live.jai is the two lines the cursor types when the film begins; the film works on a copy of it,
// and when the cursor edits that copy on the screen, those bytes are written and imported again. The file calls
// begin_demo itself, so a reload hands the running film its new config, and nothing else in the film does.

int INTENSITY = 0;             // what the world is set to: only begin_demo writes these
bool VIBRANCY = false;
int GROOVE = 3;

void begin_demo(var config) {
	INTENSITY = config["intensity"];
	VIBRANCY = config["vibrancy"];
	GROOVE = config["groove"];
}

string LIVE_FILE = "";
string LIVE_TEXT = "";         // what is loaded now
array<string> LIVE_TEXTS;      // as it ships, and after each of the three edits
array<float> LIVE_AT;          // the film's second at which each of them is saved

void live_boot() {
	string first = string::replace(file::read(root_script_dir() + "/world/live.jai"), "\r", "");
	string second = string::replace(first, "\"intensity\": 0", "\"intensity\": 7");
	string third = string::replace(second, "false", "true");
	string last = string::replace(string::replace(third, "\"intensity\": 7", "\"intensity\": 11"), "\"groove\": 3", "\"groove\": 8");
	LIVE_TEXTS = [first, second, third, last];
	LIVE_AT = [0.0, 100000.0, 100000.0, 100000.0];
	random any;
	live_sweep();
	LIVE_FILE = app_cache_dir("jai_reel") + `/live_${any.next_int(0, 99)}.jai`;
	live_load(first);
}

// save the file and reload it, when it is not what is running already
void live_load(string text) {
	if (text == LIVE_TEXT) { return; }
	if (!file::write(LIVE_FILE, text)) { throw "cannot write " + LIVE_FILE; }
	import(LIVE_FILE, jai::force);
	LIVE_TEXT = text;
}

// the file as it stands at the film's second t
void live_at(float t) {
	int k = 0;
	while (k + 1 < LIVE_AT.size() && t >= LIVE_AT[k + 1] - 0.0001) { ++k; }
	live_load(LIVE_TEXTS[k]);
}

// the compiled copies that importing leaves beside the file: nobody needs them twice
void live_sweep() {
	string bites = app_cache_dir("jai_reel") + "/.cache";
	if (!file::directory_exists(bites)) { return; }
	for (const string& name : file::list_directory(bites)) {
		if (name.find("live_") == 0) { auto gone = file::remove(bites + "/" + name); }
	}
}

void live_close() {
	auto gone = file::remove(LIVE_FILE);
	live_sweep();
}
