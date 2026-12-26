#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

namespace jai::foundry::tests {

// Copy constructors, destructors and comparisons that change the very container a statement copies, walks, sorts or empties. What the statement answers is
// its own affair; every object that was made dies exactly once, and the engine goes on
class changed_while_copied_tests : public suite {
public:
	changed_while_copied_tests() : suite("Changed While Copied") {}

	void forge_tests() override {
		test("every_object_dies_once_whatever_its_copies_and_deaths_do_to_the_containers", [this]() {
			const std::string program = R"jai(
				int alive = 0; int calls = 0; int changes = 0; bool changing = false;
				class E {
					int n = 0; string s = "";
					E() { ++alive; }
					E(int k) { ++alive; n = k; s = `a text that is long enough ${k}`; }
					E(const E& o) { ++alive; n = o.n; s = o.s; hit(); }
					~E() { --alive; if (at_death) { hit(); } }
					bool operator<(const E& o) { hit(); return n < o.n; }
					bool operator==(const E& o) { hit(); return n == o.n; }
					int hash() { return n; }
				}
				class Holder { E e; }
				array<E> a; map<string, E> m; map<int, E> mi; array<array<E>> aa; var v = []; Holder holder;
				coroutine E each() { for (int i = 0; i < 4; ++i) { yield a[i]; } }
				void hit() {
					++calls;
					if (!changing || calls % 3 != 1 || changes == 4) { return; }
					++changes; changing = false; change(); changing = true;
				}
				void drop_all() { changing = false; a.clear(); m.clear(); mi.clear(); aa.clear(); v = 0; holder.e = E(); }
				string wrong = "";
				void run(string name, function<int()> site) {
					drop_all();
					for (int i = 0; i < 6; ++i) { a.push(E(i)); m[`key ${i}`] = E(i); mi[i] = E(i); aa.push([E(i)]); }
					calls = 0; changes = 0; changing = true;
					try { site(); } catch (e) {}
					drop_all();
					if (alive != 1) { wrong += `${name}: ${alive - 1} `; alive = 1; }
				}
				run("walk", []() -> int { int t = 0; for (auto x : a) { t += x.n; } return t; });
				run("typed walk", []() -> int { int t = 0; for (E x : a) { t += x.n; } return t; });
				run("walk by reference", []() -> int { int t = 0; for (auto& x : a) { t += x.n; x = E(7); } return t; });
				run("early return", []() -> int { for (auto x : a) { E q = E(4); if (x.n == 2) { return q.n; } } return 0; });
				run("walk of pairs", []() -> int { int t = 0; for (auto p : m) { t += p.second.n; } return t; });
				run("walk of entries", []() -> int { int t = 0; for (auto [k, x] : m) { t += x.n; } return t; });
				run("walk that erases", []() -> int { int t = 0; for (auto& [k, x] : m) { t += x.n; m.erase(k); } return t; });
				run("walk of a coroutine", []() -> int { int t = 0; for (auto x : each()) { t += x.n; } return t; });
				run("array copy", []() -> int { array<E> b = a; return b.size(); });
				run("map copy", []() -> int { map<string, E> b = m; return b.size(); });
				run("nested copy", []() -> int { array<array<E>> b = aa; return b.size(); });
				run("untyped copy", []() -> int { v = [a[0], a[1]]; auto w = v; return w.size(); });
				run("element", []() -> int { E x = a[2]; return x.n; });
				run("entry", []() -> int { E x = m["key 1"]; return x.n; });
				run("element store", []() -> int { a[1] = a[2]; return a[1].n; });
				run("entry store", []() -> int { m["key 4"] = m["key 5"]; return m["key 4"].n; });
				run("field store", []() -> int { holder.e = a[1]; return holder.e.n; });
				run("push", []() -> int { a.push(a[0]); return a.size(); });
				run("insert", []() -> int { a.insert(1, a[0]); return a.size(); });
				run("append", []() -> int { a.append(a); return a.size(); });
				run("argument", []() -> int { auto f = [](E x) { return x.n; }; return f(a[3]) + f(mi[3]); });
				run("array argument", []() -> int { auto f = [](array<E> x) { return x.size(); }; return f(a); });
				run("result", []() -> int { auto f = []() -> E { return a[4]; }; return f().n; });
				run("capture", []() -> int { E c = a[1]; auto f = [c, a]() { return c.n + a.size(); }; return f(); });
				run("capture replaced", []() -> int { auto f = [a]() { return a.size(); }; f = [a]() { return a.size() + 1; }; return f(); });
				run("literals", []() -> int { array<E> b = [a[0], a[1], a[2]]; map<string, E> c = {"p": a[0], "q": m["key 3"]}; return b.size() + c.size(); });
				run("sort", []() -> int { a.sort(); return a.size(); });
				run("sort by", []() -> int { a.sort([](const E& p, const E& q) { hit(); return p.n > q.n; }); return a.size(); });
				run("search", []() -> int { return a.index_of(E(4)) + (a.contains(E(5)) ? 1 : 0); });
				run("compare", []() -> int { array<E> b = [E(0), E(1), E(2), E(3), E(4), E(5)]; return a == b ? 1 : 0; });
				run("map compare", []() -> int { map<int, E> b = {0: E(0), 1: E(1), 2: E(2), 3: E(3)}; return mi == b ? 1 : 0; });
				run("slice", []() -> int { a.slice(1, 2); return a.size(); });
				run("slice copy", []() -> int { auto b = array::slice(a, 1, 4); return b.size(); });
				run("unpacked slice", []() -> int { auto [x, y] = array::slice(a, 0, 2); return x.n + y.n; });
				run("filter", []() -> int { a.filter([](const E& x) { return x.n > 3; }); return a.size(); });
				run("filter copy", []() -> int { auto b = array::filter(a, [](const E& x) { hit(); return x.n % 2 == 0; }); return b.size(); });
				run("map copy by a function", []() -> int { auto b = array::map(a, [](const E& x) { hit(); return x.n; }); return b.size(); });
				run("for_each", []() -> int { int t = 0; a.for_each([&t](const E& x) { hit(); t += x.n; }); return t; });
				run("remove_if", []() -> int { a.remove_if([](const E& x) { hit(); return x.n == 2; }); return a.size(); });
				run("remove", []() -> int { a.remove(E(3)); a.erase(1); E x = a.pop(); return a.size() + x.n; });
				run("resize", []() -> int { a.resize(9, a[0]); a.resize(1); return a.size(); });
				run("clear", []() -> int { a.clear(); m.clear(); return a.size() + m.size(); });
				run("map erase", []() -> int { m.erase("key 3"); return m.size(); });
				run("map merge", []() -> int { map<string, E> o = {"key 1": E(5)}; m.merge(o); return m.size(); });
				run("map values", []() -> int { auto b = m.values(); return b.size(); });
				run("reassigned", []() -> int { a = [E(1)]; m = {"q": E(1)}; aa[1] = [E(3)]; aa.pop(); return a.size() + m.size(); });
				run("handles", []() -> int { array<shared_ptr<E>> h = [make_shared<E>(1), make_shared<E>(2)]; h[0] = make_shared<E>(3); h.pop(); h.clear(); return h.size(); });
				run("thrown past", []() -> int { try { E q = E(4); throw "x"; } catch (e) { return a.size(); } return 0; });
				run("json", []() -> int { return to_json(a).size() + to_json(m).size(); });
				wrong
			)jai";
			const std::pair<const char*, const char*> cases[] = {   // when, change()
				{"false", "for (int i = 0; i < 40; ++i) { a.push(E(100 + i)); m[`new ${i}`] = E(i); mi[100 + i] = E(i); aa.push([E(i)]); }"},
				{"false", "a.clear(); m.clear(); mi.clear(); aa.clear();"},
				{"false", "if (!a.empty()) { a.pop(); } m.erase(\"key 0\"); m.erase(\"key 1\"); m.erase(\"key 2\"); mi.erase(0); mi.erase(1); if (!aa.empty()) { aa.pop(); }"},
				{"false", "a = [E(9)]; m = {\"z\": E(9)}; mi = {7: E(9)}; aa = [[E(9)]];"},
				{"true", "for (int i = 0; i < 40; ++i) { a.push(E(100 + i)); m[`new ${i}`] = E(i); mi[100 + i] = E(i); aa.push([E(i)]); }"},
				{"true", "a.clear(); m.clear(); mi.clear(); aa.clear();"},
				{"true", "if (!a.empty()) { a.pop(); } m.erase(\"key 0\"); m.erase(\"key 1\"); m.erase(\"key 2\"); mi.erase(0); mi.erase(1); if (!aa.empty()) { aa.pop(); }"},
				{"true", "a = [E(9)]; m = {\"z\": E(9)}; mi = {7: E(9)}; aa = [[E(9)]];"},
			};
			check_each(cases, [&](const auto& c) {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				check_eq(std::string(), eng->execute("const bool at_death = " + std::string(c.first) + ";\nvoid change() { " + c.second + " }\n" + program).template as<std::string>());
			});
		});
	}
};

}

using changed_while_copied_tests = jai::foundry::tests::changed_while_copied_tests;
FOUNDRY_REGISTER(changed_while_copied_tests)
