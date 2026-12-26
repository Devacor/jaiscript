// A compound assignment over a builtin scalar runs in place for every builtin operator, whatever names its target: a member body's bare
// field, a program-scope name, a local. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm
// again with a row declined every nth time where the build carries the lever, and asks the vm's counters which rows wrote the updates.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <cctype>
#include <cstdlib>
#include <jaiscript/vm/opcode.hpp>
#include <functional>
#include <iterator>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class compound_rows_tests : public suite {
public:
	compound_rows_tests() : suite("Compound Rows") {}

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
		const std::string oracle = run(which::interp, script);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, script, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// `kind(v)`: reflect::type_of, whether a declaration of the enum's type takes it, its text
	static constexpr const char* k_enum_prelude = R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
string kind(var v) {
	string decl = "int";
	try { Bits r = v; decl = "Bits"; } catch (e) { decl = "int"; }
	return reflect::type_of(v) + "/" + decl + "/" + to_string(v);
}
)JAI";

	// every compound operator and every step over a place, each from Bits.b: the place after the statement, then a consumed one's value
	// beside the place (a postfix step's value is the value as it was, the enum's)
	static std::string enum_rows(const std::string& place, const std::string& out = "out") {
		auto over = [&](std::string form) {
			for (size_t at = form.find('@'); at != std::string::npos; at = form.find('@', at + place.size())) { form.replace(at, 1, place); }
			return form;
		};
		std::string rows;
		for (const char* statement : { "@ += 2", "@ -= 1", "@ *= 2", "@ /= 1", "@ %= 4", "@ &= 3", "@ |= 4", "@ ^= 1", "@ <<= 1", "@ >>= 1", "++@", "@++", "--@", "@--" }) {
			rows += "\t" + place + " = Bits.b; " + over(statement) + "; " + out + " += \" \" + kind(" + place + ");\n";
		}
		for (const char* consumed : { "++@", "@++", "--@", "@--", "(@ += 2)", "(@ |= 4)" }) {
			rows += "\t" + place + " = Bits.b; { var y = " + over(consumed) + "; " + out + " += \" \" + kind(y) + \",\" + kind(" + place + "); }\n";
		}
		return rows;
	}
	static constexpr const char* k_enum_rows_ruled =
		" int/int/4 int/int/1 int/int/4 int/int/2 int/int/2 int/int/2 int/int/6 int/int/3 int/int/4 int/int/1 int/int/3 int/int/3 int/int/1 int/int/1"
		" int/int/3,int/int/3 Bits/Bits/b,int/int/3 int/int/1,int/int/1 Bits/Bits/b,int/int/1 int/int/4,int/int/4 int/int/6,int/int/6";

	static std::string enum_table_script() {
		const std::string open = " string out = \"\";\n", close = "\treturn out; }\n";
		std::string s = k_enum_prelude;
		s += "string local() { var h = Bits.b;" + open + enum_rows("h") + close;
		s += "var G = Bits.b;\nstring global() {" + open + enum_rows("G") + close;
		s += "string qualified() {" + open + enum_rows("::G") + close;
		s += "namespace cfg { var mode = Bits.b; }\nstring spaced() {" + open + enum_rows("cfg::mode") + close;
		s += "class Holder {\n\tvar f = Bits.b; static var shared = Bits.b;\n\tstring bare() {" + open + enum_rows("f") + close +
		     "\tstring own() {" + open + enum_rows("this.f") + close + "}\n";
		s += "string statics() {" + open + enum_rows("Holder::shared") + close;
		s += "string member() { Holder o;" + open + enum_rows("o.f") + close;
		s += "string handle() { shared_ptr<Holder> p = make_shared<Holder>();" + open + enum_rows("p.f") + close;
		s += "string element() { array<var> a = [Bits.b, Bits.b]; int i = 1;" + open + enum_rows("a[0]") + enum_rows("a[i]") + close;
		s += "string entry() { map<string, var> m = {\"k\": Bits.b};" + open + enum_rows("m[\"k\"]") + close;
		s += "string reference() { var h = Bits.b; var& r = h;" + open + enum_rows("r") + "\treturn out + \" \" + kind(h); }\n";
		s += "string parameter(var p) {" + open + enum_rows("p") + close;
		s += "string by_reference(var& x) {" + open + enum_rows("x") + close;
		s += "string captured() { var h = Bits.b;" + open + "\tvar go = [&]() {\n" + enum_rows("h") + "\treturn 0; };\n\tgo();\n\treturn out + \" \" + kind(h); }\n";
		s += "string TOP = \"\"; var T = Bits.b;\n" + enum_rows("T", "TOP");
		s += "Holder o; var passed = Bits.b;\n"
		     "\"local\" + local() + \";global\" + global() + \";qualified\" + qualified() + \";namespace\" + spaced() + \";field\" + o.bare() + \";this\" + o.own() +\n"
		     "\t\";Class::static\" + statics() + \";member\" + member() + \";handle\" + handle() + \";element\" + element() +\n"
		     "\t\";entry\" + entry() + \";reference\" + reference() + \";parameter\" + parameter(Bits.b) + \";var&\" + by_reference(passed) + \" \" + kind(passed) +\n"
		     "\t\";capture\" + captured() + \";top\" + TOP;";
		return s;
	}
	static std::string enum_table_ruled() {
		const std::string rows = k_enum_rows_ruled, last = " int/int/6";
		std::string expected;
		for (const char* place : { "local", "global", "qualified", "namespace", "field", "this", "Class::static", "member", "handle" }) { expected += std::string(place) + rows + ";"; }
		return expected + "element" + rows + rows + ";entry" + rows + ";reference" + rows + last + ";parameter" + rows + ";var&" + rows + last + ";capture" + rows + last + ";top" + rows;
	}

	// every compound operator and every step over a declared enum's place the checker did not see, each held to what the place's plain
	// assignment raises: that text, then " =" for a form that raised it and left the place its value (else what the form did). A bare
	// static's compound names it as a variable where its assignment names the class (`other`: every type's static does)
	static constexpr const char* k_declared_enum_forms[] = { "@ += 1", "@ -= 1", "@ *= 2", "@ /= 1", "@ %= 4", "@ &= 3", "@ |= 4", "@ ^= 1", "@ <<= 1", "@ >>= 1",
		"@ += 0", "@ |= 0", "@ |= Bits.a", "++@", "@++", "--@", "@--", "var y = ++@", "var y = @++", "var y = --@", "var y = @--", "var y = (@ += 2)", "var y = (@ |= 0)" };
	static std::string declared_enum_rows(const std::string& place, const std::string& out = "out") {
		std::string rows = "\t{ string plain = \"stored\"; try { " + place + " = " + place + " + 1; } catch (e) { plain = to_string(e); }\n\t" + out + " += plain;\n";
		for (std::string form : k_declared_enum_forms) {
			for (size_t at = form.find('@'); at != std::string::npos; at = form.find('@', at + place.size())) { form.replace(at, 1, place); }
			rows += "\ttry { " + form + "; " + out + " += \" stored:\" + kind(" + place + "); } catch (e) { " + out + " += (to_string(e) == plain && kind(" + place +
			        ") == \"Bits/Bits/b\") ? \" =\" : \" \" + to_string(e) + \":\" + kind(" + place + "); }\n";
		}
		return rows + "\t}\n";
	}
	static std::string declared_enum_ruled(const std::string& label, const std::string& assignment_text, const std::string& after = "", const std::string& other = "") {
		std::string expected = label + ":" + assignment_text;
		for (size_t i = 0; i < std::size(k_declared_enum_forms); ++i) { expected += other.empty() ? " =" : " " + other + ":Bits/Bits/b"; }
		return expected + after;
	}
	// `statement` in a loop of fifty passes inside `name`, which answers the passes that ran, the text raised and the place afterwards
	static std::string declared_enum_loop(const std::string& name, const std::string& parameters, const std::string& setup, const std::string& statement, const std::string& place) {
		return "string " + name + "(" + parameters + ") { " + setup + " int n = 0;\n\ttry { for (int i = 0; i < 50; ++i) { " + statement +
		       "; n += 1; } } catch (e) { return to_string(n) + \" \" + to_string(e) + \" \" + kind(" + place + "); }\n\treturn \"ran \" + kind(" + place + "); }\n";
	}

	// a script the checker refuses on every backend with `text` in its error
	void refused(const std::string& script, const std::string& text, const std::string& label) {
		for (which w : { which::interp, which::vm, which::vm_reference }) {
			const std::string got = run(w, script);
			check_true(got.rfind("throw:", 0) == 0 && got.find(text) != std::string::npos, label + ": " + got);
		}
	}

	void forge_tests() override {
		test("every_builtin_operator_compounds_a_bare_field_in_place", [this]() {
			// the modulo, the bitwise operators and the shifts over int, float and var fields, after typed work in the same body and alone; the
			// handle tests keep the body's spans off the cell tier
			all(R"JAI(class Flags {
	int m = 6; int x = 1000003; int sh = 1; int mask = 255; float f = 7.5; var w = 12; shared_ptr<Flags> link = null; int flips = 0;
	function step(int k) -> int {
		int t = k * 2;
		m &= mask;
		m |= 1;
		m ^= t;
		if (link == null) { flips += 1; }
		x %= 1000;
		m <<= 2;
		m >>= sh;
		f %= 2.0;
		w &= 7;
		w |= 8;
		w %= 5;
		if (link == null) { flips += 1; }
		m |= t;
		x ^= 21845;
		x <<= 1;
		x >>= 1;
		f %= t;
		return t;
	}
	function alone() { m |= 2; x %= 977; f = f * 3.0 + 7.25; w ^= 6; }
	function show() -> string { return to_string(m) + "," + to_string(x) + "," + to_string(f) + "," + to_string(w) + "," + to_string(flips); }
}
shared_ptr<Flags> a = make_shared<Flags>();
int s = 0;
for (int i = 1; i < 7; ++i) { s += a.step(i); a.alone(); }
to_string(s) + ":" + a.show();)JAI", "42:462,231,12.5,4,12", "fields");
		});

		test("a_field_compound_that_raises_names_its_operator_and_leaves_the_field", [this]() {
			// a zero divisor, a shift count out of range and an operand of another kind under each new row: the general compound's text, the
			// field as it was; a float's modulo by zero is a NaN, a var's modulo by a float changes its kind
			all(R"JAI(class Box {
	int n = 7; int zero = 0; int wide = 64; int neg = -1; float f = 1.5; float fz = 0.0; var w = 3; var s = "s"; var g = 2.5; int big = 9223372036854775807; var e = 5;
	function attempt(int which) -> string {
		int t = which + 1;
		try {
			if (which == 0) { n %= zero; }
			else if (which == 1) { n <<= wide; }
			else if (which == 2) { n >>= neg; }
			else if (which == 3) { n <<= neg; }
			else if (which == 4) { n &= g; }
			else if (which == 5) { g |= n; }
			else if (which == 6) { f %= fz; }
			else if (which == 7) { f %= zero; }
			else if (which == 8) { w ^= s; }
			else if (which == 9) { s &= n; }
			else if (which == 10) { w %= zero; }
			else if (which == 11) { n %= g; }
			else if (which == 12) { big <<= 1; big >>= 62; }
			else if (which == 13) { e %= g; }
			else if (which == 14) { w <<= wide; }
			return "ok" + to_string(t);
		} catch (err) {
			return "" + err;
		}
	}
	function show() -> string { return to_string(n) + "," + to_string(f) + "," + to_string(w) + "," + to_string(s) + "," + to_string(g) + "," + to_string(big) + "," + to_string(e); }
}
shared_ptr<Box> b = make_shared<Box>();
string out = "";
for (int i = 0; i < 15; ++i) { out += b.attempt(i) + "|"; }
out + b.show();)JAI", "Modulo by zero|Shift amount must be between 0 and 63|Shift amount must be between 0 and 63|Shift amount must be between 0 and 63|Cannot apply '&=' to int and float|"
				"Cannot apply '|=' to float and int|ok7|ok8|Cannot apply '^=' to int and string|Cannot apply '&=' to string and int|Modulo by zero|Cannot assign float to field 'n' of Box (declared int)|"
				"ok13|ok14|Shift amount must be between 0 and 63|7,nan,3,s,2.5,-1,0.0", "field raises");
		});

		test("every_builtin_operator_compounds_a_program_name_in_place", [this]() {
			// a function's compounds over program-scope ints, a float and a var, their right side a constant, a name or a call's result, and
			// its locals' modulo and shifts; then every raise, and the same statements at program scope
			all(R"JAI(class Node { int v = 0; }
shared_ptr<Node> LINK = null;
int GFLAGS = 6;
float GF = 7.5;
var GV = 12;
int GZ = 0;
int HITS = 0;
int mask() { return 255; }
int work(int i) {
	int loc = i * 37;
	GFLAGS &= 65535;
	GFLAGS |= i;
	GFLAGS ^= 3;
	if (LINK == null) { HITS += 1; }
	GFLAGS %= 1000;
	GFLAGS <<= 2;
	GFLAGS >>= 1;
	GF %= 2.0;
	GF += 3.25;
	if (LINK == null) { HITS += 1; }
	GV |= 8;
	GV &= 15;
	GV %= 7;
	GFLAGS &= mask();
	GFLAGS |= mask() >> 4;
	GF %= mask();
	loc %= 11;
	loc <<= 1;
	loc ^= GFLAGS;
	return loc;
}
string raises(int which) {
	try {
		if (which == 0) { GFLAGS %= GZ; }
		else if (which == 1) { GFLAGS <<= 64; }
		else if (which == 2) { GFLAGS >>= -1; }
		else if (which == 3) { GV %= GZ; }
		else if (which == 4) { GV ^= "s"; }
		else if (which == 5) { int l = 5; l %= GZ; GFLAGS = l; }
		else if (which == 6) { int l = 5; int w = 64; l <<= w; GFLAGS = l; }
		else if (which == 7) { GFLAGS /= GZ; }
		else if (which == 8) { GFLAGS = 9223372036854775807; GFLAGS += 1; }
		else if (which == 9) { GFLAGS *= 2; }
		else if (which == 10) { GFLAGS = -9223372036854775807; GFLAGS -= 2; }
		else if (which == 11) { GFLAGS %= mask() - 255; }
		else if (which == 12) { GFLAGS <<= mask(); }
		else if (which == 13) { GV = 2.5; GFLAGS &= GV; }
		else if (which == 14) { GV = 5; GV %= 2.5; }
		return "ok";
	} catch (e) {
		return "" + e;
	}
}
int acc = 0;
for (int i = 1; i <= 40; ++i) { acc += work(i); }
string out = to_string(acc) + ":" + to_string(GFLAGS) + "," + to_string(GF) + "," + to_string(GV) + "," + to_string(HITS) + "|";
for (int i = 0; i < 15; ++i) { out += raises(i) + "|"; }
out += to_string(GFLAGS) + "," + to_string(GV) + "|";
GFLAGS = 77; GFLAGS &= 15; GFLAGS |= 32; GFLAGS %= 40; GFLAGS <<= 3; GV = 9; GV ^= 5; GV >>= 1;
out + to_string(GFLAGS) + "," + to_string(GV);)JAI", "9016:255,3.5,2,80|Modulo by zero|Shift amount must be between 0 and 63|Shift amount must be between 0 and 63|Modulo by zero|Cannot apply '^=' to int and string|Modulo by zero|"
				"Shift amount must be between 0 and 63|Division by zero|Integer overflow in '+='|Integer overflow in '*='|Integer overflow in '-='|Modulo by zero|Shift amount must be between 0 and 63|"
				"Cannot apply '&=' to int and float|ok|-9223372036854775807,0.0|40,6", "names");
		});

		test("an_enums_value_as_an_operand_and_in_a_var_target", [this]() {
			// an enum's value on the right of every row, and a var that holds one as the target: fields and program names
			all(R"JAI(enum Bits { none = 0, a = 1, b = 2, c = 4 }
class Holder {
	int flags = 0; var any = 0; var held = Bits.a; Bits typed = Bits.b; shared_ptr<Holder> link = null;
	function step(int k) -> string {
		string out = "";
		flags |= Bits.a;
		flags |= Bits.c;
		flags &= 5;
		flags ^= Bits.b;
		if (link == null) { out += "."; }
		any |= Bits.b;
		any %= 3;
		any <<= 1;
		try { held |= 2; out += to_string(held); } catch (e) { out += "!" + e; }
		try { held %= 2; out += to_string(held); } catch (e) { out += "!" + e; }
		try { held += 1; out += to_string(held); } catch (e) { out += "!" + e; }
		return out + "|" + to_string(flags) + "," + to_string(any) + "," + to_string(held) + "," + to_string(typed) + "," + to_string(held == Bits.a) + to_string(typed == Bits.b);
	}
}
int GI = 0; var GA = 0; var GH = Bits.a;
string g(int k) {
	string out = "";
	GI |= Bits.c; GI ^= Bits.a; GA |= Bits.b; GA %= 5;
	try { GH |= 2; out += to_string(GH); } catch (e) { out += "!" + e; }
	try { GH <<= 1; out += to_string(GH); } catch (e) { out += "!" + e; }
	try { GH *= 2; out += to_string(GH); } catch (e) { out += "!" + e; }
	return out + "|" + to_string(GI) + "," + to_string(GA) + "," + to_string(GH) + "," + to_string(GH == Bits.a);
}
shared_ptr<Holder> h = make_shared<Holder>();
h.step(1) + ";" + h.step(2) + ";" + g(1) + ";" + g(2);)JAI", ".312|7,4,2,b,falsetrue;.201|7,0,1,b,truetrue;3612|5,2,12,false;142856|4,2,56,false", "enums");
		});

		test("arithmetic_on_an_enums_value_held_in_a_var_gives_an_int", [this]() {
			// the site's rule (guide, Enums): a compound assignment, ++ or -- on a var that holds an enum's value leaves an int, as the binary
			// operators give one, whatever names the var: a local, a program name bare or qualified, a namespace's, a bare field, this.f, a
			// class's static, a member of an object or a handle, an element, a map's value, a var& onto one, a var parameter, a by-reference capture
			all(enum_table_script(), enum_table_ruled(), "the ruled table");
		});

		test("an_enums_value_held_in_a_var_takes_arithmetic_as_an_int_in_loops", [this]() {
			// a for's update over a var that starts as an enum's value, a loop variable its body gives one, and the compounds and steps of
			// statements in loops long enough for the lean lane and a block, over locals, program names, bare fields, members and elements
			all(std::string(k_enum_prelude) + R"JAI(string for_update() {
	string out = "";
	for (var d = Bits.a; d <= Bits.c; ++d) { out += " " + kind(d); }
	out += " |";
	for (var d = Bits.a; d <= Bits.c; d++) { out += " " + kind(d); }
	out += " |";
	for (var d = Bits.a; d <= Bits.c; d += 1) { out += " " + kind(d); }
	out += " |";
	for (var d = Bits.c; d >= Bits.a; --d) { out += " " + kind(d); }
	out += " |";
	for (var d = Bits.c; d >= Bits.a; d -= 1) { out += " " + kind(d); }
	out += " |";
	for (var d = Bits.a; d <= Bits.c; d *= 2) { out += " " + kind(d); }
	return out;
}
string rewritten() {
	string out = "";
	var v = Bits.b;
	for (var i = 0; i < 6; ++i) { out += " " + kind(i); if (i == 0) { i = v; } }
	out += " |";
	for (var i = 0; i < 6; i += 1) { out += " " + kind(i); if (i == 0) { i = v; } }
	out += " |";
	var j = 0;
	while (j < 6) { out += " " + kind(j); if (j == 0) { j = v; } j++; }
	return out;
}
string counted(int n) {
	var p = Bits.a; var q = Bits.a; var r = Bits.a; var t = Bits.a; var e = Bits.c;
	int s = 0; int k = 0; int steps = 0; int late = 0;
	for (int i = 0; i < n; ++i) { p += 0; s += i; }
	for (int i = 0; i < n; ++i) { ++q; --q; }
	while (k < n) { r -= 0; k += 1; }
	for (int i = 0; i < n; ++i) { t = Bits.b; t += 1; s += t; }
	for (var d = Bits.a; d < n; ++d) { steps += 1; }
	for (int i = 0; i < n; ++i) { if (i == n - 2) { e |= 1; } late += e; }
	return " " + kind(p) + " " + kind(q) + " " + kind(r) + " " + kind(t) + " " + kind(e) + " " + to_string(s) + " " + to_string(steps) + " " + to_string(late);
}
string loop_local(int n) {
	var h = Bits.b; var g = Bits.b; var m = Bits.c; var p = Bits.a; var q = Bits.b; var u = Bits.b;
	int s = 0;
	for (int i = 0; i < n; ++i) { h |= 4; g += 0; m %= 8; p <<= 0; q = q | 0; ++u; u--; s += i; }
	return " " + kind(h) + " " + kind(g) + " " + kind(m) + " " + kind(p) + " " + kind(q) + " " + kind(u) + " " + to_string(s);
}
var GH = Bits.b; var GG = Bits.b; var GM = Bits.c; var GU = Bits.b;
string loop_global(int n) {
	int s = 0;
	for (int i = 0; i < n; ++i) { GH |= 4; GG += 0; GM %= 8; ++GU; GU--; s += i; }
	return " " + kind(GH) + " " + kind(GG) + " " + kind(GM) + " " + kind(GU) + " " + to_string(s);
}
class Holder {
	var f = Bits.b; var g = Bits.b; var m = Bits.c; var u = Bits.b;
	string loop(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { f |= 4; g += 0; m %= 8; ++u; u--; s += i; }
		return " " + kind(f) + " " + kind(g) + " " + kind(m) + " " + kind(u) + " " + to_string(s);
	}
	string again(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { g = Bits.b; g += 1; u = Bits.c; --u; s += g + u; }
		return " " + kind(g) + " " + kind(u) + " " + to_string(s);
	}
}
string loop_member(int n) {
	Holder o;
	int s = 0;
	for (int i = 0; i < n; ++i) { o.f |= 4; o.g += 0; o.m %= 8; ++o.u; o.u--; s += i; }
	return " " + kind(o.f) + " " + kind(o.g) + " " + kind(o.m) + " " + kind(o.u) + " " + to_string(s);
}
string loop_element(int n) {
	array<var> a = [Bits.b, Bits.b, Bits.c, Bits.b];
	int s = 0;
	for (int i = 0; i < n; ++i) { a[0] |= 4; a[1] += 0; a[2] %= 8; ++a[3]; a[3]--; s += i; }
	return " " + kind(a[0]) + " " + kind(a[1]) + " " + kind(a[2]) + " " + kind(a[3]) + " " + to_string(s);
}
var GIVEN = 0; var STEPPED = 0;
void give() { GIVEN = Bits.b; STEPPED = Bits.c; }
string given_global(int n) {
	int s = 0;
	for (int i = 0; i < n; ++i) { give(); GIVEN += 1; ++STEPPED; s += GIVEN + STEPPED; }
	return " " + kind(GIVEN) + " " + kind(STEPPED) + " " + to_string(s);
}
class Taker {
	var v = 0; var w = 0;
	void give() { v = Bits.b; w = Bits.c; }
	string loop(int n) {
		int s = 0;
		for (int i = 0; i < n; ++i) { give(); v += 1; w--; s += v + w; }
		return " " + kind(v) + " " + kind(w) + " " + to_string(s);
	}
}
Holder hl; Holder ha; Taker tk;
"update" + for_update() + ";rewritten" + rewritten() + ";counted" + counted(60) + ";local" + loop_local(50) + ";global" + loop_global(50) +
	";field" + hl.loop(50) + ";again" + ha.again(50) + ";member" + loop_member(50) + ";element" + loop_element(50) + ";given" + given_global(50) + tk.loop(50);)JAI",
				"update Bits/Bits/a int/int/2 int/int/3 int/int/4 | Bits/Bits/a int/int/2 int/int/3 int/int/4 | Bits/Bits/a int/int/2 int/int/3 int/int/4"
				" | Bits/Bits/c int/int/3 int/int/2 int/int/1 | Bits/Bits/c int/int/3 int/int/2 int/int/1 | Bits/Bits/a int/int/2 int/int/4;"
				"rewritten int/int/0 int/int/3 int/int/4 int/int/5 | int/int/0 int/int/3 int/int/4 int/int/5 | int/int/0 int/int/3 int/int/4 int/int/5;"
				"counted int/int/1 int/int/1 int/int/1 int/int/3 int/int/5 1950 59 242;"
				"local int/int/6 int/int/2 int/int/4 int/int/1 int/int/2 int/int/2 1225;"
				"global int/int/6 int/int/2 int/int/4 int/int/2 1225;"
				"field int/int/6 int/int/2 int/int/4 int/int/2 1225;"
				"again int/int/3 int/int/3 300;"
				"member int/int/6 int/int/2 int/int/4 int/int/2 1225;"
				"element int/int/6 int/int/2 int/int/4 int/int/2 1225;"
				"given int/int/3 int/int/5 400 int/int/3 int/int/3 300", "enum in a var, loops");
		});

		test("an_int_that_arithmetic_left_in_a_var_enters_an_enum_slot_only_by_cast", [this]() {
			// `var h = Bits.b; ++h; Bits r = h;` held 3, a value Bits does not declare: the int is refused at every Bits slot, cast<Bits>
			// takes it where it is one of the values, and a compound that raises leaves the var its enum
			all(std::string(k_enum_prelude) + R"JAI(void takes(Bits b) { }
Bits gives(var v) { return v; }
class Holder { Bits typed = Bits.c; }
string refusals() {
	var h = Bits.b; ++h;
	string out = "";
	try { Bits r = h; out += "accepted"; } catch (e) { out += e; }
	out += "|";
	try { Bits r = Bits.a; r = h; out += "accepted"; } catch (e) { out += e; }
	out += "|";
	try { takes(h); out += "accepted"; } catch (e) { out += e; }
	out += "|";
	try { gives(h); out += "accepted"; } catch (e) { out += e; }
	out += "|";
	try { array<Bits> a; a.push(h); out += "accepted"; } catch (e) { out += e; }
	out += "|";
	try { Holder o; o.typed = h; out += "accepted"; } catch (e) { out += e; }
	out += "|";
	try { Bits r = cast<Bits>(h); out += "accepted"; } catch (e) { out += e; }
	return out;
}
string back() {
	var k = Bits.a; k += 1;
	Bits r = cast<Bits>(k);
	var m = Bits.c; m >>= 1; m = cast<Bits>(m);
	return kind(k) + " " + kind(r) + " " + to_string(r == Bits.b) + to_string(k == Bits.b) + to_string(k == 2) + " " + kind(m);
}
string raised() {
	string out = "";
	var s = Bits.b;
	try { s += "x"; } catch (e) { out += e + " " + kind(s) + "|"; }
	try { s /= 0; } catch (e) { out += e + " " + kind(s) + "|"; }
	try { s %= 0; } catch (e) { out += e + " " + kind(s) + "|"; }
	try { s <<= 64; } catch (e) { out += e + " " + kind(s) + "|"; }
	try { s += 9223372036854775807; } catch (e) { out += e + " " + kind(s) + "|"; }
	var most = 9223372036854775807;
	try { var w = Bits.c; w *= most; out += "stored"; } catch (e) { out += e; }
	return out;
}
string widened() {
	var f = Bits.b; f += 1.5;
	var g = Bits.b; g *= 1.0;
	var d = Bits.b; d -= Bits.a;
	var o = Bits.b; var with = Bits.a; o |= with;
	return reflect::type_of(f) + " " + to_string(f) + " " + reflect::type_of(g) + " " + to_string(g) + " " + kind(d) + " " + kind(o) + " " + kind(with);
}
refusals() + ";" + back() + ";" + raised() + ";" + widened();)JAI",
				"Cannot initialize 'r' (declared Bits) with int|Cannot assign int to 'r' (declared Bits)|Cannot pass int to parameter 'b' of 'takes' (declared Bits)|"
				"Cannot return int from 'gives' (declared -> Bits)|Cannot push 'int' to array<Bits>|Cannot assign int to field 'typed' of Holder (declared Bits)|"
				"Cannot cast 3 to 'Bits': not one of its values;"
				"int/int/2 Bits/Bits/b truetruetrue Bits/Bits/b;"
				"Cannot apply '+=' to Bits and string Bits/Bits/b|Division by zero Bits/Bits/b|Modulo by zero Bits/Bits/b|Shift amount must be between 0 and 63 Bits/Bits/b|"
				"Integer overflow in '+=' Bits/Bits/b|Integer overflow in '*=';"
				"float 3.5 float 2.0 int/int/1 int/int/3 Bits/Bits/a", "the hole and the way back");
		});

		test("a_declared_enum_slot_refuses_arithmetic_at_load_and_keeps_its_values", [this]() {
			// the typed slots are as they were: a compound or a step on one fails the load, and one read into a var is the var's own value
			const std::string decl = "enum Bits { none = 0, a = 1, b = 2, c = 4 }\n";
			refused(decl + "Bits d = Bits.a; d += 1;", "cannot assign 'int' to 'd' declared 'Bits': cast<Bits>(n) converts an int that is one of its values", "a local's +=");
			refused(decl + "Bits d = Bits.a; d |= Bits.b;", "cannot assign 'int' to 'd' declared 'Bits'", "a local's |=");
			refused(decl + "Bits d = Bits.a; d++;", "cannot apply '++' to 'Bits'", "a local's ++");
			refused(decl + "Bits d = Bits.a; --d;", "cannot apply '--' to 'Bits'", "a local's --");
			refused(decl + "auto d = Bits.a; d += 1;", "cannot assign 'int' to 'd' declared 'Bits'", "an auto's +=");
			refused(decl + "void f(Bits p) { p -= 1; }", "cannot assign 'int' to 'p' declared 'Bits'", "a parameter's -=");
			refused(decl + "class H { Bits t = Bits.a; void go() { t += 1; } }", "cannot assign 'int' to field 't' declared 'Bits'", "a bare field's +=");
			refused(decl + "class H { Bits t = Bits.a; } H o; ++o.t;", "cannot assign 'int' to field 't' declared 'Bits'", "a member's ++");
			refused(decl + "array<Bits> a = [Bits.a]; a[0] += 1;", "cannot store into 'array<Bits>': expected 'Bits', got 'int'", "an element's +=");
			refused(decl + "map<string, Bits> m; m[\"k\"] = Bits.a; m[\"k\"]++;", "cannot store into 'map<string,Bits>': expected 'Bits', got 'int'", "a map value's ++");
			refused(decl + "for (auto d = Bits.a; d <= Bits.c; ++d) { }", "cannot apply '++' to 'Bits'", "a for's update");
			all(std::string(k_enum_prelude) + R"JAI(class Holder { Bits typed = Bits.c; }
class Tally {
	int n = 0;
	Tally& operator+=(int k) { n += k; return this; }
	Tally& operator|=(int k) { n = n | k; return this; }
	Tally& operator++() { n += 10; return this; }
	Tally operator++(int) { Tally old; old.n = n; n += 100; return old; }
	Tally& operator--() { n -= 1; return this; }
}
string neighbours() {
	array<Bits> a = [Bits.a, Bits.b]; Holder o; Bits d = Bits.b; map<string, Bits> m = {"k": Bits.c};
	var v = a[1]; v += 1;
	var w = o.typed; ++w;
	var x = d; x <<= 1;
	var y = m["k"]; y--;
	return kind(a[1]) + " " + kind(o.typed) + " " + kind(d) + " " + kind(m["k"]) + " " + kind(v) + " " + kind(w) + " " + kind(x) + " " + kind(y) + " " + reflect::type_of(a[0]);
}
string own_operators() {
	var t = Tally();
	t += 5; ++t; t++; t |= 1024; --t;
	int s = 0;
	for (int i = 0; i < 40; ++i) { t += 1; ++t; s += i; }
	return reflect::type_of(t) + " " + to_string(t.n) + " " + to_string(s);
}
neighbours() + ";" + own_operators();)JAI",
				"Bits/Bits/b Bits/Bits/c Bits/Bits/b Bits/Bits/c int/int/3 int/int/5 int/int/4 int/int/3 Bits;Tally 1578 780", "typed slots and a class's own operators");
		});

		test("a_compound_or_a_step_on_a_declared_enum_slot_raises_what_its_assignment_raises", [this]() {
			// the site's rule (guide, Enums): where the checker did not see the slot's type (through a var& or an auto&, a name a destructuring
			// locked, a [[warn_mode]] region, a program name declared below its use), `x op= e`, `++x` and `x--` raise the text
			// `x = x + 1` raises there and leave the value, a compound that would keep the number (`x += 0`, `x |= 0`) included
			const std::string open = " string out = \"\";\n", close = "\treturn out; }\n";
			std::string s = k_enum_prelude;
			s += "class Box {\n\tBits f = Bits.b;\n\tstring own() { var& r = f;" + open + declared_enum_rows("r") + "\treturn out + \" \" + kind(f); }\n}\n";
			s += "string by_var(var& x) {" + open + declared_enum_rows("x") + close;
			s += "string by_auto(auto& x) {" + open + declared_enum_rows("x") + close;
			s += "string local_reference() { Bits d = Bits.b; var& r = d;" + open + declared_enum_rows("r") + "\treturn out + \" \" + kind(d); }\n";
			s += "string ranged() { array<Bits> src = [Bits.b];" + open + "\tfor (var& item : src) {\n" + declared_enum_rows("item") + "\t}\n\treturn out + \" \" + kind(src[0]); }\n";
			s += "string destructured() { array<Bits> src = [Bits.b, Bits.c]; auto [p, q] = src;" + open + declared_enum_rows("p") + close;
			s += "string warned() { [[warn_mode]]; Bits d = Bits.b;" + open + declared_enum_rows("d") + close;
			s += "string early() {" + open + declared_enum_rows("late") + close;
			s += "auto late = Bits.b;\n";
			s += "string TOP = \"\"; array<Bits> top_source = [Bits.b, Bits.c]; auto [tp, tq] = top_source;\n" + declared_enum_rows("tp", "TOP");
			s += "string WARNED = \"\";\n[[warn_mode]] { Bits wd = Bits.b;\n" + declared_enum_rows("wd", "WARNED") + "}\n";
			s += "Bits d = Bits.b; Bits da = Bits.b; Box bx; Box own; array<Bits> arr = [Bits.a, Bits.b]; map<string, Bits> m = {\"k\": Bits.b};\n";
			s += "\"var&:\" + by_var(d) + \" \" + kind(d) + \";auto&:\" + by_auto(da) + \" \" + kind(da) + \";field:\" + by_var(bx.f) + \" \" + kind(bx.f) + \";bare field:\" + own.own() +\n"
			     "\t\";element:\" + by_var(arr[1]) + \" \" + kind(arr[1]) + \";map value:\" + by_var(m[\"k\"]) + \" \" + kind(m[\"k\"]) + \";reference:\" + local_reference() + \";range:\" + ranged() +\n"
			     "\t\";auto []:\" + destructured() + \";warn:\" + warned() + \";early:\" + early() + \";top auto []:\" + TOP + \";top warn:\" + WARNED;";
			const std::string kept = " Bits/Bits/b", element = "Cannot assign 'int' to element of type 'Bits'", field = "Cannot assign int to field 'f' of Box (declared Bits)";
			all(s, declared_enum_ruled("var&", "Cannot assign int to 'x' (declared Bits&)", kept) + ";" + declared_enum_ruled("auto&", "Cannot assign int to 'x' (declared Bits&)", kept) + ";" +
			       declared_enum_ruled("field", field, kept) + ";" + declared_enum_ruled("bare field", field, kept) + ";" + declared_enum_ruled("element", element, kept) + ";" +
			       declared_enum_ruled("map value", element, kept) + ";" + declared_enum_ruled("reference", "Cannot assign int to 'r' (declared Bits&)", kept) + ";" +
			       declared_enum_ruled("range", element, kept) + ";" + declared_enum_ruled("auto []", "Cannot assign int to 'p' (declared Bits)") + ";" +
			       declared_enum_ruled("warn", "Cannot assign int to 'd' (declared Bits)") + ";" +
			       declared_enum_ruled("early", "Cannot assign int to 'late' (declared Bits)") + ";" + declared_enum_ruled("top auto []", "Cannot assign int to 'tp' (declared Bits)") + ";" +
			       declared_enum_ruled("top warn", "Cannot assign int to 'wd' (declared Bits)"), "declared enum slots the checker did not see");
		});

		test("a_compound_or_a_step_on_a_declared_enum_slot_raises_on_a_loops_first_pass", [this]() {
			// the same rule where a loop's rows run the statement: the first pass raises, nothing is written, and a counted loop over a declared
			// enum raises at its first update
			const std::string warn = "[[warn_mode]]; Bits d = Bits.b;", split = "array<Bits> src = [Bits.b, Bits.c]; auto [p, q] = src;";
			std::string s = k_enum_prelude;
			s += "int one() { return 1; }\nvoid bump(var& x) { x += 1; }\nvoid step(var& x) { x++; }\n";
			s += declared_enum_loop("ref_plus", "var& x", "", "x += 1", "x") + declared_enum_loop("ref_step", "var& x", "", "x++", "x") + declared_enum_loop("ref_or", "var& x", "", "x |= 1", "x") +
			     declared_enum_loop("ref_call", "var& x", "", "x += one()", "x");
			s += declared_enum_loop("warn_plus", "", warn, "d += 1", "d") + declared_enum_loop("warn_step", "", warn, "++d", "d") + declared_enum_loop("warn_or", "", warn, "d |= 1", "d") +
			     declared_enum_loop("warn_mul", "", warn, "d *= 2", "d") + declared_enum_loop("warn_call", "", warn, "d += one()", "d") + declared_enum_loop("warn_slot", "int k", warn, "d -= k", "d");
			s += declared_enum_loop("split_plus", "", split, "p += 1", "p") + declared_enum_loop("split_step", "", split, "p--", "p");
			s += declared_enum_loop("early_plus", "", "", "late += 1", "late") + declared_enum_loop("early_step", "", "", "later++", "later");
			s += "auto late = Bits.b; auto later = Bits.b;\n";
			s += declared_enum_loop("grafted_plus", "", "Bits d = Bits.b;", "bump(d)", "d") + declared_enum_loop("grafted_step", "", "Bits d = Bits.b;", "step(d)", "d");
			s += "string counted_step() { [[warn_mode]]; int n = 0;\n\ttry { for (Bits i = Bits.a; i < 4; ++i) { n += 1; } } catch (e) { return to_string(n) + \" \" + to_string(e); }\n\treturn \"ran \" + to_string(n); }\n";
			s += "string counted_plus() { [[warn_mode]]; int n = 0;\n\ttry { for (Bits i = Bits.a; i < 4; i += 1) { n += 1; } } catch (e) { return to_string(n) + \" \" + to_string(e); }\n\treturn \"ran \" + to_string(n); }\n";
			s += "class Looped {\n\tBits f = Bits.b; Bits g = Bits.b;\n\t" + declared_enum_loop("field", "", "var& r = f;", "r += 1", "f") + "\t" +
			     declared_enum_loop("field_step", "", "var& r = g;", "--r", "g") + "}\n";
			s += "Bits a = Bits.b; Bits b = Bits.b; Bits c = Bits.b; Bits e = Bits.b; Looped o;\n";
			s += "ref_plus(a) + \";\" + ref_step(b) + \";\" + ref_or(c) + \";\" + ref_call(e) + \";\" + warn_plus() + \";\" + warn_step() + \";\" + warn_or() + \";\" + warn_mul() + \";\" + warn_call() + \";\" + warn_slot(1) +\n"
			     "\t\";\" + split_plus() + \";\" + split_step() + \";\" + early_plus() + \";\" + early_step() + \";\" + grafted_plus() + \";\" + grafted_step() + \";\" + counted_step() + \";\" + counted_plus() +\n"
			     "\t\";\" + o.field() + \";\" + o.field_step();";
			const std::string kept = " Bits/Bits/b;", ref = "0 Cannot assign int to 'x' (declared Bits&)" + kept, local = "0 Cannot assign int to 'd' (declared Bits)" + kept,
			                  name = "0 Cannot assign int to 'p' (declared Bits)" + kept, field = "0 Cannot assign int to field '";
			all(s, ref + ref + ref + ref + local + local + local + local + local + local + name + name + "0 Cannot assign int to 'late' (declared Bits)" + kept +
			       "0 Cannot assign int to 'later' (declared Bits)" + kept + ref + ref + "1 Cannot assign int to 'i' (declared Bits);1 Cannot assign int to 'i' (declared Bits);" +
			       field + "f' of Looped (declared Bits)" + kept + field + "g' of Looped (declared Bits) Bits/Bits/b",
			       "declared enum slots in loops");
		});

		test("a_catch_variable_holds_an_enum_as_any_var_does", [this]() {
			// `catch (e)` is a var: a thrown enum's value in it is the var's own (an int and a string are assigned over it, arithmetic leaves
			// an int), in a lone handler and after typed clauses. A declared catch type and a destructured name keep what they refuse
			const std::string decl = "enum Bits { none = 0, a = 1, b = 2, c = 4 }\n";
			refused(decl + "try { throw Bits.b; } catch (Bits e) { e = 5; }", "cannot assign 'int' to 'e' declared 'Bits'", "a typed clause's store");
			refused(decl + "try { throw Bits.b; } catch (Bits e) { e += 1; }", "cannot assign 'int' to 'e' declared 'Bits'", "a typed clause's +=");
			all(std::string(k_enum_prelude) + "string caught() { string out = \"\";\n\ttry { throw Bits.b; } catch (e) {\n" + enum_rows("e") + "\t}\n\treturn out; }\n" + R"JAI(string caught_stores() {
	try { throw Bits.b; } catch (e) {
		string out = kind(e);
		e = 5; out += " " + kind(e);
		e = "text"; out += " " + reflect::type_of(e) + "/" + e;
		return out;
	}
	return "none";
}
string last_clause() {
	try { throw Bits.b; } catch (int n) { return "int"; } catch (string s) { return "string"; } catch (e) {
		string out = kind(e);
		e += 1; out += " " + kind(e);
		e = "t";
		return out + " " + reflect::type_of(e);
	}
	return "none";
}
string typed_clause() {
	try { throw Bits.c; } catch (int n) { return "int"; } catch (Bits b) { Bits d = b; return kind(b) + " " + kind(d); } catch (e) { return "any"; }
	return "none";
}
void set(var& x) { x = 5; }
string typed_clause_keeps() {
	try { throw Bits.b; } catch (Bits b) { try { set(b); return "set " + kind(b); } catch (e) { return e + " " + kind(b); } }
	return "none";
}
string rethrown() {
	try { try { throw Bits.b; } catch (e) { e += 1; throw e; } } catch (Bits b) { return "Bits"; } catch (int n) { return "int " + to_string(n); }
	return "none";
}
string unpacked() {
	array<Bits> src = [Bits.a, Bits.b];
	auto [a, b] = src;
	try { a = 5; return "stored " + kind(a); } catch (e) { return e + " " + kind(a); }
}
"catch" + caught() + ";stores " + caught_stores() + ";last " + last_clause() + ";typed " + typed_clause() + ";keeps " + typed_clause_keeps() +
	";rethrown " + rethrown() + ";unpacked " + unpacked();)JAI",
				std::string("catch") + k_enum_rows_ruled + ";stores Bits/Bits/b int/int/5 string/text;last Bits/Bits/b int/int/3 string;typed Bits/Bits/c Bits/Bits/c;"
				"keeps Cannot assign int to 'x' (declared Bits&) Bits/Bits/b;rethrown int 3;unpacked Cannot assign int to 'a' (declared Bits) Bits/Bits/a", "a catch variable");
		});

		test("a_static_var_stays_dynamic_under_a_bare_compound", [this]() {
			// a static var named bare in its class's code holds its value as a var local does: a compound may change its kind (an int
			// takes a float, text takes text), an enum's value in it is the var's own, and it takes any value by assignment. A declared
			// static and a static auto keep what they refuse
			const std::string decl = "enum Bits { none = 0, a = 1, b = 2, c = 4 }\n";
			refused(decl + "class H { static Bits typed = Bits.a; void f() { typed += 1; } }", "cannot assign 'int' to field 'typed' declared 'Bits'", "a declared static's +=");
			refused(decl + "class H { static Bits typed = Bits.a; void f() { ++typed; } }", "cannot apply '++' to 'Bits'", "a declared static's ++");
			refused(decl + "class H { static int count = 5; void f() { count = \"text\"; } }", "cannot assign 'string' to field 'count' declared 'int'", "a declared static's store");
			refused(decl + "class H { static auto locked = Bits.a; void f() { locked += 1; } }", "cannot assign 'int' to field 'locked' declared 'Bits'", "a static auto's +=");
			all(std::string(k_enum_prelude) + "class Holder {\n\tstatic var shared = Bits.b; static var count = 5; static var name = \"a\"; static Bits typed = Bits.c; static auto locked = Bits.a;\n"
				"\tstring first() { return kind(shared) + \" \" + reflect::type_of(count) + \" \" + reflect::type_of(name); }\n"
				"\tstring bare() { string out = \"\";\n" + enum_rows("shared") + "\treturn out; }\n" + R"JAI(	string stores() {
		shared = Bits.b;
		string out = kind(shared);
		shared = 5; out += " " + kind(shared);
		shared = "text"; out += " " + reflect::type_of(shared) + "/" + shared;
		shared = Bits.c; out += " " + kind(shared);
		return out;
	}
	string widened() {
		count = 5; count += 1.5;
		string out = reflect::type_of(count) + "/" + to_string(count);
		count = 7; count /= 2.0; out += " " + reflect::type_of(count) + "/" + to_string(count);
		count = 7; count -= 2; out += " " + reflect::type_of(count) + "/" + to_string(count);
		count = 7; ++count; count %= 5; out += " " + reflect::type_of(count) + "/" + to_string(count);
		name = "a"; name += "b"; name += 'c';
		return out + " " + reflect::type_of(name) + "/" + name + " " + kind(typed);
	}
	string looped(int n) {
		count = 0;
		for (int i = 0; i < n; ++i) { count += 0.5; }
		return reflect::type_of(count) + "/" + to_string(count);
	}
	string refuses() {
		string out = "";
		var five = 5;
		try { locked = five; out += "stored"; } catch (e) { out += e; }
		try { count = 5; count += "x"; out += " stored"; } catch (e) { out += " " + e; }
		return out + " " + kind(locked) + " " + reflect::type_of(count);
	}
}
Holder h;
"static " + h.first() + ";bare" + h.bare() + ";stores " + h.stores() + ";widened " + h.widened() + ";looped " + h.looped(40) + ";refuses " + h.refuses() +
	";qualified " + reflect::type_of(Holder::count) + " " + to_string(Holder::count == 5);)JAI",
				std::string("static Bits/Bits/b int string;bare") + k_enum_rows_ruled + ";stores Bits/Bits/b int/int/5 string/text Bits/Bits/c;"
				"widened float/6.5 float/3.5 int/5 int/3 string/abc Bits/Bits/c;looped float/20.0;"
				"refuses Cannot assign int to static 'locked' of Holder (declared Bits) Cannot apply '+=' to int and string Bits/Bits/a int;qualified int true", "a static var");
		});

		test("every_builtin_operator_compounds_an_int_or_float_element_in_place", [this]() {
			// a statement's compound over elements of array<int>, array<float> and an untyped array, the index a constant, a local or one fold
			// step, the value a constant, a local or a temp, with ++ and -- before and after the element; the handle tests keep the body off
			// the cell tier, so each runs the general tier's store lane
			all(R"JAI(class Node { int v = 0; }
shared_ptr<Node> LINK = null;
int HITS = 0;
int work(array<int>& v, array<float>& fv, var& u, int i) {
	int j = i & 3;
	int k = i * 3 + 1;
	float f = 0.5 + i;
	v[j] += i;
	v[j] -= 1;
	v[j] *= 3;
	if (LINK == null) { HITS += 1; }
	v[j] /= 2;
	v[j] %= 1000;
	v[j] &= 1023;
	v[j] |= 1;
	v[j] ^= k;
	v[j] <<= 1;
	v[j] >>= 1;
	if (LINK == null) { HITS += 1; }
	++v[j];
	v[j]++;
	v[j]--;
	--v[(j + 1) & 3];
	v[j + 1] += 2;
	v[3 - j] += k;
	v[2] += 1;
	fv[j] += 0.25;
	fv[j] -= f;
	fv[j] *= 1.5;
	if (LINK == null) { HITS += 1; }
	fv[j] /= 2;
	fv[j] %= 3.0;
	fv[j] += i;
	fv[j]++;
	--fv[j];
	u[0] += i;
	u[1] *= 1.5;
	u[0] ^= 5;
	u[1] += 1;
	u[0]++;
	return v[j] + v[2];
}
array<int> V = [10, 20, 30, 40, 50];
array<float> FV = [0.5, 1.5, 2.5, 3.5];
var U = [7, 2.5, "s"];
int acc = 0;
for (int i = 1; i <= 40; ++i) { acc += work(V, FV, U, i); }
to_string(acc) + ":" + to_string(V) + to_string(FV) + to_string(U) + to_string(HITS);)JAI",
				"34270:[947, 740, 352, 597, 70][39.09513783454895, 36.32039189338684, 37.32039189338684, 38.32039189338684][883, 49757993.44423006, \"s\"]120", "elements");
		});

		test("an_element_compound_that_raises_names_its_operator_and_leaves_the_element", [this]() {
			// every fault and every kind the lane does not take: a zero divisor, a shift count out of range, an overflow under += -= *= and ++,
			// a float into an int buffer, an index outside the array, an operand of another kind, a class's own operators (its postfix ++ is
			// operator++(int) in a statement too) and a byte buffer's range
			all(R"JAI(class Counter {
	int n = 0;
	Counter& operator++() { n += 1; return this; }
	Counter operator++(int d) { Counter old = this; n += 100; return old; }
	Counter& operator+=(int by) { n += by * 1000; return this; }
}
string attempt(array<int>& v, array<float>& fv, var& u, array<Counter>& cs, array<uint8>& bytes, int which) {
	int zero = 0; int wide = 64; int neg = -1; int big = 9223372036854775807; var half = 0.5; var text = "t"; int far = 9;
	try {
		if (which == 0) { v[0] /= zero; }
		else if (which == 1) { v[0] %= zero; }
		else if (which == 2) { v[0] <<= wide; }
		else if (which == 3) { v[0] >>= neg; }
		else if (which == 4) { v[1] += big; }
		else if (which == 5) { v[1] = 9223372036854775807; ++v[1]; }
		else if (which == 6) { v[1]++; }
		else if (which == 7) { v[2] = -9223372036854775807; v[2] -= 2; }
		else if (which == 8) { v[3] *= big; }
		else if (which == 9) { v[0] += half; }
		else if (which == 10) { v[far] += 1; }
		else if (which == 11) { v[neg] += 1; }
		else if (which == 12) { fv[0] /= zero; }
		else if (which == 13) { fv[1] %= zero; }
		else if (which == 14) { fv[far] += 1.0; }
		else if (which == 15) { fv[2] += text; }
		else if (which == 16) { u[2] += 1; }
		else if (which == 17) { u[0] &= half; }
		else if (which == 18) { u[1] <<= 1; }
		else if (which == 19) { cs[0]++; ++cs[0]; cs[1] += 2; cs[1]++; }
		else if (which == 20) { bytes[0] += 3; bytes[1] *= 2; bytes[2] += 250; }
		else if (which == 21) { bytes[0] -= 100; }
		else if (which == 22) { u[0] += 2; u[0] -= half; }
		else if (which == 23) { v[0] &= text; }
		return "ok";
	} catch (e) {
		return "" + e;
	}
}
array<int> V = [7, 5, 3, 2];
array<float> FV = [1.5, 2.5, 3.5];
var U = [7, 2.5, "s"];
array<Counter> CS;
CS.push(Counter()); CS.push(Counter());
array<uint8> BYTES = [10, 20, 30];
string out = "";
for (int i = 0; i < 24; ++i) { out += attempt(V, FV, U, CS, BYTES, i) + "|"; }
out + to_string(V) + to_string(FV) + to_string(U) + to_string(CS[0].n) + "," + to_string(CS[1].n) + to_string(BYTES);)JAI",
				"Division by zero|Modulo by zero|Shift amount must be between 0 and 63|Shift amount must be between 0 and 63|Integer overflow in '+='|Integer overflow in '++'|Integer over"
				"flow in '++'|Integer overflow in '-='|Integer overflow in '*='|Cannot assign 'float' to element of type 'int'|Array index 9 out of bounds for array of size 4|Array index "
				"-1 out of bounds for array of size 4|ok|ok|Array index 9 out of bounds for array of size 3|Cannot apply '+=' to float and string|Cannot apply '+=' to string and int|Canno"
				"t apply '&=' to int and float|Cannot apply '<<=' to float and int|ok|Cannot store 280 in array<uint8> (0..255)|Cannot store -87 in array<uint8> (0..255)|ok|Cannot apply '"
				"&=' to int and string|[7, 9223372036854775807, -9223372036854775807, 2][inf, nan, 3.5][8.5, 2.5, \"s\"]101,2100[13, 40, 30]", "element raises");
		});

		test("a_statements_postfix_step_over_a_scalar_is_its_prefix_step", [this]() {
			// a statement's or a for update's postfix step leaves what the prefix one does; over a class's element it is another operator
			const std::string post = R"JAI(class Box { int n = 0; float g = 0.5; function bump() { n++; g--; } }
int run(array<int>& v, array<float>& fv, int j) { int x = 1; float y = 0.5; v[j]++; fv[j]--; v[j + 1]++; x++; y--; for (int k = 0; k < 3; v[0]++) { x += k; k += 1; } return x + v[j] + cast<int>(y * 4.0); }
array<int> V = [1, 2, 3]; array<float> FV = [0.5, 1.5]; Box b; b.bump(); to_string(run(V, FV, 1)) + to_string(V) + to_string(FV) + to_string(b.n) + to_string(b.g);)JAI";
			const std::string pre = R"JAI(class Box { int n = 0; float g = 0.5; function bump() { ++n; --g; } }
int run(array<int>& v, array<float>& fv, int j) { int x = 1; float y = 0.5; ++v[j]; --fv[j]; ++v[j + 1]; ++x; --y; for (int k = 0; k < 3; ++v[0]) { x += k; k += 1; } return x + v[j] + cast<int>(y * 4.0); }
array<int> V = [1, 2, 3]; array<float> FV = [0.5, 1.5]; Box b; b.bump(); to_string(run(V, FV, 1)) + to_string(V) + to_string(FV) + to_string(b.n) + to_string(b.g);)JAI";
			all(post, "6[4, 3, 4][0.5, 0.5]1-0.5", "postfix");
			all(pre, "6[4, 3, 4][0.5, 0.5]1-0.5", "prefix");
			const std::string class_post = R"JAI(class C { int n = 0; C& operator++() { n += 1; return this; } C operator++(int d) { C old = this; n += 100; return old; } }
int f(array<C>& cs) { cs[0]++; return cs[0].n; }
array<C> CS; CS.push(C()); to_string(f(CS));)JAI";
			const std::string class_pre = R"JAI(class C { int n = 0; C& operator++() { n += 1; return this; } C operator++(int d) { C old = this; n += 100; return old; } }
int f(array<C>& cs) { ++cs[0]; return cs[0].n; }
array<C> CS; CS.push(C()); to_string(f(CS));)JAI";
			all(class_post, "100", "a class's postfix");
			all(class_pre, "1", "a class's prefix");
		});

		test("a_literal_stored_into_a_proven_buffer_takes_the_pinned_rows", [this]() {
			// (a local declared the buffer's type is the same contract for its cell: `v[j] *= k`, `fv[j] += fs`)
			// a block's element store whose value is a literal of the kind the checker proved the array's buffer holds (an int into array<int>, a
			// float or an int into array<float>, which is its float) lands the literal in a compiler value and takes the pinned store or, for a
			// compound and a step, the kernel's row in place, every operator: no store of the loop is left to C_INDEX_STORE
			const std::string proven = R"JAI(string run(int n) {
	array<int> v = [0, 0, 0, 0, 0]; array<float> fv = [0.5, 0.5, 0.5, 0.5];
	int k = 3; float fs = 0.25;
	for (int j = 0; j < n; ++j) {
		v[j] = 7; v[j] += 3; ++v[j]; v[j] *= 2; v[j] %= 5; v[j] <<= 1; v[j] |= 8; v[j] /= 3; v[j] -= 1; v[j]--; v[j] *= k; v[j] = k;
		fv[j] = 0; fv[j] += 0.25; fv[j] += 1; fv[j] *= 2; fv[j] -= 0.5; fv[j] /= 2; fv[j] %= 0.75; ++fv[j]; fv[j] += fs; fv[j] = fs; fv[j] *= fs;
		v[j + 1] = 9;
	}
	return to_string(v[0] + v[n]) + to_string(v) + to_string(fv);
}
run(4);)JAI";
			all(proven, "12[3, 3, 3, 3, 9][0.0625, 0.0625, 0.0625, 0.0625]", "literals and declared locals into proven buffers");
			// a row's fault is the general compound's to raise, with its text
			all(R"JAI(string run(int n) {
	array<int> v = [9223372036854775800, 1];
	for (int j = 0; j < n; ++j) { v[j] += 100; }
	return to_string(v);
}
run(2);)JAI", "throw:Integer overflow in '+='", "an overflowing literal compound raises");
			// a buffer the checker did not prove of the literal's kind keeps the general store, with no constant move ahead of it
			const std::string unproven = R"JAI(string run(int n) {
	array<var> a = [0, 0, 0];
	for (int j = 0; j < n; ++j) { a[j] = 7; a[j] += 3; }
	return to_string(a[0] + a[n - 1]) + to_string(a);
}
run(3);)JAI";
			all(unproven, "20[10, 10, 10]", "literals into an unproven buffer");
		});
		test("a_step_of_a_declared_int_field_takes_its_pinned_row_in_a_block", [this]() {
			// ++total and total-- on a member body's bare int field are the pinned int step in a block, as total += 1 is: the checker's
			// declaration is the cell's kind, so nothing reads a kind at run time
			const std::string steps = R"JAI(class Acc {
	int total = 0; float ratio = 0.5;
	function bump(int n) { for (int i = 0; i < n; ++i) { ++total; total--; ++total; ++ratio; } }
}
Acc a; a.bump(10); to_string(a.total) + " " + to_string(a.ratio);)JAI";
			all(steps, "10 10.5", "steps of a field");
		});

		test("an_operation_over_unknown_kinds_runs_the_kernels_rows_in_a_block", [this]() {
			// arithmetic over cells whose kinds are read at run time (var operands, a constant on the left, an int beside a float) is the compound
			// kernel's row inside the block for every operator of an int pair and + - * / % with a float on either side; a fault and an operator
			// the kernel has no row for are the general form's, with its text
			all(R"JAI(string run(var a, var b, var x, var y, int n) {
	var s = 0; var t = 0.0; var u = 0; int w = 0; float g = 0.0;
	for (int i = 0; i < n; ++i) {
		s = a % b; s = s + a; s = s - b; s = s * a; s = s / b; s = s & 1023; s = s | 16; s = s ^ 5; s = s << 2; s = s >> 1;
		t = x + y; t = t - 0.25; t = t * x; t = t / y; t = t % 1.5; t = a + t; t = t * b; t = 2.5 - t; t = 100.0 / t;
		u = 100 - a; u = 1000 / u; u = (a + b) * (u - a);
		w = w + a; g = g + x;
	}
	return to_string(s) + " " + to_string(t) + " " + to_string(u) + " " + to_string(w) + " " + to_string(g);
}
run(7, 3, 1.5, 0.5, 5);)JAI", "60 -4.819277108433735 30 35 7.5", "every operator over unknown kinds");
			all(R"JAI(string run(var a, var b, int n) { var s = 0; for (int i = 0; i < n; ++i) { s = a % b; } return to_string(s); }
run(7, 0, 3);)JAI", "throw:Modulo by zero", "a zero divisor under %");
			all(R"JAI(string run(var a, var b, int n) { var s = 0; for (int i = 0; i < n; ++i) { s = a << b; } return to_string(s); }
run(7, 64, 3);)JAI", "throw:Shift amount must be between 0 and 63", "a shift count out of range");
			all(R"JAI(string run(var a, var b, int n) { var s = 1; for (int i = 0; i < n; ++i) { s = s * a; s = s * b; } return to_string(s); }
run(4611686018427387904, 3, 3);)JAI", "throw:Integer overflow in '*'", "an overflowing product");
			all(R"JAI(string run(var a, var x, int n) { var s = 0.5; for (int i = 0; i < n; ++i) { s = x & a; } return to_string(s); }
run(7, 1.5, 3);)JAI", "throw:Bitwise & requires integer operands", "a bitwise operator over a float");
			all(R"JAI(string run(var a, var x, int n) { var s = 0.0; var m = 0.0; for (int i = 0; i < n; ++i) { s = x % a; m = (0.0 - x) % a; s = s + m; m = a % x; s = s + m; } return to_string(s); }
run(4, 5.5, 3);)JAI", "4.0", "a float modulo, negative and mixed");
			all(R"JAI(string run(var a, var b, int n) { var s = 0; for (int i = 0; i < n; ++i) { s = a % b; } return to_string(s); }
run(7, 3, 3);)JAI", "1", "a modulo into a named var");
		});

		test("a_call_under_a_binary_gives_every_consumer_its_value", [this]() {
			const std::string script = R"JAI(const int K = 5;
const int LIMIT = 30;
class Gen { int c = 0; int next() { c = c + 7; return c; } }
class Box { int v = 0; int held = 0; int feed(Gen& g, int n) { for (int i = 0; i < n; ++i) { held += g.next() * 2; } return held; } }
int total = 0;
int deep(int a, int d) { if (d > 0) { return deep(a, d - 1) + 1; } return a; }
int onto_name(Gen& g, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += g.next() * K; } return acc; }
int onto_name_left(Gen& g, int n) { int acc = 0; int m = 3; for (int i = 0; i < n; ++i) { acc -= m * g.next(); } return acc; }
var onto_var(Gen& g, int n) { var t = 0; for (int i = 0; i < n; ++i) { t += g.next() % K; } return t; }
float onto_float(Gen& g, int n) { float f = 0.0; for (int i = 0; i < n; ++i) { f *= g.next() * 0.5; f += 1.0; } return f; }
int onto_program(Gen& g, int n) { for (int i = 0; i < n; ++i) { total += g.next() * K; } return total; }
int onto_element(Gen& g, int n) { array<int> a = [0, 0]; int k = 1; for (int i = 0; i < n; ++i) { a[k] |= g.next() * 2; } return a[k]; }
int declared(Gen& g, int n) { int acc = 0; for (int i = 0; i < n; ++i) { int t = g.next() % K; acc += t; } return acc; }
int compared(Gen& g, int n) { int acc = 0; for (int i = 0; i < n; ++i) { if (g.next() < LIMIT) { acc += 1; } } return acc; }
int bitwise(Gen& g, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc ^= g.next() * K; } return acc; }
int divided(Gen& g, int n) { int acc = 1000000; for (int i = 0; i < n; ++i) { acc /= g.next() * 2; } return acc; }
int onto_member(Gen& g, Box& b, int n) { for (int i = 0; i < n; ++i) { b.v += g.next() * K; } return b.v; }
int of_function(int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += deep(i, 1) * K; } return acc; }
int one_down(Gen& g, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += g.next() * K + 1; } return acc; }
int sized(var xs, int n) { int acc = 0; for (int i = 0; i < n; ++i) { acc += xs.size() * 2; } return acc; }
int spliced(string& s, int n) { string out = ""; for (int i = 0; i < n; ++i) { out += s.substr(i & 3, 1) + "x"; } return out.size(); }
Gen gen; Box box; Gen fresh; string word = "abcdef";
to_string(onto_name(gen, 4)) + " " + to_string(onto_name_left(gen, 4)) + " " + to_string(onto_var(gen, 4)) + " " + to_string(onto_float(gen, 3)) + " " +
	to_string(box.feed(gen, 4)) + " " + to_string(onto_program(gen, 4)) + " " + to_string(onto_element(gen, 4)) + " " + to_string(declared(gen, 4)) + " " +
	to_string(compared(fresh, 6)) + " " + to_string(bitwise(gen, 4)) + " " + to_string(divided(gen, 2)) + " " + to_string(onto_member(gen, box, 4)) + " " +
	to_string(of_function(4)) + " " + to_string(one_down(gen, 4)) + " " + to_string(sized([1, 2, 3], 4)) + " " + to_string(spliced(word, 4));)JAI";
			all(script, "350 -546 9 2626.0 980 3010 382 6 4 140 3 5530 50 6094 24 8", "a call operand under each consumer");
		});
	}
};

}

using compound_rows_tests = jai::foundry::tests::compound_rows_tests;
FOUNDRY_REGISTER(compound_rows_tests)
