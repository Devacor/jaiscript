// A by-value parameter and a typed return hold their declared type whatever was passed: an enum's value enters an int parameter and leaves
// an int function as a plain int, as `int n = Bits.b` holds it, and a var's value takes the parameter's type as a declaration's initializer
// does. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every
// nth time where the build carries the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/opcode.hpp>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class declared_bind_tests : public suite {
public:
	declared_bind_tests() : suite("Declared Binds") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return value;
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script, 0), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(expected, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}


	void forge_tests() override {
		test("an_int_parameter_and_an_int_return_take_an_enums_value_as_an_int", [this]() {
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
string t(var v) { return reflect::type_of(v); }
int next(int p) { p = p + 1; return p; }
int mod(int p) { p %= 4; return p; }
int with(int p) { p |= 4; return p; }
int inc(int p) { p += 1; return p; }
int same(int p) { return p; }
string inside(int p) { return reflect::type_of(p); }
string one(string name, var f) {
	try { var r = f(Bits.b); return name + " " + to_string(r) + " " + t(r); } catch (e) { return name + " raised " + to_string(e); }
}
string enters() { var x = inc(Bits.b); try { Bits r = x; return "took " + to_string(r); } catch (e) { return to_string(e); } }
one("next", next) + "; " + one("mod", mod) + "; " + one("with", with) + "; " + one("inc", inc) + "; " + one("same", same) + "; inside " + inside(Bits.b) + "; " + enters();
)JAI",
			    "next 3 int; mod 2 int; with 6 int; inc 3 int; same 2 int; inside int; Cannot initialize 'r' (declared Bits) with int",
			    "five");
		});
		test("every_call_form_binds_an_int_parameter_as_an_int", [this]() {
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
string t(var v) { return reflect::type_of(v); }
string in_free(int p) { return reflect::type_of(p); }
int ret_free(int p) { return p; }
int leaf(int p) { return p; }
class Box {
	string kind = "";
	int held = 0;
	Box() {}
	Box(int p) { kind = reflect::type_of(p); held = p; }
	string in_method(int p) { return reflect::type_of(p); }
	int ret_method(int p) { return p; }
	int second(int p, int q) { return q; }
	static string in_static(int p) { return reflect::type_of(p); }
	static int ret_static(int p) { return p; }
	string sibling(Bits e) { return in_method(e) + "/" + t(ret_method(e)); }
	string looped(Bits e) { string k = ""; for (int i = 0; i < 300; ++i) { k = in_method(e) + "/" + t(ret_method(e)); } return k; }
}
string in_default(int p = Bits.c) { return reflect::type_of(p); }
int ret_default(int p = Bits.c) { return p; }
string in_tail(int p, int n) { if (n == 0) { return reflect::type_of(p); } return in_tail(p, n - 1); }
int ret_tail(int p, int n) { if (n == 0) { return p; } return ret_tail(p, n - 1); }
coroutine string in_co(int p) { yield reflect::type_of(p); }
coroutine int ret_co(int p) { yield p; return p; }
string forms() {
	Bits d = Bits.b; var v = Bits.b; Box box = Box(); shared_ptr<Box> hb = make_shared<Box>();
	string out = "";
	out += "free " + in_free(Bits.b) + "/" + t(ret_free(Bits.b)) + " " + in_free(d) + "/" + t(ret_free(d)) + " " + in_free(v) + "/" + t(ret_free(v));
	out += "; method " + box.in_method(Bits.b) + "/" + t(box.ret_method(Bits.b)) + " " + box.in_method(d) + "/" + t(box.ret_method(d)) + " " + box.in_method(v) + "/" + t(box.ret_method(v)) + " " + t(box.second(1, d));
	out += "; handle " + hb.in_method(d) + "/" + t(hb.ret_method(d));
	out += "; sibling " + box.sibling(d);
	out += "; static " + Box::in_static(d) + "/" + t(Box::ret_static(d));
	out += "; constructor " + Box(d).kind + "/" + t(Box(d).held) + " " + Box(v).kind;
	auto lam = [](int p) { return reflect::type_of(p); };
	auto lam_typed = [](int p) -> int { return p; };
	auto lam_plain = [](int p) { return p; };
	out += "; lambda " + lam(d) + "/" + t(lam_typed(d)) + "/" + t(lam_plain(d));
	var fin = in_free; var fret = ret_free; var bound = reflect::bind(box, "ret_method");
	out += "; function value " + fin(d) + "/" + t(fret(d)) + "/" + t(bound(d));
	out += "; default " + in_default() + "/" + t(ret_default());
	out += "; tail " + in_tail(d, 3) + "/" + t(ret_tail(d, 3));
	auto co = ret_co(d);
	var yielded = co.next(); var ended = 0; while (co.advance(ended)) {}
	out += "; coroutine " + in_co(d).next() + "/" + t(yielded) + "/" + t(co.result());
	return out;
}
// the same calls where each tier warms: the lean lane and its heads, a graft, a block
string loops() {
	Bits d = Bits.b; var v = Bits.c; Box box = Box();
	string a = ""; string b = ""; string c = ""; string e = ""; string g = "";
	for (int i = 0; i < 300; ++i) { a = in_free(d) + "/" + t(ret_free(d)); b = box.in_method(d) + "/" + t(box.ret_method(d)); c = in_free(v) + "/" + t(box.ret_method(v)); }
	for (int i = 0; i < 300; ++i) { var r = leaf(d); e = t(r); auto q = leaf(d); g = t(q); }
	return a + " " + b + " " + c + " " + e + " " + g + " " + box.looped(d);
}
int total(Bits d, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += ret_free(d); s += leaf(d); } return s; }
string kinds(Bits d, int n) { string k = ""; for (int i = 0; i < n; ++i) { var r = ret_free(d); k = reflect::type_of(r); } return k; }
string callbacks() {
	array<Bits> flags = [Bits.a, Bits.b, Bits.c];
	string each = ""; string cmp = "";
	flags.for_each([&](int p) { each = reflect::type_of(p); });
	array<Bits> sorted = [Bits.c, Bits.a, Bits.b];
	sorted.sort([&](int x, int y) { cmp = reflect::type_of(x) + "/" + reflect::type_of(y); return x < y; });
	var mapped = array::map(flags, [](int p) -> int { return p; });
	var kept = array::filter(flags, [&](int p) { each += "," + reflect::type_of(p); return p > 1; });
	return each + " " + cmp + " " + t(mapped[0]) + " " + t(math::abs(flags[1])) + " " + t(math::max(flags[1], Bits.a));
}
string parallel() {
	Bits d = Bits.b;
	array<string> seen = ["", "", "", ""];
	parallel_for (int i = 0; i < 4; i++) { seen[i] = in_free(d) + "/" + reflect::type_of(ret_free(d)); }
	array<Bits> flags = [Bits.a, Bits.b, Bits.c, Bits.a];
	var moved = parallel_transform(flags, ret_free);
	return seen[0] + " " + seen[3] + " " + t(moved[1]);
}
forms() + " | " + loops() + " | " + to_string(total(Bits.b, 300)) + " " + kinds(Bits.b, 300) + " | " + callbacks() + " | " + parallel();
)JAI",
			    "free int/int int/int int/int; method int/int int/int int/int int; handle int/int; sibling int/int; static int/int; constructor int/int int; lambda "
			    "int/int/int; function value int/int/int; default int/int; tail int/int; coroutine int/int/int | int/int int/int int/int int int int/int | 1200 int | "
			    "int,int,int,int int/int int int int | int/int int/int int",
			    "forms");
		});
		test("every_return_path_of_an_int_function_gives_an_int", [this]() {
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
string t(var v) { return reflect::type_of(v); }
class Cell {
	Bits state = Bits.c;
	var loose = Bits.b;
	int of_field() { return state; }
	int of_this() { return this.state; }
	int of_loose() { return loose; }
	int of_local() { Bits x = state; return x; }
	static int of_static() { return Bits.a; }
	string region() { string k = ""; for (int i = 0; i < 300; ++i) { var r = of_field(); k = reflect::type_of(r) + "/" + t(of_loose()); } return k; }
}
int of_literal() { return Bits.c; }
int of_local() { Bits x = Bits.c; return x; }
int of_var() { var x = Bits.c; return x; }
int of_auto() { auto x = Bits.c; return x; }
int of_conditional(bool w) { return w ? Bits.a : Bits.c; }
int of_element(array<Bits> arr) { return arr[1]; }
int of_entry(map<string, Bits> m) { return m["k"]; }
int of_call(Bits x) { return keep(x); }
Bits keep(Bits x) { return x; }
int of_parameter(Bits x) { return x; }
int of_reference(const Bits& x) { return x; }
int of_cast(int n) { return cast<Bits>(n); }
int of_early(Bits x) { if (x == Bits.b) { return x; } return Bits.none; }
coroutine int yields() { yield Bits.b; return Bits.c; }
string plain() {
	array<Bits> flags = [Bits.a, Bits.b]; map<string, Bits> m = {"k": Bits.c}; Cell cell; Bits d = Bits.b;
	auto co = yields(); var yielded = co.next(); var ended = 0; while (co.advance(ended)) {}
	auto lam = []() -> int { return Bits.c; };
	var held = of_literal;
	return t(of_literal()) + " " + t(of_local()) + " " + t(of_var()) + " " + t(of_auto()) + " " + t(of_conditional(true)) + " " + t(of_element(flags)) + " " + t(of_entry(m)) +
	       " " + t(of_call(d)) + " " + t(of_parameter(d)) + " " + t(of_reference(d)) + " " + t(of_cast(2)) + " " + t(of_early(d)) +
	       "; method " + t(cell.of_field()) + " " + t(cell.of_this()) + " " + t(cell.of_loose()) + " " + t(cell.of_local()) + " " + t(Cell::of_static()) +
	       "; coroutine " + t(yielded) + " " + t(co.result()) + "; lambda " + t(lam()) + "; function value " + t(held());
}
// where each tier warms: a result landed in a typed local, a var, an auto, added into a slot, and a graft's result
string warmed() {
	Bits d = Bits.b; Cell cell; string k = ""; int sum = 0;
	for (int i = 0; i < 300; ++i) { int n = of_parameter(d); var v = of_parameter(d); auto a = of_local(); sum += of_parameter(d); k = t(n) + "/" + t(v) + "/" + t(a) + "/" + t(of_literal()) + "/" + t(cell.of_field()); }
	return k + " " + to_string(sum) + " " + cell.region();
}
// an int the function's result enters keeps no enum: a Bits slot refuses it
string enters() {
	var x = of_literal(); var y = of_parameter(Bits.b);
	string out = "";
	try { Bits r = x; out += "took"; } catch (e) { out += to_string(e); }
	try { Bits r = y; out += " took"; } catch (e) { out += "; " + to_string(e); }
	return out;
}
plain() + " | " + warmed() + " | " + enters();
)JAI",
			    "int int int int int int int int int int int int; method int int int int int; coroutine int int; lambda int; function value int | int/int/int/int/int "
			    "600 int/int | Cannot initialize 'r' (declared Bits) with int; Cannot initialize 'r' (declared Bits) with int",
			    "returns");
		});
		test("a_by_value_parameter_and_a_typed_return_hold_their_declared_type_whatever_was_passed", [this]() {
			all(R"JAI(class Box { int held = 0; Box() {} }
// a typed by-value parameter, then a value of another kind stored through a var: the store raises whatever the argument's stamp was
string s_int(int p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_float(float p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_bool(bool p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_char(char p) { var s = 5; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_string(string p) { var s = 5; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_class(Box p) { var s = 5; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_var(var p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string s_ref(var& p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
class Host {
	string seen = "";
	Host() {}
	Host(int p, float q) { var s = "text"; try { p = s; seen = "took"; } catch (e) { seen = to_string(e); } try { q = s; seen += " took"; } catch (e) { seen += "; " + to_string(e); } }
	string m_int(int p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
	string m_float(float p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
	static string st_int(int p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
}
string pair(string plain, string from_var) { return plain == from_var ? plain : "PLAIN " + plain + " VAR " + from_var; }
string kinds() {
	var vi = 5; var vf = 1.5; var vb = true; var vc = 'x'; var vs = "s"; var vbox = Box(); Box box = Box();
	return pair(s_int(5), s_int(vi)) + "; " + pair(s_float(1.5), s_float(vf)) + "; " + pair(s_bool(true), s_bool(vb)) + "; " + pair(s_char('x'), s_char(vc)) +
	       "; " + pair(s_string("s"), s_string(vs)) + "; " + pair(s_class(box), s_class(vbox));
}
string forms() {
	var vi = 5; var vf = 1.5; Host host;
	auto l_int = [](int p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } };
	auto l_float = [](float p) { var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } };
	return "method " + pair(host.m_int(5), host.m_int(vi)) + "; " + pair(host.m_float(1.5), host.m_float(vf)) + "; static " + pair(Host::st_int(5), Host::st_int(vi)) +
	       "; lambda " + pair(l_int(5), l_int(vi)) + "; " + pair(l_float(1.5), l_float(vf)) + "; constructor " + pair(Host(5, 1.5).seen, Host(vi, vf).seen);
}
// where each tier warms
string warmed() {
	var vi = 5; var vf = 1.5; Host host; string a = ""; string b = ""; string c = "";
	for (int i = 0; i < 300; ++i) { a = s_int(vi); b = host.m_float(vf); c = s_string("s"); }
	return a + "; " + b + "; " + c;
}
string dynamic() {
	var vi = 5; var held = 5;
	string by_ref = s_ref(held);
	return s_var(5) + "; " + s_var(vi) + "; " + by_ref + " " + reflect::type_of(held);
}
// a typed return's receiver
int r_int() { var x = 5; return x; }
float r_float() { var x = 1.5; return x; }
string r_string() { var x = "s"; return x; }
string receivers() {
	auto got = r_int(); auto gf = r_float(); auto gs = r_string(); var s = "text"; var n = 5;
	string out = "";
	try { got = s; out += "took"; } catch (e) { out += to_string(e); }
	try { gf = s; out += "; took"; } catch (e) { out += "; " + to_string(e); }
	try { gs = n; out += "; took"; } catch (e) { out += "; " + to_string(e); }
	return out;
}
kinds() + " | " + forms() + " | " + warmed() + " | " + dynamic() + " | " + receivers();
)JAI",
			    "Cannot assign string to 'p' (declared int); Cannot assign string to 'p' (declared float); Cannot assign string to 'p' (declared bool); Cannot assign "
			    "int to 'p' (declared char); Cannot assign int to 'p' (declared string); Cannot assign int to 'p' (declared Box) | method Cannot assign string to 'p' "
			    "(declared int); Cannot assign string to 'p' (declared float); static Cannot assign string to 'p' (declared int); lambda Cannot assign string to 'p' "
			    "(declared int); Cannot assign string to 'p' (declared float); constructor Cannot assign string to 'p' (declared int); Cannot assign string to 'q' "
			    "(declared float) | Cannot assign string to 'p' (declared int); Cannot assign string to 'p' (declared float); Cannot assign int to 'p' (declared "
			    "string) | took string; took string; took string string | Cannot assign string to 'got' (declared int); Cannot assign string to 'gf' (declared float); "
			    "Cannot assign int to 'gs' (declared string)",
			    "declared");
		});
		test("a_float_takes_the_number_a_var_keeps_the_enum_and_an_enum_parameter_takes_only_its_own", [this]() {
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
enum Other { x = 1, y = 2 }
string t(var v) { return reflect::type_of(v); }
// a float slot takes an enum's value as the table's int row does: widened
string in_float(float p) { return reflect::type_of(p) + ":" + to_string(p); }
float ret_float(float p) { return p; }
float ret_float_of() { return Bits.c; }
// a var parameter and a var return keep the enum until arithmetic
string in_var(var p) { return reflect::type_of(p); }
var ret_var(var p) { return p; }
var grown(var p) { p += 1; return p; }
// a declared enum parameter takes its own enum's values, a var's included, and nothing else
string in_bits(Bits p) { return reflect::type_of(p); }
Bits ret_bits(Bits p) { return p; }
string refused(var v) { try { return in_bits(v); } catch (e) { return to_string(e); } }
// references borrow: the referent keeps what it holds
string in_ref(var& p) { return reflect::type_of(p); }
// overloads still choose by the argument: an enum's value is not an int there
string pick(int p) { return "int"; }
string pick(Bits p) { return "Bits"; }
string pick(float p) { return "float"; }
string all() {
	Bits d = Bits.b; var v = Bits.b; var n = 2; var o = Other.y;
	string kept = in_var(d) + " " + in_var(v) + " " + t(ret_var(d)) + " " + t(grown(d)) + " " + to_string(grown(d));
	string own = in_bits(d) + " " + in_bits(v) + " " + t(ret_bits(d)) + " " + t(ret_bits(v)) + "; " + refused(n) + "; " + refused(o);
	string refs = in_ref(v) + " " + in_ref(n) + " " + t(v) + " " + t(d);
	string chosen = pick(d) + " " + pick(v) + " " + pick(2) + " " + pick(n) + " " + pick(2.5);
	return in_float(d) + " " + in_float(v) + " " + t(ret_float(d)) + " " + t(ret_float_of()) + " | " + kept + " | " + own + " | " + refs + " | " + chosen;
}
all();
)JAI",
			    "float:2.0 float:2.0 float float | Bits Bits Bits int 3 | Bits Bits Bits Bits; Cannot pass int to parameter 'p' of 'in_bits' (declared Bits); Cannot "
			    "pass Other to parameter 'p' of 'in_bits' (declared Bits) | Bits int Bits Bits | Bits Bits int int float",
			    "kept");
		});
		test("an_int_that_took_an_enums_value_still_compares_with_the_enums_values", [this]() {
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
// an int that took an enum's value is a plain int and still compares with the enum's values, in either order
string against(int p) {
	string out = "";
	out += (p == Bits.b ? "t" : "f"); out += (Bits.b == p ? "t" : "f"); out += (p != Bits.b ? "t" : "f"); out += (Bits.b != p ? "t" : "f");
	out += (p == Bits.c ? "t" : "f"); out += (Bits.c == p ? "t" : "f"); out += (p != Bits.c ? "t" : "f"); out += (Bits.c != p ? "t" : "f");
	out += " ";
	out += (p < Bits.c ? "t" : "f"); out += (Bits.c < p ? "t" : "f"); out += (p <= Bits.b ? "t" : "f"); out += (Bits.b <= p ? "t" : "f");
	out += (p > Bits.a ? "t" : "f"); out += (Bits.a > p ? "t" : "f"); out += (p >= Bits.c ? "t" : "f"); out += (Bits.c >= p ? "t" : "f");
	return out;
}
string as_values(int p) {
	bool e1 = p == Bits.b; bool e2 = Bits.c == p; bool n1 = p != Bits.c; bool l1 = p < Bits.c; bool g1 = Bits.c > p; bool le = p <= Bits.a; bool ge = Bits.b >= p;
	var held = Bits.b; var other = Bits.c;
	bool v1 = p == held; bool v2 = held == p; bool v3 = p != other; bool v4 = other > p; bool v5 = p < other; bool v6 = p >= held;
	return to_string(e1) + to_string(e2) + to_string(n1) + to_string(l1) + to_string(g1) + to_string(le) + to_string(ge) + " " +
	       to_string(v1) + to_string(v2) + to_string(v3) + to_string(v4) + to_string(v5) + to_string(v6);
}
string local() {
	int n = Bits.b; var held = Bits.b;
	string out = reflect::type_of(n) + " ";
	if (n == Bits.b) { out += "eq"; } if (Bits.c != n) { out += " ne"; } if (n < Bits.c) { out += " lt"; } if (Bits.a <= n) { out += " le"; }
	if (n == held) { out += " var"; } if (held <= n) { out += " varle"; }
	switch (n) { case Bits.b: out += " case"; default: out += ""; }
	return out;
}
// where a block takes the loop: the same compares over an int parameter and an int local, every pass
int counted(int p, int passes) {
	int n = Bits.c; int hits = 0;
	for (int i = 0; i < passes; ++i) {
		if (p == Bits.b) { hits += 1; }
		if (Bits.c != p) { hits += 1; }
		if (p < n) { hits += 1; }
		if (n >= Bits.c) { hits += 1; }
		if (Bits.a > p) { hits += 100; }
	}
	return hits;
}
int counted_var(int p, int passes) {
	var held = Bits.b; int hits = 0;
	for (int i = 0; i < passes; ++i) { if (p == held) { hits += 1; } if (held < p) { hits += 100; } }
	return hits;
}
against(Bits.b) + " | " + as_values(Bits.b) + " | " + local() + " | " + to_string(counted(Bits.b, 300)) + " " + to_string(counted_var(Bits.b, 300));
)JAI",
			    "ttfffftt tftttfft | truefalsetruetruetruefalsetrue truetruetruetruetruetrue | int eq ne lt le var varle case | 1200 300",
			    "compare");
		});
		test("a_literal_and_a_made_text_are_their_parameters_type_as_they_stand", [this]() {
			all(R"JAI(// a scalar that carries no stamp (a literal where a call's head reads it, a text a concatenation made, a result of one) is its
// parameter's or its return's type as it stands: the slot holds its declared type, at a call site that has run many times too
class Box {
	string ms(string p, int at) { if (at < 299) { return ""; } var n = 5; try { p = n; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
}
string fi(int p, int at) { if (at < 299) { return ""; } var s = "text"; try { p = s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string ff(float p, int at) { if (at < 299) { return ""; } var s = "text"; try { p += s; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string fs(string p, int at) { if (at < 299) { return ""; } var n = 5; try { p = n; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
void bump(var& x) { x = "swapped"; }
string fr(int p, int at) { if (at < 299) { return ""; } try { bump(p); return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string cat(string a, string b) { switch (0) { default: return a + b; } }
string fauto(int at) { if (at < 299) { return ""; } auto r = cat("a", "b"); var n = 5; try { r = n; return "took " + reflect::type_of(r); } catch (e) { return to_string(e); } }
string run() {
	string s = "abc"; Box b = Box(); int k = 2;
	string r1 = ""; string r2 = ""; string r3 = ""; string r4 = ""; string r5 = ""; string r6 = ""; string r7 = "";
	for (int i = 0; i < 300; ++i) {
		r1 = fi(7, i);
		r2 = ff(2.5, i);
		r3 = fs(s + "d", i);
		r4 = b.ms(s + "e", i);
		r5 = fr(9, i);
		r6 = fauto(i);
		r7 = fi(k + 7 * (i & 1), i);
	}
	return r1 + " | " + r2 + " | " + r3 + " | " + r4 + " | " + r5 + " | " + r6 + " | " + r7;
}
run();
)JAI",
			    "Cannot assign string to 'p' (declared int) | Cannot apply '+=' to float and string | Cannot assign int to 'p' (declared string) | Cannot assign int to "
			    "'p' (declared string) | Cannot assign string to 'x' (declared int&) | Cannot assign int to 'r' (declared string) | Cannot assign string to 'p' "
			    "(declared int)",
			    "unstamped");
		});
		test("an_auto_bound_from_a_var_is_a_var_and_stays_dynamic", [this]() {
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
// an auto takes what its initializer or its argument is: from a var it is a var and stays dynamic; from a typed value it holds that type
string f(auto p) { try { p = "text"; return "took " + reflect::type_of(p); } catch (e) { return to_string(e); } }
string locals() {
	var b = 5; auto c = b; c = "hello";
	string out = "took " + reflect::type_of(c) + " " + c;
	int n = 5; auto d = n; var s = "hello";
	try { d = s; out += "; took " + reflect::type_of(d); } catch (e) { out += "; " + to_string(e); }
	var held = Bits.b; auto k = held;
	out += "; " + reflect::type_of(k);
	k = "hello";
	return out + " took " + reflect::type_of(k);
}
string calls() { var v = 5; return f(v) + "; " + f(5); }
calls() + " | " + locals();
)JAI",
			    "took string; Cannot assign string to 'p' (declared int) | took string hello; Cannot assign string to 'd' (declared int); Bits took string",
			    "autos");
		});
		test("an_auto_parameter_bound_from_a_value_a_counted_loop_computes_holds_its_type", [this]() {
			// the argument a block computes in place of its call (register O103: fuzz seed 4400058), at the top level and in a function
			all(R"JAI(string log = "";
void f(auto p) { try { p = "text"; log += "took " + p + ";"; } catch (e) { log += to_string(e) + ";"; } }
void g(auto p, auto q) { try { q = "text"; log += "took " + q + ";"; } catch (e) { log += to_string(e) + ";"; } }
for (int i = 0; i < 2; i++) { f(i - 1); }
function run() { for (int i = 0; i < 2; i++) { f(i * 2); g(i, i + 0.5); } }
run();
log;
)JAI",
			    "Cannot assign string to 'p' (declared int);Cannot assign string to 'p' (declared int);Cannot assign string to 'p' (declared int);"
			    "Cannot assign string to 'q' (declared float);Cannot assign string to 'p' (declared int);Cannot assign string to 'q' (declared float);",
			    "computed arguments");
		});
		test("an_operand_under_another_stamp_enters_at_its_head_and_takes_its_parameters_type", [this]() {
			// one program with its operands spelled plain (an int, a float, a string) and again under other stamps (an enum's value, a var's, a
			// program name's): the same text
			const std::string program = R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
class Node { int v = 0; }
class Box {
	int n = 0;
	string seen = "";
	int take(shared_ptr<Node> x, int k) { switch (n) { default: seen = reflect::type_of(k); return k; } }
	string kept(shared_ptr<Node> x, int k) { switch (n) { default: { var s = "text"; try { k = s; return "took"; } catch (e) { return to_string(e); } } } }
	string pick(shared_ptr<Node> x, int k) { switch (n) { default: return "int " + reflect::type_of(k); } }
	string pick(shared_ptr<Node> x, float k) { switch (n) { default: return "float " + reflect::type_of(k); } }
	string pick(shared_ptr<Node> x, Bits k) { switch (n) { default: return "Bits " + reflect::type_of(k); } }
	string sibling(shared_ptr<Node> x, @ENUM@ e, @VAR@ v) {
		int a = 0; int c = 0; string k = ""; string sa = ""; string sc = "";
		for (int i = 0; i < 300; ++i) { shared_ptr<Node> o = x; a = take(o, e); sa = seen; c = take(o, v); sc = seen; k = kept(o, v); }
		return to_string(a) + sa + "/" + to_string(c) + sc + "/" + k;
	}
}
string noted = "";
int ftake(shared_ptr<Node> x, int k) { switch (k) { default: noted = reflect::type_of(k); return k; } }
float fwide(shared_ptr<Node> x, float k) { switch (x.v) { default: noted = reflect::type_of(k); return k; } }
int both(shared_ptr<Node> x, int& into, int k) { switch (k) { default: into += k; noted = reflect::type_of(k) + reflect::type_of(into); return k; } }
string fkept(shared_ptr<Node> x, string k) { switch (x.v) { default: { var n = 5; try { k = n; return "took"; } catch (e) { return to_string(e); } } } }
@ENUM@ G = @FOUR@;
@VAR@ GV = 7;
// each loop no block takes (a handle declared in its body), each call its own statement: the heads read their operands where they stand
string methods() {
	shared_ptr<Node> x = make_shared<Node>(); shared_ptr<Box> b = make_shared<Box>(); @ENUM@ d = @TWO@; @VAR@ v = 3; @VAR_FLOAT@ f = 1.5;
	int r1 = 0; int r2 = 0; int r3 = 0; int r4 = 0; string s1 = ""; string s2 = ""; string s3 = ""; string s4 = ""; string k = "";
	for (int i = 0; i < 300; ++i) {
		shared_ptr<Node> o = x;
		r1 = b.take(o, d); s1 = b.seen;
		r2 = b.take(o, v); s2 = b.seen;
		r3 = b.take(o, G); s3 = b.seen;
		r4 = b.take(o, GV); s4 = b.seen;
		k = b.kept(o, v);
	}
	string p1 = ""; string p2 = ""; string p4 = "";
	for (int i = 0; i < 300; ++i) { shared_ptr<Node> o = x; p1 = b.pick(o, v); p2 = b.pick(o, f); p4 = b.pick(o, 2); }
	return to_string(r1) + s1 + " " + to_string(r2) + s2 + " " + to_string(r3) + s3 + " " + to_string(r4) + s4 + " " + k + " | " + p1 + ", " + p2 + ", " + p4 + " | " + b.sibling(x, d, v);
}
string functions() {
	shared_ptr<Node> x = make_shared<Node>(); @ENUM@ d = @TWO@; @VAR@ v = 3; @VAR_STRING@ s = "s"; @VAR_FLOAT@ w = 2.5;
	int r1 = 0; int r2 = 0; int r3 = 0; int r4 = 0; string s1 = ""; string s2 = ""; string s3 = ""; string s4 = "";
	for (int i = 0; i < 300; ++i) {
		shared_ptr<Node> o = x;
		r1 = ftake(o, d); s1 = noted;
		r2 = ftake(o, v); s2 = noted;
		r3 = ftake(o, G); s3 = noted;
		r4 = ftake(o, GV); s4 = noted;
	}
	float wide = 0.0; string sw = ""; string k1 = ""; string k2 = "";
	for (int i = 0; i < 300; ++i) { shared_ptr<Node> o = x; wide = fwide(o, w); sw = noted; k1 = fkept(o, s); k2 = fkept(o, "lit"); }
	int acc = 0; int b1 = 0; int b2 = 0; string sb = "";
	for (int i = 0; i < 300; ++i) { shared_ptr<Node> o = x; b1 = both(o, acc, d); b2 = both(o, acc, v); sb = noted; }
	return to_string(r1) + s1 + " " + to_string(r2) + s2 + " " + to_string(r3) + s3 + " " + to_string(r4) + s4 + " | " + to_string(wide) + sw + " " + k1 + " " + k2 +
	       " | " + to_string(b1) + " " + to_string(b2) + " " + to_string(acc) + " " + sb;
}
methods() + " || " + functions();
)JAI";
			auto spelled = [&](std::initializer_list<std::pair<const char*, const char*>> words) {
				std::string text = program;
				for (const auto& [mark, word] : words) { for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark)) { text.replace(at, std::string(mark).size(), word); } }
				return text;
			};
			const std::string expected =
			    "2int 3int 4int 7int Cannot assign string to 'k' (declared int) | int int, float float, int int | 2int/3int/Cannot assign string to 'k' (declared int) "
			    "|| 2int 3int 4int 7int | 2.5float Cannot assign int to 'k' (declared string) Cannot assign int to 'k' (declared string) | 2 3 1500 intint";
			all(spelled({{"@ENUM@", "int"}, {"@VAR_FLOAT@", "float"}, {"@VAR_STRING@", "string"}, {"@VAR@", "int"}, {"@TWO@", "2"}, {"@FOUR@", "4"}}), expected, "plain operands");
			all(spelled({{"@ENUM@", "Bits"}, {"@VAR_FLOAT@", "var"}, {"@VAR_STRING@", "var"}, {"@VAR@", "var"}, {"@TWO@", "Bits.b"}, {"@FOUR@", "Bits.c"}}), expected, "operands under other stamps");
		});
		test("a_class_parameter_holds_its_declared_class_whatever_class_its_argument_is", [this]() {
			// a subclass's value bound to a parameter declared its base keeps its class (no slicing) and the slot is the base's, as a
			// declaration's is: a Base and another subclass are assigned over it, anything else is refused with the declaration's text, on
			// every call form; the caller's own slot stays declared its class
			const std::string slot = "Derived/Derived Base Other | Cannot assign Apart to 'p' (declared Base)";
			all(R"JAI(class Base { int held = 1; Base() {} string who() { return "Base"; } }
class Derived : Base { Derived() {} string who() override { return "Derived"; } }
class Other : Base { Other() {} string who() override { return "Other"; } }
class Apart { Apart() {} }
// what a slot declared Base does once it holds a Derived: the object keeps its class, a Base and an Other are assigned over it, and an
// Apart (out of a var, so the line loads) is refused; `local` is the text a declaration's slot gives
string slot(Base p) {
	string out = reflect::type_of(p) + "/" + p.who();
	try { p = Base(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	try { p = Other(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	try { var x = Apart(); p = x; out += " took an Apart"; } catch (e) { out += " | " + to_string(e); }
	return out;
}
string local() {
	Derived d; Base p = d;
	string out = reflect::type_of(p) + "/" + p.who();
	try { p = Base(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	try { p = Other(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	try { var x = Apart(); p = x; out += " took an Apart"; } catch (e) { out += " | " + to_string(e); }
	return out;
}
class Host {
	string made = "";
	Host() {}
	Host(Base p, int tag) { made = reflect::type_of(p) + "/" + p.who(); try { p = Base(); made += " " + p.who(); } catch (e) { made += " [" + to_string(e) + "]"; } }
	string method(Base p) { string out = reflect::type_of(p) + "/" + p.who(); try { p = Base(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; } return out; }
	static string shared(Base p) { string out = reflect::type_of(p) + "/" + p.who(); try { p = Other(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; } return out; }
}
string defaulted(Base p = Derived()) { string out = reflect::type_of(p) + "/" + p.who(); try { p = Base(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; } return out; }
string two(Base p, Base q) { string out = p.who() + "," + q.who(); try { p = Base(); q = Other(); out += " " + p.who() + "," + q.who(); } catch (e) { out += " [" + to_string(e) + "]"; } return out; }
string small(Base p) { p = Base(); return p.who(); }
string reads(Base p) { return reflect::type_of(p) + "/" + p.who(); }
string grafted() {
	Derived d; string out = "";
	try { for (int i = 0; i < 3; ++i) { out = small(d) + " " + small(Derived()) + " " + reads(d); } } catch (e) { out = "[" + to_string(e) + "]"; }
	return out;
}
string forms() {
	Derived d; var vd = Derived(); Host h; array<Derived> ds = [Derived(), Derived()]; Other o;
	var lam = [](Base p) { string out = reflect::type_of(p) + "/" + p.who(); try { p = Base(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; } return out; };
	function<string(Base)> fv = slot;
	string seen = "";
	ds.for_each([&](Base p) { try { p = Base(); seen += p.who(); } catch (e) { seen += "[" + to_string(e) + "]"; } });
	string out = "local " + slot(d) + ";temporary " + slot(Derived()) + ";var " + slot(vd) + ";element " + slot(ds[1]) + ";method " + h.method(d) + ";static " + Host::shared(d) +
	             ";constructor " + Host(d, 1).made + ";lambda " + lam(d) + ";function value " + fv(d) + ";default " + defaulted() + ";two " + two(d, o) + ";callback " + seen;
	// the caller's own slot is as it was: a Derived, declared Derived
	string kept = reflect::type_of(d) + "/" + d.who();
	try { var b = Base(); d = b; kept += " took a Base"; } catch (e) { kept += " | " + to_string(e); }
	return out + ";caller " + kept;
}
// a by-value parameter is its own copy, whichever class it was bound from
string copies() { Derived d; return to_string(bump(d)) + "," + to_string(d.held); }
int bump(Base p) { p.held += 41; return p.held; }
"declaration " + local() + ";" + forms() + ";graft " + grafted() + ";copy " + copies();
)JAI",
			    "declaration " + slot + ";local " + slot + ";temporary " + slot + ";var " + slot + ";element " + slot + ";method Derived/Derived Base;static Derived/Derived Other;"
			    "constructor Derived/Derived Base;lambda Derived/Derived Base;function value " + slot + ";default Derived/Derived Base;two Derived,Other Base,Other;callback BaseBase;"
			    "caller Derived/Derived | Cannot assign Base to 'd' (declared Derived);graft Base Base Derived/Derived;copy 42,1", "class parameters");
			// one parameter assigned over another: each is its own object, and the one assigned takes the other's class
			all(R"JAI(class Base { int held = 1; Base() {} string who() { return "Base"; } }
class Derived : Base { int extra = 7; Derived() {} string who() override { return "Derived"; } }
class Other : Base { Other() {} string who() override { return "Other"; } }
string between(Base p, Base q) {
	string out = p.who() + "," + q.who();
	p = q;
	p.held = 50;
	out += " " + p.who() + to_string(p.held) + "," + q.who() + to_string(q.held);
	q = p;
	q.held = 60;
	return out + " " + p.who() + to_string(p.held) + "," + q.who() + to_string(q.held);
}
string hot() { Derived d; Other o; string last = ""; for (int i = 0; i < 200; ++i) { last = between(d, o); } return last + " " + d.who() + to_string(d.held) + to_string(d.extra); }
Derived d; Other o; Base b;
between(d, o) + ";" + between(d, b) + ";" + between(b, d) + ";" + hot() + ";" + d.who() + to_string(d.held) + " " + o.who() + to_string(o.held) + " " + b.who() + to_string(b.held);
)JAI", "Derived,Other Other50,Other1 Other50,Other60;Derived,Base Base50,Base1 Base50,Base60;Base,Derived Derived50,Derived1 Derived50,Derived60;"
			    "Derived,Other Other50,Other1 Other50,Other60 Derived17;Derived1 Other1 Base1", "class parameters assigned over each other");
		});
		test("a_class_return_gives_its_receiver_the_declared_class", [this]() {
			// the result of a function declared to return Base is a Base's slot in its receiver whatever object it holds, a copy out of a
			// handle included: an auto bound from it takes a Base and another subclass, and refuses another class with its own name's text
			all(R"JAI(class Base { int held = 1; Base() {} string who() { return "Base"; } }
class Derived : Base { Derived() {} string who() override { return "Derived"; } }
class Other : Base { Other() {} string who() override { return "Other"; } }
class Apart { Apart() {} }
Base from_local() { Derived d; return d; }
Base from_temporary() { return Derived(); }
Base from_var() { var v = Derived(); return v; }
Base from_parameter(Base p) { return p; }
Base from_conditional(bool which) { Derived d; Other o; return which ? d : o; }
Base from_handle(shared_ptr<Derived> h) { return h; }
Base from_var_handle(var v) { return v; }
class Maker { Maker() {} Derived kept; shared_ptr<Derived> held = make_shared<Derived>(); Base method() { Derived d; return d; } static Base shared() { return Derived(); } Base field() { return kept; } Base handle() { return held; } }
// the receiver of a call declared to return Base: the object keeps its class and the slot is a Base's
string taken() {
	string out = "";
	Maker m; Derived d;
	auto a = from_local(); out += reflect::type_of(a) + "/" + a.who(); try { a = Base(); out += " " + a.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto b = from_temporary(); out += ";" + b.who(); try { b = Other(); out += " " + b.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto c = from_var(); out += ";" + c.who(); try { c = Base(); out += " " + c.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto p = from_parameter(d); out += ";" + p.who(); try { p = Base(); out += " " + p.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto q = from_conditional(true); out += ";" + q.who(); try { q = Base(); out += " " + q.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto s = m.method(); out += ";" + s.who(); try { s = Base(); out += " " + s.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto t = Maker::shared(); out += ";" + t.who(); try { t = Base(); out += " " + t.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto u = m.field(); out += ";" + u.who(); try { u = Base(); out += " " + u.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	shared_ptr<Derived> th = make_shared<Derived>(); var vh = make_shared<Derived>();
	auto fh = from_handle(th); out += ";" + fh.who(); try { fh = Base(); out += " " + fh.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto fv = from_var_handle(vh); out += ";" + fv.who(); try { fv = Other(); out += " " + fv.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	auto fm = m.handle(); out += ";" + fm.who(); try { fm = Base(); out += " " + fm.who(); } catch (e) { out += " [" + to_string(e) + "]"; }
	out += ";" + th.who() + vh.who();
	auto w = from_local(); try { var x = Apart(); w = x; out += ";took an Apart"; } catch (e) { out += ";" + to_string(e); }
	Base typed = from_local(); try { typed = Other(); out += ";" + typed.who(); } catch (e) { out += ";[" + to_string(e) + "]"; }
	return out;
}
string looped() {
	string out = "";
	for (int i = 0; i < 3; ++i) { auto r = from_local(); try { r = Base(); out += r.who(); } catch (e) { out += "[" + to_string(e) + "]"; } }
	return out;
}
taken() + ";loop " + looped();
)JAI",
			    "Derived/Derived Base;Derived Other;Derived Base;Derived Base;Derived Base;Derived Base;Derived Base;Derived Base;Derived Base;Derived Other;Derived Base;"
			    "DerivedDerived;Cannot assign Apart to 'w' (declared Base);Other;"
			    "loop BaseBaseBase", "class returns");
		});
		// a T& row that declines leaves the call to the general binding, which judges every argument as it was given: a container or a handle of another
		// kind raises where the callee reads it, not where another argument was refused, and a caller's own T& keeps its type
		test("a_reference_bound_ahead_of_a_parameter_that_declines_is_judged_as_it_was_given", [this]() {
			all(R"JAI(class C { float w = 0.0; C(float a) { w = a; } }
class O { int z = 0; }
class K { int n = 0; K(int v) { n = v; } }
array<var> maps = [{"a": 1}]; array<var> lists = [[7, 8]]; array<var> ints = [2]; array<var> floats = [2.5]; array<var> others = [O()];
int seen = 0; string log = "";
string got(function<void(int)> f) { seen = 0; string first = ""; for (int i = 0; i < 500; ++i) { try { f(0); } catch (e) { if (first == "") { first = `${e}`; } } } return `${seen} ${first}\n`; }
void handle(shared_ptr<C>& k0, const float& k1) { seen += 1; }
void handle_const(const shared_ptr<C>& k0, const float& k1) { seen += 1; }
void list(array<int>& k0, const float& k1) { seen += 1; }
void list_const(const array<int>& k0, const float& k1) { seen += 1; }
void looped(const array<int>& k0, const float& k1) { for (int q = 0; q < 2; ++q) { seen += 1; } }
void second(const array<int>& k0, const float& k1, const array<int>& k2) { seen += k2.size(); }
void third(const array<int>& k0, const shared_ptr<C>& k1, const K& k2) { seen += k2.n; }
void reads(const array<int>& k0, const float& k1) { seen += k0.size(); }
class H { int n = 0; void take(const array<int>& k0, const float& k1) { n += 1; seen = n; } H() { } H(const array<int>& k0, const float& k1) { seen += 1; } }
H h; array<int>& result(int i) { return maps[i]; }
void f0(int i) { handle(maps[i], ints[i]); }
void f1(int i) { handle(maps[i], others[i]); }
void f2(int i) { handle_const(maps[i], ints[i]); }
void f3(int i) { handle_const(maps[i], others[i]); }
void f4(int i) { list(maps[i], ints[i]); }
void f5(int i) { list(maps[i], others[i]); }
void f6(int i) { list_const(maps[i], ints[i]); }
void f7(int i) { list_const(maps[i], others[i]); }
void f8(int i) { looped(maps[i], ints[i]); }
void f9(int i) { looped(maps[i], others[i]); }
void f10(int i) { second(maps[i], ints[i], lists[i]); }
void f11(int i) { second(maps[i], others[i], lists[i]); }
void f12(int i) { third(maps[i], lists[i], ints[i]); }
void f13(int i) { third(maps[i], maps[i], others[i]); }
void f14(int i) { reads(maps[i], ints[i]); }
void f15(int i) { reads(lists[i], ints[i]); }
void f16(int i) { reads(maps[i], floats[i]); }
void f17(int i) { h.take(maps[i], ints[i]); }
void f18(int i) { H made(maps[i], ints[i]); }
void f19(int i) { list_const(result(i), ints[i]); }
void f20(int i) { array<int>& own = maps[i]; list_const(own, ints[i]); }
void f21(int i) { array<int>& own = maps[i]; list_const(i == 0 ? own : own, ints[i]); }
log = got(f0) + got(f1) + got(f2) + got(f3) + got(f4) + got(f5) + got(f6) + got(f7) + got(f8) + got(f9) + got(f10) + got(f11) + got(f12) + got(f13) + got(f14) + got(f15) + got(f16) + got(f17) + got(f18) + got(f19) + got(f20) + got(f21);
log;)JAI",
			    "500 \n"
			    "0 Cannot pass O to parameter 'k1' of 'handle' (declared float&)\n"
			    "500 \n"
			    "0 Cannot pass O to parameter 'k1' of 'handle_const' (declared float&)\n"
			    "500 \n"
			    "0 Cannot pass O to parameter 'k1' of 'list' (declared float&)\n"
			    "500 \n"
			    "0 Cannot pass O to parameter 'k1' of 'list_const' (declared float&)\n"
			    "1000 \n"
			    "0 Cannot pass O to parameter 'k1' of 'looped' (declared float&)\n"
			    "1000 \n"
			    "0 Cannot pass O to parameter 'k1' of 'second' (declared float&)\n"
			    "1000 \n"
			    "0 Cannot pass O to parameter 'k2' of 'third' (declared K&)\n"
			    "0 Reference to an 'array<int>' now names a 'map'\n"
			    "1000 \n"
			    "0 Reference to an 'array<int>' now names a 'map'\n"
			    "500 \n"
			    "500 \n"
			    "500 \n"
			    "0 Reference to an 'array<int>' now names a 'map'\n"
			    "0 Reference to an 'array<int>' now names a 'map'\n",
			    "ahead of a decline");
		});

		// the program's operators take no T& of a class, so each site gives its operand's value: the binding a method's site has judges it on every call
		test("an_operators_operand_of_another_kind_raises_where_the_operator_reads_it_as_a_methods_argument_does", [this]() {
			all(R"JAI(class S { array<int> xs = [4]; int n = 0;
	int operator[](const array<int>& k0) { xs = k0; return n; } int m(const array<int>& k0) { xs = k0; return n; } int operator+(const array<int>& k0) { n = k0.size(); return n; } }
class R { int n = 0; int operator[](const map<string, int>& k0) { n = k0.size(); return n; } int m(const map<string, int>& k0) { n = k0.size(); return n; } }
array<var> given = [[1, 2], {"a": 1, "b": 2}]; S s; R r;
var made(int i) { return given[i]; }
string got(function<void(int)> f, int right) { int ran = 0; string first = ""; for (int i = 0; i < 80; ++i) { try { f(i < 40 ? right : 1 - right); ran += 1; } catch (e) { if (first == "") { first = `${e} at ${i}`; } } } return `${ran} ${first}\n`; }
got([](int i) { s.m(given[i]); }, 0) + got([](int i) { s[given[i]]; }, 0) + got([](int i) { s[made(i)]; }, 0) + got([](int i) { s + made(i); }, 0)
	+ got([](int i) { r.m(given[i]); }, 1) + got([](int i) { r[given[i]]; }, 1) + got([](int i) { r[made(i)]; }, 1);)JAI",
			    "40 Reference to an 'array<int>' now names a 'map' at 40\n"
			    "40 Reference to an 'array<int>' now names a 'map' at 40\n"
			    "40 Reference to an 'array<int>' now names a 'map' at 40\n"
			    "40 Reference to an 'array<int>' now names a 'map' at 40\n"
			    "40 Reference to a 'map<string,int>' now names an 'array' at 40\n"
			    "40 Reference to a 'map<string,int>' now names an 'array' at 40\n"
			    "40 Reference to a 'map<string,int>' now names an 'array' at 40\n",
			    "an operator beside a method");
		});

		test("a_reference_a_constructor_bound_ahead_of_a_by_value_parameter_that_declines_is_judged_as_it_was_given", [this]() {
			all(R"JAI(class C { float w = 0.0; C(float a) { w = a; } }
class O { int z = 0; }
array<var> handles = []; array<var> lists = []; array<var> ints = []; array<var> off = [];
for (int i = 0; i < 64; ++i) { if (i < 40) { handles.push(make_shared<C>(1.0)); lists.push([i]); ints.push(i); off.push([i]); } else { handles.push({"a": i}); lists.push(2.5); ints.push(O()); off.push({"b": i}); } }
int seen = 0; string log = "";
class A { A() { } A(shared_ptr<C>& k0, array<int> k1) { k0.w += 1.0; seen += 1; } }
class B { B() { } B(const shared_ptr<C>& k0, int k1) { seen += 1; } }
class D { D() { } D(const array<int>& k0, float k1) { for (int q = 0; q < 2; ++q) { seen += 1; } } }
class E { E() { } E(const shared_ptr<C>& k0, const array<int>& k1, int k2) { seen += 1; } }
class F { F() { } F(const shared_ptr<C>& k0, int k1, const array<int>& k2) { seen += 1; } }
class G { G() { } G(int k0, const shared_ptr<C>& k1) { seen += 1; } }
class H { H() { } H(const shared_ptr<C>& k0, float k1) { seen += 1; } }
A a; B b; D d; E e; F f; G g; H h;
void f0(int i) { a = A(handles[i], lists[i]); }
void f1(int i) { b = B(handles[i], ints[i]); }
void f2(int i) { d = D(off[i], ints[i]); }
void f3(int i) { e = E(handles[i], off[i], ints[i]); }
void f4(int i) { f = F(handles[i], ints[i], off[i]); }
void f5(int i) { g = G(ints[i], handles[i]); }
void f6(int i) { h = H(handles[i], i); }
void f7(int i) { shared_ptr<C>& own = handles[i]; b = B(own, ints[i]); }
string got(function<void(int)> one) { seen = 0; string raised = ""; for (int i = 0; i < 64; ++i) { try { one(i); } catch (x) { if (!raised.contains(`${x}`)) { raised += `${x} at ${i}; `; } } } return `${seen} ${raised}\n`; }
log = got(f0) + got(f1) + got(f2) + got(f3) + got(f4) + got(f5) + got(f6) + got(f7);
log;)JAI",
			    "40 Cannot pass float to parameter 'k1' of 'A' (declared array<int>) at 40; \n"
			    "40 Cannot pass O to parameter 'k1' of 'B' (declared int) at 40; \n"
			    "80 Cannot pass O to parameter 'k1' of 'D' (declared float) at 40; \n"
			    "40 Cannot pass O to parameter 'k2' of 'E' (declared int) at 40; \n"
			    "40 Cannot pass O to parameter 'k1' of 'F' (declared int) at 40; \n"
			    "40 Cannot pass O to parameter 'k0' of 'G' (declared int) at 40; \n"
			    "64 \n"
			    "40 Reference to a 'shared_ptr<C>' now names a 'map' at 40; \n",
			    "a constructor's, once its rows are warm");
		});

		test("a_fused_return_of_a_slot_the_frame_pins_is_held_as_its_declared_type", [this]() {
			// `return n;` of a local or a by-value parameter declared the function's own int, float or bool return type, which no reference
			// and no capture reaches, carries the compiler's mark (load_flag_held) and leaves with no test of its value; a string, a
			// reference, a captured or shared local, a var and a bare field keep the test. Every result is its declared type in its receiver
			const std::string script = R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
class Box {
	int n = 7;
	int field() { return n; }
	int local() { int r = n + 1; return r; }
	int parameter(int p) { return p; }
}
int own_local() { int r = 5; return r; }
int own_parameter(int p) { return p; }
float own_float(float f) { return f; }
bool own_bool(bool b) { return b; }
string own_string(string s) { return s; }
int by_reference(int& r) { return r; }
int by_const_reference(const int& r) { return r; }
int shared_by_a_lambda() { int n = 3; var bump = [&]() { n += 1; }; bump(); return n; }
int a_lambdas_capture(int k) { var get = [k]() -> int { return k; }; return get(); }
int var_local() { var v = 5; return v; }
int auto_local() { auto a = 5; return a; }
int stored_from_a_var(int p) { var s = 9; p = s; return p; }
int in_a_branch(int p) { if (p > 0) { int q = p * 2; return q; } return p; }
int after_a_loop(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return s; }
int in_a_case(int x) { switch (x) { case 1: { int n = 5; return n; } default: return x; } }
float widened(int p) { return p; }
string results() {
	Box box; var five = 5; Bits flag = Bits.b; int slot = 6; var text = "text";
	string out = "";
	auto a = own_local(); out += reflect::type_of(a) + ":" + to_string(a);
	auto b = own_parameter(five); out += " " + reflect::type_of(b) + ":" + to_string(b);
	auto c = own_parameter(flag); out += " " + reflect::type_of(c) + ":" + to_string(c);
	auto d = own_float(2.5); out += " " + reflect::type_of(d) + ":" + to_string(d);
	auto e = own_bool(true); out += " " + reflect::type_of(e) + ":" + to_string(e);
	auto f = own_string(text); out += " " + reflect::type_of(f) + ":" + f;
	auto g = by_reference(five); out += " " + reflect::type_of(g) + ":" + to_string(g);
	auto h = by_const_reference(flag); out += " " + reflect::type_of(h) + ":" + to_string(h);
	auto i = shared_by_a_lambda(); out += " " + reflect::type_of(i) + ":" + to_string(i);
	auto j = a_lambdas_capture(8); out += " " + reflect::type_of(j) + ":" + to_string(j);
	auto k = var_local(); out += " " + reflect::type_of(k) + ":" + to_string(k);
	auto l = auto_local(); out += " " + reflect::type_of(l) + ":" + to_string(l);
	auto m = stored_from_a_var(1); out += " " + reflect::type_of(m) + ":" + to_string(m);
	auto n = in_a_branch(4) + in_a_branch(-4); out += " " + to_string(n);
	auto o = after_a_loop(5); out += " " + to_string(o);
	auto p = in_a_case(1) + in_a_case(3); out += " " + to_string(p);
	auto q = widened(slot); out += " " + reflect::type_of(q) + ":" + to_string(q);
	auto r = box.field() + box.local() + box.parameter(five); out += " " + to_string(r);
	// each receiver is a slot of the declared return type: a string out of a var is refused
	string refused = "";
	try { b = text; refused += "b"; } catch (x) { refused += "."; }
	try { c = text; refused += "c"; } catch (x) { refused += "."; }
	try { g = text; refused += "g"; } catch (x) { refused += "."; }
	try { h = text; refused += "h"; } catch (x) { refused += "."; }
	try { m = text; refused += "m"; } catch (x) { refused += "."; }
	return out + " | " + refused;
}
string hot() {
	Box box; int s = 0; var five = 5; Bits flag = Bits.c;
	for (int i = 0; i < 300; ++i) { s += own_local() + own_parameter(i) + own_parameter(five) + own_parameter(flag) + box.local() + box.parameter(i) + in_a_branch(i) + by_reference(five); }
	auto last = own_parameter(flag);
	return to_string(s) + " " + reflect::type_of(last);
}
results() + " || " + hot();
)JAI";
			all(script, "int:5 int:5 int:2 float:2.5 bool:true string:text int:5 int:2 int:4 int:8 int:5 int:5 int:9 4 10 8 float:6.0 20 | ..... || 187500 int", "held returns");
		});
	}
};

}
using declared_bind_tests = jai::foundry::tests::declared_bind_tests;
FOUNDRY_REGISTER(declared_bind_tests)
