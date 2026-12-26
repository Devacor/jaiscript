#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <functional>
#include <string>
#include <utility>

// size(), length() and empty() of an array, a string or a map: one word (r_size) reads it where the container lives, and the words behind it do whatever it does not
namespace jai::foundry::tests {
class register_size_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_size_tests() : suite("Register Size Word") {}

	void forge_tests() override {
		test("every_container_answers_from_every_place", [this]() {
			const std::string source = R"(
				array<int> G = [4, 5, 6]; string T = "h\xC3\xA9llo"; map<string, int> M = {"a": 1, "b": 2};
				int over_name() { int s = 0; for (int i = 0; i < G.size(); ++i) { s = s * 3 + G[i]; } return s; }
				int over_text() { int s = 0; for (int i = 0; i < T.length(); ++i) { s = s * 3 + i; } return s; }
				int over_map() { int s = 0; for (int i = 0; i < M.size(); ++i) { s = s * 3 + i; } return s; }
				int over_local() { array<int> xs = [1, 2, 3, 4]; int s = 0; for (int i = 0; i < xs.size(); ++i) { s = s * 3 + i; } return s; }
				int over_reference(array<int>& xs) { int s = 0; for (int i = 0; i < xs.size(); ++i) { s = s * 3 + xs[i]; } return s; }
				int over_const(const array<int>& xs) { int s = 0; for (int i = 0; i < xs.size(); ++i) { s = s * 3 + xs[i]; } return s; }
				int over_var(var v) { int s = 0; for (int i = 0; i < v.size(); ++i) { s = s * 3 + i; } return s; }
				class Bag {
					array<int> xs = [7, 8]; string name = "bag"; map<int, int> m = {1: 1, 2: 2, 3: 3}; array<bool> flags = [true, false, true];
					int over_field() { int s = 0; for (int i = 0; i < xs.size(); ++i) { s = s * 3 + xs[i]; } return s; }
					int over_others() { int s = 0; for (int i = 0; i < name.size(); ++i) { for (int j = 0; j < m.length(); ++j) { for (int k = 0; k < flags.size(); ++k) { s = (s * 3 + k) % 1009; } } } return s; }
					int count() { return xs.size(); }
					bool bare() { return xs.empty(); }
					int letters() { return name.size() + m.size() + flags.size(); }
				}
				int over_member(Bag& b) { int s = 0; for (int i = 0; i < b.xs.size(); ++i) { s = s * 3 + b.m.size() + b.name.size() + b.flags.size(); } return s; }
				int over_leaves(Bag& b) { int s = 0; for (int i = 0; i < b.count(); ++i) { s = s * 3 + b.letters() + (b.bare() ? 100 : 1); } return s; }
				int nested(array<array<int>>& g) { int s = 0; for (int i = 0; i < g.size(); ++i) { for (int j = 0; j < g[i].size(); ++j) { s = s * 3 + g[i][j]; } array<int>& row = g[i]; for (int j = 0; j < row.size(); ++j) { s = s % 1009 + row[j]; } s = s + over_reference(g[i]); } return s; }
				string spelled(array<int>& xs, string t, map<int, int> m) { int n = xs.size(); var k = t.size(); bool e = m.empty(); return `${n - 1} ${k} ${e} ${xs.size() > 2} ${xs.empty() || t.empty()} ${n + xs.size() * t.length()}`; }
				Bag b; array<array<int>> g = [[1, 2], [], [3]]; array<int> nothing = [];
				`${over_name()} ${over_text()} ${over_map()} ${over_local()} ${over_reference(G)} ${over_const(G)} ${over_reference(nothing)} ${over_var(G)} ${over_var(T)} ${over_var(M)} ${over_var([1.5, 2.5])} ${over_var(["a", "b", "c"])} ${over_var([1, "a", true])} ${over_var([true, false])} ${over_var([b, b, b])} ${over_var([math::vec2(1.0, 2.0), math::vec2(3.0, 4.0)])} ${b.over_field()} ${b.over_others()} ${over_member(b)} ${over_leaves(b)} ${nested(g)} ${spelled(G, T, {})}`;
			)";
			const std::pair<const char*, const char*> asked[] = {
				{ "over_name", "SIZE t1 = 'G'.size()" }, { "over_text", "SIZE t1 = 'T'.size()" }, { "over_map", "SIZE t1 = 'M'.size()" }, { "over_reference", "SIZE t1 = *s0.size()" }, { "over_const", "SIZE t1 = *s0.size()" },
				{ "over_field", "SIZE t1 = field 0.size()" }, { "over_others", "SIZE t1 = field 3.size()" }, { "nested", "SIZE t1 = t1.size()" }, { "spelled", "SIZE t0 = s2.empty()" } };
			for (const auto& [function, word] : asked) { const std::string listing = agree(source, function); check_true(listing.find(word) != std::string::npos, std::string(function) + " asks with one word: " + listing); }
			for (const char* loop : { "over_name", "over_text", "over_map", "over_reference", "over_const", "over_field", "over_others" }) {
				check_true(agree(source, loop).find("SIZE ") != std::string::npos, loop);
			}
			for (const char* held : { "over_name", "over_field" }) { const std::string listing = agree(source, held); check_true(listing.find("HELD_INDEX") != std::string::npos, std::string(held) + " keeps the array it reads: " + listing); }
			const std::string leaves = agree(source, "over_leaves");
			for (const char* asked_inline : { "= field 0.size()", "= field 0.empty()", "= field 1.size()", "= field 2.size()", "= field 3.size()" }) { check_true(leaves.find(asked_inline) != std::string::npos, std::string(asked_inline) + " in the leaf's place: " + leaves); }
		});

		test("the_count_is_the_one_of_this_pass", [this]() { agree(R"(
				array<int> Q = [1, 2, 3];
				int grow(array<int>& xs) { int s = 0; for (int i = 0; i < xs.size(); ++i) { s = (s * 7 + xs[i]) % 65521; if (xs[i] % 3 == 0 && xs.size() < 3000) { xs.push(i + 1); xs.push(i * 2); } if (i % 5 == 4) { xs.pop(); } } return s; }
				int drain() { int s = 0; while (!Q.empty()) { s = (s * 31 + Q.back()) % 65521; Q.pop(); if (Q.size() == 2 && s % 2 == 0) { Q.push(9); } } return s; }
				int swapped() { int s = 0; for (int i = 0; i < Q.size(); ++i) { s = s * 10 + Q[i]; if (i == 1) { Q = [9, 8, 7, 6, 5]; } } return s; }
				string text() { string t = ""; for (int i = 0; t.size() < 9; ++i) { t += `${i}`; } while (!t.empty() && t.size() > 4) { t = t.substr(1); } return t; }
				int keyed() { map<int, int> m; while (m.size() < 50) { m[m.size() * 3] = 1; } int s = m.size(); while (!m.empty()) { m.remove((m.size() - 1) * 3); s = s + m.length(); } return s; }
				array<int> xs = [3, 6, 9];
				string r = `${grow(xs)} ${xs.size()} ${drain()} ${Q.size()}`; Q = [1, 2, 3];
				`${r} ${swapped()} ${Q.size()} ${text()} ${keyed()}`;
			)", "grow"); });

		// a class's own size() is a call: it may move whatever the loop reads
		test("a_class_with_its_own_size_is_called", [this]() {
			const std::string source = R"(
				array<int> H = [1, 2, 3, 4, 5, 6, 7, 8]; string log = "";
				class Ring { int n = 4; int calls = 0; int length() { calls += 100; return n; } int size() { ++calls; return n; } bool empty() { ++calls; return calls > 6; } }
				class Mover { int left = 3; int size() { H = [left, left * 2, left * 3, left * 4]; for (int i = 0; i < 20; ++i) { H.push(i); } return 3; } }
				class Loud { int size() { throw "no size"; } }
				class Texty { string size() { return "7"; } }
				int walk(var v) { int s = 0; for (int i = 0; i < v.size(); ++i) { s = s * 3 + i; } return s; }
				int waits(var v) { int s = 0; while (!v.empty()) { ++s; if (s > 40) { return -1; } } return s; }
				void poke(var v) { v.size(); v.empty(); v.length(); }
				var W = [1, 2];
				int changes() { int s = 0; for (int i = 0; i < W.size(); ++i) { s = s * 10 + i; if (i == 1) { W = Ring(); } if (i == 2) { W = "abcdefg"; } if (i == 5) { W = {1: 1}; } } return s; }
				int local_changes(int n) { int s = 0; for (int r = 0; r < n; ++r) { var v = [1, 2, 3]; for (int i = 0; i < v.size(); ++i) { s = (s * 3 + i) % 65521; if (i == 2) { v = Ring(); } if (i == 3) { v = [1]; } } } return s; }
				var K = Mover();
				int moved() { int s = 0; for (int i = 0; i < K.size(); ++i) { s = s * 100 + H[i]; K.left = K.left + 1; } return s; }
				class Shifter { int left = 3; int size() { left = left + 1; H = [left, left * 2, left * 3, left * 4, left * 5]; return 5; } }
				var S = Shifter();
				int kept() { int s = 0; for (int i = 0; i < S.size(); ++i) { s = s * 3 + H[i]; } return s; }
				int kept_twice() { int s = kept(); S = [1, 2, 3]; s = s * 1000 + kept(); S = Shifter(); return s * 1000 + kept(); }
				string tried(var v) { try { return `${walk(v)}`; } catch (error) { return `[${error}]`; } }
				Ring ring; poke([1, 2]); poke("a"); auto held = make_shared<Ring>(); poke(held);
				`${held.calls} ${walk(held)} ${held.calls} ${walk(Ring())} ${walk(ring)} ${ring.calls} ${waits(ring)} ${ring.calls} ${waits([])} ${waits("x")} ${changes()} ${local_changes(1)} ${local_changes(400)} ${moved()} ${kept()} ${kept_twice()} ${tried(Loud())} ${tried([1, 2, 3])} ${tried(5)} ${tried(null)} ${tried(Loud())} ${tried("ab")}`;
			)";
			for (const char* function : { "walk", "changes", "local_changes", "moved" }) { const std::string listing = agree(source, function); check_true(listing.find("SIZE") != std::string::npos, std::string(function) + " asks with the word: " + listing); }
			const std::string listing = agree(source, "kept");
			check_true(listing.find("HELD_INDEX") != std::string::npos, "the loop keeps the array the call replaces, until it does: " + listing);
		});

		test("operands_are_read_in_source_order", [this]() { agree(R"(
				array<int> xs = [1, 2, 3]; string log = "";
				int note(int v) { log += `${v}`; xs.push(v); return v; }
				class Box { array<int> held = [1, 2]; int more(int v) { held.push(v); return v; } int mixed() { return held.size() * 100 + more(7) * held.size() + (more(8) < held.size() ? 1 : 0); } }
				int sums(array<int>& a) { return a.size() * 1000 + note(5) * a.size() + (note(6) + a.size()) * (a.size() + note(7)); }
				Box b;
				`${xs.size() + note(4) * xs.size()} ${sums(xs)} ${b.mixed()} ${log} ${xs.size()}`;
			)", "sums"); });

		test("a_temporary_dies_where_its_count_is_taken", [this]() { agree(R"(
				string log = "";
				class Noisy { int id = 0; Noisy(int i) { id = i; } ~Noisy() { log += `${id}`; } }
				class Holder { map<int, int> m = {1: 1, 2: 2}; array<shared_ptr<Noisy>> held; }
				array<Noisy> made(int n) { array<Noisy> r; for (int i = 0; i < n; ++i) { r.push(Noisy(i + 1)); } return r; }
				map<int, Noisy> mapped() { map<int, Noisy> r; r[1] = Noisy(5); return r; }
				Holder holder() { Holder h; h.held.push(make_shared<Noisy>(7)); return h; }
				string words(int n) { string r = ""; for (int i = 0; i < n; ++i) { r += "ab"; } return r; }
				int go() { int s = 0; for (int i = 0; i < 3; ++i) { s = s * 5 + made(i).size(); log += "|"; s = s + mapped().size(); log += "|"; s = s + holder().held.size() + holder().m.size(); log += "|"; s = s + words(i * 9).size() + (words(1) + "c").length() + (words(0).empty() ? 1 : 0); } return s; }
				`${go()} ${log}`;
			)", "go"); });

		test("a_name_with_no_variable_yet_raises_its_error", [this]() { agree(R"(
				int before() { int s = 0; for (int i = 0; i < later.size(); ++i) { s = s + later[i]; } return s; }
				string tried() { try { return `${before()}`; } catch (error) { return error; } }
				string r = tried(); array<int> later = [3, 4]; r += tried();
				r;
			)", "before"); });

		test("a_worker_asks_the_shared_containers", [this]() { agree(R"(
				array<int> ints = []; array<bool> flags = []; array<string> words = []; string text = "shared by all"; map<int, int> table = {}; array<array<int>> grid = [];
				for (int i = 0; i < 24; ++i) { ints.push(i * 7 % 31); flags.push(i % 3 == 0); words.push(`w${i}`); table[i] = i * 3; grid.push([i, i + 1]); }
				array<int> rows = []; for (int i = 0; i < 12; ++i) { rows.push(i); }
				string look(int r) {
					int s = 0; array<int> mine = [r];
					for (int i = 0; i < ints.size(); ++i) { s = (s * 3 + ints[i]) % 100003; if (mine.size() < 9) { mine.push(i); } }
					for (int i = 0; i < flags.size(); ++i) { if (flags[i]) { s += r; } }
					for (int i = 0; i < words.size(); ++i) { s += words[i].size(); }
					for (int i = 0; i < grid.size(); ++i) { for (int j = 0; j < grid[i].size(); ++j) { s += grid[i][j]; } }
					return `${s} ${text.size()} ${table.size()} ${mine.size()} ${table.empty()} ${ints.empty()}`;
				}
				string run() { string all = ""; for (int k = 0; k < 3; ++k) { all += `${parallel_transform(rows, look)};`; ints.push(500 + k); flags.pop(); table[100 + k] = 1; } return all; }
				run();
			)", "look"); });

		test("a_limit_stops_a_loop_that_asks_a_size", [this]() {
			const char* source = "array<int> xs = [1]; int go() { int s = 0; for (int i = 0; i < xs.size(); i = i * 2) { s = s ^ i; } return s; } go();";
			for (int way = 0; way < 3; ++way) {
				const std::string steps = run(source, way, nullptr, "go", [](engine& e) { e.execution_step_budget(50); });
				check_eq(run(source, -2, nullptr, "go", [](engine& e) { e.execution_step_budget(50); }), steps, "the step budget stops it, way " + std::to_string(way));
				check_true(steps.rfind("raised: ", 0) == 0, "it is stopped: " + steps);
			}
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
using register_size_tests = jai::foundry::tests::register_size_tests;
FOUNDRY_REGISTER(register_size_tests)
