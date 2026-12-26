// docs/site/guide/03-value-semantics.html "References and pointers": script a store itself runs (a copy constructor, an operator=, the old value's
// destructor) may move or remove the element the store names. The element takes the value wherever it went; one that is gone raises its removed
// text where a value is left to write or to read back, and never does another element, another entry or the freed buffer take it. Every case holds
// the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build carries
// the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class element_store_follow_tests : public suite {
public:
	element_store_follow_tests() : suite("Element Store Follow") {}

	enum class which { interp, vm, vm_reference };

	// what act() does once, by mode: 0 nothing, 1 clears every container, 2 inserts at the front and adds 40 entries, 3 clears and refills them with
	// others, 4 gives every variable a new container, 5 throws, 6 removes the first element and the entry a
	static constexpr const char* k_program = R"JAI(
		int mode = 0;
		class V { int n = 0; V(int i) { n = i; } V(const V& o) { n = o.n; act(); } }
		class A { int n = 0; A() {} A(int i) { n = i; } A& operator=(int x) { n = x; act(); return this; } A& operator=(const A& o) { n = o.n; act(); return this; } A operator+(int x) { return A(n + x); } }
		class D { int n = 0; D(int i) { n = i; } ~D() { if (n == 77) { act(); } } }
		class L { array<var> open; L(int i) { open = [i, i]; } }
		array<V> a; array<A> as; array<D> ds; array<var> u; array<L> ls; map<string, V> m; map<string, A> am; map<string, var> w;
		void clear_all() { a.clear(); as.clear(); ds.clear(); u.clear(); ls.clear(); m.clear(); am.clear(); w.clear(); }
		void act() {
			int k = mode;
			mode = 0;
			if (k == 1) { clear_all(); }
			if (k == 2) {
				a.insert(0, V(50)); as.insert(0, A(50)); ds.insert(0, D(50)); u.insert(0, 50); ls.insert(0, L(50));
				for (int i = 0; i < 40; ++i) { string t = `x${i}`; m[t] = V(i); am[t] = A(i); w[t] = i; }
			}
			if (k == 3) {
				clear_all();
				a.push(V(60)); as.push(A(60)); ds.push(D(60)); u.push(60); ls.push(L(60));
				m["k"] = V(60); am["k"] = A(60); w["k"] = 60; m["q"] = V(60); am["q"] = A(60); w["q"] = 60;
			}
			if (k == 4) { a = [V(70)]; as = [A(70)]; ds = [D(70)]; u = [70]; ls = [L(70)]; m = {"k": V(70)}; am = {"k": A(70)}; w = {"k": 70}; }
			if (k == 5) { throw "act"; }
			if (k == 6) { a.remove(0); as.remove(0); ds.remove(0); u.remove(0); ls.remove(0); m.remove("a"); am.remove("a"); w.remove("a"); }
		}
		void fresh() {
			mode = 0;
			a = [V(1), V(2), V(3)]; as = [A(1), A(2), A(3)]; ds = [D(1), D(2), D(3)]; u = [1, 2, 3]; ls = [L(1), L(2), L(3)];
			m = {"a": V(1), "k": V(2)}; am = {"a": A(1), "k": A(2)}; w = {"a": 1, "k": 2};
		}
		string shown(var e) { return reflect::type_of(e) == "int" ? `${e}` : `${e.n}`; }
		string all(var xs) { string r = ""; for (int i = 0; i < xs.size(); ++i) { r += (i > 0 ? "," : "") + shown(xs[i]); } return `[${r}]`; }
		string opened() { string r = ""; for (int i = 0; i < ls.size(); ++i) { r += all(ls[i].open); } return r; }
		string at(var xs, string k) { return (xs.has(k) ? shown(xs[k]) : "none") + `/${xs.size()}`; }
	)JAI";

	static std::string run(which a_backend, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = make_default_engine();
		e->set_backend(a_backend == which::interp ? backend_type::interpreter : backend_type::vm);
		if (a_backend == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (a_miss_every) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_label) {
		check_eq(a_expected, run(which::interp, a_script), a_label + ": interpreter");
		check_eq(a_expected, run(which::vm, a_script), a_label + ": vm");
		check_eq(a_expected, run(which::vm_reference, a_script), a_label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u }) { check_eq(a_expected, run(which::vm, a_script, every), a_label + ": a row declined every " + std::to_string(every)); }
		}
	}

	struct row {
		const char* setup;
		const char* body;    // adds what it reads to `said`
		const char* state;
		std::vector<std::string> expected;   // by act()'s mode: what the body said, the error it raised, the containers afterwards
	};
	void rows(const std::vector<row>& a_rows) {
		for (const row& r : a_rows) {
			std::string expected;
			for (const std::string& one : r.expected) { expected += (expected.empty() ? "" : " | ") + one; }
			everywhere(std::string(k_program) + "string one(int k) { fresh(); string said = \"\"; try { " + r.setup + " mode = k; " + r.body +
				" } catch (e) { said = `${e} `; } mode = 0; return said + " + r.state + "; }\n"
				"string out = \"\"; for (int k = 0; k < 7; ++k) { one(k); one(k); out += (k ? \" | \" : \"\") + one(k); } out;", expected, r.body);
		}
	}

	void forge_tests() override {
		const std::string gone = "Reference to a removed array element ", missing = "Reference to a removed map entry ";

		test("an_operator_that_moves_its_own_element_assigns_the_element", [this, gone, missing]() {
			rows({
				{"", "as[1] = 9;", "all(as)", {"[1,9,3]", "[]", "[50,1,9,3]", "[60]", "[70]", "act [1,9,3]", "[9,3]"}},
				{"A x = A(9);", "as[1] = x;", "all(as)", {"[1,9,3]", "[]", "[50,1,9,3]", "[60]", "[70]", "act [1,9,3]", "[9,3]"}},
				{"", "said = `${(as[1] = 9).n} `;", "all(as)", {"9 [1,9,3]", gone + "[]", "9 [50,1,9,3]", gone + "[60]", gone + "[70]", "act [1,9,3]", "9 [9,3]"}},
				{"", "as[1] += 7;", "all(as)", {"[1,9,3]", "[]", "[50,1,9,3]", "[60]", "[70]", "act [1,9,3]", "[9,3]"}},
				{"", "said = `${(as[1] += 7).n} `;", "all(as)", {"9 [1,9,3]", gone + "[]", "9 [50,1,9,3]", gone + "[60]", gone + "[70]", "act [1,9,3]", "9 [9,3]"}},
				{"", "am[\"k\"] = 9;", "at(am, \"k\")", {"9/2", "none/0", "9/42", "60/2", "70/1", "act 9/2", "9/1"}},
				{"", "said = `${(am[\"k\"] = 9).n} `;", "at(am, \"k\")", {"9 9/2", missing + "none/0", "9 9/42", missing + "60/2", missing + "70/1", "act 9/2", "9 9/1"}},
				{"", "said = `${(am[\"k\"] += 7).n} `;", "at(am, \"k\")", {"9 9/2", missing + "none/0", "9 9/42", missing + "60/2", missing + "70/1", "act 9/2", "9 9/1"}},
			});
		});

		test("a_copy_constructor_that_moves_the_element_writes_where_it_went", [this, gone, missing]() {
			rows({
				{"V v = V(9);", "u[1] = v;", "all(u)", {"[1,9,3]", gone + "[]", "[50,1,9,3]", gone + "[60]", gone + "[70]", "act [1,2,3]", "[9,3]"}},
				{"V v = V(9);", "said = `${(u[1] = v).n} `;", "all(u)", {"9 [1,9,3]", gone + "[]", "9 [50,1,9,3]", gone + "[60]", gone + "[70]", "act [1,2,3]", "9 [9,3]"}},
				{"V v = V(9);", "var& e = u[1]; e = v;", "all(u)", {"[1,9,3]", gone + "[]", "[50,1,9,3]", gone + "[60]", gone + "[70]", "act [1,2,3]", "[9,3]"}},
				{"V v = V(9);", "w[\"k\"] = v;", "at(w, \"k\")", {"9/2", missing + "none/0", "9/42", missing + "60/2", missing + "70/1", "act 2/2", "9/1"}},
				{"V v = V(9);", "ls[1].open[1] = v;", "opened()", {"[1,1][2,9][3,3]", gone, "[50,50][1,1][2,9][3,3]", gone + "[60,60]", gone + "[70,70]", "act [1,1][2,2][3,3]", "[2,9][3,3]"}},
			});
		});

		test("the_entry_a_store_makes_leaves_again_when_the_store_raises", [this, missing]() {
			rows({
				{"V v = V(9);", "w[\"q\"] = v;", "at(w, \"q\")", {"9/3", missing + "none/0", "9/43", missing + "60/2", missing + "none/1", "act none/2", "9/2"}},
				{"V v = V(9);", "m[\"q\"] = v;", "at(m, \"q\")", {"9/3", missing + "none/0", "9/43", missing + "60/2", missing + "none/1", "act none/2", "9/2"}},
				{"", "am[\"q\"] = 9;", "at(am, \"q\")", {"9/3", "none/0", "9/43", "60/2", "none/1", "act none/2", "9/2"}},
				{"", "said = `${(am[\"q\"] = 9).n} `;", "at(am, \"q\")", {"9 9/3", missing + "none/0", "9 9/43", missing + "60/2", missing + "none/1", "act none/2", "9 9/2"}},
			});
		});

		test("the_old_value_dies_behind_the_store", [this, gone, missing]() {
			rows({
				{"u[1] = D(77);", "u[1] = 5;", "all(u)", {"[1,5,3]", "[]", "[50,1,5,3]", "[60]", "[70]", "act [1,5,3]", "[5,3]"}},
				{"u[1] = D(77);", "said = `${(u[1] = 5)} `;", "all(u)", {"5 [1,5,3]", gone + "[]", "5 [50,1,5,3]", gone + "[60]", gone + "[70]", "act [1,5,3]", "5 [5,3]"}},
				{"w[\"k\"] = D(77);", "w[\"k\"] = 5;", "at(w, \"k\")", {"5/2", "none/0", "5/42", "60/2", "70/1", "act 5/2", "5/1"}},
				{"w[\"k\"] = D(77);", "said = `${(w[\"k\"] = 5)} `;", "at(w, \"k\")", {"5 5/2", missing + "none/0", "5 5/42", missing + "60/2", missing + "70/1", "act 5/2", "5 5/1"}},
			});
		});

		test("an_array_method_whose_element_changes_the_array_keeps_within_it", [this]() {
			const std::string outside = "Cannot insert at index 1 of an array of size 0 ";
			rows({
				{"V v = V(9);", "a.push(v);", "all(a)", {"[1,2,3,9]", "[9]", "[50,1,2,3,9]", "[60,9]", "[70]", "act [1,2,3]", "[2,3,9]"}},
				{"V v = V(9);", "a.insert(1, v);", "all(a)", {"[1,9,2,3]", outside + "[]", "[50,9,1,2,3]", "[60,9]", "[70]", "act [1,2,3]", "[2,9,3]"}},
				{"V v = V(9);", "u.fill(v);", "all(u)", {"[9,9,9]", "[]", "[9,9,9,3]", "[9]", "[70]", "act [1,2,3]", "[9,9]"}},
				{"array<V> b;", "b = a; said = `${b.size()} `;", "all(a)", {"3 [1,2,3]", "1 []", "3 [50,1,2,3]", "1 [60]", "3 [70]", "act [1,2,3]", "2 [2,3]"}},
				{"map<string, V> b;", "b = m; said = `${b.size()} `;", "at(m, \"k\")", {"2 2/2", "1 none/0", "42 2/42", "3 60/2", "2 70/1", "act 2/2", "2 2/1"}},
				{"ds[0] = D(77);", "ds.remove(0);", "all(ds)", {"[2,3]", "[]", "[50,2,3]", "[60]", "[70]", "act [2,3]", "[3]"}},
				{"ds[1] = D(77);", "ds.resize(1);", "all(ds)", {"[1]", "[]", "[50,1]", "[60]", "[70]", "act [1]", "[]"}},
			});
		});

		test("a_variable_an_index_operator_names_keeps_its_type", [this]() {
			everywhere(R"JAI(
				int count = 1; float rate = 1.0;
				class Q { int k = 1; int& operator[](int i) { if (i == 0) { return count; } return k; } }
				class F { float& operator[](int i) { return rate; } }
				Q q; F f; var text = "text"; var five = 5;
				string refused(function<void()> store) { try { store(); return "stored"; } catch (e) { return "refused"; } }
				string out = "";
				for (int i = 0; i < 3; ++i) { out = refused([&]() { q[0] = text; }) + refused([&]() { q[1] = text; }) + refused([&]() { f[0] = five; }); }
				q[0] = 7;
				out + ` ${count} ${q.k} ${reflect::type_of(count)} ${reflect::type_of(rate)} ${(q[0] = 8) + count}`;
			)JAI", "refusedrefusedstored 7 1 int float 16", "a store through a T& operator[]");
		});
	}
};

}

using element_store_follow_tests = jai::foundry::tests::element_store_follow_tests;
FOUNDRY_REGISTER(element_store_follow_tests)
