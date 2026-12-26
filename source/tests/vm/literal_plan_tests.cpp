// A class whose field initializers are all literals, a string literal among them, is constructed from its plan: create_instance seeds
// every field and the constructor's prologue stamps rather than evaluates. Every case holds the interpreter, the vm and the
// vm-reference backend to one stated text, the vm again with a row declined every nth time where the build carries the lever, and
// asks the listing or the instance whether the plan was used.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class literal_plan_tests : public suite {
public:
	literal_plan_tests() : suite("Literal Plan") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}

	static std::string listing(const std::string& script) {
		auto e = make_for(which::vm);
		std::string out;
		e->disassembly_sink([&out](const std::string& text, const std::string&) { out += text; out += "\n"; });
		try { e->execute(script); } catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	// the instance a script's last expression yields, asked whether create_instance seeded it from its class's plan
	static bool seeded(which w, const std::string& script) {
		auto e = make_for(w);
		script_value v = e->execute(script);
		const class_instance* inst = v.peek_class_instance();
		return inst && inst->seeded_from_plan();
	}

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) { all_steps({ script }, expected + "|", label); }

	static size_t count(const std::string& text, const std::string& what) {
		size_t n = 0;
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) { ++n; }
		return n;
	}

	void forge_tests() override {
		test("each_instance_writes_its_own_string", [this]() {
			// the literal's text is every instance's start; a write through a mutator, +=, an element and a reference reaches one instance only,
			// never another, a later instance or the same literal read elsewhere
			const std::string script = R"JAI(
class Billboard {
	float x = 0.0;
	float y = 0.0;
	int frame = 0;
	string art = "ab";
	bool lit = true;
	Billboard(float px, float py) { x = px; y = py; }
}
function main() -> string {
	Billboard a = Billboard(1.0, 2.0);
	Billboard b = Billboard(3.0, 4.0);
	Billboard c = Billboard(5.0, 6.0);
	a.art += "c";
	string& rb = b.art;
	rb.to_upper();
	c.art[0] = 'X';
	string& r = a.art;
	r += "!";
	Billboard d = Billboard(7.0, 8.0);
	string lit = "ab";
	return a.art + "," + b.art + "," + c.art + "," + d.art + "," + lit + "," + to_string(d.art.size()) + "," + to_string(a.x + d.y);
}
main();)JAI";
			all(script, "abc!,AB,Xb,ab,ab,2,9.0", "four instances and the literal");
			const std::string l = listing(script);
			check_eq(size_t(1), count(l, "CTOR_LITERALS step="), "the constructor stamps its literals:\n" + l);
			check_eq(size_t(0), count(l, "FIELD_INIT"), "and initializes no field one by one:\n" + l);
			check_eq(size_t(0), count(l, "CTOR_SCOPE"), "nor opens a scope for them:\n" + l);
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				check_true(seeded(w, R"JAI(class S { string s = "q"; int n = 1; } S();)JAI"), "create_instance seeds a string default from the plan");
			}
		});

		test("a_default_initialized_string_field_is_empty_and_its_own", [this]() {
			all(R"JAI(
class D { string s; int n = 2; string t = ""; }
D a = D();
D b = D();
a.s += "x";
b.t += "y";
D c = D();
a.s + "," + b.s + "," + a.t + "," + b.t + "," + c.s + c.t + "," + to_string(c.s.size()) + "," + to_string(c.n);)JAI",
			    "x,,,y,,0,2", "an uninitialized string and an empty literal");
			const std::string l = listing(R"JAI(class D { string s; int n = 2; D(int v) { n = v; } } D(3).n;)JAI");
			check_eq(size_t(1), count(l, "CTOR_LITERALS step="), "the uninitialized string keeps the plan:\n" + l);
		});

		test("a_constructor_that_writes_the_string", [this]() {
			all(R"JAI(
class Tag {
	string name = "tag";
	int uses = 0;
	Tag(string suffix) { name += suffix; uses = name.size(); }
	Tag() { }
}
Tag a = Tag("-a");
Tag b = Tag("-bb");
Tag c = Tag();
a.name + "," + b.name + "," + c.name + "," + to_string(a.uses + b.uses + c.uses);)JAI",
			    "tag-a,tag-bb,tag,11", "the body appends to the stamped default");
			all(R"JAI(
class Init {
	string name = "dflt";
	string other = "o";
	Init(string n) : name(n) { other += name; }
}
Init a = Init("given");
Init b = Init("x");
a.name + "," + a.other + "," + b.name + "," + b.other;)JAI",
			    "given,ogiven,x,ox", "a member initializer names the field");
		});

		test("inheritance_stamps_each_level", [this]() {
			all(R"JAI(
class P {
	string p = "p";
	int pv = 0;
	P(int v) { pv = v; p += to_string(v); }
	P() { }
}
class C : P {
	string c = "c";
	C() : super(5) { c += p; }
}
class Q : P {
	string p2 = "q";
}
class R : P {
	string p = "r";
	R() : super(1) { }
}
C a = C();
C b = C();
Q q = Q();
R r = R();
a.p + "," + a.c + "," + b.c + "," + q.p + "," + q.p2 + "," + r.p + "," + to_string(a.pv + r.pv);)JAI",
			    "p5,cp5,cp5,p,q,r,6", "a base's code, then the level's literals");
		});

		test("a_reload_rebuilds_the_plan", [this]() {
			all_steps({
				R"JAI(class R { string s = "a"; int n = 1; R(int v) { n = v; } } R x = R(1); x.s;)JAI",
				R"JAI(class R { string s = "b"; int n = 1; int z = 3; R(int v) { n = v; } } R y = R(2); x.s + y.s + to_string(y.z);)JAI",
				R"JAI(int g = 4; class R { string s = to_string(g); int n = 1; R(int v) { n = v; } } R w = R(3); w.s;)JAI",
				R"JAI(class R { string s = "c"; int n = 1; R(int v) { n = v; } } R u = R(4); u.s + x.s + y.s + w.s;)JAI",
			}, "a|ab3|4|cab4|", "literal, literal, an expression, literal again");
		});

		test("copies_keep_their_own_strings", [this]() {
			all(R"JAI(
class B { string art = "ab"; int n = 1; B(int v) { n = v; } }
B a = B(1);
a.art += "!";
B b = a;
b.art += "?";
B c = B(2);
B d = c;
string& rd = d.art;
rd.to_upper();
a.art + "," + b.art + "," + c.art + "," + d.art;)JAI",
			    "ab!,ab!?,ab,AB", "the implicit copy constructor");
			all(R"JAI(
class K {
	string art = "k";
	int n = 0;
	K(int v) { n = v; }
	K(const K& other) { art = other.art + "+"; n = other.n + 1; }
}
K a = K(1);
K b = K(a);
b.art += "x";
a.art + "," + b.art + "," + to_string(b.n);)JAI",
			    "k,k+x,2", "a declared copy constructor");
		});

		test("a_parallel_region_constructs_its_own_strings", [this]() {
			// a region's constructions seed from the plan with nodes of their own; the serial construction after it still reads the literal
			all(R"JAI(
class S { string s = "ab"; int n = 1; S(int v) { n = v; } }
array<string> out = ["", "", "", "", "", ""];
parallel_for (auto& x : out) { S t = S(2); t.s += "c"; x = t.s + to_string(t.n); }
S u = S(3);
string joined = "";
for (string o : out) { joined += o + ","; }
joined + u.s + to_string(u.n);)JAI",
			    "abc2,abc2,abc2,abc2,abc2,abc2,ab3", "six workers' constructions and one after");
		});

		test("other_string_declarations_and_defaults", [this]() {
			all(R"JAI(
class V {
	var v = "var";
	auto a = "auto";
	const string k = "const";
	utf8_string u = "u8";
	array<string> names = ["n"];
}
V x = V();
V y = V();
x.v += "1";
x.a += "2";
x.u += "3";
x.names.push("m");
x.v + "," + y.v + "," + x.a + "," + y.a + "," + V::k + "," + x.u + "," + y.u + "," + to_string(x.names.size() + y.names.size());)JAI",
			    "var1,var,auto2,auto,const,u83,u8,3", "var, auto, const, utf8 and an array beside");
		});
	}
};

}

using literal_plan_tests = jai::foundry::tests::literal_plan_tests;
FOUNDRY_REGISTER(literal_plan_tests)
