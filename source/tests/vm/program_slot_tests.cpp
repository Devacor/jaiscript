#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <chrono>
#include <string>
#include <vector>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A top-level statement's block-scoped names take program-frame slots (detail::program_slot_pass), and its lambdas take them from there.
// Every observable stays the interpreter's, which keeps them in the environment: destructor order, captures, debug::locals,
// reflect::instances, a re-run, coroutines and error texts.
class program_slot_tests : public suite {
public:
	program_slot_tests() : suite("Program Slots") {}

	static constexpr const char* k_prelude = R"(
		string LOG = "";
		class Token { string name = ""; Token() {} Token(string n) { name = n; } ~Token() { LOG = LOG + "~" + name; } }
		array<Token> tokens(string a, string b) { array<Token> r; r.push(Token(a)); r.push(Token(b)); return r; }
	)";

	static std::string run_on(jai::backend_type a_backend, bool a_reference, const std::string& a_program, bool a_proofs) {
		auto eng = jai::engine::make();
		eng->set_backend(a_backend);
		eng->vm_reference_mode(a_reference);
		eng->import_recheck_interval(0);
		jai::stdlib::register_all(eng);
		if (!a_proofs) { eng->type_proofs(false); }
		try { return eng->execute(std::string(k_prelude) + a_program).as_string(); }
		catch (const std::exception& e) { return std::string("threw: ") + e.what(); }
	}

	// the interpreter, the vm and the vm-reference agree with the expected text, proofs on and off
	void same(const std::string& a_program, const std::string& a_expected) {
		for (const bool proofs : {true, false}) {
			const std::string label = proofs ? "" : " (proofs off)";
			check_eq(a_expected, run_on(jai::backend_type::interpreter, false, a_program, proofs), "interpreter" + label);
			check_eq(a_expected, run_on(jai::backend_type::vm, false, a_program, proofs), "vm" + label);
			check_eq(a_expected, run_on(jai::backend_type::vm, true, a_program, proofs), "vm-reference" + label);
		}
	}

	static std::string listing(const std::string& a_program) {
		auto eng = jai::engine::make();
		eng->set_backend(jai::backend_type::vm);
		jai::stdlib::register_all(eng);
		std::string out;
		eng->disassembly_sink([&out](const std::string& a_listing, const std::string&) { out += a_listing; out += "\n"; });
		try { eng->execute(std::string(k_prelude) + a_program); } catch (const std::exception& e) { out += std::string("threw: ") + e.what(); }
		const size_t script = out.find("== <script>");
		const size_t next = script == std::string::npos ? std::string::npos : out.find("\n== ", script + 1);
		return script == std::string::npos ? out : out.substr(script, next == std::string::npos ? std::string::npos : next - script);
	}

	void forge_tests() override {
		test("a_program_scope_try_keeps_its_loops_in_slots", [this]() {
			const std::string program = R"(
				const int N = 3000;
				int acc = 0;
				int prev = 1;
				try {
					for (int i = 0; i < N; ++i) { int cur = (prev * 3 + i) % 1009; acc += cur; prev = cur; }
				} catch (e) { print(e); }
				to_string(acc);
			)";
			same(program, "1512265");
			const std::string l = listing(program);
			check_true(l.find("slot=env 'i'") == std::string::npos && l.find("slot=env 'cur'") == std::string::npos,
			           "the try's loop variable and its body's locals are slots: " + l);
		});
		test("a_program_scope_try_unwinds_its_slotted_locals_in_order", [this]() {
			// a throw out of a slotted body inside the try: the locals the try's body and its loop declared die as the interpreter's scopes
			// end them, the handler's variable shadows a slotted name of an enclosing loop, and the program goes on after the handler
			same(R"(
				class Held { string name; Held(string n) { name = n; LOG += "+" + n; } ~Held() { LOG += "~" + name; } }
				int boom(int k) { if (k == 2) { throw "boom " + to_string(k); } return k; }
				int total = 0;
				for (int e = 0; e < 2; ++e) {
					try {
						Held outer = Held("o" + to_string(e));
						for (int k = 0; k < 4; ++k) { Held held = Held("h" + to_string(k)); total += boom(k); }
						LOG += "!";
					} catch (e) { LOG += "|" + e; }
					LOG += "/" + to_string(e);
				}
				LOG + " " + to_string(total);
			)", "+o0+h0~h0+h1~h1+h2~h2~o0|boom 2/0+o1+h0~h0+h1~h1+h2~h2~o1|boom 2/1 2");
		});
		test("a_reference_loop_and_a_capture_free_lambda_take_slots", [this]() {
			const std::string program = R"(
				class E { int hp = 0; int x = 0; E(int h) { hp = h; } }
				array<E> es = [E(3), E(1), E(2)];
				int total = 0;
				for (int frame = 0; frame < 3; ++frame) {
					int step = frame + 1;
					for (E& e : es) { e.x += step; e.hp -= 1; total += e.x; }
					int dead = es.remove_if(e => e.hp <= 0);
					total += dead * 100;
				}
				for (const E& e : es) { total = total * 31 + e.x; }
				to_string(total) + "|" + to_string(es.size());
			)";
			same(program, "315|0");
			const std::string l = listing(program);
			check_true(l.find("slot=env 'e'") == std::string::npos && l.find("slot=env 'step'") == std::string::npos &&
			           l.find("slot=env 'frame'") == std::string::npos, "the loop variables and the body's locals are slots: " + l);
			check_true(l.find("SCOPE_PUSH") == std::string::npos, "no block scope is pushed: " + l);
		});
		test("a_reference_loop_writes_and_judges_its_elements", [this]() {
			same(R"(
				array<int> xs = [1, 2, 3];
				for (int k = 0; k < 2; ++k) { for (int& x : xs) { x = x * 10 + k; } }
				string out = to_string(xs);
				array<var> vs = [1, "a", 2.5];
				for (auto& v : vs) { v = v + v; }
				out += to_string(vs);
				map<string, int> m = {"a": 1, "b": 2};
				for (int r = 0; r < 2; ++r) { for (auto& kv : m) { kv.second += r + 1; } }
				out += to_string(m);
				out;
			)", "[101, 201, 301][2, \"aa\", 5.0]{\"a\": 4, \"b\": 5}");
			same(R"(
				array<int> xs = [1, 2, 3];
				string out = "";
				for (int k = 0; k < 1; ++k) { for (int& x : xs) { if (x == 1) { xs.push(9); xs.push(8); } x += 1; } }
				out = to_string(xs);
				array<int> ys = [1, 2, 3];
				for (int k = 0; k < 1; ++k) { for (int& y : ys) { if (y == 2) { ys.pop(); } y += 100; } }
				out + to_string(ys);
			)", "[2, 3, 4, 10, 9][101, 102]");
			same(R"(
				array<int> xs = [1, 2];
				for (int k = 0; k < 1; ++k) { for (int& x : xs) { xs.clear(); x = 5; } }
				to_string(xs);
			)", "threw: Reference to a removed array element");
			same(R"(
				string s = "ab";
				for (int k = 0; k < 1; ++k) { for (char& c : s) { c = 'x'; } }
				s;
			)", "threw: Cannot iterate a string by reference: its chars are not lvalues (use for (auto c : s))");
			same(R"(
				array<var> vs = [1, "a"];
				for (int k = 0; k < 1; ++k) { for (string& x : vs) { LOG += x; } }
				LOG;
			)", "threw: Cannot initialize 'x' (declared string) with int");
		});
		test("block_locals_die_where_the_interpreter_destroys_them", [this]() {
			// a body's locals each iteration, last declared first; the temporary range after the loop; break, continue and a throw
			same(R"(
				for (Token& t : tokens("a", "b")) { Token l = Token("l" + t.name); Token m = Token("m" + t.name); LOG += "|"; }
				LOG += "#";
				array<Token> keep = tokens("c", "d");
				for (int k = 0; k < 3; ++k) {
					Token outer = Token("o" + to_string(k));
					for (const Token& t : keep) {
						Token inner = Token("i" + t.name + to_string(k));
						if (k == 0) { continue; }
						if (k == 1 && t.name == "d") { break; }
						LOG += "+";
					}
					LOG += "/";
				}
				LOG += "#";
				LOG;
			)", "~a~b|~ma~la|~mb~lb~b~a#~c~d~ic0~id0/~o0+~ic1~id1/~o1+~ic2+~id2/~o2#");
			same(R"(
				function boom(string n) -> int { if (n == "d") { throw "boom " + n; } return 1; }
				array<Token> keep = tokens("c", "d");
				int n = 0;
				for (Token& t : keep) { Token held = Token("h" + t.name); n += boom(t.name); }
				LOG;
			)", "threw: boom d");
			same(R"(
				function boom(string n) -> int { if (n == "d") { throw "boom " + n; } return 1; }
				function run() -> string {
					try { array<Token> keep = tokens("c", "d"); int n = 0; for (Token& t : keep) { Token held = Token("h" + t.name); n += boom(t.name); } }
					catch (e) { LOG += "|" + e; }
					return LOG;
				}
				run();
			)", "~c~d~hc~hd~d~c|boom d");
		});
		test("captures_of_block_names_read_their_slots", [this]() {
			// a lambda that names a block local or the loop variable: by value, by reference, by default
			const std::string program = R"(
				array<function<int()>> fs;
				array<int> xs = [1, 2, 3];
				for (int k = 0; k < 2; ++k) {
					for (auto& x : xs) { fs.push([x]() { return x; }); fs.push([&x]() { return x * 10; }); }
					int bump = k + 1;
					for (auto& x : xs) { x += bump; }
					fs.push(() => bump * 100);
				}
				string out = "";
				for (auto& f : fs) { out += to_string(f()) + " "; }
				int seen = 0;
				for (int r = 0; r < 2; ++r) { array<int> ys = array::map(xs, v => v + 1); seen += ys[0]; }
				out + to_string(seen);
			)";
			same(program, "1 40 2 50 3 60 100 2 40 3 50 4 60 200 10");
			const std::string l = listing(program);
			for (const char* name : {"k", "x", "bump", "ys", "r"}) { check_true(l.find("slot=env '" + std::string(name) + "'") == std::string::npos, std::string(name) + " has a slot: " + l); }
			same(R"(
				int G = 5;
				string out = "";
				for (int k = 0; k < 2; ++k) { auto f = [g = k * 2](int a = 3) { return a + g + G; }; out += to_string(f()) + to_string(f(1)) + " "; }
				out;
			)", "86 108 ");
			same(R"(
				string out = "";
				int J = 5;
				for (int j = 0; j < 2; ++j) { auto h = [&](int q = J) { return q + j; }; out += to_string(h()) + " "; J = 6; }
				out;
			)", "5 7 ");
		});
		test("debug_locals_and_instances_list_the_slotted_names", [this]() {
			same(R"(
				class T { int v = 0; T(int a) { v = a; } }
				T g = T(1);
				array<T> ts = [T(2), T(3)];
				string out = "";
				for (int i = 0; i < 1; ++i) {
					T local = T(4);
					for (T& t : ts) {
						int doubled = t.v * 2;
						out += to_string(debug::locals()) + ";";
						string seen = "";
						for (auto inst : reflect::instances("T")) { seen += to_string(inst.v); }
						out += seen + ";";
					}
					ts.remove_if(t => t.v == 2);
				}
				out + to_string(debug::stack());
			)", "{\"doubled\": 4, \"i\": 0, \"local\": T{v: 4}, \"t\": T{v: 2}};1423;{\"doubled\": 6, \"i\": 0, \"local\": T{v: 4}, \"t\": T{v: 3}};1423;[\"<script> (<script>:21)\"]");
		});
		test("a_rerun_and_coroutines_drive_the_slotted_loop", [this]() {
			for (const auto backend : {jai::backend_type::interpreter, jai::backend_type::vm}) {
				for (const bool reference : {false, true}) {
					if (reference && backend != jai::backend_type::vm) continue;
					auto eng = jai::engine::make();
					eng->set_backend(backend);
					eng->vm_reference_mode(reference);
					jai::stdlib::register_all(eng);
					const std::string hook = R"(
						RUNS += 1;
						for (int k = 0; k < 2; ++k) { for (auto& v : DATA) { v += RUNS * (k + 1); } }
						int s = 0; for (const int& v : DATA) { s += v; } s;
					)";
					eng->execute("array<int> DATA = [1, 2]; int RUNS = 0;");
					std::string got;
					for (int r = 0; r < 3; ++r) { got += std::to_string(eng->execute(hook).as_int()) + " "; }
					check_eq(std::string("9 21 39 "), got, "a hook string run three times");
				}
			}
			same(R"(
				coroutine int count(int from, int n) { for (int i = 0; i < n; ++i) { yield from + i; } }
				array<coroutine<int>> cs = [count(10, 3), count(20, 3)];
				string out = "";
				for (int round = 0; round < 3; ++round) {
					for (auto& c : cs) { if (!c.done()) { int v = c.next(); out += to_string(v) + " "; } }
					for (int v : count(round, 2)) { out += to_string(v) + ","; }
				}
				out;
			)", "10 20 0,1,11 21 1,2,12 22 2,3,");
		});
		test("a_reference_over_an_element_or_a_member_takes_slots", [this]() {
			// a top-level loop whose body declares references over elements and members (`auto& e = es[i];`, `int& hp = e.hp;`,
			// `const Token& t = keep[i];`) keeps its names in the program frame's window, as a function body does; the element rules (growth,
			// a remove below the index, a throw caught in the loop) hold as they do there
			const std::string program = R"(
				class E { int hp = 0; int x = 0; E(int h) { hp = h; } }
				array<E> es = [E(3), E(1), E(2)];
				int total = 0;
				for (int frame = 0; frame < 3; ++frame) {
					for (int i = 0; i < es.size(); ++i) {
						auto& e = es[i];
						int& hp = e.hp;
						e.x += frame + 1;
						hp -= 1;
						total += e.x;
					}
				}
				array<int> xs = [1, 2, 3];
				string out = "";
				for (int i = 0; i < 3; ++i) {
					int& x = xs[i];
					for (int k = 0; k < 20; ++k) { xs.push(k); }
					x += 100;
					if (i == 1) { xs.remove(0); try { x = 7; } catch (err) { out += err + ";"; } }
				}
				array<Token> keep = tokens("a", "b");
				for (int i = 0; i < 2; ++i) { const Token& t = keep[i]; LOG += "|" + t.name; }
				to_string(total) + ":" + to_string(es[0].hp) + "," + to_string(es[2].x) + ":" + out + to_string(xs[0]) + "," + to_string(xs[1]) + ":" + LOG;
			)";
			same(program, "30:0,6:7,3:~a~b|a|b");
			const std::string l = listing(program);
			check_true(l.find("slot=env 'e'") == std::string::npos && l.find("slot=env 'hp'") == std::string::npos && l.find("slot=env 't'") == std::string::npos &&
			           l.find("slot=env 'frame'") == std::string::npos, "the references and the loop variables are slots: " + l);
		});
		test("a_reference_to_a_name_names_its_slot", [this]() {
			const std::string program = R"(
				int out = 0;
				for (int i = 0; i < 3; ++i) { int total = i; int& r = total; r += 10; out += total; }
				to_string(out);
			)";
			same(program, "33");
			const std::string l = listing(program);
			check_true(l.find("slot=env 'i'") == std::string::npos && l.find("slot=env 'r'") == std::string::npos, "the statement's names have slots: " + l);
		});
		test("a_block_s_closures_that_reach_themselves_end_with_it", [this]() {
			for (const auto& [names, ended] : std::vector<std::pair<std::string, std::string>>{
				{ "Token a(\"a\"); function<string()> self; self = [&self, &a]() { return a.name; }; Token b(\"b\");", "~b~a" },
				{ "Token a(\"a\"); function<string()> self; self = [&self, a]() { return a.name; }; Token b(\"b\");", "~b~a~a" },
				{ "function<string()> f; function<string()> g; Token a(\"a\"); f = [&g, &a]() { return a.name; }; g = [&f, &a]() { return a.name; };", "~a" },
				{ "Token a(\"a\"); array<function<string()>> fs; fs.push([&fs, &a]() { return a.name; }); Token& r = a; Token b(\"b\");", "~b~a" } }) {
				same("{ " + names + " LOG += \".\"; } LOG;", "." + ended);
				same("for (int i = 0; i < 2; ++i) { " + names + " LOG += \".\"; } LOG;", "." + ended + "." + ended);
				same("void f() { " + names + " LOG += \".\"; } f(); LOG;", "." + ended);
			}
		});

		test("each_statement_judges_its_own_reference_declarations", [this]() {
			// statements in a row, each declaring a reference of another type in the same place: every store is judged by its own
			// declaration (a converting store, a refused store's text), as a function body's blocks are
			same(R"(
				array<int> xs = [1, 2, 3];
				for (int i = 0; i < 3; ++i) { int& x = xs[i]; x += 100; }
				array<string> keep = ["a", "b"];
				string out = "";
				for (int j = 0; j < 2; ++j) { const string& t = keep[j]; out += t; }
				out + to_string(xs[0]);
			)", "ab101");
			const std::string three = R"(
				array<int> xs = [1, 2, 3];
				array<float> fs = [0.5, 1.5];
				array<string> ss = ["a", "b"];
				var bad = "zz";
				string out = "";
				for (int i = 0; i < 2; ++i) { float& f = fs[i]; f = 3; try { f = bad; } catch (e) { out += e + ";"; } }
				for (int i = 0; i < 2; ++i) { int& x = xs[i]; x += 100; try { x = bad; } catch (e) { out += e + ";"; } }
				for (int i = 0; i < 2; ++i) { string& s = ss[i]; s += "!"; out += s; }
				out + to_string(xs) + to_string(fs);
			)";
			same(three, "Cannot assign 'string' to element of type 'float';Cannot assign 'string' to element of type 'float';"
			            "Cannot assign 'string' to element of type 'int';Cannot assign 'string' to element of type 'int';a!b![101, 102, 3][3.0, 3.0]");
			const std::string l = listing(three);
			check_true(l.find("slot=env 'f'") == std::string::npos && l.find("slot=env 'x'") == std::string::npos && l.find("slot=env 's'") == std::string::npos,
			           "the references are slots: " + l);
			same(R"(
				class E { int hp = 3; string name = "e"; float w = 0.5; }
				E e = E();
				var bad = "zz";
				string out = "";
				for (int i = 0; i < 2; ++i) { int& hp = e.hp; hp += 10; try { hp = bad; } catch (err) { out += err + ";"; } }
				for (int i = 0; i < 1; ++i) { float& w = e.w; w = 2; }
				for (int i = 0; i < 2; ++i) { string& n = e.name; n += "!"; }
				out + to_string(e.hp) + "," + to_string(e.w) + "," + e.name;
			)", "Cannot assign string to field 'hp' of E (declared int);Cannot assign string to field 'hp' of E (declared int);23,2.0,e!!");
			// a math component names no storage that stamps the declared type: the declaration's own type judges the store
			same(R"(
				math::vec3 v = math::vec3(1, 2, 3);
				array<int> xs = [1];
				var bad = "zz";
				string out = "";
				for (int i = 0; i < 1; ++i) { float& r = v.x; r = 5; try { r = bad; } catch (e) { out += e + ";"; } r += 1; }
				for (int i = 0; i < 1; ++i) { int& n = xs[i]; n = 4; }
				out + to_string(v) + to_string(xs);
			)", "Cannot assign string to 'r' (declared float&);(6.0, 2.0, 3.0)[4]");
		});
		test("reference_loops_map_bindings_and_try_locals_beside_reference_declarations", [this]() {
			same(R"(
				array<int> xs = [1, 2];
				array<float> fs = [0.5];
				map<string, int> m = {"a": 1, "b": 2};
				var bad = "zz";
				string out = "";
				for (int i = 0; i < 1; ++i) { float& f = fs[i]; f = 3; }
				for (int& x : xs) { x += 1; try { x = bad; } catch (e) { out += e + ";"; } }
				for (auto& [k, v] : m) { int& c = xs[0]; c += v; v = 5; }
				for (float& f : fs) { f = 4; out += to_string(f) + ";"; }
				for (auto& [k, v] : m) { float& g = fs[0]; g = v; out += k; }
				out + to_string(xs) + to_string(fs) + to_string(m);
			)", "Cannot assign 'string' to element of type 'int';Cannot assign 'string' to element of type 'int';4.0;ab[5, 3][5.0]{\"a\": 5, \"b\": 5}");
			same(R"(
				array<int> xs = [1, 2];
				array<string> ss = ["a", "b"];
				var bad = "zz";
				string out = "";
				try { for (int i = 0; i < 2; ++i) { int& x = xs[i]; x += 100; } int a = 1; a += 1; out += to_string(a); } catch (e) { out += "no"; }
				try { for (int j = 0; j < 2; ++j) { const string& t = ss[j]; out += t; } string a = "s"; a += "t"; out += a; } catch (e) { out += "no"; }
				try { float w = 1; w += 0.5; out += to_string(w); int& y = xs[0]; y = 7; y = bad; } catch (e) { out += "|" + e; }
				out + to_string(xs);
			)", "2abst1.5|Cannot assign 'string' to element of type 'int'[7, 102]");
		});
		test("a_unit_run_again_judges_its_reference_declarations_anew", [this]() {
			// the same unit run twice, then again with its statements' types swapped: each run's stores are judged by that run's declarations
			auto unit = [](bool a_swapped) {
				const std::string ints = "for (int i = 0; i < 2; ++i) { int& x = XS[i]; x += 1; } ";
				const std::string floats = "for (int i = 0; i < 2; ++i) { float& f = FS[i]; f = 2; } ";
				return std::string("array<int> XS = [1, 2]; array<float> FS = [0.5, 1.5]; ") + (a_swapped ? floats + ints : ints + floats) +
				       "to_string(XS) + to_string(FS);";
			};
			const std::string path = "D:/virtual/program_slots/swap.jai";
			for_each_engine([&](jai::engine& eng, const std::string& label) {
				std::string got;
				for (const bool swapped : {false, false, true}) {
					try { got += eng.execute_file_source(path, unit(swapped)).as_string() + " "; }
					catch (const std::exception& e) { got += std::string("threw: ") + e.what() + " "; }
				}
				check_eq(std::string("[2, 3][2.0, 2.0] [2, 3][2.0, 2.0] [2, 3][2.0, 2.0] "), got, "each run's declarations judge its stores" + label);
			});
		});
		test("a_unit_run_again_with_more_or_fewer_statements_beside_a_sleeping_run", [this]() {
			// the unit's first run sleeps inside a slotted statement while the unit runs again with more statements, then with fewer: each run
			// keeps its own chunk's slots, and the first run's coroutine and callback keep working in the later runs
			const std::string path = "D:/virtual/program_slots/renumber.jai";
			const std::string first = R"(
				string LOG = "";
				array<int> XS = [1, 2, 3];
				coroutine int counter(int from) { for (int i = from; i < from + 100; ++i) { yield i; } }
				var KEPT = counter(10);
				var CB = [](int n) { return n * 3; };
				for (int i = 0; i < 3; ++i) { int& x = XS[i]; x += 1; if (i == 1) { sleep(1.0); } LOG += to_string(x) + " "; }
				LOG += "first ";
			)";
			const std::string more = R"(
				array<float> FS = [0.5];
				for (int k = 0; k < 1; ++k) { float& f = FS[k]; f = 2; }
				for (int k = 0; k < 1; ++k) { string s = "q"; s += "r"; LOG += s + " "; }
				for (int k = 0; k < 2; ++k) { const int& y = XS[k]; LOG += to_string(y + KEPT.next() + CB(k)) + " "; }
			)";
			const std::string fewer = "for (int k = 0; k < 1; ++k) { int& z = XS[2]; z += 100; } LOG += to_string(KEPT.next()) + \" \" + to_string(FS[0]);";
			for_each_engine([&](jai::engine& eng, const std::string& label) {
				std::chrono::nanoseconds now = std::chrono::seconds(10);
				eng.execution_budget(0);
				eng.time().source([&now] { return now; }, [&now] { return std::chrono::nanoseconds(1700000000000000000LL) + now; },
				                  [&now](std::chrono::nanoseconds a_by) { now += a_by; });
				try {
					jai::script_run run = eng.start_file_source(path, first);
					check_true(run.state() == jai::script_run::status::suspended, "the first run sleeps" + label);
					eng.execute_file_source(path, more);
					now = run.wake_at();
					run.resume();
					check_true(run.done(), "the first run finishes its own statements" + label);
					eng.execute_file_source(path, fewer);
					check_eq(std::string("2 qr 12 17 3 4 first 12 2.0|[2, 3, 104]"), eng.execute("LOG + \"|\" + to_string(XS)").to_string(), "the runs' text" + label);
				} catch (const std::exception& e) {
					check_eq(std::string(), std::string(e.what()), "no run throws" + label);
				}
			});
		});
		test("a_unit_of_three_hundred_statements_takes_a_slot_per_declaration", [this]() {
			// every statement's names keep slots of their own: the window is the sum of the statements' names, and each reference's
			// declaration judges its stores
			std::string program = "array<int> XS = [0, 0]; array<float> FS = [0.5, 0.5]; array<string> SS = [\"\", \"\"]; var BAD = \"zz\"; string OUT = \"\";\n";
			for (int k = 0; k < 300; ++k) {
				switch (k % 3) {
				case 0: program += "for (int i = 0; i < 2; ++i) { int& x = XS[i]; x += 1; }\n"; break;
				case 1: program += "for (int i = 0; i < 2; ++i) { float& f = FS[i]; f = 2; f += 1; }\n"; break;
				default: program += "for (int i = 0; i < 2; ++i) { string& s = SS[i]; if (s.size() < 3) { s += \"a\"; } }\n"; break;
				}
			}
			program += "for (int i = 0; i < 1; ++i) { int& x = XS[i]; try { x = BAD; } catch (e) { OUT += e; } }\n";
			program += "OUT + to_string(XS) + to_string(FS) + to_string(SS);";
			same(program, "Cannot assign 'string' to element of type 'int'[100, 100][3.0, 3.0][\"aaa\", \"aaa\"]");
		});
		test("a_unit_of_three_thousand_top_level_loops_loads_and_runs", [this]() {
			// a guard on the window's growth, not a timing: each of these loops' cell tables spans every slot of the program
			std::string program = "array<int> XS = [0, 0]; array<float> FS = [0.5, 0.5]; int T = 0;\n";
			for (int k = 0; k < 3000; ++k) {
				switch (k % 3) {
				case 0: program += "for (int i = 0; i < 2; ++i) { int& x = XS[i]; x += 1; }\n"; break;
				case 1: program += "for (int i = 0; i < 2; ++i) { float& f = FS[i]; f += 1; }\n"; break;
				default: program += "for (int i = 0; i < 3; ++i) { int a = i * 2; T += a + 1; }\n"; break;
				}
			}
			program += "to_string(XS) + to_string(FS) + \" \" + to_string(T);";
			auto eng = jai::foundry::make_engine();
			jai::stdlib::register_all(eng);
			std::string got;
			try { got = eng->execute(program).as_string(); } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
			check_eq(std::string("[1000, 1000][1000.5, 1000.5] 9000"), got, "the unit runs to its result");
		});
	}

	// an engine per backend (interpreter, vm, vm-reference), proofs on and off
	template <class Use>
	static void for_each_engine(Use&& a_use) {
		for (const auto backend : {jai::backend_type::interpreter, jai::backend_type::vm}) {
			for (const bool reference : {false, true}) {
				if (reference && backend != jai::backend_type::vm) continue;
				for (const bool proofs : {true, false}) {
					auto eng = jai::engine::make();
					eng->set_backend(backend);
					eng->vm_reference_mode(reference);
					eng->import_recheck_interval(0);
					jai::stdlib::register_all(eng);
					if (!proofs) { eng->type_proofs(false); }
					a_use(*eng, std::string(backend == jai::backend_type::interpreter ? " (interpreter" : reference ? " (vm-reference" : " (vm") + (proofs ? ")" : ", proofs off)"));
				}
			}
		}
	}
};

}   // namespace jai::foundry::tests

using program_slot_tests = jai::foundry::tests::program_slot_tests;
FOUNDRY_REGISTER(program_slot_tests)
