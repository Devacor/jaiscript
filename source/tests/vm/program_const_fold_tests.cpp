// A function body, a free function's or a method's, reads a program-scope const scalar (`rng() % K`, an element index `a[i * j / K]`, a
// compare `i < K`), whichever unit declares the name. A re-run that gives the const another value or kind, drops it
// or adds another unit's cell is what a running frame reads at its next instruction. Nothing is refused and nothing recompiles. Every case
// holds the interpreter, the vm and the vm-reference backend to one text, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class program_const_fold_tests : public suite {
public:
	program_const_fold_tests() : suite("Program Const Folds") {}

	enum class which { interp, vm, vm_reference };

	using sequence_fn = std::function<std::string(engine&)>;

	static std::shared_ptr<engine> engine_for(which w, bool proofs, bool files = false) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->type_proofs(proofs);
		e->import_recheck_interval(0);
		stdlib::register_all(*e);
		if (!files) { e->disable(jai::permissions::filesystem); }
		return e;
	}

	static std::string run(which w, const sequence_fn& body, bool proofs, bool files = false) {
		auto e = engine_for(w, proofs, files);
		try { return body(*e); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const sequence_fn& body, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			check_eq(expected, run(which::interp, body, proofs), tag + ": interpreter");
			check_eq(expected, run(which::vm, body, proofs), tag + ": vm");
			check_eq(expected, run(which::vm_reference, body, proofs), tag + ": vm-reference");
		}
	}

	// the interpreter's text is the statement: the vm and the vm-reference give it, proofs on and off
	std::string agree(const sequence_fn& body, const std::string& label, bool files = false) {
		const std::string stated = run(which::interp, body, true, files);
		check_true(stated.rfind("throw:", 0) != 0, label + ": the scenario runs: " + stated);

		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			if (!proofs) { check_eq(stated, run(which::interp, body, proofs, files), tag + ": interpreter"); }
			check_eq(stated, run(which::vm, body, proofs, files), tag + ": vm");
			check_eq(stated, run(which::vm_reference, body, proofs, files), tag + ": vm-reference");
		}
		return stated;
	}

	static std::string text(engine& e, const std::string& source) { return e.execute(source).to_string(); }

	// what a re-run of the unit that declares K says: a const int (n > 0), a const float (0), a plain int (-100 < n < 0), a const string
	// (-100), no K at all (-200)
	static std::string declaring(script_int k) {
		return k == 0 ? "const float K = 2.5;" : k == -100 ? "const string K = \"seven\";" : k == -200 ? "int unrelated = 1;" :
		       k < 0 ? "int K = " + std::to_string(-k) + ";" : "const int K = " + std::to_string(k) + ";";
	}

	// the unit that declares K, run again by `reload(n)` from inside running code
	static void reloader(engine& e, const std::string& path) {
		engine* raw = &e;
		e.add_function("reload", [raw, path](script_int k) {
			raw->execute_file_source(path, declaring(k));
			return k;
		});
	}

	static std::string temp_file(const std::string& name, const std::string& source) {
		const std::filesystem::path p = std::filesystem::temp_directory_path() / name;
		std::ofstream(p, std::ios::binary | std::ios::trunc) << source;
		return p.generic_string();
	}

	// The readers after `steps` read the const in an element's index, a member's compare, a compound and a member compound, each on both
	// sides of a reload in one frame, and the same reads in a coroutine; live_block reads them in a loop
	static constexpr const char* k_functions = R"JAI(
class Gen { int c = 0; int next() { c = c + 7; return c; } }
Gen gen;
var mods(Gen& g, int n) { var t = 0; for (int i = 0; i < n; ++i) { t += g.next() % K; } return t; }
string picks(Gen& g, const array<string>& xs, int n) { string out = ""; for (int i = 0; i < n; ++i) { g.next(); string w = xs[i * 3 / K]; out += w; } return out; }
int below(Gen& g, int n) { int before = g.c; for (int i = 0; i < n; ++i) { if (i < K) { g.next(); } } return (g.c - before) / 7; }
var live(Gen& g, int to) { var t = 0; for (int i = 0; i < 4; ++i) { t += g.next() % K; if (i == 1) { reload(to); } } return t; }
coroutine var steps(Gen g) { while (true) { yield g.next() % K; } }
array<string> words = ["a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l"];
array<int> numbers = [1, 2, 4, 8, 16, 32, 64, 128];
class Dial { int at = 0; }
Dial dial;
string live_pick(const array<string>& xs, int at, int to) { string a = xs[at * 4 / K]; reload(to); string b = xs[at * 4 / K]; return a + b; }
int live_dial(Dial& d, int to) { int hits = 0; d.at = 3; if (d.at < K) { hits += 1; } reload(to); d.at = 6; if (d.at < K) { hits += 10; } return hits; }
int live_sum(int to) { int acc = 1; acc += K; reload(to); acc += K; return acc; }
class Tally { int count = 1; }
Tally tally;
int live_count(Tally& t, int to) { t.count = 1; t.count += K; reload(to); t.count += K; return t.count; }
int live_block(const array<int>& xs, int to) { int acc = 0; for (int i = 0; i < 6; ++i) { int t = xs[i * 3 / K]; acc += t; acc += K; if (i == 2) { reload(to); } } return acc; }
class Rows {
	string pick(const array<string>& xs, int at, int to) { string a = xs[at * 4 / K]; reload(to); string b = xs[at * 4 / K]; return a + b; }
	int dial(Dial& d, int to) { int hits = 0; d.at = 3; if (d.at < K) { hits += 1; } reload(to); d.at = 6; if (d.at < K) { hits += 10; } return hits; }
	int sum(int to) { int acc = 1; acc += K; reload(to); acc += K; return acc; }
	int count(Tally& t, int to) { t.count = 1; t.count += K; reload(to); t.count += K; return t.count; }
}
Rows rows;
coroutine var word_steps(array<string> xs) { int at = 3; while (true) { string w = xs[at * 4 / K]; yield w; at += 1; } }
coroutine var dial_steps(Dial d) { while (true) { d.at = d.at + 3; if (d.at < K) { yield 1; } else { yield 0; } } }
coroutine var sum_steps() { int acc = 1; while (true) { acc += K; yield acc; } }
coroutine var count_steps(Tally t) { while (true) { t.count += K; yield t.count; } }
)JAI";

	// k_functions' readers, as calls that take the reload's argument last
	static constexpr const char* k_row_readers[] = { "live_pick(words, 3, ", "live_dial(dial, ", "live_sum(", "live_count(tally, ", "live_block(numbers, ", "rows.pick(words, 3, ", "rows.dial(dial, ", "rows.sum(", "rows.count(tally, " };

	// a unit that reads a K it does not declare: a free function and a method, an operand, a compare and a load each, a frame that reloads
	// the declaring unit while it runs, a coroutine suspended across the reload
	static constexpr const char* k_readers = R"JAI(
class Gen { int c = 0; int next() { c = c + 7; return c; } }
Gen gen;
var free_read(int x) { var r = x % K; if (x < K) { r += 1; } var k = K; return to_string(r) + "/" + to_string(k); }
class Box { int base = 100; var over(int x) { var r = base + x % K; if (x < K) { r += 1; } var k = K; return to_string(r) + "/" + to_string(k); } }
Box box;
var live(Gen& g, int to) { var t = 0; for (int i = 0; i < 4; ++i) { t += g.next() % K; if (i == 1) { reload(to); } } return t; }
class Runner { var live(Gen& g, int to) { var t = 0; for (int i = 0; i < 4; ++i) { t += g.next() % K; if (i == 1) { reload(to); } } return t; } }
Runner runner;
coroutine var steps(Gen g) { while (true) { yield g.next() % K; } }
)JAI";

	enum class reach { ran, imported, included };

	struct temp_unit {
		std::string path;
		~temp_unit() { std::error_code ignored; if (!path.empty()) { std::filesystem::remove(path, ignored); } }
	};

	// K's unit stands apart from the readers' unit: a unit that ran before it, a file it imports, a file it includes. Leaves `reload` bound
	static temp_unit readers_over(engine& e, reach how, const std::string& tag) {
		if (how == reach::ran) {
			const std::string path = "D:/virtual/const_reach/" + tag + "_k.jai";
			reloader(e, path);
			e.execute_file_source(path, declaring(5));
			e.execute_file_source("D:/virtual/const_reach/" + tag + "_readers.jai", k_readers);
			return {};
		}
		const std::string path = temp_file("jai_const_reach_" + tag + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
		                                   std::to_string(reinterpret_cast<uintptr_t>(&e)) + ".jai", declaring(5));
		// an import reached again runs the file again when its stamp moved (each rewrite's stamp is later than every earlier one)
		engine* raw = &e;
		auto tick = std::make_shared<int>(0);
		e.add_function("reload", [raw, path, how, tick](script_int k) {
			{ std::ofstream out(path, std::ios::binary | std::ios::trunc); out << declaring(k); }
			std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2 * ++*tick));
			if (how == reach::imported) { raw->execute("import \"" + path + "\";"); } else { raw->execute_file(path); }
			return k;
		});
		e.execute(std::string(how == reach::imported ? "import \"" : "include \"") + path + "\";\n" + k_readers);
		return {path};
	}

	static const char* named(reach how) { return how == reach::ran ? "a unit that ran" : how == reach::imported ? "an import" : "an include"; }

	void forge_tests() override {
		test("a_function_reads_the_const_in_its_operands", [this]() {
			const std::string path = "D:/virtual/program_const_fold/k.jai";
			all([path](engine& e) {
				reloader(e, path);
				e.execute_file_source(path, std::string("const int K = 5;") + k_functions);
				return text(e, "array<string> xs = [\"a\", \"b\", \"c\", \"d\", \"e\", \"f\", \"g\", \"h\", \"i\", \"j\", \"k\", \"l\"]; to_string(mods(gen, 10)) + \" \" + picks(gen, xs, 12) + \" \" + to_string(below(gen, 9))");
			}, "20 aabbcddeefgg 5", "folds");
		});

		test("a_reload_changes_the_operands_a_function_reads", [this]() {
			// each on its own engine: a new value of the same kind, a float, a plain int that
			// later code writes, another unit's cell of the name
			const std::string path = "D:/virtual/program_const_fold/k.jai";
			const std::string read = "to_string(mods(gen, 6)) + \",\" + picks(gen, xs, 8) + \",\" + to_string(below(gen, 9))";
			auto scenario = [this, path, read](const std::string& label, const std::string& expected, const std::function<std::string(engine&)>& steps) {
				all([path, read, steps](engine& e) {
					reloader(e, path);
					e.execute_file_source(path, std::string("const int K = 5;") + k_functions);
					e.execute("array<string> xs = [\"a\", \"b\", \"c\", \"d\", \"e\", \"f\", \"g\", \"h\", \"i\", \"j\", \"k\", \"l\"];");
					const std::string before = text(e, read);
					return before + " " + steps(e);
				}, expected, label);
			};
			scenario("a new value", "12,aabbcdde,5 9,aabcddef,4", [path, read](engine& e) { e.execute_file_source(path, "const int K = 4;"); return text(e, read); });
			scenario("a float", "12,aabbcdde,5 4.5,3", [path](engine& e) {
				e.execute_file_source(path, "const float K = 2.5;");
				return text(e, "to_string(mods(gen, 4)) + \",\" + to_string(below(gen, 9))");
			});
			scenario("a plain int", "12,aabbcdde,5 15,aabbccdd,6 10,aabbcdde,5", [path, read](engine& e) {
				e.execute_file_source(path, "int K = 3;");
				e.execute("K = 6;");
				std::string out = text(e, read);
				e.execute_file_source(path, "const int K = 5;");
				return out + " " + text(e, read);
			});
			scenario("another unit", "12,aabbcdde,5 10,aabbcdde,5", [read](engine& e) {
				e.execute_file_source("D:/virtual/program_const_fold/other.jai", "const int K = 9;");
				return text(e, read);
			});
		});

		test("a_running_frame_and_a_suspended_coroutine_read_the_reloaded_value", [this]() {
			const std::string path = "D:/virtual/program_const_fold/k.jai";
			auto scenario = [this, path](const std::string& label, const std::string& expected, const std::function<std::string(engine&)>& steps) {
				all([path, steps](engine& e) {
					reloader(e, path);
					e.execute_file_source(path, std::string("const int K = 5;") + k_functions);
					return steps(e);
				}, expected, label);
			};
			scenario("a new value mid-loop", "7", [](engine& e) { return text(e, "live(gen, 3)"); });
			scenario("a float mid-loop", "7.5", [](engine& e) { return text(e, "live(gen, 0)"); });
			scenario("a plain int mid-loop", "7", [](engine& e) { return text(e, "live(gen, -4)"); });
			scenario("a suspended coroutine", "2,3,1.0", [path](engine& e) {
				e.execute("var co = steps(gen); var first = co.next();");
				e.execute_file_source(path, "const int K = 11;");
				std::string out = text(e, "to_string(first) + \",\" + to_string(co.next())");
				e.execute_file_source(path, "const float K = 2.5;");
				return out + "," + text(e, "to_string(co.next())");
			});

			// Each frame reads, runs the unit again and reads again: another int, a float, a
			// string, a plain variable, no K at all; the const comes back between the frames. The interpreter's text is the statement
			const sequence_fn standing = [path](engine& e) {
				reloader(e, path);
				e.execute_file_source(path, std::string("const int K = 5;") + k_functions);
				return text(e, "live_pick(words, 3, 5) + to_string(live_dial(dial, 5)) + to_string(live_sum(5)) + to_string(live_count(tally, 5)) + to_string(live_block(numbers, 5)) + rows.pick(words, 3, 5) + to_string(rows.dial(dial, 5)) + to_string(rows.sum(5)) + to_string(rows.count(tally, 5))");
			};
			check_eq(std::string("cc1111148cc11111"), agree(standing, "the readers"), "the readers' values while the const stands");
			auto guarded = [](engine& e, const std::string& source) { try { return text(e, source); } catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); } };
			struct change { script_int code; const char* what; const char* frames; const char* resumed; };
			const change changes[] = {
				{8, "another int", "cb | 11 | 14 | 14 | 49 | cb | 11 | 14 | 14 | ", "c166 | c | 1 | 0 | 14 | 14"},
				{0, "a float", "raised: Array index must be an integer | 1 | raised: Cannot assign float to 'acc' (declared int) | raised: Cannot assign float to field 'count' of Tally (declared int) | raised: Array index must be an integer | raised: Array index must be an integer | 1 | raised: Cannot assign float to 'acc' (declared int) | raised: Cannot assign float to field 'count' of Tally (declared int) | ", "c166 | raised: Array index must be an integer | 0 | 0 | raised: Cannot assign float to 'acc' (declared int) | raised: Cannot assign float to field 'count' of Tally (declared int)"},
				{-100, "a string", "raised: Invalid operands for / operator | raised: Invalid operands for < operator | raised: Cannot apply '+=' to int and string | raised: Cannot apply '+=' to int and string | raised: Invalid operands for / operator | raised: Invalid operands for / operator | raised: Invalid operands for < operator | raised: Cannot apply '+=' to int and string | raised: Cannot apply '+=' to int and string | ", nullptr},
				{-3, "a plain variable", "ce | 1 | 9 | 9 | 84 | ce | 1 | 9 | 9 | ", "c166 | f | 0 | 0 | 9 | 9"},
				{-200, "a unit that no longer declares it", "cc | 1 | 11 | 11 | 48 | cc | 1 | 11 | 11 | ", "c166 | d | 0 | 0 | 11 | 11"},
			};
			for (const change& c : changes) {
				const std::string n = std::to_string(c.code);
				const std::string frames = agree([path, n, guarded](engine& e) {
					reloader(e, path);
					e.execute_file_source(path, std::string("const int K = 5;") + k_functions);
					std::string out;
					for (const char* reader : k_row_readers) {
						out += guarded(e, std::string("to_string(") + reader + n + "))") + " | ";
						e.execute("reload(5);");
					}
					return out;
				}, std::string("a read in a running frame, ") + c.what);
				check_eq(std::string(c.frames), frames, std::string("a read in a running frame, ") + c.what + ": the values");
				const std::string resumed = agree([path, n, guarded](engine& e) {
					reloader(e, path);
					e.execute_file_source(path, std::string("const int K = 5;") + k_functions);
					e.execute("var picked = word_steps(words); var dialed = dial_steps(dial); var summed = sum_steps(); var counted = count_steps(tally); var first = to_string(picked.next()) + to_string(dialed.next()) + to_string(summed.next()) + to_string(counted.next());");
					e.execute("reload(" + n + ");");
					std::string out = guarded(e, "first");
					for (const char* next : { "to_string(picked.next())", "to_string(dialed.next())", "to_string(dialed.next())", "to_string(summed.next())", "to_string(counted.next())" }) { out += " | " + guarded(e, next); }
					return out;
				}, std::string("the same reads across a suspension, ") + c.what);
				if (c.resumed) { check_eq(std::string(c.resumed), resumed, std::string("the same reads across a suspension, ") + c.what + ": the values"); }
			}
		});

		test("a_body_with_a_loop_reads_the_const", [this]() {
			const std::string program = "int sum(int n) { int s = K * 2; for (int i = 0; i < n; ++i) { s += i % K; } if (s > K) { s -= K; } return s; }";
			const std::string path = "D:/virtual/program_const_fold/k.jai";
			all([path, program](engine& e) {
				e.execute_file_source(path, "const int K = 3;" + program);
				std::string out = text(e, "sum(4)");
				e.execute_file_source(path, "const int K = 4;");
				return out + " " + text(e, "sum(10)");
			}, "6 17", "closed loop");
		});

		test("a_method_body_reads_the_const", [this]() {
			const std::string program = "class Box { int base = 100; int over(int x) { int r = base + x % K; if (x < K) { r += K; } int k = K; return r + k; } "
			                            "int looped(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i % K; } return s + K; } } Box box;";
			const std::string path = "D:/virtual/program_const_fold/k.jai";
			all([path, program](engine& e) {
				reloader(e, path);
				e.execute_file_source(path, "const int K = 5;" + program);
				std::string out = text(e, "to_string(box.over(7)) + \",\" + to_string(box.over(3)) + \",\" + to_string(box.looped(6))");
				e.execute_file_source(path, "const int K = 4;");
				out += " " + text(e, "to_string(box.over(7)) + \",\" + to_string(box.over(3)) + \",\" + to_string(box.looped(6))");
				e.execute("class Deep : Box { int K = 2; } Deep deep;");   // a subclass takes the name: its frames read the field, Box's the const
				return out + " " + text(e, "to_string(deep.over(7)) + \",\" + to_string(box.over(7)) + \",\" + to_string(deep.looped(6))");
			}, "107,113,15 107,111,11 103,107,5", "a method");
		});

		// the wide reach: the const is another unit's (one that ran, an import) or an included file's; a free function and a method read it
		test("another_units_const_is_read_in_a_function_and_in_a_method", [this]() {
			for (reach how : { reach::ran, reach::imported, reach::included }) {
				const bool files = how != reach::ran;
				const sequence_fn body = [how](engine& e) {
					const temp_unit unit = readers_over(e, how, "fold");
					return text(e, "free_read(7) + \" \" + free_read(3) + \" \" + box.over(7) + \" \" + box.over(3)");
				};
				check_eq(std::string("2/5 4/5 102/5 104/5"), agree(body, named(how), files), std::string(named(how)) + ": the values");
			}
		});

		// that unit run again with another value, another kind (a float, a string), the const made a plain variable, the declaration gone:
		// before a reader's next call, inside a frame that is reading it, across a coroutine's suspension
		test("another_units_const_reloaded_under_its_readers", [this]() {
			struct change { script_int code; const char* what; };
			const change changes[] = { {8, "another value"}, {0, "a float"}, {-100, "a string"}, {-3, "a plain int"}, {-200, "the declaration gone"} };
			for (reach how : { reach::ran, reach::imported }) {
				const bool files = how != reach::ran;
				for (const change& c : changes) {
					const std::string label = std::string(named(how)) + ", " + c.what;
					const std::string n = std::to_string(c.code);
					auto guarded = [](engine& e, const std::string& source) { try { return text(e, source); } catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); } };
					const std::string between = agree([how, n, guarded](engine& e) {
						const temp_unit unit = readers_over(e, how, "between");
						std::string out = text(e, "free_read(7) + \" \" + box.over(7)");
						e.execute("reload(" + n + ");");
						out += " | " + guarded(e, "free_read(7)") + " | " + guarded(e, "box.over(7)");
						if (n == "-3") { e.execute("K = 6;"); out += " | " + guarded(e, "free_read(7) + \" \" + box.over(7)"); }
						return out;
					}, label + ", between calls", files);
					check_true(between.find("2/5 102/5") == 0, label + ": the first reads: " + between);
					agree([how, n, guarded](engine& e) {
						const temp_unit unit = readers_over(e, how, "frame");
						return guarded(e, "to_string(live(gen, " + n + "))") + " | " + guarded(e, "to_string(runner.live(gen, " + n + "))");
					}, label + ", in a running frame", files);
					agree([how, n, guarded](engine& e) {
						const temp_unit unit = readers_over(e, how, "coroutine");
						e.execute("var co = steps(gen); var first = co.next();");
						e.execute("reload(" + n + ");");
						return guarded(e, "to_string(first) + \",\" + to_string(co.next())") + " | " + guarded(e, "to_string(co.next())");
					}, label + ", across a suspension", files);
				}
			}
		});

		test("a_second_unit_that_declares_the_name_is_read_as_the_interpreter_reads_it", [this]() {
			for (reach how : { reach::ran, reach::imported, reach::included }) {
				const bool files = how != reach::ran;
				const sequence_fn body = [how](engine& e) {
					const temp_unit unit = readers_over(e, how, "second");
					std::string out = text(e, "free_read(7) + \" \" + box.over(7)");
					e.execute_file_source("D:/virtual/const_reach/second_unit.jai", "const int K = 3;");
					return out + " | " + text(e, "free_read(7) + \" \" + box.over(7) + \" \" + to_string(live(gen, 9))");
				};
				agree(body, std::string(named(how)) + ", a second unit", files);
			}
		});

		test("a_frame_that_declares_a_class_reads_the_constant_after_the_declaration", [this]() {
			for (const which w : { which::interp, which::vm_reference, which::vm }) {
				auto e = engine_for(w, true, true);
				const temp_unit later{temp_file("jai_const_fold_later_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
				                                std::to_string(reinterpret_cast<uintptr_t>(e.get())) + ".jai", "class Later { int z = 1; }\n")};
				e->execute("const int K = 5;\nclass Box { int over(int x) { return x % K + K; } } Box box;\n"
				           "function declare() { import \"" + later.path + "\"; }\n"
				           "var run(int n) { var t = 0; for (int i = 0; i < n; ++i) { t += box.over(i) + i % K; if (i == 2) { declare(); } } return t; }\n");
				check_eq(std::string("50"), text(*e, "run(6)"), "way " + std::to_string(static_cast<int>(w)));
			}
		});

		// a file run again leaves its last version's functions to no one, and the backend retires their chunks once enough bodies compiled
		// (Hot Reload Tests' reloaded_code_is_freed_once_nothing_runs_it, whose file this is): the folds of the consts they named go with
		// the chunks, so the next binding of the const patches the functions that stand. Each kind of read: a function's bare read, a
		// method's, a class constant's and a namespace constant's qualified one
		test("a_retired_functions_folds_go_with_its_chunk", [this]() {
			const int rounds = 120;
			auto source = [](int round) {
				const std::string k = std::to_string(round);
				return "const int K = " + std::to_string(5 + round % 3) + ";\n"
				       "namespace tune { const int STEP = " + std::to_string(2 + round % 2) + "; }\n"
				       "int folded(int x) { return x < K ? x % K + " + k + " : folded(x - K); }\n"
				       "int spaced(int x) { return x * tune::STEP + " + k + "; }\n"
				       "class Node { static const int WIDTH = " + std::to_string(3 + round % 4) + "; int depth = 0; Node(int d) { depth = d; } int sum(int n) { if (n <= 0) { return depth; } return sum(n - 1) + 1; } int other(int n) { return n > 0 ? twice(n - 1) : " + k + "; } int twice(int n) { return other(n) * 2; }\n"
				       "  int bare(int x) { return x < K ? x % K + " + k + " : bare(x - K); } int wide(int x) { return x * Node::WIDTH + " + k + "; } }\n"
				       "class Root { int r = 1; Root() { r += " + k + "; } } class Leaf : Root { int l = r + 1; Leaf() { l += 1; } Leaf(int v) : this() { l += v; } }\n"
				       "int fact(int n) { return n <= 1 ? 1 : n * fact(n - 1); }\n"
				       "int ping(int n) { return n <= 0 ? " + k + " : pong(n - 1); }\n"
				       "int pong(int n) { return ping(n); }\n"
				       "auto adder = [](int a) { return a + " + k + "; };\n"
				       "int drive() { Node t = Node(" + k + "); int s = 0; for (int i = 0; i < 20; i++) { s += Leaf(i).l + t.sum(3) + t.other(2) + fact(5) + ping(4) + adder(i) + folded(12 + i) + t.bare(12 + i) + t.wide(i) + spaced(i); } return s; }\n"
				       "drive();\n";
			};
			for (auto backend : { backend_type::interpreter, backend_type::vm }) {
				const std::string label = backend == backend_type::vm ? "vm" : "interpreter";
				auto e = jai::foundry::make_engine();
				e->set_backend(backend);
				const std::filesystem::path file = std::filesystem::temp_directory_path() / ("jai_fold_retire_" + label + "_" + std::to_string(reinterpret_cast<uintptr_t>(e.get())) + ".jai");
				for (int round = 0; round < rounds; ++round) {
					{ std::ofstream out(file, std::ios::binary | std::ios::trunc); out << source(round); }
					e->execute_file(file.string());
				}
				std::error_code ignored;
				std::filesystem::remove(file, ignored);
				check_eq((int64_t)124, e->execute("folded(12)").as_int(), label + ": the last version's function reads the last K");
				check_eq((int64_t)124, e->execute("Node(1).bare(12)").as_int(), label + ": the last version's method reads the last K");
				check_eq((int64_t)(4 * 6 + 119), e->execute("Node(1).wide(4)").as_int(), label + ": the last version's method reads the last class constant");
				check_eq((int64_t)(4 * 3 + 119), e->execute("spaced(4)").as_int(), label + ": the last version's function reads the last namespace constant");
			}
		});

		// a member compound's const lands in a temp where its LOAD stood, ahead of the target's object, and the store reads the temp: a
		// target that fails (a null handle, an element out of range) and a const that became a float or a string raise what the interpreter
		// raises, and a loop of the store closes as the literal's does
		test("a_member_compound_lands_its_const_where_its_load_stood", [this]() {
			const std::string path = "D:/virtual/program_const_fold/k.jai";
			const std::string program = "class P { int count = 1; }\n"
				"int bump(P& p) { p.count += K; return p.count; }\n"
				"int bump_handle(shared_ptr<P> h) { h.count += K; return h.count; }\n"
				"int bump_element(array<P>& ps, int i) { ps[i].count += K; return ps[i].count; }\n"
				"int bump_loop(P& p, int n) { for (int i = 0; i < n; ++i) { p.count += K; } return p.count; }\n"
				"class Host { int bump(P& p) { p.count += K; return p.count; } }\n"
				"P p; Host host; shared_ptr<P> none; shared_ptr<P> some = make_shared<P>(P()); array<P> ps = [P(), P()];\n";
			static constexpr const char* k_stores[] = { "bump(p)", "host.bump(p)", "bump_handle(some)", "bump_handle(none)", "bump_element(ps, 1)", "bump_element(ps, 7)", "bump_loop(p, 4)" };
			auto guarded = [](engine& e, const std::string& source) { try { return text(e, source); } catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); } };
			struct change { script_int code; const char* what; const char* stores; };
			const change changes[] = {
				{5, "the const as it was", "6 | 11 | 6 | raised: Cannot access 'count' on null ('h' is null) | 6 | raised: Array index 7 out of bounds for array of size 2 | 31 | 36 | 41 | 11 | raised: Cannot access 'count' on null ('h' is null) | 11 | raised: Array index 7 out of bounds for array of size 2 | 61 | "},
				{8, "another int", "6 | 11 | 6 | raised: Cannot access 'count' on null ('h' is null) | 6 | raised: Array index 7 out of bounds for array of size 2 | 31 | 39 | 47 | 14 | raised: Cannot access 'count' on null ('h' is null) | 14 | raised: Array index 7 out of bounds for array of size 2 | 79 | "},
				{0, "a float", "6 | 11 | 6 | raised: Cannot access 'count' on null ('h' is null) | 6 | raised: Array index 7 out of bounds for array of size 2 | 31 | raised: Cannot assign float to field 'count' of P (declared int) | raised: Cannot assign float to field 'count' of P (declared int) | raised: Cannot assign float to field 'count' of P (declared int) | raised: Cannot access 'count' on null ('h' is null) | raised: Cannot assign float to field 'count' of P (declared int) | raised: Array index 7 out of bounds for array of size 2 | raised: Cannot assign float to field 'count' of P (declared int) | "},
				{-100, "a string", "6 | 11 | 6 | raised: Cannot access 'count' on null ('h' is null) | 6 | raised: Array index 7 out of bounds for array of size 2 | 31 | raised: Cannot apply '+=' to int and string | raised: Cannot apply '+=' to int and string | raised: Cannot apply '+=' to int and string | raised: Cannot access 'count' on null ('h' is null) | raised: Cannot apply '+=' to int and string | raised: Array index 7 out of bounds for array of size 2 | raised: Cannot apply '+=' to int and string | "},
				{-3, "a plain variable", "6 | 11 | 6 | raised: Cannot access 'count' on null ('h' is null) | 6 | raised: Array index 7 out of bounds for array of size 2 | 31 | 34 | 37 | 9 | raised: Cannot access 'count' on null ('h' is null) | 9 | raised: Array index 7 out of bounds for array of size 2 | 49 | "},
			};
			for (const change& c : changes) {
				const std::string n = std::to_string(c.code);
				const std::string stores = agree([path, program, n, guarded](engine& e) {
					reloader(e, path);
					e.execute_file_source(path, "const int K = 5;" + program);
					std::string out;
					for (const char* store : k_stores) { out += guarded(e, std::string("to_string(") + store + ")") + " | "; }
					e.execute("reload(" + n + ");");
					for (const char* store : k_stores) { out += guarded(e, std::string("to_string(") + store + ")") + " | "; }
					return out;
				}, std::string("a member compound over the const, then ") + c.what);
				if (c.stores) { check_eq(std::string(c.stores), stores, std::string("a member compound over the const, then ") + c.what + ": the values"); }
			}
		});
	}
};

}

using program_const_fold_tests = jai::foundry::tests::program_const_fold_tests;
FOUNDRY_REGISTER(program_const_fold_tests)
