#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

using namespace jai;
using namespace jai::foundry;

// A range-for's key is a const view of the map's key (C++ pair<const K, V>): `for (auto& [k, v] : m)` binds k to the key itself,
// and `kv.first` of `for (auto& kv : m)` is the key. A store, a writing method, a mutable alias or a non-const reference parameter
// through it is a load error where the checker knows the map, a run-time error otherwise; by-value forms are copies.
namespace jai::foundry::tests {

class const_map_key_tests : public suite {
public:
	const_map_key_tests() : suite("Const Map Keys") {}

	static constexpr const char* classes = R"(
		class P { int v = 0; P(int a) { v = a; } int operator<=>(P o) { return v - o.v; } void bump() { v += 100; } int peek() { return v; } }
		function mutate(P& p) { p.v = 77; }
		function look(const P& p) { return p.v; }
		function byval(P p) { p.v = 1; return p.v; }
		string show(var m) { string s = ""; for (auto& [k, v] : m) { s += to_string(k.v) + ":" + to_string(v) + " "; } return s + to_string(m.contains(P(1))); }
	)";

	// "load: <the checker's text>", "run: <the error>" or "ok: <show(m)> <out>"
	std::string outcome(const std::string& map_decl, const std::string& body) {
		auto e = make_engine();
		stdlib::register_all(e);
		try {
			e->execute(std::string(classes) + map_decl + " m[P(1)] = 1; m[P(2)] = 2; string out = \"\"; " + body);
		} catch (const std::exception& ex) {
			std::string what = ex.what();
			if (what.find("static check failed") != std::string::npos) {
				const size_t at = what.find("error: ");
				std::string text = at == std::string::npos ? what : what.substr(at + 7);
				if (const size_t end = text.find_first_of("\r\n"); end != std::string::npos) { text = text.substr(0, end); }
				return "load: " + text;
			}
			return "run: " + what;
		}
		return "ok: " + e->execute("show(m) + \" \" + out").to_string();
	}

	static std::string through_reference(const char* body) { return std::string("function go(map<P, int>& m) { ") + body + " } go(m);"; }

	void forge_tests() override {
		const std::string typed = "map<P, int> m = {};";
		const std::string dynamic = "var m = {};";

		test("a_write_through_the_key_is_refused_at_load_over_a_typed_map_and_at_run_time_over_a_var_map", [this, typed, dynamic]() {
			struct row { const char* body; const char* text; };
			const row rows[] = {
				{"for (auto& [k, v] : m) { k.v = 9; }", "mutate 'k.v': map keys are read-only"},
				{"for (auto& kv : m) { kv.first.v = 9; }", "mutate 'kv.first.v': map keys are read-only"},
				{"for (auto& [k, v] : m) { k = P(5); }", "mutate 'k': map keys are read-only"},
				{"for (auto& kv : m) { kv.first = P(5); }", "mutate 'kv.first': map keys are read-only"},
				{"for (auto& [k, v] : m) { k.v++; }", "mutate 'k.v': map keys are read-only"},
				{"for (auto& [k, v] : m) { k.v += 1; }", "mutate 'k.v': map keys are read-only"},
				{"for (auto& [k, v] : m) { k.bump(); }", "mutate 'k': map keys are read-only and 'bump' writes its receiver (line 2)"},
				{"for (auto& kv : m) { kv.first.bump(); }", "mutate 'kv.first': map keys are read-only and 'bump' writes its receiver (line 2)"},
				{"for (auto& [k, v] : m) { mutate(k); }", "alias 'k': map keys are read-only (copy it instead: var key = k, or take it as const T&)"},
				{"for (auto& kv : m) { mutate(kv.first); }", "alias 'kv.first': map keys are read-only (copy it instead: var k = kv.first, or take it as const T&)"},
				{"for (auto& [k, v] : m) { P& r = k; }", "alias 'k': map keys are read-only (copy it instead: var key = k, or take it as const T&)"},
				{"for (auto& [k, v] : m) { var& r = k; }", "alias 'k': map keys are read-only (copy it instead: var key = k, or take it as const T&)"},
				{"for (auto& [k, v] : m) { cast<P&>(k).v = 9; }", "alias 'k': map keys are read-only (copy it instead: var key = k, or take it as const T&)"},
				{"for (auto [k, v] : m) { k.v = 9; }", "mutate 'k.v': map keys are read-only"},
				{"for (auto [k, v] : m) { k.bump(); }", "mutate 'k': map keys are read-only and 'bump' writes its receiver (line 2)"},
				{"for (auto kv : m) { kv.first.v = 9; }", "mutate 'kv.first.v': map keys are read-only"},
				{"for (auto kv : m) { mutate(kv.first); }", "alias 'kv.first': map keys are read-only (copy it instead: var k = kv.first, or take it as const T&)"},
				{"for (auto& kv : m) { auto& p = kv; p.first.v = 9; }", "mutate 'p.first.v': map keys are read-only"},
				{"for (auto& kv : m) { var p = kv; p.first.v = 9; }", "mutate 'p.first.v': map keys are read-only"},
				{"for (auto& [k, v] : m) { auto& r = k; r.v = 9; }", "mutate 'r.v': map keys are read-only"},
				{"for (auto& kv : m) { auto& f = kv.first; f.bump(); }", "mutate 'f': map keys are read-only and 'bump' writes its receiver (line 2)"},
				{"for (auto& kv : m) { auto& f = kv.first; auto g = [&]() { f.v = 9; }; g(); }", "mutate 'f.v': map keys are read-only"},
				{"for (auto [k, v] : m) { auto& r = k; mutate(r); }", "alias 'r': map keys are read-only (copy it instead: var k = r, or take it as const T&)"},
			};
			for (const row& r : rows) {
				check_eq(std::string("load: cannot ") + r.text, outcome(typed, r.body), std::string("typed: ") + r.body);
				check_eq(std::string("run: Cannot ") + r.text, outcome(dynamic, r.body), std::string("var: ") + r.body);
				check_eq(std::string("load: cannot ") + r.text, outcome(typed, through_reference(r.body)), std::string("map&: ") + r.body);
			}
		});

		test("int_and_string_keys_are_const_views_too", [this]() {
			const auto run = [this](const std::string& code) {
				auto e = make_engine();
				stdlib::register_all(e);
				try { e->execute(code); } catch (const std::exception& ex) {
					std::string what = ex.what();
					const size_t at = what.find("error: ");
					if (what.find("static check failed") != std::string::npos && at != std::string::npos) {
						what = what.substr(at + 7);
						if (const size_t end = what.find_first_of("\r\n"); end != std::string::npos) { what = what.substr(0, end); }
						return "load: " + what;
					}
					return "run: " + what;
				}
				return std::string("ok");
			};
			check_eq(std::string("load: cannot mutate 'k': map keys are read-only"), run("map<int, int> m = {1: 1}; for (auto& [k, v] : m) { k += 5; }"), "typed int key");
			check_eq(std::string("run: Cannot mutate 'k': map keys are read-only"), run("var m = {1: 1}; for (auto& [k, v] : m) { k += 5; }"), "var int key");
			check_eq(std::string("load: cannot mutate 'k': map keys are read-only"), run("map<string, int> m = {\"a\": 1}; for (auto& [k, v] : m) { k.to_upper(); }"), "typed string key");
			check_eq(std::string("run: Cannot mutate 'k': map keys are read-only"), run("var m = {\"a\": 1}; for (auto& [k, v] : m) { k.to_upper(); }"), "var string key");
			check_eq(std::string("load: cannot mutate 'k': map keys are read-only"), run("map<int, int> m = {1: 1}; for (auto [k, v] : m) { k += 5; }"), "a by-value binding's key is const too");
			check_eq(std::string("run: Cannot mutate 'k': map keys are read-only"), run("var m = {1: 1}; for (auto [k, v] : m) { k += 5; }"), "the same over a var map");
			check_eq(std::string("ok"), run("var m = {1: 1}; int n = 0; for (auto [k, v] : m) { auto c = k; c += 5; n += c; } if (n != 6) { throw \"wrong\"; }"), "a copy of the key is a new value");
		});

		test("reads_copies_const_references_and_the_value_stay_free", [this, typed, dynamic]() {
			struct row { const char* body; const char* shown; };
			const row rows[] = {
				{"for (auto& [k, v] : m) { out += to_string(k.peek()); }", "1:1 2:2 true 12"},
				{"for (auto& kv : m) { out += to_string(kv.first.peek()); }", "1:1 2:2 true 12"},
				{"for (auto& [k, v] : m) { out += to_string(look(k)); }", "1:1 2:2 true 12"},
				{"for (auto& kv : m) { out += to_string(look(kv.first)); }", "1:1 2:2 true 12"},
				{"for (auto& [k, v] : m) { out += to_string(byval(k)); }", "1:1 2:2 true 11"},
				{"for (auto& [k, v] : m) { var kk = k; kk.v = 9; out += to_string(kk.v); }", "1:1 2:2 true 99"},
				{"for (auto& [k, v] : m) { const auto& r = k; out += to_string(r.v); }", "1:1 2:2 true 12"},
				{"for (auto& [k, v] : m) { auto& r = k; out += to_string(r.peek()); }", "1:1 2:2 true 12"},
				{"for (auto& kv : m) { auto& f = kv.first; out += to_string(look(f)); }", "1:1 2:2 true 12"},
				{"for (auto [k, v] : m) { auto p = k; p.v = 9; out += to_string(p.v); }", "1:1 2:2 true 99"},
				{"for (auto kv : m) { P p = kv.first; p.bump(); out += to_string(p.v); }", "1:1 2:2 true 101102"},
				{"for (auto [k, v] : m) { v = 7; out += to_string(v + k.v); }", "1:1 2:2 true 89"},
				{"for (auto k : m.keys()) { k.v = 9; out += to_string(k.v); }", "1:1 2:2 true 99"},
				{"for (auto& [k, v] : m) { v = 5; }", "1:5 2:5 true "},
				{"for (auto& kv : m) { kv.second = 5; }", "1:5 2:5 true "},
			};
			for (const row& r : rows) {
				check_eq(std::string("ok: ") + r.shown, outcome(typed, r.body), std::string("typed: ") + r.body);
				check_eq(std::string("ok: ") + r.shown, outcome(dynamic, r.body), std::string("var: ") + r.body);
				check_eq(std::string("ok: ") + r.shown, outcome(typed, through_reference(r.body)), std::string("map&: ") + r.body);
			}
		});

		test("a_structured_binding_over_a_container_that_is_not_a_map_still_writes", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute("class Q { var first = 0; var second = 0; }");
			check_eq(std::string("[[10, 2], [30, 4]]"), e->execute("var rows = [[1, 2], [3, 4]]; for (auto& [a, b] : rows) { a = a * 10; } to_string(rows)").to_string(), "an array of arrays");
			check_eq((int64_t)7, e->execute("var qs = [Q()]; for (auto& [a, b] : qs) { a = 7; } qs[0].first").as_int(), "an array of objects with first and second");
			check_eq((int64_t)8, e->execute("var ps = [Q()]; for (auto& kv : ps) { kv.first = 8; } ps[0].first").as_int(), "a pair-shaped object by reference");
		});

		test("the_key_is_a_view_not_a_copy", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(R"(
				int COPIES = 0;
				class C { int v = 0; C(int a) { v = a; } C(const C& o) { v = o.v; COPIES = COPIES + 1; } int operator<=>(const C& o) { return v - o.v; } }
				map<C, int> cm = {}; cm[C(1)] = 1; cm[C(2)] = 2;
				var vm = {}; vm[C(1)] = 1; vm[C(2)] = 2;
			)");
			check_eq((int64_t)0, e->execute("COPIES = 0; int n = 0; for (auto& [k, v] : cm) { n += k.v; } COPIES").as_int(), "typed: no copy per iteration");
			check_eq((int64_t)0, e->execute("COPIES = 0; int n2 = 0; for (auto& [k, v] : vm) { n2 += k.v; } COPIES").as_int(), "var: no copy per iteration");
		});

		test("a_function_another_unit_declared_takes_a_key_by_its_parameters", [this]() {
			const auto run = [this](const std::string& map_decl, const std::string& body) {
				auto e = make_engine();
				stdlib::register_all(e);
				e->execute(classes);
				try { e->execute(map_decl + " m[P(1)] = 1; m[P(2)] = 2; " + body); } catch (const std::exception& ex) {
					std::string what = ex.what();
					const size_t at = what.find("error: ");
					if (what.find("static check failed") != std::string::npos && at != std::string::npos) {
						what = what.substr(at + 7);
						if (const size_t end = what.find_first_of("\r\n"); end != std::string::npos) { what = what.substr(0, end); }
						return "load: " + what;
					}
					return "run: " + what;
				}
				return e->execute("show(m)").to_string();
			};
			check_eq(std::string("load: cannot alias 'k': map keys are read-only (copy it instead: var key = k, or take it as const T&)"), run("map<P, int> m = {};", "for (auto& [k, v] : m) { mutate(k); }"), "typed");
			check_eq(std::string("run: Cannot alias 'k': map keys are read-only (copy it instead: var key = k, or take it as const T&)"), run("var m = {};", "for (auto& [k, v] : m) { mutate(k); }"), "var");
			check_eq(std::string("1:1 2:2 true"), run("var m = {};", "int n = 0; for (auto& [k, v] : m) { n += look(k) + byval(k); }"), "a const reference and a value parameter");
			check_eq(std::string("run: Cannot mutate 'k': map keys are read-only and 'bump' writes its receiver (line 2)"), run("map<P, int> m = {};", "for (auto& [k, v] : m) { k.bump(); }"),
			         "a method of another unit's class: the run time sees what it writes");
		});

		test("a_refused_write_leaves_the_map_intact", [this, dynamic]() {
			// before the rule a write through kv.first changed the key in place: the walk showed one entry 9:1 and lost P(1)
			check_eq(std::string("ok: 1:1 2:2 true caught"), outcome(dynamic, "try { for (auto& kv : m) { kv.first.v = 9; } } catch (e) { out = \"caught\"; }"), "a store");
			check_eq(std::string("ok: 1:1 2:2 true caught"), outcome(dynamic, "try { for (auto& kv : m) { kv.first.bump(); } } catch (e) { out = \"caught\"; }"), "a writing method");
			check_eq(std::string("ok: 1:1 2:2 true caught"), outcome(dynamic, "try { for (auto& kv : m) { mutate(kv.first); } } catch (e) { out = \"caught\"; }"), "a reference parameter");
		});
	}
};

}

using const_map_key_tests = jai::foundry::tests::const_map_key_tests;
FOUNDRY_REGISTER(const_map_key_tests)
