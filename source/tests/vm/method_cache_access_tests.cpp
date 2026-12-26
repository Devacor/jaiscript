// A call site's method cache arms for a method that is public through its class's chain, whatever else the chain keeps private, and
// access control stays what the general call gives: a private or protected method called from outside raises its text at a site that
// already cached a public method of another class, calls from inside the class and from a subclass pass, and a redefinition that
// changes a method's access is seen at the next call (every redefinition moves the class's method epoch, which the cache is keyed on).
// Each case holds the interpreter, the vm and the vm-reference backend to one stated result.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class method_cache_access_tests : public suite {
public:
	method_cache_access_tests() : suite("Method Cache Access") {}

	enum class backend { interpreter, vm, vm_reference };

	static std::string run(backend which, const std::vector<std::string>& steps) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (which == backend::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		std::string result;
		for (const auto& step : steps) {
			try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
		}
		return result;
	}

	void same_everywhere(const std::vector<std::string>& steps, const std::string& expected, const std::string& what) {
		const std::string reference = run(backend::interpreter, steps);
		check_eq(expected, reference, what + " (interpreter)");
		check_eq(reference, run(backend::vm, steps), what + " (vm)");
		check_eq(reference, run(backend::vm_reference, steps), what + " (vm-reference)");
	}

	void forge_tests() override {
		test("one_site_alternating_public_private_and_protected", [this]() {
			same_everywhere({ R"JAI(
class Pub {
private:
	int hidden = 5;
public:
	int v = 1;
	int work(int k) { switch (k) { default: return v + k + hidden; } }
}
class Priv {
public:
	int v = 0;
private:
	int work(int k) { switch (k) { default: return 100; } }
}
class Prot {
protected:
	int work(int k) { switch (k) { default: return 200; } }
}
function call(var o) -> string {
	try { return to_string(o.work(1)); } catch (e) { return "" + e; }
}
var a = Pub();
var b = Priv();
var c = Prot();
function rounds() -> string {
	string r = "";
	for (int i = 0; i < 3; ++i) { r = r + call(a) + ";" + call(b) + ";" + call(c) + ";"; }
	return r;
}
rounds();)JAI" },
				"7;Cannot access private member 'work' of class 'Priv';Cannot access private member 'work' of class 'Prot';7;Cannot access private member 'work' of class 'Priv';Cannot access private member 'work' of class 'Prot';7;Cannot access private member 'work' of class 'Priv';Cannot access private member 'work' of class 'Prot';|", "alternating receivers");
		});

		test("calls_from_inside_the_class_and_from_a_subclass", [this]() {
			same_everywhere({ R"JAI(
class C {
private:
	int secret(int k) { switch (k) { default: return k + 1; } }
public:
	int open(int k) { switch (k) { default: return k + 2; } }
	int via(var o, int k) { return o.secret(k) * 100 + o.open(k); }
}
class D : C {
	int sub(var o, int k) { return o.secret(k) * 10 + o.open(k); }
}
var c = C();
var d = D();
function outside(var o) -> string { try { return to_string(o.secret(1)); } catch (e) { return "" + e; } }
function rounds() -> string {
	string r = "";
	for (int i = 0; i < 3; ++i) { r = r + to_string(c.via(c, 1)) + "," + to_string(d.via(d, 2)) + "," + to_string(d.sub(c, 3)) + "," + to_string(c.open(4)) + "," + outside(c) + "," + outside(d) + ";"; }
	return r;
}
rounds();)JAI" },
				"203,304,45,6,Cannot access private member 'secret' of class 'C',Cannot access private member 'secret' of class 'C';203,304,45,6,Cannot access private member 'secret' of class 'C',Cannot access private member 'secret' of class 'C';203,304,45,6,Cannot access private member 'secret' of class 'C',Cannot access private member 'secret' of class 'C';|", "inside and subclass");
		});

		test("a_subclass_that_redeclares_the_method_with_another_access", [this]() {
			same_everywhere({ R"JAI(
class B {
public:
	int m() { return 1; }
}
class S : B {
private:
	int m() override { return 2; }
}
function call(var o) -> string { try { return to_string(o.m()); } catch (e) { return "" + e; } }
var b = B();
var s = S();
call(b) + ";" + call(s) + ";" + call(b) + ";" + call(s);)JAI" },
				"1;Cannot access private member 'm' of class 'S';1;Cannot access private member 'm' of class 'S'|", "redeclared access");
		});

		test("a_redefinition_changes_the_access_under_an_armed_site", [this]() {
			same_everywhere({ R"JAI(
class R {
private:
	int pad = 0;
public:
	int m() { switch (pad) { default: return 1; } }
}
function call(var o) -> string { try { return to_string(o.m()); } catch (e) { return "" + e; } }
var r = R();
function rounds() -> string { return call(r) + ";" + call(r) + ";" + call(r); }
rounds();)JAI",
				"class R {\nprivate:\n\tint pad = 0;\n\tint m() { switch (pad) { default: return 2; } }\n}\nrounds();",
				"r = R();\nrounds();",
				"class R {\nprivate:\n\tint pad = 0;\npublic:\n\tint m() { switch (pad) { default: return 3; } }\n}\nrounds();" },
				"1;1;1|Cannot access private member 'm' of class 'R';Cannot access private member 'm' of class 'R';Cannot access private member 'm' of class 'R'|Cannot access private member 'm' of class 'R';Cannot access private member 'm' of class 'R';Cannot access private member 'm' of class 'R'|3;3;3|", "redefinition");
		});

		test("a_getter_and_a_setter_with_different_access", [this]() {
			same_everywhere({ R"JAI(
class P {
private:
	int x = 5;
	void _set_x(int v) { x = v; }
public:
	int _get_x() { return x; }
	int through() { this.x = 9; return this.x; }
}
function read(var o) -> string { try { return to_string(o.x); } catch (e) { return "" + e; } }
function getter(var o) -> string { try { return to_string(o._get_x()); } catch (e) { return "" + e; } }
function write(var o) -> string { try { o.x = 3; return "wrote"; } catch (e) { return "" + e; } }
function setter(var o) -> string { try { o._set_x(4); return "set"; } catch (e) { return "" + e; } }
var p = P();
string r = "";
for (int i = 0; i < 2; ++i) { r = r + read(p) + "," + getter(p) + "," + write(p) + "," + setter(p) + "," + to_string(p.through()) + "," + getter(p) + ";"; }
r;)JAI" },
				"Cannot access private member 'x' of class 'P',5,Cannot access private member 'x' of class 'P',Cannot access private member '_set_x' of class 'P',9,9;Cannot access private member 'x' of class 'P',9,Cannot access private member 'x' of class 'P',Cannot access private member '_set_x' of class 'P',9,9;|", "accessors");
		});

		// Access belongs to a class's own definition: a subclass that redeclares a base's private method or accessor public is
		// refused from outside, a redefinition of that subclass too, and a redefinition of the base itself changes the access (the typed
		// receiver's call and property read are the load's refusals, so warn regions read the raises)
		test("a_subclass_that_redeclares_a_private_member_public_stays_refused", [this]() {
			const std::string base = "class B {\n\tint x = 5;\nprivate:\n\tint m() { return 1; }\n\tint _get_x() { return x; }\n\tvoid _set_x(int v) { x = v; }\n}\n";
			const std::string open_base = "class B {\n\tint x = 5;\npublic:\n\tint m() { return 1; }\n\tint _get_x() { return x; }\n\tvoid _set_x(int v) { x = v; }\n}\n";
			const auto subclass = [](int k) {
				return "class S : B {\npublic:\n\tint m() override { return " + std::to_string(k) + "; }\n\tint _get_x() override { return x * " + std::to_string(k) +
					"; }\n\tvoid _set_x(int v) override { x = v * " + std::to_string(k) + "; }\n\tint inside() { return m() * 100 + this.x; }\n}\n";
			};
			const std::string calls = R"JAI(
function attempt(var f) -> string { try { return to_string(f()); } catch (e) { return "" + e; } }
function call(var o) -> string { return attempt([o]() { return o.m(); }) + "," + attempt([o]() { return o.x; }) + "," + attempt([o]() { o.x = 3; return "set"; }); }
var s = S();
shared_ptr<S> h = new S();
S t;
function typed() -> string { return attempt([]() { [[warn_mode]] return t.m(); }) + "," + attempt([]() { [[warn_mode]] return t.x; }); }
function rounds() -> string { string r = ""; for (int i = 0; i < 2; ++i) { r = r + call(s) + "/" + call(h) + "/" + typed() + "/" + to_string(s.inside()) + ";"; } return r; }
)JAI";
			const std::string refused = "Cannot access private member 'm' of class 'B',Cannot access private member 'x' of class 'B',Cannot access private member 'x' of class 'B'";
			const std::string refused_typed = "Cannot access private member 'm' of class 'B',Cannot access private member 'x' of class 'B'";
			const std::string twice = refused + "/" + refused + "/" + refused_typed + "/210;";
			const std::string thrice = refused + "/" + refused + "/" + refused_typed + "/315;";
			same_everywhere({ base + subclass(2) + calls + "rounds();", subclass(3) + "rounds();", open_base + "rounds();" },
				twice + twice + "|" + thrice + thrice + "|3,15,set/3,15,set/3,15/315;3,15,set/3,27,set/3,15/315;|", "a redeclared access");
		});

		test("a_redefinition_that_makes_a_method_or_accessor_public_admits_every_caller", [this]() {
			const std::string calls = R"JAI(
class R {
	int x = 5;
private:
	int m() { return 1; }
	int _get_x() { return x; }
	void _set_x(int v) { x = v; }
}
function attempt(var f) -> string { try { return to_string(f()); } catch (e) { return "" + e; } }
function call(var o) -> string { return attempt([o]() { return o.m(); }) + "," + attempt([o]() { return o.x; }) + "," + attempt([o]() { o.x = 4; return "set"; }); }
var r = R();
shared_ptr<R> h = new R();
function rounds() -> string { string out = ""; for (int i = 0; i < 2; ++i) { out = out + call(r) + "/" + call(h) + ";"; } return out; }
rounds();)JAI";
			const std::string refused = "Cannot access private member 'm' of class 'R',Cannot access private member 'x' of class 'R',Cannot access private member 'x' of class 'R'";
			same_everywhere({ calls,
				"class R {\n\tint x = 5;\npublic:\n\tint m() { return 2; }\n\tint _get_x() { return x * 10; }\n\tvoid _set_x(int v) { x = v; }\n}\nrounds();",
				"R t;\nfunction typed() -> string { t.x = 6; return to_string(t.m()) + \",\" + to_string(t.x); }\ntyped();" },
				refused + "/" + refused + ";" + refused + "/" + refused + ";|2,50,set/2,50,set;2,50,set/2,40,set;|2,60|", "made public");
		});

		test("a_redefinition_that_makes_a_method_or_accessor_private_refuses_every_caller_afterwards", [this]() {
			const std::string calls = R"JAI(
class R {
	int x = 5;
public:
	int m() { return 1; }
	int _get_x() { return x; }
	void _set_x(int v) { x = v; }
}
function attempt(var f) -> string { try { return to_string(f()); } catch (e) { return "" + e; } }
function call(var o) -> string { return attempt([o]() { return o.m(); }) + "," + attempt([o]() { return o.x; }) + "," + attempt([o]() { o.x = 4; return "set"; }); }
var r = R();
shared_ptr<R> h = new R();
R t;
function typed_m() -> int { return t.m(); }
function typed_get() -> int { return t.x; }
function typed_set() -> string { t.x = 7; return "set"; }
function handle_m() -> int { return h.m(); }
function handle_get() -> int { return h.x; }
function typed() -> string { return attempt([]() { return typed_m(); }) + "," + attempt([]() { return typed_get(); }) + "," + attempt([]() { return typed_set(); }) + "," + attempt([]() { return handle_m(); }) + "," + attempt([]() { return handle_get(); }); }
function rounds() -> string { string out = ""; for (int i = 0; i < 2; ++i) { out = out + call(r) + "/" + typed() + ";"; } return out; }
rounds();)JAI";
			const std::string m = "Cannot access private member 'm' of class 'R'";
			const std::string x = "Cannot access private member 'x' of class 'R'";
			const std::string refused = m + "," + x + "," + x + "/" + m + "," + x + "," + x + "," + m + "," + x + ";";
			same_everywhere({ calls,
				"class R {\n\tint x = 5;\nprivate:\n\tint m() { return 2; }\n\tint _get_x() { return x; }\n\tvoid _set_x(int v) { x = v; }\n}\nrounds();" },
				"1,5,set/1,5,set,1,5;1,5,set/1,7,set,1,5;|" + refused + refused + "|", "made private");
		});

		// A frame already running the public body when a redefinition makes it private finishes that body; the next call from
		// outside, one the old body makes included, is refused
		test("a_frame_running_the_old_public_body_finishes_it", [this]() {
			for (const backend which : { backend::interpreter, backend::vm, backend::vm_reference }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (which == backend::vm_reference) { e->vm_reference_mode(true); }
				stdlib::register_all(*e);
				jai::engine* raw = e.get();
				e->add_function("make_private", [raw]() {
					raw->execute("class R {\n\tint x = 5;\nprivate:\n\tint m(int k) { return 0; }\n\tint _get_x() { return 0; }\n}");
				});
				const std::string public_class = R"JAI(
class R {
	int x = 5;
public:
	int m(int k) { make_private(); string seen = outside(this); return k * 100 + seen.size(); }
	int _get_x() { make_private(); return x + 1; }
}
)JAI";
				std::string result;
				for (const std::string& step : { public_class + R"JAI(
function outside(var o) -> string { try { return to_string(o.m(0)); } catch (e) { return "" + e; } }
function read(var o) -> string { try { return to_string(o.x); } catch (e) { return "" + e; } }
var r = R();
read(r);)JAI", public_class + "\"public\";", std::string("to_string(r.m(3));"), std::string("outside(r) + \"|\" + read(r);") }) {
					try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
				}
				check_eq(std::string("6|public|345|Cannot access private member 'm' of class 'R'|Cannot access private member 'x' of class 'R'|"), result,
					which == backend::interpreter ? "interpreter" : which == backend::vm ? "vm" : "vm-reference");
			}
		});

		test("a_method_binds_references_through_its_private_members", [this]() {
			// a reference declaration, a reference argument, a vector component store and a returned reference whose chain starts at
			// a private member, by its bare name and through this, in methods that keep no scope of their own; a subclass's object
			// through the base's method; the same chains from outside and from a subclass stay refused
			same_everywhere({ R"JAI(
function grow(int& x) { x += 10; }
function push9(array<int>& a) { a.push(9); }
class Inner { int n = 1; math::vec2 at = math::vec2(1.0, 2.0); array<int> xs = [1]; }
class R {
private:
	Inner inner;
	array<Inner> inners = [Inner(), Inner()];
	math::vec2 pos = math::vec2(1.0, 2.0);
	map<string, array<int>> lut;
public:
	int a1() { int& a = inner.n; a += 1; return a; }
	int a2() { int& a = this.inner.n; a += 1; return a; }
	int a3() { grow(inner.n); return inner.n; }
	int a4() { grow(this.inner.n); return inner.n; }
	int a5(int i) { int& a = inners[i].n; a += 1; return a; }
	int a6(int i) { grow(inners[i].n); return inners[i].n; }
	float a7() { pos.x = pos.x + 1.0; inner.at.y += 1.0; return pos.x + inner.at.y; }
	int a8() { push9(inner.xs); return inner.xs.size(); }
	int a9() { array<int>& a = inner.xs; a.push(1); return a.size(); }
	int& r1() { return inner.n; }
	int& r2(int i) { return this.inners[i].n; }
	array<int>& r3(string k) { string key = k; if (lut.has(key)) { return lut[key]; } array<int> made = [0]; lut[key] = made; return lut[key]; }
}
class D : R {
	int reach() { int& a = inner.n; return a; }
}
shared_ptr<R> r = make_shared<R>();
shared_ptr<D> d = make_shared<D>();
function inside() -> string {
	string out = "";
	for (int i = 0; i < 4; ++i) {
		out += to_string(r.a1() + r.a2() + r.a3() + r.a4() + r.a5(i % 2) + r.a6(i % 2) + r.a8() + r.a9()) + " " + to_string(r.a7()) + " ";
		r.r1() += 1; r.r2(i % 2) += 1; r.r3("k").push(i);
		out += to_string(r.r1() + r.r2(i % 2) + r.r3("k").size()) + " " + to_string(d.a1() + d.a3() + d.a5(1)) + ";";
	}
	return out;
}
function outside(int which) -> int {
	var loose = r;
	if (which == 0) { int& a = loose.inner.n; return a; }
	if (which == 1) { grow(loose.inner.n); return 1; }
	if (which == 2) { return d.reach(); }
	loose.pos.x = 5.0;
	return 3;
}
string refused = "";
for (int which = 0; which < 4; ++which) { try { refused += to_string(outside(which)); } catch (e) { refused += "[" + to_string(e) + "]"; } }
inside() + refused;
)JAI" }, "60 5.0 39 16;156 7.0 63 39;276 9.0 99 62;372 11.0 123 85;[Cannot access private member 'inner' of class 'R'][Cannot access private member 'inner' of class 'R']1[Cannot access private member 'pos' of class 'R']|", "references through private members");
		});
	}
};

}

using method_cache_access_tests = jai::foundry::tests::method_cache_access_tests;
FOUNDRY_REGISTER(method_cache_access_tests)
