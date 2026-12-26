// The lean lane runs consecutive slot-operand instructions of a frame outside a block: each row is its instruction's fast path,
// whole or not at all, and a row that declines leaves the instruction to the dispatcher. Every loop here is headed by a handle's
// null test, which keeps it off the cell tier, so its typed work runs on the general form. Every case holds the interpreter, the
// vm and the vm-reference backend to one text, stated, and the vm again with a row declined every nth time where the build
// carries the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <algorithm>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class lean_lane_tests : public suite {
public:
	lean_lane_tests() : suite("Lean Lane") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		auto printed = std::make_shared<std::ostringstream>();
		e->set_output_stream(printed);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return printed->str() + value;
	}

	static std::string listing(const std::string& script) {
		auto e = make_for(which::vm);
		std::string out;
		e->disassembly_sink([&out](const std::string& text, const std::string&) { out += text; out += "\n"; });
		try { e->execute(script); } catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	static std::string listing_of(const std::string& listing, const std::string& function) {
		const size_t at = listing.find("== " + function + " (");
		if (at == std::string::npos) { return {}; }
		const size_t end = listing.find("\n== ", at);
		return listing.substr(at, end == std::string::npos ? std::string::npos : end - at);
	}

	// a function's back edges, each with whether it lands on a constant-true test (a `while (true)`'s CONST and its jump)
	static std::vector<bool> back_edges_onto_true_tests(const std::string& listing, const std::string& function) {
		std::map<size_t, std::string> ops;
		std::vector<size_t> targets;
		std::istringstream lines(listing_of(listing, function));
		std::string line;
		while (std::getline(lines, line)) {
			const size_t tab = line.find('\t');
			if (line.size() < 5 || tab == std::string::npos || line[0] < '0' || line[0] > '9') { continue; }
			ops[std::stoul(line.substr(0, 4))] = line.substr(tab + 1);
			if (const size_t at = line.find("LOOP_BACK -> "); at != std::string::npos) { targets.push_back(std::stoul(line.substr(at + 13))); }
		}
		std::vector<bool> result;
		for (const size_t t : targets) { result.push_back(ops[t].rfind("CONST ", 0) == 0 && ops[t].find("(true)") != std::string::npos); }
		return result;
	}

	// several executes on one engine: what each returns and prints, joined
	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		auto printed = std::make_shared<std::ostringstream>();
		e->set_output_stream(printed);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return printed->str() + values;
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// the interpreter as the oracle with no pinned text: what the lane must agree with whatever the language says of the program
	void agree(const std::string& script, const std::string& marker, const std::string& label) {
		const std::string oracle = run(which::interp, script);
		check(oracle.find(marker) != std::string::npos, label + ": the oracle ran the scenario (" + oracle + ")");
		check_eq(oracle, run(which::vm, script), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// program scope for the tests of what a run holds: upset() is what script reached from inside a run could do behind it. It reassigns
	// the program name the run reads, resets the handle it compares, erases an element, and builds an array literal of more elements
	// than the value stack has held (its capacity starts at 256 and doubles), so each of its first four calls moves the stack under
	// every frame above
	static std::string upset_prelude() {
		std::string wide = "function wide(int step, int n) -> int {\n";
		int step = 1;
		for (int elements : { 300, 700, 1500, 3100 }) {
			wide += "\tif (step == " + std::to_string(step++) + ") { var grown = [n";
			for (int i = 1; i < elements; ++i) { wide += ", n"; }
			wide += "]; return grown.size(); }\n";
		}
		wide += "\treturn 0;\n}\n";
		return std::string(R"JAI(
int tuned = 3;
string dlog = "";
int upsets = 0;
bool quiet = false;
bool replacing = false;
var pinned = null;
var box = null;
var items = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12];
)JAI") + wide + R"JAI(
function upset(int id) {
	upsets += 1;
	tuned = tuned + 10;
	pinned = null;
	if (items.size() > 0) { items.pop(); }
	dlog += "w" + to_string(wide(upsets, id));
}
class Node {
	int id = 0; shared_ptr<Node> next = null;
	Node(int a_id) { id = a_id; }
	~Node() {
		if (quiet) { return; }
		dlog += "-" + to_string(id);
		upset(id);
		if (box != null && !replacing) { replacing = true; box.replace(id); replacing = false; }
	}
}
class Walker {
	shared_ptr<Node> head = null; shared_ptr<Node> cur = null; shared_ptr<Node> spare = null; int count = 0;
	function replace(int id) { spare = new Node(1000 + id); }
	function fill(int n) {
		int i = n;
		while (i > 0) { shared_ptr<Node> made = new Node(i); made.next = head; head = made; i -= 1; }
	}
)JAI";
	}

	// one walk of the list: `trigger` is the statement at which an object's last handle goes, between two reads of everything upset() and
	// replace() change: the program name, the compared handle, the receiver's field, the element count
	static std::string upset_walk(const std::string& trigger) {
		return upset_prelude() + R"JAI(
	function walk() -> string {
		string log = "";
		cur = head;
		while (cur != null) {
			shared_ptr<Node> here = cur;
			pinned = here;
			int before = tuned + count;
			)JAI" + trigger + R"JAI(
			int after = tuned + count;
			shared_ptr<Node> now = spare;
			if (pinned == here) { log += "P"; } else { log += "p"; }
			if (now != here) { log += "R"; } else { log += "r"; }
			log += to_string(before) + "/" + to_string(after) + ":" + to_string(now.id) + ":" + to_string(here.use_count()) + ":" + to_string(items.size()) + ",";
			count = count + 1;
			cur = here.next;
		}
		return log;
	}
}
shared_ptr<Walker> w = new Walker();
w.fill(4);
w.spare = new Node(100);
box = w;
string walked = w.walk();
quiet = true;
box = null;
walked + "|" + dlog + "|" + to_string(tuned);
)JAI";
	}

	void forge_tests() override {
		test("typed_runs_in_an_open_loop", [this]() {
			const std::string script = R"JAI(
class P { int v = 0; }
function ints(int n) -> int {
	shared_ptr<P> go = new P();
	int s = 0; int t = 0; int i = 0;
	while (go != null) { s += i; t += s; t = t & 1023; int u = t * 3; t = t ^ u; i += 1; if (i >= n) { go = null; } }
	return s * 1000 + t;
}
function floats(int n) -> string {
	shared_ptr<P> go = new P();
	float x = 0.5; float y = 0.0; int i = 0;
	while (go != null) { float d = x * 2.0; y = y + d; x = x - 0.125; if (y > 3.0) { y = y / 2.0; } i += 1; if (i >= n) { go = null; } }
	return to_string(x) + "," + to_string(y);
}
to_string(ints(100)) + "|" + floats(40);
)JAI";
			all(script, "4952112|-4.5,-155.0", "int and float rows");
		});

		test("dynamic_rows_follow_the_kinds_the_slots_hold", [this]() {
			all(R"JAI(
class P { int v = 0; }
function mix(int n) -> string {
	shared_ptr<P> go = new P();
	var a = 1; var b = 2.5; var i = 0; string log = "";
	while (go != null) {
		a = a + i; b = b * 1.5; var c = a + b;
		if (c > 40) { b = b - c; log += "<"; }
		if (i == 5) { a = a + 0.5; }
		i = i + 1;
		if (i >= n) { go = null; }
	}
	return log + to_string(a) + "," + to_string(b);
}
mix(9);
)JAI", "<37.5,-54.0", "var slots: int, float and the int that becomes a float");
		});

		test("a_row_that_cannot_finish_leaves_the_instruction_to_its_executor", [this]() {
			all(R"JAI(
class P { int v = 0; }
function overflow(int n) -> string {
	shared_ptr<P> go = new P();
	int s = 9223372036854775800; int i = 0;
	try { while (go != null) { s += i; i += 1; if (i >= n) { go = null; } } } catch (e) { return to_string(i) + ":" + e; }
	return "none";
}
function divide(int n) -> string {
	shared_ptr<P> go = new P();
	int s = 1000; int i = 3;
	try { while (go != null) { s = s / i; int m = s % 7; s += m; i -= 1; if (i < 0 - n) { go = null; } } } catch (e) { return to_string(i) + ":" + e; }
	return "none";
}
function modulo(int n) -> string {
	shared_ptr<P> go = new P();
	int s = 1000; int i = 3;
	try { while (go != null) { int m = s % i; s += m; i -= 1; if (i < 0 - n) { go = null; } } } catch (e) { return to_string(i) + ":" + e; }
	return "none";
}
function shift(int n) -> string {
	shared_ptr<P> go = new P();
	int s = 1; int i = 60;
	try { while (go != null) { int w = s << i; s = s | (w >> 59); i += 1; if (i >= n) { go = null; } } } catch (e) { return to_string(i) + ":" + e; }
	return "none";
}
overflow(100) + "|" + divide(5) + "|" + modulo(5) + "|" + shift(70);
)JAI", "4:Integer overflow in '+='|0:Division by zero|0:Modulo by zero|64:Shift amount must be between 0 and 63", "an overflow, a zero divisor and a shift count raise the general texts where they stand");
		});

		test("a_slot_a_reference_names_takes_the_general_rows", [this]() {
			all(R"JAI(
class P { int v = 0; }
function bump(int& x) { x = x + 100; }
function boxed(int n) -> int {
	shared_ptr<P> go = new P();
	int s = 0; int i = 0;
	while (go != null) { s += i; if (i == 3) { bump(s); int& r = s; r = r + 1; } s = s + 1; i += 1; if (i >= n) { go = null; } }
	return s;
}
boxed(8);
)JAI", "137", "a local boxed mid-loop keeps its value through both forms");
		});

		test("declarations_land_over_whatever_the_slot_held", [this]() {
			all(R"JAI(
class P { int v = 0; }
enum Mode { Idle, Busy }
function decls(int n) -> string {
	shared_ptr<P> go = new P();
	string log = ""; int i = 0;
	while (go != null) {
		if ((i & 1) == 0) { string word = "w" + to_string(i); log += word; }
		else { int count = i * 2; float half = count; bool odd = true; char c = 'k'; bool same = odd; char d = c; float wide = i + 1; log += to_string(count) + to_string(half) + to_string(same) + to_string(d) + to_string(wide); }
		Mode m = Mode::Busy; int raw = 7; var any = raw; any = i; float f = 1; f = i;
		log += to_string(m == Mode::Busy) + to_string(any) + to_string(f) + ";";
		i += 1;
		if (i >= n) { go = null; }
	}
	return log;
}
decls(4);
)JAI", "w0true00.0;22.0truek2.0true11.0;w2true22.0;66.0truek4.0true33.0;", "a slot a string used, an int widened into a float, bool and char moves, an enum, a var");
		});

		test("stores_move_scalars_between_slots", [this]() {
			all(R"JAI(
class P { int v = 0; }
function stores(int n) -> string {
	shared_ptr<P> go = new P();
	string log = ""; int i = 0;
	int keep = 0; int lit = 3; float fl = 0.5; float from_int = 0.0; bool flag = false; bool copy = false; char c = 'a'; char d = 'b'; var dyn = 0; var dyn2 = 1;
	while (go != null) {
		int other = i * 5; keep = other; lit = 9; lit = lit + i; fl = 2.5; float g = fl; fl = g; from_int = i; flag = true; copy = flag; flag = false; d = c; c = 'z';
		dyn = 4; dyn2 = other; dyn = dyn2; dyn2 = fl;
		log += to_string(keep) + "," + to_string(lit) + "," + to_string(fl) + "," + to_string(from_int) + "," + to_string(copy) + to_string(flag) + to_string(d) + to_string(c) + "," + to_string(dyn) + "," + to_string(dyn2) + ";";
		i += 1;
		if (i >= n) { go = null; }
	}
	return log;
}
stores(3);
)JAI", "0,9,2.5,0.0,truefalseaz,0,2.5;5,10,2.5,1.0,truefalsezz,5,2.5;10,11,2.5,2.0,truefalsezz,10,2.5;", "x = y and x = literal over int, float, bool, char and var slots");
		});

		test("handles_move_through_the_operand_stack", [this]() {
			// a handle read from a bare field or a local and stored or declared: the counts each copy takes and gives up show in use_count(),
			// and the store or scope end that drops an object's last handle runs its destructor there, between the prints around it
			all(R"JAI(
class Node {
	int id = 0; shared_ptr<Node> next = null;
	Node(int a_id) { id = a_id; print("+" + to_string(id)); }
	~Node() { print("-" + to_string(id)); }
}
class Walker {
	shared_ptr<Node> head = null; shared_ptr<Node> cur = null; shared_ptr<Node> spare = null;
	function fill(int n) {
		int i = n;
		while (i > 0) { shared_ptr<Node> made = new Node(i); made.next = head; head = made; i -= 1; }
	}
	function walk() -> string {
		string log = "";
		cur = head;
		while (cur != null) {
			shared_ptr<Node> here = cur;
			spare = here;
			shared_ptr<Node> again = spare;
			log += to_string(here.id) + ":" + to_string(here.use_count()) + ",";
			cur = here.next;
		}
		return log;
	}
	function drop() -> string {
		string log = "";
		while (head != null) {
			shared_ptr<Node> here = head;
			log += to_string(here.use_count());
			head = here.next;
			print("<");
			spare = here;
			print(">");
			log += ";";
		}
		cur = spare;
		return log;
	}
}
function scoped(int n) -> string {
	string log = "";
	shared_ptr<Node> keep = new Node(100);
	shared_ptr<Node> go = keep;
	int i = 0;
	while (go != null) {
		shared_ptr<Node> fresh = new Node(200 + i);
		shared_ptr<Node> alias = fresh;
		shared_ptr<Node> other = keep;
		log += to_string(fresh.use_count()) + to_string(keep.use_count());
		alias = other;
		log += to_string(fresh.use_count()) + to_string(keep.use_count()) + ",";
		print(".");
		i += 1;
		if (i >= n) { go = null; }
	}
	print("!");
	return log;
}
shared_ptr<Walker> w = new Walker();
w.fill(4);
string a = w.walk();
print("|");
string b = w.drop();
print("|");
string c = scoped(3);
a + "|" + b + "|" + c;
)JAI", "+4\n+3\n+2\n+1\n|\n<\n>\n<\n-1\n>\n<\n-2\n>\n<\n-3\n>\n|\n+100\n+200\n.\n-200\n+201\n.\n-201\n+202\n.\n-202\n!\n-100\n1:5,2:5,3:5,4:5,|2;3;3;3;|2314,2314,2314,", "handle copies, stores over a shared and over a last handle, scope ends");
		});

		test("scalars_move_between_fields_slots_and_the_stack", [this]() {
			all(R"JAI(
enum Mode { Idle, Busy }
class Tally {
	int count = 0; float weight = 0.5; bool seen = false; var note = 0; int limit = 3; char mark = 'a'; Mode mode = Mode::Idle;
	shared_ptr<Tally> go = null;
	function run(shared_ptr<Tally> a_go) -> string {
		string log = "";
		go = a_go;
		int i = 0;
		while (go != null) {
			int c = count; float wv = weight; bool s = seen; var n = note; float widened = count; char m = mark;
			count = i; weight = wv; seen = true; note = c; mark = 'z';
			float fl = 0.0; fl = count; int back = 0; back = count; bool flag = false; flag = seen;
			log += to_string(c) + "," + to_string(wv) + "," + to_string(s) + "," + to_string(n) + "," + to_string(widened) + "," + to_string(m) + "," + to_string(fl) + "," + to_string(back) + "," + to_string(flag) + ";";
			count = 7; weight = 1.5; seen = false; note = 2.5; note = flag; note = back;
			var any = count; any = weight; int typed = 0; typed = count;
			log += to_string(any) + "," + to_string(typed) + "," + to_string(note) + "," + to_string(mode == Mode::Idle) + "|";
			count = i * 2;
			i += 1;
			if (i >= limit) { go = null; }
		}
		return log;
	}
}
function locals(int n) -> string {
	string log = "";
	shared_ptr<Tally> go = new Tally();
	int i = 0;
	while (go != null) {
		int a = 5; int b = a; var v = b; v = 2.5; float f = b; bool t = true; bool u = t; char c = 'q'; char d = c;
		b = i; a = b; f = 1.25; u = false; t = u; d = 'r'; c = d; v = a;
		{ string s = "s" + to_string(i); log += s; }
		{ int reused = i + 1; log += to_string(reused); }
		log += to_string(a) + to_string(b) + to_string(v) + to_string(f) + to_string(t) + to_string(u) + to_string(c) + to_string(d) + ";";
		i += 1;
		if (i >= n) { go = null; }
	}
	return log;
}
function deep(int n) -> int {
	if (n == 0) { return 0; }
	int a = n; int b = a; int c = b; int d = c;
	int below = deep(n - 1);
	int e = d; int g = e;
	return below + g - n + 1;
}
function one(int x) -> int { switch (x) { default: return x + 1; } }
function two(x) { switch (x) { default: return x + 1; } }
function results(int n) -> string {
	string log = "";
	shared_ptr<Tally> go = new Tally();
	int i = 0;
	while (go != null) {
		int a = one(i); float w = one(i); var v = one(i); int z = 5; var u = one(i + z); int y = z; bool flag = one(i) > 1; int b = a;
		int p = two(i); int z1 = 1; float q = two(i); int z2 = 2;
		log += to_string(a) + to_string(w) + to_string(v) + to_string(u) + to_string(y) + to_string(flag) + to_string(b) + to_string(p) + to_string(q) + to_string(z1 + z2) + ";";
		i += 1;
		if (i >= n) { go = null; }
	}
	return log;
}
shared_ptr<Tally> t = new Tally();
t.run(t) + "#" + locals(3) + "#" + to_string(deep(150)) + "#" + results(3);
)JAI", "0,0.5,false,0,0.0,a,0.0,0,true;1.5,7,0,true|0,1.5,false,0,0.0,z,1.0,1,true;1.5,7,1,true|2,1.5,false,1,2.0,z,2.0,2,true;1.5,7,2,true|#s010001.25falsefalserr;s121111.25falsefalserr;s232221.25falsefalserr;#150#11.0165false111.03;22.0275true222.03;33.0385true333.03;", "fields and locals of every scalar kind, a var, an enum, a slot a string used, a stack that grows under the pushes");
		});

		test("compare_jumps_read_slots_fields_and_constants", [this]() {
			// numbers of either kind, a null on either side, two handles by the object they hold; a declared operator!=, strings and bools
			// stay the general compare's, whose prints and results show here
			all(R"JAI(
class Node { int id = 0; shared_ptr<Node> next = null; Node(int a_id) { id = a_id; } }
class Loud { int v = 0; Loud(int a_v) { v = a_v; } function operator!=(shared_ptr<Loud> o) -> bool { print("!"); return v != o.v; } }
class Ring {
	shared_ptr<Node> head = null; shared_ptr<Node> mark = null; int limit = 2; float bar = 1.5; var loose = 0; string name = "r"; bool on = true;
	function build(int n) {
		int i = n;
		while (i > 0) { shared_ptr<Node> made = new Node(i); made.next = head; head = made; i -= 1; }
	}
	function scan() -> string {
		string log = "";
		shared_ptr<Node> cur = head;
		int seen = 0; float f = 0.5; var v = 0; string word = "r";
		while (cur != null) {
			if (cur == mark) { log += "M"; }
			if (cur != head) { log += "n"; } else { log += "h"; }
			if (mark == null) { log += "0"; }
			if (null != mark) { log += "1"; }
			if (seen >= limit) { log += "L"; }
			if (bar > seen) { log += "b"; }
			if (f < bar) { log += "f"; }
			if (loose == seen) { log += "v"; }
			if (v != seen) { log += "d"; }
			if (name == word) { log += "s"; }
			if (loose == null) { log += "N"; }
			if (on == true) { log += "t"; }
			seen += 1; f = f + 0.75; v = v + 2;
			if (seen == 2) { mark = cur; loose = null; }
			if (seen == 3) { loose = 3; on = false; }
			log += ",";
			cur = cur.next;
		}
		return log;
	}
}
function louds(int n) -> string {
	string log = "";
	shared_ptr<Loud> a = new Loud(1); shared_ptr<Loud> b = new Loud(1); shared_ptr<Loud> c = a;
	shared_ptr<Loud> go = a;
	int i = 0;
	while (go != null) {
		if (a == b) { log += "E"; } else { log += "e"; }
		if (a == c) { log += "S"; }
		if (a != b) { log += "D"; } else { log += "d"; }
		if (a != c) { log += "X"; } else { log += "x"; }
		i += 1;
		if (i >= n) { go = null; }
		log += ",";
	}
	return log;
}
shared_ptr<Ring> r = new Ring();
r.build(4);
r.scan() + "|" + louds(2);
)JAI", "!\n!\nh0bfvst,n0bfdst,n1LdsNt,n1Lvds,|eSdx,eSdx,", "compare-jumps over locals, bare fields, null, handles and constants");
		});

		test("member_reads_go_through_the_sites_cache", [this]() {
			// a field read through a handle local or a bare field, pushed or landed in a temp; a second class at
			// a site, a getter and a null receiver are the executor's, whose print and error text show here
			all(R"JAI(
class Cell { int v = 0; float w = 0.5; bool on = false; string tag = "c"; shared_ptr<Cell> next = null; var any = 7; Cell(int a_v) { v = a_v; w = a_v * 0.5; } }
class Wide : Cell { int extra = 9; Wide(int a_v) : Cell(a_v) { extra = a_v * 10; } }
class Guarded { int raw = 1; function _get_peek() -> int { print("g"); return raw * 2; } }
class Holder {
	shared_ptr<Cell> first = null; shared_ptr<Cell> at = null; shared_ptr<Guarded> guard = null; int floor = 2; int last = 0; int seen = 0;
	function build(int n) {
		int i = n;
		while (i > 0) {
			shared_ptr<Cell> made = null;
			if (i > 4) { made = new Wide(i); } else { made = new Cell(i); }
			made.next = first; first = made; i -= 1;
		}
		guard = new Guarded();
	}
	function sum() -> string {
		string log = "";
		int total = 0; float weight = 0.0;
		at = first;
		while (at != null) {
			shared_ptr<Cell> here = at;
			total = total + here.v;
			weight = weight + here.w;
			int twice = here.v * 2;
			if (here.v > floor) { log += "+"; }
			if (at.v == here.v) { log += "="; }
			int through = at.v + here.v;
			last = here.v; seen = at.v;
			if (at.v > floor) { log += "^"; }
			var loose = here.any;
			shared_ptr<Cell> after = here.next;
			if (after != null) { if (after.v > here.v) { log += "<"; } }
			log += to_string(twice) + "," + to_string(through) + "," + to_string(loose) + "," + here.tag + ";";
			at = here.next;
		}
		int peeked = guard.peek + guard.raw;
		return log + to_string(total) + "," + to_string(weight) + "," + to_string(peeked) + "," + to_string(last + seen);
	}
	function broken() -> string {
		shared_ptr<Cell> none = null;
		int i = 0; string log = "";
		at = first;
		try {
			while (at != null) { shared_ptr<Cell> here = at; i += 1; if (i == 4) { here = none; } log += to_string(here.v); at = at.next; }
		} catch (e) { return log + "!" + e; }
		return log;
	}
}
shared_ptr<Holder> h = new Holder();
h.build(6);
h.sum() + "|" + h.broken();
)JAI", "g\n=<2,2,7,c;=<4,4,7,c;+=^<6,6,7,c;+=^<8,8,7,c;+=^<10,10,7,c;+=^12,12,7,c;21,10.5,3,12|123!Cannot access 'v' on null ('here' is null)", "member reads over locals and bare fields");
		});

		test("member_temps_and_their_consumer_run_by_their_own_rows", [this]() {
			// one or two member temps and the consumer of their temps in a run, each by its own row: the second member temp (a getter on a
			// subclass at its site, a null receiver: the executor's, after the first temp landed), the consumer (an int overflow raises the
			// general text, a var field whose kind changes takes the dynamic rows) and the kill of the temps
			const std::string script = R"JAI(
class Cell { int v = 1; int w = 2; float f = 0.5; var any = 7; shared_ptr<Cell> next = null; Cell(int a) { v = a; w = a * 2; f = a * 0.25; } }
class Odd : Cell { function _get_w() -> int { print("g"); return 100; } Odd(int a) : Cell(a) {} }
class Walker {
	shared_ptr<Cell> at = null; shared_ptr<Cell> first = null; int big = 9223372036854775805; int seen = 0;
	function build(int n) { int i = n; while (i > 0) { shared_ptr<Cell> made = null; if (i == 3) { made = new Odd(i); } else { made = new Cell(i); } made.next = first; first = made; i -= 1; } }
	function sum() -> string {
		string log = ""; int total = 0; float weight = 0.0;
		at = first;
		while (at != null) {
			shared_ptr<Cell> here = at;
			int both = at.v + here.w;
			total += here.v;
			int scaled = at.v * 3;
			if (at.v == here.v) { log += "="; }
			if (here.w > at.v) { log += ">"; }
			var loose = here.any + 1;
			if (here.v == 4) { here.any = 0.5; }
			weight = weight + at.f;
			seen = at.v;
			shared_ptr<Cell> after = at.next;
			if (after != null) { here.w = after.v; }
			log += to_string(both) + "," + to_string(scaled) + "," + to_string(loose) + "," + to_string(here.w) + ";";
			at = here.next;
		}
		return log + to_string(total) + "," + to_string(weight) + "," + to_string(seen);
	}
	function over() -> string {
		string log = ""; at = first;
		try { while (at != null) { shared_ptr<Cell> here = at; int sum = at.v + big; log += to_string(sum) + ","; at = here.next; } } catch (e) { return log + "!" + e; }
		return log;
	}
	function gone() -> string {
		string log = ""; at = first; int i = 0; shared_ptr<Cell> none = null;
		try { while (at != null) { shared_ptr<Cell> here = at; i += 1; if (i == 3) { here = none; } int both = at.v + here.w; log += to_string(both) + ","; at = at.next; } } catch (e) { return log + "!" + e; }
		return log;
	}
}
shared_ptr<Walker> w = new Walker();
w.build(6);
w.sum() + "|" + w.sum() + "|" + w.over() + "|" + w.gone();
)JAI";
			all(script, "g\ng\ng\ng\ng\ng\n=>3,3,8,2;=>6,6,8,3;=>103,9,8,100;=>12,12,8,5;=>15,15,8,6;=>18,18,8,12;21,5.25,6|=>3,3,8,2;=>5,6,8,3;=>103,9,8,100;=>9,12,1.5,5;=>11,15,8,6;=>18,18,8,12;21,5.25,6|9223372036854775806,9223372036854775807,!Integer overflow in '+'|3,5,!Cannot access 'w' on null ('here' is null)", "member temps and their consumers");
		});

		test("typed_rows_read_bare_fields_and_program_names", [this]() {
			// a typed op whose operand is a field of this or a program-scope name, a handle declared from a field read, a method graft's guard,
			// a second class at the guard (its override prints), an overflow raised from a field operand
			all(R"JAI(
const int FLAG = 4;
int tuned = 3;
class Task {
	int state = 0; int prio = 1; float load = 0.5; shared_ptr<Task> link = null; int id = 0;
	Task(int a_id) { id = a_id; state = a_id & 3; prio = a_id; }
	function held() -> bool { return (state & 1) != 0; }
	function mark() { state = state | 4; }
}
class Loud : Task {
	Loud(int a_id) : Task(a_id) {}
	bool held() override { print("H"); return false; }
}
class Sched {
	shared_ptr<Task> list = null; shared_ptr<Task> cur = null; int count = 0; int limit = 3; float scale = 2.0; int mask = 3;
	function add(shared_ptr<Task> t) { t.link = list; list = t; }
	function run() -> string {
		string log = "";
		cur = list;
		while (cur != null) {
			int doubled = count * 2;
			int flagged = count | FLAG; int tune = tuned + count; if (count < tuned) { log += "t"; } if (flagged > FLAG) { log += "F"; }
			log += to_string(flagged) + to_string(tune);
			int masked = count & mask;
			float scaled = scale * 1.5;
			int c = count; float s = scale;
			if (doubled > limit) { log += ">"; }
			if (cur.held()) { log += "h"; } else { log += "."; }
			cur.mark();
			shared_ptr<Task> next = cur.link;
			shared_ptr<Task> same = cur;
			log += to_string(doubled) + to_string(masked) + to_string(scaled) + to_string(c) + to_string(s) + to_string(cur.state) + to_string(same.use_count()) + ",";
			count = count + 1;
			cur = next;
		}
		return log;
	}
	function overflow() -> string {
		count = 9223372036854775800;
		string log = "";
		cur = list;
		try { while (cur != null) { int big = count * 2; log += to_string(big); cur = cur.link; } } catch (e) { return log + "!" + e; }
		return log;
	}
}
shared_ptr<Sched> sch = new Sched();
sch.add(new Task(1)); sch.add(new Task(2)); sch.add(new Loud(3)); sch.add(new Task(4)); sch.add(new Task(5));
sch.run() + "|" + sch.overflow();
)JAI", "H\nt43h003.002.053,tF54.213.012.043,tF65>.423.022.073,F76>.633.032.063,47>h803.042.053,|!Integer overflow in '*'", "typed operands from fields and program names, guards, handle declarations");
			// declarations moved from a slot, a bare field and a program name (a scalar and a handle each), a program-scope receiver
			all(R"JAI(
const int FLAG = 4; int tuned = 3;
class Node { shared_ptr<Node> link = null; int v = 0; Node(int a) { v = a; } }
shared_ptr<Node> pinned = null;
class Box {
	shared_ptr<Node> head = null; int limit = 3;
	function add(shared_ptr<Node> n) { n.link = head; head = n; }
	function walk() -> string {
		string log = "";
		shared_ptr<Node> a = head;
		while (a != null) {
			auto g = a; auto h = a.link; auto k = head; auto p = pinned; var r = tuned; auto q = pinned.link;
			int z = 5; log += to_string(tuned);
			for (int i = 0; i < limit; i += 1) { z += i; }
			for (int j = 0; j < tuned; j += 1) { z += j; }
			int w = 0; while (w < limit) { w += 2; }
			log += to_string(z) + to_string(w) + to_string(g.use_count()) + (h == null ? "n" : "h") + to_string(k.v) + (p == a ? "P" : "-") + (q == null ? "q" : "Q") + to_string(p.use_count()) + to_string(r) + ",";
			a = a.link;
		}
		return log;
	}
}
shared_ptr<Box> bx = new Box();
bx.add(new Node(1)); bx.add(new Node(2)); bx.add(new Node(3));
pinned = bx.head.link;
bx.walk();
)JAI", "31144h3-Q43,31145h3PQ53,31144n3-Q33,", "declarations moved from fields and program names");
		});

		test("a_grafts_guard_runs_in_the_lane_and_fails_for_a_later_override", [this]() {
			const std::vector<std::string> steps = { R"JAI(
class Task {
	int state = 0; shared_ptr<Task> link = null;
	Task(int a_state) { state = a_state; }
	function busy() -> bool { return (state & 2) != 0; }
}
class Sched {
	shared_ptr<Task> cur = null; shared_ptr<Task> list = null;
	function add(shared_ptr<Task> t) { t.link = list; list = t; }
	function scan() -> string {
		string log = "";
		cur = list;
		while (cur != null) {
			if (cur.busy()) { log += "b"; } else { log += "."; }
			cur = cur.link;
		}
		return log;
	}
}
shared_ptr<Sched> sch = new Sched();
sch.add(new Task(1)); sch.add(new Task(2)); sch.add(new Task(3));
sch.scan();
)JAI", R"JAI(
class Late : Task {
	Late(int a_state) : Task(a_state) {}
	bool busy() override { print("L"); return state == 0; }
}
sch.add(new Late(0)); sch.add(new Task(2)); sch.add(new Late(2));
sch.scan();
)JAI" };
			const std::string oracle = run_steps(which::interp, steps);
			check_eq(std::string("L\nL\nbb.|.bbbb.|"), oracle, "expected");
			check_eq(oracle, run_steps(which::vm, steps), "vm");
			check_eq(oracle, run_steps(which::vm_reference, steps), "vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), "a row declined every " + std::to_string(every)); }
			}
		});

		test("nulls_land_in_handle_fields_and_locals", [this]() {
			// a null stored over a handle another holder keeps, over a null, into a field and a local: the object stays (its count shows the
			// handle the store gave up), the variable keeps its type for the next store, and a wrong class after the null raises its text
			all(R"JAI(
class Packet { int id = 0; shared_ptr<Packet> link = null; Packet(int a_id) { id = a_id; } }
class Other { int x = 1; }
class Queue {
	shared_ptr<Packet> head = null; shared_ptr<Packet> keep = null;
	function cycle(int n) -> string {
		string log = "";
		int i = 0;
		while (i < n) {
			shared_ptr<Packet> p = new Packet(i);
			keep = p;
			head = p;
			p.link = keep;
			log += to_string(p.use_count());
			p.link = null;
			head = null;
			head = null;
			log += to_string(p.use_count());
			shared_ptr<Packet> q = p;
			q = null;
			q = null;
			log += to_string(p.use_count()) + (head == null ? "n" : "h") + (q == null ? "n" : "q") + ",";
			head = p;
			i += 1;
		}
		return log;
	}
}
function wrong() -> string {
	shared_ptr<Queue> w = new Queue();
	string log = w.cycle(3);
	shared_ptr<Packet> local = new Packet(9);
	local = null;
	try { var o = new Other(); w.head = null; w.head = o; log += "stored"; } catch (e) { log += "[" + e + "]"; }
	try { var o = new Other(); local = o; log += "stored"; } catch (e) { log += "[" + e + "]"; }
	return log;
}
wrong();
)JAI", "422nn,422nn,422nn,[Cannot assign Other to field 'head' of Queue (declared shared_ptr<Packet>)][Cannot assign Other to 'local' (declared shared_ptr<Packet>)]", "nulls into handle fields and locals");
		});

		test("a_null_over_a_last_handle_runs_its_destructor_where_the_general_form_does", [this]() {
			all(R"JAI(
class Noisy { int id = 0; Noisy(int a_id) { id = a_id; print("+" + to_string(id)); } ~Noisy() { print("-" + to_string(id)); } }
class Holder {
	shared_ptr<Noisy> slot = null; shared_ptr<Noisy> other = null;
	function churn(int n) -> int {
		int s = 0; int i = 0;
		while (i < n) {
			slot = new Noisy(i);
			other = slot;
			print("a");
			slot = null;
			print("b");
			other = null;
			print("c");
			shared_ptr<Noisy> mine = new Noisy(100 + i);
			mine = null;
			print("d");
			s += i; i += 1;
		}
		return s;
	}
}
shared_ptr<Holder> h = new Holder();
h.churn(3);
)JAI", "+0\na\nb\n-0\nc\n+100\n-100\nd\n+1\na\nb\n-1\nc\n+101\n-101\nd\n+2\na\nb\n-2\nc\n+102\n-102\nd\n3", "a null store over a last handle");
		});

		test("destructors_run_where_the_general_form_runs_them", [this]() {
			all(R"JAI(
class Noisy { int id = 0; Noisy(int a_id) { id = a_id; print("+" + to_string(id)); } ~Noisy() { print("-" + to_string(id)); } }
function churn(int n) -> int {
	shared_ptr<Noisy> go = new Noisy(100);
	int s = 0; int i = 0;
	while (go != null) { shared_ptr<Noisy> held = new Noisy(i); s += i; int t = s * 2; s = t - s; print("." + to_string(held.use_count())); i += 1; if (i >= n) { go = null; } }
	print("!");
	return s;
}
churn(3);
)JAI", "+100\n+0\n.1\n-0\n+1\n.1\n-1\n+2\n.1\n-100\n-2\n!\n3", "a handle local's object dies at its scope's end, between the rows of the lane");
		});

		// What a run holds across instructions (the window and the stack's top, the receiver's layout verdict, the environment and its epoch
		// for the armed lookup rows) stands because no row runs script: the lane ends at every instruction that could. These walk a list with
		// such an instruction between two reads of what its script changes; a row that ran the script itself would go on with a window the
		// stack's growth had moved.
		test("a_destructor_at_a_store_runs_outside_the_lane", [this]() {
			agree(upset_walk("spare = here;"), "w300", "the stored-over field held its object's last handle");
		});

		test("a_destructor_at_a_scope_end_runs_outside_the_lane", [this]() {
			agree(upset_walk("{ shared_ptr<Node> last = new Node(500 + count); int inner = tuned + count; log += to_string(inner) + \"<\"; }"), "w300",
			      "the killed slot held its object's last handle");
		});

		test("a_destructor_at_a_pop_runs_outside_the_lane", [this]() {
			// a native's result: a script call's or a new's is dropped where the callee returns, and no POP runs
			agree(upset_walk("make_shared<Node>(Node(600 + count));"), "w300", "the popped value held its object's last handle");
		});

		test("a_declared_operator_at_a_handle_compare_runs_outside_the_lane", [this]() {
			agree(upset_prelude() + R"JAI(
}
class Key {
	int id = 0; shared_ptr<Key> next = null;
	Key(int a_id) { id = a_id; }
	bool operator!=(const shared_ptr<Key>& o) { dlog += "!"; upset(id); return id != o.id; }
	bool operator==(const shared_ptr<Key>& o) { dlog += "="; upset(id); return id == o.id; }
}
class Pair {
	shared_ptr<Key> left = null; shared_ptr<Key> right = null; shared_ptr<Key> cur = null; int count = 0;
	function walk() -> string {
		string log = "";
		cur = left;
		while (cur != null) {
			shared_ptr<Key> here = cur;
			pinned = here;
			int before = tuned + count;
			if (here != right) { log += "n"; } else { log += "s"; }
			int after = tuned + count;
			if (pinned == here) { log += "P"; } else { log += "p"; }
			if (here == right) { log += "E"; } else { log += "e"; }
			int last = tuned + count;
			log += to_string(before) + "/" + to_string(after) + "/" + to_string(last) + ":" + to_string(items.size()) + ",";
			count = count + 1;
			cur = here.next;
		}
		return log;
	}
}
shared_ptr<Pair> pair = new Pair();
pair.right = new Key(2);
pair.left = new Key(1); pair.left.next = new Key(2); pair.left.next.next = pair.right;
string walked = pair.walk();
quiet = true;
walked + "|" + dlog + "|" + to_string(tuned);
)JAI", "w300", "a class declares the compare");
		});

		test("an_accessor_at_a_member_read_runs_outside_the_lane", [this]() {
			agree(upset_prelude() + R"JAI(
}
class Gauge {
	int raw = 4; shared_ptr<Gauge> next = null;
	Gauge(int a_raw) { raw = a_raw; }
	int _get_w() { dlog += "g"; upset(raw); return raw + 1; }
}
class Meter {
	shared_ptr<Gauge> first = null; shared_ptr<Gauge> cur = null; int count = 0;
	function walk() -> string {
		string log = "";
		cur = first;
		while (cur != null) {
			shared_ptr<Gauge> here = cur;
			pinned = here;
			int before = tuned + count;
			int seen = here.w;
			int after = tuned + count;
			if (pinned == here) { log += "P"; } else { log += "p"; }
			log += to_string(before) + "/" + to_string(seen) + "/" + to_string(after) + ":" + to_string(items.size()) + ",";
			count = count + 1;
			cur = here.next;
		}
		return log;
	}
}
shared_ptr<Meter> meter = new Meter();
meter.first = new Gauge(1); meter.first.next = new Gauge(2); meter.first.next.next = new Gauge(3);
string walked = meter.walk();
quiet = true;
walked + "|" + dlog + "|" + to_string(tuned);
)JAI", "w300", "the member is an accessor");
		});

		test("the_budget_stops_a_loop_the_lane_runs", [this]() {
			const std::string spin = R"JAI(
class P { int v = 0; }
function spin() -> int { shared_ptr<P> go = new P(); int i = 0; int s = 0; while (go != null) { s += 1; s = s & 255; if (i < 0) { go = null; } } return s; }
spin();
)JAI";
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				auto e = make_for(w);
				e->execution_budget(0.05);
				check_throws([&]() { e->execute(spin); }, "the budget stops the loop");
				e->execution_budget(0);
				check_eq(std::string("7"), e->execute("int a = 3; int b = a + 4; b;").to_string(), "the next run starts clean");
			}
		});

		test("a_slot_of_a_kind_the_lane_never_takes_opens_no_gate", [this]() {
			// a reference parameter's and a string local's LOADs would decline every run: the compiler gives them no gate, so the dictionary
			// loop retires nothing at run time; the answers stay the interpreter's
			const std::string tally = R"JAI(
function tally(map<string, int>& tab, array<string>& src) -> int {
	int best = 0;
	for (auto& s : src) {
		int c = tab.get(s, 0) + 1;
		tab[s] = c;
		if (c > best) { best = c; }
	}
	return best;
}
array<string> src = [];
for (int i = 0; i < 40; ++i) { src.push(to_string(i % 7)); }
map<string, int> tab = {};
int r = 0;
for (int k = 0; k < 5; ++k) { r += tally(tab, src); }
to_string(r) + "," + to_string(tab.size()) + "," + to_string(tab["3"]);
)JAI";
			all(tally, "90,7,30", "the dictionary loop");
		});

		test("an_untyped_slot_transitions_between_string_and_int_phases", [this]() {
			const std::string phases = R"JAI(
function phase(int n, var text) -> int {
	int s = 0;
	var v = 0;
	for (int i = 0; i < n; ++i) {
		if (text) { v = "x"; } else { v = i; }
		var w = v;
		int k = 2;
		s += k;
	}
	return s;
}
int a = phase(64, true);
int b = phase(20000, false);
to_string(a) + "," + to_string(b);
)JAI";
			all(phases, "128,40000", "a load phase, then a hot phase");
		});

		test("program_scope_untyped_slot_transitions_between_phases", [this]() {
			const std::string phases = R"JAI(
int out = 0;
for (int p = 0; p < 2; ++p) {
	bool text = p == 0;
	int n = text ? 64 : 20000;
	int s = 0;
	var v = 0;
	for (int i = 0; i < n; ++i) {
		if (text) { v = "x"; } else { v = i; }
		var w = v;
		int k = 2;
		s += k;
	}
	out = s;
}
to_string(out);
)JAI";
			all(phases, "40000", "a load phase, then a hot phase, at program scope");
		});

		test("member_stores_write_fields_through_the_sites_cache", [this]() {
			// a scalar, a handle, a null and a var field's scalar stored through a handle local, the receiver, a bare field and a call's
			// result; a compound; a member temp the store gives up; a second class at the site is the executor's, which fills its row
			const std::string script = R"JAI(
class Node { int n = 0; float w = 0.0; bool on = false; shared_ptr<Node> next = null; var any = 0; Node(int a_n) { n = a_n; } }
class Wide : Node { int extra = 1; Wide(int a_n) : Node(a_n) { extra = a_n; } }
class Ring {
	shared_ptr<Node> head = null; shared_ptr<Node> at = null; int count = 0; float mass = 0.0;
	function fill(int k) {
		int i = 0;
		while (i < k) {
			shared_ptr<Node> made = null;
			if (i % 3 == 2) { made = new Wide(i); } else { made = new Node(i); }
			made.next = head;
			made.w = i * 0.5;
			made.on = i > 1;
			made.any = i;
			head = made;
			this.count = i + 1;
			i += 1;
		}
	}
	function walk() -> string {
		string log = "";
		at = head;
		while (at != null) {
			shared_ptr<Node> here = at;
			here.n = here.n + 10;
			here.n += 1;
			here.n++;
			here.w = 2.5;
			here.on = false;
			here.any = here.n;
			at.n = here.n * 2;
			shared_ptr<Node> after = here.next;
			here.next = null;
			here.next = after;
			mass = mass + here.w;
			log += to_string(here.n) + "," + to_string(here.any) + ";";
			at = here.next;
		}
		return log + to_string(count) + "," + to_string(mass);
	}
}
function first(shared_ptr<Ring> ring) -> shared_ptr<Node> { return ring.head; }
function poke(shared_ptr<Ring> ring, int rounds) -> int {
	int i = 0; int total = 0;
	while (i < rounds) {
		first(ring).n = i * 3;
		first(ring).next.w = 1.25;
		ring.head.any = i;
		total = total + ring.head.n + ring.head.any;
		i += 1;
	}
	return total;
}
shared_ptr<Ring> r = new Ring();
r.fill(5);
r.walk() + "|" + to_string(poke(r, 4)) + "|" + to_string(r.head.next.w);
)JAI";
			all(script, "32,16;30,15;28,14;26,13;24,12;5,12.5|24|1.25", "member stores over locals, the receiver, bare fields and results");
		});

		test("a_member_store_that_drops_a_last_handle_runs_its_destructor_in_order", [this]() {
			// the field's old object, a temporary base and a base its own field held die where the general store lets them go
			all(R"JAI(
class Tok { int id = 0; shared_ptr<Tok> link = null; shared_ptr<Tok> self = null; Tok(int a_id) { id = a_id; } ~Tok() { print("~" + to_string(id)); } }
function fresh(int id) -> shared_ptr<Tok> { return new Tok(id); }
function looped(int id) -> shared_ptr<Tok> { shared_ptr<Tok> t = new Tok(id); t.self = t; return t; }
function swap_in(shared_ptr<Tok> holder, shared_ptr<Tok> next) { holder.link = next; }
function run() -> string {
	shared_ptr<Tok> a = new Tok(1);
	int i = 0;
	while (i < 3) {
		print("s" + to_string(i));
		a.link = new Tok(10 + i);
		print("m" + to_string(i));
		shared_ptr<Tok> keep = a.link;
		a.link = null;
		print("n" + to_string(i));
		a.link = keep;
		swap_in(a, keep);
		i += 1;
	}
	a.link = null;
	print("b");
	fresh(20).id = 5;
	print("c");
	looped(30).self = null;
	print("d");
	shared_ptr<Tok> c = new Tok(50);
	c.link = new Tok(51);
	swap_in(c, new Tok(52));
	print("e");
	swap_in(c, null);
	print("f");
	return "done";
}
run();
)JAI", "s0\nm0\nn0\ns1\n~10\nm1\nn1\ns2\n~11\nm2\nn2\n~12\nb\n~5\nc\n~30\nd\n~51\ne\n~52\nf\n~50\n~1\ndone", "the object a member store lets go");
		});

		test("a_member_store_the_cache_cannot_take_is_its_executors", [this]() {
			// a setter, a class value's copy, a string and a container field, an int a float field widens, a var field's string and a value
			// the field refuses: each as the general store runs it, between stores the lane takes
			all(R"JAI(
class Base { int v = 0; float f = 0.0; bool on = false; shared_ptr<Base> peer = null; var any = 0; }
class Derived : Base { int more = 1; }
class Watched { int raw = 0; void _set_seen(int a) { print("set" + to_string(a)); raw = a; } function _get_seen() -> int { return raw; } }
class Inner { int k = 0; ~Inner() { print("~i" + to_string(k)); } }
class Outer { Inner part; string name = "o"; array<int> list = [1]; }
function stores(shared_ptr<Base> b, shared_ptr<Base> d, int round) -> string {
	string log = "";
	shared_ptr<Base> target = b;
	if (round % 2 == 1) { target = d; }
	target.v = round;
	target.f = round;
	target.f = round * 1.5;
	target.on = round > 1;
	target.peer = d;
	target.peer = b;
	target.any = round;
	target.any = "text";
	target.any = round * 2;
	target.v += round;
	target.f -= 0.25;
	log += to_string(target.v) + "," + to_string(target.f) + "," + to_string(target.on) + "," + to_string(target.any) + ";";
	return log;
}
function watched(shared_ptr<Watched> w, int n) -> int {
	int i = 0;
	while (i < n) { w.seen = i * 2; w.raw = w.raw + 1; i += 1; }
	return w.seen;
}
function values(int n) -> string {
	Outer o;
	int i = 0;
	while (i < n) {
		Inner fresh;
		fresh.k = i + 1;
		print("a" + to_string(i));
		o.part = fresh;
		print("b" + to_string(i));
		o.name = "n" + to_string(i);
		o.list = [i, i];
		i += 1;
	}
	return o.name + to_string(o.part.k) + to_string(o.list.size());
}
function wrong(shared_ptr<Base> b) -> string {
	string log = "";
	var loose = 2; b.v = loose; loose = "seven"; try { b.v = loose; log += "no"; } catch (e) { log += "!" + e; }
	return log + to_string(b.v);
}
shared_ptr<Base> b = new Base();
shared_ptr<Derived> d = new Derived();
string out = "";
int r = 0;
while (r < 4) { out += stores(b, d, r); r += 1; }
shared_ptr<Watched> w = new Watched();
out + to_string(watched(w, 3)) + "|" + values(3) + "|" + wrong(b);
)JAI", "set0\nset2\nset4\na0\nb0\n~i1\na1\nb1\n~i2\na2\nb2\n~i3\n~i3\n0,-0.25,false,0;2,1.25,false,2;4,2.75,true,4;6,4.25,true,6;5|n232|!Cannot assign string to field 'v' of Base (declared int)2",
			    "stores a row declines");
		});

		test("a_plain_functions_program_names_are_read_in_the_lane", [this]() {
			// a function no class's body reads a program-scope name as a typed operand, a member temp's consumer, a declaration's source, a compare's
			// operand and a pushed handle, across a callee that reassigns it; a function declared in a method reads the member of that name;
			// a string and a container are the executor's, and an overflow raises from the name's operand
			const std::string script = R"JAI(
const int GRID = 64;
int tuned = 3;
float scale = 1.5;
int calls = 0;
var loose = 7;
string label = "L";
var items = [1, 2, 3];
class Cell { int x = 0; int y = 0; shared_ptr<Cell> next = null; Cell(int a_x, int a_y) { x = a_x; y = a_y; } }
shared_ptr<Cell> head = null;
function retune(int by) { tuned = tuned + by; calls += 1; }
function build(int n) { int i = 0; while (i < n) { shared_ptr<Cell> c = new Cell(i * 3, i + 1); c.next = head; head = c; i += 1; } }
function walk() -> string {
	string log = "";
	shared_ptr<Cell> at = head;
	int total = 0;
	while (at != null) {
		int key = at.y * GRID + at.x;
		int t = tuned + total;
		int g = tuned;
		float s = scale * 2.0;
		float f = scale;
		int cx = at.x / tuned;
		if (total < tuned) { log += "<"; }
		if (at.x > loose) { log += "v"; }
		if (at == head) { log += "h"; }
		retune(1);
		int after = tuned + 1;
		total = total + key + t + g + cx + after + items.size();
		log += to_string(s + f) + label + ",";
		at = at.next;
	}
	return log + to_string(total) + "," + to_string(tuned) + "," + to_string(calls);
}
int level = 5;
class Box {
	int level = 9; int floor = 2;
	function sum(int n) -> int {
		function inner(int k) -> int { int i = 0; int acc = 0; while (i < k) { acc = acc + level + i; if (acc > level) { acc -= 1; } int l = level; acc += l; i += 1; } return acc; }
		return inner(n);
	}
}
function outer(int k) -> int { int i = 0; int acc = 0; while (i < k) { acc = acc + level + i; if (acc > level) { acc -= 1; } int l = level; acc += l; i += 1; } return acc; }
function over() -> string {
	int big = 9223372036854775800; int i = 0; string log = "";
	try { while (i < 4) { big = big + tuned; i += 1; } } catch (e) { log = "!" + e; }
	return log + to_string(i);
}
build(4);
shared_ptr<Box> box = new Box();
int top = 0; int n = 0;
while (n < 5) { top = top + tuned + level; n += 1; }
walk() + "|" + to_string(box.sum(4)) + "/" + to_string(outer(4)) + "|" + to_string(top) + "|" + over();
)JAI";
			all(script, "<vh4.5L,4.5L,4.5L,4.5L,3509,7,4|75/43|40|!Integer overflow in '+'1", "program-scope names in plain frames");
		});

		test("a_declaration_between_runs_rearms_a_plain_frames_names", [this]() {
			// a new program-scope declaration moves the environment's epoch: the armed rows miss once and the executor arms them again
			const std::vector<std::string> steps = {
				"int base = 10; float rate = 0.5;\nfunction mix(int n) -> string { int i = 0; int acc = 0; float w = 0.0; while (i < n) { acc = acc + base + i; w = w + rate; if (acc > base) { acc -= 2; } i += 1; } return to_string(acc) + \"/\" + to_string(w); }\nmix(6);",
				"int later = 4; base = base + later; mix(6);",
				"function shift() { base = base * 2; rate = rate + 1.0; }\nshift(); mix(6) + mix(3);",
			};
			const std::string oracle = run_steps(which::interp, steps);
			check_eq(std::string("65/3.0|89/3.0|173/9.083/4.5|"), oracle, "the steps' values");
			check_eq(oracle, run_steps(which::vm, steps), "vm");
			check_eq(oracle, run_steps(which::vm_reference, steps), "vm-reference");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), "a row declined every " + std::to_string(every)); }
			}
		});

		test("a_run_of_one_row_that_declines_closes_its_entry", [this]() {
			// after the builtin's call a run enters at the declaration (a row), and the store after it puts a var slot's string into a string
			// field (the executor's): each run takes one row and declines, which costs more than it saves, so the entry backs off as one
			// that takes none does
			const std::string script = R"JAI(
var items = [1, 2, 3];
class Rec { int n = 0; string name = ""; }
shared_ptr<Rec> keep = new Rec();
function spin(int k) -> string {
	shared_ptr<Rec> go = keep; shared_ptr<Rec> p = keep; var s = "x"; int i = 0;
	while (go != null) { int v = items.size(); p.name = s; p.n = p.n + v; i += 1; if (i >= k) { go = null; } }
	return p.name + to_string(p.n);
}
spin(400);
)JAI";
			all(script, "x1200", "a string stored after a declaration");
		});

		test("a_destructor_at_a_member_store_runs_outside_the_lane", [this]() {
			agree(upset_walk("{ shared_ptr<Node> made = new Node(700 + count); made.next = new Node(800 + count); made.next = null; int inner = tuned + count; log += to_string(inner) + \"<\"; }"),
			      "w300", "the stored-over field of a local's object held the last handle");
			agree(upset_walk("make_shared<Node>(Node(900 + count)).id = 5;"), "w300", "the base a member store pops held its object's last handle");
		});

		test("member_reads_and_stores_go_through_a_reference_to_an_element", [this]() {
			// `Entity& e = es[i]`, a by-reference loop variable and a by-reference parameter name an element of an array of objects: a
			// member read and a member store find the instance where the array keeps it. A replaced element reads through; a removed, a
			// moved and a cleared one raise at the touch; a reference to a local's object and one to a null handle are the executor's
			const std::string script = R"JAI(
class Entity { int x = 0; int vx = 0; float w = 0.5; shared_ptr<Entity> mate = null; var any = 3; Entity() {} Entity(int a) { x = a; } }
class Fast : Entity { int boost = 5; Fast(int a) : Entity(a) { vx = 2; } }
class Gate { int n = 0; }
function walk(array<Entity>& es) -> string {
	shared_ptr<Gate> go = new Gate();
	string log = ""; int i = 0;
	while (go != null) {
		Entity& e = es[i];
		int a = e.x + i;
		e.vx = a;
		e.x = e.x + e.vx;
		e.w = e.w + 1.0;
		int twice = e.vx * 2;
		if (e.x > 30) { log += "+"; }
		var loose = e.any;
		e.any = twice;
		e.vx = 7;
		log += to_string(e.x) + "/" + to_string(twice) + "/" + to_string(loose) + "/" + to_string(e.w) + ",";
		i += 1;
		if (i >= es.size()) { go = null; }
	}
	return log;
}
function replaced(array<Entity>& es) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	Entity& e = es[1];
	while (go != null) {
		try {
			if (i == 3) { es[1] = Fast(50); }
			int a = e.x + i;
			e.vx = a;
			log += to_string(a) + ":" + to_string(es[1].vx) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= 6) { go = null; }
	}
	return log;
}
function removed(array<Entity>& es) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	Entity& e = es[es.size() - 1];
	while (go != null) {
		try {
			if (i == 3) { es.pop(); }
			int a = e.x + i;
			log += to_string(a) + ",";
		} catch (err) { log += "!" + err + ","; }
		try { e.vx = i; log += "s,"; } catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= 5) { go = null; }
	}
	return log;
}
function moved(array<Entity>& es) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	Entity& e = es[1];
	while (go != null) {
		try {
			if (i == 3) { es.insert(0, Entity(77)); }
			int a = e.x + i;
			log += to_string(a) + ",";
		} catch (err) { log += "!" + err + ","; }
		try { e.vx = i; log += "s,"; } catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= 5) { go = null; }
	}
	return log;
}
function cleared(array<Entity>& es) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	Entity& e = es[0];
	while (go != null) {
		try {
			if (i == 2) { es.clear(); }
			int a = e.x + i;
			e.vx = a;
			log += to_string(a) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= 4) { go = null; }
	}
	return log;
}
function cursor(array<Entity>& es) -> string {
	string log = "";
	for (Entity& e : es) { int a = e.x + 1; e.vx = a; e.x = e.x + e.vx; log += to_string(e.x) + ";"; }
	return log;
}
function nudge(Entity& e, int k) -> int { e.vx = e.vx + k; int n = e.x + e.vx; e.x = n; return n; }
function through_parameters(array<Entity>& es) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	Entity own = Entity(100);
	while (go != null) {
		log += to_string(nudge(es[i % es.size()], i)) + "/" + to_string(nudge(own, i)) + ",";
		i += 1; if (i >= 12) { go = null; }
	}
	return log + to_string(own.x);
}
function handles(array<shared_ptr<Entity>>& hs) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		try {
			shared_ptr<Entity>& h = hs[i];
			int a = h.x + i;
			h.vx = a;
			log += to_string(h.x + h.vx) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= hs.size()) { go = null; }
	}
	return log;
}
array<Entity> es = [];
for (int i = 0; i < 4; ++i) { es.push(Entity(i * 10)); }
es.push(Fast(60));
array<shared_ptr<Entity>> hs = [new Entity(1), null, new Fast(3), new Entity(4)];
string out = walk(es) + "|" + replaced(es) + "|" + cursor(es) + "|" + through_parameters(es) + "|" + handles(hs) + "|" + moved(es) + "|" + removed(es) + "|" + cleared(es);
out;
)JAI";
			all(script, "0/0/3/1.5,21/22/3/1.5,+42/44/3/1.5,+63/66/3/1.5,+124/128/3/1.5,|21:21,22:22,23:23,53:53,54:54,55:55,|1;101;85;127;249;|2/100,153/101,130/104,194/110,378/120,8/135,211/156,182/184,269/220,516/265,24/320,280/386,386|2,!Cannot access 'x' on null ('h' is null),8,11,|280,s,281,s,282,s,283,s,284,s,|516,s,517,s,518,s,!Reference to a removed array element,!Reference to a removed array element,!Reference to a removed array element,!Reference to a removed array element,|77,78,!Reference to a removed array element,!Reference to a removed array element,", "members through element references");
		});

		test("an_element_references_member_rows_take_their_runs", [this]() {
			// each run enters at the read of e.x behind the reference's declaration: a run that declined there would retire its entry
			const std::string script = R"JAI(
class Entity { int x = 0; int vx = 0; Entity(int a) { x = a; } }
class Gate { int n = 0; }
function steer(array<Entity>& es, int rounds) -> int {
	shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0;
	while (go != null) {
		Entity& e = es[i % 5];
		int cx = e.x / 3;
		e.vx = cx;
		sum += e.vx;
		i += 1;
		if (i >= rounds) { go = null; }
	}
	return sum;
}
array<Entity> es = [];
for (int i = 0; i < 5; ++i) { es.push(Entity(i * 9)); }
steer(es, 400);
)JAI";
			all(script, "2400", "a loop over element references");
		});

		test("member_reads_and_stores_go_through_a_reference_to_a_named_object", [this]() {
			// a `P&` parameter bound to a global, to the caller's local, to an array's element and to a handle's object, a `const P&` and
			// a reference local: a member read and a member store find the instance the reference names; one bound to another object's
			// field is the executor's. A referent a callee replaces reads through to the new object; a handle's object or a field's
			// owner that a callee drops, and a reference declared narrower than what it names now, raise at the touch
			const std::string script = R"JAI(
class P { int kind = 3; int count = 0; float w = 0.5; var any = 2; P() {} P(int k) { kind = k; } }
class Q : P { int extra = 7; Q(int k) : P(k) {} }
class Gate { int n = 0; }
class Holder { P cur; int own = 1; }
P gp;
shared_ptr<P> gh = new P(5);
shared_ptr<Holder> holder = new Holder();
array<P> gps = [P(1), P(2), P(6)];
P wide = Q(4);
function walk(P& p, int n) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		int a = p.kind + i;
		if (p.kind == 3) { log += "="; }
		p.count = p.count + a;
		p.w = p.w + 1.0;
		var loose = p.any;
		p.any = a;
		int twice = p.count * 2;
		log += to_string(a) + "/" + to_string(twice) + "/" + to_string(loose) + "/" + to_string(p.w) + ",";
		i += 1; if (i >= n) { go = null; }
	}
	return log;
}
function peek(const P& p, int n) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0; int sum = 0;
	while (go != null) {
		if (p.kind < 4) { sum += 1; }
		int t = p.kind * 2 + p.count;
		sum += t;
		i += 1; if (i >= n) { go = null; }
	}
	return to_string(sum);
}
function from_local(int n) -> string { P q = P(8); string r = walk(q, n); return r + to_string(q.count) + ";" + peek(q, n); }
function reference_local(int n) -> string {
	P q = P(9); P& e = q;
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		int a = e.kind + i;
		e.count = e.count + a;
		if (e.count > 20) { log += "+"; }
		log += to_string(a) + ",";
		i += 1; if (i >= n) { go = null; }
	}
	return log + to_string(q.count);
}
function own_field(shared_ptr<Holder> h, int n) -> string { P& e = h.cur; int i = 0; shared_ptr<Gate> go = new Gate(); int sum = 0;
	while (go != null) { e.count = e.count + e.kind; sum += e.count; i += 1; if (i >= n) { go = null; } }
	return to_string(sum) + "/" + to_string(h.cur.count);
}
function replace_global(int k) { gp = P(k); }
function replace_handle(int k) { gh = new P(k); }
function drop_handle() { gh = null; }
function replace_field(int k) { holder.cur = P(k); }
function drop_holder() { holder = null; }
function replace_element(int k) { gps[1] = Q(k); }
function narrow_wide() { wide = P(1); }
function replaced(P& p, int which, int n) -> string {
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		try {
			int a = p.kind;
			if (i == 2) {
				if (which == 0) { replace_global(i + 10); }
				if (which == 1) { replace_handle(i + 20); }
				if (which == 2) { replace_field(i + 30); }
				if (which == 3) { replace_element(i + 40); }
				if (which == 4) { drop_handle(); }
				if (which == 5) { drop_holder(); }
			}
			int b = p.kind;
			p.count = p.count + 1;
			log += to_string(a) + "/" + to_string(b) + "/" + to_string(p.count) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= n) { go = null; }
	}
	return log;
}
function narrowed(int n) -> string {
	Q& d = dynamic_cast<Q&>(wide);
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		try {
			if (i == 3) { narrow_wide(); }
			int a = d.kind + d.extra;
			d.count = d.count + a;
			log += to_string(a) + ":" + to_string(d.count) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= n) { go = null; }
	}
	return log;
}
string out = walk(gp, 4) + "|" + peek(gp, 4) + "|" + from_local(3) + "|" + walk(holder.cur, 3) + "|" + walk(gps[2], 3) + "|" + walk(gh, 3) + "|" + reference_local(4) + "|" + own_field(holder, 3);
out += "|" + replaced(gp, 0, 5) + "|" + replaced(gh, 1, 5) + "|" + replaced(holder.cur, 2, 5) + "|" + replaced(gps[1], 3, 5) + "|" + narrowed(6);
out += "|" + replaced(gh, 4, 4);
out += "|" + replaced(holder.cur, 5, 4);
out;
)JAI";
			all(script, "=3/6/2/1.5,=4/14/3/2.5,=5/24/4/3.5,=6/36/5/4.5,|100|8/16/2/1.5,9/34/8/2.5,10/54/9/3.5,27;129|=3/6/2/1.5,=4/14/3/2.5,=5/24/4/3.5,|6/12/2/1.5,7/26/6/2.5,8/42/7/3.5,|5/10/2/1.5,6/22/5/2.5,7/36/6/3.5,|9,10,+11,+12,42|54/21|3/3/19,3/3/20,3/12/1,12/12/2,12/12/3,|5/5/19,5/5/20,!Reference to a destroyed object,!Reference to a destroyed object,!Reference to a destroyed object,|3/3/22,3/3/23,3/32/1,32/32/2,32/32/3,|2/2/1,2/2/2,2/42/1,42/42/2,42/42/3,|11:11,11:22,11:33,!Reference to a 'Q' now names a 'P',!Reference to a 'Q' now names a 'P',!Reference to a 'Q' now names a 'P',|22/22/1,22/22/2,!Reference to a destroyed object,!Reference to a destroyed object,|32/32/4,32/32/5,!Reference to a destroyed object,!Reference to a destroyed object,", "member rows behind references to named objects");
			// a reference to a field no object is of (a vector's components are the executor's), to an untyped field whose value changes
			// kind, and to a handle field that is null and then holds an object
			all(R"JAI(
class P { int kind = 3; int count = 0; }
class Gate { int n = 0; }
class Body { math::vec3 pos = math::vec3(1.0, 2.0, 3.0); P inner; var loose = 5; shared_ptr<P> link = null; }
function components(Body& b, int n) -> string {
	math::vec3& p = b.pos;
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		float a = p.x + 1.0;
		p.y = p.y + a;
		if (p.z > 2.5) { log += "z"; }
		log += to_string(a) + "/" + to_string(p.y) + ",";
		i += 1; if (i >= n) { go = null; }
	}
	return log;
}
function untyped(Body& b, int n) -> string {
	var& u = b.loose;
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		try {
			if (i == 1) { b.loose = P(); }
			if (i == 3) { b.loose = "text"; }
			int a = u.kind + i;
			u.count = u.count + a;
			log += to_string(a) + ":" + to_string(u.count) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= n) { go = null; }
	}
	return log;
}
function linked(Body& b, int n) -> string {
	shared_ptr<P>& l = b.link;
	shared_ptr<Gate> go = new Gate(); string log = ""; int i = 0;
	while (go != null) {
		try {
			if (i == 1) { b.link = new P(); }
			int a = l.kind + i;
			l.count = l.count + a;
			log += to_string(a) + ":" + to_string(l.count) + ",";
		} catch (err) { log += "!" + err + ","; }
		i += 1; if (i >= n) { go = null; }
	}
	return log;
}
Body body;
components(body, 3) + "|" + untyped(body, 5) + "|" + linked(body, 4);
)JAI", "z2.0/4.0,z2.0/6.0,z2.0/8.0,|!int has no member 'kind',4:4,5:9,!string has no member 'kind',!string has no member 'kind',|!Cannot access 'kind' on null ('l' is null),4:4,5:9,6:15,", "member rows behind references to fields");
		});

		test("a_reference_to_a_named_objects_member_rows_take_their_runs", [this]() {
			// each loop's runs enter at a member read behind the reference: a run that declined there would retire its entry. A field's
			// reference and one declared narrower than its storage are the executor's every time, and their entries do retire
			const std::string prelude = R"JAI(
class P { int x = 0; int vx = 0; P(int a) { x = a; } }
class Q : P { int extra = 2; Q(int a) : P(a) {} }
class Gate { int n = 0; }
class Holder { P cur = P(7); }
function steer(P& p, int rounds) -> int {
	shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0;
	while (go != null) {
		int cx = p.x / 3;
		p.vx = cx + i;
		sum += p.vx;
		i += 1;
		if (i >= rounds) { go = null; }
	}
	return sum;
}
function watch(const P& p, int rounds) -> int {
	shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0;
	while (go != null) {
		int cx = p.x / 3;
		if (p.x > i) { sum += 1; }
		sum += cx;
		i += 1;
		if (i >= rounds) { go = null; }
	}
	return sum;
}
)JAI";
			struct binding { const char* what; const char* setup; const char* call; const char* value; };
			static const binding k_bindings[] = {
				{ "a global", R"JAI(P gp = P(9);)JAI", "steer(gp, 400);", "81000" },
				{ "a caller's local", R"JAI(function from_local(int n) -> int { P q = P(12); return steer(q, n); })JAI", "from_local(400);", "81400" },
				{ "a handle's object", R"JAI(shared_ptr<P> gh = new P(15);)JAI", "steer(gh, 400);", "81800" },
				{ "a const reference", R"JAI(P gp = P(9);)JAI", "watch(gp, 400);", "1209" },
				{ "a reference local", R"JAI(function through_local(int rounds) -> int { P q = P(18); P& e = q; shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0; while (go != null) { int cx = e.x / 3; e.vx = cx + i; sum += e.vx; i += 1; if (i >= rounds) { go = null; } } return sum; })JAI", "through_local(400);", "82200" },
			};
			for (const binding& b : k_bindings) {
				const std::string script = prelude + b.setup + "\n" + b.call;
				all(script, b.value, std::string("a loop over a reference to ") + b.what);
			}
			const std::string field = prelude + "shared_ptr<Holder> holder = new Holder();\nsteer(holder.cur, 400);";
			all(field, "80600", "a loop over a reference to another object's field");
			const std::string narrowed = prelude + R"JAI(P wide = Q(4);
function narrowed(int rounds) -> int { Q& d = dynamic_cast<Q&>(wide); shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0; while (go != null) { int cx = d.x / 3; d.vx = cx + d.extra; sum += d.vx; i += 1; if (i >= rounds) { go = null; } } return sum; }
narrowed(400);
)JAI";
			all(narrowed, "1200", "a loop over a reference declared narrower than its storage");
		});

		test("a_class_reloaded_inside_a_loop_the_lane_runs_is_read_where_its_fields_now_live", [this]() {
			// the loop's runs read fields of a handle and of this; a host call between two runs reloads a class with a field added, the fields
			// reordered, then one removed: a slot past an instance's table or an absent cell declines to the executor, which reads or raises
			const std::string script = R"JAI(
class P { int a = 1; int b = 2; int c = 3; }
class Gate { int n = 0; }
class Walker {
	int wa = 10; int wb = 20;
	function walk(shared_ptr<P> p, int rounds, string first, string second) -> string {
		shared_ptr<Gate> go = new Gate(); int i = 0; string log = "";
		try {
			while (go != null) {
				int x = p.b * 10 + wb;
				if (p.b == 2) { log += "="; }
				if (p.c > wa) { log += ">"; }
				int y = p.a + wa;
				log += to_string(x + y) + ",";
				i += 1;
				if (i == 2) { reload(first); }
				if (i == 4) { reload(second); }
				if (i >= rounds) { go = null; }
			}
		} catch (e) { return log + "!" + e; }
		return log;
	}
	function tally(int rounds, string first, string second) -> string {
		shared_ptr<Gate> go = new Gate(); int i = 0; string log = "";
		try {
			while (go != null) {
				int x = wb * 2 + wa;
				if (wb == 20) { log += "="; }
				if (this.wa < wb) { log += "<"; }
				log += to_string(x) + ",";
				i += 1;
				if (i == 2) { reload(first); }
				if (i == 4) { reload(second); }
				if (i >= rounds) { go = null; }
			}
		} catch (e) { return log + "!" + e; }
		return log;
	}
}
shared_ptr<P> p = new P();
p.a = 5; p.c = 30;
shared_ptr<Walker> w = new Walker();
string handle = w.walk(p, 6, "class P { int c = 3; int z = 9; int b = 2; int a = 1; }", "class P { int b = 2; int c = 3; }");
string self = w.tally(6, "class Walker { int wz = 7; int wb = 20; int wa = 10; function tally(int rounds, string first, string second) -> string { return \"again\"; } }",
	"class Walker { int wb = 20; function tally(int rounds, string first, string second) -> string { return \"again\"; } }");
handle + "|" + self + "|" + w.tally(1, "", "");
)JAI";
			const auto run_reloading = [](which w, const std::string& text) {
				auto e = make_for(w);
				jai::engine* raw = e.get();
				e->add_function("reload", [raw](std::string source) { if (!source.empty()) { raw->execute(source); } });
				auto printed = std::make_shared<std::ostringstream>();
				e->set_output_stream(printed);
				std::string value;
				try { value = e->execute(text).to_string(); } catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
				return printed->str() + value;
			};
			const std::string oracle = run_reloading(which::interp, script);
			check_eq(std::string("=>55,=>55,=>55,=>55,=>!P has no member 'a'|=<50,=<50,=<50,=<50,!Undefined variable 'wa'|again"), oracle, "a reload between runs: expected");
			check_eq(oracle, run_reloading(which::vm, script), "a reload between runs: vm");
			check_eq(oracle, run_reloading(which::vm_reference, script), "a reload between runs: vm-reference");
		});

		test("a_bool_fields_branch_runs_in_the_lane", [this]() {
			// `if (x.flag)` over a field the base's declared class declares bool: the member read and the bool's branch in one run, a field of
			// this, of a class value, of a handle parameter, local or field. A subclass's getter of that name, a var field that holds a bool then
			// an int and a null base are the general read's, whose print, truthiness and error text show here
			const std::string script = R"JAI(
class P { int kind = 3; bool on = false; var any = true; P(bool a) { on = a; } }
class Q : P { function _get_on() -> bool { print("g"); return kind > 2; } Q(bool a) : P(a) {} }
class Gate { int n = 0; }
class R {
	P cur = P(true);
	shared_ptr<P> held = new P(false);
	function scan(shared_ptr<P> p, int rounds) -> string {
		shared_ptr<Gate> go = new Gate(); int i = 0; int n = 0; string log = "";
		while (go != null) {
			log += ".";
			if (p.on) { n += 1; }
			shared_ptr<P> here = p;
			if (cur.on) { n += 10; }
			if (held.on) { n += 100; }
			if (here.on) { n += 1000; }
			if (p.any) { n += 10000; }
			i += 1;
			if (i == 2) { p.on = !p.on; p.any = 0; held.on = true; cur.on = false; }
			if (i >= rounds) { go = null; }
		}
		held.on = false; cur.on = true;
		return log + to_string(n);
	}
	function gone(shared_ptr<P> p) -> string {
		try { if (p.on) { return "on"; } return "off"; } catch (e) { return "!" + e; }
	}
}
shared_ptr<R> r = new R();
)JAI";
			all(script + "r.scan(new P(true), 4) + \"|\" + r.scan(new Q(false), 3) + \"|\" + r.gone(null);",
			    "g\ng\ng\ng\ng\ng\ng\n....22222|...23123|!Cannot access 'on' on null ('p' is null)", "bool fields as conditions");
		});

		test("a_bool_fields_compare_runs_in_the_lane", [this]() {
			// `x.flag == true` and `x.flag != false` take the lane's bool row (and the dispatcher's): a run that enters at the compare keeps its
			// entry. A subclass's getter, a var field that holds a bool then an int, a bool against an int and a null base are the general
			// compare's or read's, and a bool against an int compares as 0 or 1 on every backend
			const std::string prelude = R"JAI(
class P { bool on = false; var any = true; P(bool a) { on = a; } }
class Q : P { function _get_on() -> bool { print("g"); return true; } Q() : P(false) {} }
class Gate { int n = 0; }
function tally(shared_ptr<P> p, int rounds, bool retype) -> string {
	shared_ptr<Gate> go = new Gate(); int i = 0; int n = 0; string log = "";
	while (go != null) {
		log += ".";
		if (p.on == true) { n += 1; }
		log += ".";
		if (p.on != false) { n += 10; }
		log += ".";
		if (p.any == true) { n += 100; }
		i += 1;
		if (i == 2) { p.on = !p.on; if (retype) { p.any = 1; } }
		if (i >= rounds) { go = null; }
	}
	return to_string(n);
}
function mixed(shared_ptr<P> p) -> string { var one = 1; if (p.on == one) { return "eq"; } return "ne"; }
function gone(shared_ptr<P> p) -> string { try { if (p.on == true) { return "on"; } return "off"; } catch (e) { return "!" + e; } }
)JAI";
			all(prelude + "tally(new P(true), 400, true) + \"|\" + tally(new Q(), 3, true) + \"|\" + mixed(new P(true)) + \"|\" + gone(null);",
			    "g\ng\ng\ng\ng\ng\ng\n40022|333|eq|!Cannot access 'on' on null ('p' is null)", "bool fields compared with bools");
			agree("class P { bool on = true; }\nfunction f(shared_ptr<P> q) -> string { if (q.on == 1) { return \"eq\"; } return \"ne\"; }\nf(new P());",
			      "eq", "a bool field against an int literal compares as 1");
		});

		test("pushed_scalar_expressions_c4_parity", [this]() {
			// C4: computed scalar arguments and returned scalars (`f(n - 1)`, `return a + b`):
			// ints, floats, mixed, bitwise, string fallback, overflow, zero divisor, deep stack growth
			all(R"JAI(
function fib(int n) -> int {
	if (n <= 1) { return n; }
	return fib(n - 1) + fib(n - 2);
}
function pair(float a, int b) -> float { return a + b; }
function join(string a, string b) -> string { return a + b; }
function safe_div(int a, int b) -> string {
	try { return to_string(a / b); } catch (e) { return "!" + e; }
}
function safe_ov(int a, int b) -> string {
	try { return to_string(a + b); } catch (e) { return "!" + e; }
}
to_string(fib(14)) + "|" + to_string(pair(1.5, 2)) + "|" + join("ab", "cd") + "|" + safe_div(10, 0) + "|" + safe_ov(9223372036854775807, 1);
)JAI", "377|3.5|abcd|!Division by zero|!Integer overflow in '+'", "C4 pushed scalar expressions");
		});

		test("a_constant_true_loop_tests_its_condition_only_on_entry", [this]() {
			const std::string script = R"JAI(
class P { int v = 0; }
function drain(int n) -> int {
	shared_ptr<P> go = new P();
	int s = 0; int i = 0;
	while (true) {
		i += 1;
		if (i % 3 == 0) { continue; }
		s += i;
		if (go == null || i >= n) { break; }
	}
	while (true) {
		s += 1;
		while (true) { s += 2; if (go != null && s % 5 == 0) { break; } }
		if (go != null && s % 7 == 0) { return s; }
	}
	return -1;
}
int t = 0;
for (int r = 0; r < 6; ++r) { t = t * 3 + drain(r + 4); }
t;
)JAI";
			all(script, "12775", "breaks, a continue, a return and a nested loop");
			const std::vector<bool> onto = back_edges_onto_true_tests(listing(script), "drain");
			check_true(onto.size() >= 3, "drain's three loops have back edges:\n" + listing_of(listing(script), "drain"));
			check_true(std::find(onto.begin(), onto.end(), true) == onto.end(), "no back edge lands on its loop's constant-true test:\n" + listing_of(listing(script), "drain"));
		});

		test("a_jump_extends_a_run_and_opens_none", [this]() {
			const std::string script = R"JAI(
class P {
	int a = 3;
	int b = 0;
	int one(int x) { switch (x) { default: return a + x; } }
	int two(int x) { switch (x) { default: { b = x; return a + x; } } }
}
shared_ptr<P> p = new P();
int s = 0;
for (int i = 0; i < 4; ++i) { s += p.one(i) * 10 + p.two(i); }
s;
)JAI";
			all(script, "198", "a jump before one row and before two");
		});

		test("a_branch_onto_a_jump_goes_where_the_jump_goes", [this]() {
			const std::string script = R"JAI(
class Gate { int n = 0; }
int pick(int a) { return a < 0 ? 0 - a : a; }
function ladder(int rounds) -> int {
	shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0;
	while (go != null) {
		if (i % 2 == 0) {
			if (i % 3 == 0) { sum += 5; }
		} else {
			sum += 1;
		}
		sum += pick(i - 4);
		i += 1;
		if (i >= rounds) { go = null; }
	}
	return sum;
}
function leaves(int rounds) -> int {
	shared_ptr<Gate> go = new Gate(); int i = 0; int sum = 0;
	while (go != null) {
		i += 1;
		if (i < rounds) { sum += i; } else break;
	}
	return sum;
}
ladder(40) * 1000 + leaves(9);
)JAI";
			all(script, "695036", "nested ifs, a grafted ternary and a break as an else");
		});
	}
};

}

using lean_lane_tests = jai::foundry::tests::lean_lane_tests;
FOUNDRY_REGISTER(lean_lane_tests)
