#include "../case_table.hpp"

#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/stdlib/reflection.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// `T& get() { return field; }` is the field: whatever stands around the call prints what it prints around the field itself, on every backend
class reference_getters_tests : public suite {
	struct kind { std::string type, made; std::vector<std::string> uses; };

	static std::string put(std::string text, char mark, const std::string& with) {
		for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + with.size())) { text.replace(at, 1, with); }
		return text;
	}

	static std::string classes(const std::string& type, const std::string& made) {
		return "enum E { a, b } math::ivec2 cell(int x) { return math::ivec2(x, 7); } class P { int x = 0; P(int i) { x = i; } int twice() { return x * 2; } void grow() { x += 1; } ~P() { print(`~${x}`); } } "
			"class K { " + type + " f = " + put(made, 'i', "0") + "; int calls = 0; K(int i) { f = " + made + "; } "
			+ type + "& get() { return f; } " + type + "& busy(int by) { calls += by; return f; } " + type + "& either(bool first) { if (first) { return f; } return f; } "
			"void own(int i) { # } } class O { K k = K(1); } "
			+ type + " taken(" + type + " t) { return t; } " + type + "& handed(" + type + "& t) { return t; } int one(K& k) { k.calls += 1; return 1; } ";
	}

	// One use of the place, by every receiver, often enough that the calls are copied where they can be
	static std::string program(const kind& k, const std::string& use, const std::string& place) {
		const auto at = [&](const std::string& receiver) { return put(use, '@', receiver + place); };
		return put(classes(k.type, k.made), '#', at("")) +
			"void local(int i) { K c(i); " + at("c.") + " print(`${c.f}`); } void element(int i) { array<K> cs; cs.push(K(i)); " + at("cs[0].") + " print(`${cs[0].f}`); } "
			"void field(int i) { O o; " + at("o.k.") + " print(`${o.k.f}`); } void named(K& c, int i) { " + at("c.") + " print(`${c.f}`); } "
			"void handle(int i) { auto c = make_shared<K>(i); " + at("c.") + " print(`${c.f}`); } "
			"void all(int i) { K c(i); local(i); element(i); field(i); named(c, i); handle(i); c.own(i); print(`${c.f}`); } for (int i = 0; i < 4; ++i) { all(i); }";
	}

	static std::string run(const std::string& code, backend_type backend, bool reference) {
		auto e = make_default_engine();
		e->set_backend(backend);
		if (reference) { e->vm_reference_mode(true); }
		jai::stdlib::register_reflection_functions(e);
		return printed_output(*e, code);
	}

	// What all three backends print; a difference between them is the answer instead
	static std::string agreed(const std::string& code) {
		const std::string oracle = run(code, backend_type::interpreter, false);
		for (const bool reference : {false, true}) {
			if (const std::string got = run(code, backend_type::vm, reference); got != oracle) { return (reference ? "REFERENCE\n" : "VM\n") + got + "\nINTERPRETER\n" + oracle; }
		}
		return oracle;
	}

public:
	reference_getters_tests() : suite("Reference Getters") {}

	void forge_tests() override {
		test("a_getter_is_its_field_in_every_use", [this]() {
			const std::vector<std::string> numbers{
				"print(@ + 1); print(1 - @); print(-@);", "if (@ > 1) { print(\"more\"); } print(@ > 1 ? 5 : 6);", "@ = 7; @ += 2; ++@; @--; print(@++);", "auto v = @; v += 1; print(v); print(@);",
				"auto& r = @; r += 1; r = r * 2; print(@);", "print(taken(@)); handed(@) += 3; print(@);", "print(`<${@}>`); print(@ == @); print(@ * @ + @);",
				"var v = @; v += 1; print(v); array<var> xs = [@, @]; xs[0] = 9; print(xs);", "auto s = @ * 0; for (int j = 0; j < 5; ++j) { s += @; @ += j; } print(s);",
				"auto t = [&]() { return @; }; print(t());"};
			const std::vector<kind> kinds{
				{"int", "3 + i", numbers}, {"float", "0.5 + i", numbers},
				{"int", "i % 3", {"array<int> xs = [4, 5, 6]; print(xs[@]); xs[@] = 9; print(xs);", "switch (@) { case 0: print(\"none\"); break; case 1: print(\"one\"); break; default: print(\"many\"); }", "while (@ < 5) { @ += 1; } print(~@);"}},
				{"bool", "i % 2 == 0", {"print(!@); if (@) { print(\"yes\"); }", "@ = !@; print(@ && true); print(@ || false);", "bool v = @; v = !v; print(v); print(@);"}},
				{"E", "i % 2 == 0 ? E::a : E::b", {"print(@ == E::a); @ = E::b; print(@);", "switch (@) { case E::a: print(\"first\"); break; case E::b: print(\"second\"); break; }", "E v = @; v = E::a; print(@);"}},
				{"string", "`s${i}`", {
					"print(@ + \"!\"); print(\"!\" + @); print(@ == \"s1\"); print(@ < \"s2\");", "@ += \"x\"; print(@.size()); print(@[0]); print(@.empty());", "string v = @; v += \"y\"; print(v); print(@);",
					"string& r = @; r += \"z\"; print(@);", "print(@.substr(0, 1)); @ += 'q'; @.to_upper(); print(@);", "map<string, int> m; m[@] = 3; print(m[@]); print(m.contains(@));",
					"print(taken(@)); handed(@) += \"h\"; print(@);", "for (char c : @) { print(c); }", "string all = \"\"; for (int j = 0; j < 4; ++j) { all += @; all += \"-\" + @; } print(all);"}},
				{"shared_ptr<P>", "make_shared<P>(i)", {
					"print(@.x); @.x = 8; print(@.twice()); @.grow(); print(@.x);", "print(@ == null); print(@ != null); print(!@); print(@.use_count());", "auto v = @; print(v.use_count()); v.x += 2; print(@.x);",
					"@ = make_shared<P>(50); print(@.x);", "auto& r = @; r = make_shared<P>(60); print(@.x);", "print(taken(@).x); handed(@).x += 1; print(@.x);", "array<shared_ptr<P>> xs = [@, @]; print(@.use_count()); xs.clear(); print(@.use_count());",
					"@ = null; print(@ == null); if (!@) { print(\"gone\"); } @ = make_shared<P>(1);"}},
				{"P", "P(i)", {
					"print(@.x); @.x = 8; print(@.twice()); @.grow(); print(@.x);", "P v = @; v.x += 5; print(v.x); print(@.x);", "P& r = @; r.x += 5; print(@.x);", "@ = P(70); print(@.x);",
					"print(taken(@).x); handed(@).x += 1; print(@.x);", "array<P> xs; xs.push(@); xs[0].x = 90; print(@.x);", "print(@.x + @.twice()); print(@.x > 1 ? @.x : -1);"}},
				{"math::vec3", "math::vec3(i, 2.5, 3.0)", {
					"print(@.x + @.y); print(@); @.x = 8.5; @.y += 1.0; print(@.x); print(@);", "math::vec3 v = @; v.x += 5.0; print(v); print(@);", "auto v = @; @ = v * 2.0; print(v); print(@);",
					"math::vec3& r = @; r.x += 5.0; r *= 2.0; print(@);", "@ += math::vec3(1.0, 1.0, 1.0); @ = @ + @; print(@); print(@ == @);", "print(math::dot(@, @)); print(math::length(@)); print(-@);",
					"print(taken(@)); handed(@).z += 1.0; print(@);", "array<math::vec3> xs = [@, @]; xs[0].x = 90.0; print(xs); print(@); var w = @; w.x = 7.0; print(w); print(@);",
					"float s = 0.0; for (int j = 0; j < 5; ++j) { s += @.x * @.z; @.x += 1.0; } print(s);"}},
				{"math::color", "math::color(0.25 * i, 0.5, 0.75, 1.0)", {"print(@.r + @.a); @.g = 0.125; @ *= 0.5; print(@);", "math::color v = @; v.b = 0.0; print(v); print(@); @ = v; print(@);", "print(math::lerp(@, taken(@), 0.5)); print(@);"}},
				{"math::ivec2", "cell(i)", {"print(@.x * @.y); @.x = 9; @.y -= 2; print(@);", "math::ivec2 v = @; v.x += 1; print(v); print(@); @ += v; print(@);"}},
				{"array<int>", "[i, 2, 3]", {
					"print(@[1]); @[1] = 9; @[0] += 4; print(@.size()); print(@);", "@.push(5); print(@.back()); @.pop(); print(@.empty());", "array<int> v = @; v.push(6); print(v); print(@);", "auto& r = @; r.push(7); print(@);",
					"int s = 0; for (int x : @) { s += x; } print(s); for (auto& x : @) { x += 1; } print(@);", "print(taken(@)); handed(@).push(8); print(@);", "@ = [4]; print(@); @.clear(); print(@.size());",
					"int s = 0; for (int j = 0; j < @.size(); ++j) { s += @[j] * 2; } print(s);", "print(array::map(@, [](int x) { return x + 1; }));", "array<array<int>> xs = [@]; xs[0].push(1); print(@);"}},
				{"map<string, int>", "{\"k\": i}", {
					"print(@[\"k\"]); @[\"k\"] = 9; @[\"z\"] = 1; print(@.size()); print(@);", "print(@.contains(\"k\")); print(@.get(\"q\", 4));", "map<string, int> v = @; v[\"y\"] = 6; print(v); print(@);",
					"for (auto& [k, v] : @) { v += 1; } print(@);", "auto& r = @; r[\"n\"] = 7; print(@);", "print(taken(@)); handed(@)[\"h\"] = 8; print(@); @.clear(); print(@.empty());"}},
			};
			std::string failures;
			for (const auto& k : kinds) {
				for (const auto& use : k.uses) {
					const std::string field = agreed(program(k, use, "f"));
					if (field.find("ERROR") != std::string::npos) { failures += k.type + ": " + use + "\n" + field + "\n"; }
					for (const std::string getter : {"get()", "busy(1)", "either(i > 1)"}) {
						if (const std::string got = agreed(program(k, use, getter)); got != field) { failures += k.type + ", " + getter + ": " + use + "\n" + got + "\nthe field:\n" + field + "\n"; }
					}
				}
			}
			check_true(failures.empty(), failures.substr(0, 4000));
		});

		// The result is a place until something reads it: what runs in between is seen, and the object behind a temporary receiver outlives the reference
		test("the_place_stands_until_it_is_read", [this]() {
			const std::string of_int = put(classes("int", "i"), '#', ""), of_array = put(classes("array<int>", "[i, 2]"), '#', ""), of_object = put(classes("P", "P(i)"), '#', "");
			const std::string raise = " int raise(K& k) { k.f = 40; return 1; } K make(int i) { return K(i); } ";
			std::string failures;
			for (const std::string& code : {
				of_int + raise + "void f(int i) { K c(i); print(c.get() + raise(c)); print(raise(c) + c.get()); int s = c.get() + (c.f = 3); print(s); } for (int i = 0; i < 4; ++i) { f(i); }",
				of_int + raise + "void f(int i) { print(make(i).get() + 1); try { const int& r = make(i).get(); print(r); } catch (e) { print(e); } int v = make(i).get(); print(v); } for (int i = 0; i < 4; ++i) { f(i); }",
				of_int + "void f(int i) { shared_ptr<K> none = null; try { print(none.get() + 1); } catch (e) { print(e); } } for (int i = 0; i < 4; ++i) { f(i); }",
				of_int + "class L : K { override int& get() { calls += 1; return calls; } L(int i) : K(i) {} } int read(K& k) { return k.get(); } K c(5); L d(6); for (int i = 0; i < 6; ++i) { if (i % 2 == 0) { print(read(c)); } else { print(read(d)); } }",
				of_array + "K make(int i) { return K(i); } void f(int i) { print(make(i).get()[1]); print(make(i).get().size()); for (int x : make(i).get()) { print(x); } } for (int i = 0; i < 4; ++i) { f(i); }",
				of_array + "void f(int i) { K c(i); for (int x : c.get()) { if (x == 2) { c.get() = [9]; } print(x); } print(c.f); } for (int i = 0; i < 4; ++i) { f(i); }",
				of_object + "K make(int i) { return K(i); } void f(int i) { print(make(i).get().x); print(make(i).get().twice()); make(i).get().grow(); print(\"end\"); } for (int i = 0; i < 4; ++i) { f(i); }",
				std::string("class V { var v = 1; var& get() { return v; } } void f(V& c) { print(c.get()); c.get() = \"text\"; print(c.get()); c.get() = [1, 2]; print(c.get()[1]); c.get().push(3); print(c.v); c.v = 1; } V c; for (int i = 0; i < 4; ++i) { f(c); }"),
				std::string("class C { int n = 4; int& get() { return n; } } void f(C& c) { print(c.get() + 1); const int& r = c.get(); c.n += 1; print(r); } C c; for (int i = 0; i < 4; ++i) { f(c); }"),
			}) {
				const std::string got = agreed(code);
				if (got.rfind("VM\n", 0) == 0 || got.rfind("REFERENCE\n", 0) == 0 || got.find("ERROR") != std::string::npos) { failures += code + "\n" + got + "\n"; }
			}
			check_true(failures.empty(), failures.substr(0, 4000));
		});

		// `V& obj() { return h; }` over a handle h is the object, as `V& r = h;` is: a copy of the result is another object, a store through it assigns into this one
		test("a_getter_over_a_handle_is_its_object", [this]() {
			const std::string code = R"jai(class V { int k = 0; V(int i) { k = i; } int tell() { return k; } }
class O { shared_ptr<V> h = make_shared<V>(1); array<shared_ptr<V>> hs = [make_shared<V>(1)]; map<string, shared_ptr<V>> ms = {"a": make_shared<V>(1)};
	V& obj() { return h; } V& at(int i) { return hs[i]; } V& operator[](int i) { return hs[i]; } V& named(string s) { return ms[s]; } shared_ptr<V>& handle() { return h; } auto& any() { return h; } }
O o;
void row(string what, function<void()> f) { o = O(); string said = "ok"; try { f(); } catch (e) { said = `${e}`; } print(`${what}: ${said} ${o.h == null ? 0 : o.h.k} ${o.hs[0].k} ${o.ms["a"].k}`); }
void taken(var p) { p.k = 5; print(p.k); }
auto back() { return o.obj(); }
V& pick(shared_ptr<V> p) { return p; }
for (int i = 0; i < 3; ++i) {
	row("auto", []() { auto d = o.obj(); d.k = 5; print(d.k, reflect::type_of(d)); auto e = o.at(0); e.k = 5; print(e.k); auto f = o[0]; f.k = 5; print(f.k); auto g = o.named("a"); g.k = 5; print(g.k); });
	row("var", []() { var d = o.obj(); d.k = 5; print(d.k); var e; e = o.at(0); e.k = 5; print(e.k); });
	row("containers", []() { array<var> xs = [o.obj(), o.at(0)]; xs.push(o.obj()); map<string, var> m = {"a": o.obj()}; m["b"] = o[0]; for (auto& x : xs) { x.k = 5; } m["a"].k = 5; m["b"].k = 5; });
	row("calls", []() { taken(o.obj()); auto d = back(); d.k = 5; print(d.k); auto l = [c = o.obj()]() { return c.k; }; o.h.k = 3; print(l()); });
	row("stores", []() { auto kept = o.h; o.obj() = V(7); o.at(0) = V(8); o.named("a").k = 9; print(kept.k); o[0] = V(10); });
	row("a handle", []() { auto kept = o.h; o.obj() = make_shared<V>(6); print(kept.k, same_object(kept, o.h), same_object(kept, o.obj())); });
	row("a name", []() { V& r = o.obj(); r.k = 4; auto& s = o.at(0); s.k = 4; o.hs[0] = make_shared<V>(2); auto t = r; t.k = 5; print(r.k, o.obj().tell()); });
	row("the handle", []() { auto d = o.handle(); d.k = 5; auto e = o.any(); e.k = 6; });
	row("null", []() { o.h = null; print(o.obj().k); });
	row("a parameter", []() { V& r = pick(make_shared<V>(3)); print(r.k, pick(o.h).tell()); auto d = pick(o.h); d.k = 5; print(d.k); });
})jai";
			const std::string round =
				"5V\n5\n5\n5\nauto: ok 1 1 1\n" "5\n5\nvar: ok 1 1 1\n" "containers: ok 1 1 1\n" "5\n5\n1\ncalls: ok 3 1 1\n" "7\nstores: ok 7 10 9\n"
				"6truetrue\na handle: ok 6 1 1\n" "44\na name: ok 4 2 1\n" "the handle: ok 6 1 1\n" "null: Cannot access 'k' on null ('obj(...)' returned null) 0 1 1\n" "31\n5\na parameter: ok 1 1 1\n";
			check_eq(round + round + round, agreed(code) + "\n");
		});

		// A T& of a member with a setter would write past it, whether the class has a getter or none; a const one, and what writes a part of the member's value, still reach it
		test("a_member_with_a_setter_binds_no_reference", [this]() {
			const std::string code = R"jai(using math::vec3;
class P { int x = 1; }
class M { int w = 1; P p; string s = "ab"; vec3 v = vec3(1.0, 2.0, 3.0); array<int> xs = [1]; int log = 0; #
	void _set_w(int o) { w = o; log += 1; } void _set_p(P o) { p = o; log += 1; } void _set_s(string o) { s = o; log += 1; } void _set_v(vec3 o) { v = o; log += 1; }
	void _set_xs(array<int> o) { xs = o; log += 1; } int& at() { return this.w; } int own() { auto& r = w; r += 1; return w; } }
void inc(int& n) { n += 1; } void grow(P& p) { p.x += 1; } void fill(array<int>& a) { a.push(1); } void more(float& f) { f += 1.0; } int val(const int& n) { return n; }
void t(function<void()> f) { try { f(); print("ok"); } catch (e) { print(`${e}`.substr(0, 56)); } }
void refused(M& m, array<M>& ms, int i) {
	t([&]() { auto& r = m.w; r = 7; }); t([&]() { int& r = ms[i + 1].w; r = 7; }); t([&]() { inc(m.w); }); t([&]() { inc(ms[i + 1].w); });
	t([&]() { grow(m.p); }); t([&]() { fill(m.xs); }); t([&]() { m.at() = 7; }); t([&]() { cast<int&>(m.w) = 7; }); print(`${m.w} ${ms[1].w} ${m.p.x} ${m.xs}`);
}
void written(M& m, array<M>& ms, int i) {
	m.w = 2; const int& c = m.w; const auto& d = ms[i + 1].w; m.w += 1; ms[i + 1].w = 4; inc(m.p.x); inc(ms[i + 1].p.x); int& x = m.p.x; x += 1;
	more(m.v.x); m.v.y = 7.0; ms[i + 1].v.y = 8.0; m.s.append("x"); m.s[0] = 'z'; m.xs.push(2); m.xs[0] = 5;
	print(`${c} ${d} ${val(m.w)} ${m.own()} ${m.p.x} ${ms[1].p.x} ${m.v.x} ${m.v.y} ${ms[1].v.y} ${m.s} ${m.xs} ${m.log} ${ms[1].log}`);
}
for (int k = 0; k < 3; ++k) { M a; array<M> as = [M(), M()]; refused(a, as, 0); M b; array<M> bs = [M(), M()]; written(b, bs, 0); })jai";
			const std::string round = "Cannot take reference of non-lvalue expression (var&/aut\nCannot take reference of non-lvalue expression (var&/aut\n"
				"Cannot pass non-lvalue to reference parameter 'n' of 'in\nCannot pass non-lvalue to reference parameter 'n' of 'in\n"
				"Cannot pass non-lvalue to reference parameter 'p' of 'gr\nCannot pass non-lvalue to reference parameter 'a' of 'fi\n"
				"Function with reference return type must return an lvalu\nCannot take reference of non-lvalue expression in cast<T\n1 1 1 [1]\n"
				"3 4 3 4 3 2 2.0 7.0 8.0 zbx [5, 2] 2 1\n";
			for (const char* getter : {"", "int q = 1; int _get_q() { return q; }"}) { check_eq(round + round + round, agreed(put(code, '#', getter)) + "\n", getter); }
		});

		// The size and the read of a field behind a getter are the field's own: neither calls, nor makes a reference
		test("a_read_through_a_getter_makes_no_reference", [this]() {
			auto e = make_default_engine();
			e->execute("class K { int r = 5; array<int> xs = [1, 2]; string s = \"ab\"; math::vec3 p = math::vec3(1.0, 2.0, 3.0); int& life() { return r; } math::vec3& at() { return p; } array<int>& items() { return xs; } string& name() { return s; } } "
				"int f(K& k, int n) { int sum = 0; for (int i = 0; i < n; ++i) { sum += k.life() + k.items()[1]; if (k.name() == \"ab\") { sum += k.items().size(); } sum += int(k.at().x); k.life() = i; } return sum; } K k; for (int i = 0; i < 4; ++i) { f(k, 50); }");
			const script_value named = e->execute("f");
			const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
			const auto* body = thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
			const std::string listing = body && body->reg_body ? jai::vm::disassemble(*body->reg_body, detail::engine_access::get_symbolizer(*e)) : std::string();
			const size_t place = listing.find("THIS_REF");
			check_true(place != std::string::npos && listing.find("THIS_REF", place + 1) == std::string::npos, "the store alone takes a place:\n" + listing);
			check_true(listing.find("THIS_GET_V") != std::string::npos, "the reads take the value:\n" + listing);
		});
	}
};

}

using reference_getters_tests = jai::foundry::tests::reference_getters_tests;
FOUNDRY_REGISTER(reference_getters_tests)
