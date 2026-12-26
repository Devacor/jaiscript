// Loops inside loops of one body, in both forms of the VM: what they write, how they are left, what a reload under them changes
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace jai::foundry::tests {

class loop_region_tests : public suite {
public:
	loop_region_tests() : suite("Nested Loops") {}

	void forge_tests() override {
		test("what_a_loop_writes_is_read_after_it", [this]() {
			both(R"JAI(
				class P { int n = 0; float w = 0.5; string s = "p"; }
				string work(int rounds) {
					int total = 0; float mean = 0.0; bool odd = false; string text = ""; var loose = 1; array<int> xs = []; P p; map<string, int> seen = {};
					for (int r = 0; r < rounds; ++r) {
						function<int()> kept = () => 1;
						for (int i = 0; i < 9; ++i) {
							total = total + i * r; mean = mean * 0.5 + i; odd = !odd; p.n = p.n + 1; p.w = p.w + 0.25; loose = loose + 1;
							xs.push(i);
						}
						for (int i = 0; i < 3; ++i) { text += `${i}`; }
						loose = loose * 0.5;
						seen[`k${r}`] = xs.size() + kept();
					}
					return `${total} ${mean:.3f} ${odd} ${text} ${p.n} ${p.w} ${loose} ${xs.size()} ${seen["k1"]}`;
				}
				work(4);
			)JAI", "216 14.035 false 012012012012 36 9.5 8.5 36 19");
		});

		test("a_loop_is_left_by_break_continue_and_return", [this]() {
			both(R"JAI(
				int work(int n, int stop) {
					int t = 0;
					for (int r = 0; r < n; ++r) {
						function<int()> kept = () => 1;
						int i = 0;
						while (true) { i = i + 1; if (i % 3 == 0) { continue; } t = t + i; if (i > 10) { break; } }
						for (int j = 0; j < 20; ++j) { if (j * r == stop) { return t * 1000 + j; } t = t + kept(); }
					}
					return -t;
				}
				`${work(3, 5)} ${work(3, 7)} ${work(4, 1000)} ${work(6, 40)}`;
			)JAI", "121005 123007 -272 330010");
		});

		test("a_raise_in_a_loop_names_its_line_and_its_callers", [this]() {
			both(R"JAI(int at(array<int>& xs, int i) { return xs[i]; }
int work(array<int>& xs, int n) {
	int t = 0;
	for (int r = 0; r < 2; ++r) {
		function<int()> kept = () => 1;
		for (int i = 0; i < n; ++i) {
			t = t + xs[i];
		}
		for (int i = 0; i < n; ++i) { t = t + at(xs, i) / (6 - i); }
	}
	return t;
}
string tried(int n) {
	array<int> xs = [1, 2, 3, 4, 5, 6, 7];
	try { return `${work(xs, n)}`; } catch (e) { return `${e} @${e.line}`; }
}
tried(6) + " | " + tried(7) + " | " + tried(8);)JAI", "60 | Division by zero @9 | Array index 7 out of bounds for array of size 7 @7");
			both(R"JAI(int leaf(array<int>& xs, int i) { return xs[i * 2]; }
int work(array<int>& xs, int n) {
	int t = 0;
	for (int r = 0; r < 2; ++r) {
		function<int()> kept = () => 1;
		for (int i = 0; i < n; ++i) {
			t = t + leaf(xs, i);
		}
	}
	return t;
}
array<int> xs = [1, 2, 3];
work(xs, 5);)JAI", "", true);
		});

		test("objects_die_where_the_loop_and_the_function_leave_them", [this]() {
			both(R"JAI(
				string LOG = "";
				class D { string n = ""; D(string a) { n = a; } ~D() { LOG += `~${n} `; } }
				int work(int leave) {
					D outer("o");
					for (int r = 0; r < 2; ++r) {
						function<int()> kept = () => 1;
						D round(`r${r}`);
						for (int i = 0; i < 4; ++i) {
							D inner(`i${i}`);
							if (i == leave) { return i; }
							if (i == 2) { break; }
						}
						int t = 0;
						for (int i = 0; i < 40; ++i) { if (t + i * r == leave * 10) { return t; } t = t + i % 3; }
						LOG += "| ";
					}
					return -1;
				}
				work(9); LOG += "/ "; work(1); LOG += "/ "; LOG += `${work(3)} `;
				LOG;
			)JAI", "~i0 ~i1 ~i2 | ~r0 ~i0 ~i1 ~i2 | ~r1 ~o / ~i0 ~i1 ~r0 ~o / ~i0 ~i1 ~i2 ~r0 ~o 30 ");
		});

		// the first bump boxes the local where the loop stands: the frame that comes back reads it behind its box
		test("a_local_a_loop_binds_by_reference_is_shared_after_it", [this]() {
			both(R"JAI(
				void bump(int& x, int by) { x = x + by; }
				int work(int n) {
					int total = 0; int other = 5;
					for (int r = 0; r < n; ++r) {
						function<int()> kept = () => 1;
						for (int i = 0; i < 6; ++i) { other = other + i; if (i % 2 == 1) { bump(total, i); } }
						total = total + other;
						int& alias = total;
						for (int i = 0; i < 6; ++i) { alias = alias + kept(); }
					}
					return total * 10 + other % 10;
				}
				work(3);
			)JAI", "1500");
		});

		test("what_a_loop_calls_may_be_declared_again_while_it_runs", [this]() {
			both(R"JAI(
				int leaf(int x) { return x + 1; }
				const int STEP = 2;
				var LOOSE = 10;
				int work(int n, int at) {
					int t = 0;
					for (int r = 0; r < 3; ++r) {
						function<int()> kept = () => 1;
						for (int i = 0; i < n; ++i) {
							if (r == 1 && i == at) { exec("int leaf(int x) { return x + 100; }"); LOOSE = 0.5; }
							t = t + leaf(i) * STEP;
						}
						for (int i = 0; i < n; ++i) { t = t + leaf(i); }
						LOOSE = LOOSE + kept();
					}
					return t;
				}
				`${work(5, 2)} ${LOOSE} ${work(5, 9)}`;
			)JAI", "2709 2.5 4590");
		});

		// what a loop found for a class goes with the class's layout: a field moves, a method becomes a field, a static takes a name
		test("a_class_declared_again_between_and_inside_a_loops_runs", [this]() {
			both(R"JAI(
				class K { int a = 1; int b = 2; int m() { return a + b; } static int s = 7; }
				K held;
				int work(K& k, int n, int at, string change) {
					int t = 0;
					for (int r = 0; r < 2; ++r) {
						function<int()> kept = () => 1;
						for (int i = 0; i < n; ++i) {
							if (r == 0 && i == at) { exec(change); }
							t = t * 3 % 100003 + k.a + k.b * 10;
						}
						for (int i = 0; i < 3; ++i) { t = t + k.m() * 100 + K::s; }
						for (int i = 0; i < n; ++i) { t = (t * 5 + k.a * i + k.b) % 100003; }
						t = t + kept();
					}
					return t;
				}
				string out = `${work(held, 40, 99, "")}`;
				out += ` ${work(held, 40, 11, "class K { int pad = 5; int b = 2; int a = 1; int m() { return a - b; } static int s = 9; }")}`;
				out += ` ${work(held, 40, 99, "")}`;
				out += ` ${work(held, 40, 0, "class K { int a = 4; int b = 3; int m() { return a * b; } static int s = 1; }")} ${work(held, 40, 99, "")}`;
				out;
			)JAI", "");
		});

		test("a_static_local_of_a_loop_is_one_whatever_form_ran_it", [this]() {
			both(R"JAI(
				int work(int n) {
					int t = 0;
					for (int r = 0; r < 2; ++r) {
						function<int()> kept = () => 1;
						for (int i = 0; i < n; ++i) { static int seen = 0; seen = seen + 1; t = t + seen; }
						for (int i = 0; i < 300; ++i) { t = (t + i * kept()) & 0xFFFFFF; }
					}
					return t;
				}
				string out = "";
				for (int c = 0; c < 12; ++c) { out += `${work(c % 5 == 4 ? 300 : 1)} `; }
				out;
			)JAI", "");
		});

		test("a_loop_whose_function_calls_itself_has_a_frame_of_its_own", [this]() {
			both(R"JAI(
				int work(int depth, int n) {
					int t = 0;
					for (int r = 0; r < 2; ++r) {
						function<int()> kept = () => 1;
						for (int i = 0; i < n; ++i) {
							t = t + i;
							if (i == 1 && depth > 0) { t = t + work(depth - 1, n) * 2; }
						}
						for (int i = 0; i < n; ++i) { t = (t + i * depth) & 0xFFFFFF; }
					}
					return t + depth;
				}
				work(4, 5);
			)JAI", "9172");
		});

		// the back edge of `while (a && b)` makes the test's first branch only: a poll may fall on any pass of it
		test("a_loop_left_at_a_back_edge_makes_the_rest_of_its_test", [this]() {
			for (const char* const loop : {
				"int i = 0; while (i < 9 && i != stop) { t += i; ++i; } out += `${i} `;",
				"var i = 0; while (i < 9 && i != stop) { t += i; ++i; } out += `${i} `;",
				"int i = 0; while (i < 9 && xs[i] != stop) { t += i; ++i; } out += `${i} `;",
				"int i = 0; while (xs[i] < 9 && xs[i] != stop && t < 100000) { t += i; ++i; } out += `${i} `;",
				"int i = 0; while (K > 0 && i < 9 && i != stop) { t += i; ++i; } out += `${i} `;",
				"int i = 0; while ((i < 4 || i < 9) && i != stop) { t += i; ++i; } out += `${i} `;",
				"int next = -1; for (int k = 0; k < 9 && next < 0; ++k) { ++t; if (k == stop) { next = k * 10 + r; } } out += `${next}:${t} `;" }) {
				for (int first = 0; first < 8; ++first) {
					both(R"JAI(
						const int K = 5;
						string work(int first) {
							string out = ""; array<int> xs = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9]; int t = 0;
							for (int r = 0; r < 8; ++r) {
								function<int()> kept = () => 1; int stop = (first + r * 5) % 8; t += kept();
								)JAI" + std::string(loop) + R"JAI(
							}
							return out + `${t}`;
						}
						work()JAI" + std::to_string(first) + ");", "");
				}
			}
			for (int stop = 1020; stop < 1027; ++stop) {
				both("int upto(int n, int stop) { int i = 0; while (i < n && i * 3 != stop * 3) { ++i; } return i; } upto(3000, " + std::to_string(stop) + ");", std::to_string(stop));
			}
		});

		test("a_loop_that_is_short_for_a_while_answers_alike", [this]() {
			both(R"JAI(
				int work(int calls) {
					int t = 0;
					for (int c = 0; c < calls; ++c) {
						function<int()> kept = () => 1;
						int n = c % 100 < 90 ? c % 3 : 400;
						for (int i = 0; i < n; ++i) { t = (t * 31 + i) & 0xFFFFFF; }
						t = t + kept();
					}
					return t;
				}
				work(400);
			)JAI", "");
		});

		test("a_worker_runs_a_functions_loops", [this]() {
			both(R"JAI(
				int row(int y) {
					int t = 0;
					for (int r = 0; r < 3; ++r) {
						if (r > 5) { t = to_string(t).size(); }
						for (int x = 0; x < 50; ++x) { t = (t * 7 + x * y) & 0xFFFFFF; }
						t = t + `${y}`.size();
					}
					return t;
				}
				array<int> ys = [];
				for (int y = 0; y < 64; ++y) { ys.push(y); }
				string out = "";
				for (int k = 0; k < 3; ++k) { int sum = 0; for (int v : parallel_transform(ys, row)) { sum = (sum * 3 + v) & 0xFFFFFF; } out += `${sum} `; }
				out;
			)JAI", "");
		});

		test("a_body_that_is_its_loops_and_one_with_code_around_them", [this]() {
			both(R"JAI(
				int sums(int n) { int t = 0; for (int i = 0; i < n; ++i) { t = t + i * i; } return t; }
				int mixed(int n) { int t = 0; for (int r = 0; r < 3; ++r) { function<int()> kept = () => 1; for (int i = 0; i < n; ++i) { t = t + i * kept(); } for (int i = 0; i < n; ++i) { t = t + i * i; } } return t; }
				`${sums(9) + mixed(9)} ${sums(9) + sums(9)}`;
			)JAI", "924 408");
		});

		// one call of each function: the loop is hot long after it began
		test("a_loop_found_hot_goes_on_where_it_stands", [this]() {
			both(R"JAI(
				int spin(int n) { int t = 0; int i = 0; function<int()> one = () => 1; if (n < 0) { return one(); } while (i < n) { t = (t * 3 + i) & 65535; i = i + 1; } return t; }
				int squares(int n) { int t = 0; function<int()> one = () => 1; if (n < 0) { return one(); } for (int i = 0; i < n; ++i) { t = (t + i * i) & 65535; } return t; }
				`${spin(60000)} ${squares(50000)}`;
			)JAI", "43952 16056");
		});

		// captures arrive ahead of the body, and a lane's or a callback's frame is no call record's
		test("a_closures_loops", [this]() {
			both(R"JAI(
				int by_value(int n) { int k = 5; function<int()> f = [k, n]() { int s = 0; for (int r = 0; r < 3; ++r) { for (int i = 0; i < n; ++i) { s = (s + i * k + r) & 65535; } } return s; }; return f(); }
				int by_reference(int n) { int v = 0; int k = 7; function<void()> f = [&v, k, n]() { for (int i = 0; i < n; ++i) { v = (v + i * k) & 65535; } }; f(); return v; }
				`${by_value(30000)} ${by_reference(50000)}`;
			)JAI", "50216 48104");
		});

		test("a_lanes_hot_loops", [this]() {
			both(R"JAI(
				string lanes(int n) {
					array<int> out = array<int>(8, 0);
					for (int round = 0; round < 3; ++round) {
						parallel_for (int j = 0; j < 8; ++j) { int s = 0; for (int i = 0; i < n; ++i) { s = (s + i * j) & 65535; } out[j] = s; }
					}
					return `${out}`;
				}
				lanes(50000);
			)JAI", "[0, 6872, 13744, 20616, 27488, 34360, 41232, 48104]");
		});

		// bodies run hot, then names they read declared again by later units (which shadow them), a callee and a class declared again (which
		// replace them): every form answers as the interpreter does (the fuzzer's reload band retypes in place)
		test("a_hot_body_follows_what_it_rests_on", [this]() {
			const std::vector<std::string> steps = {
				R"JAI(
					int G = 3; const int STEP = 2;
					int leaf(int x) { return x * 2 + STEP; }
					class C {
						int k = 1;
						int run(int n) { int t = 0; for (int i = 0; i < n; ++i) { t = (t + i * 3 + k) & 65535; } return t; }
						string flat(int a) { var b = a * G + k; var c = b * G - a; var d = c * G + b; return `${(a + b * G) * (c - d) + G * (a - c) * k}`; }
						string each(int n) { string s = ""; for (int i = 0; i < n; ++i) { s = `${i * G + leaf(i)}`; } return s; }
					}
					int loops(int n) { int t = 0; for (int i = 0; i < n; ++i) { t = (t + leaf(i)) & 65535; } return t; }
					int down(int n, int acc) { if (n == 0) { return acc; } for (int i = 0; i < 9; ++i) { acc = (acc + i * n) & 65535; } return down(n - 1, acc); }
					function<int(int)> kept = [](int n) { int t = 0; for (int i = 0; i < n; ++i) { t = (t + leaf(i)) & 65535; } return t; };
					C c;
					string all() { string s = `${c.run(40)} ${c.flat(5)} ${c.each(30)} ${loops(40)} ${down(30, 1)} ${kept(40)} `; for (int i = 0; i < 40; ++i) { s = `${c.run(3 + i % 2)} ${loops(i % 3)} ` + s; if (s.size() > 400) { s = s.substr(0, 400); } } return s; }
				)JAI",
				"for (int r = 0; r < 60; ++r) { all(); c.run(900); loops(900); kept(900); } all();",
				"float G = 1.5; all();",
				"for (int r = 0; r < 20; ++r) { all(); c.run(900); } all();",
				"const int STEP = 7; all();",
				"int leaf(int x) { int y = x * x; return y - STEP; } all();",
				"for (int r = 0; r < 20; ++r) { all(); loops(900); kept(900); } all();",
				"class C { string pad = \"p\"; int k = 2; int run(int n) { int t = 5; for (int i = 0; i < n; ++i) { t = (t + i * k) & 65535; } return t; } string flat(int a) { return pad + `${a}`; } string each(int n) { string s = \"\"; for (int i = 0; i < n; ++i) { s = `${i * k}`; } return s; } } all();",
				"for (int r = 0; r < 60; ++r) { all(); c.run(900); } string G = \"g\"; all();",
			};
			const auto run = [&](const std::shared_ptr<engine>& a_engine) {
				std::vector<std::string> answers;
				for (const std::string& step : steps) { answers.push_back(answer(*a_engine, step)); }
				return answers;
			};
			const std::vector<std::string> oracle = run(engine_of(backend_type::interpreter, false));
			const auto same = [&](const std::shared_ptr<engine>& a_engine, const std::string& a_form) {
				const std::vector<std::string> answers = run(a_engine);
				for (size_t i = 0; i < steps.size(); ++i) { check_eq(oracle[i], answers[i], a_form + ", step " + std::to_string(i)); }
			};
			same(engine_of(backend_type::vm, false), "vm");
			same(engine_of(backend_type::vm, true), "register vm");
			check_true(oracle[1].find("error") == std::string::npos, oracle[1]);
		});

		// an include's text is the body's own, so two of its loops may stand at one line and column
		test("a_loop_of_a_file_included_twice_knows_the_locals_ahead_of_it", [this]() {
			const auto file = [](const char* a_name, const char* a_text) {
				const std::filesystem::path path = test_temp_directory() / a_name;
				std::ofstream(path, std::ios::binary | std::ios::trunc) << a_text;
				return path.generic_string();
			};
			const std::string sum = file("loop_region_sum.jai", "for (int i = 0; i < n; ++i) {\nif (true) { t += i; } }\n");
			const std::string through = file("loop_region_through.jai", "for (int i = 0; i < n; ++i) {\nif (true) { r += i; } }\n");
			const std::string captured = file("loop_region_captured.jai", "for (int i = 0; i < n; ++i) {\nif (true) { kept += i; } }\n");
			both("int f(int n) {\n\tint t = 0;\n\tinclude(\"" + sum + "\");\n\tarray<int> xs = [t, 1];\n\tint kept = 5;\n\tauto see = [&kept]() { return kept; };\n\tint& r = xs[0];\n"
			          "\tinclude(\"" + through + "\");\n\tinclude(\"" + captured + "\");\n\tinclude(\"" + sum + "\");\n\treturn t * 7 + xs[0] * 3 + see();\n}\n`${f(5)} ${f(40)} ${f(3)}`;", "215 16385 68");
		});
	}

private:
	static std::shared_ptr<engine> engine_of(backend_type a_backend, bool a_registers) {
		auto e = make_default_engine();
		e->set_backend(a_backend);
		if (a_registers) { detail::engine_access::register_vm(*e, true); }
		stdlib::register_all(*e);
		engine* raw = e.get();
		e->add_function("exec", [raw](const std::string& a_source) { raw->execute(a_source); });
		return e;
	}

	static std::string answer(engine& a_engine, const std::string& a_source) {
		try {
			return a_engine.execute(a_source).to_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + a_engine.format_stack_trace();
		}
	}

	// source on the interpreter, the VM and the register VM: one answer, `expected` (empty: the interpreter's)
	void both(const std::string& a_source, const std::string& a_expected, bool a_raises = false) {
		const std::string oracle = answer(*engine_of(backend_type::interpreter, false), a_source);
		check_eq(a_raises, oracle.find("\n") != std::string::npos, "the oracle's answer: " + oracle);
		if (!a_expected.empty()) { check_eq(a_expected, oracle, "interpreter"); }
		check_eq(oracle, answer(*engine_of(backend_type::vm, false), a_source), "vm");
		check_eq(oracle, answer(*engine_of(backend_type::vm, true), a_source), "register vm");
	}
};

} // namespace jai::foundry::tests

using loop_region_tests = jai::foundry::tests::loop_region_tests;
FOUNDRY_REGISTER(loop_region_tests)
