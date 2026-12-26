// An `auto` declaration is its initializer's static type for every decision that reads a declaration's type: a
// container literal is the spelled container, whatever its elements are (its typed buffer, its element proofs, the spelled form's load-time
// checks), and an `auto f()` whose returns are one certain kind grafts as a function declared that kind. A literal of what only the run knows
// and an empty one keep their own rules. Every case holds the
// interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row declined every nth time where the build carries
// the lever.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class auto_static_type_tests : public suite {
public:
	auto_static_type_tests() : suite("Auto Static Type") {}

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

	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run_steps(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run_steps(which::vm, steps), label + ": vm");
		check_eq(oracle, run_steps(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// the declarations every row of the literal tests stands on
	static std::string literal_world() {
		return R"JAI(
class Mammal { int legs = 4; }
class Cat : Mammal { }
class Dog : Mammal { }
class P { float x = 1.0; int n = 0; float twice() { return x + x; } void bump() { n += 1; } }
enum Color { red, green }
class Holder { P p; shared_ptr<P> h = make_shared<P>(); shared_ptr<P> none = null; array<P> ps = [P()]; }
P made() { return P(); }
Mammal mammal() { return Cat(); }
shared_ptr<P> find(bool given) { if (given) { return make_shared<P>(); } return null; }
var anything() { return P(); }
)JAI";
	}
	static std::string literal_locals() {
		return "P p; Mammal m = Cat(); Cat c; Mammal& rm = c; const P& rp = p; shared_ptr<P> h = make_shared<P>(); shared_ptr<P> none = null; Holder o; var v = P(); var vi = 5; "
		       "array<P> ps = [P()]; array<Mammal> ms = [Cat()]; map<string, P> mp = {\"k\": P()}; array<int> xs = [1]; weak_ptr<P> wp = h; weak_ptr<Cat> wc; weak_ptr<Dog> wd; var vn = null; int i = 1; string s = \"s\"; bool b = true; math::vec2 v2 = math::vec2(1.0, 2.0); ";
	}
	// what the checker says `auto a = literal;` is: the type its refusal of `int bad = a;` names
	static std::string checked_type(const std::string& literal) {
		const std::string text = run_steps(which::vm, { literal_world() + "void go() { " + literal_locals() + "auto a = " + literal + "; int bad = a; }\ngo();" });
		const std::string lead = "declared 'int' with '";
		const size_t at = text.find(lead);
		return at == std::string::npos ? text : text.substr(at + lead.size(), text.find("'\n", at) - at - lead.size());
	}

	void forge_tests() override {
		test("a_uniform_literal_is_the_spelled_array", [this]() {
			const std::string body = R"JAI(
function sum_of(int n) -> int {
	DECL weights = [3, 1, 4, 1, 5, 9, 2, 6];
	int sum = 0;
	for (int i = 0; i < n; ++i) { sum = (sum + weights[i & 7] * i) % 1000003; }
	return sum;
}
sum_of(500);)JAI";
			auto spelled = body; spelled.replace(spelled.find("DECL"), 4, "array<int>");
			auto inferred = body; inferred.replace(inferred.find("DECL"), 4, "auto");
			all_steps({inferred}, "481566|", "the auto table");
			check_eq(run_steps(which::interp, {spelled}), run_steps(which::interp, {inferred}), "the spelled table");
			const std::string l = listing(inferred);
			check_true(l.find("ARRAY 8 typed") != std::string::npos, "the literal builds the typed buffer:\n" + l);
		});

		test("a_bad_push_fails_at_load_as_the_spelled_forms_does", [this]() {
			const std::string inferred = run_steps(which::interp, {"auto w = [1, 2];\nw.push(2.5);\nw.size();"});
			const std::string spelled = run_steps(which::interp, {"array<int> w = [1, 2];\nw.push(2.5);\nw.size();"});
			check_true(inferred.find("throw:") == 0, "the load refuses it: " + inferred);
			check_eq(spelled, inferred, "the spelled form's text");
			all_steps({"auto w = [1, 2];\nw.push(2.5);\nw.size();"}, inferred, "every backend");
		});

		test("an_auto_literal_is_the_spelled_container_for_every_element", [this]() {
			// the checker's type and the one the run locks the variable to are one type
			const std::pair<std::string, std::string> rows[] = {
				{ "[P(), P()]", "array<P>" }, { "[p, P()]", "array<P>" }, { "[made()]", "array<P>" }, { "[o.p]", "array<P>" }, { "[ps[0], mp[\"k\"]]", "array<P>" }, { "[rp]", "array<P>" },
				{ "[Cat(), Dog()]", "array<Mammal>" }, { "[m]", "array<Mammal>" }, { "[rm]", "array<Mammal>" }, { "[rm, Dog()]", "array<Mammal>" }, { "[ms[0]]", "array<Mammal>" },
				{ "[mammal()]", "array<Mammal>" }, { "[b ? Cat() : Dog()]", "array<Mammal>" },
				{ "[h, new P()]", "array<shared_ptr<P>>" }, { "[make_shared<P>()]", "array<shared_ptr<P>>" }, { "[none]", "array<shared_ptr<P>>" }, { "[h, none]", "array<shared_ptr<P>>" },
				{ "[h, null]", "array<shared_ptr<P>>" }, { "[null, null, new P(), none]", "array<shared_ptr<P>>" }, { "[null, new Cat(), new Dog()]", "array<shared_ptr<Mammal>>" },
				{ "[wp]", "array<weak_ptr<P>>" }, { "[wp, null]", "array<weak_ptr<P>>" }, { "[null, wc, wd]", "array<weak_ptr<Mammal>>" }, { "[[null], [h], []]", "array<array<shared_ptr<P>>>" },
				{ "{\"k\": h, \"j\": null}", "map<string,shared_ptr<P>>" }, { "{\"k\": null, \"j\": wp}", "map<string,weak_ptr<P>>" }, { "{\"k\": [null, h]}", "map<string,array<shared_ptr<P>>>" },
				{ "[find(false)]", "array<shared_ptr<P>>" }, { "[find(true), find(false)]", "array<shared_ptr<P>>" }, { "[o.none, o.h]", "array<shared_ptr<P>>" },
				{ "[v2]", "array<math::vec2>" }, { "[math::vec2(1.0, 2.0), v2]", "array<math::vec2>" }, { "[v2.x]", "array<float>" },
				{ "[i, i + 1]", "array<int>" }, { "[s, s.substr(0, 1)]", "array<string>" }, { "[s[0]]", "array<char>" }, { "[b, i < 2]", "array<bool>" }, { "[Color.red]", "array<Color>" },
				{ "[[P()], []]", "array<array<P>>" }, { "[ps, [P()]]", "array<array<P>>" }, { "[xs, [1]]", "array<array<int>>" }, { "[{\"a\": P()}]", "array<map<string,P>>" },
				{ "{\"k\": P(), \"j\": p}", "map<string,P>" }, { "{1: h}", "map<int,shared_ptr<P>>" }, { "{\"k\": [P()]}", "map<string,array<P>>" }, { "{\"k\": Cat(), \"j\": Dog()}", "map<string,Mammal>" },
			};
			for (const auto& [literal, type] : rows) {
				check_eq(type, checked_type(literal), "the checker's type of " + literal);
				all_steps({ literal_world() + "string go() { " + literal_locals() + "auto a = " + literal + "; var held = a; return reflect::type_name(held); }\ngo();" }, type + "|", "the run's type of " + literal);
			}
		});

		test("a_literal_of_what_only_the_run_knows_is_given_no_type_at_load", [this]() {
			const std::pair<std::string, std::string> rows[] = {
				{ "[v]", "array<P>" }, { "[P(), v]", "array<P>" }, { "[vi, 1]", "array<int>" }, { "[anything()]", "array<P>" }, { "[]", "array" }, { "[null]", "array" }, { "[null, null]", "array" }, { "[[], [null]]", "array" }, { "[h, vn]", "array<shared_ptr<P>>" },
				{ "{\"k\": v}", "map<string,P>" }, { "{\"k\": null}", "map<string,var>" }, { "{}", "map" },
			};
			for (const auto& [literal, type] : rows) {
				check_eq(std::string(literal[0] == '[' ? "array" : "map"), checked_type(literal), "the checker's type of " + literal);
				all_steps({ literal_world() + "string go() { " + literal_locals() + "auto a = " + literal + "; var held = a; return reflect::type_name(held); }\ngo();" }, type + "|", "the run's type of " + literal);
			}
			// a capture and a returned literal are plain containers: no declaration gives them a type
			all_steps({ literal_world() + "string go() { auto f = [a = [P()]]() { a.push(5); return a.size(); }; return to_string(f()); }\ngo();" }, "2|", "a capture");
			all_steps({ literal_world() + "auto given() { return [P()]; }\nint go() { auto a = given(); a.push(5); return a.size(); }\ngo();" }, "2|", "a returned literal");
		});

		test("a_null_beside_handles_is_one_of_them_and_beside_anything_else_a_mismatch", [this]() {
			all_steps({ literal_world() + "auto ps = [make_shared<P>(), null];\nint got = 0; for (auto p : ps) { got += p == null ? 1 : 10; }\nps[1] = ps[0]; got += ps[1].n;\nauto [x, y] = [ps[0], null];\n"
			            "class Team { auto members = [null, make_shared<P>()]; } Team t; t.members.push(null);\n"
			            "auto seen = {\"a\": ps[0], \"b\": null}; weak_ptr<P> w = ps[0]; auto ws = [null, w];\n"
			            "`${got} ${y == null} ${t.members.size()} ${seen[\"b\"] == null} ${ws[0].expired()} ${ws[0].lock() == null} ${ws[1].expired()}`" }, "11 true 3 true true true false|", "used");
			const std::string array = "Array 'auto' requires homogeneous elements - type mismatch at index 1", map = "Map 'auto' requires homogeneous values - type mismatch at index 1";
			const std::pair<std::string, std::string> rows[] = {
				{ "[1, null]", array }, { "[null, 1]", array }, { "[P(), null]", array }, { "[null, \"s\"]", array }, { "[wp, h]", array }, { "[[h], [wp]]", array }, { "{\"k\": null, \"j\": 1}", map },
			};
			for (const auto& [literal, text] : rows) {
				all_steps({ literal_world() + "string go() { " + literal_locals() + "try { auto a = " + literal + "; } catch (e) { return to_string(e); } return \"no error\"; }\ngo();" }, text + "|", literal);
			}
		});

		test("the_auto_form_is_refused_as_the_spelled_form_is", [this]() {
			const std::pair<std::string, std::string> rows[] = {
				{ "array<P>", "= [P(), P()]; a.push(5);" }, { "array<P>", "= [p]; a[0] = \"x\";" }, { "array<shared_ptr<P>>", "= [h]; a.push(5);" }, { "array<shared_ptr<P>>", "= [null, h]; a.push(5);" }, { "map<string, P>", "= {\"k\": P()}; a[\"z\"] = 5;" },
				{ "array<P>", "= [P()]; for (auto x : a) { x.n = 5; }" }, { "array<P>", "= [P()]; a[0].nothing();" }, { "array<array<P>>", "= [[P()]]; a[0].push(5);" },
				{ "array<math::vec2>", "= [math::vec2(1.0, 2.0)]; a.push(5);" },
			};
			for (const auto& [type, use] : rows) {
				const auto refusal = [&](const std::string& declared) {
					const std::string text = run_steps(which::vm, { literal_world() + "void go() { " + literal_locals() + "\n" + declared + " a " + use + " }\ngo();" });
					const size_t from = text.find("error: ");
					return from == std::string::npos ? text : text.substr(from, text.find('\n', from) - from);
				};
				check_true(refusal(type).find("error: ") == 0, "the spelled form is refused: " + type + " a " + use);
				check_eq(refusal(type), refusal("auto"), "auto a " + use);
			}
		});

		test("the_auto_form_compiles_and_copies_as_the_spelled_form", [this]() {
			const std::string body = R"JAI(
float run(int k) {
	DECL a = [P(), P(), P(), P()];
	float s = 0.0;
	for (int i = 0; i < k; ++i) { s += a[i & 3].x + a[i & 3].twice(); a[i & 3].n += 1; }
	return s;
}
run(100);)JAI";
			const auto words = [&](const std::string& declared) {
				std::string program = body; program.replace(program.find("DECL"), 4, declared);
				const std::string text = listing(literal_world() + program);
				const size_t at = text.find("== reg run (");
				return at == std::string::npos ? std::string() : text.substr(at, text.find("\n\n", at) - at);
			};
			check_true(!words("array<P>").empty(), "the body has a register form");
			check_eq(words("array<P>"), words("auto"), "one code");
			const std::string counted = R"JAI(
class L { static string log = ""; int n = 0; L(int k) { n = k; log += "+"; } L(const L& o) { n = o.n; log += "c"; } ~L() { log += "-"; } }
L make(int k) { return L(k); }
void go(const L& r) { L c = L(1); DECL a = [c, L(2), make(3), r]; L::log += " "; a[0].n = 9; L::log += to_string(c.n); }
L g = L(4);
go(g);
L::log;)JAI";
			const auto counts = [&](const std::string& declared) { std::string program = counted; program.replace(program.find("DECL"), 4, declared); return program; };
			all_steps({ counts("auto") }, run_steps(which::interp, { counts("array<L>") }), "one count of copies");
		});

		test("an_auto_destructuring_locks_a_name_where_the_element_s_type_is_the_depth_s", [this]() {
			const auto stored = [](const std::string& literal, const std::string& value) {
				return literal_world() + "string go() { " + literal_locals() + "auto [x, y] = " + literal + "; var w = " + value + "; try { x = w; return \"var\"; } catch (e) { return \"locked\"; } }\ngo();";
			};
			for (const std::string literal : { "[1, 2]", "[i, 2]", "[Color.red, Color.green]", "[v2, v2]", "[[P()], [p]]" }) { all_steps({ stored(literal, "\"text\"") }, "locked|", literal); }
			for (const std::string literal : { "[Cat(), mammal()]", "[P(), p]", "[v, 1]" }) { all_steps({ stored(literal, "5") }, "var|", literal); }
			all_steps({ stored("[make_shared<Cat>(), make_shared<Mammal>()]", "make_shared<Mammal>()") }, "var|", "handles");
		});

		test("an_auto_literal_over_a_name_a_later_text_binds_again_holds_what_the_name_gives", [this]() {
			all_steps({ literal_world() + "string go() { auto a = [made()]; var held = a; return reflect::type_name(held); }\ngo();", "string made() { return \"now a string\"; }\ngo();" },
			          "array<P>|array<string>|", "a function");
		});

		test("mixed_and_empty_literals_keep_their_rules", [this]() {
			all_steps({"auto e = [];\ne.push(2.5);\ne.push(\"x\");\ne.size();"}, "2|", "an empty literal stays dynamic");
			const std::string refused = run_steps(which::interp, {"function f() -> int { auto m = [1, 2.5]; return m.size(); }\nf();"});
			check_true(refused.find("cannot deduce one type for 'm' declared 'auto'") != std::string::npos, "a literal mixing types the checker knows fails the load: " + refused);
			all_steps({"function f() -> int { auto m = [1, 2.5]; return m.size(); }\nf();"}, refused, "every backend");
			const std::string mixed = run_steps(which::interp, {"function f() -> int { var half = 2.5; auto m = [1, half]; return m.size(); }\nf();"});
			check_true(mixed.find("homogeneous") != std::string::npos, "a literal mixed through a var raises its own text: " + mixed);
			all_steps({"function f() -> int { var half = 2.5; auto m = [1, half]; return m.size(); }\nf();"}, mixed, "every backend");
		});

		test("an_auto_function_grafts_by_its_returns_kind", [this]() {
			// a wrapper declared auto grafts and its callee's chain grafts inside it; a redefinition of the callee that returns another kind
			// moves the record the kind rests on, and the call is taken as it is
			const std::vector<std::string> steps = {
				R"JAI(
int inner(int x) { return x * 3 + 1; }
auto wrapper(int x) { return inner(x); }
function run(int n) -> var { var s = 0; for (int i = 0; i < n; ++i) { s = s + wrapper(i); } return s; }
run(100);)JAI",
				"float inner(int x) { return x * 0.5; }\nrun(4);",
			};
			all_steps(steps, "14950|3.0|", "the wrapper");
		});

		test("a_function_that_takes_a_classs_name_is_what_an_auto_over_its_call_holds", [this]() {
			// Shop's xs is an array, read once the argument ran; Other's is a handle, whose object is the one ahead of it
			const std::string classes = R"JAI(
class L { int n = 0; void push(int a) { n += a; } }
class Shop { array<int> xs; int f() { xs = [5]; return 1; } int count() { return xs.size(); } }
class Other { shared_ptr<L> xs = make_shared<L>(); shared_ptr<L> old = null; int f() { old = xs; xs = make_shared<L>(); return 1; } int count() { return xs.n * 10 + old.n; } }
)JAI";
			const std::string use = "auto h = Shop(); h.xs.push(h.f()); return h.count(); ";
			const std::string function = "Other Shop() { return Other(); }\n";
			all_steps({ classes + "int go() { " + use + "}\ngo();", function + "go();" }, "2|1|", "a later text's");
			all_steps({ classes + function + "int go() { " + use + "}\ngo();" }, "1|", "the same text's");
			all_steps({ classes + "class Q { static Other Shop() { return Other(); } int go() { " + use + "} }\nQ().go();" }, "1|", "a static method");
		});

		test("an_auto_over_a_construction_compiles_as_the_spelled_declaration", [this]() {
			const std::string classes = R"JAI(
class Sched { int n = 0; void after(int d) { n += d; } }
class Shop { Sched sched; array<int> xs; int below(int n) { return n; } }
)JAI";
			const std::string uses = "for (int i = 0; i < n; ++i) { h.sched.after(h.below(3)); h.xs.push(h.below(i)); } return h.sched.n * 100 + h.xs.size();";
			const auto words = [](const std::string& text) {
				std::string result;
				for (const char* name : { "== reg go (", "== reg <lambda> (" }) {
					for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1)) { result += text.substr(at, text.find("\n\n", at) - at) + "\n"; }
				}
				return result;
			};
			const std::pair<std::string, std::string> declared[] = {
				{ "Shop h = Shop();", "auto h = Shop();" },
				{ "shared_ptr<Shop> h = make_shared<Shop>();", "auto h = make_shared<Shop>();" },
				{ "shared_ptr<Shop> h = new Shop();", "auto h = new Shop();" },
				{ "shared_ptr<Shop> g = make_shared<Shop>(); auto h = g;", "auto g = make_shared<Shop>(); auto h = g;" },
			};
			for (const auto& [spelled, inferred] : declared) {
				for (const std::string& body : { " " + uses, " auto f = [&]() { " + uses + " }; return f();", " auto f = [=]() { " + uses + " }; return f();" }) {
					const auto program = [&](const std::string& declaration) { return classes + "int go(int n) { " + declaration + body + " }\ngo(20);"; };
					all_steps({ program(inferred) }, "6020|", inferred + body);
					const std::string want = words(listing(program(spelled)));
					check_true(want.find("== reg go (") != std::string::npos, "the body has a register form: " + spelled + body);
					check_eq(want, words(listing(program(inferred))), inferred + body);
				}
			}
		});
	}
};

}

using auto_static_type_tests = jai::foundry::tests::auto_static_type_tests;
FOUNDRY_REGISTER(auto_static_type_tests)
