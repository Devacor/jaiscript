#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/reg_opcode.hpp>

#include <memory>
#include <sstream>
#include <string>
#include <vector>

// A small function's words copied in place of its call: the ones that go on where they run, and the ones left to the function's own code
namespace jai::foundry::tests {
class register_leaf_tests : public suite {
	using access = jai::detail::engine_access;

public:
	register_leaf_tests() : suite("Register Leaves") {}

	void forge_tests() override {
		test("a_function_is_taken_in_whatever_its_words", [this]() {
			for (const char* const turn : {
				"int s = 0; for (int i = 0; i < n; ++i) { s = (s + tile_now(i & 1, i & 63, 3)) & 65535; } return s;",
				"int s = 0; for (int i = 0; i < n; ++i) { s = (s + station(i % 3)) & 65535; } return s;",
				"int s = 0; for (int i = 0; i < n; ++i) { if (solid_at(i & 63, i & 31)) { s += i & 7; } } return s;",
				"auto& pix = PIX; int s = 0; for (int i = 0; i < n; ++i) { int k = i & 4095; s += remapped(1, level[k], pix[k]) & 1; } return s;"}) {
				const outcome ran = agree({k_game + "int run(int n) { " + turn + " }\n}\nField f = Field(); f.run(3000);", "f.run(9000);"});
				check_true(ran.copied > 0, std::string(turn) + ": its words stand in the call's place");
				check_true(ran.exits < 40, std::string(turn) + ": " + std::to_string(ran.exits) + " exits");
			}
		});

		// a namespace's function in the program's code, the program's in a namespace's: a later unit, a reload, a static of the function's own and a const
		test("a_leaf_reads_the_names_of_the_scope_it_was_written_in", [this]() {
			for (const char* const callee : { "geo::fu(1.0)", "g.m(1.0)", "geo::fa(i % 3)", "geo::fp(1.0)" }) {
				const outcome ran = agree({k_spaces, std::string("float turn(int n) { geo::G g = geo::G(); float s = 0.0; for (int i = 0; i < n; ++i) { s += ") + callee + "; } return s; } turn(3000);", "turn(9000);"});
				check_true(ran.copied > 0, std::string(callee) + ": its words stand in the call's place");
				check_true(ran.exits < 40, std::string(callee) + ": " + std::to_string(ran.exits) + " exits");
			}
			const std::string drives = R"(
				float drive(int n) {
					float t = 0.0;
					for (int i = 0; i < n; ++i) {
						t += geo::fu(1.0) + geo::ft(1.0) + geo::fa(i % 3) + geo::fh(1.0) + geo::fp(2.0) + geo::fw(1) + geo::own(1.0) + gg.m(1.0) + geo::G::s(1.0);
						if (i % 50 == 0) { geo::bump(0.25); geo::put(i % 3, t / 1000.0); }
					}
					return t;
				}
				drive(200);
			)";
			all_run({k_spaces, drives, "drive(200);", "float unit = 1000.0; float hp = 500.0; drive(200);", "namespace geo { float unit = 9.0; } drive(200);", "drive(200);", "geo::unit = 4.0; drive(200);",
			       "namespace geo { float tap = 70.0; } drive(200);", "tap = 8.0; drive(200);", "namespace geo { float fu(float x) override { return x * 3.0 + unit; } } drive(200);", "drive(200);",
			       "namespace geo { array<float> cells = [5.0, 6.0, 7.0]; P spot = P(); } geo::spot.hp = 11.0; drive(200);",
			       "namespace geo { class G { static float k = 1.5; float hp = 2.0; float m(float x) { return x * unit * 2.0 + hp; } static float s(float x) { return x + unit + k; } } } gg = geo::G(); drive(200);",
			       "drive(200);", "drive(200);"});
			all_run({k_unit_file + k_spaces, drives, "drive(200);", "float unit = 1000.0; drive(200);", k_unit_file + with(k_spaces, "float unit = 2.0;", ""), "drive(200);", "drive(200);", k_unit_file + k_spaces, "drive(200);", "drive(200);"});
		});

		// a bare call in a namespace's code is of the function the namespace holds ahead of the program's, whoever declares the name later
		test("a_call_finds_its_leaf_in_the_scope_it_is_written_in", [this]() {
			for (const char* const callee : { "geo::two", "geo::deep::two", "geo::own", "gg.two", "geo::G::three" }) {
				const outcome ran = agree({k_callers, "geo::G gg = geo::G();", std::string("float turn(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += ") + callee + "(1.0); } return s; } turn(3000);", "turn(9000);"});
				check_true(ran.copied > 0, std::string(callee) + ": its words stand in the call's place");
				check_true(ran.exits < 40, std::string(callee) + ": " + std::to_string(ran.exits) + " exits");
			}
			const std::string drives = R"(
				float drive(int n) {
					float t = 0.0;
					for (int i = 0; i < n; ++i) { t += geo::two(1.0) + geo::deep::two(2.0) + geo::own(1.0) + geo::held(1.0) + geo::through(1.0) + geo::later(1.0) + gg.two(1.0) + gg.mine(1.0) + geo::G::three(1.0) + sub.two(1.0) + geo::sum(5); }
					return t;
				}
				drive(200);
			)";
			all_run({k_callers, "geo::G gg = geo::G(); geo::G sub = geo::S();", drives, "drive(200);", "float fu(float x) { return x + 4000.0; } drive(200);", "drive(200);",
			       "namespace geo { float fu(float x) override { return x * 11.0; } } drive(200);", "drive(200);", "geo::kept = geo::ft; drive(200);", "geo::kept = [](float x) { return x + 0.5; }; drive(200);",
			       "namespace geo { namespace deep { float fu(float x) { return x - 9.0; } } } drive(200);", "drive(200);", "namespace geo { float only(float x) { return x + 77.0; } } drive(200);",
			       "float only(float x) { return x - 5.0; } drive(200);", "namespace geo { class S : G { float fu(float x) { return x + 31.0; } float two(float x) override { return fu(x) + 1.0; } } } sub = geo::S(); drive(200);",
			       "drive(200);"});
			all_run({k_unit_file + k_callers, "geo::G gg = geo::G(); geo::G sub = geo::S();", drives, "drive(200);", k_unit_file + with(k_callers, "x * unit; }", "x * unit + 1.0; }"), "drive(200);", "drive(200);",
			         k_unit_file + with(k_callers, "float only(float x) { return x + 7.0; }", ""), "drive(200);", k_unit_file + k_callers, "drive(200);", "drive(200);"});
		});

		test("a_word_that_is_left_goes_on_in_the_function", [this]() {
			const outcome ran = agree({R"(
				array<string> names = ["a", "bc", "def"];
				string named(int i) { return names[i]; }
				int longer(int i, int by) { if (by < 0) { return i; } string s = names[i] + "x"; return s.size() + by; }
				int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += longer(i % 3, i & 3); } return s; }
				run(500);
			)"});
			check_true(ran.exits >= 128, "its path ends in the function until it is a call again: " + std::to_string(ran.exits));
		});

		test("what_raises_in_a_leaf_raises_as_its_call_does", [this]() {
			agree({R"(
				array<int> cells = [1, 2, 3];
				map<string, int> keys;
				int cell(int i) { return cells[i]; }
				int over(int a, int b) { return a * b + 1; }
				int part(int a, int b) { return a / b; }
				int key(int i) { return cells[i % 3] + cells[i]; }
				string out = "";
				int each(int way, int i) {
					if (way == 0) { return cell(i); }
					if (way == 1) { return over(i, 9223372036854775807); }
					if (way == 2) { return part(7, i - 3); }
					return 5 + key(i) * 2;
				}
				for (int way = 0; way < 4; ++way) {
					for (int i = 0; i < 6; ++i) {
						try { out += `${each(way, i)} `; } catch (e) { out += `[${e}] `; }
					}
				}
				out;
			)", "cell(7);", "over(4, 9223372036854775807);", "part(1, 0);"});
		});

		// what a leaf's locals hold goes at its return, last one first, before its caller goes on
		test("a_leafs_objects_go_as_its_frame_would_let_them_go", [this]() {
			agree({k_loud + R"(
				array<Loud> kept = [Loud(1), Loud(2), Loud(3)];
				int looks(int i) { auto a = kept[i]; auto& b = kept[(i + 1) % 3]; return a.id * 10 + b.id; }
				int makes(int i) { Loud own = Loud(i + 10); auto same = kept[i]; if (i == 1) { return same.id; } return own.id; }
				int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += looks(i % 3); log += `|`; s += makes(i % 3); log += `/`; } return s; }
				`${run(5)} ${log}`;
			)"});
		});

		test("a_destructor_that_raises_at_a_leafs_end_is_caught_by_its_caller", [this]() {
			agree({R"(
				string log = "";
				class Bad { int id = 0; bool armed = false; Bad(int i) { id = i; } ~Bad() { log += `~${id} `; if (armed) { throw `gone ${id}`; } } }
				var spot = 0;
				int last(int i, bool arm) { var own = spot; spot = 0; if (arm) { own.armed = true; } return i * 2; }
				int with(int i) { spot = Bad(i); int r = 0; try { r = 1 + last(i, i % 2 == 1); log += "on "; } catch (e) { log += `[${e}] `; r = -1; } return r; }
				int s = 0;
				for (int i = 0; i < 6; ++i) { s = s * 3 + with(i); }
				`${s} ${log}`;
			)"});
		});

		// the operands under a call stand where the general form reads them when its result is of another kind than the words behind it take
		test("a_result_of_another_kind_finds_the_operands_under_its_call", [this]() {
			agree({R"(
				array<int> cells = [4, 5, 6, 7];
				var mixed(int i) { if (i == 5) { return "five"; } if (i > 6) { return 0.5; } return cells[i & 3]; }
				string out = "";
				var run(int n, int base) { var s = 0; for (int i = 0; i < n; ++i) { s = base * 3 + (7 + mixed(i)); out += `${s} `; } return s; }
				string caught = "";
				try { run(9, 2); } catch (e) { caught = `${e}`; }
				var add(int a, int i) { return a + mixed(i); }
				for (int i = 0; i < 9; ++i) { try { out += `${add(i, i)},`; } catch (e) { out += `(${e}),`; } }
				`${out} ${caught}`;
			)"});
		});

		test("a_var_parameter_keeps_its_stamp", [this]() {
			agree({R"(
				array<var> all = [0, 0, 0, 0];
				var same(var a) { return a; }
				int puts(var a, int i) { all[i & 3] = a; return i; }
				string kind(var a, int i) { var b = a; if (i > 2) { b = "text"; } all[i & 3] = b; return `${b}`; }
				string out = "";
				int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += puts(i * 2, i); out += kind(i, i) + " "; var c = same(i); c = "now"; out += `${c} ${all[i & 3]} `; all[i & 3] = "free"; } return s; }
				`${run(9)} ${out} ${all[0]} ${all[1]}`;
			)"});
		});

		test("a_leafs_var_takes_whatever_its_call_would", [this]() {
			const outcome plain = agree({ R"(
				float ratio(var i, var j) { var ij = i + j - 1; return 1.0 / (ij * (ij - 1) * 0.5 + i); } var sum(var i, var j) { return i + j; } int whole(var x) { return x; }
				var clamped(var v, var lo, var hi) { var r = v; if (r < lo) { r = lo; } if (r > hi) { r = hi; } return r; } var same(var x) { return x; }
				void copies(array<int>& xs, int i, int j) { xs[i] = xs[j]; } void swaps(array<var>& xs, int i, int j) { var t = xs[i]; xs[i] = xs[j]; xs[j] = t; }
				string run(int m) {
					var a = 0.0; var n = 0; array<int> xs = [1, 2, 3, 4]; array<var> ys = [1, 2.5, 3, 4];
					for (var i = 1; i <= m; ++i) { for (var j = 1; j <= 5; ++j) { a = a + ratio(i, j); n = sum(n, j) + clamped(i, 3, 40) + whole(same(j)); } int k = int(i) & 3; copies(xs, k, 0); swaps(ys, k, 1); }
					return `${a} ${n} ${xs[1]} ${ys[0]} ${ys[1]} ${ys[2]} ${ys[3]}`;
				} run(60);)" });
			check_true(plain.copied > 50, "words copied: " + std::to_string(plain.copied));
			check_eq(0ull, plain.exits, "a number is no reason to leave");
			agree({ k_loud + R"(
				enum Color { Red, Green } var same(var x) { return x; } var held(var x) { var y = x; return y; } var next(var x) { var y = x; y = y + 1; return y; } int whole(var x) { return x; }
				var locked(var x) { auto y = x; return y; } var pick(var a, int i) { if (i % 3 == 0) { return a; } if (i % 3 == 1) { return null; } return i; }
				var over(var x) { x = x + x; return x; } var raises(var x) { var y = x; if (y == 5) { throw "five"; } return y; } void puts(array<var>& xs, int i, var v) { xs[i] = v; }
				string show(var v) { return v == null ? "null" : `${v}`; }
				[[warn_mode]] string values(int rounds) {
					string out = ""; array<var> given = [1, 2.5, true, null, 'c', "text", 7]; array<var> mix = [1, "b", null, 2.5];
					for (int r = 0; r < rounds; ++r) {
						var v = given[r % 7]; string line = `${show(same(v))},${show(held(v))},${show(locked(v))},${show(pick(v, r))},${show(over(r))},${show(over("ab"))},${show(next(r))}`;
						var a = same(r); a = "changed"; var c = held(2.5); c = 7; line += show(a) + show(c / 2); auto b = same(r); try { b = "taken"; } catch (var e) { line += "kept"; } line += show(b);
						puts(mix, r % 4, v); puts(mix, (r + 2) % 4, r); line += show(mix[0]) + show(mix[1]) + show(mix[2]) + show(mix[3]); mix[r % 4] = "again"; line += show(mix[r % 4]);
						try { raises(r % 7); } catch (string e) { line += e; } try { whole("x"); } catch (var e) { line += "refused"; }
						Color g = Color::Green; var h = same(g); var k = held(g); line += h == Color::Green && k == Color::Green ? "green" : "lost"; if (r < 8 || r > rounds - 8) { out += line + ";"; }
					} return out;
				} values(60);)", R"(
				[[warn_mode]] string objects(int rounds) {
					for (int r = 0; r < rounds; ++r) {
						{ Loud k = Loud(r); var x = same(k); x.id = 90; var y = held(k); log += `|${k.id} ${y.id}`; } shared_ptr<Loud> h = make_shared<Loud>(r % 3); var s = same(h); var t = held(h);
						log += `#${h.use_count()}`; s = 1; t = null; log += `${h.use_count()}`; same(Loud(50)); held(Loud(60)); try { raises(5); } catch (string e) { log += e; }
					} return log;
				} objects(12);)" });
		});

		// what a leaf's local names is let go at the leaf's end: an array it kept alive ends with its last name
		test("a_leafs_reference_ends_with_it", [this]() {
			const outcome ran = agree({k_loud + R"(
				array<array<Loud>> boxes = [[Loud(1), Loud(2)], [Loud(3), Loud(4)]];
				int named(int b, int i) { auto& row = boxes[b]; auto& one = row[i]; return one.id; }
				int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s * 2 + named(i & 1, i >> 1 & 1); } boxes = []; log += "| "; return s; }
				`${run(10)} ${log}`;
			)"});
			check_true(ran.copied > 0);
		});

		// a class defined later clears what the function's own call sites found, and the first to ask again runs behind an exit
		test("a_sibling_looked_up_again_behind_an_exit", [this]() {
			agree({R"(
				class Dice {
					int s = 0;
					Dice(int seed) { s = seed; for (int i = 0; i < 4; ++i) { raw(); } }
					int raw() { string t = `${s}`; int v = s + t.size(); v = v ^ (v >> 3); v = v ^ ((v & 65535) << 5); s = v & 1048575; return s; }
					int next(int n) { if (n <= 0) { return 0; } int x = raw(); if (x >= 0) { return x % n; } int m = n * 2; int r = (x % n + m) % n; return r < 0 ? r + n : r; }
					bool chance(int percent) { return next(100) < percent; }
				}
				Dice d = Dice(77);
				int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += d.next(5); if (d.chance(40)) { s = (s * 3 + i) & 65535; } } return s; }
				run(20);
			)", "class Third { int q = 1; int get() { return q; } } `${Third().get()} ${d.chance(40)} ${run(20)}`;", "class Fourth : Third { int r = 1; } `${d.chance(40)} ${run(20)}`;"});
		});

		test("a_leaf_in_a_leaf", [this]() {
			const outcome ran = agree({R"(
				array<int> cells = []; for (int i = 0; i < 64; ++i) { cells.push(i * 7 % 13); }
				int clamped(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
				int at(int i) { return cells[clamped(i, 0, 63)]; }
				class Grid {
					array<int> own = []; int wide = 8;
					Grid() { for (int i = 0; i < 64; ++i) { own.push(i % 5); } }
					int index(int x, int y) { return y * wide + x; }
					int look(int x, int y) { int i = index(x, y); return own[i]; }
					int edge(int x, int y) { if (x < 0) { return look(0, y); } return look(x, y) + at(x); }
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + edge((i & 7) - 1, i & 7)) & 65535; } return s; }
				}
				Grid g = Grid(); `${g.run(700)} ${at(-4)} ${at(400)}`;
			)"});
			check_true(ran.copied > 0);
		});

		// the outer callee is settled ahead of its arguments: a leaf left among them still has that call to make
		test("a_leaf_whose_arguments_are_leaves", [this]() {
			const std::string functions = R"(
				array<int> cells = [3, -4, 5]; string tag = "t";
				int iabs(int a) { return a < 0 ? -a : a; }
				int imax(int a, int b) { return a > b ? a : b; }
				int cheb(int x, int y, int u, int v) { return imax(iabs(x - u), iabs(y - v)); }
				int worded(int i) { string s = tag + `${i}`; return s.size(); }
				int mixed(int x, int i) { return imax(iabs(x - cells[i]), i == 2 ? worded(i * 100) : iabs(cells[i])); }
				class Eye {
					int x = 3;
					int off(int k) { return k < 0 ? -k : k; }
					int far(int k) { return imax(off(k - x), off(x * 2 - (k & 7))); }
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + far(i & 15)) & 65535; } return s; }
				}
			)";
			const outcome ran = agree({functions + "int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + cheb(i & 15, i & 7, 5, 6)) & 65535; } return s; } run(600);"});
			const outcome own = agree({functions + "cheb(1, 2, 3, 4);"});   // iabs and imax in cheb
			check_true(own.copied > 0 && ran.copied > 2 * own.copied, "taken in whole, its own leaves with it: " + std::to_string(ran.copied) + " over " + std::to_string(own.copied));
			check_eq(0ull, ran.exits);
			agree({functions + "int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + mixed(i & 15, i % 3)) & 65535; } return s; } `${run(600)} ${Eye().run(90)}`;",
			       "int imax(int a, int b) { return a > b ? a * 2 : b; } `${run(60)} ${Eye().run(90)}`;", "run(3); mixed(1, 3);"});
		});

		// a function's probe ahead of arguments that run code keeps its callee in a word of the frame's, which the leaf behind them asks; a method's keeps
		// nothing, and its leaf asks for the class alone
		test("a_leaf_behind_arguments_that_run_code_asks_a_word_its_probe_wrote", [this]() {
			const std::string source = R"(
				class P {
					int v = 3; P(int x) { v = x; }
					int get(int a) { return v + a; }
					static int plus(int a, int b) { return a * 10 + b; }
					int own(array<P>& from) { return get(from.pop().v) + plus(from.pop().v, v); }
				}
				int add(int a, int b) { return a * 3 + b; }
				string log = "";
				int count(int way) {
					log += `${way}`;
					if (way == 1) { throw "no count"; }
					if (way == 2) { rerun("class P { int w = 9; int v = 3; P(int x) { v = x; } int get(int a) { return v * 100 + a + w; } static int plus(int a, int b) { return a; } int own(array<P>& from) { return 7; } }"); }
					return way;
				}
				int counted(P& p, int way) { return p.get(count(way)); }
				string way(int w) {
					array<P> ps = [P(1), P(2)];
					switch (w) {
					case 0: return `${ps[1].get(ps.pop().v)}`;
					case 1: return `${ps[0].get(ps.pop().v)}`;
					case 2: return `${ps[0].own(ps)}`;
					case 3: return `${P::plus(ps.pop().v, ps.pop().v)}`;
					case 4: return `${P(ps.pop().v).get(ps.pop().v)}`;
					case 5: return `${add(ps.pop().v, add(ps.pop().v, add(ps.size(), add(ps.size(), add(ps.size(), add(ps.size(), ps.size()))))))}`;
					case 6: return `${P(P(P(ps.pop().v).get(ps.pop().v)).get(ps.size())).v}`;
					}
					return `${counted(ps[0], w - 7)}`;
				}
				string each(int ways, int n) { string out = ""; for (int t = 0; t < n; ++t) { out = ""; for (int w = 0; w < ways; ++w) { try { out += `${w}: ${way(w)} `; } catch (e) { out += `${w}: [${e}] `; } } } return out; }
				each(9, 20);
			)";
			const outcome ran = agree({source, "`${each(10, 1)} ${each(9, 3)} ${log}`;"});
			check_true(ran.copied > 0);

			auto e = make_default_engine();
			access::register_vm(*e, true);
			access::register_loops(*e, access::loops::never);
			jai::stdlib::register_all(*e);
			e->add_function("rerun", [](const std::string&) {});
			std::string listings;
			e->disassembly_sink([&](const std::string& a_text, const std::string&) { if (a_text.starts_with("== reg ")) { listings += a_text; } });
			e->execute(source);
			const std::string asks = "GUARD_PROBE probe ";
			size_t asked = 0;
			for (size_t at = listings.find(asks); at != std::string::npos; at = listings.find(asks, at + 1)) {
				++asked;
				check_true(std::stoul(listings.substr(at + asks.size(), 3)) < vm::k_reg_probe_words, "a word of the frame's: " + listings.substr(at, 24));
			}
			check_true(asked > 0 && listings.find("GUARD_CLASS t") != std::string::npos, "functions and methods are taken in: " + listings);
		});

		test("a_function_or_a_field_defined_again_is_the_one_that_runs", [this]() {
			agree({
				"array<int> cells = [1, 2, 3]; int cell(int i) { return cells[i]; } class Box { int a = 1; int b = 2; int get(int i) { return i > 0 ? a : b; } int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += get(i & 1) * 10 + cell(i % 3); } return s; } }\n"
				"Box x = Box(); `${x.run(100)}`;",
				"int cell(int i) { return cells[i] * 100; } `${x.run(100)}`;",
				"class Box { int c = 7; int b = 2; int a = 1; int get(int i) { return i > 0 ? c : b; } int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += get(i & 1) * 10 + cell(i % 3); } return s; } }\n`${x.run(100)}`;",
				"cells = [5, 6, 7]; `${x.run(100)} ${Box().run(10)}`;"});
		});

		test("a_class_below_runs_the_leaf_over_its_own_fields", [this]() {
			agree({R"(
				class Base { int a = 3; array<int> row = [1, 2, 3, 4]; int get(int i) { return row[i & 3] + a; } int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 5 + get(i)) & 65535; } return s; } }
				class More : Base { int z = 100; string t = "t"; int more(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + get(i) + z) & 65535; } return s; } }
				class Over : Base { int get(int i) override { return 1000 + i; } }
				Base b = Base(); More m = More(); Over o = Over(); m.a = 9; m.row = [5, 6];
				string out = `${b.run(50)} ${o.run(50)} ${m.more(4 % 3)}`;
				try { m.run(50); } catch (e) { out += ` ${e}`; }
				out;
			)"});
		});

		// o.m(): the leaf's `this` is the receiver, wherever it is read from, and the caller's own fields are its own again behind it
		test("a_method_of_another_object_is_taken_in", [this]() {
			for (const char* const turn : {
				"Eye e = eyes[1]; int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + e.look(i & 15) + e.cell(i)) & 65535; } return s;",
				"int s = 0; for (int i = 0; i < n; ++i) { auto& e = eyes[i % 3]; s = (s * 3 + e.twice(i & 15)) & 65535; } return s;",
				"int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + eyes[i % 3].look(i & 15) + eyes[(i + 1) % 3].cell(i)) & 65535; } return s;",
				"int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + pick(i).look(i & 15)) & 65535; } return s;",
				"Eye e = eyes[2]; int s = 0; for (int i = 0; i < n; ++i) { e.move(i % 3 - 1); s = (s * 3 + e.x) & 65535; } return s;"}) {
				const outcome ran = agree({k_eye + "int run(int n) { " + turn + " } run(300);"});
				check_true(ran.copied > 0, std::string(turn) + ": its words stand in the call's place");
				check_true(ran.exits < 10, std::string(turn) + ": " + std::to_string(ran.exits) + " exits");
			}
			const outcome ran = agree({k_eye + R"(
				class Head {
					int x = 100; int bias = 7; Eye left = Eye(2); Eye right = Eye(8);
					int own(int i) { return x + i; }
					int both(int i) { return left.look(i) * 100 + right.look(i + bias) + own(x); }
					int moved(int i) { left.move(i & 1); right.move(-(i & 1)); return left.x * 1000 + right.x + x; }
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + both(i & 15) + moved(i) + x) & 65535; if (left.sees(i & 7, bias == 0)) { s += bias; } } return s; }
				}
				Head().run(300);
			)", "class Eye { int x = 3; int spare = 9; int bias = 2; array<int> row = [4, 5]; Eye(int at) { x = at; } int look(int k) { return k * bias + x + spare; } int cell(int i) { return row[i & 1]; } void move(int by) { bias += by; } bool sees(int k, bool far) { return far || k == x; } } Head().run(300);"});
			check_true(ran.exits < 40, std::to_string(ran.exits) + " exits");
		});

		// binding a T& parameter lets go of the value its argument held before a later argument replaced it: that object's destructor may raise,
		// and the caller's `this` is its own again where it is caught; the parameters let go in their order
		test("an_argument_replaced_before_its_bind_goes_as_the_call_binds_it", [this]() {
			const std::string node = R"(
				[[warn_mode]]
				bool armed = false; string log = ""; var held = null;
				class Bomb { int tag = 0; Bomb(int t) { tag = t; } ~Bomb() { log += `~${tag} `; if (armed && tag == 1) { throw "BOOM"; } } }
				int clear(var& b) { b = 2; return 5; }
				int clear_both(var& a, var& b) { a = 2; b = 3; return 5; }
				int clear_held() { held = 2; return 5; }
				class Node {
					int id = 0; var kept = null; var num = 1.5; Node(int i) { id = i; }
					int m(var& b, int k) { int r = id + k; if (r > 0) { r += 1; } return r; }
					int fixed(const var& b, int k) { return id + k; }
					int two(var& a, var& b, int k) { return id + k; }
					float mix(var& a, const float& y, int k) { float r = y * 2.0 + k; return r + id; }
					int chain(var& b, int k) { return m(b, k) + 1; }
					int local(Node& o) { var b = Bomb(1); try { return o.m(b, clear(b)); } catch (e) { return id; } }
					int constant(Node& o) { var b = Bomb(1); try { return o.fixed(b, clear(b)); } catch (e) { return id; } }
					int chained(Node& o) { var b = Bomb(1); try { return o.chain(b, clear(b)); } catch (e) { return id; } }
					int own(Node& o) { var b = Bomb(1); try { return m(b, clear(b)); } catch (e) { return id; } }
					int element(array<Node>& os) { var b = Bomb(1); try { return os[1].m(b, clear(b)); } catch (e) { return id; } }
					int nested(Node& o) { try { var b = Bomb(1); try { return o.m(b, clear(b)); } catch (e) { int t = id; throw `${e} ${t}`; } } catch (e) { log += e; return id * 2; } }
					int field(Node& o) { kept = Bomb(1); try { return o.m(kept, clear(kept)); } catch (e) { return id; } }
					int name(Node& o) { held = Bomb(1); try { return o.m(held, clear_held()); } catch (e) { return id; } }
					int both(Node& o, int s, int t) { var b = Bomb(s); kept = Bomb(t); try { return o.two(b, kept, clear_both(b, kept)); } catch (e) { return id; } }
					int turned(Node& o, int s, int t) { var b = Bomb(s); kept = Bomb(t); try { return o.two(kept, b, clear_both(b, kept)); } catch (e) { return id; } }
					float mixed(Node& o, int s) { var b = Bomb(s); try { return o.mix(b, num, clear(b)); } catch (e) { log += `${e} `; return id; } }
					coroutine int steps(shared_ptr<Node> o, int n) { for (int i = 0; i < n; ++i) { var b = Bomb(1); int got = 0; try { got = o.m(b, clear(b)); } catch (e) { got = id; } yield got; yield id; } }
				}
				Node a = Node(100); Node b = Node(999); array<Node> os = [Node(7), Node(9)]; auto shared = make_shared<Node>(500);
				string calls() {
					string r = `${a.local(b)} ${a.constant(b)} ${a.chained(b)} ${a.own(b)} ${a.element(os)} ${a.nested(b)} ${a.both(b, 4, 3)} ${a.turned(b, 4, 3)} `;
					for (auto v : a.steps(shared, 3)) { r += `${v} `; }
					for (var n : [2.5, 4, "text"]) { a.num = n; r += `${a.mixed(b, 1)} ${a.mixed(b, 3)} `; }
					return r + `${a.id} ${b.id}`;
				}
				string fields() { return `${a.field(b)} ${a.name(b)} ${a.both(b, 3, 1)} ${a.turned(b, 3, 1)} ${a.id} ${b.id}`; }
				string many() { string r = ""; for (int i = 0; i < 40; ++i) { log = ""; r = calls() + fields() + log; } return r; }
			)";
			agree({ node + "many()", "log = \"\"; armed = true; calls() + calls() + log", "log = \"\"; fields() + fields() + log" });
		});

		// a place the leaf's bind made and refused is the call's argument, which its general form takes off the stack
		test("an_argument_the_leaf_refused_is_the_calls", [this]() {
			for (const std::string held : { "4", "2.5", "true", "\"text\"" }) {
				const std::string source = "[[warn_mode]]; var GLOBAL = " + held + "; class S { static var kept = " + held + "; } class Part { var held = " + held + "; }" + R"(
					class Made { float v = 0.0; Made(const float& y) { v = y + 1.0; } }
					float free(const float& y) { return y + 9.0; }
					class Node {
						int id = 0; var num = )" + held + "; array<var> xs = [" + held + R"(, 1.5]; Part part = Part(); var fn = null; Node(int i) { id = i; }
						float one(const float& y) { return y + id; }
						float two(const float& y, int k) { return y + k + id; }
						float mix(var& a, const float& y, int k) { float r = y * 2.0 + k; return r + id; }
						float last(const float& y, var& a) { return y + id; }
						string field(Node& o) { return `${o.one(num)}`; }
						string own_field(Node& o) { return `${o.two(this.num, 5)}`; }
						string beside(Node& o) { var b = 1; return `${o.mix(b, num, 3)} ${b}`; }
						string ahead(Node& o) { var b = 1; return `${o.last(num, b)} ${b}`; }
						string closure(Node& o) { return `${o.fn(num)}`; }
						string copied(Node o) { return `${o.one(num)}`; }
						string own(Node& o) { return `${one(num)} ${free(num)} ${Made(num).v}`; }
						string element(Node& o) { return `${o.one(xs[0])}`; }
						string member(Node& o) { return `${o.mix(num, part.held, 3)}`; }
						string others(Node& o) { return `${o.mix(num, o.num, 3)} ${o.mix(num, o.xs[0], 3)}`; }
						string global(Node& o) { return `${o.mix(num, GLOBAL, 3)}`; }
						string shared(Node& o) { return `${o.mix(num, S::kept, 3)}`; }
						string all(Node& o) {
							string r = "";
							for (int k = 0; k < 12; ++k) {
								try { r += (k == 0 ? field(o) : k == 1 ? own_field(o) : k == 2 ? beside(o) : k == 3 ? ahead(o) : k == 4 ? closure(o) : k == 5 ? copied(o) : k == 6 ? own(o) : k == 7 ? element(o) :
								            k == 8 ? member(o) : k == 9 ? others(o) : k == 10 ? global(o) : shared(o)) + "|"; } catch (e) { r += `[${e}]`; }
							}
							return r + `${num} ${xs} ${part.held}`;
						}
					}
					Node a = Node(100); Node b = Node(999); b.fn = [](const float& y) { return y + 11.0; };
					string many() { string r = ""; for (int i = 0; i < 4; ++i) { r += a.all(b) + "/"; if (i == 1) { a.num = 1.25; a.xs[0] = 1.25; a.part.held = 1.25; GLOBAL = 1.25; S::kept = 1.25; } } return r; }
				)";
				agree({ source + "many()", "a.num = 7; a.xs[0] = 7; many()" });
			}
		});

		// the receiver lives until the call's end, whatever the leaf does to the place it was read from
		test("a_receiver_the_leaf_replaces_stays_until_its_end", [this]() {
			agree({R"(
				string log = "";
				class Loud { int id = 0; Loud(int i) { id = i; } ~Loud() { log += `~${id} `; } int get(int by) { return id * by; } int swap(int k) { int was = id; kept[k] = Loud(id + 10); log += `| `; return was * 100 + id; } int takes(Loud other) { int r = other.id; return r + id; } int late(Loud other, int k) { int r = other.id; other = Loud(id + 50); log += `, `; return r * 1000 + id; } }
				array<Loud> kept = [Loud(1), Loud(2), Loud(3)];
				int run(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						s = (s * 3 + Loud(i + 100).get(2)) & 65535; log += `/ `;
						s = (s * 3 + kept[i % 3].swap(i % 3)) & 65535; log += `/ `;
						auto& one = kept[(i + 1) % 3];
						s = (s * 3 + one.swap((i + 1) % 3)) & 65535;
						s = (s * 3 + one.takes(Loud(i + 200))) & 65535; log += `/ `;
						s = (s * 3 + one.late(Loud(i + 300), i)) & 65535; log += `; `;
					}
					return s;
				}
				`${run(4)} ${log}`;
			)"});
		});

		test("a_destructor_that_raises_in_another_objects_method_leaves_the_caller_its_own_fields", [this]() {
			agree({R"(
				string log = "";
				class Bad { int id = 0; bool armed = false; Bad(int i) { id = i; } ~Bad() { log += `~${id} `; if (armed) { throw `gone ${id}`; } } }
				class Holder { int a = 5; int b = 6; int drops(Bad one, bool arm) { int r = one.id + a; if (arm) { one.armed = true; } return r; } int resets(var one, bool arm) { if (arm) { one.armed = true; } int r = one.id; one = b; return r + a + one; } }
				class Outer {
					int a = 100; int b = 200; Holder held = Holder();
					int step(int i) {
						int r = 0;
						try { r = held.drops(Bad(i), i % 2 == 1) + a; log += `on `; } catch (e) { log += `[${e}] `; r = a - b; }
						try { r += held.resets(Bad(i + 10), i % 3 == 1) + b; } catch (e) { log += `[${e}] `; r = r * 2 + a - b; }
						return r + a;
					}
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 3 + step(i)) & 65535; } return s; }
				}
				`${Outer().run(7)} ${log}`;
			)"});
		});

		// the view a reference to an inline element is read through may be pointed at another element by a leaf that reads one
		test("a_method_of_an_element_reads_the_other_elements", [this]() {
			agree({R"(
				class Pt { float x = 0.0; float y = 0.0; Pt(float a, float b) { x = a; y = b; } float len(float k) { return x * k + y; } float past(int j) { Pt q = pts[j]; float g = pts[j].x; return x * 100.0 + q.x + g + y; } void push(float d) { x += d; y -= d; } }
				array<Pt> pts = [Pt(1.0, 2.0), Pt(3.0, 4.0), Pt(5.0, 6.0)];
				float run(int n) {
					float s = 0.0;
					for (int i = 0; i < n; ++i) {
						s = s * 0.5 + pts[i % 3].len(2.0);
						auto& p = pts[(i + 1) % 3];
						p.push(0.25);
						s += p.past((i + 2) % 3) + p.len(1.0);
						s += pts[i % 3].past(i % 2);
					}
					return s;
				}
				`${run(50)} ${pts[0].x} ${pts[1].x} ${pts[2].y}`;
			)"});
		});

		test("a_method_of_a_class_below_and_of_nothing", [this]() {
			agree({R"(
				class Base { int a = 3; array<int> row = [1, 2, 3, 4]; int get(int i) { return row[i & 3] + a; } void put(int i, int v) { row[i & 3] = v; a = v & 7; } }
				class More : Base { int z = 100; string t = "t"; }
				class Over : Base { int get(int i) override { return 1000 + i; } }
				array<Base> all = [Base(), More(), Base()];
				int sum(Base b, int n) { int s = 0; for (int i = 0; i < n; ++i) { s = (s * 5 + b.get(i)) & 65535; b.put(i, s & 31); } return s; }
				string out = "";
				for (int i = 0; i < 3; ++i) { out += `${sum(all[i], 40)} `; }
				Over o = Over(); out += `${sum(o, 40)} `;
				More m = More(); m.row = []; try { sum(m, 5); } catch (e) { out += `${e}`; }
				shared_ptr<Base> none = null; int asks(shared_ptr<Base> b) { return b.get(1); } try { out += ` ${asks(none)}`; } catch (e) { out += ` ${e}`; }
				out;
			)"});
		});

		// the callee of a call whose arguments run no code is found at the call: where one of them raises, a callee that is none raises in its place
		test("a_callee_that_is_none_raises_ahead_of_its_arguments_in_a_leaf", [this]() {
			agree({R"(
				[[warn_mode]];
				array<int> xs = [1, 2]; int five = 5; string out = "";
				int two(int a, int b) { return a * b; }
				int calls(int way, int i) {
					if (way == 0) { return two(xs[i], 1); }
					if (way == 1) { return five(xs[i]); }
					if (way == 2) { return nope(xs[i], 7 / i); }
					if (way == 3) { return two(xs[1], 7 / (i - 1)); }
					return i;
				}
				int over(int way, int i) { return calls(way, i) + 1; }
				for (int way = 0; way < 5; ++way) { for (int i = 0; i < 4; ++i) { try { out += `${over(way, i)} `; } catch (e) { out += `[${e} ${e.line}] `; } } }
				out;
			)"});
		});

		// the store in the leaf ends an object whose destructor declares again what the leaf calls next, now by reference
		test("a_leaf_goes_on_in_its_function_when_what_it_calls_is_declared_again", [this]() {
			all_run({k_unit_file + "int taker(int a) { int t = 0; for (int j = 0; j < 2; ++j) { t += a; } return t; } int due = 0;", R"(
				array<int> xs = [1, 2, 3];
				class Loud { int id = 0; ~Loud() { if (due > 0) { due -= 1; if (due == 0) { rerun("// a file\nint due = 0; int taker(int& a) { for (int j = 0; j < 2; ++j) { a += 10; } return a; }"); } } } }
				array<shared_ptr<Loud>> pool = [make_shared<Loud>(), make_shared<Loud>(), make_shared<Loud>()];
				shared_ptr<Loud> blank = make_shared<Loud>();
				int small(int i) { if (i < 0) { return 0; } pool[i] = blank; return taker(xs[i]); }
				int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { int k = i % 3; pool[k] = make_shared<Loud>(); if (i == 7) { due = 1; } s = s * 3 + small(k); } return s; }
				`${run(12)} ${xs}`;
			)", "`${run(5)} ${xs}`;"});
		});

		test("a_condition_asked_in_a_leaf_answers_and_raises_on_its_own_line", [this]() {
			agree({R"(
				class Odd { int id = 3; bool to_bool() { if (id == 2) { throw "odd"; } return id > 3; } }
				class Plain { int id = 1; }
				Odd odd; Odd two; two.id = 2; Odd four; four.id = 4;
				var given = 1;
				int pick() {
					if (given) { return 1; }

					return 2;
				}
				int both(int k) {
					bool b = k > 0

						&& given;
					return b ? 5 : 6;
				}
				int over(int k) {
					return pick() * 10
						+ both(k);
				}
				class Box { var held = 1; int own(int k) {
						int t = k;
						if (held) { t += 3; }
						return t;
					}
					int outer(int k) {
						return own(k) + 1; }
				}
				Box box;
				string out = "";
				array<var> all = [1, 0, true, odd, two, four, Plain(), "s", 2.5, null];
				for (int r = 0; r < 3; ++r) { for (int i = 0; i < all.size(); ++i) { given = all[i]; box.held = all[i]; for (int k = 0; k < 2; ++k) { try { out += `${over(k)} `; } catch (e) { out += `[${e} ${e.line}] `; } try { out += `${box.outer(k)} `; } catch (e) { out += `[${e} ${e.line}] `; } } } }
				out;
			)"});
		});

		test("a_leafs_reference_parameters_read_and_write_what_their_arguments_name", [this]() {
			agree({R"(
				class P { int x = 1; float f = 0.5; string n = "a"; var v = 1; array<int> xs = [1, 2, 3]; }
				class Q : P { int y = 7; }
				class Holder { P p; int n = 0; array<int> own = [4, 5, 6];
					int touch(int by) { bump(n, by); mv(p, by); seta(own, by % 3, n); return n + p.x; } }
				void bump(int& x, int by) { x += by; }
				void put(int& x, int v) { x = v; }
				void half(float& x) { x *= 0.5; }
				void flip(bool& b, bool to) { b = to; }
				void step(int& x) { ++x; }
				int post(int& x) { return x++; }
				void app(string& s, char c) { s += c; }
				void swap2(int& a, int& b) { int t = a; a = b; b = t; }
				int both(int x, int& y) { y = y + 1; return x * 100 + y; }
				void mv(P& p, int by) { p.x += by; p.x = p.x + 1; }
				void name(P& p, const string& to) { p.n = to; p.v = to; }
				void whole(P& p, const P& from) { p = from; }
				float len(const P& p, float k) { return p.f * k + p.x; }
				int at(const array<int>& a, int i) { return a[i]; }
				void seta(array<int>& a, int i, int v) { a[i] = v; }
				int look(const map<string, int>& m, const string& k) { return m[k]; }
				int size_of(const string& s) { return s.size(); }
				int through(int& x) { bump(x, 3); step(x); return x; }
				int deep(P& p) { bump(p.x, 2); return p.xs[1] + at(p.xs, 2); }
				string seen = "";
				int run(int n) {
					int a = 0; int b = 2; string s = ""; P p; Q q; Holder h; array<int> xs = [1, 2, 3]; array<P> ps = [P(), P()]; array<shared_ptr<P>> hs = [make_shared<P>(), make_shared<Q>()];
					map<string, int> m = {"k": 4}; int t = 0; float g = 8.0; bool z = false; shared_ptr<P> sp = make_shared<P>();
					for (int i = 0; i < n; ++i) {
						bump(a, i); put(b, i); step(a); app(s, 'c'); swap2(a, b); half(g); flip(z, i % 2 == 0); t += post(b);
						swap2(xs[0], xs[2]); bump(xs[i % 3], 1); step(ps[i % 2].x);
						t += both(a, a); t += b + both(b, b); t += through(a);
						mv(p, i); mv(q, i); mv(ps[i % 2], i); mv(hs[i % 2], 1); mv(sp, 1);
						name(p, "z"); name(q, s); whole(ps[0], p);
						g += len(p, 0.5) + len(q, 1.0) + len(ps[1], 2.0) + len(hs[1], 0.25);
						t += at(xs, i % 3); seta(xs, i % 3, i); t += look(m, "k"); t += size_of(s) + size_of("four"); t += deep(p) + deep(ps[1]) + h.touch(i);
						int& r = xs[1]; bump(r, 2); t += r; P& e = ps[i % 2]; mv(e, 1); t += e.x;
					}
					seen = `${a} ${b} ${s.size()} ${p.x} ${p.n} ${p.v} ${q.x} ${q.n} ${g} ${z} ${t} ${xs} ${ps[0].x} ${ps[1].x} ${hs[0].x} ${hs[1].x} ${sp.x} ${h.n} ${h.p.x} ${h.own}`;
					return t;
				}
				`${run(20)} ${seen}`;
			)"});
		});

		test("a_leafs_reference_argument_may_name_an_element_a_field_a_map_value_or_a_handles_object", [this]() {
			agree({R"(
				class P { int hp = 3; P() {} P(int n) { hp = n; } int near(const P& o) { return hp * o.hp; } void take(P& o, int n) { hp += o.hp % n; o.hp += 1; } }
				class Q : P { int more = 7; Q(int n) { hp = n; } }
				class X { int hp = 77; }
				class B { P p = P(3); P q = P(5); }
				void whole(P& to, const P& from, int n) { to = from; to.hp += n; }
				int over(array<P>& ps, int n) { int s = 0; P& a = ps[1]; for (int i = 0; i < n; ++i) { P& b = ps[ps.size() - 1 - i % 2]; s = (s + a.near(b) + b.near(a)) % 10007; a.take(b, 9); if (i % 5 == 0) { ps.insert(0, P(i)); } whole(b, a, i); } return s; }
				int lives(B& o, array<shared_ptr<P>>& hs, map<string, P>& m, int n) {
					int s = 0; P& a = o.p; P& b = o.q; P& c = hs[1]; P& d = m["k"]; shared_ptr<P> h = hs[0]; P& e = h; shared_ptr<P> kept = hs[1];
					for (int i = 0; i < n; ++i) { s = (s + a.near(b) + b.near(c) + c.near(d) + d.near(e) + e.near(a)) % 10007; a.take(c, 5); d.take(e, 7); whole(b, d, i); whole(e, c, 1); if (i == 9) { hs[1] = make_shared<Q>(4); h = make_shared<P>(2); } }
					return s;
				}
				string turned(int way) {
					array<var> vs = [P(1)]; map<string, var> m = {"a": P(2)}; array<P> ps = [P(3), P(4)]; P& a = vs[0]; P& b = m["a"]; P& c = ps[1]; string s = "";
					try {
						for (int i = 0; i < 8; ++i) {
							s += ` ${a.near(b)} ${b.near(a)} ${c.near(b)} ${b.near(c)}`;
							if (i == 3) { vs[0] = Q(6); m["a"] = Q(7); }
							if (i == 5 && way == 0) { vs[0] = X(); }
							if (i == 5 && way == 1) { m["a"] = 5; }
							if (i == 5 && way == 2) { ps.remove(1); }
							if (i == 5 && way == 3) { m.erase("a"); }
						}
					} catch (e) { s += ` [${e.message}]`; }
					return s;
				}
				string run() {
					array<P> ps = [P(10), P(20), P(30), Q(40)]; B o = B(); array<shared_ptr<P>> hs = [make_shared<P>(5), make_shared<Q>(6)]; map<string, P> m = {"k": P(4)};
					string s = `${over(ps, 30)} ${lives(o, hs, m, 30)} ${o.p.hp} ${o.q.hp} ${hs[0].hp} ${hs[1].hp} ${m["k"].hp}`;
					for (P& p : ps) { s += ` ${p.hp}`; }
					for (int way = 0; way < 5; ++way) { s += turned(way); }
					return s;
				}
				run();
			)"});
		});

		// an auto& or a var& says no class: the call's T& asks each object the place holds by then, and what is no T there is the call's to convert or to refuse
		test("a_leafs_class_reference_asks_the_object_there", [this]() {
			const outcome ran = agree({R"(
				class P { int hp = 3; P() {} P(int n) { hp = n; } }
				class Q : P { int more = 7; Q(int n) { hp = n; } }
				class X { string hp = "x"; }
				int gap(const P& a, int k) { return a.hp + k; }
				void hurt(P& a, int k) { a.hp -= k; }
				int both(const P& a, var& w) { w = 5; return a.hp; }
				string turned(int way) {
					array<var> vs = [P(1)]; map<string, var> m = {"a": P(2)}; auto& a = vs[0]; auto& b = m["a"]; var& c = vs[0]; string s = "";
					try {
						for (int i = 0; i < 8; ++i) {
							s += ` ${gap(a, i)} ${gap(b, i)} ${gap(c, i)}`; hurt(a, 1);
							if (i == 2) { vs[0] = Q(6); m["a"] = Q(7); }
							if (i == 4 && way == 0) { vs[0] = X(); }
							if (i == 4 && way == 1) { m["a"] = 5; }
							if (i == 4 && way == 2) { vs.clear(); }
							if (i == 4 && way == 3) { m.erase("a"); }
							if (i == 4 && way == 4) { vs[0] = make_shared<P>(9); }
							if (i == 4 && way == 5) { s += ` ${both(a, c)}`; }
							if (i == 4 && way == 6) { m["a"] = null; }
						}
					} catch (e) { s += ` [${e}]`; }
					return s;
				}
				string run() { string s = ""; for (int way = 0; way < 8; ++way) { s += turned(way); } return s; }
				run();
			)", "run();"});
			check_true(ran.copied > 0);
		});

		// a field that holds a function hides the method, and takes by value what the method takes by reference: the value from before the next argument ran
		test("a_leaf_binds_no_argument_before_its_call_is_known", [this]() {
			const outcome ran = agree({R"(
				array<int> ga = [1]; array<int> gb = [2]; int bump() { ga[0] = 5; gb[0] = 6; return 3; }
				class B {
					int m(array<int>& a, int b) { return a[0] * 10 + b; }
					int two(array<int>& a, int k, array<int>& b) { return a[0] * 100 + b[0] * 10 + k; }
					static int s(array<int>& a, int b) { return a[0] * 10 + b; }
					int sibling() { ga = [1]; return m(ga, bump()); }
					int siblings() { ga = [1]; gb = [2]; return two(ga, bump(), gb); }
					int still() { ga = [1]; return s(ga, bump()); }
				}
				class D : B {
					var m = [](array<int> a, int b) { return a[0] * 10 + b; };
					var two = [](array<int> a, int k, array<int> b) { return a[0] * 100 + b[0] * 10 + k; };
					var s = [](array<int> a, int b) { return a[0] * 10 + b; };
				}
				int one(B& r) { ga = [1]; return r.m(ga, bump()); }
				int both(B& r) { ga = [1]; gb = [2]; return r.two(ga, bump(), gb); }
				class W { int mix(array<int>& a, const array<int>& b) { return a[0] * 10 + b.size(); } }
				class H {
					array<int> own = [1]; array<int> other = [2]; var loose = [3];
					int hit() { own[0] = 5; other[0] = 6; return 3; }
					int one(B& r) { own = [1]; return r.m(own, hit()); }
					int both(B& r) { own = [1]; other = [2]; return r.two(own, hit(), this.other); }
					string mixed(W& w) { try { return `${w.mix(own, loose)}`; } catch (e) { return `[${e}] ${own[0]} ${other[0]}`; } }
				}
				string row(B& r) { H h; W w; string s = `${one(r)} ${both(r)} ${r.sibling()} ${r.siblings()} ${r.still()} ${h.one(r)} ${h.both(r)} ${h.mixed(w)}`; h.loose = 4; return s + ` ${h.mixed(w)}\n`; }
				string all(int n) { string s = ""; for (int i = 0; i < n; ++i) { B b; D d; s = row(b) + row(d); } return s; }
				all(1);
			)", "all(40);"});
			check_true(ran.copied > 0);
		});

		// the object a leaf reads through a T& stays where it stands: a store over it is the function's own, and its destructor runs there
		test("a_leaf_stores_no_scalar_over_an_object_of_a_map", [this]() {
			const outcome ran = agree({R"(
				string log = "";
				class P { int hp = 3; P() {} P(int n) { hp = n; } ~P() { log += `~${hp} `; } }
				int put(const P& a, map<string, var>& m, int n) { m["a"] = n; return a.hp; }
				int late(const P& a, map<string, var>& m, int n) { m["a"] = n; int s = 0; if (n > 1) { for (int j = 0; j < 2; ++j) { s += a.hp; } } return s; }
				int other(const P& a, map<string, var>& m, int n) { m["b"] = n; return a.hp + n; }
				int keyed(const P& a, map<string, var>& m, string k, int n) { m[k] = n; return a.hp; }
				string run(int way) {
					map<string, var> m = {"a": P(2), "b": 1}; auto& a = m["a"]; P& b = m["a"]; string s = `${way}`;
					try {
						for (int i = 0; i < 6; ++i) {
							s += ` ${other(a, m, i)} ${other(b, m, i)} ${keyed(a, m, "c", i)}`;
							if (i == 4 && way == 0) { s += ` ${put(a, m, i)}`; }
							if (i == 4 && way == 1) { s += ` ${put(b, m, i)}`; }
							if (i == 4 && way == 2) { s += ` ${late(a, m, i)}`; }
							if (i == 4 && way == 3) { s += ` ${late(b, m, i)}`; }
							if (i == 4 && way == 4) { s += ` ${keyed(a, m, "a", i)}`; }
							if (i == 4 && way == 5) { s += ` ${late(a, m, 1)}`; }
						}
					} catch (e) { s += ` [${e}]`; }
					log += "| "; return s + "\n";
				}
				string all() { string s = ""; log = ""; for (int way = 0; way < 7; ++way) { s += run(way); } return s + log; }
				all();
			)", "all();"});
			check_true(ran.copied > 0);
		});

		// a var's local is no place: the exit that binds a T& to it boxes it, and its frame goes on out of its registers
		test("a_leaf_left_with_a_reference_to_its_callers_var", [this]() {
			const outcome ran = agree({R"(
				class V { int x = 1; var any = 1; string s = "s"; }
				class M { int w = 1; int told(var& p) { p = "x"; return w; } int asks(int k) { var v = k; int got = told(v); return got + `${v}`.size(); } }
				void adds(string& p) { p += "a"; } void joins(string& p) { p = p + "c"; } void more(var& p) { p += 1; } void name(var& p) { p = "x"; } void two(var& p) { p = 2; } int same(var& p) { return p; }
				void five(V& p) { p.x = 5; } void push(array<int>& p) { p.push(1); } string peek(const var& p) { return `<${p}>`; } int minus(const int& p) { return -p; } string shown(const string& p) { return p + "!"; }
				int told(var& p) { p = "x"; return 3; } int sum(int a, int b) { return a * 10 + b; } void trade(var& p, var& q) { var t = p; p = q; q = t; } void outer(var& p) { name(p); two(p); name(p); }
				string within(int k) { var v = k; name(v); return `${v}`; }
				string row(int i) {
					string ls = "s"; adds(ls); joins(ls); var a = 1; more(a); var b = i; name(b); var c = i; two(c); var d = i; int e = same(d); V v; five(v); array<int> xs = [2]; push(xs);
					string o = `${ls} ${a} ${b} ${c} ${d} ${e} ${v.x} ${xs}`;
					name(d); o += ` ${d}`; two(d); o += ` ${d + 1}`; name(b); trade(a, b); o += ` ${a} ${b}`; outer(a); outer(b); o += ` ${a} ${b}`;
					var u = V(); name(u.any); name(v.any); name(v.s); o += ` ${u.any} ${v.any} ${v.s} ${within(i)}`; var w = i; var z = "z"; o += ` ${peek(w)} ${peek(z)} ${minus(w)} ${shown(z)}`;
					o += ` ${sum(4, told(w)) + told(z)} ${w} ${z}`; M m; w = 7; o += ` ${sum(m.told(w), told(z)) + i} ${w} ${m.asks(i)}`; auto keeps = [&w]() { return w; }; name(w); w = i; name(w); o += ` ${keeps()} ${w};`;
					return o;
				}
				string run(int n) { string o = ""; for (int i = 0; i < n; ++i) { o = row(i); } return o; }
				run(3);
			)", "run(200);"});
			check_true(ran.copied > 0 && ran.exits > 0);
		});

		// the call behind the leaf reads the reference as any call does, over a var's number too
		test("a_leaf_left_over_a_reference_its_object_parameter_is_made_of", [this]() {
			struct row { const char* type; const char* first; const char* body; };
			const std::string made_of = "class K { int v; K(int& x) { x += 1; v = x; } } class V { int v; V(int x) { v = x; } } class F { float v; F(float x) { v = x; } } class T { int v = 0; T(bool x) { if (x) { v = 1; } } } "
			                            "class H { int m = 2; int take(int k) { return k * m; } int f(const V& k) { return k.v * m; } int go(int& p) { return f(p) + 1; } } H h; array<int> xs = [5, 6, 7]; int f(const V& k) { return k.v; } ";
			for (const row& r : {
				row{"int", "1", "int g(const K& k) { return k.v; } int go(int& p) { return g(p); }"}, row{"int", "1", "int g(K k) { return k.v; } int go(int& p) { return g(p); }"},
				row{"int", "1", "void g(const K& k) {} int go(int& p) { g(p); return p; }"}, row{"int", "1", "int go(int& p) { return f(p); }"}, row{"int", "1", "int g(V k) { return k.v; } int go(int& p) { return g(p); }"},
				row{"int", "1", "int go(var& p) { return f(p); }"}, row{"int", "1", "int go(const int& p) { return f(p); }"}, row{"int", "1", "int go(int& q) { int& p = q; return f(p); }"},
				row{"int", "1", "int g(int a, const V& k) { return a + k.v; } int go(int& p) { return g(2, p); }"}, row{"int", "1", "int g(const V& k, const V& l) { return k.v + l.v; } int go(int& p) { return g(p, p); }"},
				row{"int", "1", "int go(int& p) { return h.f(p); }"}, row{"int", "1", "int go(int& p) { return h.go(p); }"}, row{"int", "1", "int go(int& p) { return xs[f(p)]; }"}, row{"int", "1", "array<array<int>> xss = [[1, 2], [3, 4]]; int go(int& p) { int s = 0; for (int i = 0; i < 2; ++i) { s += xss[i][f(p)]; } return s; }"},
				row{"int", "1", "array<H> hs = [H(), H()]; int go(int& p) { return hs[1].take(f(p)); }"}, row{"int", "1", "int go(int& p) { xs[f(p)] += 1; return p * 2 + f(p) + p; }"},
				row{"int", "1", "int g(int x) { return x + 1; } int go(int& p) { return g(p); }"}, row{"int", "1", "int g(const int& x) { return x + 1; } int go(int& p) { return g(p); }"},
				row{"int", "1", "int g(int& x) { x += 1; return x; } int go(int& p) { return g(p); }"}, row{"int", "1", "int g(var x) { return x + 1; } int go(int& p) { return g(p); }"},
				row{"int", "1", "int g(const var& x) { return x + 1; } int go(int& p) { return g(p); }"}, row{"int", "1", "float g(float x) { return x + 0.5; } float go(int& p) { return g(p); }"},
				row{"float", "1.5", "float g(const F& k) { return k.v; } float go(float& p) { return g(p); }"}, row{"float", "1.5", "float g(const float& x) { return x + 1.0; } float go(float& p) { return g(p); }"},
				row{"bool", "true", "int g(const T& k) { return k.v; } int go(bool& p) { return g(p); }"} }) {
				for (const std::string holds : { std::string(r.type), std::string("var") }) {
					agree({ made_of + r.body + holds + " b = " + r.first + "; string run(int n) { string out = \"\"; for (int i = 0; i < n; ++i) { try { out = `${go(b)} ${b}`; } catch (e) { out = `${e}`; } } return out; } run(3);", "run(40);" });
				}
			}
			agree({ made_of + R"(
				var b = 1; string go(int& p, int i) { string out = `${f(p)}`; b = i % 3 == 0 ? 2.5 : 4; try { out += ` ${f(p)}`; } catch (e) { out += ` ${e}`; } b = 1; return out; }
				string run(int n) { string out = ""; for (int i = 0; i < n; ++i) { out += go(b, i) + "|"; } return out; } run(3);)", "run(40);" });
		});

		// a math component's reference boxes the vector's local as its argument is taken, and the frame goes on in the general form from there
		test("a_leaf_behind_an_argument_that_boxes_its_callers_local", [this]() {
			const outcome ran = agree({R"(
				int G = 0; int mark(int i) { G = G + 1; return i; } float half(int i) { G = G + i; return G * 0.5; }
				class Acc { float hidden = 1.0; float _get_x() { return hidden * 2.0; } void _set_x(float v) { hidden = v; } }
				void add(float& a, float d) { for (int j = 0; j < 2; ++j) { a = a + d; } }
				string property(int n) { Acc q = Acc(); string s = ""; for (int i = 0; i < n; ++i) { try { add(q.x, half(i)); } catch (e) { s = `${e}`; } q.hidden = q.hidden + 1.0; } return `${s} ${q.hidden} ${q.x}`; }
				string component(int n) {
					math::vec3 v = math::vec3(1.0, 2.0, 3.0); float s = 0.0;
					for (int i = 0; i < n; ++i) { add(v.y, half(i)); add(v.x, half(mark(i))); s += v.y; v.x = i; }
					return `${s} ${v.x} ${v.y} ${v.z}`;
				}
				string single() { math::vec3 v = math::vec3(1.0, 2.0, 3.0); add(v.y, half(1)); return `${v.y}`; }
				string run(int n) { return `${single()} ${property(n)} ${component(n)} ${G}`; }
				run(1);
			)", "run(40);"});
			check_true(ran.copied > 0);
		});

		// a T& over what may take another type judges each use, and one over a handle names the object the handle held at the call
		test("a_leafs_typed_reference_over_a_var_asks_what_it_names", [this]() {
			const outcome ran = agree({R"(
				[[warn_mode]];
				class S { int n = 1; }
				int two(var& a, int& b) { a = 2.5; return b + 1; }
				int now(int& a, var& b, int n) { b = 1.5; b = "NOW"; return a + n; }
				int late(var& a, const int& b, int n) { a = 2.5; string s = ""; for (int i = 0; i < n; ++i) { s += "z"; } return b + s.size(); }
				int up(int& a, var& b, int n) { b += 0.5; if (n > 2) { throw "left"; } return a + n; }
				int size(const array<int>& a) { return a.size(); }
				int first(const array<int>& a, int i) { return a[i]; }
				void put(array<int>& a, int i) { a[i] = 9; }
				string text(var& a, const string& b) { a = 7; return b + "!"; }
				int pair(int& r, var& w) { return two(w, r); }
				int down(int& r, var& w, int n) { return up(r, w, n); }
				int field(const S& s, var& w) { w = 3; return s.n; }
				string over(var x) { string r = ""; for (int n = 0; n < 3; ++n) { try { put(x, n); r += `${first(x, n)} `; } catch (e) { r += `${e} `; } try { r += `${size(x)} `; } catch (e) { r += `${e} `; } } return r + `${x}\n`; }
				string say(int which, int n) {
					var x = 5; var t = "abc"; var s = S(); array<var> xs = [1, 2]; map<string, var> m; m["k"] = 4; auto k = 6; int z = 8; int r = 0;
					try {
						if (which == 0) { r = two(x, x); } if (which == 1) { r = now(x, x, n); } if (which == 2) { r = late(x, x, n); } if (which == 3) { r = up(x, x, n); }
						if (which == 4) { r = size(t); } if (which == 5) { r = first(t, n); } if (which == 6) { t = text(t, t); } if (which == 7) { r = pair(x, x); } if (which == 8) { r = down(x, x, n); }
						if (which == 9) { r = field(s, s); } if (which == 10) { r = pair(xs[0], xs[0]); } if (which == 11) { r = down(xs[1], xs[1], n); } if (which == 12) { r = pair(m["k"], m["k"]); }
						if (which == 13) { r = two(k, k); } if (which == 14) { r = up(z, z, n); } if (which == 15) { r = size(x); } if (which == 16) { r = pair(z, z); } if (which == 17) { r = now(k, x, n) + first([4, 5, 6, 7], n); }
					} catch (e) { return `${which} ${e} ${x} ${t} ${xs} ${m} ${k} ${z}\n`; }
					return `${which} ${r} ${x} ${t} ${xs} ${m} ${k} ${z}\n`;
				}
				string all(int turns) { string o = ""; for (int i = 0; i < turns; ++i) { o = over(5) + over("abc") + over([1, 2, 3]); for (int w = 0; w < 18; ++w) { o += say(w, 1) + say(w, 3); } } return o; }
				all(4);
			)", "all(40);"});
			check_true(ran.copied > 0);
		});

		test("a_leafs_reference_to_a_handles_object_stays_with_the_object", [this]() {
			const outcome ran = agree({R"(
				[[warn_mode]];
				string log = "";
				class P { int x = 1; } shared_ptr<P> g = make_shared<P>(); g.x = 6;
				class D { int x = 1; ~D() { log += `d${x} `; if (x == 77) { try { throw "gone"; } catch (e) { log += `${e.stack}`; } } } }
				class V { int x = 1; V() {} V(int k) { x = k; } V& operator=(const V& o) { if (o.x == 3) { throw "three"; } x = o.x; return this; } }
				class H { shared_ptr<P> k = make_shared<P>(); array<shared_ptr<P>> own = [make_shared<P>()]; int put(const P& p, auto& a) { a[0] = k; return p.x; } int mine(const P& p) { own[0] = k; return p.x; } }
				int glob(const P& p, auto& a) { a[0] = g; return p.x; }
				int entry(const P& p, map<string, var>& m) { m["a"] = g; return p.x; }
				int take(const P& p, auto& h, const auto& q) { h = q; return p.x; }
				int read(const P& p, int k) { return p.x + k; }
				void grow(P& p, int by) { p.x += by; }
				void set(array<V>& a, int i, const V& v) { a[i] = v; }
				void drop(array<shared_ptr<D>>& a, int i) { a[i] = null; }
				int run(int n) {
					auto w = make_shared<P>(); w.x = 4; auto q = make_shared<P>(); q.x = 9; array<shared_ptr<P>> hs = [w, w]; array<P> ps = [P(), P()]; H h; h.k.x = 7; map<string, var> m; int t = 0; int sum = 0;
					for (int k = 0; k < n; ++k) {
						t = 0; hs[0] = w; auto& r = hs[0]; t = t * 10 + glob(r, hs); hs[0] = w; t = t * 10 + h.put(r, hs); h.own[0] = w; auto& o = h.own[0]; t = t * 10 + h.mine(o);
						for (auto& e : hs) { hs[0] = w; t = t * 10 + glob(e, hs); } m["a"] = w; auto& v = m["a"]; t = t * 10 + entry(v, m); auto p = w; t = t * 10 + take(p, p, q);
						for (auto& e : hs) { sum += read(e, k); } for (auto& e : ps) { grow(e, 1); sum += read(e, k); } grow(p, 2); auto c = make_shared<P>(); grow(c, 3); sum += read(c, 1) + read(p, 2);
					}
					return t * 100000 + sum;
				}
				string bad(int k) { array<V> a = [V(1)]; V v; v.x = k; try { set(a, 0, v); return `${a[0].x}`; } catch (e) { return `${e} ${e.line} ${e.stack}`; } }
				string gone(int k) { log = ""; array<shared_ptr<D>> a = [make_shared<D>()]; a[0].x = k; drop(a, 0); return log; }
				run(4);
			)", "run(100);", "bad(2) + bad(3) + bad(2) + bad(3);", "gone(5) + gone(77) + gone(5) + gone(77);"});
			check_true(ran.copied > 0);
		});

		test("a_leafs_reference_parameter_raises_and_ends_objects_as_its_call_does", [this]() {
			agree({R"(
				string out = "";
				class P { int x = 1; string n = "a"; void add(P& other) { x += other.x; other.x += 1; } int sum(const P& other) { return x * 10 + other.x; } }
				class D : P { int z = 9; }
				class Loud { int id = 0; Loud(int i) { id = i; } ~Loud() { out += `~${id} `; } }
				class Slot { shared_ptr<Loud> held = null; int k = 0; }
				array<P> ps = [P(), P(), P()]; array<int> xs = [1, 2, 3]; var any = 5;
				void bump(int& x, int by) { x += by; }
				void over(int& x) { x += 9223372036854775807; }
				int part(int& x, int by) { x += 1; int t = 100 / by; x += t; return x; }
				void drop(array<P>& a) { a.pop(); }
				int after(P& p, array<P>& a) { p.x += 1; drop(a); return p.x; }
				void keep(Slot& s, int i) { s.held = make_shared<Loud>(i); s.k = i; }
				void clear(Slot& s) { s.held = null; }
				int read(const P& p) { return p.x; }
				int first(const array<int>& a) { return a[0]; }
				int count(const string& s, int k) { return s.size() + k; }
				int named(const P& p, const P& q, int k) { return p.x * k + q.x; }
				P made(int x) { P p; p.x = x; return p; }
				int next = 0;
				int tick() { next += 1; return next; }
				int run(int n) {
					int t = 0; P a; D d; Slot s; int y = 1; array<P> few = [P(), P(), P()]; P none_yet; shared_ptr<P> gone = null; shared_ptr<P> there = make_shared<D>();
					for (int i = 0; i < n; ++i) {
						try { bump(xs[i % 5], 1); t += 1; } catch (e) { out += `[${e} ${e.line}]`; }
						try { t += part(y, i % 3); } catch (e) { out += `[${e} ${e.line}]`; }
						try { t += part(ps[i % 3].x, i % 2); } catch (e) { out += `[${e} ${e.line}]`; }
						if (i == 3) { int big = 5; try { over(big); } catch (e) { out += `[${e} ${e.line} ${big}]`; } }
						try { t += read(i % 4 == 3 ? gone : there); } catch (e) { out += `[${e} ${e.line}]`; }
						if (few.size() > 1) { try { t += after(few[few.size() - 1], few); } catch (e) { out += `[${e} ${e.line}]`; } }
						a.add(a); a.add(d); d.add(ps[i % 3]); t += a.sum(a) + d.sum(a);
						keep(s, i); if (i % 3 == 0) { clear(s); } t += s.k;
						t += read(made(i)) + first([i, 2]) + count("ab", i) + named(a, made(tick()), tick()) + named(ps[0], ps[1], i);
						t = t % 1000003;
					}
					out += `${t} ${a.x} ${d.x} ${y} ${few.size()} ${next} `;
					return t;
				}
				try { run(14); } catch (e) { out += `[${e} ${e.line}]`; }
				out += `${xs} ${ps[0].x} ${ps[1].x} ${ps[2].x}`;
				out;
			)"});
		});

		test("a_class_or_a_function_declared_again_takes_its_reference_arguments_anew", [this]() {
			agree({
				"class P { int x = 1; int y = 2; } void mv(P& p, int by) { p.x += by; p.y = by; } int sum(const P& p) { return p.x * 100 + p.y; } void bump(int& n) { ++n; }\n"
				"P held; array<P> ps = [P(), P()]; int run(int n) { int t = 0; int k = 0; for (int i = 0; i < n; ++i) { mv(held, i); mv(ps[i & 1], 1); bump(k); bump(held.y); t += sum(held) + sum(ps[0]) + k; } return t; }\n"
				"`${run(50)}`;",
				"class P { int y = 2; float z = 0.5; int x = 1; } `${run(50)} ${held.x} ${ps[1].y}`;",
				"void bump(int& n) { n += 10; } `${run(50)}`;",
				"int sum(P& p) { p.x += 1; return p.x; } `${run(50)} ${held.x}`;",
				"void mv(P p, int by) { p.x += by; } `${run(50)} ${held.x} ${ps[0].x}`;"});
		});

		// what a leaf bound over an element is given back at its end, at a throw's catch and at an exit
		test("a_leafs_element_places_are_given_back", [this]() {
			for (const uint32_t every : { 0u, 1u, 3u }) {
				auto e = make_default_engine();
				access::register_vm(*e, true);
				access::register_loops(*e, access::loops::never);
				access::leaf_exit_every(*e, every);
				jai::stdlib::register_all(*e);
				e->execute("class P { int x = 0; } array<P> ps = [P(), P()]; void mv(P& p, int by) { p.x += 100 / by; } int go(int n) { int t = 0; for (int i = 0; i < n; ++i) { try { mv(ps[i % 2], i % 4); t += 1; } catch (e) { t += 100; } } return t; }");
				check_eq(int64_t{1030}, e->execute("go(40)").as_int());
				check_eq(int64_t{0}, static_cast<int64_t>(access::cells_counters(*e).element_places));
			}
		});

		// other() leaves no word of its own in re(), which go() copies in turn
		test("a_leaf_that_holds_an_empty_one_is_copied", [this]() {
			agree({"class A { int n = 0; void other() { } int re() { ++n; other(); return n; } int go() { return re() + re(); } } A a; int s = 0; for (int i = 0; i < 50; ++i) { s += a.go(); } `${s} ${a.n}`;"});
		});

		// G.tiles[at_index(x, y)] and the rest, with an index function that only counts, one that is really called and one that is taken in and
		// puts another container there; held in a `var` the container is taken again behind the index (CAPTURE_ARG)
		test("a_leaf_takes_in_an_access_whose_index_a_function_gives", [this]() {
			std::vector<std::string> accesses{ "return G.cells[I].n;", "G.cells[I] = Cell(); return x;", "return G.text[I] == 'c' ? 1 : 0;", "G.text[I] = 'q'; return x;" };
			for (const char* held : { "G.tiles", "G.named", "G.grid" }) {
				for (const char* access : { "return C[I];", "C[I] = x + 7; return x;", "C[I] += 2; return y;", "int& r = C[I]; r += 1; return r;", "return bump(C[I]);" }) { accesses.push_back(with(access, "C", held)); }
			}
			std::string uses, calls;
			for (size_t i = 0; i < accesses.size(); ++i) {
				uses += with(with("int at@N(int x, int y) { if (x < 0) { return -1; } @A }\n", "@N", std::to_string(i)), "@A", with(accesses[i], "I", "at_index(x, y)"));
				uses += with(with("int run@N(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += at@M(i % 5 - 1, i / 5 % 2); } return s; }\n", "@N", std::to_string(i)), "@M", std::to_string(i));
				calls += with("${run@N(n)} ${state()} ", "@N", std::to_string(i));
			}
			const std::string fresh = "[Cell(), Cell(), Cell(), Cell(), Cell(), Cell(), Cell(), Cell()]";
			for (const char* holds : { "World G;", "var G = null; G = World();" }) {
				for (const char* index : { "", "if (x == 3) { G.tiles = [9, 9, 9, 9, 9, 9, 9, 9]; G.named = {0: 9, 1: 9, 2: 9, 3: 9, 4: 9, 5: 9, 6: 9, 7: 9}; G.grid = Grid(); G.text = \"cccccccc\"; G.cells = @F; G.cells[3].n = 5; }",
				                           "G.tiles = G.spare;", "G.text = G.word;", "G.named = G.other;" }) {
					const std::string program = with(with(with(R"(
						class Cell { int n = 1; }
						class Grid { array<int> own = [1, 2, 3, 4, 5, 6, 7, 8]; int& operator[](int i) { return own[i]; } }
						class World {
							int w = 4; Grid grid; array<Cell> cells = @F; string text = "abcdefgh"; string word = "cdcdcdcd"; array<int> tiles = [1, 2, 3, 4, 5, 6, 7, 8]; array<int> spare = [5, 5, 5, 5, 6, 6, 6, 6];
							map<int, int> named = {0: 1, 1: 2, 2: 3, 3: 4, 4: 5, 5: 6, 6: 7, 7: 8}; map<int, int> other = {0: 3, 1: 3, 2: 3, 3: 3, 4: 4, 5: 4, 6: 4, 7: 4};
						}
						@H
						string state() { return `${G.tiles} ${G.named} ${G.grid.own} ${G.text} ${G.cells[3].n}`; }
						int bump(int& r) { r += 1; return r; }
						int at_index(int x, int y) { @I return y * G.w + x; }
					)", "@H", holds), "@I", with(index, "@F", fresh)), "@F", fresh);
					agree({ program + uses + "string all(int n) { return `" + calls + "`; } all(20);", "all(150);" });
				}
				const outcome reads = agree({ with(R"(
					class World { int w = 4; array<int> tiles = [1, 2, 3, 4, 5, 6, 7, 8]; map<int, int> named = {0: 1, 1: 2, 2: 3, 3: 4, 4: 5, 5: 6, 6: 7, 7: 8}; }
					@H
					int at_index(int x, int y) { return y * G.w + x; }
					int tile(int x, int y) { if (x < 0) { return -1; } return G.tiles[at_index(x, y)]; }
					int name(int x, int y) { if (x < 0) { return -1; } return G.named[at_index(x, y)]; }
					int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += tile(i % 5 - 1, i / 5 % 2) * name(i % 5 - 1, i / 5 % 2); } return s; }
					run(20);
				)", "@H", holds), "run(200);" });
				check_true(reads.copied > 0, holds);
				check_true(reads.exits < 10, std::string(holds) + " left " + std::to_string(reads.exits) + " times");   // the names' first visits; not every pass
			}
		});

		// a component read of a vector field, of a lent vector and of an element's: VEC_WORDS in the function's own code
		test("a_leaf_that_reads_a_vectors_components_is_copied", [this]() {
			for (const char* call : { "t.x()", "t.up(2.0)", "lent(t.pos)", "lent(ps[k])", "t.mixed(i)" }) {
				const outcome ran = agree({with(R"(
					using math::vec3; using math::ivec2;
					class Thing { vec3 pos = vec3(1, 2, 3); ivec2 cell = ivec2(4, 5); float size = 1.0; float x() { return pos.x; } float up(float by) { return pos.y * by + size; } float mixed(int i) { return cell.x * i - cell.y + pos.z; } }
					float lent(const vec3& p) { return p.x * 2.0 + p.y; }
					float run(Thing& t, int n) { array<vec3> ps = [vec3(1, 2, 3), vec3(4, 5, 6)]; float s = 0.0; for (int i = 0; i < n; ++i) { int k = i % 2; s += @C; if (i % 50 == 49) { t.pos.x += 1.0; ps[1].y += 0.5; } } return s; }
					Thing t; run(t, 100);
				)", "@C", call), "`${run(t, 200)} ${t.pos}`;"});
				check_true(ran.copied > 0, call);
			}
		});

		test("a_leaf_takes_a_vector_as_the_numbers_it_is_made_of", [this]() {
			const std::string program = R"(
				using math::vec3; int calls = 0; string trail = "";
				vec3 made(float a) { ++calls; trail += `m${a} `; return vec3(a, a + 1.0, a + 2.0); } float num(float a) { ++calls; trail += `n${a} `; return a; }
				float reads(vec3 v) { return v.x * 2.0 + v.y - v.z; } float writes(vec3 v) { v.x += 10.0; v.y *= 2.0; return v.x + v.y + v.z; } float writes_whole(vec3 v) { v = v * 2.0; return v.x + v.z; }
				float twice(vec3 a, vec3 b) { a.x += 1.0; return a.x * 100.0 + b.x; } float three(float k, vec3 v, float m) { return k * v.x + m * v.z; } float branchy(vec3 v) { if (v.x > 3.0) { return 1.0; } return v.y * 0.5; }
				float lent(const vec3& v) { return v.x + v.y; } float any(var v) { return v.x; } float down(vec3 v, int n) { if (n == 0) { return v.x + v.y; } return down(vec3(v.x + 1.0, v.y, v.z), n - 1); }
				class Box { vec3 at = vec3(1, 2, 3); float over(vec3 p) { return p.dot(at) + p.x; } float from(vec3 p) { p.y -= at.y; return p.x + p.y; } } class Wide : Box { float over(vec3 p) override { return p.z; } }
				float run(Box& b, Box& other, int n) {
					float t = 0.0; array<vec3> list = [vec3(1, 2, 3), vec3(4, 5, 6)]; vec3 held = vec3(3, 2, 1);
					for (int i = 0; i < n; ++i) { float s = (i % 8) * 0.75; vec3 p = vec3(s, 1.0, 2.0) + b.at; vec3 q = p * 0.5; var v = p; t += @C; t += p.x * 0.01 + q.z + v.y; }
					return t;
				}
				Box box; Wide wide; `${run(box, wide, 40)} ${calls} ${trail}`;
			)";
			for (const auto& [call, taken] : std::initializer_list<std::pair<const char*, bool>>{ { "reads(p)", true }, { "writes(p)", true }, { "writes_whole(q)", true }, { "twice(p, p)", true }, { "twice(p, q)", true },
				{ "reads(vec3(s, 1.0, s * 0.1))", true }, { "three(num(s), made(s + 1.0), num(s + 2.0))", false }, { "branchy(p)", true }, { "lent(p)", true }, { "b.from(p)", true }, { "b.over(p)", false }, { "other.over(p)", false }, { "writes(held) + held.x", true }, { "b.from(held) + held.y", true }, { "writes(b.at) + b.at.x", true }, { "reads(b.at)", true },
				{ "reads(list[i % 2])", false }, { "reads(v)", false }, { "any(v)", false }, { "down(p, 4)", false } }) {
				const outcome ran = agree({ with(program, "@C", call), "`${run(wide, box, 40)} ${calls}`;" });
				if (taken) { check_true(ran.copied > 0, call); }
			}
		});

		test("a_leaf_gives_back_the_vector_its_return_makes", [this]() {
			const std::string program = R"(
				using math::vec2; using math::vec3; using math::ivec2; using math::color;
				vec3 up(float a) { return vec3(a, a * 0.5, 1.0); } vec3 swapped(vec3 v) { return vec3(v.y, v.x, v.z); } vec3 whole(vec3 v) { return v; } vec3 local(vec3 v) { vec3 w = v; w.x += 1.0; return w; }
				vec3 pick(float a) { if (a > 2.0) { return vec3(a, 0.0, 0.0); } return vec3(0.0, a, 0.0); } vec2 halves(vec3 v, float by) { return vec2(v.x * by, v.y - by); } vec3 wide(int i) { return vec3(i, i + 1, 0.1); }
				ivec2 cell(vec3 v) { return ivec2(cast<int>(v.x), cast<int>(v.y)); } color tint(vec3 v) { return color(v.x, v.y, v.z); } color clear(vec3 v) { return color(v.x, v.y, v.z, 0.25); } vec3 none() { return vec3(); } vec3 grow(vec3 v, int n) { if (n == 0) { return v; } return grow(v * 1.5, n - 1); }
				float reads(vec3 v) { return v.x * 2.0 + v.y - v.z; } var loose(int i) { if (i % 5 == 4) { return i; } return vec3(i, 1.0, 2.0); }
				class Box { vec3 at = vec3(1, 2, 3); vec2 half = vec2(0.5, 0.25); array<vec3> row = [vec3(1, 2, 3), vec3(4, 5, 6)]; vec3 mid(float s) { return vec3(at.x * s, at.y, at.z * 0.5); } vec3 own() { return at; } vec2 past(vec3 p, float s) { return vec2((math::abs(p.x) - half.x * s) * p.z, math::abs(p.y) - half.y * s); } }
				string run(Box& b, int n) {
					string out = ""; vec3 last = vec3(9, 8, 7);
					for (int i = 0; i < n; ++i) { float s = (i % 8) * 0.75; vec3 p = vec3(s, 1.0, 2.0) + last * 0.5; @C }
					return out + `${b.at} ${b.half} ${b.row}`;
				}
				Box box; run(box, 40);
			)";
			for (const auto& [use, taken] : std::initializer_list<std::pair<const char*, bool>>{ { "vec3 u = up(s); out += `${u.x + u.y * u.z} `;", true }, { "vec3 u = up(s); u = pick(s); u += up(1.0); out += `${u.x} ${u.y} ${u.z} `;", true },
				{ "p = swapped(p); out += `${p.x} ${p.y} ${p.z} `;", true }, { "vec3 u = whole(p); u.x += 1.0; out += `${u.x} ${p.x} `;", false }, { "vec3 u = local(p); out += `${u.x} ${p.x} `;", true }, { "vec3 u = wide(i); out += `${u.x} ${u.y} ${u.z} `;", true },
				{ "vec2 w = b.past(p, 2.0); float r = math::max(w.x, w.y); w = b.past(p, 1.0); out += `${math::min(r, math::max(w.x, w.y))} `;", true }, { "b.half = halves(p, 0.25); b.at = up(s); b.row[i % 2] = b.mid(s); out += `${b.half} `;", true },
				{ "out += `${reads(up(s))} ${reads(pick(s))} ${reads(swapped(swapped(p)))} `;", true }, { "ivec2 c = cell(p); out += `${c.x + c.y * 10} `;", true }, { "color t = tint(p); out += `${t.r + t.g} ${t.a} ${t} `; vec3 u = none(); out += `${u.x + u.z} `;", true }, { "color t = clear(p); out += `${t.r} ${t.a} `;", true }, { "vec3 u = b.own(); u.x += 1.0; out += `${u.x} ${b.at.x} `;", false },
				{ "vec3 u = grow(p, 3); out += `${u.x} ${u.y} `;", false }, { "var u = up(s); out += `${u.x} ${u} `; auto a = halves(p, 1.5); out += `${a} `;", true }, { "up(s); out += `${up(s) == p} ${(up(s) + p).x} ${up(s).length() > 1.0} `;", true },
				{ "last = up(s); out += `${last.x} `;", true }, { "try { vec3 u = loose(i); out += `${u.x + u.y} `; } catch (e) { out += `${e} `; }", false } }) {
				const outcome ran = agree({ with(program, "@C", use), "run(box, 40);" });
				if (taken) { check_true(ran.copied > 0, use); }
			}
		});

		test("a_destructor_that_raises_at_a_leafs_end_leaves_the_vector_it_was_to_fill", [this]() {
			agree({ R"(
				using math::vec3; string log = ""; var spot = 0; class Bad { int id = 0; bool armed = false; Bad(int i) { id = i; } ~Bad() { log += `~${id} `; if (armed) { throw `gone ${id}`; } } }
				vec3 last(vec3 v, bool arm) { var own = spot; spot = 0; if (arm) { own.armed = true; } return vec3(v.y, v.x + 1.0, v.z * 2.0); } vec3 whole(vec3 v, bool arm) { var own = spot; spot = 0; if (arm) { own.armed = true; } return v; }
				string run(int n) {
					string out = ""; vec3 to = vec3(1, 2, 3); vec3 from = vec3(7, 8, 9);
					for (int i = 0; i < n; ++i) {
						spot = Bad(i); try { to = last(to, i % 3 == 1); } catch (e) { out += `[${e}] `; } out += `${to.x} ${to.y} ${to.z} `;
						spot = Bad(i + 100); try { from = whole(to, i % 3 == 2); from.x += 0.5; } catch (e) { out += `[${e}] `; } out += `${from.x} ${from.y + from.z}|`;
					}
					return out + log;
				} run(9);)", "run(9);" });
		});

		test("a_leaf_that_raises_over_a_vector_leaves_its_caller_the_vector", [this]() {
			agree({ R"(
				using math::vec3; float wrong(vec3 v, bool bad) { v.x += 1.0; if (bad) { throw `bad ${v}`; } return v.x; } float part(vec3 v, array<float>& xs, int i) { return v.x + xs[i]; }
				vec3 made(vec3 v, array<float>& xs, int i) { return vec3(v.y, v.x, xs[i]); }
				string run(int n) {
					string out = ""; array<float> xs = [0.5, 1.5]; vec3 to = vec3(1, 2, 3);
					for (int i = 0; i < n; ++i) { vec3 p = vec3(i, 0.5, 2.0) * 2.0; try { to = made(to, xs, i % 3); } catch (e) { out += `${e} `; } out += `${to.x} ${to.y} ${to.z} `; try { out += `${wrong(p, i % 3 == 2)} `; } catch (e) { out += `${e} ${p.x} `; } try { out += `${part(p, xs, i % 4)} `; } catch (e) { out += `${e} ${p.x + p.y} `; } }
					return out;
				} run(9);)", "run(9);" });
		});

		// the callee's new body runs from the next call on, in the frame that stands and in the one entered afterwards
		test("a_leaf_over_a_vector_declared_again_under_its_callers_loop", [this]() {
			for (const char* const now : {
				"float take(vec3 p) { p.x += 100.0; return p.x - p.y; } vec2 past(vec3 p, float s) { return vec2(p.y, p.x); }",
				"float take(vec3& p) { p.x += 1.0; return p.x; } vec2 past(vec3& p, float s) { p.y += 1.0; return vec2(p.x, p.y); }",
				"float take(const vec3& p) { return p.x * 3.0; } vec2 past(const vec3& p, float s) { return vec2(p.z, s); }",
				"int take(vec3 p) { return cast<int>(p.x) + 7; } vec3 past(vec3 p, float s) { return p * s; }",
				"float take(vec3 p) { throw 1; } vec2 past(vec3 p, float s) { if (s > 1.0) { throw 2; } return vec2(s, s); }" }) {
				all_run({ k_unit_file + "using math::vec2; using math::vec3; float take(vec3 p) { return p.x + p.y; } vec2 past(vec3 p, float s) { return vec2(p.x * s, p.y - s); } 0;", with(R"(
					using math::vec2; using math::vec3;
					string f(int n) {
						string out = ""; var w = 0;
						for (int i = 0; i < n; ++i) {
							vec3 p = vec3(i, 0.5, 2.0) * 2.0; try { w = past(p, 0.5); } catch (e) { out += `${e} `; } out += `${w} `;
							if (i == 2) { rerun("// a file\nusing math::vec2; using math::vec3; @N"); }
							if (i == 4) { rerun("// a file\nusing math::vec2; using math::vec3; float take(vec3 p) { return p.x + p.y; } vec2 past(vec3 p, float s) { return vec2(p.x * s, p.y - s); }"); }
							try { out += `${take(p)} `; } catch (e) { out += `${e} `; } try { out += `${past(p, 2.0)} ${past(p, 1.0)} `; } catch (e) { out += `${e} `; }
							out += `${p.x} ${p.y} ${p.x + p.y}|`;
						}
						return out;
					} f(3);)", "@N", now), "f(2);", "f(4);", "f(4);", "f(6);", "f(6);" });
			}
		});

		// a store of a vector's components, where the function's own code puts them: a field through the receiver, a T& and an element; one that cannot (an int32 a sum
		// leaves, a const or null receiver) is the statement's own words, and what they raise
		test("a_leaf_that_stores_a_vectors_components_is_copied", [this]() {
			for (const char* call : { "t.push(d)", "t.step(0.5)", "t.place(i, k)", "t.both(d, t.pos)", "shove(t, d)", "add(ps[k], d)", "add(t.pos, ps[k])", "t.walk(i, k)", "t.shade(0.25)" }) {
				const outcome ran = agree({with(R"(
					using math::vec3; using math::ivec2; using math::color;
					class Thing { vec3 pos = vec3(1, 2, 3); vec3 v = vec3(0.5, 0.25, 0.1); ivec2 cell = ivec2(4, 5); color c = color(0.1, 0.2, 0.3); float size = 1.0;
						void push(const vec3& by) { pos += by; } void step(float dt) { pos += v * dt; } void place(float x, float y) { pos = vec3(x, y, size); }
						void both(const vec3& a, const vec3& b) { v = a - b; } void walk(int x, int y) { cell += ivec2(x, y); } void shade(float k) { c = color(k, size, c.b); } }
					void shove(Thing& t, const vec3& by) { t.pos += by; }
					void add(vec3& to, const vec3& by) { to += by; }
					string run(Thing& t, int n) { array<vec3> ps = [vec3(1, 2, 3), vec3(4, 5, 6)]; vec3 d = vec3(0.1, 0.2, 0.3); for (int i = 0; i < n; ++i) { int k = i % 2; @C; if (i % 50 == 49) { d.x += 1.0; } } return `${ps} ${t.pos} ${t.v} ${t.cell} ${t.c}`; }
					Thing t; run(t, 100);
				)", "@C", call), "run(t, 200);"});
				check_true(ran.copied > 0, call);
			}
			agree({R"(using math::ivec2; class Thing { ivec2 cell = ivec2(4, 5); void walk(const ivec2& by) { cell += by; } }
				string run(Thing& t, ivec2 by, int n) { string s = ""; for (int i = 0; i < n; ++i) { try { t.walk(by); } catch (e) { s += `${i} ${e} `; } } return `${s}${t.cell}`; }
				Thing t; run(t, ivec2(1, 2), 100);)", "run(t, ivec2(1, 2147483000), 3);", "run(t, ivec2(1, 2), 100);"});
		});

		// leaves that begin with each kind of word that reads or skips the ones behind it, left now and then, so that their passes are counted
		test("a_leaf_answers_the_same_while_its_passes_are_counted", [this]() {
			agree({R"(
				class P { int x = 1; int y = 2; int bump(int by) { x += by; if (by % 9 == 8) { int t = 0; for (int j = 0; j < 2; ++j) { t += j; } return t; } return x; } }
				array<P> ps = [P(), P(), P()]; array<int> xs = [3, 1, 2]; array<float> fs = [0.5, 1.5]; string word = "abc"; int calls = 0; var any = 1;
				int slow(int i) { int t = 0; for (int j = 0; j < 3; ++j) { t += i + j; } return t; }
				int branch(int i, int k) { if (i % k != 0) { return i; } int t = 0; for (int j = 0; j < 2; ++j) { t += j; } return t; }
				int below(int i) { if (i < 0) { return 0; } if (i > 7) { return slow(i); } return i; }
				int named(int i, int k) { int v = xs[i % 3]; if (i % k == 0) { return slow(v); } return v; }
				int lent(const array<int>& a, int i, int k) { int v = a[i]; if (k % 11 == 10) { return slow(v); } return v; }
				int bound(int i, int k) { P& p = ps[i]; if (k % 5 == 4) { return slow(p.x); } p.y += 1; return p.y; }
				int sized(const array<int>& a, int k) { if (a.size() > 3 || k % 7 == 6) { return slow(k); } return a.size(); }
				void puts(int i, int v) { xs[i] = v; if (v % 6 == 5) { calls += slow(v); } }
				int counted(int k) { ++calls; if (k % 4 == 3) { return slow(k); } return calls; }
				int cond(int k) { if (any) { return k; } return slow(k); }
				void nothing(int i) { }
				class Box { array<int> own = [5, 6, 7]; int at = 1; int n = 0; P held;
					int get(int i, int k) { int v = own[i]; if (k % 13 == 12) { return slow(v); } return v; }
					int mine(int k) { int v = own[at]; if (k % 3 == 2) { return slow(v); } return v; }
					int step(int k) { ++n; if (k % 10 == 9) { return slow(n); } return n; }
					int many() { return own.size(); }
					int run(int m) { int t = 0; for (int i = 0; i < m; ++i) { t = (t * 7 + get(i % 3, i) + mine(i) + step(i) + many() + held.bump(i)) % 1000003; } return t; } }
				int run(int m, int k) {
					int t = 0; Box b; array<int> mine = [4, 5, 6];
					for (int i = 0; i < m; ++i) {
						if (i % 50 == 49) { any = any ? 0 : 1; }
						t = (t * 5 + branch(i, k) + below(i % 9) + named(i, k) + lent(mine, i % 3, i) + bound(i % 3, i) + sized(mine, i) + counted(i) + cond(i) + ps[i % 3].bump(i) + b.get(i % 3, i)) % 1000003;
						puts(i % 3, i); nothing(i);
						try { t += lent(mine, i % 200 == 199 ? 3 : 0, i); } catch (e) { t += 17; }
					}
					return t + b.run(m);
				}
				Box warm; slow(1); branch(1, 2); warm.held.bump(1);   // a body with a loop comes in once it ran
				`${run(700, 1)} ${run(700, 2)} ${run(700, 9)} ${run(700, 100)} ${xs} ${calls} ${ps[0].x} ${ps[2].y}`;
			)"});
		});

		// an insert ahead of an element takes the element's place from the reference that names it: the leaf's call binds what the array left it
		test("a_leaf_left_for_its_call_binds_an_element_an_insert_moved", [this]() {
			agree({R"(
				class Q { string n = "q"; int v = 0; void add(int x) { v += x; } }
				array<Q> b = []; array<string> words = [];
				void fill() { b = []; for (int i = 1; i <= 3; ++i) { Q q; q.v = i; b.push(q); } words = ["a", "b"]; }
				int put(int op) { if (op == 0) { Q q; q.v = 90; b.insert(0, q); words.insert(0, "new"); } return 7; }
				int two(Q& p, int x) { p.v += 1000; return p.v + x; }
				int text(string& p, int x) { p += "!"; return p.size() + x; }
				int ahead(Q& p, int x) { b.insert(0, Q()); p.v += x; return p.v; }
				int sum(int a, int c) { return a * 10 + c; }
				string all() { string s = ""; for (const Q& q : b) { s += `${q.v} `; } return s + `${words}\n`; }
				string named() { fill(); auto& t = b[0]; int x = put(6); int y = put(0); return `${two(t, sum(x, y))} ` + all(); }
				string typed() { fill(); Q& t = b[1]; int y = put(0); return `${two(t, sum(1, y))} ${two(t, y)} ` + all(); }
				string late() { fill(); return `${two(b[0], sum(1, put(0)))} ` + all(); }
				string word() { fill(); string& t = words[1]; int y = put(0); return `${text(t, sum(1, y))} ` + all(); }
				string inside() { fill(); auto& t = b[1]; return `${ahead(t, sum(1, 2))} ${ahead(b[0], 5)} ` + all(); }
				string s = ""; for (int k = 0; k < 6; ++k) { s += named() + typed() + late() + word() + inside(); } s;
			)"});
		});

		// `T& r = c[i]` and its read are one step: the words behind it are the copy's too, in a caller that takes in the caller
		test("what_stands_behind_a_bound_element_runs_however_deep_it_is_copied", [this]() {
			agree({R"(
				class P { int v = 0; int bump(int by) { v += by; return v; } }
				array<int> c = [1, 2, 3]; array<string> t = ["a", "b"]; array<P> ps = [P(), P()]; const array<int> fixed = [4, 5]; int seen = 0;
				void raises() { throw "deep"; }
				void thrown(int a) { if (a > 0) { auto& r = c[1]; throw `x${a}`; } }
				void typed(int a) { if (a > 0) { int& r = c[1]; throw "typed"; } }
				void outside(int a) { if (a > 0) { auto& r = c[1]; int z = c[7]; } }
				void called(int a) { if (a > 0) { auto& r = t[1]; raises(); } }
				void refused(int a) { if (a > 0) { const auto& r = c[1]; var q = fixed; q.push(a); seen += q.size(); throw "size"; } }
				void stores(int a) { if (a > 0) { auto& r = c[1]; r += a; seen += r; } }
				void text(int a) { if (a > 0) { auto& r = t[0]; r += "!"; seen += r.size(); } }
				void object(int a) { if (a > 0) { auto& r = ps[1]; seen += r.bump(a); } }
				int given(int a) { if (a > 0) { auto& r = c[2]; return r * 10 + a; } return -1; }
				void both(int a) { if (a > 0) { auto& r = c[0]; auto& s = c[1]; r = s + a; throw `both ${r}`; } }
				string log = "";
			)", R"(
				void thrown1(int a) { thrown(a); } void thrown2(int a) { thrown1(a); ++seen; } void typed1(int a) { typed(a); } void outside1(int a) { outside(a); } void outside2(int a) { outside1(a); }
				void called1(int a) { called(a); } void refused1(int a) { refused(a); } void stores1(int a) { stores(a); } void stores2(int a) { stores1(a); } void text1(int a) { text(a); }
				void object1(int a) { object(a); } int given1(int a) { return given(a) + 1; } int given2(int a) { return given1(a) + 1; } void both1(int a) { both(a); } void both2(int a) { both1(a); }
				void run() {
					for (int i = 0; i < 6; ++i) {
						try { thrown1(i); log += "- "; } catch (e) { log += `${e} `; }
						try { thrown2(i); log += "- "; } catch (e) { log += `${e} `; }
						try { typed1(i); log += "- "; } catch (e) { log += `${e} `; }
						try { outside1(i); log += "- "; } catch (e) { log += `${e} `; }
						try { outside2(i); log += "- "; } catch (e) { log += `${e} `; }
						try { called1(i); log += "- "; } catch (e) { log += `${e} `; }
						try { refused1(i); log += "- "; } catch (e) { log += `${e} `; }
						stores1(i); stores2(i); text1(i); object1(i); log += `${given1(i)} ${given2(i)} `;
						try { both1(i); log += "- "; } catch (e) { log += `${e} `; }
						try { both2(i); log += "- "; } catch (e) { log += `${e} `; }
						log += `${seen} ${c} ${t} ${ps[1].v}\n`;
					}
				}
			)", "run(); log", "log = \"\"; run(); log"});
		});

		// nothing of a pass that stays is counted before the 64th exit, and a leaf a quarter of whose passes leave is a call again
		test("a_declaration_names_the_element_its_leaf_returns", [this]() {
			agree({R"(
				class Cell { float v = 0.0; string s = ""; Cell(float a, string b) { v = a; s = b; } }
				class Board {
					array<array<Cell>> rows; array<Cell> first; array<Cell> second; map<string, Cell> named; array<float> nums = [0.5, 1.5, 2.5]; array<string> texts = ["a", "b"];
					Board() {
						for (int r = 0; r < 3; ++r) {
							array<Cell> row;
							for (int c = 0; c < 3; ++c) { row.push(Cell(r * 10.0 + c, "x")); }
							rows.push(row);
							first.push(Cell(r + 0.25, "f"));
							second.push(Cell(r + 0.75, "s"));
							named["n" + to_string(r)] = Cell(r * 7.0, "n");
						}
					}
					Cell& at(int r, int c) { return rows[r][c]; }
					Cell& seen(int r, int c) { return rows[(r + 1) % 3][c]; }
					Cell& either(int i) { if (i % 3 == 0) { return first[i % 2]; } return second[i % 2]; }
					Cell& by_name(string n) { return named[n]; }
					float& num(int i) { return nums[i]; }
					string& text(int i) { return texts[i]; }
					Cell& through(int r, int c) { return at(r, c); }
					Cell& grows(int i) { if (i % 4 == 1) { first.insert(0, Cell(i * 1.0, "+")); } return first[i % 2]; }
					float peek(int r, int c) { if (r > 7) { return 0.0; } Cell& x = at(r, c); x.v += 0.5; return x.v; }
				}
				class Flipped : Board { Cell& at(int r, int c) override { return rows[c][r]; } }
				Cell& cell_of(Board& b, int r, int c) { return b.rows[r][c]; }
				Cell& row_of(array<Cell>& row, int c) { return row[c]; }
				shared_ptr<Board> fresh() { return make_shared<Board>(); }
				Cell& held(shared_ptr<Board> b, int i) { return b.first[i]; }
				string log = "";
				Board b;
				Flipped f;
			)", R"(
				void run(Board& on) {
					for (int i = 0; i < 9; ++i) {
						Cell& a = on.at(i % 3, (i / 3) % 3);
						const Cell& c = on.seen(i % 3, 1);
						Cell& e = on.either(i);
						Cell& n = on.by_name("n" + to_string(i % 3));
						float& x = on.num(i % 3);
						string& t = on.text(i % 2);
						auto& w = on.through(1, i % 3);
						Cell& g = on.grows(i);
						Cell& o = cell_of(on, 2, i % 3);
						Cell& r = row_of(on.rows[i % 3], 0);
						a.v += 1.0; e.v += 100.0; n.s += "!"; x += 1.0; t += "."; w.s += "w"; g.v -= 1.0; o.v = o.v + 2.0; r.s += "r";
						log += `${a.v} ${c.v} ${e.v} ${n.s} ${x} ${t} ${w.s} ${g.v}${g.s} ${o.v} ${r.s} ${on.peek(i % 3, 2)}\n`;
					}
				}
				void removed(Board& on) {
					for (int i = 0; i < 6; ++i) {
						try {
							Cell& a = on.either(i);
							if (i == 2) { on.second.clear(); }
							if (i == 4) { on.second.push(Cell(8.0, "z")); }
							log += `${a.v} `;
							a.v += 1.0;
						} catch (e) { log += `${e} `; }
					}
					try { for (int i = 1; i < 5; ++i) { Cell& a = on.at(i, 0); log += `${a.v} `; } } catch (e) { log += `${e} `; }
				}
				void loops(Board& on) {
					for (auto& row : on.rows) {
						Cell& a = on.at(1, 1);
						for (int k = 0; k < 2; ++k) { a.v += k; }
						for (int k = 0; k < 2; ++k) { Cell& z = row_of(row, k); while (z.v < 5.0) { z.v += 2.0; } log += `${z.v} `; }
					}
					log += `${on.rows[1][1].v} `;
				}
				void ends() {
					for (int i = 0; i < 3; ++i) {
						try { Cell& a = fresh()->at(i, 0); log += "bound "; log += `${a.v} `; } catch (e) { log += `${e} `; }
						try { Cell& a = held(fresh(), i); log += "bound "; log += `${a.v} `; } catch (e) { log += `${e} `; }
					}
				}
			)", "run(b); log", "log = \"\"; run(f); log", "log = \"\"; removed(b); log", "log = \"\"; loops(f); log", "log = \"\"; ends(); log", "log = \"\"; run(f); run(f); log"});
			const outcome ran = agree({R"(
				class Cell { float v = 0.0; string s = ""; }
				class Board { array<array<Cell>> rows = [[Cell(), Cell()], [Cell(), Cell()]]; Cell& at(int r, int c) { return rows[r][c]; } }
				float run(Board& on, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { Cell& c = on.at(i & 1, (i >> 1) & 1); c.v += 1.0; s += c.v; } return s; }
				Board b; run(b, 500);
			)", "run(b, 2000)"});
			check_true(ran.copied > 0 && ran.exits < 40, std::to_string(ran.exits) + " exits");
		});

		test("a_leaf_that_many_passes_leave_is_a_call_again", [this]() {
			for (const auto [k, most, back] : { std::tuple{ 1, 200ull, 1ull }, std::tuple{ 2, 300ull, 1ull }, std::tuple{ 100, 210ull, 0ull } }) {
				auto e = make_default_engine();
				access::register_vm(*e, true);
				access::register_loops(*e, access::loops::never);
				jai::stdlib::register_all(*e);
				e->execute("int some(int i, int k) { if (i % k != 0) { return 1; } int t = 0; for (int j = 0; j < 3; ++j) { t += j; } return t; } int go(int n, int k) { int s = 0; for (int i = 0; i < n; ++i) { s += some(i, k); } return s; } some(1, 2);");   // a body with a loop comes in once it ran
				check_eq(int64_t{20000 + 2 * (20000 / k)}, e->execute("go(20000, " + std::to_string(k) + ")").as_int());
				const cell_counters counted = access::cells_counters(*e);
				check_true(counted.leaf_exits >= 64 && counted.leaf_exits <= most, std::to_string(k) + ": " + std::to_string(counted.leaf_exits));
				check_eq(back, counted.leaves_given_back);
			}
		});

		// a worker's array of an outside one's objects is its own, and fills an element at its first read
		test("a_leaf_in_a_parallel_body_stays_over_elements_no_read_got_to", [this]() {
			for (const size_t workers : { size_t{1}, size_t{8} }) {
				auto e = make_default_engine();
				access::register_vm(*e, true);
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				const std::string sums = e->execute(R"(
					class Spot { float height = 0.0; }
					class Row { array<Spot> spots; Row(int j) { for (int i = 0; i < 4; ++i) { spots.push(Spot()); spots.back().height = i + j * 10.0; } } }
					class Land { array<Row> rows; Land() { for (int j = 0; j < 512; ++j) { rows.push(Row(j)); } parallel_for (Row& row : rows) { row.spots[3].height += 0.0; } } Spot& at(int i, int j) { return rows[j & 511].spots[i & 3]; } }
					Land land; array<string> told = ["", "", "", "", "", "", "", ""];
					parallel_for (string& line : told) {
						float sum = 0.0; int same = 0;
						for (int j = 0; j < 2048; ++j) {
							sum += land.at(j, j).height;
							const Row& row = land.rows[j & 511];
							if (row.spots[j & 3].height == land.at(j, j).height && row.spots.size() == 4) { ++same; }
						}
						line = `${sum} ${same}`;
					}
					int kept = 0; for (int j = 0; j < 2048; ++j) { if (land.at(j, j).height == (j & 3) + (j & 511) * 10.0) { ++kept; } }
					string all = `${kept}`; for (auto& line : told) { all += "|" + line; }
					all
				)").as_string();
				std::string expected = "2048";
				for (int line = 0; line < 8; ++line) { expected += "|5235712.0 2048"; }
				check_eq(expected, sums, std::to_string(workers) + " workers");
				const cell_counters counted = access::cells_counters(*e);
				check_true(counted.leaf_exits < 40 * workers && !counted.leaves_given_back,
				           std::to_string(workers) + " workers: " + std::to_string(counted.leaf_exits) + " exits, " + std::to_string(counted.leaves_given_back) + " given back");
			}
		});

		// a host that keeps calling a program: old code is freed between two calls, and what the program's functions took in stays in them
		test("a_leaf_stays_where_old_code_is_freed_between_two_calls", [this]() {
			auto e = make_default_engine();
			access::register_vm(*e, true);
			access::register_loops(*e, access::loops::never);
			jai::stdlib::register_all(*e);
			e->execute(R"(
				int some(int i) { if (i % 100 != 0) { return 1; } int t = 0; for (int j = 0; j < 3; ++j) { t += j; } return t; }
				class Box { int by = 1; int some(int i) { if (i % 100 != 0) { return by; } int t = 0; for (int j = 0; j < 3; ++j) { t += j; } return t; } }
				int free_ones(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += some(i); } return s; }
				int methods(int n) { Box b; int s = 0; for (int i = 0; i < n; ++i) { s += b.some(i); } return s; }
				Box warm; some(0); warm.some(0);
			)");
			for (const char* run : { "free_ones(20000)", "methods(20000)" }) {
				check_eq(int64_t{20400}, e->execute(run).as_int());
				const auto first = access::cells_counters(*e).leaf_exits;
				check_true(first >= 150, std::string(run) + ": " + std::to_string(first));
				for (int i = 0; i < 150; ++i) {
					const std::string name = "once_" + std::to_string(run[0]) + "_" + std::to_string(i);
					e->execute("int " + name + "(int a) { return a; } " + name + "(1);");
				}
				check_eq(int64_t{20400}, e->execute(run).as_int());
				check_true(access::cells_counters(*e).leaf_exits >= first + 150, std::string(run) + " again: " + std::to_string(access::cells_counters(*e).leaf_exits));
			}
		});

		// another function takes the leaf in as it is, not as its count has it
		test("a_leaf_whose_passes_are_counted_is_taken_in_whole", [this]() {
			auto e = make_default_engine();
			access::register_vm(*e, true);
			access::register_loops(*e, access::loops::never);
			jai::stdlib::register_all(*e);
			e->execute("int inner(int i) { if (i >= 0) { return i * 2; } int t = 0; for (int j = 0; j < 3; ++j) { t += j; } return t; } int mid(int i) { return inner(i) + 1; } int outer(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += mid(i); } return s; } inner(1);");
			for (int i = 1; i <= 64; ++i) { check_eq(int64_t{4}, e->execute("mid(-" + std::to_string(i) + ")").as_int()); }
			check_eq(int64_t{7}, e->execute("mid(3)").as_int());
			check_eq(int64_t{1000000}, e->execute("outer(1000)").as_int());
			check_eq(64ull, access::cells_counters(*e).leaf_exits, "none of outer's passes leaves");
			for (int i = 1; i <= 129; ++i) { check_eq(int64_t{4}, e->execute("mid(-1 - " + std::to_string(i) + ")").as_int()); }
			check_eq(1ull, access::cells_counters(*e).leaves_given_back, "mid's own is counted again at twice the exits");
			check_eq(int64_t{1000000}, e->execute("outer(1000)").as_int());
		});

		// `G.tiles[idx(x, y)]`: what G.tiles names once idx ran, whether idx's words are copied, left on the way or called. A copied body that stores nothing
		// leaves the receiver as it was read, any other finds it again
		test("a_receiver_ahead_of_a_leaf_is_what_it_names_once_the_leaf_ran", [this]() {
			const std::string program = k_receivers + R"(
				string once(int x, int y) {
					string s = "";
					try { s += `${G.tiles[@F(x, y)]} `; } catch (e) { s += `<${e}> `; }
					try { s += `${G.tiles[@F(x, y)] + G.tiles[@F(x, 0)] * 2} `; } catch (e) { s += `<${e}> `; }
					try { G.tiles[@F(x, y)] = 7 + x; s += `${G.tiles[idx(x, y)]} `; } catch (e) { s += `<${e}> `; }
					try { G.tiles[@F(x, y)] += @F(x, 0); s += `${G.tiles[idx(x, y)]} `; } catch (e) { s += `<${e}> `; }
					try { G.tiles.push(@F(x, y)); s += `${G.tiles.size()} ${G.tiles.back()} `; } catch (e) { s += `<${e}> `; }
					try { s += `${G.kept[@F(x, y)].walk(@F(x, 0))} `; } catch (e) { s += `<${e}> `; }
					try { s += `${G.name[@F(x, 1)]} ${G.named.get("k", @F(x, y))} `; } catch (e) { s += `<${e}> `; }
					try { s += `${pick(G.tiles[@F(x, y)], G.tiles[@F(@F(x, 0), 1)])} `; } catch (e) { s += `<${e}> `; }
					return s + `${log}${calls};`;
				}
				string rows(int n) {
					string s = "";
					for (int i = 0; i < n; ++i) { calls = 0; G = fresh(i); other = fresh(i + 40); last = G.kept[7]; log = ""; string row = once(i % 4, 1); if (i + 4 >= n) { s += row; } }
					G = null; return s;
				}
				rows(24) + once(1, 1);
			)";
			for (const char* holder : { "var", "shared_ptr<Map>" }) {
				for (const char* callee : { "idx", "wide", "branch", "counts", "swaps", "moves", "sets", "drops", "uses", "empties", "turns", "fails" }) { agree({ with(with(program, "@D", holder), "@F", callee) }); }
			}
		});

		// ... and where another unit, or a file run again while an argument is evaluated, declares a callee that replaces G, or takes that back
		test("a_receiver_ahead_of_a_leaf_that_is_declared_again", [this]() {
			const std::string program = k_receivers + R"(
				int again(int x) { if (x == 3) { rerun(text); } return x; }
				string text = "int idx(int x, int y) { return y * 4 + x; }";
				int plain(int x, int y) { return G.tiles[idx(x, y)]; }
				int asked(int x, int y) { return G.tiles[idx(again(x), y)]; }
				string run(int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) { G = fresh(i); other = fresh(i + 1000); s += plain(i % 4, 1); G = fresh(i); s += asked(i % 4, 1) * 3; }
					return `${s}`;
				}
				run(40);
			)";
			const std::string swaps = "int idx(int x, int y) { G = other; return y * 4 + x; }", plain = "int idx(int x, int y) { return y * 4 + x; }";
			for (const char* holder : { "var", "shared_ptr<Map>" }) {
				agree({ with(program, "@D", holder), swaps + " run(40);", plain + " run(40);", "text = \"" + swaps + "\"; run(3);", "run(4);", plain + " run(40);", "run(40);" });
			}
		});

		// the receiver's own word stands behind the copied words in a body whose callee stores nothing, and ahead of any other's; `moves` leaves its store to
		// the function, and the way out keeps the receiver
		test("a_leaf_that_stores_nothing_leaves_the_receiver_ahead_of_it_alone", [this]() {
			const auto kept_ahead = [this](const std::string& callee) {
				auto e = make_default_engine();
				access::register_vm(*e, true);
				access::register_loops(*e, access::loops::never);
				jai::stdlib::register_all(*e);
				std::string listing;
				e->disassembly_sink([&](const std::string& a_text, const std::string&) { if (a_text.starts_with("== reg at")) { listing = a_text; } });
				e->execute(with(k_receivers, "@D", "var") + "int at(int x, int y) { return G.tiles[" + callee + "(x, y)]; } G = fresh(0); other = fresh(1); last = null; int s = 0; for (int i = 0; i < 200; ++i) { s += " + callee + "(i % 3, 1) + at(i % 3, 1); }");
				const size_t keeps = listing.find(" receiver @"), takes = listing.find("CAPTURE_ARG ");
				check_true(keeps != std::string::npos && takes != std::string::npos, callee + ": " + listing);
				return keeps < takes;
			};
			for (const char* callee : { "idx", "wide", "branch", "moves", "turns" }) { check_false(kept_ahead(callee), callee); }
			for (const char* callee : { "counts", "swaps", "sets" }) { check_true(kept_ahead(callee), callee); }
		});

		// what a copied body is handed stands above its caller's own operands' first register: a read of it lets nothing go
		test("a_copied_body_keeps_what_it_was_handed_between_its_reads", [this]() {
			agree({R"(
				string L = "";
				class R {
					int v = 0; function<void(int)> g; R(int i) { v = i; } ~R() { L += `~${v}`; }
					void change(int x) { if (g) { g(x); } }
					bool operator<(const R& o) { int x = o.v; change(x); L += `(${x}:${o.v})`; return x > 0; }
					int plus(const R& o) { int x = o.v; L += `[${o.v}]`; return x + o.v; }
				}
				class F { R b = R(7); array<int> held = [1, 2, 3]; map<string, int> ages = {"a": 1}; } F f;
				int twice(const array<int>& a, const map<string, int>& m, int i) { int x = a[i]; x += m["a"]; return x + a[i] + m["a"]; }
				string work() {
					R a = R(0); int n = 0; a.g = [&](int x) { f.b = R(x + 1); };
					for (int i = 0; i < 9; ++i) { try { if (a < f.b) { n += a.plus(f.b) + twice(f.held, f.ages, i % 4); } } catch (e) { L += `!${e} `; } }
					return L + `${n}`;
				}
				work();
			)"}, 200);
		});

		test("a_call_as_deep_as_the_limit_allows_raises_the_same", [this]() {
			agree({R"(
				array<string> names = ["a"];
				int leaf(int i) { if (i < 0) { return 1; } string s = names[0] + "b"; return s.size(); }
				int down(int n) { if (n == 0) { return leaf(0); } return down(n - 1) + leaf(n); }
				string out = "";
				for (int n = 0; n < 400; n += 57) { try { out += `${down(n)} `; } catch (e) { out += `[${e}] `; } }
				out;
			)"}, 200);
		});
	}

private:
	struct way {
		int loops;            // -2: the interpreter, -1: the shipped VM, else registers, their loops run that way
		uint32_t cutoff = 60;
		uint32_t every = 0;   // every nth copied word is left to its function
	};
	struct outcome {
		std::vector<std::string> answers;     // each step's value or error
		unsigned long long copied = 0, exits = 0;
	};

	static outcome run(const std::vector<std::string>& a_steps, const way& a_way, int a_depth) {
		auto e = make_default_engine();
		if (a_way.loops == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way.loops >= 0) {
			access::register_vm(*e, true);
			access::register_loops(*e, static_cast<access::loops>(a_way.loops));
			access::leaf_exit_every(*e, a_way.every);
			e->inline_word_cutoff(a_way.cutoff);
		}
		if (a_depth) { e->max_call_depth(a_way.loops == -2 ? backend_type::interpreter : backend_type::vm, a_depth); }
		jai::stdlib::register_all(*e);
		e->disable(jai::permissions::filesystem);
		const auto run_step = [host = e.get()](const std::string& a_text) { return a_text.starts_with(k_unit_file) ? host->execute_file_source("D:/virtual/leaves/unit.jai", a_text) : host->execute(a_text); };
		e->add_function("rerun", [run_step](const std::string& a_text) { run_step(a_text); });
		outcome result;
		for (const std::string& step : a_steps) {
			try { result.answers.push_back(run_step(step).to_string()); }
			catch (const std::exception& error) { result.answers.push_back(std::string("raised: ") + error.what()); }
		}
		if (a_way.loops >= -1) {
			const cell_counters counted = access::cells_counters(*e);
			result.copied = counted.copied_words;
			result.exits = counted.leaf_exits;
		}
		return result;
	}

	// the same answers on the interpreter, the shipped VM and in registers, whatever is taken in and wherever a leaf is left; what the default did
	// with every loop kept in registers
	outcome agree(const std::vector<std::string>& a_steps, int a_depth = 0) {
		const int never = static_cast<int>(access::loops::never), at_once = static_cast<int>(access::loops::at_once), hot = static_cast<int>(access::loops::when_hot);
		const outcome expected = run(a_steps, { -2 }, a_depth);
		check_true(!expected.answers[0].starts_with("raised"), expected.answers[0]);
		outcome result;
		const std::vector<way> ways{ { never }, { -1 }, { at_once }, { hot }, { never, 0 }, { never, 5 }, { never, 1000000 }, { never, 1000000, 1 }, { never, 1000000, 2 }, { never, 1000000, 3 },
		                             { never, 1000000, 5 }, { never, 1000000, 7 }, { at_once, 1000000, 3 }, { hot, 1000000, 11 } };
		for (size_t w = 0; w < ways.size(); ++w) {
			outcome ran = run(a_steps, ways[w], a_depth);
			for (size_t i = 0; i < a_steps.size(); ++i) {
				check_eq(expected.answers[i], ran.answers[i], "loops " + std::to_string(ways[w].loops) + ", cutoff " + std::to_string(ways[w].cutoff) + ", every " + std::to_string(ways[w].every) + ", step " + std::to_string(i) + ": " + a_steps[i]);
			}
			if (ways[w].cutoff == 0) { check_eq(0ull, ran.copied, "a cutoff of 0 takes nothing in"); }
			if (w == 0) { result = std::move(ran); }
		}
		return result;
	}

	// agree(), where a step that raised would leave the ones behind it testing nothing
	void all_run(const std::vector<std::string>& a_steps) {
		const outcome ran = agree(a_steps);
		for (size_t i = 0; i < a_steps.size(); ++i) { check_true(!ran.answers[i].starts_with("raised"), "step " + std::to_string(i) + ": " + ran.answers[i]); }
	}

	static std::string with(std::string a_text, const std::string& a_mark, const std::string& a_words) {
		for (size_t at = a_text.find(a_mark); at != std::string::npos; at = a_text.find(a_mark, at + a_words.size())) { a_text.replace(at, a_mark.size(), a_words); }
		return a_text;
	}

	inline static const std::string k_receivers = R"(
		string log = "";
		class Tile { int id = 0; Tile(int i) { id = i; } ~Tile() { log += `~${id} `; } int walk(int by) { return id * 10 + by; } }
		class Map { int w = 4; array<int> tiles; array<shared_ptr<Tile>> kept; string name = "abcdefgh"; map<string, int> named; }
		@D G = null; var other = null; shared_ptr<Tile> last = null; int calls = 0;
		shared_ptr<Map> fresh(int from) { shared_ptr<Map> m = make_shared<Map>(); for (int i = 0; i < 16; ++i) { m.tiles.push(from + i); m.kept.push(make_shared<Tile>(from + i)); } m.named["k"] = from; return m; }
		int pick(int a, int b) { return a * 100 + b; }
		int idx(int x, int y) { return y * 4 + x; }
		int wide(int x, int y) { return y * G.w + x; }
		int branch(int x, int y) { int at = y * 4 + x; if (at > 15) { at = 15; } return at; }
		int counts(int x, int y) { ++calls; return y * 4 + x; }
		int swaps(int x, int y) { if (x == 3) { G = other; } return y * 4 + x; }
		int moves(int x, int y) { if (x == 3) { G.tiles = [90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105]; } return y * 4 + x; }
		int sets(int x, int y) { G.tiles[y * 4 + x] += 100; return y * 4 + x; }
		int drops(int x, int y) { if (x == 3) { last = null; G.kept[y * 4 + x] = null; } return y * 4 + x; }
		int uses(int x, int y) { shared_ptr<Map> m = G; log += `${m.use_count()}${m.kept[5].use_count()} `; return y * 4 + x; }
		int empties(int x, int y) { if (x == 3) { G = null; } return y * 4 + x; }
		int turns(int x, int y) { int t = 0; for (int i = 0; i < y; ++i) { t += 4; } return t + x; }
		int fails(int x, int y) { return 12 / (3 - x) + y; }
	)";
	inline static const std::string k_spaces = R"(
		float tap = 7.0;
		namespace geo {
			float unit = 2.0; array<float> cells = [1.0, 2.0, 3.0]; const float half = 0.5; string word = "ab";
			class P { float hp = 3.0; }
			P spot = P(); int calls = 0;
			float fu(float x) { return x * unit; }
			float ft(float x) { return x * tap; }
			float fa(int i) { return cells[i] + unit; }
			float fh(float x) { return x * half; }
			float fp(float x) { return spot.hp * x; }
			int fw(int x) { return word.size() + x; }
			void bump(float x) { unit += x; ++calls; }
			void put(int i, float x) { cells[i] = x; }
			float own(float x) { static float unit = 100.0; unit += 1.0; return unit + x; }
			class G { static float k = 0.5; float hp = 1.0; float m(float x) { return x * unit + hp; } static float s(float x) { return x * unit + k; } }
		}
		geo::G gg = geo::G();
	)";
	inline static const std::string k_unit_file = "// a file\n";   // a step that is the text of one file, loaded again each time
	inline static const std::string k_callers = R"(
		float fu(float x) { return x + 1000.0; }
		float only(float x) { return x + 7.0; }
		namespace geo {
			float unit = 2.0;
			float fu(float x) { return x * unit; }
			float ft(float x) { return x * 3.0; }
			function<float(float)> kept = fu;
			float two(float x) { return fu(x) + 1.0; }
			float own(float x) { return ::fu(x) + only(x); }
			float held(float x) { return kept(x); }
			float through(float x) { float s = 0.0; for (int i = 0; i < 3; ++i) { s += fu(x) + ft(x); } return s; }
			float later(float x) { auto f = [](float y) { return fu(y) + only(y); }; return f(x); }
			int sum(int n) { return n <= 0 ? 0 : n + sum(n - 1); }
			namespace deep { float two(float x) { return fu(x) + ft(x); } }
			class G { float two(float x) { return fu(x) + 1.0; } float mine(float x) { return ft(x) + only(x); } float ft(float x) { return x * 5.0; } static float three(float x) { return fu(x) + 2.0; } }
			class S : G { float two(float x) override { return fu(x) + ft(x); } }
		}
	)";
	inline static const std::string k_loud = "string log = \"\"; class Loud { int id = 0; Loud(int i) { id = i; } ~Loud() { log += `~${id} `; } }\n";
	inline static const std::string k_eye = R"(
		class Eye {
			int x = 3; int bias = 2; float half = 0.5; array<int> row = [4, 5, 6, 7];
			Eye(int at) { x = at; }
			int look(int k) { return k < x ? x - k + bias : k - x; }
			int cell(int i) { return row[i & 3] + x; }
			int twice(int i) { return look(i) * 2 + cell(i); }
			void move(int by) { x += by; bias = by & 3; }
			bool sees(int k, bool far) { if (far) { return true; } return look(k) < 4; }
		}
		array<Eye> eyes = [Eye(1), Eye(5), Eye(9)];
		Eye pick(int i) { return eyes[i % 3]; }
	)";
	inline static const std::string k_game = R"(
		array<int> W_W = [64, 64]; array<int> W_H = [64, 64]; array<int> W_OFF = [0, 4096]; array<int> TILES = []; array<int> REGROW = []; array<int> PIX = []; int TICK = 5;
		class Def { int after = -1; int station = 0; } array<Def> TILES_DEF = [Def(), Def(), Def()]; TILES_DEF[1].after = 2; TILES_DEF[2].station = 9;
		for (int i = 0; i < 8192; ++i) { TILES.push(i % 3); REGROW.push(i % 11); } for (int i = 0; i < 4096; ++i) { PIX.push(i / 3 % 64); }
		int tile_at(int w, int x, int y) { return 0; }
		int tile_now(int w, int x, int y) { if (x < 0 || y < 0 || x >= W_W[w] || y >= W_H[w]) { return tile_at(w, x, y); } int i = W_OFF[w] + y * W_W[w] + x; int t = TILES[i]; if (REGROW[i] > TICK) { int after = TILES_DEF[t].after; if (after >= 0) { return after; } } return t; }
		int station(int t) { return TILES_DEF[t].station; }
		class Field {
			array<array<int>> remaps = []; array<int> level = []; array<int> grid = []; int mw = 64;
			Field() { for (int k = 0; k < 25; ++k) { array<int> t = []; for (int i = 0; i < 64; ++i) { t.push(i % 9 == 0 ? -1 : i); } remaps.push(t); } for (int i = 0; i < 4096; ++i) { level.push(i % 5); grid.push(i % 4); } }
			int remapped(int tint, int lv, int p) { auto& table = remaps[tint * 5 + lv]; int m = table[p]; if (m >= 0) { return m; } int key = PIX[p]; table[p] = key; return key; }
			bool solid_at(int x, int y) { return grid[y * mw + x] > 0; }
	)";
};
}
using register_leaf_tests = jai::foundry::tests::register_leaf_tests;
FOUNDRY_REGISTER(register_leaf_tests)
