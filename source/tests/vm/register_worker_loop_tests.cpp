#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/function_overloads.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <atomic>
#include <fstream>
#include <atomic>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace jai::foundry::tests {

// The bodies of parallel_for, parallel_transform and parallel_reduce in register form: each program on the interpreter, the VM and the register
// form with its loops as blocks once hot, at once and never, on one worker and on four; and the functions of the program they call
class register_worker_loop_tests : public suite {
public:
	register_worker_loop_tests() : suite("Register Worker Loops") {}

	void forge_tests() override {
		test("typed_loops_in_each_parallel_form", [this]() {
			const std::string listing = agree(R"(
				array<float> xs = []; array<int> ks = []; array<bool> bs = []; array<int> rows = [];
				for (int i = 0; i < 97; ++i) { xs.push(i * 0.75 - 20.0); ks.push(i * 7 % 13); bs.push(i % 3 == 0); }
				for (int i = 0; i < 24; ++i) { rows.push(i); }
				float gain = 1.25; int turns = 3;
				float row_sum(int r) {
					float t = 0.0; int n = 0;
					for (int k = 0; k < turns; ++k) {
						for (int i = r; i < 97; ++i) {
							float x = xs[i] * gain - k;
							if (x > 0.0) { t += x / (ks[i] + 1); } else { t -= x * 0.5; }
							if (bs[i]) { n += ks[i]; }
							int j = i; while (j > 90) { j -= 2; n = n ^ j; }
						}
					}
					return t + n;
				}
				float fold(float t, float x) { for (int i = 0; i < 9; ++i) { t += xs[i] * ks[i] + math::floor(x); } return t; }
				float join(float a, float b) { return a + b; }
				string run() {
					array<float> out = parallel_transform(rows, row_sum);
					array<float> kept = []; for (int r : rows) { kept.push(0.0); }
					parallel_for (int r : rows) { float t = 0.0; for (int i = 0; i < 97; ++i) { t += xs[i] * ks[i]; if (i > r * 4) { break; } } kept[r] = t; }
					parallel_for (auto& x, int k : xs, ks) { for (int i = 0; i < k; ++i) { x = x * 0.5 + i; } }
					array<float> many = []; for (int i = 0; i < 500; ++i) { many.push(i * 1.0); }
					float total = parallel_reduce(many, 0.0, fold, join); float again = 0.0; for (float x : many) { again = fold(again, x); }
					string s = `${total} ${total == again} ${out[0]} ${out[23]} ${kept[0]} ${kept[23]}`;
					for (int i = 0; i < 97; i += 16) { s += ` ${xs[i]}`; }
					return s;
				}
				run())", "row_sum");
			check_true(listing.find("ARR_GET_SF") != std::string::npos && listing.find("GET_NAME") != std::string::npos, "a worker's body reads shared arrays by typed words: " + listing);
		});

		test("a_workers_own_map_takes_its_compounds", [this]() {
			agree(R"(
				array<int> rows = []; for (int i = 0; i < 24; ++i) { rows.push(i); }
				int tally(int r) {
					map<string, int> own = {"a": 1, "b": 2}; map<int, float> fs = {0: 0.5};
					for (int i = 0; i < 40; ++i) { own[i % 3 == 0 ? "a" : "b"] += r; ++own["a"]; own["b"]--; fs[0] += i * 0.5; }
					return own["a"] * own["b"] + cast<int>(fs[0]);
				}
				string run() { return `${parallel_transform(rows, tally)}`; }
				run())", "tally");
		});

		// a name's cell is kept from region to region: each region reads the value the program gave the name since the last one, of whatever kind
		test("a_shared_name_changed_between_regions", [this]() {
			agree(R"(
				var any = 1; int count = 2; float scale = 0.5; string word = "a"; array<int> table = [1, 2, 3, 4]; array<var> loose = [1, 2.5, 'c', true];
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				string look(int r) {
					string s = "";
					for (int i = 0; i < 3; ++i) { s += `${any} ${count + r} ${scale * i} ${word}${word.size()} ${table[(r + i) % table.size()]} ${loose[(r + i) % loose.size()]};`; }
					return s;
				}
				string run() {
					string all = "";
					for (int region = 0; region < 40; ++region) {
						array<string> out = parallel_transform(rows, look);
						all += out[region % 8];
						count += region; scale = scale * 1.5 - region; word += "b"; table.push(region); table[0] = region * 10;
						if (region % 5 == 0) { any = region; } if (region % 5 == 1) { any = region * 0.25; } if (region % 5 == 2) { any = "text"; }
						if (region % 5 == 3) { any = true; } if (region % 5 == 4) { any = 'z'; }
						if (region % 7 == 0) { loose[region % 4] = region * 0.5; } if (region % 7 == 3) { loose = [region, "s", 4.5]; } if (region % 7 == 6) { loose = [1, 2.5, 'c', false]; }
						if (region % 9 == 0) { table = [region, region + 1]; }
					}
					return all;
				}
				run())", "look");
		});

		// a typed read's kind is the checker's prediction; what the shared array holds is the value
		test("a_shared_array_read_out_of_its_kind_or_range", [this]() {
			for (const char* const index : { "4", "-1", "r + 100" }) {
				agree(std::string(R"(
					array<float> xs = [1.0, 2.0, 3.0, 4.0]; array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
					float read(int r) { float t = 0.0; for (int i = 0; i < 4; ++i) { t += xs[i]; } if (r == 5) { t += xs[)") + index + R"(]; } return t; }
					string run() { array<float> out = parallel_transform(rows, read); return `${out[5]}`; }
					run())", "read");
				agree(std::string(R"(
					array<int> xs = [1, 2, 3, 4]; array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
					int read(int r) { int t = 0; for (int i = 0; i < 4; ++i) { t += xs[i]; } if (r == 5) { try { t += xs[)") + index + R"(]; } catch (e) { t = -7; } } return t; }
					string run() { array<int> out = parallel_transform(rows, read); return `${out[4]} ${out[5]} ${out[6]}`; }
					run())", "read");
			}
			agree(R"(
				var xs = [1.5, 2.5]; array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				float read(int r) { float t = 0.0; for (int i = 0; i < 2; ++i) { t = t * 2 + xs[i] * (r + 1); } return t; }
				string run() {
					string s = "";
					for (int region = 0; region < 12; ++region) {
						array<float> out = parallel_transform(rows, read); s += `${out[0]} ${out[7]};`;
						if (region % 3 == 0) { xs = [region, region + 1]; } if (region % 3 == 1) { xs = [region, 0.25]; } if (region % 3 == 2) { xs = [0.5, region]; }
					}
					return s;
				}
				run())", "read");
		});

		test("shared_strings_maps_and_objects_are_read", [this]() {
			agree(R"(
				class Point { float x = 0.0; float y = 0.0; string name = ""; Point(float a, float b, string n) { x = a; y = b; name = n; } float dot(const Point& o) { return x * o.x + y * o.y; } }
				string text = "the quick brown fox"; map<string, int> costs = {"a": 1, "b": 2, "c": 30}; Point eye = Point(1.5, -2.0, "eye");
				array<string> words = ["a", "b", "c", "b"]; array<Point> points = []; for (int i = 0; i < 6; ++i) { points.push(Point(i, i * 0.5, `p${i}`)); }
				array<int> rows = []; for (int i = 0; i < 16; ++i) { rows.push(i); }
				string look(int r) {
					string s = ""; float t = 0.0; int n = 0;
					for (int i = 0; i < text.size(); ++i) { if (text[i] == 'o') { n += i; } }
					for (int i = 0; i < words.size(); ++i) { string w = words[i]; n += costs[w]; s += w; if (w == words[r % 4]) { s += "!"; } }
					for (int i = 0; i < points.size(); ++i) { t += points[i].x * eye.x + points[i].y; }
					return `${s} ${n} ${t} ${eye.name} ${points[r % 6].name}`;
				}
				string run() { string all = ""; for (int k = 0; k < 20; ++k) { array<string> out = parallel_transform(rows, look); for (string s : out) { all += s; } text += "o"; eye.x += 1.0; costs["a"] = k; } return all; }
				run())", "look");
		});

		test("refused_writes_and_admissions_keep_their_texts", [this]() {
			for (const char* const body : {
				"total += r;", "total = r;", "++total;", "table[r] = 1;", "table.push(r);", "table[0] += r;", "word += \"x\";", "costs[\"a\"] = r;", "eye.x = 1.0;", "eye.x += r;", "eye.move();",
				"write(table, r);", "bump(total);", "int& t = total; t = 4;", "for (auto& x : table) { x = r; }", "shared_ptr<Point> p = held; p.x = 1.0;",
				"parallel_for (int q : rows) { int z = q; }", "array<int> o = parallel_transform(rows, twice);", "inner(r);", "function f = [](int a) { return a; }; f(r);", "serial_only(r);" }) {
				agree(std::string(R"(
					class Point { float x = 0.0; void move() { x += 1.0; } }
					int total = 0; array<int> table = [1, 2, 3, 4, 5, 6, 7, 8]; string word = "w"; map<string, int> costs = {"a": 1}; Point eye = Point(); shared_ptr<Point> held = make_shared<Point>();
					array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
					void write(array<int>& a, int r) { a[r] = r; } void bump(int& n) { n += 1; } int twice(int a) { return a * 2; } void inner(int r) { parallel_for (int q : rows) { int z = q; } }
					string run() { parallel_for (int r : rows) { int n = 0; for (int i = 0; i < 5; ++i) { n += i; } )") + body + R"( } return `${total} ${table} ${word} ${costs} ${eye.x} ${held.x}`; }
					run())", "");
			}
		});

		test("functions_methods_and_lambdas_run_in_a_worker", [this]() {
			agree(R"(
				class Cell {
					int v = 0; float f = 1.0; array<int> held = [];
					Cell(int n) { v = n; }
					int bump(int by) { v += by; for (int i = 0; i < 4; ++i) { held.push(v * i); f = f * 1.5 + v; } return v; }
					int sum() { int t = v; for (int i = 0; i < held.size(); ++i) { t += held[i]; } return t; }
					int kind() { return 1; }
				}
				class Big : Cell { Big(int n) : super(n * 100) {} int kind() override { return 2 + sum(); } }
				int fib(int n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }
				int gcd(int a, int b) { if (b == 0) { return a; } return gcd(b, a % b); }
				void split(int n, int& hi, float& lo) { hi = n / 3; lo = n * 0.125; }
				int step(int r) {
					Cell c = Cell(r); int t = 0; int hi = 0; float lo = 0.0;
					for (int i = 0; i < 6; ++i) { t += c.bump(i) + c.sum() + gcd(i * 6, 9) + c.kind(); split(t, hi, lo); t += hi + cast<int>(lo); }
					Big b = Big(r); b.bump(3); return t + b.kind() + fib(r % 9);
				}
				array<int> rows = []; for (int i = 0; i < 32; ++i) { rows.push(i); }
				string run() {
					array<int> a = parallel_transform(rows, step);
					array<int> b = parallel_transform(rows, [](int r) { int t = 0; for (int i = 0; i < r; ++i) { t += i * r; } return t; });
					int c = parallel_reduce(rows, 0, [](int x, int y) { for (int i = 0; i < 3; ++i) { x += y * i; } return x; }, [](int x, int y) { return x + y; });
					array<Cell> cells = []; for (int i = 0; i < 32; ++i) { cells.push(Cell(i)); }
					for (int k = 0; k < 10; ++k) { parallel_for (auto& cell : cells) { cell.bump(k); cell.f += cell.sum(); } }
					string s = `${a} ${b} ${c}`; for (int i = 0; i < 32; ++i) { s += ` ${cells[i].v} ${cells[i].f} ${cells[i].held.size()}`; }
					return s;
				}
				run())", "step");
		});

		// what a worker makes it also drops, and what it was lent keeps the owners it had: 300 short regions, the counts asked after each
		test("what_a_region_makes_dies_in_it_and_what_it_reads_keeps_its_owners", [this]() {
			for (const int workers : { 1, 4 }) {
				std::string expected;
				for (int way = -2; way < 3; ++way) {
					std::atomic<int> made { 0 }, gone { 0 };
					const std::string answer = run(R"(
						class Tag { int n = 0; string s = ""; Tag(int a) { n = a; s = `tag ${a}`; note_made(); } Tag(const Tag& o) { n = o.n; s = o.s; note_made(); } ~Tag() { note_gone(); } }
						array<shared_ptr<Tag>> kept = []; for (int i = 0; i < 16; ++i) { kept.push(make_shared<Tag>(i)); }
						array<string> words = []; for (int i = 0; i < 16; ++i) { words.push(`word number ${i} is long enough to be on the heap`); }
						string title = "a title long enough to be kept on the heap as well"; array<int> rows = []; for (int i = 0; i < 16; ++i) { rows.push(i); }
						int work(int r) {
							int t = 0;
							for (int i = 0; i < 4; ++i) {
								Tag local = Tag(r * 10 + i); shared_ptr<Tag> other = make_shared<Tag>(i); shared_ptr<Tag> same = other; array<Tag> few = []; few.push(Tag(i)); few.push(local);
								string s = words[(r + i) % 16]; string u = title; s += u; s = s + words[r]; map<string, string> m = {}; m[u] = s;
								t += s.size() + local.s.size() + same.n + few[1].n + m[title].size();
							}
							return t;
						}
						string run() {
							int bad = 0; int sum = 0;
							for (int region = 0; region < 300; ++region) {
								array<int> out = parallel_transform(rows, work); for (int v : out) { sum = (sum * 31 + v) % 1000003; }
								if (live() != 16) { ++bad; }
								for (int i = 0; i < 16; ++i) { if (kept[i].use_count() != 1 || kept[i].n != i || words[i].size() != (i < 10 ? 46 : 47)) { ++bad; } }
							}
							return `${bad} ${sum} ${title}`;
						}
						run())", way, workers, nullptr, [&](engine& a_engine) {
						a_engine.add_function("note_made", [&made]() { made.fetch_add(1); });
						a_engine.add_function("note_gone", [&gone]() { gone.fetch_add(1); });
						a_engine.add_function("live", [&made, &gone]() -> int64_t { return made.load() - gone.load(); }, jai::serial);
					});
					check_true(answer.rfind("0 ", 0) == 0, name_of(way, workers) + ": every count stands after each region: " + answer);
					check_eq(made.load(), gone.load(), name_of(way, workers) + ": as many die as are made");
					if (expected.empty()) { expected = answer; }
					check_eq(expected, answer, name_of(way, workers));
				}
			}
		});

		test("elements_a_worker_owns_are_written_where_they_are", [this]() {
			agree(R"(
				class Spark { float x = 0.0; float y = 0.0; int age = 0; string name = ""; array<float> trail = []; }
				array<Spark> sparks = []; for (int i = 0; i < 40; ++i) { Spark s = Spark(); s.x = i; s.y = -i; s.name = `s${i}`; sparks.push(s); }
				array<array<int>> grid = []; for (int i = 0; i < 12; ++i) { array<int> line = []; for (int k = 0; k < 9; ++k) { line.push(i * k); } grid.push(line); }
				float drag = 0.98;
				void move(Spark& s) {
					for (int i = 0; i < 5; ++i) { s.x = s.x * drag + s.y * 0.1; s.y -= 0.25; s.age += 1; if (s.age % 4 == 0) { s.name += "."; s.trail.push(s.x); } if (s.trail.size() > 3) { s.trail.pop(); s.trail[0] += 1.0; } }
				}
				string run() {
					for (int k = 0; k < 60; ++k) {
						parallel_for (auto& s : sparks) { move(s); }
						parallel_for (auto& line : grid) { for (int i = 1; i < 9; ++i) { line[i] = line[i - 1] + line[i] % 5; line[i] ^= 3; } int t = line[0]; line[0] = line[8] % 11; line[8] = t; }
					}
					string s = `${grid}`; for (int i = 0; i < 40; i += 3) { s += ` ${sparks[i].x} ${sparks[i].y} ${sparks[i].age} ${sparks[i].name} ${sparks[i].trail}`; }
					return s;
				}
				run())", "move");
		});

		test("a_throw_in_one_lane", [this]() {
			for (const char* const failure : { "throw `lane ${r}`;", "int z = r - 11; t = 5 / z;", "t = t + 9223372036854775807;", "array<int> none = []; t = none[r];", "deep(r);" }) {
				agree(std::string(R"(
					array<int> rows = []; for (int i = 0; i < 64; ++i) { rows.push(i); } array<int> base = [3, 4, 5]; int done = 0;
					void deep(int n) { if (n == 0) { throw "from below"; } deep(n - 1); }
					int work(int r) { int t = 1; for (int i = 0; i < 20; ++i) { t += base[i % 3] * r; if (r == 11 && i == 13) { )") + failure + R"( } } return t; }
					string run() { array<int> out = parallel_transform(rows, work); return `${out[11]}`; }
					run())", "work");
				agree(std::string(R"(
					array<int> rows = []; for (int i = 0; i < 64; ++i) { rows.push(i); } array<int> base = [3, 4, 5]; int done = 0;
					void deep(int n) { if (n == 0) { throw "from below"; } deep(n - 1); }
					int work(int r) { int t = 1; for (int i = 0; i < 20; ++i) { t += base[i % 3] * r; if (r == 11 && i == 13) { try { )") + failure + R"( } catch (e) { t = -t; } } } return t; }
					string run() { string s = ""; for (int k = 0; k < 30; ++k) { try { array<int> out = parallel_transform(rows, work); s += `${out[11]} ${out[12]};`; } catch (e) { s += "whole"; } base[0] += 1; } return s; }
					run())", "work");
			}
		});

		test("a_counted_loop_runs_its_blocks_as_the_serial_loop_runs", [this]() {
			// every header over one body, each statement run to its end, to an error at 43 and to one at 30
			const auto program = [](const std::string& a_loop) {
				std::string functions, calls;
				for (const char* const header : { "int i = 0; i < 100; i++", "int i = 99; i >= 0; --i", "int i = 3; i <= 97; i += 7", "int i = 98; i > 2; i -= 5", "int i = 0; i < 100; i += wide",
				                                  "int i = 98; i > 0; i += back", "auto i = 1; i <= 90; i -= back", "int i = 43; i < 44; ++i", "int i = 5; i < 5; ++i" }) {
					const std::string name = "run" + std::to_string(calls.size());
					functions += "void " + name + "() { " + a_loop + " (" + header + R"() {
						if (i % 4 == 1) { continue; }
						print(`at ${i}`);
						try { Loud held = Loud(i); if (i % 9 == 4 && stop < 0) { throw "body"; } out[i] += held.n; } catch (e) { out[i] -= 1; }
						for (int k = 0; k < 3; ++k) { if (i % 5 == k) { break; } out[i] += i * k; }
						out[i] += 7 / (i - stop);
					} }
					)";
					calls += "before = out; try { " + name + "(); } catch (e) { print(e); out = before; } ";   // other lanes had written elements past the one that raised
				}
				for (const char* const header : { "int i = 9223372036854775790; i < 9223372036854775807; i++", "int i = 9223372036854775700; i <= 9223372036854775790; i += 9",
				                                  "int i = -9223372036854775700; i > -9223372036854775807; i -= far" }) { calls += a_loop + " (" + header + ") { print(i); } "; }
				return R"(int stop = 0; class Loud { int n = 0; Loud(int a) { n = a; } ~Loud() { if (n % 9 == 4 && stop < 0) { throw `end of ${n}`; } } }
					array<int> out = []; for (int k = 0; k < 100; ++k) { out.push(k); } array<int> before = []; int wide = 4; int back = -3; int far = 6;
					)" + functions + "for (int at : [-1, 43, 30]) { stop = at; " + calls + "} `${out}`;";
			};
			alike(program("parallel_for"), story(program("for"), -2, 1));
			// a return inside a nested loop ends the element: the loop calls its body
			alike(R"(array<int> out = []; for (int k = 0; k < 90; ++k) { out.push(0); }
				parallel_for (int i = 88; i >= 0; i -= 2) { for (int k = 0; k < 9; ++k) { if (k == i % 9) { return; } out[i] += k; } print(i); }
				`${out}`;)", story(R"(array<int> out = []; for (int k = 0; k < 90; ++k) { out.push(0); }
				void body(int i) { for (int k = 0; k < 9; ++k) { if (k == i % 9) { return; } out[i] += k; } print(i); }
				for (int i = 88; i >= 0; i -= 2) { body(i); }
				`${out}`;)", -2, 1));
			// an element's draws are its own, and the objects bodies make are the program's in element order, as their class declared again finds them
			const std::string draws = R"(random R(11); class Made { int n = 0; }
				array<int> out = []; array<shared_ptr<Made>> made = []; for (int k = 0; k < 100; ++k) { out.push(0); made.push(null); }
				parallel_for (int i = 0; i < 100; ++i) { out[i] = R.next_int(0, 1000000) * 2 + R.next_int(0, 1); }
				parallel_for (int i = 0; i < 100; ++i) { shared_ptr<Made> one = make_shared<Made>(); one.n = i; made[i] = one; }
				int count = 0; int next() { return ++count; } `${out}`;)";
			alike(draws, story(draws, -2, 1));
			for (const int workers : { 1, 4, 8 }) {
				for (int way = -2; way < 3; ++way) {
					const auto e = engine_of(way, workers);
					e->execute(draws);
					e->execute("class Made { int n = 0; int born = next(); }");
					check_eq(int64_t(0), e->execute("int late = 0; for (int k = 0; k < 100; ++k) { if (made[k].born != k + 1 || made[k].n != k) { ++late; } } late;").as_int(), name_of(way, workers));
				}
			}
			// under a memory cap each body's count is its own: what the elements before it keep is not in it
			const std::string keeps = R"(array<array<int>> rows = [[], [], [], []];
				parallel_for (int i = 0; i < 4; ++i) { array<int> scratch = []; scratch.resize(60000); array<int> row = []; row.resize(20000); row[0] = i + scratch.size(); rows[i] = row; }
				`${rows[3][0]} ${rows[0].size()}`;)";
			alike(keeps, "printed\nreported\nanswered 60003 20000", 1u << 20);
		});

		test("a_walk_runs_its_blocks_as_the_serial_loop_runs", [this]() {
			// every variable over every kind of element; every second body draws from a random, so its loop says which element it is on
			struct kind { const char* element; const char* made; const char* shown; std::vector<const char*> writes; std::vector<const char*> reads; };
			const std::vector<kind> kinds = {
				{ "P", "P(i)", "`${e.n} ${e.x} ${e.at} ${e.kept}`",
				  { "e.x += 0.5; e.n = e.n + 2; e.step(0.25);", "bump(e.n); slide(e.at); twice(e); e.at.y = e.at.x * 2.0; e.kept.push(e.n);", "P& q = e; q.x = q.x + 1.0; math::vec2& v = e.at; v.x -= 3.0; float& f = e.x; f *= 2.0;",
				    "if (e.n % 4 == 1) { continue; } for (int k = 0; k < 5; ++k) { if (k == e.n % 5) { break; } e.x += k; } e = P(e.n + 1);", "try { if (e.n % 7 == 3) { throw `at ${e.n}`; } e.x = 1.0; } catch (m) { e.n = -1; }" },
				  { "print(e.x + e.sum() + look(e));", "P c = e; c.x += 1.0; print(c.x + c.at.y);", "print(e.x + others[(e.n + 1) % 100].x);" } },
				{ "Loud", "Loud(i)", "`${e.n} ${e.s}`", { "e.n += 1; e.s += `${e.n}`;", "e = Loud(e.n + 5);" }, { "print(e.n * 2 + e.s.size());", "Loud c = e; c.n = 9 * c.n + 4; print(c.n);" } },
				{ "shared_ptr<P>", "make_shared<P>(i)", "`${e.n} ${e.x} ${e.at}`", { "e->x += 2.0; e->step(0.5);", "bump(e->n); slide(e->at);" }, { "print(e->x + e->sum());", "shared_ptr<P> t = e; print(t->x);" } },
				{ "int", "i * 3", "`${e}`", { "e += 2; e = e * 3; bump(e);", "if (e % 2 == 0) { continue; } e = -e;" }, { "print(e * 2);" } },
				{ "float", "i * 0.25", "`${e}`", { "e += 2.5; e = math::sin(e) * 3.0;" }, { "print(e * 2.0);" } },
				{ "bool", "i % 3 == 0", "`${e}`", { "e = !e;" }, { "if (e) { print(e); }" } },
				{ "string", "`t${i}`", "`${e}`", { "e += \"y\"; e = e + `${e.size()}`;" }, { "print(e + \"!\");" } },
				{ "math::vec2", "math::vec2(i * 1.0, 2.0)", "`${e}`", { "e.x += 1.0; e = e * 2.0; slide(e);" }, { "print(e.y + e.length());" } },
				{ "array<int>", "[i, 2, 3]", "`${e}`", { "e[0] += 1; e.push(9); e[1] = e.size();", "e = [1, 2];" }, { "print(e[1] + e.size());" } },
				{ "var", "i % 3 == 0 ? 7 : i % 3 == 1 ? 2.5 : 9", "`${e}`", { "e = e * 2;", "e = \"text\";" }, { "print(`${e}`);" } },
			};
			const auto program = [](const kind& a_kind, bool a_writes, const std::string& a_loop) {
				const std::string element = a_kind.element;
				std::string functions, calls;
				int bodies = 0;
				const std::vector<std::string> variables = a_writes ? std::vector<std::string>{ element + "&", "auto&", "var&" } : std::vector<std::string>{ element + "&", "const " + element + "&", element, "auto&", "const auto&", "auto", "var" };
				for (const std::string& variable : variables) {
					for (const char* const body : a_writes ? a_kind.writes : a_kind.reads) {
						const std::string name = "run" + std::to_string(calls.size());
						functions += "void " + name + "() { " + a_loop + " (" + variable + " e : xs) { if (7 / (" + (bodies++ % 2 ? "R.next_int(0, 0) + " : "") + "stop) > 9) { print(stop); } " + body + " } }\n";
						calls += "xs = made(); try { " + name + "(); print(shown()); } catch (m) { print(m); } ";
					}
				}
				return R"(int stop = 1; random R(11);
					class P { int n = 0; float x = 0.0; math::vec2 at = math::vec2(1.0, 2.0); array<int> kept = []; P() {} P(int a) { n = a; x = a * 0.5; } void step(float dt) { x += dt; at.x += dt; n += 1; } float sum() { return x + at.x + n; } }
					class Q : P { int more = 3; Q(int a) : P(a) { more = a; } void step(float dt) override { x -= dt; more += 1; } }
					class Loud { int n = 0; string s = "s"; Loud() {} Loud(int a) { n = a; } ~Loud() { if (n % 81 == 40) { print(`end of ${n}`); } } }
					void bump(int& n) { n += 5; } void slide(math::vec2& v) { v.y += 1.5; } void twice(P& p) { p.x *= 2.0; } float look(const P& p) { return p.x + p.n; }
					array<P> others = []; for (int i = 0; i < 100; ++i) { others.push(P(i)); }
					array<)" + element + "> made() { array<" + element + "> all = []; for (int i = 0; i < 100; ++i) { all.push(" + a_kind.made + "); } return all; }\narray<" + element + "> xs = made();\n" +
				       "string shown() { string all = \"\"; for (const auto& e : xs) { all += " + a_kind.shown + " + \";\"; } return all; }\n" + functions + calls + " 1;";
			};
			for (const kind& each : kinds) {
				for (const bool writes : { true, false }) {
					const std::string expected = story(program(each, writes, "for"), -2, 1);
					check_true(expected.find("answered 1") != std::string::npos, expected);
					alike(program(each, writes, "parallel_for"), expected);
				}
			}
		});

		test("a_walk_beside_what_else_names_its_elements", [this]() {
			const std::string classes = R"(string log = ""; class T { int n = 0; string s = "s"; math::vec2 at = math::vec2(0.0, 1.0); T() {} T(int a) { n = a; } void step(int by) { n += by; s += `${by}`; at.x += by; } }
				class Noisy { int n = 0; int twice = 0; Noisy(int a) { for (int i = 0; i < 2; ++i) { twice += a; } n = a; } ~Noisy() { for (int i = 0; i < 2; ++i) { twice -= n; } } }
				array<T> made(int count) { array<T> all = []; for (int i = 0; i < count; ++i) { all.push(T(i)); } return all; }
				string told(const array<T>& all) { string text = ""; for (const T& t : all) { text += `${t.n}${t.s}${t.at.x} `; } return text; }
				)";
			// a loop beside its twin written with for: the elements, what else the program holds of them, and its later loops
			for (const char* const body : {
			         // references held before the loop follow the elements the lanes write and replace
			         "array<T> all = made(40); T& held = all[7]; int& number = all[9].n; string& text = all[11].s; LOOP (T& t : all) { t.step(2); if (t.n == 11) { t = T(500); } } held.n += 1; `${held.n} ${number} ${text} ${told(all)}`;",
			         // elements that share a string and a vector with each other and with a name of the program
			         "array<T> all = made(40); string shared = \"shared text of some length\"; math::vec2 spot = math::vec2(3.0, 4.0); for (T& t : all) { t.s = shared; t.at = spot; } LOOP (T& t : all) { t.s += \"!\"; t.at.x += t.n; } `${shared} ${spot} ${told(all)}`;",
			         "array<string> all = []; string shared = \"one\"; for (int i = 0; i < 40; ++i) { all.push(shared); } LOOP (string& t : all) { t += \"!\"; } shared += \"?\"; `${shared} ${all}`;",
			         // neighbours of another array, and a copy of the walked one
			         "array<T> all = made(40); array<T> before = all; const T& first = before[0]; LOOP (T& t : all) { t.n = t.n + before[(t.n + 1) % 40].n + before[39 - t.n].n + first.n; } `${told(all)} ${told(before)}`;",
			         "array<int> all = []; for (int i = 0; i < 40; ++i) { all.push(i); } LOOP (int t : all) { print(t + all[39 - t]); } LOOP (int& t : all) { t = t * t; } all.push(-1); `${all}`;",
			         // an element replaced by one whose constructor and destructor run script
			         "array<Noisy> all = []; for (int i = 0; i < 40; ++i) { all.push(Noisy(i)); } LOOP (Noisy& t : all) { t = Noisy(t.n + 1); Noisy more = t; more.n = 3; t.twice += more.twice; } string text = \"\"; for (const Noisy& t : all) { text += `${t.n}:${t.twice} `; } text;",
			         "array<shared_ptr<T>> all = []; for (int i = 0; i < 40; ++i) { all.push(make_shared<T>(i)); } shared_ptr<T> kept = all[4]; LOOP (shared_ptr<T>& t : all) { if (t->n % 3 == 0) { t = null; } else { t->step(1); } } string text = \"\"; for (auto& t : all) { text += t != null ? `${t->n}${t->s} ` : \"- \"; } `${text} ${kept->n}`;",
			         // one statement over arrays of several kinds
			         "void shown(var& xs) { LOOP (auto t : xs) { print(t); } } void raised(var& xs) { LOOP (auto t : xs) { t.n += 5; print(t.n); } } array<int> a = [1, 2, 3]; array<string> b = [\"x\", \"y\"]; array<float> c = [0.5, 1.5]; array<var> d = [1, \"two\", 3.5]; array<bool> f = [true, false]; for (int r = 0; r < 2; ++r) { shown(a); shown(b); shown(c); shown(d); shown(f); } array<T> p = made(5); array<shared_ptr<T>> h = [make_shared<T>(7), make_shared<T>(8)]; raised(p); raised(h); raised(p); `${told(p)} ${h[0]->n}`;",
			         // an empty array, one element, and more elements after the loop than before
			         "array<T> all = made(0); LOOP (T& t : all) { t.step(1); } all = made(1); LOOP (T& t : all) { t.step(1); } for (int i = 0; i < 30; ++i) { all.push(T(i)); } LOOP (T& t : all) { t.step(1); } told(all);",
			         // the first error, and the loop again after it
			         "array<T> all = made(40); int bad = 0; void run() { LOOP (T& t : all) { print(7 / (t.n - bad)); t.step(1); } } for (int at : [0, 1, 2, 90]) { bad = at; all = made(40); try { run(); } catch (e) { print(e); all = made(40); } } told(all);" }) {
				const auto spelled = [&classes, body](const std::string& a_loop) {
					std::string result = classes + body;
					for (size_t at = 0; (at = result.find("LOOP", at)) != std::string::npos;) { result.replace(at, 4, a_loop); }
					return result;
				};
				const std::string expected = story(spelled("for"), -2, 1);
				check_true(expected.find("static check failed") == std::string::npos && expected.find("parse failed") == std::string::npos, expected);
				alike(spelled("parallel_for"), expected);
			}
			// what a walk refuses: one object at two elements, and an array walked twice
			for (const char* const refused : { "array<shared_ptr<T>> all = []; for (int i = 0; i < 40; ++i) { all.push(make_shared<T>(i)); } all[30] = all[4]; parallel_for (shared_ptr<T>& t : all) { t->step(1); }",
			                                   "array<T> all = made(40); parallel_for (T& a, T& b : all, all) { a.n = b.n; }" }) {
				alike(classes + refused, story(classes + refused, -2, 1));
				check_true(story(classes + refused, -2, 1).find("parallel_for: ") != std::string::npos, refused);
			}
		});

		test("a_walk_whose_bodies_need_their_element_itself", [this]() {
			const std::string made = R"(random R(11); class T { int n = 0; string s = "s"; T(int a) { n = a; } void draw() { n = R.next_int(0, 1000000); if (n % 3 == 0) { n -= R.next_int(0, 9); } } ~T() { if (n % 1000 == 7) { print(n); } } }
				array<T> all = []; array<int> ints = []; for (int k = 0; k < 100; ++k) { all.push(T(k)); ints.push(k); }
				)";
			for (const char* const body : {
			         "parallel_for (T& t : all) { t.n = R.next_int(0, 1000000) * 2 + R.next_int(0, 1); } string text = \"\"; for (const T& t : all) { text += `${t.n} `; } `${text} ${R.next_int(0, 1000)}`;",
			         "parallel_for (auto& t : all) { t.draw(); for (int k : [1, 2]) { t.n += R.next_int(0, k); } } string text = \"\"; for (const T& t : all) { text += `${t.n} `; } text;",
			         "parallel_for (int t : ints) { print(R.next_int(0, 1000000) + t); } parallel_for (int& t : ints) { t += R.next_int(0, 1000000); } `${ints}`;",
			         "parallel_for (const T& t : all) { if (R.next_int(0, 9) > 7) { print(7 / (t.n - 43)); print(R.next_int(0, 99)); } if (t.n == 43) { throw `${R.next_int(0, 1000000)}`; } }" }) {
				const std::string expected = story(made + body, -2, 1);
				check_true(expected.find("parallel_for:") == std::string::npos, expected);
				alike(made + body, expected);
			}
			// under a memory cap each body's count is its own; the element that passes it raises, and the lanes before it stand
			const std::string rows = R"(array<array<int>> rows = []; for (int k = 0; k < 40; ++k) { rows.push([k]); } int bad = LAST;
				try { parallel_for (array<int>& row : rows) { array<int> scratch = []; scratch.resize(row[0] == bad ? 600000 : 60000); print(row[0] + scratch.size()); row[0] += 1; } } catch (e) { print(e); }
				`${rows[3]}`;)";
			for (const char* const last : { "-1", "3", "39" }) {
				std::string source = rows;
				source.replace(source.find("LAST"), 4, last);
				const std::string expected = story(source, -2, 1, 1u << 20);
				check_eq(std::string(last) != "-1", expected.find("memory cap exceeded") != std::string::npos, expected);
				alike(source, expected, 1u << 20);
			}
		});

		test("a_walk_finds_a_class_declared_again", [this]() {
			for (const int workers : { 1, 4, 8 }) {
				for (int way = -2; way < 3; ++way) {
					const auto e = engine_of(way, workers);
					e->execute(R"(class T { int n = 0; string s = "s"; T(int a) { n = a; } void step() { n += 1; } }
						array<T> all = []; for (int i = 0; i < 40; ++i) { all.push(T(i)); }
						void run() { parallel_for (T& t : all) { t.step(); t.s += "x"; } } run();)");
					e->execute("class T { math::vec2 at = math::vec2(1.0, 2.0); int n = 0; string s = \"s\"; T(int a) { n = a; } void step() { n += 10; at.x += n; } } run(); run();");
					check_eq(std::string("60 30 111.0 sxxx"), e->execute("`${all[39].n} ${all[9].n} ${all[39].at.x} ${all[0].s}`;").to_string(), name_of(way, workers));
				}
			}
		});

		test("an_endless_body_ends_at_the_step_budget", [this]() {
			for (const char* const loop : { "while (true) { n += r; }", "for (int i = 0; i >= 0; i = (i + 1) % 1000) { n = n ^ i; x = x * 0.5 + xs[i % 4]; }", "do { ++n; } while (n > 0);",
			                                "while (true) { try { n += xs.size(); } catch (e) { return 1; } }" }) {
				agree(std::string(R"(
					array<float> xs = [1.0, 2.0, 3.0, 4.0]; array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
					int spin(int r) { int n = 0; float x = 0.0; )") + loop + R"( return n; }
					string run() { try { array<int> out = parallel_transform(rows, spin); return "ended"; } catch (e) { return "caught"; } }
					run())", "spin", [](engine& a_engine) { a_engine.execution_step_budget(40); }, false);
			}
			// a counted loop's elements each count, whatever block they are in
			agree(R"(
				string run() { try { parallel_for (int i = 0; i < 9000000000000; ++i) { int k = i; } return "ended"; } catch (e) { return "caught"; } }
				run())", "<parallel_for>", [](engine& a_engine) { a_engine.execution_step_budget(40); }, false);
		});

		test("a_body_past_the_memory_cap", [this]() {
			const auto cap = [](engine& a_engine) { a_engine.memory_cap(4u << 20); };
			agree(R"(
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				int hoard(int r) { array<int> kept = []; for (int i = 0; i < 100000000; ++i) { kept.push(i); } return kept.size(); }
				string run() { array<int> out = parallel_transform(rows, hoard); return "ended"; }
				run())", "hoard", cap, false);
			agree(R"(
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				int churn(int r) { int t = 0; for (int i = 0; i < 300; ++i) { array<int> few = []; string s = ""; for (int k = 0; k < 100; ++k) { few.push(k); s += "ab"; } t += few.size() + s.size(); } return t; }
				string run() { array<int> out = parallel_transform(rows, churn); return `${out}`; }
				run())", "churn", cap);
		});

		test("a_host_function_called_in_a_worker", [this]() {
			std::atomic<int64_t> calls { 0 };
			agree(R"(
				array<int> rows = []; for (int i = 0; i < 32; ++i) { rows.push(i); } string word = "shared";
				string work(int r) {
					float t = 0.0; string s = "";
					for (int i = 0; i < 10; ++i) { t += host_mix(r, i * 0.5); if (i == r % 10) { s += host_text(word); } t += math::sin(t) + math::sqrt(i) + math::max(r, i) + math::abs(-i); }
					try { host_fails(r); } catch (e) { s += "failed"; }
					return `${s} ${t}`;
				}
				string run() { string all = ""; for (int k = 0; k < 20; ++k) { array<string> out = parallel_transform(rows, work); for (string s : out) { all += s; } } return all; }
				run())", "work", [&calls](engine& a_engine) {
				a_engine.add_function("host_mix", [&calls](int64_t a, double b) { calls.fetch_add(1); return a * 0.25 + b; });
				a_engine.add_function("host_text", [](const std::string& a) { return a + "!"; });
				a_engine.add_function("host_fails", [](int64_t a) -> int64_t { if (a % 3 == 0) { throw std::runtime_error("host"); } return a; });
			});
			check_eq(static_cast<int64_t>(0), calls.load() % 6400, "each program calls it as often");
		});

		test("a_worker_calls_the_programs_functions", [this]() {
			agree(R"(
				array<int> rows = []; for (int i = 0; i < 12; ++i) { rows.push(i); }
				array<int> table = [3, 1, 4, 1, 5, 9, 2, 6]; int bias = 2;
				class Spot { int x = 0; int y = 0; Spot(int a, int b) { x = a; y = b; } }
				int weigh(int a, float b) { int t = a + bias; for (int i = 0; i < 3; ++i) { t += i * a; if (t > 900) { t -= 7; } } return t + math::itrunc(b * 2.0); }
				int pick(const array<int>& from, int i) { int t = 0; while (t < 2) { ++t; } return from[i % from.size()] + t; }
				void grow(int& total, int by) { for (int i = 0; i < 2; ++i) { total += by; } }
				int down(int n, int acc) { if (n == 0) { return acc; } return down(n - 1, acc + n); }
				int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
				string tag(int n, const string& s) { string out = s; for (int i = 0; i < n % 3; ++i) { out += "."; } return out; }
				int across(const Spot& s, int k) { int t = s.x; for (int i = 0; i < 2; ++i) { t = t * k % 101 + s.y; } return t; }
				int left_out(int a, int by = 3) { int t = a; for (int i = 0; i < 2; ++i) { t += by; } return t; }
				var either(var v) { var kept = v; for (int i = 0; i < 2; ++i) { kept = kept + v; } return kept; }
				string work(int r) {
					int t = 0; string s = ""; Spot spot = Spot(r, 7);
					for (int i = 0; i < 30; ++i) {
						t += weigh(i, 0.75 * i) + pick(table, i + r) + across(spot, i);
						grow(t, i % 4);
						t += down(i % 6, 0) + fib(i % 7) + left_out(i) + left_out(i, r);
						if (i % 10 == 0) { s += tag(i, "t") + to_string(either(i)) + either("e"); }
					}
					return `${s}${t}`;
				}
				string run() { string all = ""; for (int k = 0; k < 4; ++k) { bias = k; array<string> out = parallel_transform(rows, work); for (string s : out) { all += s + " "; } } return all; }
				run())", "work");
		});

		test("an_error_below_a_called_function_in_a_worker", [this]() {
			const std::string program = R"(
				array<int> rows = []; for (int i = 0; i < 6; ++i) { rows.push(i); }
				array<int> table = [3, 1, 4, 1, 5];
				int reach(int i) { int t = 0; for (int k = 0; k < 2; ++k) { t += table[i + k]; } return t; }
				int middle(int i) { int t = 1; for (int k = 0; k < 2; ++k) { t += reach(i); } return t; }
				int forever(int n) { int t = n; for (int i = 0; i < 1; ++i) { t += forever(n + 1); } return t; }
				int work(int r) { int t = 0; for (int i = 0; i < 10; ++i) { t += middle(i / 3 + r / 5 * 2); } return t; }
				string run() { string s = ""; for (int k = 0; k < 2; ++k) { try { parallel_transform(rows, work); } catch (e) { s += e + "|"; } } return s; }
				string deep() { try { parallel_transform(rows, forever); } catch (e) { return `${e}`; } return "ended"; }
			)";
			agree(program + "run()", "work");
			agree(program + "parallel_transform(rows, work); 0", "work");
			for (int way = -1; way < 3; ++way) {   // the interpreter's own stack may end its recursion first
				check_eq(std::string("Maximum recursion depth exceeded - possible infinite recursion"), run(program + "deep()", way, 1), name_of(way, 1));
			}
		});

		test("a_worker_keeps_what_its_calls_found", [this]() {
			std::string expected;
			for (int way = -2; way < 3; ++way) {
				auto e = make_default_engine();
				e->set_backend(way == -2 ? backend_type::interpreter : backend_type::vm);
				if (way >= 0) {
					jai::detail::engine_access::register_vm(*e, true);
					jai::detail::engine_access::register_loops(*e, static_cast<loops>(way));
				}
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(1);
				const std::string turns = "{ int t = a; for (int i = 0; i < 3; ++i) { t += i * ";
				e->execute("int weigh(int a) " + turns + "a; } return t; } array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];"
				           "int work(int r) { int t = 0; for (int i = 0; i < 50; ++i) { t += weigh(i + r); } return t; }"
				           "string run() { array<int> out = parallel_transform(rows, work); return `${out}`; }");
				const auto before = jai::detail::engine_access::cells_counters(*e).general_named_calls;
				std::string answers = e->execute("run()").to_string() + e->execute("run()").to_string();
				const auto general = jai::detail::engine_access::cells_counters(*e).general_named_calls - before;
				if (static_cast<loops>(way) == loops::never) { check_true(general > 0 && general < 40, "of 800 calls the first at each site is the general one: " + std::to_string(general)); }
				e->execute("int weigh(int a) " + turns + "2; } return t; }");
				answers += e->execute("run()").to_string();
				if (way == -2) { expected = answers; }
				check_eq(expected, answers, name_of(way, 1));
			}
		});

		// an import between two regions keeps the worker and makes anew what class code calls in it: what the region's own code calls beside it stays
		test("a_function_the_region_and_a_class_call_after_an_import", [this]() {
			const std::pair<const char*, const char*> files[] = {
				{ "other_1", "int other_1(int a) { return a; }" }, { "other_2", "int other_2(int a) { return a; }" }, { "other_3", "int other_3(int a) { return a; }" }, { "other_4", "int other_4(int a) { return a; }" },
				{ "score", "int score(int r) { return r * 100; }" }, { "only", "int only(int r) { return r - 7; }" },
				{ "judge", "class Judge { int judge(int r) { return score(r) * 10 + only(r); } string say(int r) { return to_string(r) + \"?\"; } }" },
			};
			for (const auto& [name, text] : files) { std::ofstream(jai::foundry::test_temp_directory() / (std::string("pin_") + name + ".jai")) << text; }
			const auto finds = [](engine& e) { e.add_include_path(jai::foundry::test_temp_directory().string()); };
			const auto program = [](const std::string& a_region) {
				return R"(
					array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7]; array<string> out = ["", "", "", "", "", "", "", ""];
					int score(int r) { return r + 1; } int only(int r) { return r * 3; }
					class Judge { int judge(int r) { return score(r) + only(r); } string say(int r) { return to_string(r) + "!"; } }
					string both(int r) { Judge j = Judge(); return `${score(r)} ${j.judge(r)}`; }
					string text(int r) { Judge j = Judge(); return to_string(r) + j.say(r); }
					string through(int r) { Judge j = Judge(); return `${j.judge(r)}`; }
					string region() { )" + a_region + R"( return `${out}`; }
					string run() {
						string s = region() + region();
						for (string file : ["other_1", "other_2", "other_3", "score", "other_4", "judge", "only"]) { import("pin_" + file + ".jai"); s += `\n${file} ` + region() + region(); }
						return s;
					}
					run())";
			};
			for (const std::string body : { "both", "text", "through" }) {
				const std::string serial = run(program("for (int r : rows) { out[r] = " + body + "(r); }"), -2, 1, nullptr, finds);
				check_eq(size_t{0}, serial.find("["), "the serial loop runs: " + serial);
				for (const std::string& region : { "out = parallel_transform(rows, " + body + ");", "parallel_for (int r : rows) { out[r] = " + body + "(r); }" }) {
					check_eq(serial, run(program(region), -2, 1, nullptr, finds), "the interpreter: " + region);
					agree(program(region), "", finds);
				}
			}
			const std::string own = "parallel_for (int r : rows) { Judge j = Judge(); out[r] = `${score(r)} ${j.judge(r)}`; }";
			check_eq(run(program("for (int r : rows) { out[r] = both(r); }"), -2, 1, nullptr, finds), run(program(own), -2, 1, nullptr, finds), "the interpreter: " + own);
			agree(program(own), "", finds);
		});

		test("a_worker_takes_the_programs_small_functions_in", [this]() {
			const std::string leaves = agree(R"(
				array<int> rows = []; for (int i = 0; i < 12; ++i) { rows.push(i); }
				int bias = 2; float gain = 0.75; bool odd = true; const float LIMIT = 40.0; array<int> table = [3, 1, 4, 1, 5];
				int plain(int a, int b) { return a * 3 - b; }
				float scaled(float x, int k = 2) { float t = x * gain + k; if (t > LIMIT) { return LIMIT; } return odd ? t : 0.0 - t; }
				int nested(int a) { int t = plain(a, bias) + plain(bias, a); return t % 1000; }
				var twice(var v) { return v + v; }
				int looked(int i) { return table[i % table.size()] + bias; }
				int of(const array<int>& from, int i) { return from[i % from.size()]; }
				string work(int r) {
					int t = 0; float f = 0.0;
					for (int i = 0; i < 40; ++i) { t += plain(i, r) + nested(i + r) + looked(i) + of(table, i) + twice(i); f += scaled(i * 1.0) + scaled(f, i) + twice(0.5); }
					return `${t} ${f}`;
				}
				string run() {
					string all = "";
					for (int k = 0; k < 12; ++k) { array<string> out = parallel_transform(rows, work); for (string s : out) { all += s + ";"; } bias = bias * 3 - k; gain = gain - 0.3; odd = !odd; table.push(k); }
					return all;
				}
				run())", "work");
			check_true(leaves.find("LEAF_COUNT") != std::string::npos, "a worker's body takes in the functions that read the program's variables, as a plain loop's does: " + leaves);
			// one body run from the region's own code and from a class's, whose names live in two scopes of the worker
			const std::string shared = agree(R"(
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7]; int bias = 2;
				int leaf(int a) { return a * 2 + bias; }
				int score(int r) { int t = 0; for (int i = 0; i < 6; ++i) { t += leaf(i + r); } return t; }
				class Judge { int worth = 1; int judge(int r) { return score(r) + worth; } }
				int both(int r) { Judge j = Judge(); int t = 0; for (int i = 0; i < 3; ++i) { t += score(r + i) * 3 + j.judge(i); } return t; }
				string run() { string s = ""; for (int k = 0; k < 4; ++k) { s += `${parallel_transform(rows, both)}`; bias += k; } return s; }
				run())", "score");
			check_true(shared.find("LEAF_COUNT") != std::string::npos, "the shared body takes its leaf in: " + shared);
		});

		test("a_regions_own_body_takes_in_the_functions_it_calls", [this]() {
			// they read a global number, array and object and a static, under locals of the same names around the region; what they read changes and they are
			// declared again between regions, and an index past the end inside one is raised as its call raises it
			const std::string declared = R"(
				class Ink { static int kept = 3; float wind = 0.5; }
				int scale = 10; array<int> TAB = [1, 2, 3, 4]; Ink ink; Ink pale;
				int scaled(int v) { return v * scale; } int looked(int v) { return v + TAB[v & 3]; } float blown(int v) { return ink.wind * v; } int counted(int v) { return v + Ink::kept; } int past(int v) { return TAB[v]; }
				array<float> out; out.resize(300);
				string region() { int scale = 7; array<int> TAB = [100, 200]; Ink ink; ink.wind = 9.0;
					parallel_for (int i = 0; i < 300; ++i) { out[i] = scaled(i) + looked(i) + blown(i) + counted(i) + scale + TAB[i & 1] + ink.wind; }
					float sum = 0.0; for (float v : out) { sum += v; } return `${sum} ${out[299]}; `; })";
			const std::string leaves = agree(declared + R"(
				string run() { string s = region() + region(); scale = 11; TAB[2] = 50; ink.wind = 0.25; Ink::kept = 5; s += region(); TAB = [5, 6, 7, 8, 9]; ink = pale; return s + region(); }
				run())", "<parallel_for>");
			check_true(leaves.find("LEAF_COUNT") != std::string::npos, "the region's body takes the functions in: " + leaves);
			steps_agree({ declared + " 0;", "region() + region()", "int scaled(int v) { return v - scale; } region()", "region()", "scale = 3; int looked(int v) { return v * TAB[1]; } region() + region()",
			              "class Ink { static int kept = 30; float wind = 2.0; } region()" });
			agree(declared + R"(
				string past_the_end(int k) { try { parallel_for (int i = 0; i < 300; ++i) { out[i] = past(i % k); } } catch (e) { return `${e} `; } return `${out[299]} `; }
				past_the_end(4) + past_the_end(4) + past_the_end(5) + past_the_end(4))", "<parallel_for>");
		});

		test("an_error_in_a_function_a_worker_took_in", [this]() {
			const std::string program = R"(
				array<int> rows = []; for (int i = 0; i < 8; ++i) { rows.push(i); }
				int top = 9223372036854775807; int zero = 3;
				int over(int a) { return top - 4 + a; }
				int part(int a, int b) { return a / b; }
				int through(int a) { return part(a, a - zero) + over(a); }
				int work(int r) { int t = 0; for (int i = 0; i < 3; ++i) { t = through(r * 4 + i - 3) % 7; } return t; }
				string run() { string s = ""; for (int k = 0; k < 3; ++k) { try { parallel_transform(rows, work); } catch (e) { s += e + "|"; } zero += 1; } return s; }
			)";
			agree(program + "run()", "work");
			for (const char* const zero : { "3", "4" }) { agree(program + "zero = " + zero + "; parallel_transform(rows, work); 0", "work"); }
		});

		test("a_workers_method_leaves_its_bare_calls_to_the_receivers_class", [this]() {
			const std::string program = R"(
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7]; int bias = 2;
				int leaf(int a) { return a * 2 + bias; }
				class Judge { int worth = 1; int judge(int r) { int t = 0; for (int i = 0; i < 6; ++i) { t += leaf(i + r); } return t + worth; } }
				class Strict : Judge { int leaf(int a) { return a * 1000; } }
				int plain(int r) { Judge j = Judge(); return j.judge(r); }
				int strict(int r) { Strict j = Strict(); return j.judge(r); }
				string run() { string s = `${parallel_transform(rows, plain)}`; try { s += `${parallel_transform(rows, strict)}`; } catch (e) { s += e; } return s; }
				run())";
			agree(program, "judge");
			check_true(run(program, -2, 1).find("method 'leaf' was not admitted in this parallel body") != std::string::npos, "the class's own leaf is refused, and every mode answers as the interpreter");
		});

		// the worker and its code outlive the change: the region's own code does not name the function, a class's does
		test("a_function_a_worker_took_in_is_declared_again", [this]() {
			for (const int workers : { 1, 4 }) {
				std::string expected;
				for (int way = -2; way < 3; ++way) {
					std::mutex listed;
					int translated = 0;
					bool taken_in = false;
					auto e = make_default_engine();
					e->set_backend(way == -2 ? backend_type::interpreter : backend_type::vm);
					if (way >= 0) {
						jai::detail::engine_access::register_vm(*e, true);
						jai::detail::engine_access::register_loops(*e, static_cast<loops>(way));
					}
					jai::stdlib::register_all(*e);
					e->parallel_thread_count(static_cast<size_t>(workers));
					e->disassembly_sink([&](const std::string& a_text, const std::string&) {
						const std::lock_guard<std::mutex> held(listed);
						if (a_text.find("== reg score (") == 0) { ++translated; taken_in = a_text.substr(0, a_text.find("\n== ")).find("LEAF_COUNT") != std::string::npos; }
					});
					e->execute("class Low { int pad = 1; } array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7]; int bias = 2; int leaf(int a) { return a * 2 + bias; }"
					           "int score(int r) { int t = 0; for (int i = 0; i < 6; ++i) { t += leaf(i + r); } return t; }"
					           "class Judge : Low { int worth = 1; int judge(int r) { return score(r) + leaf(r) * 1000 + worth; } }"
					           "int by_class(int r) { Judge j = Judge(); return j.judge(r); } string run() { return `${parallel_transform(rows, by_class)}`; }");
					std::string answers = e->execute("run() + run()").to_string();
					for (const char* const change : { "bias = 5;", "int leaf(int a) { return a * 5 - bias; }", "bias = 6;", "int leaf(int a) { return a - bias * 7; }" }) {
						e->execute(change);
						answers += "\n" + e->execute("run()").to_string();
					}
					if (static_cast<loops>(way) == loops::never) { check_true(taken_in && translated == workers, "each worker keeps the one body that took the function in: " + std::to_string(translated) + (taken_in ? "" : ", without it")); }
					e->execute("class Low { int pad = 1; int leaf(int a) { return a * 7; } }");   // the method's bare name is its base's now
					answers += "\n" + e->execute("run()").to_string();
					if (way == -2) { expected = answers; }
					check_eq(expected, answers, name_of(way, workers));
				}
			}
		});

		// Declaring functions again makes the workers' copies again, many of them where another copy stood: a site that kept a function by its address
		// alone took one for the other (a Debug build asserts that a site holds what it compares; in Release some of these rounds always met one)
		test("no_site_takes_a_function_for_the_one_that_stood_at_its_address", [this]() {
			constexpr int functions = 32, rounds = 64;
			const auto declared = [](int a_round) {
				std::string result;
				for (int n = 0; n < functions; ++n) { result += "int leaf" + std::to_string(n) + "(int a) { return a + " + std::to_string(a_round * 100 + n) + "; } "; }
				return result;
			};
			std::string calls;
			for (int n = 0; n < functions; ++n) { calls += (n ? " + leaf" : "leaf") + std::to_string(n) + "(r)"; }
			for (const int workers : { 1, 4 }) {
				auto e = make_default_engine();
				e->set_backend(backend_type::vm);
				jai::detail::engine_access::register_vm(*e, true);
				jai::stdlib::register_all(*e);
				e->parallel_thread_count(static_cast<size_t>(workers));
				e->execute("array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7]; " + declared(0) + "int score(int r) { return " + calls + "; }"
				           "class Judge { int worth = 0; int judge(int r) { return score(r) + worth; } } int by_class(int r) { Judge j = Judge(); return j.judge(r); }"
				           "string run() { return `${parallel_transform(rows, by_class)}`; }");
				for (int round = 0; round < rounds; ++round) {
					if (round) { e->execute(declared(round)); }
					std::string expected;
					for (int r = 0; r < 8; ++r) { expected += (r ? ", " : "[") + std::to_string(functions * (r + round * 100) + functions * (functions - 1) / 2); }
					check_eq(expected + "]", e->execute("run()").to_string(), std::to_string(workers) + " workers, round " + std::to_string(round));
				}
			}
		});

		// what a plain loop's body does for a call, a constructor and an operator, a worker's does by the same code
		test("a_worker_takes_methods_operators_and_constructions_in", [this]() {
			const std::string leaves = agree(R"(
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; }
					V operator+(const V& o) { return V(x + o.x, y + o.y); }
					V operator*(float k) { return V(x * k, y * k); }
					V add(const V& o, float k) { return V(x + o.x * k, y + o.y * k); }
					float sum() { return x + y; }
					void grow(float k) { x += k; y -= k * bias; }
				}
				float bias = 0.5;
				V blend(const V& a, const V& b) { return V((a.x + b.x) * 0.5, (a.y + b.y) * bias); }
				array<int> rows = []; for (int i = 0; i < 24; ++i) { rows.push(i); }
				string work(int r) {
					V a = V(r, 1.0); V b = V(0.5, r * 0.25); float t = 0.0;
					for (int i = 0; i < 12; ++i) { V c = a + b; V d = a * 0.5 + b * 2.0; V e = a.add(b, 0.25); V f = blend(c, d); t += c.sum() + d.sum() + e.sum() + f.x - f.y; a.grow(0.125); }
					return `${t} ${a.x} ${a.y}`;
				}
				string run() { string s = ""; for (int k = 0; k < 6; ++k) { array<string> out = parallel_transform(rows, work); for (string o : out) { s += o + ";"; } bias = bias * 1.5 - k * 0.125; } return s; }
				run())", "work");
			for (const char* const word : { "GUARD_CLASS", "INLINED_FIELD", "INLINED_NEW" }) { check_true(leaves.find(word) != std::string::npos, std::string("a worker's body takes a method, an operator and a construction in: ") + word + "\n" + leaves); }
		});

		// a statement over arrays of other classes pins other methods at each turn: a call answers for the class it meets, and a leaf wakes with its class
		test("arrays_of_other_classes_take_turns_in_one_statement", [this]() {
			agree(R"(
				class Tree { float h = 1.0; int n = 0; float reach(float k) { return h * k; } void grow(float k) { h += reach(k); ++n; } }
				class Oak : Tree { float reach(float k) override { return h * k * 2.0; } }
				class Elm : Tree { int rings = 3; float reach(float k) override { return rings - h * k; } }
				array<Tree> planted(int kind) {
					array<Tree> r = [];
					for (int i = 0; i < 24; ++i) {
						int k = kind == 3 ? i % 3 : kind;
						if (k == 0) { Tree t; t.h = i * 0.5; r.push(t); } else if (k == 1) { Oak t; t.h = i * 0.25; r.push(t); } else { Elm t; t.h = i * 0.125; r.push(t); }
					}
					return r;
				}
				void season(array<Tree>& trees) { parallel_for (Tree& t : trees) { for (int k = 0; k < 5; ++k) { t.grow(0.125); t.h = t.reach(0.5) + t.n; } } }
				string told(const array<Tree>& trees) { string s = ""; for (const Tree& t : trees) { s += `${t.h} ${t.n};`; } return s; }
				string run() {
					array<Tree> a = planted(0); array<Tree> b = planted(1); array<Tree> c = planted(2); array<Tree> d = planted(3); string s = "";
					for (int round = 0; round < 12; ++round) {
						if (round % 4 == 0) { season(a); s += told(a); } if (round % 4 == 1) { season(b); s += told(b); }
						if (round % 4 == 2) { season(d); s += told(d); } if (round % 4 == 3) { season(c); s += told(c); }
					}
					return s;
				}
				run())", "");
		});

		// a site keeps the method, the operator and the constructor it met, each by its address: none outlives the class it was met in
		test("classes_a_worker_met_are_declared_again", [this]() {
			const char* const program = R"(
				array<Tree> ts = []; for (int i = 0; i < 16; ++i) { if (i % 2 == 0) { Tree t; t.h = i; ts.push(t); } else { Oak t; t.h = i; ts.push(t); } }
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				int score(int r) { Mark a = Mark(); Mark b = Mark(); b.v = r; int t = 0; for (int i = 0; i < 4; ++i) { Sum c = a + b; t += c.v * i + a.v; } return t; }
				string run() {
					parallel_for (Tree& t : ts) { for (int k = 0; k < 4; ++k) { t.grow(k); } }
					string s = `${parallel_transform(rows, score)}`; for (const Tree& t : ts) { s += ` ${t.h}`; } return s;
				})";
			const char* const changes[] = {
				"class Tree { float h = 1.0; float reach(int k) { return h * 0.5 + k; } void grow(int k) { h = reach(k); } } class Oak : Tree { float ring = 2.0; }"
				"class Sum { int v = 1; Sum operator+(const Sum& o) { Sum m; m.v = v + o.v; return m; } } class Mark : Sum { }",
				"class Oak : Tree { float ring = 2.0; float reach(int k) override { return h - ring * k; } }",   // an override comes
				"class Tree { float h = 1.0; int seen = 0; float reach(int k) { return h * 0.25 - k; } void grow(int k) { h = reach(k) + 1.0; ++seen; } }",   // the base changes
				"class Mark : Sum { Mark() { v = 5; } Sum operator+(const Sum& o) override { Sum m; m.v = v * o.v; return m; } }",   // a constructor and an operator of its own
				"class Mark : Sum { Mark(int a = 3) { v = a; } Sum operator+(const Sum& o) override { Sum m; m.v = v * 2 - o.v; return m; } }",
				"class Tree { float h = 1.0; float reach(int k) { return h + k; } void grow(int k) { h = 0.5 * reach(k) - k; } }",
				"class Oak : Tree { float ring = 2.0; }",
			};
			for (const int workers : { 1, 4 }) {
				std::string expected;
				for (int way = -2; way < 3; ++way) {
					const auto e = engine_of(way, workers);
					std::string answers;
					for (const char* const change : changes) {
						try {
							e->execute(change);
							if (change == changes[0]) { e->execute(program); }
							for (int region = 0; region < 3; ++region) { answers += e->execute("run()").to_string() + "\n"; }
						} catch (const std::exception& error) { answers += std::string(error.what()) + "\n"; }
					}
					if (way == -2) { expected = answers; }
					check_eq(expected, answers, name_of(way, workers));
				}
			}
		});

		test("an_error_in_a_method_a_worker_took_in", [this]() {
			agree(R"(
				class Cell { int v = 0; int share(int n) { return 100 / (n - v); } void put(int k) { v = share(k); } Cell operator/(int k) { Cell c; c.v = v / k; return c; } }
				array<Cell> cs = []; for (int i = 0; i < 12; ++i) { Cell c; c.v = i; cs.push(c); }
				string tell() { string s = ""; for (const Cell& c : cs) { s += `${c.v} `; } return s; }
				void go(int k) { parallel_for (Cell& c : cs) { for (int i = 0; i < 3; ++i) { try { c.put(k + i); } catch (e) { c.v = 7 + i; } } } }
				string run() {
					go(5); string s = tell(); go(7); s += tell();
					try { parallel_for (Cell& c : cs) { c.put(9); } } catch (e) { s += e; }
					try { parallel_for (Cell& c : cs) { Cell d = c / (c.v - 7); c.v = d.v; } } catch (e) { s += e; }
					return s + tell();
				}
				run())", "");
			agree(R"(
				class Cell { int v = 0; int share(int n) { return 100 / (n - v); } } array<Cell> cs = []; for (int i = 0; i < 12; ++i) { Cell c; c.v = i; cs.push(c); }
				parallel_for (Cell& c : cs) { for (int i = 0; i < 3; ++i) { c.v = c.share(9 + i); } } 0)", "");
		});

		// one name in the body, in a class's code and in the program
		test("a_methods_names_are_its_classs_own_in_a_worker", [this]() {
			agree(R"(
				int scale = 3; array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				class P { int v = 0; P(int a) { v = a; } int times(int k) { return v * scale * k; } P next() { return P(v + scale); } }
				int work(int r) { int scale = r + 100; P p = P(r); int t = 0; for (int i = 0; i < 4; ++i) { P q = p.next(); t += q.times(i) + scale; } return t; }
				string local() { int scale = 1000; array<int> out = rows; parallel_for (int& o : out) { P p = P(o); o = p.next().times(2) + scale; } return `${out}`; }
				string run() { string s = ""; for (int k = 0; k < 4; ++k) { s += `${parallel_transform(rows, work)}` + local(); scale += k; } return s; }
				run())", "work");
		});

		// a class with no constructor, with several, over a base, with fields of its own to fill, by name, by declaration and by handle; class values
		// passed by value, one of them the program's; an overloaded function beside them
		test("a_worker_constructs_as_a_plain_loop_does", [this]() {
			agree(R"(
				class Plain { float x = 1.5; int n = 2; bool on = true; }
				class Named { string name = "none"; int n = 3; array<int> marks = [1, 2]; }
				class V { float x = 0.0; float y = 0.0; V() { x = 7.0; } V(float a) { x = a; y = a; } V(float a, float b) { x = a; y = b; } V operator+(V o) { return V(x + o.x, y + o.y); } }
				class Ring { int n = 0; int turns = 0; Ring(int a) { for (int i = 0; i < a; ++i) { n += i; ++turns; } } }
				class Edge : V { V to = V(1.0); string tag = "e"; Edge(float a, string t) : V(a, a * 2.0) { tag = t; to = V(a) + V(1.0, 2.0); } }
				class Node { int v = 0; shared_ptr<Node> next; Node(int a) { v = a; } Node(int a, shared_ptr<Node> n) { v = a; next = n; } }
				float gauge(V a, V b) { a.x += 1.0; return a.x * b.y - a.y * b.x; }
				int kind(int a) { return a + 1; } int kind(string s) { return s.size() * 100; } int kind(V v) { return cast<int>(v.x) + 1000; }
				V eye = V(0.5, 0.25);
				array<int> rows = []; for (int i = 0; i < 24; ++i) { rows.push(i); }
				string work(int r) {
					string s = ""; float t = 0.0; int n = 0;
					for (int i = 0; i < 9; ++i) {
						Plain p; p.x += i; Named m; m.name += `${i}`; m.marks.push(r); V a; V b(r); V c(r, i); V d = V(i) + c; Ring g(i); Edge e(r + i, `t${i}`);
						shared_ptr<Node> tail = make_shared<Node>(r + i); shared_ptr<Node> head = make_shared<Node>(i, tail); shared_ptr<Plain> held = make_shared<Plain>(); held.n = i;
						auto grown = new V(i, r);
						t += p.x + a.x + b.y * c.x - d.y + e.to.x + e.y + gauge(c, d) + gauge(eye, c) + grown.x; n += m.marks[2] + g.n + g.turns + head.next.v + held.n + kind(i) + kind(m.name) + kind(c);
						if (i == r % 9) { s += m.name + e.tag + `${m.marks} ${p.n}`; }
					}
					return `${s} ${t} ${n}`;
				}
				string run() { string s = ""; for (int k = 0; k < 4; ++k) { array<string> out = parallel_transform(rows, work); for (string o : out) { s += o + ";"; } eye.x += 0.5; } return s; }
				string plain() { string s = ""; for (int k = 0; k < 4; ++k) { for (int r : rows) { s += work(r) + ";"; } eye.x += 0.5; } return s; }
				string a = run(); eye.x = 0.5; string b = plain();
				`${a == b} ${a} ${eye.x}`)", "work");
			agree(R"(
				class Leaf { float x = 0.0; float y = 0.0; Leaf(float a, float b) { x = a; y = b; } }
				class Tree { array<Leaf> leaves = []; int n = 0; void bud(int k) { for (int i = 0; i < k; ++i) { leaves.push(Leaf(i, n)); leaves.push(Leaf(n, k)); ++n; } }
					float sum() { float t = 0.0; for (const Leaf& l : leaves) { t += l.x * 2.0 - l.y; } return t; } }
				array<Tree> trees = []; for (int i = 0; i < 12; ++i) { Tree t; t.n = i; trees.push(t); }
				for (int k = 0; k < 6; ++k) { parallel_for (Tree& t : trees) { t.bud(5); if (t.n % 3 == 0) { t.leaves.clear(); } } }
				string s = ""; for (const Tree& t : trees) { s += `${t.sum()} ${t.leaves.size()};`; } s)", "");
		});

		// the construction a make_shared starts knows the handle it yields on whichever thread it runs; a class value's has none to hand out
		test("a_constructor_hands_out_its_object_in_a_body", [this]() {
			agree(R"(
				class Node { int v = 0; weak_ptr<Node> me; shared_ptr<Node> kept;
					Node(int a) { v = a; shared_ptr<Node> s = this; me = s; if (a % 2 == 0) { kept = make_shared<Node>(a + 1); } }
					int seen() { shared_ptr<Node> h = me.lock(); return h ? h.v : -1; } }
				class Bad { int v = 0; weak_ptr<Bad> me; Bad(int a) { v = a; shared_ptr<Bad> s = this; me = s; } }
				array<int> rows = []; for (int i = 0; i < 32; ++i) { rows.push(i); }
				int one(int r) { int t = 0; for (int i = 0; i < 6; ++i) { shared_ptr<Node> n = make_shared<Node>(r + i); t = t * 10 + n.seen() + (n.kept ? n.kept.seen() : 0); } return t; }
				int two(int r) { Bad b(r); return b.v; }
				string run() {
					array<int> plain = []; for (int r : rows) { plain.push(one(r)); }
					string s = `${plain}`; s += `${s == to_string(parallel_transform(rows, one))}`;
					try { s += to_string(two(3)); } catch (e) { s += e; } try { s += to_string(parallel_transform(rows, two)); } catch (e) { s += e; }
					return s;
				}
				run())", "");
		});

		// a site keeps a class's constructor and a set of overloads by their addresses, and a by-value parameter the proof that it is only read
		test("constructors_and_overloads_a_worker_met_are_declared_again", [this]() {
			const char* const program = R"(
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				int score(int r) {
					int t = 0;
					for (int i = 0; i < 5; ++i) { Mark m(r + i); shared_ptr<Mark> h = make_shared<Mark>(r); Leaf l; t += weigh(m, i) * 10 + h.v + l.v + pick(r) + pick("a") + m.v; }
					return t;
				}
				string run() { return `${parallel_transform(rows, score)}`; })";
			const char* const changes[] = {
				"class Mark { int v = 1; Mark(int a) { v = a; } } class Leaf { int v = 0; } int pick(int a) { return a; } int pick(string s) { return 50; } int weigh(Mark m, int k) { return m.v + k; }",
				"class Mark { int v = 1; int w = 2; Mark(int a) { w = a; v = a * 2; } }",
				"class Mark { int v = 1; Mark(int a, int b = 4) { v = a + b; } }",
				"int weigh(Mark m, int k) { m.v += k; return m.v; }",   // it writes its own copy now
				"class Mark { int v = 1; Mark(int a) { v = a; } Mark(string s) { v = 9; } }",
				"class Leaf { int v = 5; Leaf() { v = 6; } }",
				"int pick(int a) { return a * 3; } int pick(string s) { return 51; }",
				"class Mark { int v = 1; Mark(int a) { v = a; } ~Mark() { v = 0; } }",
				"int weigh(Mark m, int k) { return m.v - k; }",
				"class Leaf { int v = 8; }",
			};
			for (const int workers : { 1, 4 }) {
				std::string expected;
				for (int way = -2; way < 3; ++way) {
					const auto e = engine_of(way, workers);
					std::string answers;
					for (const char* const change : changes) {
						try {
							e->execute(change);
							if (change == changes[0]) { e->execute(program); }
							for (int region = 0; region < 3; ++region) { answers += e->execute("run()").to_string() + "\n"; }
						} catch (const std::exception& error) { answers += std::string(error.what()) + "\n"; }
					}
					if (way == -2) { expected = answers; }
					check_eq(expected, answers, name_of(way, workers));
				}
			}
		});

		// C::n, ns::n, ns::f(x) and what stands in them, bare in a method and by their names, read by a plain loop and by lanes in turn while the program
		// writes them, grows them and declares their functions and their class again: a site's row holds the region's copy, never the last one's
		test("a_worker_reads_statics_and_namespace_names_as_they_stand", [this]() {
			steps_agree({
				R"JAI(class Color { float r = 0.0; float g = 0.0; Color(float a, float b) { r = a; g = b; } float sum() { return r + g; } }
				class Ink { static const float K = 1.5; static float M = 4.0; static Color WHITE = Color(1.0, 2.0); static array<float> STEPS = [1.0, 2.0, 3.0]; static string NAME = "white"; static int kept = 7;
					float r = 1.0; float by() { return r * K + M + WHITE.g + STEPS[2]; } int hidden() { return kept + Ink::kept; } }
				class Deep : Ink { float mine() { return K + M + Deep::M; } }
				enum Tone { Low = 3, High = 9 }
				namespace util { const float SCALE = 2.0; float free_scale = 3.0; const Color DARK = Color(0.5, 0.25); string tag = "dark"; float half(float v) { return v * 0.5; } float scaled(float v) { return half(v) * SCALE * free_scale; }
					namespace inner { int deep = 5; int twice(int x) { return x * 2 + deep; } } }
				float take(const Color& c) { return c.sum(); } float by_value(Color c) { c.r += 1.0; return c.r; }
				class Job { float x = 0.0; int n = 0; string s = "";
					void go(int from) { Ink ink; Deep deep; for (int i = from; i < from + 12; ++i) { x += Ink::K * i + Ink::M + util::SCALE + util::free_scale; x += Ink::WHITE.r + take(Ink::WHITE) + take(util::DARK) + by_value(Ink::WHITE) + Ink::WHITE.sum();
						x += Ink::STEPS[i % 3] + Ink::STEPS.size() + util::half(x * 0.001) + util::scaled(i) + ink.by() + deep.mine(); n += ink.hidden() + util::inner::twice(i) + cast<int>(Tone::High) + util::inner::deep; const Color& dark = util::DARK; x += dark.g; }
						Color own = Ink::WHITE; own.r = from; x += own.sum(); s = Ink::NAME + util::tag; } }
				array<Job> one; array<Job> two; array<int> at; for (int i = 0; i < 24; ++i) { one.push(Job()); two.push(Job()); at.push(i); }
				string both() { for (int k = 0; k < 24; ++k) { one[k].go(k); one[k].x += Ink::M + util::free_scale + util::half(k); } parallel_for (Job& job, int& k : two, at) { job.go(k); job.x += Ink::M + util::free_scale + util::half(k); }
					string result = ""; for (int k = 0; k < 24; ++k) { if (one[k].x != two[k].x || one[k].n != two[k].n || one[k].s != two[k].s) { return `unlike at ${k}: ${one[k].x} ${two[k].x} ${one[k].n} ${two[k].n} ${two[k].s}`; } } return `${two[7].x} ${two[7].n} ${two[7].s}`; }
				0;)JAI",
				R"JAI(both() + "|" + both())JAI",
				R"JAI(util::free_scale = 30.0; Ink::M = 40.0; Ink::WHITE.r = 7.0; Ink::STEPS[1] = 9.0; Ink::NAME = "pale"; util::tag = "night"; util::inner::deep = 6; both())JAI",
				R"JAI(namespace util { float half(float v) override { return v * 0.25; } } both())JAI",
				R"JAI(Ink::STEPS.push(4.0); Ink::WHITE = Color(3.0, 5.0); both())JAI",
				R"JAI(class Ink { static const float K = 11.5; static float M = 4.0; static Color WHITE = Color(1.0, 2.0); static array<float> STEPS = [1.0, 2.0, 3.0]; static string NAME = "white"; static int kept = 9; float r = 1.0; float by() { return r * K + M + WHITE.g + STEPS[2]; } int hidden() { return kept + Ink::kept; } } both())JAI" });
		});

		// a call that leaves its last arguments out: functions, a namespace's, methods with an override, constructors over a base, one with a loop, one
		// that calls itself, beside the calls that give them all; what the defaults read and call changes, and the declarations with them
		test("a_worker_makes_calls_that_leave_arguments_out", [this]() {
			steps_agree({
				R"JAI(int bias = 3; int low = 5; int triple(int v) { return v * 3; }
				int plus(int a, int b = 10) { return a + b; } int after(int a, int b = triple(4), int c = bias) { return a * b + c; } int from_first(int a, int b = 100 / low) { return a - b; }
				int looped(int a, int n = 4) { int s = 0; for (int i = 0; i < n; ++i) { s += a + i; } return s; } int down(int n, int held = 0) { return n == 0 ? held : down(n - 1, held + n); }
				int pick(int a) { return a; } int pick(string s, int n = 2) { return s.size() * n; } string named(int a, string s = "none") { return `${a}${s}`; }
				namespace util { int plus(int a, int b = 20) { return a + b; } }
				class Tint { float r = 1.0; float g = 2.0; Tint(float a, float b = 0.5) { r = a; g = b; } } float lit(const Tint& t, const Tint& by = Tint(2.0, 3.0)) { return t.r * by.r + t.g * by.g; }
				class Shape { int w = 1; Shape(int a, int b = 2) { w = a * b; } int area(int k, int by = 3) { return w * k + by; } int swept(int n = 3) { int s = 0; for (int i = 0; i < n; ++i) { s += w; } return s; } }
				class Box : Shape { int h = 0; Box(int a, int c = 5) : Shape(a) { h = c; } int area(int k, int by = 7) override { return w * k * h + by; } }
				class Job { int n = 0; float x = 0.0; string s = "";
					int own(int a, int b = 6) { return a * b + n % 7; }
					void go(int from) { Shape a(from); Box b(from); Box c(from, 9); for (int i = from; i < from + 12; ++i) { n += plus(i) + plus(i, 1) + after(i) + after(i, 2) + after(i, 2, 1) + from_first(i) + looped(i) + looped(i, 2) + down(i % 5);
						n += pick(i) + pick("abc") + pick("abc", i) + util::plus(i) + a.area(i) + b.area(i) + c.area(i, 1) + a.swept() + b.swept(2) + own(i) + own(i, 2) + this.own(1); Tint t(i); x += lit(t) + lit(t, t) + Tint(i).g + Shape(i).w; auto h = make_shared<Box>(i); n += h.area(2) + h.h; }
						s = named(from) + named(from, "x"); } }
				array<Job> one; array<Job> two; array<int> at; for (int i = 0; i < 24; ++i) { one.push(Job()); two.push(Job()); at.push(i); }
				string both() { for (int k = 0; k < 24; ++k) { one[k].go(k); one[k].n += plus(k) + util::plus(k) + one[k].own(k); } parallel_for (Job& job, int& k : two, at) { job.go(k); job.n += plus(k) + util::plus(k) + job.own(k); }
					for (int k = 0; k < 24; ++k) { if (one[k].x != two[k].x || one[k].n != two[k].n || one[k].s != two[k].s) { return `unlike at ${k}: ${one[k].x} ${two[k].x} ${one[k].n} ${two[k].n} ${two[k].s}`; } } return `${two[7].x} ${two[7].n} ${two[7].s}`; }
				0;)JAI",
				R"JAI(both() + "|" + both())JAI",
				R"JAI(bias = 5; both())JAI",
				R"JAI(int plus(int a, int b = 1000) { return a + b; } both())JAI",
				R"JAI(namespace util { int plus(int a, int b = 2000) override { return a - b; } } both())JAI",
				R"JAI(int triple(int v) { return v * 7; } both())JAI",
				R"JAI(class Shape { int w = 1; Shape(int a, int b = 4) { w = a * b; } int area(int k, int by = 30) { return w * k + by; } int swept(int n = 5) { int s = 0; for (int i = 0; i < n; ++i) { s += w; } return s; } } both())JAI",
				R"JAI(string said = ""; low = 0; array<int> bad = [3, 2, 1, 4]; try { for (int& v : bad) { v = from_first(v); } } catch (e) { said = `${e}`; } try { parallel_for (int& v : bad) { v = from_first(v); } } catch (e) { said += ` | ${e}`; } said)JAI" });
		});

		// the engine writes the loop around a body: its counters are ints whatever operators the program's classes have
		test("a_class_with_a_less_than_leaves_a_worker_its_counted_loop", [this]() {
			const std::string made = "class G { int y = 1; bool operator<(const G& o) { return y < o.y; } }\n";
			for (const auto& [loop, body] : std::initializer_list<std::pair<std::string, std::string>>{ { "parallel_for (int i = 0; i < 40; i++) { xs[i] = i * 3; }", "<parallel_for>" }, { "parallel_for (int& x : xs) { x = x * 3; }", "<parallel_for>" },
			       { "parallel_for (auto x, int& y : xs, ys) { y = x * 3; }", "<parallel_for>" }, { "ys = parallel_transform(xs, tripled);", "__jai_parallel_tchunk" }, { "ys[0] = parallel_reduce(xs, 0, added, added);", "added" } }) {
				const std::string rest = "int tripled(int v) { return v * 3; } int added(int a, int b) { return a + b; } array<int> xs = []; array<int> ys = []; for (int i = 0; i < 40; ++i) { xs.push(i); ys.push(0); } void run() { " + loop + " } run(); run(); `${xs} ${ys}`;";
				const std::string plain = agree(rest, body), sorted = agree(made + rest, body);
				check_eq(plain.find(" 0 escapes") != std::string::npos, sorted.find(" 0 escapes") != std::string::npos, loop);
				check_true(sorted.find("CAST") == std::string::npos, loop + " converts its counters");
			}
		});

		// what a plain loop's body takes in of a call, a worker's does: none of these calls enters a frame
		test("a_worker_takes_in_calls_of_namespace_functions_and_with_arguments_left_out", [this]() {
			const std::string program = R"(
				class Tint { float r = 1.0; float g = 2.0; Tint(float a, float b = 0.5) { r = a; g = b; } float lit(float k, float by = 3.0) { return r * k + g * by; } }
				float with(float a, float b = 2.0) { return a * b; }
				namespace util { float half(float v) { return v * 0.5; } float near(float v, float by = 1.0) { return v + by; } }
				array<int> rows = [0, 1, 2, 3, 4, 5, 6, 7];
				float work(int r) { float t = 0.0; Tint a(r); for (int i = 0; i < 60; ++i) { t += CALL; } return t; }
				string run() { string s = ""; for (int k = 0; k < 3; ++k) { s += `${parallel_transform(rows, work)}`; } return s; }
				run())";
			for (const std::string call : { "with(i, 3.0)", "with(i)", "a.lit(i, 1.0)", "a.lit(i)", "util::half(i)", "util::near(i)", "util::near(i, 2.0)" }) {
				std::string source = program;
				source.replace(source.find("CALL"), 4, call);
				check_true(agree(source, "work").find("LEAF_COUNT") != std::string::npos, call + " enters a frame in a worker");
			}
		});

		// a call of an overloaded name keeps the set its own body is a member of
		test("overloads_that_call_each_other_end_with_their_engine", [this]() {
			for (int way = -1; way < 3; ++way) {
				auto e = engine_of(way, 2);
				check_eq(std::string("[17, 20, 23, 26] 10"), e->execute(R"(
					int down(int n, int k) { if (n <= 0) { return k; } return down(n - 1, "x") + 1; } int down(int n, string s) { if (n <= 0) { return 7; } return down(n - 1, n) + 2; }
					array<int> rows = [0, 1, 2, 3]; int row(int r) { return down(r + 6, r) + down(r, "a"); }
					`${parallel_transform(rows, row)} ${down(6, 0)}`)").to_string());
				const script_value* const named = jai::detail::engine_access::get_global_environment(*e)->get_value_ptr(jai::detail::engine_access::get_symbolizer(*e)->intern("down"));
				const script_callable* const set = named ? jai::detail::script_callable_of(*named, e.get()) : nullptr;
				check_true(set && set->overloads(), "down names a set of overloads");
				const std::weak_ptr<const function_overload_set> held = set ? set->overloads() : nullptr;
				e.reset();
				check_true(held.expired(), "overloads their own code kept: " + name_of(way, 2));
			}
		});

		// what a body makes and hands on is the program's after the join
		test("objects_a_worker_makes_leave_the_body", [this]() {
			agree(R"(
				class Leaf { int v = 0; Leaf(int a) { v = a; } Leaf operator+(const Leaf& o) { return Leaf(v + o.v); } }
				class Holder { Leaf kept = Leaf(0); int n = 0; void take(int r) { Leaf made = Leaf(r) + Leaf(1); kept = made + made; n = kept.v; } }
				array<Holder> hs = []; array<int> rows = []; for (int i = 0; i < 16; ++i) { hs.push(Holder()); rows.push(i); }
				Leaf make(int r) { Leaf a = Leaf(r); return a + Leaf(r * 10); }
				string tell(int r) { var v = Leaf(r) + Leaf(2); try { if (r % 4 == 1) { throw Leaf(r) + Leaf(100); } } catch (e) { v = e; } return `${v.v}`; }
				string run() {
					string s = "";
					for (int k = 0; k < 3; ++k) {
						parallel_for (Holder& h, int& r : hs, rows) { h.take(r + k); h.kept = h.kept + Leaf(1000); }
						array<Leaf> made = parallel_transform(rows, make); s += `${parallel_transform(rows, tell)}`;
						for (const Holder& h : hs) { s += `${h.kept.v}/${h.n} `; } for (const Leaf& l : made) { s += `${l.v} `; }
					}
					return s;
				}
				run())", "make");
		});

		// a method's body holds the site that keeps the method: the statement's end lets the two go
		test("methods_that_call_each_other_end_with_their_engine", [this]() {
			for (int way = -1; way < 3; ++way) {
				auto e = engine_of(way, 2);
				check_eq(std::string("[613021, 815021, 1017021, 1219021]"), e->execute(R"(
					class Node { int v = 0;
						int down(int n) { if (n <= 0) { return v; } return up(n - 1) + 1; }
						int up(int n) { if (n <= 0) { return v * 2; } return down(n - 1) + 2; }
						int fib(int n) { return n < 2 ? n + v * 0 : fib(n - 1) + fib(n - 2); } }
					array<Node> ns = []; array<int> out = []; for (int i = 0; i < 4; ++i) { Node n; n.v = i; ns.push(n); out.push(0); }
					for (int k = 0; k < 3; ++k) { parallel_for (Node& n, int& o : ns, out) { o = n.down(9) * 1000 + n.up(4) * 100000 + n.fib(8); } }
					`${out}`)").to_string());
				const std::weak_ptr<class_definition> node = jai::detail::engine_access::get_class_definition(*e, "Node");
				check_true(!node.expired());
				e.reset();
				check_true(node.expired(), "a class its own code kept: " + name_of(way, 2));
			}
		});

		// a worker's copy of a host function owns what the function captured: the host may hand it a type whose end belongs to the engine's thread
		test("a_replaced_host_functions_copies_end_on_the_engines_thread", [this]() {
			struct captured {
				std::shared_ptr<std::atomic<int>> elsewhere;
				std::thread::id home = std::this_thread::get_id();
				explicit captured(std::shared_ptr<std::atomic<int>> a_elsewhere) : elsewhere(std::move(a_elsewhere)) {}
				captured(const captured&) = default;
				captured(captured&&) = default;
				~captured() { if (elsewhere && std::this_thread::get_id() != home) { ++*elsewhere; } }
			};
			const auto elsewhere = std::make_shared<std::atomic<int>>(0);
			auto e = make_default_engine();
			e->set_backend(backend_type::vm);
			jai::detail::engine_access::register_vm(*e, true);
			jai::stdlib::register_all(*e);
			e->parallel_thread_count(4);
			e->add_function("gain", [held = captured(elsewhere)](int64_t a_row) { return a_row + (held.elsewhere ? 1 : 0); });
			e->execute("array<int> rows = []; for (int i = 0; i < 64; ++i) { rows.push(i); } int twice(int r) { return gain(r) + gain(r + 1); } int row(int r) { return twice(r) * 10; }"
			           "int run() { int t = 0; for (int v : parallel_transform(rows, row)) { t += v; } return t; }");
			const int64_t first = e->execute("run()").as_int();
			check_eq(first, e->execute("run()").as_int());
			e->add_function("gain", [held = captured(elsewhere)](int64_t a_row) { return a_row + (held.elsewhere ? 11 : 0); });
			check_eq(first + 64 * 2 * 10 * 10, e->execute("run()").as_int(), "the new function runs");
			check_eq(first + 64 * 2 * 10 * 10, e->execute("run()").as_int());
			e.reset();
			check_eq(0, elsewhere->load(), "copies that ended on a worker's thread");
		});
	}

private:
	using loops = jai::detail::engine_access::loops;

	static std::string name_of(int a_way, int a_workers) {
		static const char* const names[] = { "the interpreter", "the vm", "register form, loops hot", "register form, loops never", "register form, loops at once" };
		return std::string(names[a_way + 2]) + ", " + std::to_string(a_workers) + " workers";
	}

	// a_way: -2 the interpreter, -1 the vm, else the register form with its loops that way
	static std::shared_ptr<engine> engine_of(int a_way, int a_workers) {
		auto e = make_default_engine();
		e->set_backend(a_way == -2 ? backend_type::interpreter : backend_type::vm);
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->parallel_thread_count(static_cast<size_t>(a_workers));
		return e;
	}

	// The steps in order in one engine answer as the interpreter's do, every way and on one worker, four and eight; a step that finds its lanes and its
	// plain loop apart answers "unlike"
	void steps_agree(const std::vector<std::string>& a_steps) {
		for (const int workers : { 1, 4, 8 }) {
			std::string expected;
			for (int way = -2; way < 3; ++way) {
				const auto e = engine_of(way, workers);
				std::string answers;
				for (const std::string& step : a_steps) {
					try { answers += e->execute(step).to_string() + "\n"; } catch (const std::exception& error) { answers += std::string("raised ") + error.what() + "\n"; }
				}
				if (way == -2) {
					expected = answers;
					check_true(answers.find("unlike") == std::string::npos && answers.find("raised") == std::string::npos, answers);
				}
				check_eq(expected, answers, name_of(way, workers));
			}
		}
	}

	// what a program prints, what its destructors report, and its answer or its error
	static std::string story(const std::string& a_source, int a_way, int a_workers, size_t a_cap = 0) {
		std::string reports, answer;
		auto out = std::make_shared<std::ostringstream>();
		auto e = engine_of(a_way, a_workers);
		e->set_output_stream(out);
		e->set_script_error_handler([&reports](const std::string& a_message) { reports += a_message.substr(0, a_message.find('\n')) + "\n"; });
		if (a_cap) { e->memory_cap(a_cap); }
		try { answer = e->execute(a_source).to_string(); } catch (const std::exception& error) { answer = error.what(); }
		return "printed\n" + out->str() + "reported\n" + reports + "answered " + answer;
	}

	void alike(const std::string& a_source, const std::string& a_expected, size_t a_cap = 0) {
		for (const int workers : { 1, 4, 8 }) {
			for (int way = -2; way < 3; ++way) { check_eq(a_expected, story(a_source, way, workers, a_cap), name_of(way, workers)); }
		}
	}

	// one answer: a value, or an error and its trace
	static std::string run(const std::string& a_source, int a_way, int a_workers, std::string* a_listing = nullptr, const std::function<void(engine&)>& a_bind = {}, bool a_trace = true, const std::string& a_function = {}) {
		std::mutex listed;   // a worker may compile on its own thread; outlives the engine
		auto e = engine_of(a_way, a_workers);
		e->add_function("serial_only", [](int64_t) {}, jai::serial);
		if (a_bind) { a_bind(*e); }
		if (a_listing) {
			e->disassembly_sink([&](const std::string& a_text, const std::string&) { const std::lock_guard<std::mutex> held(listed); if (a_text.find("== reg " + a_function + " (") == 0) { *a_listing = a_text.substr(0, a_text.find("\n== ")); } });
		}
		try {
			return e->execute(a_source).to_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + (a_trace ? "\n" + e->format_stack_trace() : "");
		}
	}

	// the same answer on every backend, every way a register body's loops run, and one worker and four; a_function's register listing. a_trace: the
	// trace is compared too (which row a stop falls in is no part of a budget's or a cap's answer)
	std::string agree(const std::string& a_source, const std::string& a_function, const std::function<void(engine&)>& a_bind = {}, bool a_trace = true) {
		const std::string expected = run(a_source, -2, 1, nullptr, a_bind, a_trace);
		std::string result;
		for (const int workers : { 1, 4 }) {
			for (int way = -2; way < 3; ++way) {
				check_eq(expected, run(a_source, way, workers, way >= 0 && !a_function.empty() ? &result : nullptr, a_bind, a_trace, a_function), name_of(way, workers));
			}
		}
		if (!a_function.empty()) { check_true(!result.empty(), a_function + " runs in register form"); }
		return result;
	}
};
}
using register_worker_loop_tests = jai::foundry::tests::register_worker_loop_tests;
FOUNDRY_REGISTER(register_worker_loop_tests)
