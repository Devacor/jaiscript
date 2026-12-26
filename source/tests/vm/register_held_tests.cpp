#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <fstream>
#include <functional>
#include <string>

// A loop that subscripts the same container again and again keeps its cell in a register (HELD_INDEX): what moves, replaces or ends the container
// inside the loop is seen by the next read, whatever made it do so
namespace jai::foundry::tests {
class register_held_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_held_tests() : suite("Register Held Containers") {}

	void forge_tests() override {
		test("a_field_a_reference_and_a_global_are_kept_through_a_nest", [this]() {
			const std::string listing = agree(R"(
				array<float> field = []; for (int i = 0; i < 100; ++i) { field.push(i * 0.5); }
				class Flow {
					array<float> now = field; array<float> next = field; array<int> cells = [1, 0, 1, 1];
					float step() {
						auto& a = now; auto& b = next; float s = 0.0;
						for (int y = 1; y < 9; ++y) { int row = y * 10;
							for (int x = 1; x < 9; ++x) { b[row + x] = (a[row + x - 1] + a[row + x + 1] + a[row - 10 + x] + a[row + 10 + x]) * 0.25; s += b[row + x] * cells[x % 4] + field[x]; b[x] = a[row + x]; } }
						return s;
					}
				}
				string run() { Flow f; float s = 0.0; for (int i = 0; i < 30; ++i) { s += f.step(); field[3] = s; } return `${s} ${f.next[55]} ${f.now[55]}`; }
				run();
			)", "step");
			check_true(listing.find("LOOP_ENTER") != std::string::npos && listing.find("HELD_INDEX_S") != std::string::npos && listing.find("= held ") != std::string::npos &&
			           listing.find("LOOP_ENTER") == listing.rfind("LOOP_ENTER"), "the nest keeps its containers and clears them once: " + listing);
		});

		test("a_container_assigned_in_the_loop_is_read_as_it_is_now", [this]() {
			agree(R"(
				array<int> G = [1, 2, 3, 4]; array<int> H = [10, 20, 30, 40];
				class C { array<int> f = [1, 2, 3, 4]; array<int> g = [5, 6, 7, 8];
					int go() { int s = 0; for (int i = 0; i < 40; ++i) { s = s * 3 % 100003 + f[i % 4]; if (i == 20) { f = g; } if (i == 30) { f[1] = 77; } } return s + g[1]; } }
				int through(array<int>& a, array<int>& b) { int s = 0; for (int i = 0; i < 40; ++i) { s = s * 3 % 100003 + a[i % 4]; if (i % 7 == 3) { a = b; } b[i % 4] += 1; } return s; }
				int named() { int s = 0; for (int i = 0; i < 40; ++i) { s = s * 3 % 100003 + G[i % 4]; if (i == 11) { G = H; } if (i == 20) { H[2] = 5; } if (i == 25) { G[3] = i; } } return s; }
				int loose(var a, var b) { int s = 0; for (int i = 0; i < 40; ++i) { s = s * 3 % 100003 + a[i % 4]; if (i == 9) { a = b; } if (i == 19) { a = [3, 1, 4, 1]; } } return s; }
				string run() {
					string r = "";
					for (int n = 0; n < 3; ++n) { C c; array<int> x = [1, 2, 3, 4]; array<int> y = [9, 8, 7, 6]; r += `${c.go()} ${through(x, y)} ${x} ${y} ${named()} ${G} ${H} ${loose(x, y)};`; }
					return r;
				}
				run();
			)", "go");
		});

		// the store ends the last handle to an object whose destructor does it
		test("a_destructor_that_replaces_or_shrinks_the_container_is_seen", [this]() {
			for (const char* act : { "world.rows = [[7, 7, 7, 7]];", "world.rows.pop();", "world.rows.clear();", "world.rows[1] = [5, 5, 5, 5];", "world.flat = [8, 8, 8, 8];", "world = make_shared<World>();", "for (int k = 0; k < 40; ++k) { world.rows.push([k]); world.flat.push(k); }" }) {
				agree(std::string(R"(
					class World { array<array<int>> rows = [[1, 2, 3, 4], [5, 6, 7, 8]]; array<int> flat = [1, 2, 3, 4]; }
					shared_ptr<World> world = make_shared<World>(); int gone = 0;
					class Fuse { int id = 0; Fuse(int a) { id = a; } ~Fuse() { ++gone; if (id == 3) { )") + act + R"( } } }
					int burn(array<shared_ptr<Fuse>>& line, array<int>& row, array<int>& flat) {
						int s = 0; shared_ptr<Fuse> none = null;
						for (int i = 0; i < 8; ++i) { s = s * 3 + row[i % 4] + flat[i % 4]; line[i] = none; s += row[(i + 1) % 4] * 2 + flat[(i + 1) % 4]; }
						return s;
					}
					int own(array<shared_ptr<Fuse>>& line) {
						int s = 0; shared_ptr<Fuse> none = null; auto& row = world.rows[1];
						for (int i = 0; i < 8; ++i) { s = s * 3 + row[i % 4]; line[i] = none; s += row[(i + 1) % 4] * 2; }
						return s;
					}
					string tried(int way) {
						world = make_shared<World>(); array<shared_ptr<Fuse>> line = []; for (int i = 0; i < 8; ++i) { line.push(make_shared<Fuse>(i)); }
						try { return way == 0 ? `${burn(line, world.rows[1], world.flat)}` : `${own(line)}`; } catch (e) { return `${e}`; }
					}
					string run() { string r = ""; for (int n = 0; n < 3; ++n) { for (int way = 0; way < 2; ++way) { r += tried(way) + ` ${gone} ${world.rows} ${world.flat};`; } } return r; }
					run();
				)", "burn");
			}
		});

		test("a_class_operator_that_replaces_the_container_is_seen", [this]() {
			agree(R"(
				array<int> G = [1, 2, 3, 4]; int calls = 0;
				class Sly { int n = 0; Sly(int a) { n = a; }
					bool operator==(const Sly& o) { if (++calls % 5 == 0) { G = [calls, calls + 1, calls + 2, calls + 3]; } return n == o.n; }
					Sly operator+(const Sly& o) { if (++calls % 7 == 0) { G.pop(); G.push(calls); } return Sly(n + o.n); }
					int operator[](int i) { if (++calls % 3 == 0) { G = [i, calls, i, calls]; } return i; } }
				int run_it(Sly& a, Sly& b) { int s = 0; for (int i = 0; i < 60; ++i) { s = (s * 3 + G[i % 4]) % 100003; if (a == b) { s += G[1]; } s += a[i]; s += G[2]; Sly c = a + b; s += G[3] + c.n; } return s; }
				string run() { Sly a(1); Sly b(1); return `${run_it(a, b)} ${run_it(a, b)} ${calls} ${G}`; }
				run();
			)", "run_it");
		});

		// a global the program meets for the first time inside the loop, one that changes kind, and names declared between calls, which move every name's row
		test("a_global_is_found_again_when_the_names_change", [this]() {
			agree(R"(
				var any = [1, 2, 3, 4]; array<int> ints = [5, 6, 7, 8]; string word = "abcd";
				class Reader { int n = 0; int go() { int s = 0; for (int i = 0; i < 12; ++i) { s = (s * 3 + ints[i % 4] + word[i % 4]) % 100003; ints[i % 4] = s % 50; } n += s; return s; } }
				int look() { int s = 0; for (int i = 0; i < 12; ++i) { s = (s * 3 + any[i % 4] + ints[i % 4]) % 100003; ints[i % 4] = any[(i + 1) % 4]; } return s; }
				void fill(int by) { for (int i = 0; i < 4; ++i) { ints[i] = i * by; } }
				string run() {
					string r = ""; Reader w;
					for (int n = 0; n < 9; ++n) {
						if (n == 2) { any = {0: 9, 1: 8, 2: 7, 3: 6}; } if (n == 4) { any = [4, 3, 2, 1]; } if (n == 6) { any = [1.0, 2, 3, 4]; } if (n == 7) { any = 5; }
						if (n == 3) { auto& other = ints; other[0] = 40; }
						fill(n); try { r += `${look()} `; } catch (e) { r += `${e} `; } r += `${w.go()} ${ints};`;
					}
					return r;
				}
				run();
				//---
				int later = 3; array<int> more = [1]; any = [1, 2, 3, 4]; string first = run(); first;
				//---
				array<int> again = [2]; any = [2, 4, 6, 8]; `${first} ${look()} ${run()}`;
			)", "look");
		});

		// the including function's own loop goes on over the same global afterwards
		test("an_include_between_two_runs_of_the_loop", [this]() {
			for (int part = 0; part < 3; ++part) {
				std::ofstream(jai::foundry::test_temp_directory() / ("held_names_" + std::to_string(part) + ".jai")) << "int held_extra_" << part << " = " << part << "; array<int> held_more_" << part << " = [1, 2];" << (part == 1 ? " G = [9, 8, 7, 6];" : "");
			}
			const std::string listing = agree(R"(
				array<int> G = [1, 2, 3, 4]; string W = "abcd";
				string run() {
					int s = 0;
					for (int n = 0; n < 6; ++n) {
						if (n == 1) { include("held_names_0.jai"); } if (n == 3) { include("held_names_1.jai"); } if (n == 4) { include("held_names_2.jai"); }
						for (int k = 0; k < 3; ++k) { for (int i = 0; i < 4; ++i) { s = (s * 3 + G[i] + W[i]) % 100003; G[i] = s % 9; } }
					}
					return `${s} ${G}`;
				}
				run();
			)", "run");
			check_true(listing.find("HELD_INDEX_S") != std::string::npos, "the inner nest keeps the global: " + listing);
		});

		// a step and its `<` test in one dispatch
		test("a_counted_loop_steps_and_tests_as_its_two_words_do", [this]() {
			const std::string listing = agree(R"(
				string count(int from, int to) {
					int n = 0; int s = 0;
					for (int i = from; i < to; ++i) { n += 1; if (i % 7 == 3) { continue; } if (n > 5000) { break; } s = (s * 5 + i) % 100003; if (i % 11 == 5) { i += 2; } if (n == 40) { to -= 3; } }
					for (int i = 0; i < 100; i += 3) { s += i; }
					for (int i = 0; i < 5; ++i) { for (int k = i; k < 5; ++k) { s += k * i; } }
					int w = 0; while (w < 9) { s += w; ++w; } do { s -= w; w += 2; } while (w < 40);
					return `${n} ${s} ${w}`;
				}
				string past() { int top = 9223372036854775807; int s = 0; try { for (int i = 0; i < top; ++i) { ++s; if (i == 3) { i = top; } } } catch (e) { return `${e} ${s}`; } return `${s}`; }
				string near() { int top = 9223372036854775807; int s = 0; for (int i = top - 3; i < top; ++i) { ++s; } return `${s}`; }
				string run() { return `${count(0, 0)} ${count(-5, 3000)} ${count(0, 9000)} ${count(7, 8)} ${past()} ${near()}`; }
				run();
			)", "count");
			check_true(listing.find("ADD_IK_LT") != std::string::npos, "the loops step and test in one word: " + listing);
			for (int way = -2; way < 3; ++way) {
				const std::string stopped = run("int s = 0; int spin() { for (int i = 0; i < 100000000; ++i) { s += 1; } return s; } spin();", way, nullptr, "spin", [](engine& e) { e.execution_step_budget(200); });
				check_true(stopped.find("raised: ") == 0, "a budget stops the loop, way " + std::to_string(way) + ": " + stopped);
			}
		});

		test("a_parallel_worker_keeps_the_shared_arrays_it_reads", [this]() {
			const std::string listing = agree(R"(
				class Dot { int x = 0; Dot(int a) { x = a; } }
				array<int> ints = []; array<float> floats = []; array<bool> flags = []; array<string> words = []; array<Dot> dots = []; array<var> loose = []; string text = "shared by all of them"; map<int, int> table = {};
				for (int i = 0; i < 64; ++i) { ints.push(i * 7 % 31); floats.push(i * 0.25); flags.push(i % 3 == 0); words.push(`w${i}`); dots.push(Dot(i * i)); table[i] = i * 3; if (i % 2 == 0) { loose.push(i); } else { loose.push(i * 0.5); } }
				array<int> rows = []; for (int i = 0; i < 12; ++i) { rows.push(i); }
				string look(int r) {
					int s = 0; float f = 0.0; string t = "";
					for (int n = 0; n < 3; ++n) { for (int i = 0; i < 60; ++i) { s = (s * 3 + ints[i + r % 4] + text[i % 20]) % 100003; f += floats[i] * 0.5; if (flags[i]) { s += 1; } } }
					for (int i = 0; i < 5; ++i) { t = words[i + r]; s += dots[i + r].x + table[i]; f += loose[i + r]; }
					return `${s} ${f} ${t}`;
				}
				string past(int r) { int s = 0; try { for (int i = 60; i < 70; ++i) { s += ints[i]; } } catch (e) { return `${e} ${s}`; } return "none"; }
				string run() { string all = ""; for (int k = 0; k < 4; ++k) { all += `${parallel_transform(rows, look)} ${parallel_transform(rows, past)};`; ints[k] = 500 + k; floats = [k * 1.0]; while (floats.size() < 64) { floats.push(k * 0.5); } } return all; }
				run();
			)", "look");
			check_true(listing.find("HELD_INDEX") != std::string::npos, "a worker's body keeps what it reads: " + listing);
		});

		test("what_cannot_be_kept_is_read_as_before", [this]() {
			agree(R"(
				int sum(var c, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += c[i % 3]; } return s; }
				int chars(const string& t) { int s = 0; for (int i = 0; i < t.size(); ++i) { s += t[i]; } return s; }
				int spelled(string& t) { int s = 0; for (int i = 0; i < 5; ++i) { s = s * 3 + t[i]; t[i] = 'z'; s += t[i]; } return s; }
				void fill(map<int, int>& m, array<int>& a) { for (int i = 0; i < 6; ++i) { m[i] = a[i % 3] + i; a[i % 3] = m[i]; } }
				string tried(var c, int n) { try { return `${sum(c, n)}`; } catch (e) { return `${e}`; } }
				string run() {
					string r = "";
					for (int k = 0; k < 4; ++k) {
						map<int, int> m = {0: 4, 1: 5, 2: 6}; array<int> a = [1, 2, 3]; array<var> v = [1, 2.0, 3]; string t = "hello";
						r += `${tried(a, 9)} ${tried(m, 9)} ${tried(v, 9)} ${tried([1], 9)} ${tried(5, 2)} ${chars(t)} ${spelled(t)} ${t};`; fill(m, a); r += `${m} ${a};`;
					}
					return r;
				}
				run();
			)", "sum");
		});

		test("loops_entered_again_and_left_early_find_the_container_again", [this]() {
			agree(R"(
				class Bag { array<array<int>> rows = [[1, 2, 3], [4, 5, 6], [7, 8, 9]]; array<int> row = [0, 0, 0]; int seen = 0;
					int total(int skip) {
						int s = 0;
						for (int y = 0; y < 3; ++y) {
							row = rows[y]; auto& line = rows[(y + 1) % 3]; int x = 0;
							while (x < 3) { ++x; if (x == skip) { continue; } if (s > 90) { break; } s += row[x - 1] * line[x - 1]; row[x - 1] = s; }
							do { s += row[x - 1]; --x; } while (x > 0);
							if (y == 1) { rows.push([s, s, s]); } else { rows.pop(); }
						}
						return s;
					} }
				string run() { string r = ""; for (int k = 0; k < 5; ++k) { Bag b; try { r += `${b.total(k)} ${b.rows} ${b.row};`; } catch (e) { r += `${e} ${b.rows};`; } } return r; }
				run();
			)", "total");
		});
	}

private:
	static std::string run(const std::string& a_source, int a_way, std::string* a_listing, const std::string& a_function, const std::function<void(engine&)>& a_set = {}) {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->add_include_path(jai::foundry::test_temp_directory().string());
		if (a_set) { a_set(*e); }
		if (a_listing) {
			e->disassembly_sink([&](const std::string& a_text, const std::string&) { if (a_text.find("== reg " + a_function + " (") == 0) { *a_listing = a_text; } });
		}
		try {   // a source's parts run one after another: each declares names the ones before it did not know
			std::string result;
			for (size_t at = 0, next = 0; at != std::string::npos; at = next) {
				next = a_source.find("//---", at + 1);
				result += e->execute(a_source.substr(at, next == std::string::npos ? next : next - at)).to_string() + "\n";
			}
			return result;
		}
		catch (const std::exception& error) { return std::string("raised: ") + error.what() + "\n" + e->format_stack_trace(); }
	}

	// the same answer on the interpreter, the shipped VM and each way a register body's loops run; a_function's listing with its loops in registers
	std::string agree(const std::string& a_source, const std::string& a_function) {
		const std::string expected = run(a_source, -2, nullptr, a_function);
		check_true(expected.rfind("raised: ", 0) != 0, "the program runs: " + expected);
		std::string listing;
		for (int way = -1; way < 3; ++way) { check_eq(expected, run(a_source, way, way == static_cast<int>(loops::never) ? &listing : nullptr, a_function), "way " + std::to_string(way) + ": " + a_source); }
		return listing;
	}
};
}
using register_held_tests = jai::foundry::tests::register_held_tests;
FOUNDRY_REGISTER(register_held_tests)
