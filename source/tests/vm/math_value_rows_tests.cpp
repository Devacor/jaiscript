// A math value passes to a typed parameter, returns under its declared type and lands in a declaration as a string does: its node shared where the
// value stands, which a write unshares. An operator's result takes the node of an operand that ends, a compound writes where its target stands. None
// of it may be seen: every row runs on both backends, with proofs on and off, lowered and boxed
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/math/types.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/disassembler.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

class math_value_rows_tests : public suite {
public:
	math_value_rows_tests() : suite("Math Value Rows") {}

	static std::string run(const std::vector<std::string>& steps, bool use_vm, bool proofs, bool lowering, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
		e->type_proofs(proofs);
		e->aggregate_lowering(lowering);
		e->execution_budget(0);
		if (miss_every) { e->cells_miss_every(miss_every); }
		stdlib::register_all(*e);
		std::string result;
		for (const std::string& step : steps) {
			if (!result.empty()) { result += "#"; }
			try { result += e->execute(step).to_string(); } catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
		}
		return result;
	}

	void agrees(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		for (const bool lowering : {true, false}) {
			for (const bool proofs : {true, false}) {
				for (const bool use_vm : {false, true}) {
					check_eq(expected, run(steps, use_vm, proofs, lowering), label + (use_vm ? " (vm" : " (interpreter") + (proofs ? "" : ", proofs off") + (lowering ? ")" : ", boxed)"));
				}
			}
		}
	}

	static std::string listing(jai::engine& e, const char* name) {
		const script_value named = e.execute(name);
		const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
		const auto* body = thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
		return body && body->reg_body ? jai::vm::disassemble(*body->reg_body, detail::engine_access::get_symbolizer(e)) : std::string();
	}

	// The names of the words of a loop that sums the expression
	static std::string words_of(const std::string& expression) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend_type::vm);
		e->aggregate_lowering(false);
		stdlib::register_all(*e);
		(void)e->execute(R"JAI(
			class B { float f = 0.5; float g = 1.5; math::vec3 p = math::vec3(1, 2, 3); array<float> list = [1.0, 2.0]; float _get_got() { return f; } float scaled(float by) { return f * by; } }
			namespace ns { array<float> list = [1.0, 2.0]; } array<float> G = [1.0, 2.0]; float given(int i) { return i * 0.5; }
			float of(array<float>& xs, B& b, array<B>& os, map<string, float>& m, map<string, B>& ms, array<math::vec3>& vs, shared_ptr<B> h) {
				var& same = G; float s = 0.0; for (int i = 0; i < 1; ++i) { s += )JAI" + expression + R"JAI(; } return s;
			}
			array<float> xs = [1.0, 2.0]; B b; array<B> os = [B(), B()]; map<string, float> m = {"k": 1.0, "l": 2.0}; map<string, B> ms = {"k": B()}; array<math::vec3> vs = [b.p, b.p];
			auto h = make_shared<B>(); for (int k = 0; k < 40; ++k) { of(xs, b, os, m, ms, vs, h); }
		)JAI");
		const std::string text = listing(*e, "of");
		std::string result;
		for (size_t name = text.find('\t'); name != std::string::npos; name = text.find('\t', name + 1)) { result += text.substr(name + 1, text.find_first_of(" \n", name) - name - 1) + "\n"; }
		return result;
	}

	void forge_tests() override {
		test("a_local_a_call_takes_by_value_stays_in_components", [this]() {
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			(void)e->execute(R"JAI(using math::vec2;
				float value(vec2 v) { return v.x; } float lent(const vec2& v) { return v.x; } void writes(vec2& v) { v.x = 1.0; } void part(float& f) { f = 1.0; }
				class Field { float at(vec2 p) { return p.x; } } Field ground; shared_ptr<Field> sky = make_shared<Field>();
				class Scene { Field field; shared_ptr<Field> other = make_shared<Field>(); float at(vec2 p) { return p.y; } }
				float to_functions(vec2 a, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = a + a; r += p.x + p.y; if (i > 5) { r += value(p) + lent(p); } r += p.x * p.y + p.x - p.y; } return r; }
				float to_methods(const Scene& s, vec2 a, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = a + a; r += p.x + p.y; if (i > 5) { r += s.at(p) + s.field.at(p); } r += p.x * p.y + p.x - p.y; } return r; }
				float to_held(const Scene& s, vec2 a, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = a + a; r += p.x + p.y; if (i > 5) { r += s.other.at(p); } r += p.x * p.y; } return r; }
				float to_globals(vec2 a, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = a + a; r += p.x + p.y; if (i > 5) { r += ground.at(p) + sky.at(p); } r += p.x * p.y + p.x - p.y; } return r; }
				float to_reference(vec2 a, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = a + a; r += p.x + p.y; if (i > 5) { writes(p); } r += p.x * p.y; } return r; }
				float to_part(vec2 a, int n) { float r = 0.0; for (int i = 0; i < n; ++i) { vec2 p = a + a; r += p.x + p.y; if (i > 5) { part(p.x); } r += p.x * p.y; } return r; }
				Scene s; vec2 a = vec2(1, 2); to_functions(a, 9); to_methods(s, a, 9); to_held(s, a, 9); to_globals(a, 9); to_reference(a, 9); to_part(a, 9);)JAI");
			for (const char* name : {"to_functions", "to_methods", "to_held", "to_globals"}) {
				const std::string text = listing(*e, name);
				check_true(text.find("VEC_MAKE") != std::string::npos && text.find("DECL_V") == std::string::npos, std::string("made where the call stands: ") + name + " " + text);
			}
			const std::string copied = listing(*e, "to_functions");
			check_true(copied.substr(0, copied.find("kind exits")).find("VEC_MAKE") == std::string::npos, "a copied callee reads the components themselves: " + copied);
			for (const char* name : {"to_reference", "to_part"}) { check_true(listing(*e, name).find("DECL_V") != std::string::npos, std::string("the callee writes it: ") + name + " " + listing(*e, name)); }
		});

		test("numbers_make_a_vector_each_rounded_once", [this]() {
			agrees({ R"JAI(
			class Path { float r = 0.5; math::vec3 at(float t) { float s = t * r; return math::vec3(s, t + 1.0, 0.1); } math::vec2 whole(int n) { return math::vec2(n, n); } math::ivec2 cell(int i) { return math::ivec2(i / 2, i); } }
			string made(Path& on, int big, float third, int far) {
				string r = "";
				for (int i = 0; i < 3; ++i) {
					float x = third * i; int n = big + i;
					math::vec2 a = math::vec2(n, x); math::vec3 b = math::vec3(x, i, -0.0); math::vec4 c = math::vec4(1.0 / (i - 1), x, n, i);
					math::color d = math::color(x, 0.1, i); math::color k = math::color(x, 0.1, i, x); math::ivec3 f = math::ivec3(i, -i, 2147483647); math::vec3 g = on.at(x); math::ivec2 h = on.cell(i + 5);
					r += `${a} ${b} ${c} ${d} ${k} ${f} ${g} ${h} ${cast<int>(on.whole(n).y)}\n`;
					try { math::ivec2 o = math::ivec2(i, far + i); r += `${o}\n`; } catch (e) { r += `${e}\n`; }
				}
				return r;
			}
			Path P;
			made(P, 9007199791611905, 1.0 / 3.0, 2147483646) + made(P, -16777217, 0.1, -2147483649);
			)JAI" }, R"((9.0072e+15, 0.0) (0.0, 0.0, -0.0) (-1.0, 0.0, 9.0072e+15, 0.0) (0.0, 0.1, 0.0, 1.0) (0.0, 0.1, 0.0, 0.0) (0, 0, 2147483647) (0.0, 1.0, 0.1) (2, 5) 9007200328482816
(0, 2147483646)
(9.0072e+15, 0.33333334) (0.33333334, 1.0, -0.0) (inf, 0.33333334, 9.0072e+15, 1.0) (0.33333334, 0.1, 1.0, 1.0) (0.33333334, 0.1, 1.0, 0.33333334) (1, -1, 2147483647) (0.16666667, 1.3333334, 0.1) (3, 6) 9007200328482816
(1, 2147483647)
(9.0072e+15, 0.6666667) (0.6666667, 2.0, -0.0) (1.0, 0.6666667, 9.0072e+15, 2.0) (0.6666667, 0.1, 2.0, 1.0) (0.6666667, 0.1, 2.0, 0.6666667) (2, -2, 2147483647) (0.33333334, 1.6666666, 0.1) (3, 7) 9007200328482816
Integer overflow: the value does not fit an int32 component
(-16777216.0, 0.0) (0.0, 0.0, -0.0) (-1.0, 0.0, -16777216.0, 0.0) (0.0, 0.1, 0.0, 1.0) (0.0, 0.1, 0.0, 0.0) (0, 0, 2147483647) (0.0, 1.0, 0.1) (2, 5) -16777216
Integer overflow: the value does not fit an int32 component
(-16777216.0, 0.1) (0.1, 1.0, -0.0) (inf, 0.1, -16777216.0, 1.0) (0.1, 0.1, 1.0, 1.0) (0.1, 0.1, 1.0, 0.1) (1, -1, 2147483647) (0.05, 1.1, 0.1) (3, 6) -16777216
(1, -2147483648)
(-16777215.0, 0.2) (0.2, 2.0, -0.0) (1.0, 0.2, -16777215.0, 2.0) (0.2, 0.1, 2.0, 1.0) (0.2, 0.1, 2.0, 0.2) (2, -2, 2147483647) (0.1, 1.2, 0.1) (3, 7) -16777215
(2, -2147483647)
)", "made of numbers");
		});

		test("a_copy_never_sees_another_names_write", [this]() {
			agrees({ R"JAI(
			class Holder { math::vec3 p = math::vec3(1, 2, 3); math::color c = math::color(0.5, 0.25, 0, 1); math::ivec2 cell = math::ivec2(3, 4); }
			math::vec3 G(1, 2, 3);
			Holder H;
			string t(var v) { return to_string(v); }
			string written(math::vec3 a) { a.x = 9; a *= 2.0; return t(a); }
			string twice(math::vec3 a, math::vec3 b) { a.y = 7; string r = t(a) + t(b); b.x = 5; return r + t(a) + t(b); }
			string by_component(math::vec3 a) { float& r = a.x; r = 8.0; r += 0.5; return t(a); }
			string by_member(math::vec3 a, Holder& h) { h.p.x = 6; string r = t(a) + t(h.p); a.z = 0; return r + t(a) + t(h.p); }
			string sees(const math::vec3& a) { string r = t(a); G.x = 40; return r + t(a) + `${a.x}`; }
			string sees_field(const math::vec3& a, Holder& h) { string r = t(a); h.p.y = 50; r += t(a); h.p = math::vec3(7, 8, 9); return r + t(a); }
			void stores(math::vec3& a, math::vec3 b) { a = b; a.x += 1; b.x = 100; a.y += b.y; }
			math::vec3 own() { math::vec3 r(1, 2, 3); function<void()> f = [&]() { r.x = 4; }; f(); return r; }
			math::vec3 param(math::vec3 a) { return a; }
			math::vec3 param_written(math::vec3 a) { a.x = 3; return a; }
			math::vec3 global_out() { return G; }
			math::vec3 field_out(Holder& h) { return h.p; }
			math::vec3 element_out(array<math::vec3>& a, int i) { return a[i]; }
			math::vec3 widened(math::ivec3 a) { return a; }
			math::vec3 of_var(var v) { return v; }
			var any_out(math::vec3 a) { return a; }
			math::vec2 v2(math::vec2 a, float k) { return a * k; }
			math::ivec2 iv2(math::ivec2 a, int k) { a.x += k; return a; }
			math::ivec3 iv3(math::ivec3 a, int k) { a.z -= k; return a; }
			math::vec4 v4(math::vec4 a, math::vec4 b) { return a + b; }
			math::color col(math::color a, math::color b) { a.r = 1; return math::mix_rgb(a, b, 0.5); }
			string raised(function<string()> f) { try { return f(); } catch (e) { return "raised: " + to_string(e); } }
			class Shape { math::vec3 at; Shape(math::vec3 a) : at(a) {} math::vec3 moved(math::vec3 d) { at += d; return at; } math::vec3 where() { return at; } bool same(math::vec3 o) { return at == o; } }
			class Ball : Shape { Ball(math::vec3 a) : Shape(a) {} }
			)JAI" R"JAI(
			string all() {
				string r = "";
				for (int i = 0; i < 1; ++i) {
					math::vec3 v(1, 2, 3); Holder h; array<math::vec3> a = [math::vec3(1, 2, 3), math::vec3(4, 5, 6)];
					r += "w" + written(v) + t(v) + written(h.p) + t(h.p) + written(a[1]) + t(a[1]) + written(math::vec3(1, 1, 1));
					r += "\n2" + twice(v, v) + t(v) + twice(h.p, h.p) + t(h.p);
					r += "\nr" + by_component(v) + t(v) + by_component(h.p) + t(h.p);
					r += "\nm" + by_member(h.p, h) + t(h.p);
					G = math::vec3(1, 2, 3); r += "\ng" + sees(G) + t(G); r += sees_field(h.p, h);
					stores(v, v); r += "\ns" + t(v); stores(h.p, a[0]); r += t(h.p) + t(a[0]); stores(a[1], a[0]); r += t(a[1]) + t(a[0]);
					math::vec3 o = own(); o.y = 0; math::vec3 q = param(v); q.x = -1; math::vec3 u = param_written(v); u.z = -2; math::vec3 g = global_out(); g.x = -3;
					math::vec3 f = field_out(h); f.y = -4; math::vec3 e = element_out(a, 1); e.z = -5;
					r += "\no" + t(o) + t(q) + t(u) + t(v) + t(g) + t(G) + t(f) + t(h.p) + t(e) + t(a[1]);
					auto z = param(v); z.x = 11; auto y = h.p; y.x = 12; var w = param(v); w.x = 13; const math::vec3 k = field_out(h); auto l = a[0]; l.x = 14;
					r += "\na" + t(z) + t(y) + t(w) + t(k) + t(l) + t(v) + t(h.p) + t(a[0]);
					var held = v; r += "\nv" + written(held) + t(held) + t(of_var(held)) + t(any_out(v)) + t(widened(math::ivec3(1, 2, 3))); held = "text";
					r += raised([&]() { return written(held); }) + raised([&]() { return t(of_var(held)); }) + raised([&]() { return t(of_var(math::vec2(1, 2))); }) + raised([&]() { return t(of_var(math::ivec3(1, 2, 3))); });
					r += "\nk" + t(v2(math::vec2(1, 2), 0.1)) + t(iv2(h.cell, 5)) + t(h.cell) + t(iv3(math::ivec3(1, 2, 3), 4)) + t(v4(math::vec4(1, 2, 3, 4), math::vec4(1, 1, 1, 1))) + t(col(h.c, h.c)) + t(h.c);
					Ball b(v); r += "\nb" + t(b.moved(v)) + t(v) + t(b.where()) + (b.same(b.at) ? "same" : "other"); math::vec3 m = b.where(); m.x = 0; r += t(m) + t(b.at);
				}
				return r;
			}
			string twice_run() { string first = all(); for (int i = 0; i < 3; ++i) { if (all() != first) { return "a later run differs"; } } return first; }
			twice_run();
			)JAI" },
			       "w(18.0, 4.0, 6.0)(1.0, 2.0, 3.0)(18.0, 4.0, 6.0)(1.0, 2.0, 3.0)(18.0, 10.0, 12.0)(4.0, 5.0, 6.0)(18.0, 2.0, 2.0)\n"
			       "2(1.0, 7.0, 3.0)(1.0, 2.0, 3.0)(1.0, 7.0, 3.0)(5.0, 2.0, 3.0)(1.0, 2.0, 3.0)(1.0, 7.0, 3.0)(1.0, 2.0, 3.0)(1.0, 7.0, 3.0)(5.0, 2.0, 3.0)(1.0, 2.0, 3.0)\n"
			       "r(8.5, 2.0, 3.0)(1.0, 2.0, 3.0)(8.5, 2.0, 3.0)(1.0, 2.0, 3.0)\n"
			       "m(1.0, 2.0, 3.0)(6.0, 2.0, 3.0)(1.0, 2.0, 0.0)(6.0, 2.0, 3.0)(6.0, 2.0, 3.0)\n"
			       "g(1.0, 2.0, 3.0)(40.0, 2.0, 3.0)40.0(40.0, 2.0, 3.0)(6.0, 2.0, 3.0)(6.0, 50.0, 3.0)(7.0, 8.0, 9.0)\n"
			       "s(2.0, 4.0, 3.0)(2.0, 4.0, 3.0)(1.0, 2.0, 3.0)(2.0, 4.0, 3.0)(1.0, 2.0, 3.0)\n"
			       "o(4.0, 0.0, 3.0)(-1.0, 4.0, 3.0)(3.0, 4.0, -2.0)(2.0, 4.0, 3.0)(-3.0, 2.0, 3.0)(40.0, 2.0, 3.0)(2.0, -4.0, 3.0)(2.0, 4.0, 3.0)(2.0, 4.0, -5.0)(2.0, 4.0, 3.0)\n"
			       "a(11.0, 4.0, 3.0)(12.0, 4.0, 3.0)(13.0, 4.0, 3.0)(2.0, 4.0, 3.0)(14.0, 2.0, 3.0)(2.0, 4.0, 3.0)(2.0, 4.0, 3.0)(1.0, 2.0, 3.0)\n"
			       "v(18.0, 8.0, 6.0)(2.0, 4.0, 3.0)(2.0, 4.0, 3.0)(2.0, 4.0, 3.0)(1.0, 2.0, 3.0)raised: Cannot pass string to parameter 'a' of 'written' (declared math::vec3)raised: Cannot return string from 'of_var' (declared -> math::vec3)raised: Cannot return math::vec2 from 'of_var' (declared -> math::vec3)(1.0, 2.0, 3.0)\n"
			       "k(0.1, 0.2)(8, 4)(3, 4)(1, 2, -1)(2.0, 3.0, 4.0, 5.0)(0.75, 0.25, 0.0, 1.0)(0.5, 0.25, 0.0, 1.0)\n"
			       "b(4.0, 8.0, 6.0)(2.0, 4.0, 3.0)(4.0, 8.0, 6.0)same(0.0, 8.0, 6.0)(4.0, 8.0, 6.0)", "parameters, returns and declarations");
		});

		test("every_kind_refuses_another_with_the_sites_text", [this]() {
			const std::vector<std::string> kinds = {"math::vec2", "math::ivec2", "math::vec3", "math::ivec3", "math::vec4", "math::color"};
			const auto widens = [](const std::string& from, const std::string& to) { return from == "math::ivec2" ? to == "math::vec2" : from == "math::ivec3" && to == "math::vec3"; };
			for (const std::string& declared : kinds) {
				for (const std::string& given : kinds) {
					const bool lands = given == declared || widens(given, declared);
					agrees({ "string kind(" + declared + " v) { return reflect::type_of(v); } " + declared + " back(var v) { return v; } class K { string kind(" + declared + " v) { return reflect::type_of(v); } }\n"
					         "string raised(function<string()> f) { string r = \"\"; for (int i = 0; i < 3; ++i) { try { r = f(); } catch (e) { r = to_string(e); } } return r; }\n"
					         "string run() { var v = " + given + "(); K k; return raised([&]() { return kind(v); }) + \"|\" + raised([&]() { return k.kind(v); }) + \"|\" + raised([&]() { return reflect::type_of(back(v)); }); }\n run();" },
					       lands ? declared + "|" + declared + "|" + declared
					             : "Cannot pass " + given + " to parameter 'v' of 'kind' (declared " + declared + ")|Cannot pass " + given + " to parameter 'v' of 'kind' (declared " + declared +
					                   ")|Cannot return " + given + " from 'back' (declared -> " + declared + ")",
					       given + " for " + declared);
				}
			}
		});

		test("overloads_go_by_the_kind", [this]() {
			const std::string once = "v3(0.0, 2.0, 3.0)v2(0.0, 5.0)i3(0, 7, 8)c(0.0, 1.0, 1.0, 1.0)g3(1.0, 0.0, 3.0)g2(4.0, 0.0)(1.0, 2.0, 3.0)(4.0, 5.0)";
			agrees({ R"JAI(
			string f(math::vec3 a) { a.x = 0; return "v3" + to_string(a); }
			string f(math::vec2 a) { a.x = 0; return "v2" + to_string(a); }
			string f(math::ivec3 a) { a.x = 0; return "i3" + to_string(a); }
			string f(math::color a) { a.r = 0; return "c" + to_string(a); }
			class M { string g(math::vec3 a) { a.y = 0; return "g3" + to_string(a); } string g(math::vec2 a) { a.y = 0; return "g2" + to_string(a); } }
			string run() { M m; string r = ""; math::vec3 a(1, 2, 3); math::vec2 b(4, 5); math::ivec3 c(6, 7, 8); math::color d(1, 1, 1, 1);
				for (int i = 0; i < 3; ++i) { r += f(a) + f(b) + f(c) + f(d) + m.g(a) + m.g(b) + to_string(a) + to_string(b); } return r; }
			run();
			)JAI" }, once + once + once, "free functions and methods");
		});

		test("a_subclass_that_declares_the_field_with_another_kind", [this]() {
			const std::string once = "(2.0, 2.0, 3.0)(1.0, 2.0, 3.0)Cannot return math::vec2 from 'get' (declared -> math::vec3)(5.0, 5.0, 6.0)(4, 5, 6)";
			agrees({ R"JAI(
			class A { math::vec3 p = math::vec3(1, 2, 3); math::vec3 get() { return p; } }
			class B : A { math::vec2 p = math::vec2(8, 9); }
			class C : A { math::ivec3 p = math::ivec3(4, 5, 6); }
			string look(A& a) { try { math::vec3 k = a.get(); k.x += 1; return to_string(k) + to_string(a.p); } catch (e) { return to_string(e); } }
			string run() { A a; B b; C c; string r = ""; for (int i = 0; i < 2; ++i) { r += look(a) + look(b) + look(c); } return r; }
			run();
			)JAI" }, once + once, "one getter over three field kinds");
		});

		test("a_reload_changes_the_type_between_two_calls", [this]() {
			agrees({ "class Q { math::vec3 p = math::vec3(1, 2, 3); } math::vec3 out(Q& q) { return q.p; }"
			         "string use() { string r = \"\"; for (int i = 0; i < 3; ++i) { Q q; math::vec3 v = out(q); v.x = 9; r = to_string(v) + to_string(q.p); } return r; } use();",
			         "class Q { math::ivec3 p = math::ivec3(4, 5, 6); } use();" },
			       "(9.0, 2.0, 3.0)(1.0, 2.0, 3.0)#(9.0, 5.0, 6.0)(4, 5, 6)", "a field's kind");
			agrees({ "class Q { math::vec3 p = math::vec3(1, 2, 3); } Q kept; math::vec3 out() { return kept.p; }"
			         "string use() { string r = \"\"; for (int i = 0; i < 3; ++i) { math::vec3 v = out(); v.x = 9; r = to_string(v) + to_string(kept.p); } return r; } use();",
			         "class Q { int id = 7; math::vec3 p = math::vec3(1, 2, 3); math::vec3 d = math::vec3(4, 5, 6); } use();", "kept.p.y = 8; use() + to_string(kept.d);" },
			       "(9.0, 2.0, 3.0)(1.0, 2.0, 3.0)#(9.0, 2.0, 3.0)(1.0, 2.0, 3.0)#(9.0, 8.0, 3.0)(1.0, 8.0, 3.0)(4.0, 5.0, 6.0)", "a class that gains fields");
			agrees({ "string take(math::vec3 a) { a.x = 0; return to_string(a); }"
			         "string calls(var v) { string r = \"\"; for (int i = 0; i < 3; ++i) { try { r = take(v); } catch (e) { r = to_string(e); } } return r; } calls(math::vec3(1, 2, 3)) + calls(math::vec2(1, 2));",
			         "string take(math::vec2 a) { a.x = 5; return to_string(a); } calls(math::vec3(1, 2, 3)) + calls(math::vec2(1, 2));" },
			       "(0.0, 2.0, 3.0)Cannot pass math::vec2 to parameter 'a' of 'take' (declared math::vec3)#(0.0, 2.0, 3.0)(5.0, 2.0)", "a later overload");
		});

		test("a_worker_writes_its_own_copy_of_a_shared_vector", [this]() {
			const std::string once = "(1.0, 2.0, 3.0)(7.0, 1.0, 2.0)(32.0, 9.0, 10.0)(256.0, 9.0, 10.0)(9, 3)";
			agrees({ R"JAI(
			math::vec3 push(math::vec3 p, math::vec3 d) { p += d; p.x *= 2.0; return p; }
			math::ivec2 step(math::ivec2 c, int k) { c.y += k; return c; }
			string run() {
				math::vec3 shared(1, 2, 3); array<math::vec3> ps; for (int i = 0; i < 64; ++i) { ps.push(math::vec3(i, 1, 2)); }
				array<math::vec3> out = ps; array<math::ivec2> cells; for (int i = 0; i < 64; ++i) { cells.push(math::ivec2(i, 0)); }
				parallel_for (auto& p, auto& o, auto& c : ps, out, cells) { math::vec3 mine = shared; mine.y = 5; o = push(p, shared); o += push(mine, p); c = step(c, 3); }
				return to_string(shared) + to_string(ps[7]) + to_string(out[7]) + to_string(out[63]) + to_string(cells[9]);
			}
			run() + run();
			)JAI" }, once + once, "a call in a parallel_for body");
		});

		test("operators_and_compounds_leave_every_other_name_alone", [this]() {
			const std::string code = R"JAI(
			class Holder { math::vec3 p = math::vec3(1, 2, 3); math::vec3 q = math::vec3(4, 5, 6); math::color c = math::color(0.5, 0.25, 0, 1); math::ivec2 cell = math::ivec2(3, 4); var any = math::vec2(1, 2);
				void go(math::vec3 d, float k) { p += d * k; q -= p; p *= 2.0; q /= 2; c += c; cell += math::ivec2(1, 1); cell *= 3; any += math::vec2(0.5, 0.5); }
				math::vec3 last(math::vec3 d) { return p += d; } }
			class Pair { Holder h; array<math::vec3> ps = [math::vec3(1, 1, 1), math::vec3(2, 2, 2)]; }
			class Mine { float w = 2.0; Mine(float a) : w(a) {} math::vec3 operator*(math::vec3 v) { return v * w + 100.0; } string operator+(math::vec3 v) { return "mine+" + to_string(v); } }
			math::vec3 G(1, 2, 3);
			string t(var v) { return to_string(v); }
			string kinds() {
				string r = "";
				math::vec2 a2(1, 2); math::vec2 b2(3, 5); math::vec3 a3(1, 2, 3); math::vec3 b3(3, 5, 7); math::vec4 a4(1, 2, 3, 4); math::vec4 b4(3, 5, 7, 9); math::color ac(1, 2, 3, 4); math::color bc(3, 5, 7, 9); math::ivec2 ai(1, 2); math::ivec2 bi(3, 5); math::ivec3 aj(1, 2, 3); math::ivec3 bj(3, 5, 7);
				r += t(a2 + b2) + t(a2 - b2) + t(a2 * b2) + t(a2 / b2) + t(a2 * 2) + t(0.5 * a2) + t(1 - a2) + t(a2 / 0) + t(3 / a2);
				r += "\n" + t(a3 + b3) + t(a3 - b3) + t(a3 * b3) + t(a3 / b3) + t(a3 * 2) + t(0.5 * a3) + t(1 - a3) + t(a3 + 0.1) + t(3 / a3);
				r += "\n" + t(a4 + b4) + t(a4 - b4) + t(a4 * b4) + t(a4 / b4) + t(a4 * 2) + t(0.5 * a4) + t(1 - a4) + t(a4 + 0.1) + t(3 / a4);
				r += "\n" + t(ac + bc) + t(ac - bc) + t(ac * bc) + t(ac / bc) + t(ac * 2) + t(0.5 * ac) + t(1 - ac) + t(ac + 0.1) + t(3 / ac);
				r += "\n" + t(ai + bi) + t(ai - bi) + t(ai * bi) + t(bi / ai) + t(ai * 2) + t(5 * ai) + t(1 - ai) + t(ai % 2) + t(7 / ai) + t(7 % bi);
				r += "\n" + t(aj + bj) + t(aj - bj) + t(aj * bj) + t(bj / aj) + t(aj * 2) + t(5 * aj) + t(1 - aj) + t(aj % 2) + t(7 / aj) + t(7 % bj);
				return r;
			}
			string nodes(Holder& h, const math::vec3& c, math::vec3& w) {
				string r = "";
				math::vec3 a(1, 2, 3); math::vec3 b = a; float k = 0.5; math::vec3 q;
				math::vec3 s = a + b * k - (c - a) / 2.0 + 1;
				r += t(s) + t(a) + t(b) + t(c);
				math::vec3 u = (q = a + b) * 2.0; u.x = 0; r += t(q) + t(u);
				math::vec3 v = a + a; v.y = 9; r += t(a) + t(v) + t((a + b) * (a + b)) + t(a - a) + t(2.0 * (a + b)) + t((a + b) - 2.0 * a);
				w = w + a; r += t(w); w += a; w *= 2; r += t(w); a += a; r += t(a) + t(b); b -= a; b /= 2; r += t(b);
				math::vec3 keep = b; b += 1; b *= b; r += t(keep) + t(b); keep += keep; r += t(keep);
				array<math::vec3> x = [a, b]; math::vec3 e = x[0]; x[0] += b; x[0] *= 0.5; x[1] -= x[0]; x[1] += x[1]; r += t(e) + t(x[0]) + t(x[1]) + t(a) + t(b);
				var any = a; any += b; any *= 2; r += t(any) + t(a) + t(any * 2.0) + t(any + a);
				array<var> mix = [a, 3, b]; mix[0] += a; mix[2] *= 2.0; mix[1] += 4; r += t(mix) + t(a) + t(b);
				return r;
			}
			string fields() {
				string r = ""; Holder h; math::vec3 old = h.p; math::vec3 d(1, 1, 1);
				h.p += d; h.p *= 2.0; h.p -= h.p / 4; h.p += h.p; h.p /= 2; h.q *= h.p; h.c += h.c; h.cell += math::ivec2(1, 2); h.cell /= 2; h.any += math::vec2(1, 1);
				r += t(old) + t(d) + t(h.p) + t(h.q) + t(h.c) + t(h.cell) + t(h.any);
				h.go(d, 0.5); r += t(h.p) + t(h.q) + t(h.c) + t(h.cell) + t(h.any) + t(d); math::vec3 l = h.last(d); l.x = 0; r += t(l) + t(h.p);
				Pair p; math::vec3 e = p.ps[1]; p.h.p += d; p.h.p *= p.h.q; p.ps[1] += d; p.ps[0] -= p.ps[1]; p.ps[0].x += 5; r += t(p.h.p) + t(p.ps) + t(e);
				math::vec3& m = p.ps[0]; m += d; m = m * 2.0; math::vec3& n = p.h.p; n -= d; n = n + m; r += t(p.ps) + t(p.h.p) + t(m) + t(n);
				for (auto& x : p.ps) { x += d; x *= 2.0; } for (int i = 0; i < 2; ++i) { p.ps[i] -= 1; } r += t(p.ps) + t(d);
				G += d; G *= 2; r += t(G); ::G -= d; r += t(G); G = math::vec3(1, 2, 3);
				return r;
			}
			string looks(const math::vec3& c, function<void()> f) { string r = t(c) + t(c * 2.0); f(); r += t(c) + t(c * 2.0) + t(c + c); return r; }
			string captured() {
				math::vec3 v(1, 2, 3); string r = looks(v, [&]() { v.x = 10; }); r += looks(v, [&]() { v += v; }) + looks(v, [&]() { v = v * 2.0; }) + t(v);
				Holder h; r += looks(h.p, [&]() { h.p += math::vec3(1, 1, 1); }) + looks(h.p, [&]() { h.p.y = 0; }); auto grow = [&](math::vec3 d) { v += d; return v * 2.0; }; r += t(grow(v)) + t(v);
				auto held = [v]() { v += 1.0; return v; }; r += t(held()) + t(held()) + t(v); return r;
			}
			string classes() { Mine m(3.0); math::vec3 v(1, 2, 3); return t(m * v) + t(m + v) + t(m * (v + v)) + t(m * v * 2.0) + t(2.0 * (m * v) - v) + `p = ${v + v}${v * 2}`; }
			string again(function<string()> f) { string first = f(); for (int i = 0; i < 5; ++i) { if (f() != first) { return "a later run differs"; } } return first; }
			string rest() { Holder h; math::vec3 w(1, 1, 1); return nodes(h, h.p, w) + t(w) + nodes(h, w, w) + "\n" + fields() + "\n" + classes(); }
			)JAI";
			agrees({ code + "again(kinds);" },
			       "(4.0, 7.0)(-2.0, -3.0)(3.0, 10.0)(0.33333334, 0.4)(2.0, 4.0)(0.5, 1.0)(0.0, -1.0)(inf, inf)(3.0, 1.5)\n"
			       "(4.0, 7.0, 10.0)(-2.0, -3.0, -4.0)(3.0, 10.0, 21.0)(0.33333334, 0.4, 0.42857143)(2.0, 4.0, 6.0)(0.5, 1.0, 1.5)(0.0, -1.0, -2.0)(1.1, 2.1, 3.1)(3.0, 1.5, 1.0)\n"
			       "(4.0, 7.0, 10.0, 13.0)(-2.0, -3.0, -4.0, -5.0)(3.0, 10.0, 21.0, 36.0)(0.33333334, 0.4, 0.42857143, 0.44444445)(2.0, 4.0, 6.0, 8.0)(0.5, 1.0, 1.5, 2.0)(0.0, -1.0, -2.0, -3.0)(1.1, 2.1, 3.1, 4.1)(3.0, 1.5, 1.0, 0.75)\n"
			       "(4.0, 7.0, 10.0, 13.0)(-2.0, -3.0, -4.0, -5.0)(3.0, 10.0, 21.0, 36.0)(0.33333334, 0.4, 0.42857143, 0.44444445)(2.0, 4.0, 6.0, 8.0)(0.5, 1.0, 1.5, 2.0)(0.0, -1.0, -2.0, -3.0)(1.1, 2.1, 3.1, 4.1)(3.0, 1.5, 1.0, 0.75)\n"
			       "(4, 7)(-2, -3)(3, 10)(3, 2)(2, 4)(5, 10)(0, -1)(1, 0)(7, 3)(1, 2)\n"
			       "(4, 7, 10)(-2, -3, -4)(3, 10, 21)(3, 2, 2)(2, 4, 6)(5, 10, 15)(0, -1, -2)(1, 0, 1)(7, 3, 2)(1, 2, 0)", "every kind, + - * / and %");
			agrees({ code + "again(captured);" }, "(1.0, 2.0, 3.0)(2.0, 4.0, 6.0)(10.0, 2.0, 3.0)(20.0, 4.0, 6.0)(20.0, 4.0, 6.0)(10.0, 2.0, 3.0)(20.0, 4.0, 6.0)(20.0, 4.0, 6.0)(40.0, 8.0, 12.0)(40.0, 8.0, 12.0)(20.0, 4.0, 6.0)(40.0, 8.0, 12.0)(40.0, 8.0, 12.0)(80.0, 16.0, 24.0)(80.0, 16.0, 24.0)(40.0, 8.0, 12.0)(1.0, 2.0, 3.0)(2.0, 4.0, 6.0)(2.0, 3.0, 4.0)(4.0, 6.0, 8.0)(4.0, 6.0, 8.0)(2.0, 3.0, 4.0)(4.0, 6.0, 8.0)(2.0, 0.0, 4.0)(4.0, 0.0, 8.0)(4.0, 0.0, 8.0)(160.0, 32.0, 48.0)(80.0, 16.0, 24.0)(81.0, 17.0, 25.0)(82.0, 18.0, 26.0)(80.0, 16.0, 24.0)",
			       "a const T& whose variable the callee changes through a captured name");
			const std::string rest = run({ code + "again(rest);" }, false, true, true);
			check_true(rest.size() > 1500 && rest.find("differs") == std::string::npos && rest.find("throw:") == std::string::npos, rest);
			agrees({ code + "again(rest);" }, rest, "locals, fields, elements, references, vars and a class's own operators");
		});

		test("an_operand_of_another_kind_leaves_with_the_sites_text", [this]() {
			const std::string code = R"JAI(
			class Mine { float w = 2.0; }
			class Times { math::vec3 operator*(math::vec3 v) { return v * 10.0; } math::vec3 operator+=(math::vec3 v) { return v * 7.0; } }
			class Q { math::vec3 p = math::vec3(1, 2, 3); }
			string raised(function<string()> f) { string r = ""; for (int i = 0; i < 4; ++i) { try { r = f(); } catch (e) { r = to_string(e); } } return r + "\n"; }
			string t(var v) { return to_string(v); }
			string mul(var a, var b) { return t(a * b); }
			string addto(var a, var b) { a += b; return t(a); }
			string run() {
				string r = ""; math::vec3 v(1, 2, 3); math::ivec2 c(3, 4); array<var> given = [math::vec2(1, 2), math::ivec3(1, 2, 3), "text", Mine(), 2, 2.5, true, 'c', null, [1, 2], math::vec3(1, 1, 1), Times()];
				for (int i = 0; i < given.size(); ++i) {
					var g = given[i];
					r += raised([&]() { return t(v * g); }) + raised([&]() { return t(g * v); }) + raised([&]() { return t(v + g); }) + raised([&]() { return t(c / g); }) + raised([&]() { math::vec3 w = v; w += g; return t(w); });
					r += raised([&]() { Q q; q.p += g; return t(q.p); }) + raised([&]() { array<math::vec3> a = [v]; a[0] *= g; return t(a); }) + raised([&]() { array<var> a = [v]; a[0] -= g; return t(a); }) + raised([&]() { return mul(v, g) + mul(g, v) + addto(v, g); });
				}
				r += raised([&]() { return t(c / 0); }) + raised([&]() { math::ivec2 d = c; d /= 0; return t(d); }) + raised([&]() { return t(c % 0); }) + raised([&]() { return t(math::ivec2(2147483647, 0) + math::ivec2(1, 0)); });
				r += raised([&]() { math::ivec2 d(2147483647, 0); d += 1; return t(d); }) + raised([&]() { math::ivec2 d(2147483647, 0); d *= 2; return t(d); }) + raised([&]() { return t(c * 4294967296); }) + raised([&]() { return t(c / math::ivec2(1, 0)); });
				return r;
			}
			run();
			)JAI";
			const std::string oracle = run({ code }, false, true, true);
			for (const char* text : {"Invalid operands for * operator", "Cannot apply '*=' to math::vec3 and Mine", "Division by zero", "Modulo by zero", "Integer overflow in '+'", "(10.0, 20.0, 30.0)"}) {
				check_true(oracle.find(text) != std::string::npos, text);
			}
			agrees({ code }, oracle, "every kind of right side, and an ivec's faults");
			const std::string rows = "class Mine { string operator*(float v) { return \"mine*\" + to_string(v); } string operator+(math::vec3 v) { return \"mine+\" + to_string(v); } } string t(var v) { return to_string(v); }";
			agrees({ rows + "class Q { math::vec3 p = math::vec3(1, 2, 3); }"
			         "string use() { string r = \"\"; for (int i = 0; i < 3; ++i) { Q q; try { r = t(q.p * 2.0) + t(q.p + math::vec3(1, 1, 1)); } catch (e) { r = to_string(e); } } return r; }"
			         "string adds() { string r = \"\"; for (int i = 0; i < 3; ++i) { Q q; try { q.p *= 2.0; r = t(q.p); } catch (e) { r = to_string(e); } } return r; } use() + adds();",
			         "class Q { math::ivec3 p = math::ivec3(4, 5, 6); } use() + adds();", "class Q { float p = 1.5; } use() + adds();", "class Q { Mine p; } use() + adds();",
			         "class Q { string p = \"text\"; } use() + adds();", "class Q { math::vec3 p = math::vec3(1, 2, 3); } use() + adds();" },
			       "(2.0, 4.0, 6.0)(2.0, 3.0, 4.0)(2.0, 4.0, 6.0)#Invalid operands for * operatorInvalid operands for * operator#3.0(2.5, 2.5, 2.5)3.0#"
			       "mine*2.0mine+(1.0, 1.0, 1.0)Cannot assign string to field 'p' of Q (declared Mine)#Invalid operands for * operatorCannot apply '*=' to string and float#"
			       "(2.0, 4.0, 6.0)(2.0, 3.0, 4.0)(2.0, 4.0, 6.0)", "a reload gives the field another kind");
		});

		test("of_two_opposite_zeros_min_and_max_keep_the_first", [this]() {   // on every compiler, for a vector as for a number, both ways round; of a NaN and a number the second
			agrees({ R"JAI(
			using math::vec2; using math::vec3; using math::vec4; using math::color;
			class H { vec2 a = vec2(0.0, -0.0); vec2 b = vec2(-0.0, 0.0); vec3 c = vec3(0.0, -0.0, 1); vec3 d = vec3(-0.0, 0.0, 1); vec4 e = vec4(0.0, -0.0, 1, 2); vec4 f = vec4(-0.0, 0.0, 1, 2); color g = color(0.0, -0.0, 1, 1); color h = color(-0.0, 0.0, 1, 1); }
			string two(float x, float y) { return `${x},${y} `; }
			string numbers(float a, float b) { return two(math::min(a, b), math::min(b, a)) + two(math::max(a, b), math::max(b, a)); }
			string locals(float a, float b) {
				vec2 v = vec2(a, b); vec2 w = vec2(b, a); vec2 r = math::min(v, w); string t = two(r.x, r.y); r = math::max(v, w); t += two(r.x, r.y);
				vec3 v3 = vec3(a, b, 1); vec3 w3 = vec3(b, a, 1); vec3 r3 = math::min(v3, w3); t += two(r3.x, r3.y); r3 = math::max(v3, w3); t += two(r3.x, r3.y); r3 = math::min(v3, b); t += two(r3.x, r3.y);
				vec4 v4 = vec4(a, b, 1, 2); vec4 w4 = vec4(b, a, 1, 2); vec4 r4 = math::min(v4, w4); t += two(r4.x, r4.y); r4 = math::max(v4, w4); t += two(r4.x, r4.y);
				color vc = color(a, b, 1, 1); color wc = color(b, a, 1, 1); color rc = math::min(vc, wc); t += two(rc.r, rc.g); rc = math::max(vc, wc); return t + two(rc.r, rc.g); }
			string fields() { H h; vec2 r = math::min(h.a, h.b); string t = two(r.x, r.y); r = math::max(h.a, h.b); t += two(r.x, r.y); vec3 s = math::min(h.c, h.d); t += two(s.x, s.y); s = math::max(h.c, h.d); t += two(s.x, s.y);
				vec4 q = math::min(h.e, h.f); t += two(q.x, q.y); q = math::max(h.e, h.f); t += two(q.x, q.y); color c = math::min(h.g, h.h); t += two(c.r, c.g); c = math::max(h.g, h.h); return t + two(c.r, c.g); }
			string shares(float x) { return `${math::saturate(x)},${math::clamp(x, 0.0, 1.0)}`; }
			numbers(0.0, -0.0) + "|" + locals(0.0, -0.0) + "|" + fields() + "|" + numbers(0.0 / 0.0, 1.0) + locals(0.0 / 0.0, 1.0) + "|" + shares(-0.0) + " " + shares(0.0) + " " + shares(-2.0) + " " + shares(3.0)
			)JAI" }, "0.0,-0.0 0.0,-0.0 |0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 |0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 0.0,-0.0 |"
			         "1.0,nan 1.0,nan 1.0,nan 1.0,nan 1.0,nan 1.0,nan 1.0,1.0 1.0,nan 1.0,nan 1.0,nan 1.0,nan |-0.0,-0.0 0.0,0.0 0.0,0.0 1.0,1.0", "the sign of a zero, and a NaN");
		});
		test("an_int32_component_at_its_ends", [this]() {   // the range from ints and from floats, each operator's own text, a compound that raises midway, an int to binary32 in one rounding
			agrees({ R"JAI(
			using math::ivec2; using math::ivec3; using math::vec2; using math::vec3; using math::color;
			string adds(int a, int b) { ivec2 c = ivec2(1, a); ivec2 d = ivec2(5, b); string r = ""; for (int i = 0; i < 2; ++i) { try { c += d; r += to_string(c); } catch (error) { r += `[${error}]${c.x},${c.y}`; } } return r; }
			string subs(int a, int b) { ivec3 c = ivec3(1, a, 2); ivec3 d = ivec3(5, b, 6); string r = ""; for (int i = 0; i < 2; ++i) { try { c -= d; r += to_string(c); } catch (error) { r += `[${error}]${c.x},${c.y},${c.z}`; } } return r; }
			string muls(int a, int k) { ivec2 c = ivec2(1, a); string r = ""; for (int i = 0; i < 2; ++i) { try { c *= k; r += to_string(c); } catch (error) { r += `[${error}]${c.x},${c.y}`; } } return r; }
			string divs(int a, int b) { ivec2 c = ivec2(8, a); ivec2 d = ivec2(2, b); string r = ""; for (int i = 0; i < 2; ++i) { try { ivec2 q = c / d; r += to_string(q); q = c % d; r += to_string(q); } catch (error) { r += `[${error}]`; } } return r; }
			string negs(int a) { ivec2 c = ivec2(3, a); string r = ""; for (int i = 0; i < 2; ++i) { try { c = -c; r += to_string(c); } catch (error) { r += `[${error}]${c.x},${c.y}`; } } return r; }
			string ints(int a, int b) { string r = ""; for (int i = 0; i < 2; ++i) { try { ivec2 c = ivec2(a, b); r += `${c.x},${c.y};`; } catch (error) { r += `[${error}]`; } } return r; }
			string mixed(float a, int b) { string r = ""; for (int i = 0; i < 2; ++i) { try { ivec2 c = ivec2(a, b); r += `${c.x},${c.y};`; } catch (error) { r += `[${error}]`; } } return r; }
			string floats(int a, float b) { string r = ""; for (int i = 0; i < 2; ++i) { vec3 c = vec3(a, b, a); r += `${c.x:.1f},${c.y:.1f},${c.z:.1f};`; } return r; }
			string colors(int a) { string r = ""; for (int i = 0; i < 2; ++i) { color c = color(a, 0.5, a); r += `${c.r:.1f},${c.g},${c.b:.1f},${c.a};`; } return r; }
			int cell(int x, int y) { ivec2 c = ivec2(x, y); c += ivec2(1, 2); return c.x * 8 + c.y; }
			string cells(int from) { string r = ""; int sum = 0; for (int i = from; i < from + 3; ++i) { try { sum += cell(i, 3); } catch (error) { r += `[${error}]${sum}`; } } return r + `=${sum}`; }
			int told = 0; int tell(int v) { told = told * 10 + v; return v; }
			string order() { told = 0; ivec3 c = ivec3(tell(1), tell(2), tell(3)); c += ivec3(tell(4), tell(5), tell(6)); return `${told} ${c.x},${c.y},${c.z}`; }
			adds(2147483641, 6) + adds(2147483642, 6) + "|" + subs(-2147483642, 6) + subs(-2147483643, 6) + "|" + muls(1073741824, 2) + muls(-1073741824, 2) + "|" + divs(-2147483648, -1) + divs(7, 0) + divs(7, -2) + "|" + negs(-2147483648) + negs(2147483647) + "|" +
				ints(2147483647, -2147483648) + ints(2147483648, 1) + ints(1, -2147483649) + "|" + mixed(2147483647.9, 1) + mixed(-2147483648.9, 1) + mixed(2147483648.0, 1) + mixed(-2147483649.0, 1) + mixed(0.0 / 0.0, 1) + mixed(1.0e30, 1) + mixed(1.5, 4294967296) + "|" +
				floats(1152921573326323713, 0.1) + floats(-16777217, 1.0e300) + "|" + colors(1152921573326323713) + colors(-3) + "|" + cells(5) + cells(2147483645) + "|" + order()
			)JAI" },
			"(6, 2147483647)[Integer overflow in '+']6,2147483647[Integer overflow in '+']1,2147483642[Integer overflow in '+']1,2147483642|"
			"(-4, -2147483648, -4)[Integer overflow in '-']-4,-2147483648,-4[Integer overflow in '-']1,-2147483643,2[Integer overflow in '-']1,-2147483643,2|"
			"[Integer overflow in '*']1,1073741824[Integer overflow in '*']1,1073741824(2, -2147483648)[Integer overflow in '*']2,-2147483648|"
			"[Integer overflow in '/'][Integer overflow in '/'][Division by zero][Division by zero](4, -3)(0, 1)(4, -3)(0, 1)|"
			"[Integer overflow in unary '-']3,-2147483648[Integer overflow in unary '-']3,-2147483648(-3, -2147483647)(3, 2147483647)|"
			"2147483647,-2147483648;2147483647,-2147483648;[Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component]|"
			"2147483647,1;2147483647,1;-2147483648,1;-2147483648,1;[Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component][Cannot convert float to integer: non-finite or out of range][Cannot convert float to integer: non-finite or out of range][Cannot convert float to integer: non-finite or out of range][Cannot convert float to integer: non-finite or out of range][Integer overflow: the value does not fit an int32 component][Integer overflow: the value does not fit an int32 component]|"
			"1152921642045800448.0,0.1,1152921642045800448.0;1152921642045800448.0,0.1,1152921642045800448.0;-16777216.0,inf,-16777216.0;-16777216.0,inf,-16777216.0;|"
			"1152921642045800448.0,0.5,1152921642045800448.0,1.0;1152921642045800448.0,0.5,1152921642045800448.0,1.0;-3.0,0.5,-3.0,1.0;-3.0,0.5,-3.0,1.0;|"
			"=183[Integer overflow in '+']34359738354=34359738354|"
			"123456 5,7,9", "an int32 component at its ends");
		});
		test("a_host_operator_and_a_class_operator_keep_their_road", [this]() {
			struct thing { script_int n = 0; };
			std::string first;
			for (const bool use_vm : {false, true}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				dynamic_binder<thing>(*e, "Thing").constructor<>().property("n", &thing::n).build();
				const std::string before = e->execute(R"JAI(
				string row(math::vec3 v, math::vec3 w, var g) { string r = "";
					for (int i = 0; i < 3; ++i) { r = to_string(v * w) + to_string(v * 2); try { r += to_string(v * g); } catch (e) { r += to_string(e); } try { r += to_string(g * v); } catch (e) { r += to_string(e); }
						math::vec3 u = v; u *= w; r += to_string(u); }
					return r; }
				string rows() { Thing t; t.n = 3; return row(math::vec3(1, 2, 3), math::vec3(2, 2, 2), t); }
				rows();
				)JAI").as_string();
				if (use_vm) { check_eq(first, before, "before the host's operators"); } else { first = before; }
				e->add_function("*", [](jai::vec3 a, const thing& b) { return static_cast<script_float>(a.x) * static_cast<script_float>(b.n); });
				e->add_function("*", [](const thing& a, jai::vec3 b) { return static_cast<script_float>(b.y) * static_cast<script_float>(a.n) * 10.0; });
				check_eq(std::string("(2.0, 4.0, 6.0)(2.0, 4.0, 6.0)3.060.0(2.0, 4.0, 6.0)"), e->execute("rows();").as_string(), use_vm ? "vm" : "interpreter");
			}
			auto e = jai::foundry::make_default_engine();
			e->set_backend(backend_type::vm);
			stdlib::register_all(*e);
			(void)e->execute("class Mine { math::vec3 operator*(math::vec3 v) { return v; } } math::vec3 sums(math::vec3 a, math::vec3 b, float k) { return b * k; } math::vec3 own(Mine& m, math::vec3 v) { return m * v; }"
			                 "Mine m; for (int i = 0; i < 4; ++i) { sums(own(m, math::vec3(1, 2, 3)), math::vec3(1, 1, 1), 0.5); }");
			check_true(listing(*e, "sums").find("VEC_VV") != std::string::npos, listing(*e, "sums"));
			check_true(!listing(*e, "own").empty() && listing(*e, "own").find("VEC_VV") == std::string::npos, listing(*e, "own"));
		});

		test("a_worker_computes_in_place_in_what_is_its_own", [this]() {
			const std::string once = "(1.0, 2.0, 4.0)(3.0, 3.0, 3.0)(7.75, 8.0, 8.5)(7.75, 8.0, 8.5)(3.5, 4.0, 5.0)(1.0, 1.0, 1.0, 1.0)(18.0, 26.0, 48.0)(18.0, 26.0, 48.0)(10.0, 13.0, 22.0)(134.0, 137.0, 146.0)";
			agrees({ R"JAI(
			class Body { math::vec3 at = math::vec3(0, 0, 0); math::vec3 by = math::vec3(1, 1, 1); math::color c = math::color(1, 1, 1, 1);
				void step(const math::vec3& wind, float dt) { by += wind * dt; at += by * dt; at *= 1.0; c *= 0.5; } }
			string t(var v) { return to_string(v); }
			string run() {
				math::vec3 wind(1, 2, 4); math::vec3 same(3, 3, 3); array<Body> bs; array<math::vec3> ps; array<math::vec3> out;
				for (int i = 0; i < 64; ++i) { Body b; b.at = same; b.by = same; bs.push(b); ps.push(same); out.push(math::vec3(i, i, i)); }
				parallel_for (auto& b, auto& p, auto& o : bs, ps, out) {
					b.step(wind, 0.5); b.at += p; math::vec3 mine = same; mine += wind; mine *= mine; p += mine; p -= wind; o *= 2.0; o = o + p * 0.5 - wind; b.c += b.c;
				}
				return t(wind) + t(same) + t(bs[0].at) + t(bs[63].at) + t(bs[5].by) + t(bs[5].c) + t(ps[0]) + t(ps[63]) + t(out[1]) + t(out[63]);
			}
			run() + run();
			)JAI" }, once + once, "fields, elements and locals of a parallel_for body");
		});

		// A body reads a vector out of an array its region shares where it stands, as the plain loop does, and never writes one there
		test("a_worker_reads_a_shared_arrays_vectors_in_place", [this]() {
			const std::string code = R"JAI(
			array<math::vec2> V2 = []; array<math::ivec2> I2 = []; array<math::vec3> V3 = []; array<math::ivec3> I3 = []; array<math::vec4> V4 = []; array<math::color> C = [];
			void fill(int n, int from) {
				V2 = []; I2 = []; V3 = []; I3 = []; V4 = []; C = [];
				for (int i = from; i < from + n; ++i) { V2.push(math::vec2(i, 0.5)); I2.push(math::ivec2(i, -i)); V3.push(math::vec3(i, 1, 2)); I3.push(math::ivec3(i, 2, 3)); V4.push(math::vec4(i, 1, 2, 3)); C.push(math::color(0.5, 0.25, i, 1)); }
			}
			class Field { array<math::vec4> rows = []; math::vec4 at(int i) { math::vec4 here = rows[i & 7]; return here * 2.0; } }
			math::vec4 through(const array<math::vec4>& a, int i) { math::vec4 v = a[(i + 1) % 8]; v.w += 1.0; return v; }
			float one(int i, const array<math::vec4>& mine, const Field& f) {
				math::vec2 a = V2[i % 8]; math::ivec2 b = I2[(i + 3) % 8]; math::vec3 c = V3[i & 7]; math::ivec3 d = I3[cast<int>(i * 0.5) & 7]; math::vec4 e = V4[7 - i % 8]; math::color g = C[i % 8];
				a += V2[(i + 1) & 7]; c = c * 0.5 + V3[2]; e += mine[i % 8] + through(mine, i) + f.at(i);
				return a.x + a.y + b.x * 3 + b.y + c.x + c.y + c.z + d.x * d.y + e.x + e.y * e.z + e.w + g.r + g.b;
			}
			string sums(bool workers) {
				array<int> ids = []; array<float> out = []; for (int i = 0; i < 40; ++i) { ids.push(i); out.push(0.0); }
				array<math::vec4> mine = V4; Field f; f.rows = V4;
				if (workers) { parallel_for (int i, float& o : ids, out) { o = one(i, mine, f); } } else { for (int i : ids) { out[i] = one(i, mine, f); } }
				return to_string(out);
			}
			string all = "";
			for (int from : [0, 5, 100]) { fill(8, from); string plain = sums(false); all += sums(true) == plain && plain.size() > 100 ? "same " : plain + sums(true); }
			all
			)JAI";
			agrees({ code, "fill(8, 1); V4[3] = math::vec4(9, 9, 9, 9); sums(true) == sums(false)" }, "same same same #true", "every kind, a member and a parameter");
			agrees({ code, "array<int> ids = [0, 1, 9]; array<float> out = [0.0, 0.0, 0.0]; parallel_for (int i, float& o : ids, out) { math::vec4 v = V4[i]; o = v.x; }" },
			       "same same same #throw:Array index out of bounds reading a captured array in a parallel body", "past the end");
			agrees({ code, "array<int> ids = [0, 1]; parallel_for (int i : ids) { V4[i].x = 5.0; }", "array<int> ids = [0, 1]; parallel_for (int i : ids) { V4[i] = math::vec4(1, 1, 1, 1); }", "to_string(V4[0])" }, run({ code,
			         "array<int> ids = [0, 1]; parallel_for (int i : ids) { V4[i].x = 5.0; }", "array<int> ids = [0, 1]; parallel_for (int i : ids) { V4[i] = math::vec4(1, 1, 1, 1); }", "to_string(V4[0])" }, false, true, true), "a store there");
			check_true(run({ code, "array<int> ids = [0, 1]; parallel_for (int i : ids) { V4[i].x = 5.0; }" }, true, true, true).find("throw:") != std::string::npos, "a store there is refused");
		});

		// cast<int>, cast<float> and cast<bool> of a number run nobody's code: the container is read in place. A class's conversion may do anything
		test("a_cast_in_an_index_leaves_the_container_where_it_stands", [this]() {
			agrees({ R"JAI(
			array<math::vec4> M = []; array<float> F = []; for (int i = 0; i < 8; ++i) { M.push(math::vec4(i, i + 0.5, 2, 3)); F.push(i * 0.5); }
			class Odd { int n = 0; Odd(int a) : n(a) {} operator int() { M = [math::vec4(70, 71, 72, 73), math::vec4(80, 81, 82, 83)]; F = [7.0, 8.0]; return n; } }
			string go(int n) {
				string r = ""; float q = 0.25;
				for (int i = 0; i < n; ++i) { q += 0.8; math::vec4 v = M[cast<int>(q + 0.5) & 7]; float x = M[cast<int>(q) % 8].y + F[cast<int>(q > 2.0)] + F[cast<int>(cast<float>(i)) & 7] * v.x; r += `${x} `; }
				return r;
			}
			string odd() { Odd o(1); math::vec4 v = M[cast<int>(o)]; float x = F[cast<int>(o)]; float y = M[0].x + M[cast<int>(o)].z; return `${v} ${x} ${y}`; }
			string bad(float q) { try { math::vec4 v = M[cast<int>(q)]; return `${v}`; } catch (error) { return error; } }
			go(3) + odd() + bad(1.5)
			)JAI", "go(4) + bad(9.0) + bad(-1.0)" }, run({ R"JAI(
			array<math::vec4> M = []; array<float> F = []; for (int i = 0; i < 8; ++i) { M.push(math::vec4(i, i + 0.5, 2, 3)); F.push(i * 0.5); }
			class Odd { int n = 0; Odd(int a) : n(a) {} operator int() { M = [math::vec4(70, 71, 72, 73), math::vec4(80, 81, 82, 83)]; F = [7.0, 8.0]; return n; } }
			string go(int n) {
				string r = ""; float q = 0.25;
				for (int i = 0; i < n; ++i) { q += 0.8; math::vec4 v = M[cast<int>(q + 0.5) & 7]; float x = M[cast<int>(q) % 8].y + F[cast<int>(q > 2.0)] + F[cast<int>(cast<float>(i)) & 7] * v.x; r += `${x} `; }
				return r;
			}
			string odd() { Odd o(1); math::vec4 v = M[cast<int>(o)]; float x = F[cast<int>(o)]; float y = M[0].x + M[cast<int>(o)].z; return `${v} ${x} ${y}`; }
			string bad(float q) { try { math::vec4 v = M[cast<int>(q)]; return `${v}`; } catch (error) { return error; } }
			go(3) + odd() + bad(1.5)
			)JAI", "go(4) + bad(9.0) + bad(-1.0)" }, false, false, false), "an index that casts");
		});

		// An argument of a math:: function is an operand: its value is taken as it is evaluated, ahead of what a later argument does, whatever it is read from
		test("an_argument_is_read_as_an_operand_is", [this]() {
			const std::vector<std::pair<std::string, std::string>> roots = {   // what is written, twice: the second another place of the kind
				{"xs[i % 3]", "xs[(i + 1) % 3]"}, {"G[i % 3]", "G[(i + 1) % 3]"}, {"same[i % 3]", "same[(i + 1) % 3]"}, {"any[i % 3]", "any[(i + 1) % 3]"}, {"b.f", "b.g"}, {"os[i % 2].f", "os[(i + 1) % 2].g"},
				{"m[\"k\"]", "m[\"l\"]"}, {"ms[\"k\"].f", "ms[\"k\"].g"}, {"b.got", "b.f"}, {"given(i)", "given(i + 1)"}, {"v.x", "v.y"}, {"vs[i % 2].x", "vs[i % 2].z"}, {"b.p.y", "b.p.x"}, {"h->f", "h->g"},
				{"(i > 3 ? xs[0] : G[1])", "(i > 2 ? b.f : v.x)"}, {"math::abs(xs[i % 3])", "-xs[i % 3]"}, {"ns::list[i % 3]", "ns::list[0]"}, {"b.list[i % 3]", "b.list[1]"}, {"named", "xs[named_index]"},
			};
			const std::string program = R"JAI(
				class B { float f = -0.75; float g = 2.5; math::vec3 p = math::vec3(0.5, -1.25, 3); array<float> list = [0.25, -4.0, 1.5]; float _get_got() { return f * 2.0; } void _set_got(float x) { f = x; } }
				namespace ns { array<float> list = [3.5, -0.5, 0.125]; }
				array<float> G = [0.25, -1.5, 4.0]; string log = "";
				float given(int i) { log += `${i},`; return i * 0.5 - 1.0; }
				float say(int i, float x) { log += `${i};`; return x; }
				string of(array<float>& xs, int i) {
					var& same = xs; array<var> any = [0.5, -2.25, 1.75]; B b; array<B> os = [B(), B()]; os[1].f = 9.0; map<string, float> m = {"k": 0.375, "l": -7.0}; map<string, B> ms = {"k": B()};
					math::vec3 v = math::vec3(1.5, -2.5, 0); array<math::vec3> vs = [math::vec3(1, 2, 3), math::vec3(-4, 5, 0.5)]; auto h = make_shared<B>(); float named = -0.625; int named_index = 2;
					// nothing of what is read outlasts its argument: each write comes after
					auto change = [&](float to) { for (int k = 0; k < 3; ++k) { xs[k] = to; any[k] = to; b.list[k] = to; ns::list[k] = to; if (k < 2) { os[k].f = to; vs[k].x = to; } } m["k"] = to; ms["k"].f = to; b.f = to; b.p.y = to; v.x = to; h->f = to; named = to; return to; };
					float a = @1@; float z = @2@; log = "";
					string r = `${math::max(@1@, 0.5) == math::max(a, 0.5)} ${math::min(0.5, @1@) == math::min(0.5, a)} ${math::clamp(@1@, @2@, 0.5) == math::clamp(a, z, 0.5)} ${math::lerp(@1@, @2@, 0.25) == math::lerp(a, z, 0.25)}`;
					r += ` ${math::abs(@1@) == math::abs(a)} ${math::remap(@1@, -10.0, 10.0, @2@, 1.0) == math::remap(a, -10.0, 10.0, z, 1.0)} ${math::hypot(@1@, @2@) == math::hypot(a, z)} ${log}`;
					log = ""; r += ` ${math::clamp(say(1, @1@), say(2, @2@), say(3, 9.0)) == math::clamp(a, z, 9.0)} ${log} `;
					r += `${math::max(@1@, change(-50.0)) == math::max(a, -50.0)} ${math::max(change(-60.0), @1@)} ${math::clamp(change(1.0), @1@, change(3.0))}`;
					return r;
				}
				array<string> first = []; string all = "";
				for (int i = 0; i < 40; ++i) {
					G = [0.25, -1.5, 4.0]; ns::list = [3.5, -0.5, 0.125]; array<float> xs = [0.5, -3.0, 2.25]; string now = of(xs, i % 6);
					if (i < 6) { first.push(now); all += now + "\n"; } else if (now != first[i % 6]) { all += `false at ${i}: ${now}`; }
				}
				all
			)JAI";
			for (const auto& [one, other] : roots) {
				std::string text = program;
				for (size_t at; (at = text.find("@1@")) != std::string::npos;) { text.replace(at, 3, one); }
				for (size_t at; (at = text.find("@2@")) != std::string::npos;) { text.replace(at, 3, other); }
				const std::string expected = run({text}, false, true, true);
				check_true(expected.find("throw:") == std::string::npos && expected.find("false") == std::string::npos, one + ": " + expected);
				agrees({text}, expected, one);
			}
		});

		// The words that read E and F for math::max(E, F) are those that read them for E * F, whatever E and F are
		test("an_argument_costs_what_an_operand_costs", [this]() {
			std::string wrong;
			for (const auto& [one, other] : std::vector<std::pair<std::string, std::string>>{ {"xs[i]", "xs[i + 1]"}, {"G[i]", "G[i + 1]"}, {"same[i]", "same[i + 1]"}, {"ns::list[i]", "ns::list[1]"}, {"b.f", "b.g"},
			         {"os[i].f", "os[i + 1].g"}, {"ms[\"k\"].f", "ms[\"k\"].g"}, {"b.list[i]", "b.list[0]"}, {"vs[i].x", "vs[i + 1].y"}, {"b.p.x", "b.p.y"}, {"h->f", "h->g"},
			         {"given(i)", "given(i + 1)"}, {"b.got", "b.f"}, {"b.scaled(2.0)", "xs[i]"} }) {
				std::string by_hand = words_of(one + " * " + other), called = words_of("math::max(" + one + ", " + other + ")");
				for (size_t at; (at = called.find("MATH_MANY")) != std::string::npos;) { called.replace(at, 9, "MUL_FF"); }
				if (by_hand != called || by_hand.find("MUL_FF") == std::string::npos) { wrong += one + " as an operand:\n" + by_hand + "as an argument:\n" + called; }
			}
			check_eq(std::string(), wrong);
		});

		// min, max and clamp hand back the operand they pick, an int constant too: what reads it sees the int, however the pick is computed where a float takes it
		test("an_int_bound_beside_a_float_keeps_its_kind", [this]() {
			const std::vector<std::string> picks = { "math::max(x, 0)", "math::max(0, x)", "math::min(x, 1)", "math::min(1, x)", "math::clamp(x, 0, 1)", "math::clamp(x, 0, 1.0)", "math::clamp(x, 0.0, 1)", "math::clamp(x, n, 1)", "math::clamp(1, x, 2)",
			                                         "math::max(math::min(x, 1), 0)", "math::min(math::max(x, 0), n)", "math::max(x, 100000)", "math::min(x, -0.0)", "math::saturate(x)", "math::sign(x)", "math::lerp(0, 1, x)", "math::max(n, 0)",
			                                         "math::clamp(math::max(x, 0), math::min(y, 1), 2)" };
			const std::vector<std::string> uses = { "float r = @; return s(r);", "float r = 0; r = @; return s(r);", "float r = 1.5; r += @; return s(r);", "float r = 1.5; r -= @; return s(r);", "float r = -1.5; r *= @; return s(r);", "float r = 1.5; r /= @; return s(r);",
			                                        "var r = 1.5; r += @; return s(r);", "var r = 1.5; r = @; return s(r);", "auto r = @; return s(r);", "var r = @; return s(r);", "return s(y * @);", "return s(@ * y);", "return s(y + @);", "return s(@ - y);", "return s(@ / y);",
			                                        "return s(y / @);", "return s(@ < y) + s(@ == y) + s(y >= @) + s(@ != y);", "return s(@ == 0) + s(@ < n);", "return s(math::sqrt(@));", "return s(math::lerp(@, y, 0.5));", "return s(math::floor(@));", "return s(math::abs(@));",
			                                        "return s(math::itrunc(@));", "return s(given(x, y, n));", "return s(take(@));", "return s(take_var(@));", "b.f = @; return s(b.f);", "b.v = @; return s(b.v);", "b.set(x, y, n); return s(b.f) + s(b.v);", "xs[1] = @; return s(xs[1]);",
			                                        "any[1] = @; return s(any[1]);", "F = @; return s(F);", "V = @; return s(V);", "m[\"k\"] = @; return s(m[\"k\"]);", "return s(@);", "return `${@} `;", "return s(@ * 2);", "return s(-2 * @);", "return s(-@);", "return s(@ + n);", "return s(@ / 2);",
			                                        "return s(1 / (@ + 0.0));", "return s(n > 1 ? @ : y);", "return s(n > 1 ? y : @);", "return s(y * (n > 1 ? @ : y));", "return s(math::max(@, 1));", "return s(y + math::max(@, 1));", "b.v = 3; return s(@ * b.v);", "b.v = 3; return s(b.v * @);",
			                                        "b.f = 0.5; return s(@ * b.f);", "return s(@ * @);", "return s(cast<int>(@)) + s(cast<bool>(@));", "return s([@, 0.5]);", "float r = y; r = r * @ + @; return s(r);", "math::vec2 q(@, y); return s(q);", "p.x = @; return s(p);",
			                                        "V = 2; return s(@ == V) + s(V * @);" };
			std::vector<std::string> steps{ R"JAI(
				float F = 0.0; var V = 2; string s(var v) { return `${v}:${reflect::type_of(v)} `; } float take(float v) { return v; } var take_var(var v) { return v; }
				string row(function use) {
					string first = "";
					for (int k = 0; k < 12; ++k) {
						string line = "";
						for (float x : [-1.5, -0.0, 0.0, 0.25, 1.0, 1.5, 3.0, math::nan]) { try { line += use(x); } catch (e) { line += to_string(e) + " "; } }
						if (k == 0) { first = line; } else if (line != first) { return first + "| " + line; }
					}
					return first;
				}
			)JAI" };
			for (size_t p = 0; p < picks.size(); ++p) {
				const std::string space = "p" + std::to_string(p);
				std::string text = "namespace " + space + " {\nclass B { float f = 0.5; var v = 3; void set(float x, float y, int n) { f = @; v = @; } }\nfloat given(float x, float y, int n) { return @; }\n", rows;
				for (size_t u = 0; u < uses.size(); ++u) {
					const std::string name = "u" + std::to_string(u);
					text += "string " + name + "(float x, float y, int n, B& b, array<float>& xs, array<var>& any, map<string, float>& m, math::vec2 p) { for (int once = 0; once < 1; ++once) { " + uses[u] + " } return \"\"; }\n";
					rows += "\tr += row([&](float x) { return " + name + "(x, 0.75, 2, b, xs, any, m, math::vec2(1, 2)); }) + \"\\n\";\n";
				}
				for (size_t at; (at = text.find('@')) != std::string::npos;) { text.replace(at, 1, picks[p]); }
				steps.push_back(text + "string all() {\n\tstring r = \"\"; B b; array<float> xs = [0.5, 0.5]; array<var> any = [1, 2]; map<string, float> m = {\"k\": 0.5};\n" + rows + "\treturn r;\n} }\n" + space + "::all();");
			}
			const auto lines = [](const std::string& text) {
				std::vector<std::string> result{""};
				for (const char c : text) { if (c == '\n') { result.emplace_back(); } else { result.back() += c; } }
				return result;
			};
			const std::vector<std::string> wanted = lines(run(steps, false, true, true));
			check_eq(picks.size() * uses.size() + 1, wanted.size(), wanted.back());
			check_eq(std::string("0:int -0.0:float 0.0:float 0.25:float 1.0:float 1.5:float 3.0:float 0:int "), wanted[9]);   // var r = math::max(x, 0)
			struct setting { bool proofs, lowering; uint32_t miss_every; };
			for (const setting& on : {setting{true, true, 0}, setting{true, false, 0}, setting{false, true, 0}, setting{false, false, 0}, setting{true, true, 2}, setting{true, true, 3}, setting{true, true, 5}}) {
				if (on.miss_every && !engine::miss_injection_available()) { continue; }
				const std::vector<std::string> got = lines(run(steps, true, on.proofs, on.lowering, on.miss_every));
				std::string wrong;
				for (size_t i = 0; i < std::min(wanted.size(), got.size()); ++i) {
					if (wanted[i] != got[i]) { wrong += picks[std::min(i / uses.size(), picks.size() - 1)] + " in " + uses[i % uses.size()] + "\n  " + wanted[i] + "\n  " + got[i] + "\n"; }
				}
				check_eq(std::string(), wrong.substr(0, 6000));
				check_eq(wanted.size(), got.size());
			}
		});

		// The float beside the pick is known by a guard behind it, which the last calls miss: an int beside an int then
		test("a_pick_an_exit_shows_keeps_its_kind", [this]() {
			agrees({ R"JAI(
				class B { var v = 0.5; var w = 0.5; } var G = 0.5; string s(var v) { return `${v}:${reflect::type_of(v)} `; }
				string field(float x, B& b) { return s(math::clamp(x, 0, 3) * b.v); }
				string global(float x) { return s(math::max(x, 7) - G); }
				string element(float x, array<var>& a) { return s(math::min(x, 4) / a[0]); }
				string nested(float x, B& b) { return s(math::max(math::min(x, 4), b.v) * b.w); }
				string summed(float x, B& b) { float r = 0.25; r += math::max(x, 1) * b.v; return s(r); }
				string called(float x, function f) { return s(math::clamp(x, 0, 1) * f()); }
				string all() {
					string r = ""; B b; array<var> a = [0.5]; int calls = 0; function f = [&]() -> var { ++calls; if (calls < 300) { return 0.5; } return 5; };
					for (int k = 0; k < 400; ++k) {
						if (k == 300) { b.v = 2; G = 2; a[0] = 3; } if (k == 350) { b.w = 3; }
						string one = field(9.0, b) + global(0.5) + element(9.5, a) + nested(9.0, b) + summed(0.5, b) + called(4.0, f);
						if (k < 1 || k == 299 || k == 300 || k == 350 || k == 399) { r += one + "\n"; }
					}
					return r;
				}
				all()
			)JAI" }, "1.5:float 6.5:float 8.0:float 2.0:float 0.75:float 0.5:float \n1.5:float 6.5:float 8.0:float 2.0:float 0.75:float 5:int \n6:int 5:int 1:int 2.0:float 2.25:float 5:int \n"
			         "6:int 5:int 1:int 12:int 2.25:float 5:int \n6:int 5:int 1:int 12:int 2.25:float 5:int \n", "a guard behind the pick");
		});

		test("an_argument_that_raises_raises_in_its_turn", [this]() {
			const std::string program = R"JAI(
				class B { float f = 1.5; }
				string log = "";
				float say(int i, float x) { log += `${i};`; return x; }
				string of(array<float>& xs, array<int>& ns, array<var>& any, map<string, float>& m, array<B>& os, int i) {
					string r = ""; log = "";
					try { r += `${math::max(xs[i], say(1, 0.5))} `; } catch (e) { r += `${e} `; }
					try { r += `${math::clamp(say(2, 0.5), xs[i], say(3, 0.5))} `; } catch (e) { r += `${e} `; }
					try { r += `${math::lerp(xs[0], xs[i], xs[i + 5])} `; } catch (e) { r += `${e} `; }
					try { r += `${math::max(ns[i], 1)} ${math::max(1.5, ns[i])} ${math::lerp(ns[0], ns[i], 0.5)} `; } catch (e) { r += `${e} `; }
					try { r += `${math::max(os[i].f, xs[0])} `; } catch (e) { r += `${e} `; }
					try { r += `${math::max(any[i], say(4, 2.0))} `; } catch (e) { r += `${e} `; }
					try { r += `${math::min(say(5, 2.0), any[i])} `; } catch (e) { r += `${e} `; }
					try { r += `${math::lerp(any[i], any[0], 0.5)} `; } catch (e) { r += `${e} `; }
					try { r += `${math::abs(any[i])} `; } catch (e) { r += `${e} `; }
					try { r += `${math::max(m[i == 0 ? "a" : "none"], say(6, 0.0))} ${m.size()} `; } catch (e) { r += `${e} ${m.size()} `; }
					return r + log;
				}
				array<float> xs = [0.25, -1.5]; array<int> ns = [4, -7]; array<var> any = [3, 2.5, "text", null, B(), [1], true, math::vec2(1, 9)]; map<string, float> m = {"a": 0.5}; array<B> os = [B(), B()];
				array<string> first = []; string all = "";
				for (int i = 0; i < 40; ++i) { string now = of(xs, ns, any, m, os, i % 9); if (i < 9) { first.push(now); all += now + "\n"; } else if (now != first[i % 9]) { all += `other at ${i}: ${now}`; } }
				all
			)JAI";
			const std::string expected = run({program}, false, true, true);
			const auto says = [&](const std::string& what) { check_true(expected.find(what) != std::string::npos, what + " in " + expected); };
			says("0.5 0.5 Array index 5 out of bounds for array of size 2 4 4 4.0 1.5 3 2.0 3.0 3 0.5 1 1;2;3;4;5;6;\n");   // an element of a var stays the int it holds
			says("\nArray index 2 out of bounds for array of size 2 Array index 2 out of bounds");
			says("math::max expects numeric arguments math::min expects numeric arguments math::lerp expects numeric arguments math::abs expects a numeric argument Key \"none\" not found in map 1 2;4;5;\n");
			says("Array index 8 out of bounds for array of size 8 Key \"none\" not found in map 1 2;5;");
			check_true(expected.find("other at") == std::string::npos, expected);
			agrees({program}, expected, "raising arguments");
		});

		test("a_typed_call_binds_without_the_general_one", [this]() {
			for (const std::string kind : {"math::vec2", "math::ivec2", "math::vec3", "math::ivec3", "math::vec4", "math::color", "string"}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				e->aggregate_lowering(false);
				stdlib::register_all(*e);
				e->add_function("general_calls", [host = e.get()]() { return static_cast<int64_t>(detail::engine_access::calling_backend(*host)->cells_counters().general_named_calls); });
				const std::string made = kind == "string" ? "\"text\"" : kind + "()";
				(void)e->execute(kind + " id(" + kind + " v, int depth) { if (depth > 0) { return id(v, depth - 1); } return v; }"
				                 "bool run(int n) { " + kind + " v = " + made + "; for (int i = 0; i < n; ++i) { v = id(v, 3); } return v == " + made + "; }"
				                 "int general_ones(int n) { int before = general_calls(); if (!run(n)) { return -1; } return general_calls() - before; } run(8);");
				const int64_t general = e->execute("general_ones(100);").as_int();
				check_true(general >= 0 && general < 10, kind + ": " + std::to_string(general) + " of 400 calls went the general way");
			}
		});
	}
};
}
using math_value_rows_tests = jai::foundry::tests::math_value_rows_tests;
FOUNDRY_REGISTER(math_value_rows_tests)
