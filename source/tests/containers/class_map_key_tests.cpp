#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include "../case_table.hpp"

#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

// A class value keys a map by its class: through < or <=>, else hash() with ==, else by identity with a warning
namespace class_map_key_hosts {
	struct cell {
		int64_t x = 0;
		cell() = default;
		explicit cell(int64_t a_x) : x(a_x) {}
	};
}

namespace jai::foundry::tests {

class class_map_key_tests : public suite {
public:
	class_map_key_tests() : suite("Class Map Keys") {}

	static constexpr const char* classes = R"(
		class P { int v = 0; P(int a) { v = a; } int operator<=>(P o) { return v - o.v; } }
		class H { int v = 0; H(int a) { v = a; } int hash() { return v % 3; } bool operator==(H o) { return v == o.v; } }
		class I { int v = 0; I(int a) { v = a; } }
	)";

	void forge_tests() override {
		test("a_parent_can_find_a_key_after_its_child_changes_the_hash", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(R"jai(
				class Id { int n; void post_load(int v) { ++n; } }
				class Code {
					Id id;
					int hash() { return id.n; }
					bool operator==(const Code& other) { return id.n == other.id.n; }
				}
				class Catalog {
					map<Code, string> names;
					string seen;
					void post_load(int v) { seen = names.get(Code(Id(5)), "missing"); }
				}
				Catalog original;
				original.names[Code(Id(4))] = "tea";
				string inspect(Catalog& c) {
					return format("{} {} {} {}", c.names.keys()[0].id.n, c.seen,
					              c.names.contains(Code(Id(4))), c.names.get(Code(Id(5)), "missing"));
				}
			)jai");
			check_eq(std::string("5 tea false tea"), e->execute("auto j = from_json<Catalog>(to_json(original)); inspect(j);").as_string());
			check_eq(std::string("5 tea false tea"), e->execute("auto b = from_binary<Catalog>(to_binary(original)); inspect(b);").as_string());
		});

		test("a_loaded_map_follows_its_keys_after_their_hooks", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(R"jai(
				class Code {
					int id;
					int operator<=>(const Code& b) { return id - b.id; }
					void post_load(int version) { id = 10 - id; }
				}
				map<Code,int> codes;
				codes[Code(1)] = 20; codes[Code(2)] = 30; codes[Code(3)] = 40;
				string walk(var& table) {
					string result = "";
					for (auto [k, v] : table) result += to_string(k.id);
					return format("{} {} {} {}", result, table.get(Code(7),0), table.get(Code(8),0), table.get(Code(9),0));
				}
			)jai");
			check_eq(std::string("789 40 30 20"), e->execute("auto j = from_json(to_json(codes)); walk(j);").as_string());
			check_eq(std::string("789 40 30 20"), e->execute("auto b = from_binary(to_binary(codes)); walk(b);").as_string());
		});

		test("a_loaded_map_whose_values_convert_follows_its_keys_after_their_hooks", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(R"jai(
				enum Shade { Red, Green, Blue }
				class Price { float amount; void post_load(int v) { amount += 0.5; } }
				class Code {
					int id;
					int hash() { return id; }
					bool operator==(const Code& b) { return id == b.id; }
					void post_load(int version) { id = 10 - id; }
				}
				class Shop {
					map<Code, utf8_string> names;
					map<Code, Shade> shades;
					map<Code, array<Price>> prices;
					array<map<Code, Shade>> shelves;
					string seen;
					string found(int id) {
						string all = "";
						if (names.contains(Code(id))) { all += "n"; }
						if (shades.contains(Code(id))) { all += "s"; }
						if (prices.contains(Code(id))) { all += "p"; }
						if (shelves[0].contains(Code(id))) { all += "r"; }
						return all;
					}
					void post_load(int v) { seen = found(9) + found(1); }
				}
				Shop shop;
				array<Price> two = [Price(1.0), Price(2.0)];
				shop.names[Code(1)] = utf8_string("tea"); shop.shades[Code(1)] = Shade::Blue; shop.prices[Code(1)] = two;
				shop.shelves.push(shop.shades);
				string inspect(Shop& s) {
					return format("{} {}{} {} {} {}", s.seen, s.found(9), s.found(1), s.names[Code(9)], s.shades[Code(9)] == Shade::Blue, s.prices[Code(9)][1].amount);
				}
			)jai");
			check_eq(std::string("nspr nspr tea true 2.5"), e->execute("auto j = from_json<Shop>(to_json(shop)); inspect(j);").as_string());
			check_eq(std::string("nspr nspr tea true 2.5"), e->execute("auto b = from_binary<Shop>(to_binary(shop)); inspect(b);").as_string());
			check_eq(std::string("nspr nspr tea true 2.5"), e->execute("Shop l = from_json(to_json(shop)); inspect(l);").as_string());
		});

		test("an_ordered_class_keys_by_its_order", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(classes);
			e->execute(R"(
				var m = {};
				m[P(3)] = "c"; m[P(1)] = "a"; m[P(2)] = "b"; m[P(1)] = "A";
				string walk = "";
				for (auto& [k, v] : m) { walk += to_string(k.v) + v; }
			)");
			check_eq((int64_t)3, e->execute("m.size()").as_int());
			check_eq(std::string("A"), e->execute("m[P(1)]").as<std::string>());
			check_eq(true, e->execute("m.contains(P(2)) && !m.contains(P(4))").as_bool());
			check_eq(std::string("1A2b3c"), e->execute("walk").as<std::string>());
			check_eq(true, e->execute("m.remove(P(2)) && m.size() == 2").as_bool());
			check_eq(true, e->execute("var x = {}; x[P(1)] = 1; var y = {}; y[P(1)] = 1; var z = {}; z[P(2)] = 1; x == y && x != z").as_bool());
			check_eq(true, e->execute("var c = m; c[P(9)] = \"z\"; c.size() == 3 && m.size() == 2 && c[P(1)] == \"A\"").as_bool());
		});

		// C++'s map holds a copy of the key operator[] made an entry with
		test("a_store_copies_the_key_of_the_entry_it_makes", []() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{R"(map<V, int> m; V k; for (int i = 0; i < 3; ++i) { k.x = i; m[k] = i; } print(m, m[k]);)", "{V{x: 0}: 0, V{x: 1}: 1, V{x: 2}: 2}2"},
				{R"(map<L, int> m; L k; for (int i = 0; i < 3; ++i) { k.x = i; m[k] = i; } print(m, m[k]);)", "{L{x: 0}: 0, L{x: 1}: 1, L{x: 2}: 2}2"},
				{R"(map<S, int> m; S k; for (int i = 0; i < 3; ++i) { k.x = i; m[k] = i; } print(m, m[k]);)", "{S{x: 0}: 0, S{x: 1}: 1, S{x: 2}: 2}2"},
				{R"(var m = {}; S k(1); m[k] = 1; k.x = 2; print(m);)", "{S{x: 1}: 1}"},
				{R"(map<S, int> m; array<S> a = [S(1), S(2)]; m[a[0]] = 1; a[0].x = 8; print(m);)", "{S{x: 1}: 1}"},
				{R"(class P { S s; } P p; p.s.x = 1; map<S, int> m; m[p.s] = 1; p.s.x = 8; print(m);)", "{S{x: 1}: 1}"},
				{R"(void f(map<S, int>& m, S& k) { m[k] = 1; k.x = 8; } map<S, int> m; S s(1); f(m, s); print(m, s);)", "{S{x: 1}: 1}S{x: 8}"},
				{R"(S& id(S& s) { return s; } map<S, int> m; S k(1); m[id(k)] = 1; k.x = 2; print(m);)", "{S{x: 1}: 1}"},
				{R"(map<S, S> m; S k(1); m[k] = k; k.x = 2; print(m);)", "{S{x: 1}: S{x: 1}}"},
				{R"(map<S, int> m; S k(1); auto f = [&]() { m[k] = 1; k.x = 4; }; f(); print(m);)", "{S{x: 1}: 1}"},
				// one copy as the entry is made, none over an entry; a temporary moves in
				{R"(void f() { map<C, int> m; C k(1); m[k] = 1; print("stored"); m[k] = 2; print("again"); print(m[k], m.contains(k)); k.x = 5; print(m); } f();)", "copy 1\nstored\nagain\n2true\n{C{x: 1}: 2}\n~5\n~1"},
				{R"(void f() { map<C, int> m; m[C(1)] = 1; print("stored"); m[C(1)] = 2; print("again"); print(m); } f();)", "stored\n~1\nagain\n{C{x: 1}: 2}\n~1"},
				// a copy constructor that throws leaves the map as it was, as does a refused value
				{R"(class T { int x; T() {} T(const T& o) { throw "no"; } int hash() { return x; } bool operator==(const T& o) { return true; } } map<T, int> m; T k; try { m[k] = 1; } catch (e) { print("caught ", e); } print(m.size());)", "caught no\n0"},
				{R"(map<S, int> m; S k(1); var bad = "s"; try { m[k] = bad; } catch (e) { print(e); } print(m);)", "Cannot assign 'string' to element of type 'int'\n{}"},
				// so a nocopy class's named object is refused, as push refuses it, and its temporary taken
				{R"(nocopy class N { int x; int hash() { return x; } bool operator==(const N& o) { return x == o.x; } } map<N, int> m; N k; try { m[k] = 1; } catch (e) { print(e); } m[N()] = 2; print(m.size());)", "Cannot copy an instance of nocopy class 'N': hold it by reference (auto&/var&) or share it (shared_ptr)\n1"},
				// a reference names the entry, whatever becomes of the name it was found by
				{R"(map<S, int> m; S k(1); m[k] = 1; auto& r = m[k]; k.x = 7; m[S(9)] = 3; r = 5; print(m);)", "{S{x: 1}: 5, S{x: 9}: 3}"},
				{R"(void f() { bool c = true; map<S, int> m; m[S(1)] = 1; S k(1); int& r = c ? m[k] : m[k]; k.x = 7; m[S(9)] = 3; r = 5; print(m); } f();)", "{S{x: 1}: 5, S{x: 9}: 3}"},
				// a key found by identity stays the object it was stored as
				{R"(map<I, int> m; I k; k.x = 1; m[k] = 1; k.x = 2; print(m, m[k]);)", "{I{x: 2}: 1}1"},
				{R"(map<J, int> m; J k; k.x = 1; m[k] = 1; print(m, m[k]);)", "{J{x: 1}: 1}1"},
				{R"(map<var, int> m; array<int> a = [1]; m[a] = 1; a.push(2); print(m, m[a]);)", "{[1, 2]: 1}1"},
			}, R"(class V { int x; V() {} V(int a) { x = a; } int operator<=>(const V& o) { return x <=> o.x; } } class L { int x; bool operator<(const L& o) { return x < o.x; } }
				class S { int x; S() {} S(int a) { x = a; } bool operator==(const S& o) { return x == o.x; } int hash() { return x; } } class I { int x; } class J { int x; int hash() { return x; } }
				class C { int x; C() {} C(int a) { x = a; } C(const C& o) { x = o.x; print("copy ", x); } ~C() { print("~", x); } int operator<=>(const C& o) { return x <=> o.x; } }
			)", true);
		});

		test("an_error_inside_a_key_operator_keeps_its_names_and_numbers", []() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{R"(class W { int v = 1; bool operator<(const W& o) { array<int> a = [1]; return a[7] < 2; } } map<W, int> m; m[W()] = 1; try { m[W()] = 2; } catch (e) { print(e); } print(m.size());)", "Array index 7 out of bounds for array of size 1\n1"},
				{R"(class U { var s = "zz"; int hash() { return cast<int>(s); } bool operator==(const U& o) { return true; } } map<U, int> m; try { m[U()] = 1; } catch (e) { print(e); } print(m.size());)", "Cannot cast 'string' to 'int'\n0"},
			}, "", true);
		});

		test("a_reload_that_changes_a_key_class_operators_rekeys_live_maps", [this]() {
			// a reload re-derives each map's run of the class's keys: re-sorted, re-hashed or back to identity; keys the new order
			// calls one key become the first of them in that order, as an insert finds it
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute("class K { int v = 0; K(int a) { v = a; } bool operator<(K o) { return v < o.v; } }\n"
			           "var m = {}; for (int i = 0; i < 6; ++i) { m[K(i)] = i; }\n"
			           "string walk() { string s = \"\"; for (auto& [k, v] : m) { s += to_string(k.v) + \":\" + to_string(v) + \" \"; } return s; }");
			e->execute("class K { int v = 0; K(int a) { v = a; } bool operator<(K o) { return v > o.v; } }");
			check_eq(std::string("true true 6"), e->execute("to_string(m.has(K(3))) + \" \" + to_string(m.has(K(0))) + \" \" + to_string(m.size())").to_string());
			e->execute("m[K(1)] = 100;");
			check_eq(std::string("5:5 4:4 3:3 2:2 1:100 0:0 "), e->execute("walk()").to_string(), "the reversed order, one key per value");
			e->execute("class K { int v = 0; K(int a) { v = a; } bool operator<(K o) { return v / 2 < o.v / 2; } }");
			check_eq(std::string("1:100 3:3 5:5 "), e->execute("walk()").to_string(), "keys the new order merges keep the first of them");
			check_eq(true, e->execute("m.has(K(0)) && m[K(2)] == 3 && m.size() == 3").as_bool());
			e->execute("class K { int v = 0; K(int a) { v = a; } int hash() { return v % 2; } bool operator==(K o) { return v % 4 == o.v % 4; } }");
			check_eq(std::string("1:100 3:3 "), e->execute("walk()").to_string(), "a class that hashes now: 5 and 1 are one key");
			check_eq(true, e->execute("m.has(K(7)) && !m.has(K(2)) && m.remove(K(3)) && m.size() == 1").as_bool());
			e->execute("class K { int v = 0; K(int a) { v = a; } }");
			check_eq(true, e->execute("!m.has(K(1)) && m.size() == 1").as_bool(), "a class without key operators keys by identity again");
		});

		test("a_hashed_class_keys_by_hash_and_equality", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(classes);
			e->execute(R"(
				var m = {};
				m[H(1)] = "one"; m[H(4)] = "four"; m[H(2)] = "two"; m[H(1)] = "uno";
				string walk = "";
				for (auto& [k, v] : m) { walk += to_string(k.v); }
			)");
			check_eq((int64_t)3, e->execute("m.size()").as_int());
			check_eq(std::string("uno"), e->execute("m[H(1)]").as<std::string>());
			check_eq(std::string("four"), e->execute("m[H(4)]").as<std::string>());
			check_eq(true, e->execute("walk == \"142\" || walk == \"412\"").as_bool());
		});

		test("a_bound_class_with_less_keys_by_it", [this]() {
			using class_map_key_hosts::cell;
			auto e = make_engine();
			stdlib::register_all(e);
			dynamic_binder<cell>(*e, "Cell")
				.constructor<int64_t>()
				.property("x", &cell::x)
				.method("<", [](const cell& a_self, const cell& a_other) { return a_self.x < a_other.x; })
				.build();
			e->execute("var m = {}; m[Cell(2)] = 1; m[Cell(1)] = 2; m[Cell(2)] = 3;");
			check_eq((int64_t)2, e->execute("m.size()").as_int());
			check_eq((int64_t)3, e->execute("m[Cell(2)]").as_int());
			check_eq((int64_t)1, e->execute("int first = 0; for (auto& [k, v] : m) { first = k.x; break; } first").as_int());
		});

		test("a_class_with_neither_keys_by_identity_and_warns_once", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			std::vector<std::string> warnings;
			e->set_script_warning_handler([&](const std::string& a_message) { warnings.push_back(a_message); });
			e->execute(classes);
			e->execute("var m = {}; I a = I(1); m[a] = 1; m[I(1)] = 2; m[I(1)] = 3; bool found = m.contains(a);");
			check_eq((int64_t)3, e->execute("m.size()").as_int());
			check_eq(true, e->execute("found").as_bool());
			check_eq((size_t)1, warnings.size());
			check_true(!warnings.empty() && warnings[0].find("map keys of class 'I' compare by identity") != std::string::npos, warnings.empty() ? std::string("none") : warnings[0]);
			auto report = e->check(std::string(classes) + "map<I, int> n = {}; n[I(1)] = 1;");
			bool warned = false;
			for (const auto& d : report.diagnostics) { warned = warned || d.message.find("map keys of class 'I' compare by identity") != std::string::npos; }
			std::string all;
			for (const auto& d : report.diagnostics) { all += d.message + "|"; }
			check_true(warned, all);
		});

		test("a_key_operator_that_throws_leaves_the_map_unchanged", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(R"(
				class T { int v = 0; T(int a) { v = a; } bool operator<(T o) { if (o.v == 7 || v == 7) { throw "boom"; } return v < o.v; } }
				var m = {};
				m[T(1)] = 1;
				string caught = "";
				try { m[T(7)] = 2; } catch (err) { caught = err; }
			)");
			check_eq(std::string("boom"), e->execute("caught").as<std::string>());
			check_eq((int64_t)1, e->execute("m.size()").as_int());
			// a store runs the comparisons of its one search, as std::map does: a largest key is never a comparison's receiver
			e->execute(R"(
				class O { int a = 0; O(int x) { a = x; } bool operator<(O o) { if (a == 99) { throw "receiver"; } return a < o.a; } }
				var n = {};
				n[O(2)] = 2; n[O(1)] = 1;
				string late = "none";
				try { n[O(99)] = 9; } catch (err) { late = err; }
			)");
			check_eq(std::string("none"), e->execute("late").as<std::string>());
			check_eq((int64_t)3, e->execute("n.size()").as_int());
		});

		// a key operator that throws once propagates its first throw: the subscript never retries into a copy that loses the write
		test("a_key_operator_that_throws_once_raises_and_a_retried_store_lands", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(R"(
				int calls = 0;
				bool armed = false;
				class T { int v = 0; T(int a) { v = a; } bool operator<(T o) { calls += 1; if (armed) { armed = false; throw "boom"; } return v < o.v; } }
				var m = {};
				m[T(1)] = 1;
				armed = true;
				calls = 0;
				string caught = "";
				try { m[T(2)] = 2; } catch (err) { caught = err; }
				int failing_calls = calls;
				m[T(2)] = 2;
			)");
			check_eq(std::string("boom"), e->execute("caught").as<std::string>());
			check_eq((int64_t)1, e->execute("failing_calls").as_int(), "the comparator ran once for the failing store");
			check_eq((int64_t)2, e->execute("m.size()").as_int(), "the store after the throw lands");
			check_eq((int64_t)2, e->execute("m[T(2)]").as_int());
		});

		test("erasing_the_current_class_key_inside_a_range_for_continues_after_it", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(classes);
			e->execute(R"(
				var m = {};
				for (int i = 0; i < 5; i++) { m[P(i)] = i; }
				string seen = "";
				for (auto& [k, v] : m) { seen += to_string(k.v); if (k.v == 2) { m.remove(P(2)); } }
			)");
			check_eq(std::string("01234"), e->execute("seen").as<std::string>());
			check_eq((int64_t)4, e->execute("m.size()").as_int());
		});
		// cast<int> of a weak_ptr reads the object it locks, as a shared_ptr's does (the class's to_int()); an empty or expired one is null
		test("cast_int_of_a_weak_ptr_forwards_to_its_objects_conversion", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(classes);
			const auto raised = [&](const std::string& code) {
				try { return e->execute(code).to_string(); } catch (const std::exception& ex) { return std::string(ex.what()); }
			};
			e->execute(R"(
				class T { int n = 0; T(int a) { n = a; } int to_int() { return n * 10; } }
				shared_ptr<T> t = new T(5); weak_ptr<T> wt = t;
				shared_ptr<T> gone = new T(7); weak_ptr<T> wgone = gone; gone = null;
				shared_ptr<I> i = new I(1); weak_ptr<I> wi = i;
			)");
			check_eq(std::string("50 50"), raised("to_string(cast<int>(wt)) + \" \" + to_string(cast<int>(t));"), "a live weak_ptr and its shared_ptr");
			check_eq(std::string("Cannot cast 'null' to 'int'"), raised("cast<int>(wgone);"), "an expired weak_ptr");
			check_eq(std::string("Cannot cast 'null' to 'int'"), raised("weak_ptr<T> nothing; cast<int>(nothing);"), "an empty weak_ptr");
			check_eq(std::string("Cannot cast 'null' to 'int'"), raised("shared_ptr<T> none; cast<int>(none);"), "an empty shared_ptr");
			check_eq(std::string("Cannot cast 'I' to 'int'"), raised("cast<int>(wi);"), "a class with no int conversion");
		});

		// an empty handle is a key, and a range-for copies it as itself
		test("an_empty_handle_key_walks", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(classes);
			check_eq(std::string("null true"), e->execute(R"(
				shared_ptr<I> none; var m = {}; m[none] = "null";
				string s = "";
				for (auto& [k, v] : m) { s += v + " " + to_string(k == null); }
				s;
			)").to_string());
		});

		// A handle (shared_ptr or weak_ptr) is no map key: its object can change or die under the key, and its address is not
		// deterministic; refused at load where the key type is spelled and at the operation otherwise. Handles as values,
		// a handle to a map and class-value keys stay valid
		test("a_handle_is_no_map_key", [this]() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->execute(classes);
			const auto raised = [&](const std::string& code) {
				try { e->execute(code); } catch (const std::exception& ex) { return std::string(ex.what()); }
				return std::string("no error");
			};
			const std::string shared = "a map key cannot be a handle ('shared_ptr<P>'): key by cast<int>(key) or by a value (map<P, V>)";
			const std::string weak = "a map key cannot be a handle ('weak_ptr<P>'): key by cast<int>(key) or by a value (map<P, V>)";
			e->execute("var m = {}; m[1] = 1; shared_ptr<P> h = new P(1); weak_ptr<P> w = h; var held = h;");
			check_eq(shared, raised("m[h] = 2;"), "an insertion");
			check_eq(shared, raised("var x = m[h];"), "a read");
			check_eq(shared, raised("m.contains(h);"), "a lookup");
			check_eq(shared, raised("m.remove(h);"), "a removal");
			check_eq(shared, raised("m[held] = 2;"), "a var holding the handle");
			check_eq(weak, raised("m[w] = 2;"), "a weak_ptr");
			check_eq((int64_t)1, e->execute("m.size()").as_int());
			const auto load = [&](const std::string& code, const std::string& text) {
				const std::string got = raised(code);
				check_true(got.find(text) != std::string::npos, code + " -> " + got);
			};
			load("map<shared_ptr<P>, int> t = {};", shared);
			load("map<weak_ptr<P>, int> t = {};", weak);
			load("map<int, map<shared_ptr<P>, int>> nested = {};", shared);
			check_eq(std::string("no error"), raised(R"(
				map<int, shared_ptr<map<P, int>>> handles_to_maps = {};
				map<int, shared_ptr<P>> values = {}; values[1] = new P(3);
				map<P, weak_ptr<P>> observers = {}; observers[P(1)] = h;
				map<P, int> heavy = {}; heavy[P(4)] = 4;
				if (values[1].v != 3 || observers[P(1)].lock().v != 1 || heavy[P(4)] != 4) { throw "wrong"; }
			)"), "handles as values, a handle to a map, class-value keys");
		});

		// a host call's argument that is a map entry's reference resolves through the key class's own order, which runs a call of its own
		// while the host call's site is pending: that call does not take the site's arguments for its own
		const auto host_call_engine = []() {
			auto e = make_engine();
			stdlib::register_all(e);
			e->add_function("echo", [](int64_t a_value) { return a_value; });
			dynamic_binder<class_map_key_hosts::cell>(*e, "Cell")
				.constructor<int64_t>()
				.property("x", &class_map_key_hosts::cell::x)
				.method("plus", [](const class_map_key_hosts::cell& a_self, int64_t a_more) { return a_self.x + a_more; })
				.build();
			e->execute(R"(
				class L { int v = 0; L(int a) { v = a; } bool operator<(L o) { return v < o.v; } }
				class S { int v = 0; S(int a) { v = a; } int operator<=>(S o) { return v - o.v; } }
				var m = {}; m[L(1)] = 1; m[L(2)] = 2; m[L(3)] = 3;
				map<S, int> t = {}; t[S(1)] = 4; t[S(2)] = 5;
				var lists = {}; lists[L(1)] = [6, 7];
				Cell c = Cell(10);
			)");
			return e;
		};

		test("an_operator_less_keys_entry_passed_to_a_host_function_reads_its_value", [this, host_call_engine]() {
			check_eq(std::string("2"), host_call_engine()->execute("to_string(m[L(2)])").as<std::string>());
		});

		test("an_operator_spaceship_keys_entry_in_a_typed_map_passed_to_a_host_function_reads_its_value", [this, host_call_engine]() {
			check_eq(std::string("5"), host_call_engine()->execute("to_string(t[S(2)])").as<std::string>());
		});

		test("an_ordered_keys_entry_passed_to_a_function_the_host_registers_reads_its_value", [this, host_call_engine]() {
			check_eq((int64_t)3, host_call_engine()->execute("echo(m[L(3)])").as_int());
		});

		test("an_ordered_keys_entry_passed_to_a_host_method_reads_its_value", [this, host_call_engine]() {
			check_eq((int64_t)12, host_call_engine()->execute("c.plus(m[L(2)])").as_int());
		});

		test("an_ordered_keys_nested_subscript_passed_to_a_host_function_reads_its_value", [this, host_call_engine]() {
			check_eq(std::string("7"), host_call_engine()->execute("to_string(lists[L(1)][1])").as<std::string>());
		});

		test("an_ordered_keys_missing_entry_passed_to_a_host_function_raises_its_text", [this, host_call_engine]() {
			std::string missing;
			try { host_call_engine()->execute("to_string(m[L(9)]);"); } catch (const std::exception& ex) { missing = ex.what(); }
			check_true(missing.find("not found in map") != std::string::npos, "a missing key raises its text: " + missing);
		});
	}
};

}

using class_map_key_tests = jai::foundry::tests::class_map_key_tests;
FOUNDRY_REGISTER(class_map_key_tests)
