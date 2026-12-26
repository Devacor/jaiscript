#include "../case_table.hpp"

#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/vm/disassembler.hpp>

#include <string>

namespace jai::foundry::tests {

// A number, a bool or a char read through a reference is read as the kind it is predicted to be; what stands there may be another by then
class reference_reads_tests : public suite {
	static std::string run(const std::string& code, backend_type backend, bool reference) {
		auto e = make_default_engine();
		e->set_backend(backend);
		if (reference) { e->vm_reference_mode(true); }
		return printed_output(*e, code);
	}

	void check_agreed(const std::string& code) {
		const std::string oracle = run(code, backend_type::interpreter, false);
		check_true(oracle.find("ERROR") == std::string::npos, oracle.substr(0, 2000));
		check_eq(oracle, run(code, backend_type::vm, false));
		check_eq(oracle, run(code, backend_type::vm, true));
	}

	static std::string listing(engine& e, const char* name) {
		const script_value named = e.execute(name);
		const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
		const auto* body = thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
		return body && body->reg_body ? jai::vm::disassemble(*body->reg_body, detail::engine_access::get_symbolizer(e)) : std::string();
	}

public:
	reference_reads_tests() : suite("Reference Reads") {}

	void forge_tests() override {
		// a var that turns to text and back, an element and an entry that go, a byte's range, an int's overflow, a call that writes its own parameter
		test("the_value_behind_the_name_changes_kind_or_goes", [this]() {
			check_agreed(R"jai(
class K { var v = 1; int n = 2; float f = 0.5; bool b = true; }
int sum(var& x, int n, K& k) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 3) { x = "7"; } if (i == 5) { x = 9; } s += x == "7" ? 100 : cast<int>(x); } return s; }
var grow(var& x, int n) { for (int i = 0; i < n; ++i) { x += 1; if (i == 4) { x = 0.5; } } return x; }
float mix(float& x, int& y, bool& z) { float s = 0.0; for (int i = 0; i < 6; ++i) { if (z) { s += x * y; } else { s -= x; } z = !z; x += 1.0; y += 2; } return s; }
int over(int& x) { int s = 0; for (int i = 0; i < 4; ++i) { x = 9223372036854775806; s = 1; x += 1; } return s; }
int gone() { array<int> xs = [1, 2, 3]; int& r = xs[2]; int s = 0; for (int i = 0; i < 4; ++i) { s += r; if (i == 2) { xs.pop(); } } return s; }
int entry() { map<string, int> m = {"a": 4}; int& r = m["a"]; int s = 0; for (int i = 0; i < 4; ++i) { s += r * 2; m["b"] = i; r += 1; if (i == 2) { m.remove("a"); } } return s; }
int bytes() { array<uint8> xs = [250, 251]; int s = 0; for (auto& x : xs) { s += x; x += 3; s += x; } return s; }
int narrow() { array<int8> xs = [120]; int s = 0; for (int i = 0; i < 3; ++i) { auto& r = xs[0]; s += r + 1; r += 3; } return s; }
enum E { p, q } int en(E& e) { int s = 0; for (int i = 0; i < 4; ++i) { if (e == E::p) { e = E::q; s += 1; } else { e = E::p; s += 10; } } return s; }
int lam() { int k = 1; int& r = k; auto f = [&]() { k += 5; return r; }; int s = 0; for (int i = 0; i < 3; ++i) { s += f() * r; } return s; }
int twice(int& a, int& b) { int s = 0; for (int i = 0; i < 3; ++i) { a += 1; s += a * b; b += 1; } return s; }
int deep(int& x, int n) { if (n == 0) { return x; } x += 1; return deep(x, n - 1) + x; }
for (int round = 0; round < 5; ++round) {
	K k; var v = 3; print(sum(v, 8, k)); print(sum(k.v, 8, k)); print(grow(v, 8)); print(grow(k.v, 8)); print(mix(k.f, k.n, k.b)); print(k);
	array<float> fs = [1.5, 2.5]; array<int> ns = [3, 4]; bool b = false; print(mix(fs[1], ns[0], b)); print(fs, ns, b);
	try { int o = 1; print(over(o)); } catch (e) { print(e.message); }
	try { print(gone()); } catch (e) { print(e.message); }
	try { print(entry()); } catch (e) { print(e.message); }
	try { print(bytes()); } catch (e) { print(e.message); }
	try { print(narrow()); } catch (e) { print(e.message); }
	E e = E::p; print(en(e)); print(lam()); int z = 2; print(twice(z, z)); print(deep(z, 5)); print(z);
	array<var> vs = [1, 2.5, true, "x", 'c']; for (var& x : vs) { print(x == 1 ? "one" : "other"); }
}
)jai");
		});

		// fields, elements, handles, a conditional's sides, computed properties, coroutines, captures, conversions to a const float&
		test("every_place_a_reference_names", [this]() {
			check_agreed(R"jai(
class R { int r = 3; float f = 1.5; bool b = true; var v = 7; char c = 'a'; int _get_w() { return r * 2; } void _set_w(int x) { r = x; } int& at() { return r; } }
class S : R { int extra = 1; }
int add(int& a, int b) { a += b; return a; }
int twice(int v) { return v * 2; }
var id(var v) { return v; }
int pass(int& p, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += twice(p) + add(p, i); } return s; }
int each(R& o, int n) { int s = 0; for (int i = 0; i < n; ++i) { int& c = o.r; c += i; s += c; float& f = o.f; f += c; bool& b = o.b; if (b) { s += 1; } b = !b; char& ch = o.c; if (ch == 'a') { s += 100; } } return s; }
int elements(array<int>& xs) { int s = 0; for (int i = 0; i < xs.size(); ++i) { int& x = xs[i]; x += s; s += x; } return s; }
float widen(const float& f, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += f; } return s; }
int nulls(array<shared_ptr<R>>& hs) { int s = 0; for (int i = 0; i < hs.size(); ++i) { int& c = hs[i].r; s += c; } return s; }
int retarget(R& a, R& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { int& c = i % 2 == 0 ? a.r : b.r; c += 1; s += c; } return s; }
int dyn(R& o, int n) { int s = 0; for (int i = 0; i < n; ++i) { var& v = o.v; if (v == 9) { v = 2.5; } else if (v == 2.5) { v = "t"; } else if (v == "t") { v = 7; } else { v += 1; } s += v == "t" ? 1000 : 1; } return s; }
coroutine int steps(R o) { int& c = o.r; for (int i = 0; i < 4; ++i) { c += i; yield c; } }
string text(int& p) { string s; for (int i = 0; i < 3; ++i) { s += `${p},`; p *= 2; } return s; }
int bits(int& p, int& q) { int s = 0; for (int i = 0; i < 5; ++i) { s ^= (p << 1) | (q & 3); p = -p; q = ~q; } return s; }
bool order(float& a, int& b) { bool r = false; for (int i = 0; i < 5; ++i) { r = a < b; a += 1.0; if (a >= b || !r) { b += 1; } } return r; }
int swap_them(int& a, int& b) { int t = a; a = b; b = t; return a * 10 + b; }
int captured(int n) { int t = 0; auto f = [&t](int by) { t += by; if (t > 5) { t -= 5; } return t; }; int s = 0; for (int i = 0; i < n; ++i) { s += f(i) + t; } return s; }
float div(int& a, float& b) { float s = 0.0; for (int i = 0; i < 4; ++i) { s += a / b; a -= 1; b -= 0.5; } return s; }
int zero(int& a) { int s = 0; for (int i = 0; i < 4; ++i) { s += 10 / a; a -= 1; } return s; }
for (int round = 0; round < 6; ++round) {
	R o; S d; int x = 4; float y = 2.5; print(pass(x, 6), x); print(pass(o.r, 6), o.r); print(pass(d.r, 3), d); print(each(o, 5), o); print(each(d, 5), d);
	array<int> xs = [1, 2, 3, 4]; print(elements(xs), xs); print(widen(x, 4), widen(y, 4), widen(xs[1], 3));
	array<shared_ptr<R>> hs = [make_shared<R>(), make_shared<S>()]; print(nulls(hs)); hs.push(null); try { print(nulls(hs)); } catch (e) { print(e.message); }
	print(retarget(o, d, 6), o.r, d.r); print(dyn(o, 9), o.v); for (int c : steps(o)) { print(c); }
	int p = 5; int q = 6; print(text(p), p); print(bits(p, q), p, q); print(order(y, p), y, p); print(swap_them(p, q), p, q); print(swap_them(p, p)); print(captured(9)); print(div(p, y)); p = 2; try { print(zero(p)); } catch (e) { print(e.message, p); }
	int& w = o.at(); w = 11; print(o.w, o.r); o.w = 5; print(w + o.w);
}
)jai");
		});

		// a getter's T& behind a conditional is a value from the conditional's join on, whichever arm gave it
		test("a_getter_behind_a_conditional_is_read_there", [this]() {
			check_agreed(R"jai(
class F { int v; int& at() { return v; } int& big(int n) { if (n > 100) { v = n; for (int i = 0; i < 3; ++i) { v += i; } } return v; } }
bool yes = true;
string a() { F s{1}; int r = yes ? s.at() : 3; s.at() += 1; return `a${r}${s.v}`; }
string b(bool y) { F s{1}; int r = y ? s.at() : 3; s.v += 1; return `b${r}${s.v}`; }
string c(bool y) { F s{1}; int r = y ? s.big(1) : 3; s.v += 1; return `c${r}${s.v}`; }
string d(bool y) { F s{1}; int r = y ? s.v : 3; s.v += 1; return `d${r}${s.v}`; }
string e(bool y, int& p) { int r = y ? p : 3; p += 1; return `e${r}`; }
string f(bool y) { F s{1}; auto r = y ? s.at() : 3; s.v += 1; return `f${r}${s.v}`; }
string g(bool y) { F s{1}; int r = 0; r = y ? s.at() : 3; s.v += 1; return `g${r}${s.v}`; }
string h(bool y) { F s{1}; int r = s.at(); s.v += 1; return `h${r}${s.v}`; }
int ident(int x) { return x; }
string k(bool y) { F s{1}; int r = (y ? s.at() : 3) + (s.v += 1); return `k${r}${s.v}`; }
string l(bool y) { F s{1}; array<int> xs = [y ? s.at() : 3]; s.v += 1; return `l${xs[0]}${s.v}`; }
string m(bool y) { F s{1}; var r = y ? s.at() : 3; s.v += 1; return `m${r}${s.v}`; }
int n0(F& s, bool y) { return y ? s.at() : 3; }
string n(bool y) { F s{1}; int r = n0(s, y); s.v += 1; return `n${r}${s.v}`; }
for (int i = 0; i < 4; ++i) { int p = 1; print(a(), b(true), c(true), d(true), e(true, p), f(true), g(true), h(true), k(true), l(true), m(true), n(true)); }
string p(bool y) { F s{1}; int r = (y ? s.at() : 3) * 10 + (y ? 1 : s.at()); s.v += 1; return `p${r}${s.v}`; }
string q(bool y, bool z) { F s{1}; F t{5}; int r = y ? (z ? s.at() : t.at()) : 3; s.v += 1; t.v += 1; return `q${r}${s.v}${t.v}`; }
class G { float part = 1.5; bool on = true; string t = "t"; array<int> xs = [1]; float& fl() { return part; } bool& bo() { return on; } string& te() { return t; } array<int>& ar() { return xs; } }
string u(bool y) { G g; float f = y ? g.fl() : 2; bool b = y ? g.bo() : false; string t = y ? g.te() : "n"; array<int> xs = y ? g.ar() : [9]; g.part += 1.0; g.on = false; g.t += "!"; g.xs.push(2); return `u${f}${b}${t}${xs}${g.xs}`; }
for (int i = 0; i < 6; ++i) { print(p(true), p(false), q(true, true), q(true, false), q(false, true), u(true), u(false), b(false), k(false)); }
)jai");
			// and it stays the place where a reference, a T& parameter or a store takes it
			check_agreed(R"jai(
class W { int v; int& at() { return v; } int see() { return v; } }
void bump(int& n) { n += 10; }
int peek(const int& n) { return n; }
int& pick(W& a, W& b, bool y) { return y ? a.at() : b.at(); }
int both(W& a, W& b, bool y) { return y ? a.at() : b.at(); }
string places(bool y) {
	W s{1}; W t{5}; int& r = y ? s.at() : t.at(); r += 2; const int& c = y ? s.at() : t.at(); s.v += 100; t.v += 200;
	string out = `${r} ${c} ${s.v} ${t.v}`; bump(y ? s.at() : t.at()); (y ? s.at() : t.at()) += 3; ++(y ? s.at() : t.at());
	auto& a = y ? s.at() : t.at(); a = 7; out += ` ${s.v} ${t.v} ${peek(y ? s.at() : t.at())} ${pick(s, t, y)} ${both(s, t, y)}`;
	pick(s, t, y) = 9; auto f = [&]() { return y ? s.at() : t.at(); }; int k = f(); s.v += 1; t.v += 1; out += ` ${k} ${s.v} ${t.v} ${f()}`;
	array<int> xs = [0, 0]; xs[y ? 0 : 1] = y ? s.at() : t.at(); map<string, int> m = {"a": y ? s.at() : t.at()}; m["b"] = y ? s.at() : t.at(); s.v += 1; t.v += 1;
	var kept = y ? s.at() : t.at(); s.v += 1; t.v += 1; const auto held = y ? s.at() : t.at(); s.v += 1; t.v += 1; out += ` ${xs} ${m} ${kept} ${held}`;
	switch (y ? s.at() : t.at()) { case 13: out += " thirteen"; break; default: out += " other"; }
	if ((y ? s.at() : t.at()) > 12 && (y ? s.at() : t.at()) < 14) { out += " in"; } while ((y ? s.at() : t.at()) > 11) { s.v -= 1; t.v -= 1; }
	for (int i = y ? s.at() : t.at(); i < 13; ++i) { out += `.${i}`; s.v += 5; } return out + ` ${math::max(y ? s.at() : t.at(), 3)} ${-(y ? s.at() : t.at())} ${y ? s.at() + 1 : t.at() * 2} ${(y ? s.at() : t.at()) == s.v}`;
}
for (int i = 0; i < 4; ++i) { print(places(true)); print(places(false)); }
)jai");
		});

		test("a_number_read_through_a_reference_is_read_as_a_number", [this]() {
			auto e = make_default_engine();
			e->execute("int sum(int& c, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += c * 2; } return s; } class K { int r = 4; } "
				"int field(K& k, int n) { int s = 0; for (int i = 0; i < n; ++i) { int& c = k.r; s += c; } return s; } K k; int x = 3; for (int i = 0; i < 40; ++i) { sum(x, 3); field(k, 3); }");
			for (const char* name : {"sum", "field"}) {
				const std::string text = listing(*e, name);
				check_true(text.find("DEREF_K") != std::string::npos, std::string(name) + "\n" + text);
				check_true(text.find("DEREF_V") == std::string::npos, std::string(name) + "\n" + text);
			}
			check_eq((int64_t)18, e->execute("sum(x, 3)").as_int());
			check_eq((int64_t)12, e->execute("field(k, 3)").as_int());
		});
		test("an_auto_reference_is_read_as_what_it_is_declared_to_name", [this]() {
			auto e = make_default_engine();
			e->execute("class K { array<int> xs = [1, 2, 3]; map<string, float> m = {\"a\": 1.5}; int n = 4; } "
				"int over(array<int>& xs) { int s = 0; for (auto& x : xs) { s += x * 2; } return s; } int constant(const array<int>& xs) { int s = 0; for (const auto& x : xs) { s += x * 2; } return s; } "
				"int local() { array<int> xs = [1, 2, 3]; int s = 0; for (auto& x : xs) { s += x * 2; } return s; } int field(K& k) { int s = 0; for (auto& x : k.xs) { s += x * 2; } return s; } "
				"float value(K& k) { float s = 0.0; for (auto& [w, v] : k.m) { s += v * 2.0; } return s; } int key(map<int, int>& m) { int s = 0; for (auto& [k, v] : m) { s += k * 2; } return s; } "
				"int named(K& k) { int s = 0; for (int i = 0; i < 3; ++i) { auto& r = k.n; s += r * 2; } return s; } int element(array<int>& xs) { int s = 0; for (int i = 0; i < 3; ++i) { auto& r = xs[i]; s += r * 2; } return s; } "
				"K k; array<int> a = [1, 2, 3]; map<int, int> m = {1: 2, 3: 4}; for (int i = 0; i < 40; ++i) { over(a); constant(a); local(); field(k); value(k); key(m); named(k); element(a); }");
			for (const char* name : {"over", "constant", "local", "field", "value", "key", "named", "element"}) {
				const std::string text = listing(*e, name);
				check_true(text.find("DEREF_K") != std::string::npos, std::string(name) + "\n" + text);
			}
			check_eq(std::string("12 12 12 12 3.0 8 24 12"), e->execute("`${over(a)} ${constant(a)} ${local()} ${field(k)} ${value(k)} ${key(m)} ${named(k)} ${element(a)}`").as_string());
		});

		// a field a derived class declares again with another type, storage narrower than an int, an element that goes or moves, an overflow
		test("an_auto_reference_may_name_another_kind_than_predicted", [this]() {
			check_agreed(R"jai(
class B { int n = 1; array<int> xs = [1, 2]; var read() { var s = 0; for (int i = 0; i < 4; ++i) { auto& r = n; s += r * 2; r += 1; } return s; } }
class D : B { float n = 0.5; }
class E2 : B { var n = 3; }
enum Co { red, blue }
string own(B& b) { string out = ""; for (int i = 0; i < 4; ++i) { auto& r = b.n; r += 1; out += `${r * 2} `; } return out; }
string kinds(array<uint8>& bytes, array<bool>& flags, array<char>& text, array<Co>& tints, array<string>& words, array<var>& any) {
	int s = 0; string out = "";
	for (auto& x : bytes) { s += x; x += 3; s += x * 2; }
	for (auto& f : flags) { if (f) { s += 1; } f = !f; s += f ? 10 : 20; }
	for (auto& c : text) { s += c + 1; c = 'z'; out += c; }
	for (auto& t : tints) { if (t == Co::red) { t = Co::blue; s += 100; } else { t = Co::red; s += 200; } out += `${t}`; }
	for (auto& w : words) { w += "!"; out += w; }
	for (auto& v : any) { v = v == 1 ? "one" : v; out += `${v}`; }
	return `${s} ${out}`;
}
string pairs(map<string, float>& m, map<int, int>& k) {
	float s = 0.0; int t = 0;
	for (auto& [w, v] : m) { s += v * 2.0; v += 0.5; s -= v; }
	for (const auto& [a, b] : k) { t += a * b; }
	for (auto& [a, b] : k) { b += a; t = t * 3 + b; }
	return `${s} ${t} ${m} ${k}`;
}
string gone(array<int>& xs) { int s = 0; try { auto& r = xs[2]; for (int i = 0; i < 4; ++i) { s += r * 2; if (i == 2) { xs.pop(); } } } catch (e) { return `${s} ${e.message}`; } return `${s} kept`; }
string moving(array<float>& xs) { float s = 0.0; auto& r = xs[0]; for (int i = 0; i < 20; ++i) { s += r * 2.0; xs.push(s); r += 1.0; } return `${s} ${xs[0]}`; }
string over(array<int>& xs) { int s = 0; try { for (auto& x : xs) { x += 1; s += 1; x = x * 2; } } catch (e) { return `${s} ${e.message}`; } return `${s}`; }
string held(array<int>& xs) { int s = 0; for (auto& x : xs) { auto f = [&x]() { x += 5; return x; }; s += f() * x; } return `${s} ${xs}`; }
for (int round = 0; round < 6; ++round) {
	B b; D d; E2 e; print(own(b), own(d), own(e), b.read(), d.read(), e.read(), d.n, e.n);
	array<uint8> bytes = [250, 251]; array<bool> flags = [true, false]; array<char> text = ['a', 'b']; array<Co> tints = [Co::red, Co::blue]; array<string> words = ["x", "y"]; array<var> any = [1, 2.5, "t"];
	print(kinds(bytes, flags, text, tints, words, any), bytes, flags, text, any);
	map<string, float> m = {"a": 1.5, "b": 2.5}; map<int, int> k = {1: 2, 3: 4}; print(pairs(m, k));
	array<int> three = [1, 2, 3]; print(gone(three)); array<float> fs = [1.5]; print(moving(fs));
	array<int> big = [1, 9223372036854775807]; print(over(big)); array<int> ys = [1, 2]; print(held(ys));
}
)jai");
		});

		test("a_component_read_through_a_reference_has_its_vectors_kind", [this]() {
			auto e = make_default_engine();
			stdlib::register_all(*e);
			e->execute("class P { math::vec3 v = math::vec3(1, 2, 3); math::ivec2 n = math::ivec2(4, 5); } "
				"float dot(const math::vec3& a, const math::vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; } float plain(math::vec3& a) { float s = 0.0; for (int i = 0; i < 3; ++i) { s += a.x * 2.0; a.y += 1.0; } return s; } "
				"int whole(const math::ivec3& a) { return a.x * 2 + a.z; } float field(const P& p) { return p.v.x * p.v.y + p.v.z; } int whole_field(P& p) { return p.n.x * p.n.y; } float tint(const math::color& c) { return c.r * 2.0 + c.a; } "
				"float walk(array<math::vec3>& vs) { float s = 0.0; for (auto& v : vs) { s += v.x * v.y; } return s; } "
				"P p; math::vec3 a(1, 2, 3); math::ivec3 whole_n(4, 5, 6); math::color c(0.5, 0, 0, 1); array<math::vec3> vs = [a, a]; for (int i = 0; i < 40; ++i) { dot(a, a); plain(a); whole(whole_n); field(p); whole_field(p); tint(c); walk(vs); } a = math::vec3(1, 2, 3);");
			struct typed { const char* name; const char* words[2]; };
			for (const typed& row : {typed{"dot", {"VEC_WORDS", "MUL_FF"}}, typed{"plain", {"VEC_WORDS", "FF"}}, typed{"whole", {"VEC_WORDS", "II"}}, typed{"tint", {"VEC_WORDS", "FF"}}, typed{"walk", {"VEC_WORDS", "MUL_FF"}}, typed{"field", {"VEC_WORDS", "MUL_FF"}}, typed{"whole_field", {"VEC_WORDS", "II"}}}) {
				const std::string text = listing(*e, row.name);
				for (const char* word : row.words) { check_true(text.find(word) != std::string::npos, std::string(row.name) + " has no " + word + "\n" + text); }
			}
			check_eq(std::string("14.0 6.0 14 5.0 20 2.0 4.0"), e->execute("`${dot(a, a)} ${plain(a)} ${whole(whole_n)} ${field(p)} ${whole_field(p)} ${tint(c)} ${walk(vs)}`").as_string());
		});

		// the var behind the T& has become a number, another vector or a class by the time of the read: cold, and after the read ran warm
		test("a_component_read_through_a_reference_whose_vector_has_gone", [this]() {
			check_agreed(R"jai(
class Same { int x = 7; int y = 8; int z = 9; }
class Holder { math::vec3 v = math::vec3(1, 2, 3); }
class Other : Holder { var v = 5; }
class Narrow : Holder { math::ivec3 v = math::ivec3(1, 2, 3); }
var held = math::vec3(1, 2, 3);
void turn(int how) {
	if (how == 1) { held = 4; } if (how == 2) { held = math::ivec3(4, 5, 6); } if (how == 3) { held = Same(); } if (how == 4) { held = "text"; } if (how == 5) { held = math::vec2(8, 9); } if (how == 6) { held = null; } if (how == 7) { held = math::vec3(4, 5, 6); }
}
string read(const math::vec3& a, int how, int at) {
	string out = "";
	try { for (int i = 0; i < 6; ++i) { if (i == at) { turn(how); } out += `${a.x * 2.0 + a.y} `; float f = a.z; out += `${f} `; } } catch (e) { out += e.message; }
	return out;
}
string write(math::vec3& a, int how, int at) {
	string out = "";
	try { for (int i = 0; i < 6; ++i) { if (i == at) { turn(how); } a.x += 1.0; float s = a.x * a.y; out += `${s} `; } } catch (e) { out += e.message; }
	return out;
}
string inside(const math::vec3& a, int how) { string out = ""; auto other = [&](int k) { if (k == 2) { turn(how); } return 1.0; }; try { for (int i = 0; i < 4; ++i) { out += `${a.x * other(i) + a.y} `; } } catch (e) { out += e.message; } return out; }
string of(const Holder& h) { string out = ""; try { out += `${h.v.x * 2} ${h.v.x / 2} ${h.v.y + 1}`; } catch (e) { out += e.message; } return out; }
string safe(const math::ivec3& n) { string out = ""; try { out += `${n.x * 2} ${n.y / 2} `; int most = n.z * 2000000000 * 2000000000; out += `${most} `; most = most * n.z; } catch (e) { out += e.message; } return out; }
string walk(array<math::vec3>& vs) { float s = 0.0; string out = ""; try { for (auto& v : vs) { s += v.x * v.y; v.z = s; if (s > 30.0) { vs.push(v); break; } } } catch (e) { out = e.message; } return `${s} ${vs.size()} ${vs[0]} ${out}`; }
string any(array<var>& vs) { string out = ""; for (auto& v : vs) { try { out += `${v.x * 2} `; } catch (e) { out += e.message; } } return out; }
for (int round = 0; round < 4; ++round) {
	for (int how = 1; how < 8; ++how) {
		for (int at : [0, 1, 5]) { held = math::vec3(1, 2, 3); print(how, at, read(held, how, at)); held = math::vec3(1, 2, 3); print(write(held, how, at), held); }
		held = math::vec3(1, 2, 3); print(inside(held, how));
	}
	print(of(Holder()), of(Other()), of(Narrow()), safe(math::ivec3(5, 6, 2)));
	array<math::vec3> vs = [math::vec3(1, 2, 3), math::vec3(4, 5, 6), math::vec3(7, 8, 9)]; print(walk(vs));
	array<var> mixed = [math::vec3(1, 2, 3), math::ivec2(4, 5), Same(), 3]; print(any(mixed));
}
)jai");
		});
	}
};

}

using reference_reads_tests = jai::foundry::tests::reference_reads_tests;
FOUNDRY_REGISTER(reference_reads_tests)
