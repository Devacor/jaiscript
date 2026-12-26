#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/math/adapter.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace jai;
using namespace jai::foundry;

// A non-const T& host parameter writes the callee's final value back into the script lvalue its argument names
// in every value kind and every lvalue kind, on both backends
namespace writeback_hosts {
    struct flat2 { float x = 0, y = 0; };
    enum class mode : int { off = 0, on = 1, dim = 2 };
    struct gate {
        int64_t count = 0;
        int64_t level_ = 0;
        int64_t level() const { return level_; }
        void set_level(int64_t v) { level_ = v; }
        void add(int64_t& target, int64_t by) { target += by; count += by; }
        void peek(int64_t& target) const { target = count; }
        void drain(gate& other) { count += std::exchange(other.count, 0); }
    };
    struct made {
        int64_t n = 0;
        made() = default;
        explicit made(int64_t& seed) : n(seed) { seed *= 10; }
        made(int64_t& seed, int64_t by) : n(seed + by) {
            if (seed < 0) { throw std::runtime_error("no seed"); }
            seed *= 10;
        }
    };
    // a stateful functor: the direct lane and the ordinary call must reach one object
    struct counter {
        mutable int64_t n = 0;
        int64_t operator()(gate&) const { return ++n; }
    };
    inline int64_t halved(int64_t x) { return x / 2; }
    // a host class with a reference member: C++ cannot point at a reference member, so script reaches it through an accessor
    struct gate_ref {
        gate& g;
        explicit gate_ref(gate& a_gate) : g(a_gate) {}
        gate& target() { return g; }
        void bump() { g.count += 1; }
    };
    inline void touch(int64_t& a) { a += 10; }
    inline void touch(std::string& a) { a += "+"; }
    inline void touch(std::vector<int64_t>& a) { a.push_back(1); }
    inline void touch(flat2& a) { a.x += 10; }
    // operators that write the operand they take by a T&
    struct tally {
        int64_t n = 0;
        template <class A> requires requires(A& a) { touch(a); } tally& operator+=(A& a) { touch(a); ++n; return *this; }
        template <class A> requires requires(A& a) { touch(a); } int64_t operator+(A& a) { touch(a); return ++n; }
    };
}
JAI_BIND_VEC2((writeback_hosts::flat2), x, y)

namespace jai::foundry::tests {

class host_reference_writeback_tests : public suite {
public:
	host_reference_writeback_tests() : suite("Host Reference Writeback") {}

	static std::shared_ptr<engine> host(bool use_vm) {
		using namespace writeback_hosts;
		auto e = jai::foundry::make_default_engine();
		e->set_backend(use_vm ? backend_type::vm : backend_type::interpreter);
		e->execution_budget(0);
		stdlib::register_all(e);
		engine* raw = e.get();
		e->add_function("add_i64", [](int64_t& x, int64_t by) { x += by; });
		e->add_function("triple_int", [](int& x) { x *= 3; });
		e->add_function("halve", [](double& x) { x /= 2; });
		e->add_function("set_f32", [](float& x) { x = 1.25f; });
		e->add_function("flip", [](bool& b) { b = !b; });
		e->add_function("shout", [](std::string& s) { s += "!"; });
		e->add_function("push_size", [](std::vector<int64_t>& v) { v.push_back(static_cast<int64_t>(v.size())); });
		e->add_function("push_any", [raw](std::vector<script_value>& v) { v.push_back(script_value(std::string("tail"), raw)); });
		e->add_function("put_z", [](std::map<std::string, int64_t>& m) { m["z"] = 26; });
		e->add_function("replace", [raw](script_value& v) { v = script_value(std::string("replaced"), raw); });
		e->add_function("tools::replace", [raw](script_value& v) { v = script_value(std::string("replaced"), raw); });
		e->add_function("nudge", [](flat2& p) { p.x += 10; p.y = -1; });
		e->add_function("set_text", [](std::string& s) { s = "text"; });
		e->add_function("peek_i64", [](const int64_t& x) { return x * 2; });
		e->add_function("peek_str", [](const std::string& s) { return static_cast<int64_t>(s.size()); });
		e->add_function("boom", [](int64_t& x) { x = 7; throw std::runtime_error("boom"); });
		e->add_function("mut_less", [](int64_t& a, int64_t& b) { const bool r = a < b; a = -1; b = -1; return r; });
		e->add_function("swap_ab", [](int64_t& a, int64_t& b) { std::swap(a, b); });
		e->add_function("tools::add", [](int64_t& x, int64_t by) { x += by; });
		e->add_function("either", [](int64_t& x) { x += 1; });
		e->add_function("either", [](const std::string&) {});
		e->add_function("lift", [](gate& g) { ++g.count; });
		e->add_function("tools::lift", [](gate& g) { ++g.count; });
		e->add_function("seen", [](const gate& g) { return g.count; });
		e->add_function("fill_view", [](bound_array<int64_t>& xs) { xs[0] = 9; });
		e->add_function("first_of", [](const bound_array<int64_t>& xs) -> int64_t { return xs[0]; });
		e->add_function("around", [raw](int64_t& x, script_value during) {
			x = 5;
			engine::external_call_guard guard(raw);
			(void)during.as_function()(std::vector<script_value>{});
			x += 1;
		});
		dynamic_binder<gate>(*e, "Gate")
			.constructor<>()
			.property("count", &gate::count)
			.property("level", &gate::level, &gate::set_level)
			.method("add", &gate::add)
			.method("drain", &gate::drain)
			.method("peek", &gate::peek)
			.method("reset_into", [](gate& self, int64_t& target) { target = self.count; self.count = 0; })
			.method("tick", counter{})
			.method("cycle", [](gate&, mode& m) { m = m == mode::off ? mode::on : mode::dim; })
			.static_method("twice", [](int64_t& x) { x *= 2; })
			.static_method("halved", &halved)
			.static_method("open", [](gate& g, int64_t by) { g.count += by; })
			.build();
		dynamic_binder<made>(*e, "Made")
			.constructor<int64_t&>()
			.constructor<int64_t&, int64_t>()
			.property("n", &made::n)
			.build();
		dynamic_binder<gate_ref>(*e, "GateRef")
			.constructor<gate&>()
			.method("target", &gate_ref::target)
			.method("bump", &gate_ref::bump)
			.build();
		return e;
	}

	static void bind_tally(engine& e) {
		using namespace writeback_hosts;
		dynamic_binder<tally> t(e, "Tally");
		t.constructor<>().property("n", &tally::n);
		const auto each = [&]<class A>(A*) {
			t.method("+=", &tally::operator+=<A>).method("+", &tally::operator+<A>).method("-", [](tally& self, A& a) { touch(a); return ++self.n; });
			e.add_function("*", [](tally& self, A& a) { touch(a); return ++self.n; });
		};
		each(static_cast<int64_t*>(nullptr));
		each(static_cast<std::string*>(nullptr));
		each(static_cast<std::vector<int64_t>*>(nullptr));
		each(static_cast<flat2*>(nullptr));
		t.method("|", [](tally& self, int64_t& a) { touch(a); return ++self.n; }).method("|", [](tally& self, const std::string&) { return ++self.n; });
		t.method("/", [](const tally& self, int64_t& a) { touch(a); return tally{ self.n + 1 }; });
		t.method("[]", [](tally& self, int64_t& a) { touch(a); return ++self.n; });
		t.build();
	}
	static std::string spelled(std::string text, const std::string& name, const std::string& by) {
		for (size_t at = 0; (at = text.find(name, at)) != std::string::npos; at += by.size()) { text.replace(at, name.size(), by); }
		return text;
	}

	void forge_tests() override {
		auto run = [](const std::string& src, bool use_vm) {
			auto e = host(use_vm);
			if (src.find("Tally") != std::string::npos) { bind_tally(*e); }
			try { return e->execute(src).to_string(); }
			catch (const std::exception& ex) { return std::string("ERROR: ") + ex.what(); }
		};
		auto expect = [this, run](const std::string& src, const std::string& expected, const char* what) {
			for (bool use_vm : {false, true}) {
				check_eq(expected, run(src, use_vm), std::string(what) + (use_vm ? " (vm)" : " (interpreter)"));
			}
		};

		// A bound constructor taking T& binds the script's object, never a copy, and an accessor returning T& for a host reference
		// member reads and writes the object it names
		test("a_host_reference_member_binds_the_script_object", [expect]() {
			expect("var g = Gate(); var h = GateRef(g); h.bump(); h.bump(); to_string(g.count)", "2", "a bound T& constructor");
			expect("var g = Gate(); var h = new GateRef(g); h.target().count = 5; to_string(g.count) + to_string(h.target().count)", "55",
			       "an accessor returning T&");
			expect("var g = Gate(); var h = GateRef(g); auto& t = h.target(); t.count = 7; to_string(g.count)", "7", "a reference bound to the accessor");
		});

		test("every_value_kind_writes_back", [expect]() {
			expect("int a = 2; add_i64(a, 40); to_string(a)", "42", "int64_t&");
			expect("int b = 5; triple_int(b); to_string(b)", "15", "int& (a private copy converted both ways)");
			expect("float c = 5.0; halve(c); to_string(c)", "2.5", "double&");
			expect("float f = 0.0; set_f32(f); to_string(f)", "1.25", "float&");
			expect("bool t = false; flip(t); to_string(t)", "true", "bool&");
			expect("string s = \"hey\"; shout(s); s", "hey!", "std::string&");
			expect("array<int> v = [7]; push_size(v); v.join(\",\")", "7,1", "std::vector<int64_t>& into a typed array");
			expect("var w = [1]; push_any(w); w.join(\",\")", "1,tail", "std::vector<script_value>&");
			expect("map<string, int> m = {\"a\": 1}; put_z(m); to_string(m[\"z\"]) + to_string(m.size())", "262", "std::map&");
			expect("var r = 1; replace(r); r", "replaced", "script_value&");
			for (const std::string callee : {"replace", "tools::replace"}) {   // what a test told of r ends with the call
				expect("string go() { var r = 1; if (reflect::type_of(r) == \"int\") { " + callee + "(r); return r + r; } return \"\"; } go()", "replacedreplaced",
				       (callee + " gives a var known as an int a string").c_str());
			}
			expect("var gt = Gate(); int md = 0; gt.cycle(md); to_string(md)", "1", "an enum& (a method: a free function's overload set takes no enum)");
			expect("math::vec2 p = math::vec2(1, 2); nudge(p); to_string(p) + reflect::type_of(p)", "(11.0, -1.0)math::vec2", "a math adapter's host type");
		});

		test("every_lvalue_kind_writes_back", [expect]() {
			expect("function f() -> int { int local = 1; add_i64(local, 1); return local; } to_string(f())", "2", "a function's local");
			expect("int g = 1; function f() { add_i64(g, 5); } f(); to_string(g)", "6", "a global from a function");
			expect("class Box { int v = 1; } var b = Box(); add_i64(b.v, 9); to_string(b.v)", "10", "a field");
			expect("class Box { int v = 1; void bump() { add_i64(v, 2); add_i64(this.v, 3); } } var b = Box(); b.bump(); to_string(b.v)", "6", "a bare field and this.field in a method");
			expect("var a = [1, 2, 3]; add_i64(a[0], 10); a.join(\",\")", "11,2,3", "an element by literal index");
			expect("array<int> a = [1, 2, 3]; int i = 1; add_i64(a[i], 10); add_i64(a[i + 1], 20); a.join(\",\")", "1,12,23", "typed elements by identifier and computed index");
			expect("var m = {\"k\": 1}; string key = \"k\"; add_i64(m[\"k\"], 1); add_i64(m[key], 1); to_string(m[\"k\"])", "3", "a map value by literal and identifier key");
			expect("var gt = Gate(); add_i64(gt.count, 4); to_string(gt.count)", "4", "a host member property (the live member)");
			expect("var gt = Gate(); add_i64(gt.level, 6); add_i64(gt.level, 1); to_string(gt.level)", "7", "a host getter/setter property (through the setter)");
			expect("math::vec2 v = math::vec2(1, 2); halve(v.x); set_f32(v.y); to_string(v)", "(0.5, 1.25)", "a math component");
			expect("class Holder { math::vec2 pos = math::vec2(4, 8); } var h = Holder(); halve(h.pos.y); to_string(h.pos)", "(4.0, 4.0)", "a math component of a field");
			expect("array<math::vec2> a = [math::vec2(1, 2), math::vec2(3, 4)]; int i = 0; halve(a[i + 1].y); to_string(a[1])", "(3.0, 2.0)", "a math component behind a computed subscript");
			expect("var a = [1, 2]; var& r = a[1]; add_i64(r, 5); a.join(\",\")", "1,7", "a reference");
			expect("class K { static int s = 1; } add_i64(K::s, 1); to_string(K::s)", "2", "a static");
			expect("int x = 1; int y = 2; swap_ab(x, y); to_string(x) + to_string(y)", "21", "two T& parameters");
		});

		test("the_store_follows_the_assignment_table", [expect, run, this]() {
			expect("int n = 3; string m = \"\"; try { halve(n); } catch (e) { m = e; } m + \"|\" + to_string(n)", "Cannot assign float to a variable declared int|3", "a double written back into an int variable is refused as a float is");
			for (bool use_vm : {false, true}) {
				check_eq(run("array<int> a = [3]; var f = 1.5; string m = \"\"; try { a[0] = f; } catch (e) { m = e; } m + a.join(\",\")", use_vm),
					run("array<int> a = [3]; string m = \"\"; try { halve(a[0]); } catch (e) { m = e; } m + a.join(\",\")", use_vm),
					std::string("an element takes the element boundary") + (use_vm ? " (vm)" : " (interpreter)"));
			}
			expect("float x = 3.0; add_i64(x, 1); to_string(x)", "4.0", "an int written back into a float variable widens");
			expect("int k = 1; string m = \"\"; try { [[warn_mode]] set_text(k); } catch (e) { m = \"raised\"; } m + to_string(k)", "raised1", "a store the variable's type rejects raises and leaves it");
		});

		test("non_lvalues_and_const_refs", [this, expect]() {
			expect("add_i64(5, 1); \"ok\"", "ok", "a literal passes as a temporary");
			expect("int x = 1; add_i64(x + 1, 1); to_string(x)", "1", "a temporary writes nothing back");
			expect("int x = 4; to_string(peek_i64(x)) + to_string(x)", "84", "const T& reads");
			expect("string s = \"abc\"; to_string(peek_str(s)) + s", "3abc", "const std::string& reads");
			// a const T& binding takes the direct lane (one rule with the bound methods' native lane), and a const std::string&
			// parameter is the script's own string, never a copy
			static_assert(detail::host_lane_params<std::tuple<const std::string&, const writeback_hosts::gate&, writeback_hosts::gate&, const int64_t&, int64_t>>());
			static_assert(!detail::host_lane_params<std::tuple<int64_t&>>() && !detail::host_lane_params<std::tuple<std::string&>>());
			for (bool use_vm : {false, true}) {
				auto e = host(use_vm);
				const std::string* seen = nullptr;
				e->add_function("seen_alone", [&seen](const std::string& s) { seen = &s; });
				e->add_function("seen_beside_a_write", [&seen](const std::string& s, int64_t& n) { seen = &s; n = 1; });
				e->execute("string text = \"a string longer than any small-string buffer\"; int n = 0;");
				const std::string* own = &e->get_variable("text").as<const std::string&>();
				e->execute("seen_alone(text);");
				check_true(seen == own, std::string("the direct lane borrows the string") + (use_vm ? " (vm)" : " (interpreter)"));
				seen = nullptr;
				e->execute("seen_beside_a_write(text, n);");
				check_true(seen == own, std::string("the writeback call borrows it too") + (use_vm ? " (vm)" : " (interpreter)"));
			}
		});

		test("methods_statics_and_constructors", [expect]() {
			expect("var gt = Gate(); int t = 1; gt.add(t, 5); to_string(t) + to_string(gt.count)", "65", "a member-pointer method");
			expect("var gt = Gate(); gt.count = 9; int t = 0; gt.peek(t); to_string(t)", "9", "a const method");
			expect("var gt = Gate(); gt.count = 3; int t = 0; gt.reset_into(t); to_string(t) + to_string(gt.count)", "30", "a lambda method with self");
			expect("int t = 4; Gate::twice(t); to_string(t)", "8", "a static method");
			expect("int seed = 3; var md = Made(seed); to_string(md.n) + to_string(seed)", "330", "a constructor");
			expect("int seed = 2; var md = new Made(seed); to_string(md.n) + to_string(seed)", "220", "a new expression");
		});

		// C++ [class.base.init]: the initializer list's arguments are a call's, so a T& of the base's constructor binds the place each names
		test("a_base_constructor_in_an_initializer_list", [this, run]() {
			struct row { const char* code; const char* expected; };
			const row rows[] = {
				{"class D : Made { D(int& k) : Made(k) { } } int s = 3; D d(s); to_string(d.n) + ` ${s}`", "3 30"},
				{"class D : Made { int kept = 0; D(int k) : Made(k) { kept = k; } } int s = 3; D d(s); to_string(d.n) + ` ${s} ${d.kept}`", "3 3 30"},
				{"class D : Made { D(int& k) : super(k) { } } int s = 3; D d(s); to_string(d.n) + ` ${s}`", "3 30"},
				{"int s = 3; class D : Made { D() : Made(s) { } } D d; to_string(d.n) + ` ${s}`", "3 30"},
				{"class D : Made { D(array<int>& xs) : Made(xs[1]) { } } array<int> a = [1, 4]; D d(a); to_string(d.n) + ` ${a[1]}`", "4 40"},
				{"class Box { int v = 5; } class D : Made { D(Box& b) : Made(b.v) { } } Box b; D d(b); to_string(d.n) + ` ${b.v}`", "5 50"},
				{"class D : Made { D(int& k) : Made(k + 1) { } } int s = 3; D d(s); to_string(d.n) + ` ${s}`", "4 3"},
				{"class D : Made { D(int& k) : Made(k) { } } class E : D { E(int& k) : D(k) { } } int s = 3; E e(s); to_string(e.n) + ` ${s}`", "3 30"},
				{"class D : Made { D(int& k) : Made(k) { } } int s = 3; auto d = new D(s); to_string(d->n) + ` ${s}`", "3 30"},
				{"class D : Made { D(int& k) : Made(k) { } } int s = 1; for (int i = 0; i < 3; ++i) { D d(s); } to_string(s)", "1000"},
				{"class D : Made { D(var& k) : Made(k) { } } var s = 3; D d(s); to_string(d.n) + ` ${s}`", "3 30"},
				{"class D : Made { D(const int& k) : Made(k) { } } int s = 3; D d(s); \"ran\"", "'Made' writes through a T& parameter; 'k' is const"},
				{"class D : Made { D(int k) : Made(k, 0) { } } class E : D { E(int k) : D(k) { } } E e(-1);", "no seed"},
				{"[[warn_mode]]; class D : Made { D(const int& k) : Made(k) { } } class E : D { E(int& k) : D(k) { } } int s = 3; E e(s);", "Cannot pass const 'k' to a T& parameter of 'Made': 'Made' writes through it"},
				{"class D : Made { D(int& k) : Made(k) { } } const int c = 1; D d(c); \"ran\"", "Cannot pass const 'c' to parameter 'k' of 'D': 'D' writes through it"},
				{"class D : Made { D(int& k) : Made(k) { } } class E : D { E(int& k) : D(k) { } } const int c = 1; E e(c); \"ran\"", "Cannot pass const 'c' to parameter 'k' of 'E': 'E' writes through it"},
				{"class D : Made { D(int k) : Made(k) { } } const int c = 1; D d(c); to_string(d.n)", "1"},
				{"class D : Made { D(int& k) : Made(k) { } } const var c = 1; D d(c); \"ran\"", "Cannot pass const 'c' to parameter 'k' of 'D': 'D' writes through it"},
				{"const int c = 1; class D : Made { D() : Made(c) { } } D d; \"ran\"", "'Made' writes through a T& parameter; 'c' is const"},
				{"class D : Made { D() { } } class E : D { } E e; e.n = 3; to_string(e.n)", "3"},
				{"class D : Made { D(int& k) : Made(k, k = 5) { } } int s = 3; D d(s); to_string(d.n) + ` ${s}`", "10 50"},
				{"int s = 3; int next() { s = 7; return 1; } class D : Made { D() : Made(s, next()) { } } D d; to_string(d.n) + ` ${s}`", "8 70"},
				{"class D : Made { int Made = 1; D(int& Made) : super(Made) { } } int s = 3; D d(s); to_string(d.n) + ` ${s}`", "3 30"},
				{"class B { int seed = 4; } class D : Made { int seed = 4; D() : Made(seed) { } } D d; to_string(d.seed)", "4"},
				{"namespace m { int s = 3; class D : Made { D() : Made(s) { } } } m::D d; to_string(d.n) + ` ${m::s}`", "3 30"},
				{"class D : Made { static int s = 3; D() : Made(s) { } } D d; to_string(d.n) + ` ${D::s}`", "3 30"},
				{"class D : Made { D(int k) : Made(k) { } } class E : D { E(int& k) : D(k) { } } int s = 3; E e(s); to_string(e.n) + ` ${s}`", "3 3"},
				{"class D : Made { D(int& k) : this(k, 1) { } D(int& k, int b) : Made(k) { k += b; } } int s = 3; D d(s); to_string(d.n) + ` ${s}`", "3 31"},
				{"class D : Made { D(map<string, int>& m) : Made(m[\"a\"]) { } } map<string, int> m = {\"a\": 2}; D d(m); to_string(d.n) + ` ${m}`", "2 {\"a\": 20}"},
				{"[[warn_mode]]; class D : Made { D(const int& k) : Made(k) { } } int s = 3; D d(s); \"ran\"", "Cannot pass const 'k' to a T& parameter of 'Made': 'Made' writes through it"},
			};
			const std::string made = "class D : Made { D(int k) : Made(k, 0) { } } class E : D { E(int k) : D(k) { } } ";
			const std::string caught[] = {"Made m = Made(-1, 0);", "D d(-1);", "E e(-1);"};
			std::string wrong;
			for (const std::string& body : caught) {   // the base's own error reaches the script as a plain construction's does
				for (bool use_vm : {false, true}) {
					const std::string got = run(made + "string said = \"\"; for (int i = 0; i < 2; ++i) { try { " + body + " said += \"made \"; } catch (e) { said += to_string(e) + \" \"; } } said", use_vm);
					if (got != "no seed no seed ") { wrong += body + (use_vm ? "\n  vm: " : "\n  interpreter: ") + got + "\n"; }
				}
			}
			for (const row& r : rows) {
				for (bool use_vm : {false, true}) {
					const std::string got = run(r.code, use_vm);
					if (got.find(r.expected) == std::string::npos) { wrong += std::string(r.code) + (use_vm ? "\n  vm: " : "\n  interpreter: ") + got + ", expected " + r.expected + "\n"; }
				}
			}
			check(wrong.empty(), wrong);
		});

		// at load where every overload of the count writes the argument, else as the callee takes it
		test("a_const_is_refused_and_keeps_its_value", [this, run]() {
			const std::string classes = "class Box { int v = 1; array<int> xs = [1]; } ";
			struct refused { const char* body; const char* text; };
			const refused rows[] = {
				{"const int c = 1; add_i64(c, 1);", "'add_i64' writes through a T& parameter; 'c' is const"},
				{"const var c = 1; add_i64(c, 1);", "'add_i64' writes through a T& parameter; 'c' is const"},
				{"const Box b = Box(); add_i64(b.v, 1);", "'add_i64' writes through a T& parameter; 'b' is const"},
				{"const Box b = Box(); add_i64(b.xs[0], 1);", "'add_i64' writes through a T& parameter; 'b' is const"},
				{"const array<int> xs = [1]; push_size(xs);", "'push_size' writes through a T& parameter; 'xs' is const"},
				{"const math::vec2 p(1, 2); nudge(p);", "'nudge' writes through a T& parameter; 'p' is const"},
				{"const math::vec2 p(1, 2); halve(p.x);", "'halve' writes through a T& parameter; 'p' is const"},
				{"int n = 1; const int c = 2; swap_ab(n, c);", "'swap_ab' writes through a T& parameter; 'c' is const"},
				{"const int c = 1; tools::add(c, 1);", "'tools::add' writes through a T& parameter; 'c' is const"},
				{"const int c = 1; Gate::twice(c);", "'Gate::twice' writes through a T& parameter; 'c' is const"},
				{"const int c = 1; Gate g = Gate(); g.add(c, 1);", "'add' writes through a T& parameter; 'c' is const"},
				{"const int c = 1; Made m = Made(c);", "'Made' writes through a T& parameter; 'c' is const"},
				{"const int c = 1; var m = new Made(c);", "'Made' writes through a T& parameter; 'c' is const"},
				{"map<string, int> m = {\"a\": 1}; for (auto& [k, v] : m) { shout(k); }", "cannot alias 'k': map keys are read-only"},
				{"const int c = 1; either(c);", "Cannot pass const 'c' to a T& parameter of 'either': 'either' writes through it"},
				{"const int c = 1; var f = add_i64; f(c, 1);", "Cannot pass const 'c' to a T& parameter of 'f': 'f' writes through it"},
				{"const var b = Box(); add_i64(b.v, 1);", "Cannot pass 'b.v' of const 'b' to a T& parameter of 'add_i64': 'add_i64' writes through it"},
				{"var use = [](var g) { const int c = 1; g.add(c, 1); }; use(Gate());", "Cannot pass const 'c' to a T& parameter of 'add': 'add' writes through it"},
				{"const int c = 1; [[warn_mode]] { add_i64(c, 1); }", "Cannot pass const 'c' to a T& parameter of 'add_i64': 'add_i64' writes through it"},
				{"const int c = 1; [[warn_mode]] { Gate::twice(c); }", "Cannot pass const 'c' to a T& parameter of 'Gate::twice': 'Gate::twice' writes through it"},
				{"const int c = 1; [[warn_mode]] { var m = new Made(c); }", "Cannot pass const 'c' to a T& parameter of 'Made': 'Made' writes through it"}};
			for (const refused& row : rows) {
				for (bool use_vm : {false, true}) {
					const std::string got = run(classes + "void f() { " + row.body + " } f(); \"ran\"", use_vm);
					check(got.find(row.text) != std::string::npos, std::string(row.body) + (use_vm ? " (vm): " : " (interpreter): ") + got);
				}
			}
			for (bool use_vm : {false, true}) {
				check_eq(std::string("raised raised raised 1"), run(classes + "string f() { const var b = Box(); string said = \"\"; for (int i = 0; i < 3; ++i) { try { add_i64(b.v, 5); said += \"wrote \"; } catch (e) { said += \"raised \"; } } "
				                                                        "return said + to_string(b.v); } f()", use_vm), std::string("each time, and the const stands") + (use_vm ? " (vm)" : " (interpreter)"));
			}
		});

		// a bound class's T& is the live object: the load alone refuses a const
		test("a_const_object_is_refused_at_load", [this, run]() {
			struct refused { const char* body; const char* text; };
			const refused rows[] = {
				{"const Gate g = Gate(); lift(g);", "'lift' writes through a T& parameter; 'g' is const"},
				{"const Gate g = Gate(); tools::lift(g);", "'tools::lift' writes through a T& parameter; 'g' is const"},
				{"const auto g = Gate(); lift(g);", "'lift' writes through a T& parameter; 'g' is const"},
				{"const Mine m = Mine(); lift(m);", "'lift' writes through a T& parameter; 'm' is const"},
				{"const Yard y = Yard(); lift(y.g);", "'lift' writes through a T& parameter; 'y' is const"},
				{"const Yard y = Yard(); lift(y.gs[0]);", "'lift' writes through a T& parameter; 'y' is const"},
				{"const Gate g = Gate(); Gate::open(g, 1);", "'Gate::open' writes through a T& parameter; 'g' is const"},
				{"const Gate g = Gate(); Gate h = Gate(); h.drain(g);", "'drain' writes through a T& parameter; 'g' is const"},
				{"const Gate g = Gate(); GateRef r = GateRef(g);", "'GateRef' writes through a T& parameter; 'g' is const"},
				{"const Gate g = Gate(); var r = new GateRef(g);", "'GateRef' writes through a T& parameter; 'g' is const"},
				{"const array<int> xs = [1]; fill_view(xs);", "'fill_view' writes through a T& parameter; 'xs' is const"}};
			for (const refused& row : rows) {
				for (bool use_vm : {false, true}) {
					const std::string got = run(std::string("class Mine : Gate {} class Yard { Gate g = Gate(); array<Gate> gs = [Gate()]; } void f() { ") + row.body + " } f(); \"ran\"", use_vm);
					check(got.find(row.text) != std::string::npos, std::string(row.body) + (use_vm ? " (vm): " : " (interpreter): ") + got);
				}
			}
		});

		test("an_object_no_const_owns_is_taken", [expect]() {
			expect("const Gate g = Gate(); Gate h = g; lift(h); to_string(g.count) + to_string(h.count)", "01", "a copy of a const");
			expect("const Gate g = Gate(); to_string(seen(g))", "0", "a const T& parameter");
			expect("const shared_ptr<Gate> p = make_shared<Gate>(); lift(p); to_string(p.count)", "1", "the object of a const handle");
			expect("class Yard { shared_ptr<Gate> g = make_shared<Gate>(); } const Yard y = Yard(); lift(y.g); Gate::open(y.g, 2); to_string(y.g.count)", "3", "the object of a const's handle");
			expect("const array<int> xs = [4]; to_string(first_of(xs))", "4", "a view that reads");
			expect("Gate g = Gate(); Gate h = Gate(); g.count = 3; h.drain(g); lift(h); to_string(g.count) + to_string(h.count)", "04", "no const at all");
		});

		test("what_is_no_consts_own_place_is_taken", [expect]() {
			expect("const int c = 1; int n = c; add_i64(n, 1); to_string(c) + to_string(n)", "12", "a copy of a const");
			expect("const int c = 5; int n = 1; add_i64(n, c); to_string(n)", "6", "a const by value");
			expect("const string s = \"abc\"; either(s); to_string(peek_str(s)) + s", "3abc", "an overload that reads it");
			expect("class Box { int v = 1; } const shared_ptr<Box> p = make_shared<Box>(); add_i64(p.v, 1); to_string(p.v)", "2", "an object behind a const handle");
			expect("class Box { int v = 1; } int f() { const var p = make_shared<Box>(); add_i64(p.v, 1); return p.v; } to_string(f())", "2", "the same through a var");
			expect("const int c = 1; add_i64(c + 1, 1); to_string(c)", "1", "a temporary made of a const");
			expect("class Box { int v = 1; } int f(var b) { add_i64(b.v, 1); return b.v; } const Box b = Box(); to_string(f(b)) + to_string(b.v)", "21", "a by-value parameter's own object");
		});

		test("arity_texts_count_one_argument_in_the_singular", [this, expect]() {
			auto caught = [](const std::string& call) {
				return "[[warn_mode]]; var m = \"\"; try { " + call + "; } catch (err) { m = err; } m";
			};
			expect(caught("Gate::twice()"), "'Gate::twice' expects 1 argument, got 0", "a static lambda");
			expect(caught("Gate::halved(1, 2)"), "'Gate::halved' expects 1 argument, got 2", "a static function pointer");
			// a script call meets the overload set first: the bound callable's own count check answers a host's direct call
			auto e = host(true);
			auto text = [&](const checked_result<script_value>& r) { return format_error(r, *jai::detail::engine_access::get_symbolizer(*e)); };
			auto by_value = make_function_binder([](int64_t x) { return -x; }, e.get()).bind();
			check_eq(std::string("Function expects 1 argument, got 2"), text(by_value(std::vector<script_value>(2, script_value(int64_t{1}, e.get())))));
			auto by_reference = make_function_binder([](int64_t& x) { x = 1; }, e.get()).bind();
			check_eq(std::string("Function expects 1 argument, got 0"), text(by_reference(std::vector<script_value>{})));
			auto two = make_function_binder([](int64_t a, int64_t b) { return a + b; }, e.get()).bind();
			check_eq(std::string("Function expects 2 arguments, got 1"), text(two(std::vector<script_value>(1, script_value(int64_t{1}, e.get())))));
		});

		test("later_arguments_and_throws", [expect]() {
			expect("var m = {\"k\": 1}; function side() -> int { return 5; } add_i64(m[\"k\"], side()); to_string(m[\"k\"])", "6", "a map value ahead of an argument that runs code");
			expect("var a = [1, 2, 3]; int i = 0; function side() -> int { return 10; } add_i64(a[i + 1], side()); a.join(\",\")", "1,12,3", "a computed element ahead of an argument that runs code");
			expect("int x = 1; function bump_x() -> int { x = 100; return 1; } add_i64(x, bump_x()); to_string(x)", "101", "the callee starts from the variable as it is at the call");
			expect("int x = 1; string m = \"\"; try { boom(x); } catch (e) { m = e; } m + to_string(x)", "boom7", "a callee's write before it throws stands");
		});

		test("a_callback_during_the_call_sees_the_variable_before_the_store", [expect]() {
			// the callee works on its copy: script the host runs meanwhile sees the variable as it was, and the variable takes
			// the callee's final value when it returns (the same whether the local lives in a cell or in its frame slot)
			expect("function f() -> string { int v = 1; string seen = \"\"; around(v, [&]() { seen = to_string(v); }); return seen + \"|\" + to_string(v); } f()", "1|6", "a local a lambda captures by reference");
			expect("function f() -> string { int v = 1; around(v, [&]() { v = 100; }); return to_string(v); } f()", "6", "the store after the call wins over a write during it");
			expect("function f() -> string { int v = 1; int w = 0; around(v, [=]() { }); around(v, []() { }); return to_string(v) + to_string(w); } f()", "60", "an unboxed local, twice");
			expect("int g = 1; string seen = \"\"; function peek() { seen = to_string(g); } around(g, peek); seen + \"|\" + to_string(g)", "1|6", "a global a callback reads by name");
			expect("class Box { int v = 1; } var b = Box(); string seen = \"\"; around(b.v, [&]() { seen = to_string(b.v); }); seen + \"|\" + to_string(b.v)", "1|6", "a field");
			expect("function f() -> int { int v = 1; for (int i = 0; i < 3; i++) { add_i64(v, i); } return v; } to_string(f())", "4", "a loop local stays a plain slot");
			expect("var xs = [1, 2, 3]; around(xs[1], [&]() { xs.insert(0, 0); }); xs.join(\",\")", "0,1,6,3", "an element the callback moves");
			expect("var xs = [1, 2, 3]; string m = \"\"; try { around(xs[1], [&]() { xs = [8, 9]; }); } catch (e) { m = e; } m + xs.join(\",\")", "Reference to a removed array element8,9", "an element the callback removes");
			expect("var m = {\"k\": 1}; string t = \"\"; try { around(m[\"k\"], [&]() { m = {\"k\": 2}; }); } catch (e) { t = e; } t + to_string(m[\"k\"])", "Reference to a removed map entry2", "a map entry the callback removes");
			expect("function f() -> int { int v = 1; for (int i = 0; i < 3; i++) { v = v + 1; add_i64(v, i); } return v; } to_string(f())", "7", "a loop local the block writes takes the host's value after the call");
		});

		test("builtin_callbacks_take_the_elements_as_lvalues", [expect]() {
			expect("var arr = [3, 1, 2]; var cmp = mut_less; arr.sort(cmp); arr.join(\",\") + reflect::type_of(cmp)", "-1,-1,-1function", "a host T& comparator writes the elements it compares, never the sort's own argument");
			expect("bool cmp(var& a, var& b) { return a < b; } var arr = [3, 1, 2]; arr.sort(cmp); arr.join(\",\") + reflect::type_of(cmp)", "1,2,3function", "a script T& comparator binds the elements");
			expect("var arr = [3, 1, 2]; arr.sort([](int& p, int& q) { p = p * 1; return p < q; }); arr.join(\",\")", "1,2,3", "a lambda comparator that writes through its parameters");
			expect("var cmpf = [](var& p, var& q) { p = 0; return false; }; var arr = [3, 1, 2]; arr.sort(cmpf); reflect::type_of(cmpf)", "function", "the comparator's writes never reach the variable passed to sort");
			expect("var a = [1, 2, 3]; var r = array::filter(a, [](int& x) { x = x * 10; return x > 10; }); r.join(\",\") + \"|\" + a.join(\",\")", "20,30|10,20,30", "filter reference parameters target the live source");
			expect("var a = [1, 2, 3, 4]; a.remove_if([](int& x) { x = x + 1; return x > 3; }); a.join(\",\")", "2,3", "remove_if keeps the written survivors");
			expect("var m = {\"a\": 1, \"b\": 2}; var f = map::filter(m, [](var& k, var& v) { v = v * 10; return v > 10; }); to_string(m[\"a\"]) + to_string(m[\"b\"]) + to_string(f.size())", "10201", "a map callback's value aliases the entry");
			expect("var m = {\"a\": 1, \"b\": 2}; m.remove_if([](var& k, var& v) { k = \"z\"; v = v + 1; return v > 2; }); to_string(m[\"a\"]) + to_string(m.size())", "21", "a map key reaches the callback as a copy");
		});

		// docs/site/reference/host.html, "Bound operators": an operator's operand is its argument
		test("a_bound_operator_writes_back_its_operand", [expect]() {
			struct operand { const char* type; const char* start; const char* read; const char* after; };   // after: three writes
			struct place { const char* name; const char* outside; const char* before; const char* named; const char* read; };
			const operand operands[] = {{"int", "0", "", "30"}, {"string", "\"\"", "", "+++"}, {"array<int>", "[]", ".size()", "3"}, {"math::vec2", "math::vec2(0, 0)", ".x", "30.0"}};
			const place places[] = {
				{"a local", "", "$T a = $I;", "a", "a"},
				{"a program variable", "$T g = $I;", "", "g", "g"},
				{"a T& local", "", "$T a = $I; $T& r = a;", "r", "a"},
				{"a field", "class Box { $T v = $I; }", "Box b = Box();", "b.v", "b.v"},
				{"a field, in its method", "class Box { $T v = $I; void go(Tally& t) { int sum = 0; $O } }", "Box b = Box();", "v", "b.v"},
				{"an element", "", "array<$T> xs = [$I, $I]; int i = 0;", "xs[i + 1]", "xs[1]"},
				{"a map's entry", "", "map<string, $T> m = {\"k\": $I};", "m[\"k\"]", "m[\"k\"]"}};
			for (const operand& o : operands) {
				for (const place& p : places) {
					for (const char* op : { "t += @;", "sum = t + @;", "sum = t - @;", "sum = t * @;" }) {
						const std::string use = spelled(op, "@", p.named);
						const bool in_method = std::string(p.outside).find("$O") != std::string::npos;
						std::string program = std::string(p.outside) + " string f() { Tally t = Tally(); int sum = 0; " + p.before + " for (int i3 = 0; i3 < 3; ++i3) { " + (in_method ? "b.go(t);" : "$O") +
							" } return to_string(" + p.read + o.read + ") + \"|\" + to_string(t.n); } f()";
						program = spelled(spelled(spelled(program, "$O", use), "$T", o.type), "$I", o.start);
						expect(program, std::string(o.after) + "|3", (std::string(o.type) + ", " + p.name + ", " + op).c_str());
					}
				}
			}
			expect("int f() { Tally t = Tally(); int n = 0; int sum = t[n]; sum = t[n]; return n; } to_string(f())", "20", "a subscript's index");
			expect("int f() { Tally t = Tally(); int n = 0; t /= n; t /= n; return n * 10 + t.n; } to_string(f())", "202", "a compound assignment its + stands in for");
			expect("class Mine : Tally { int k = 1; } int f() { Mine t = Mine(); int n = 0; t += n; int sum = t + n; sum = t * n; return n * 10 + t.n; } to_string(f())", "303", "a script class over the bound one");
			expect("int f(var t, var n) { t += n; int sum = t + n; sum = t * n; return n; } to_string(f(Tally(), 0))", "30", "through a var");
			expect("int f() { array<Tally> ts = [Tally()]; int n = 0; ts[0] += n; ts[0] += n; return n * 10 + ts[0].n; } to_string(f())", "202", "an element's compound assignment");
		});

		test("a_bound_operators_operand_that_is_no_variable", [this, run, expect]() {
			expect("int made() { return 1; } int f() { Tally t = Tally(); t += 5; t += made(); int sum = t + (made() + 1); sum = t * made(); return t.n; } to_string(f())", "4", "a temporary is taken, as a method's is");
			expect("string f() { Tally t = Tally(); const string s = \"x\"; string u = \"y\"; int n = 0; int sum = t | s; sum = t | u; sum = t | n; return s + u + to_string(n); } f()", "xy10", "the overload the operand selects decides");
			for (const auto& [program, text] : std::vector<std::pair<std::string, std::string>>{
				{"const int c = 1; t += c;", "Cannot pass const 'c' to a T& parameter of '+=': '+=' writes through it"},
				{"const int c = 1; int sum = t + c;", "Cannot pass const 'c' to a T& parameter of '+': '+' writes through it"},
				{"const int c = 1; int sum = t * c;", "Cannot pass const 'c' to a T& parameter of '*': '*' writes through it"},
				{"const Box b = Box(); t += b.v;", "Cannot pass 'b.v' of const 'b' to a T& parameter of '+=': '+=' writes through it"},
				{"const array<int> xs = [1]; t += xs;", "Cannot pass const 'xs' to a T& parameter of '+=': '+=' writes through it"},
			}) {
				for (bool use_vm : {false, true}) {
					const std::string got = run("class Box { int v = 1; } void f() { Tally t = Tally(); " + program + " } f(); \"ran\"", use_vm);
					check(got.find(text) != std::string::npos, program + (use_vm ? " (vm): " : " (interpreter): ") + got);
				}
			}
		});

		test("a_bound_operator_joins_code_that_ran", [this]() {
			for (bool use_vm : {false, true}) {
				auto e = host(use_vm);
				e->execute("class Plain { int n = 0; void operator+=(int by) { n += by; } int operator*(int by) { return n; } } int f(var t) { int n = 0; t += n; int sum = t * n; return n; }");
				check_eq((int64_t)0, e->execute("f(Plain())").as_int(), "an operator by value");
				bind_tally(*e);
				check_eq((int64_t)20, e->execute("f(Tally())").as_int(), std::string("the bound ones") + (use_vm ? " (vm)" : " (interpreter)"));
			}
		});

		test("direct_lane_and_ordinary_call_share_one_functor", [expect]() {
			expect("var gt = Gate(); gt.tick(); gt.tick(); var t = reflect::bind(gt, \"tick\"); to_string(t())", "3", "one functor behind both calls");
		});
	}
};

}

using host_reference_writeback_tests = jai::foundry::tests::host_reference_writeback_tests;
FOUNDRY_REGISTER(host_reference_writeback_tests)
