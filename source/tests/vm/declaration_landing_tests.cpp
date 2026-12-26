#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>
#include <vector>

namespace jai::foundry::tests {

struct landed_host {
	int64_t n = 0;
};

// A declaration keeps the kind of value its site last took as it stood, and a by-value return asks for a copy constructor only of a parameter: neither may
// be seen, whatever kinds, classes and copies meet at one site
class declaration_landing_tests : public suite {
public:
	declaration_landing_tests() : suite("Declaration Landings") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::vector<std::string>& steps) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		dynamic_binder<landed_host>(*e, "Host").constructor<>().property("n", &landed_host::n).build();
		std::string result;
		for (const std::string& step : steps) {
			if (!result.empty()) { result += "#"; }
			try { result += e->execute(step).to_string(); } catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
		}
		return result;
	}

	void agrees(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, steps), label + ": interpreter");
		check_eq(expected, run(which::vm, steps), label + ": vm");
		check_eq(expected, run(which::vm_reference, steps), label + ": vm-reference");
	}

	void forge_tests() override {
		test("one_site_takes_every_kind_in_turn", [this]() {
			agrees({ R"JAI(
				class Orc { int hp = 1; }
				var any(int i) { int k = i % 6; if (k == 0) { return i; } if (k == 1) { return `s${i}`; } if (k == 2) { return [i, i + 1]; } if (k == 3) { Orc o; o.hp = i; return o; } if (k == 4) { return null; } return 'c'; }
				string show(var v) { if (v == null) { return "null"; } if (reflect::type_of(v) == "Orc") { return `Orc${v.hp}`; } return `${reflect::type_of(v)}:${v}`; }
				string run() { string r = ""; for (int i = 0; i < 13; ++i) { var v = any(i); r += show(v) + " "; } return r; }
				run() + run();
			)JAI" },
			       "int:0 string:s1 array:[2, 3] Orc3 null char:c int:6 string:s7 array:[8, 9] Orc9 null char:c int:12 "
			       "int:0 string:s1 array:[2, 3] Orc3 null char:c int:6 string:s7 array:[8, 9] Orc9 null char:c int:12 ", "every kind in a var");
		});

		test("typed_and_auto_declarations_of_calls", [this]() {
			const std::string declared = R"JAI(
				enum Dir { north, south }
				class Unit { int hp = 1; }
				class Orc : Unit { int rage = 2; }
				Orc orc(int i) { Orc o; o.hp = i; return o; }
				shared_ptr<Unit> handle(int i) { if (i % 3 == 0) { return null; } if (i % 3 == 1) { return make_shared<Orc>(); } return make_shared<Unit>(); }
				Dir dir(int i) { return i % 2 == 0 ? Dir::north : Dir::south; }
				array<int> list(int i) { return [i, i * 2]; }
				string autos() { string r = ""; for (int i = 0; i < 4; ++i) { auto o = orc(i); auto s = `t${i}`; auto h = handle(i); auto d = dir(i); auto l = list(i); o.hp += 1; l.push(9); r += `${o.hp} ${s} ${h == null} ${to_string(d)} ${l} | `; } return r; }
				string typed() { string r = ""; for (int i = 0; i < 4; ++i) { Orc o = orc(i); string s = `t${i}`; shared_ptr<Unit> h = handle(i); Dir d = dir(i); array<int> l = list(i); char c = "abcd"[i]; o.rage += i; l.push(9); r += `${o.rage} ${s} ${h == null ? 0 : h.hp} ${to_string(d)} ${l} ${c} | `; } return r; }
			)JAI";
			agrees({ declared + "autos();", "autos();" }, "1 t0 true north [0, 0, 9] | 2 t1 false south [1, 2, 9] | 3 t2 false north [2, 4, 9] | 4 t3 true south [3, 6, 9] | #"
			                                              "1 t0 true north [0, 0, 9] | 2 t1 false south [1, 2, 9] | 3 t2 false north [2, 4, 9] | 4 t3 true south [3, 6, 9] | ", "auto");
			agrees({ declared + "typed();", "typed();" }, "2 t0 0 north [0, 0, 9] a | 3 t1 1 south [1, 2, 9] b | 4 t2 1 north [2, 4, 9] c | 5 t3 0 south [3, 6, 9] d | #"
			                                              "2 t0 0 north [0, 0, 9] a | 3 t1 1 south [1, 2, 9] b | 4 t2 1 north [2, 4, 9] c | 5 t3 0 south [3, 6, 9] d | ", "typed");
		});

		test("a_subclass_at_a_bases_site_and_a_reload_that_takes_the_base_away", [this]() {
			agrees({ R"JAI(
				[[warn_mode]];
				class Unit { int hp = 1; }
				class Orc : Unit { int rage = 2; }
				var made(int i) { if (i % 2 == 0) { Unit u; u.hp = i; return u; } Orc o; o.hp = i; return o; }
				string run() { string r = ""; for (int i = 0; i < 4; ++i) { try { Unit u = made(i); r += `${u.hp}${reflect::type_name(u)} `; } catch (e) { r += "refused "; } } return r; }
				run();
			)JAI", "run();", "[[warn_mode]]; class Orc { int hp = 70; int rage = 2; }", "run();", "[[warn_mode]]; class Orc : Unit { int rage = 2; } run();" },
			       "0Unit 1Orc 2Unit 3Orc #0Unit 1Orc 2Unit 3Orc #null#0Unit refused 2Unit refused #0Unit 1Orc 2Unit 3Orc ", "a subclass, and its base gone");
		});

		test("a_locals_return_moves_and_a_parameters_return_copies", [this]() {
			agrees({ R"JAI(
				int copies = 0;
				class Copied { int n = 1; Copied() {} Copied(int k) { n = k; } Copied(const Copied& o) { n = o.n + 100; copies += 1; } }
				Copied local(int i) { Copied c(i); return c; }
				Copied param(Copied c) { return c; }
				Copied either(Copied c, bool own) { Copied d(5); if (own) { return d; } return c; }
				string run() { copies = 0; string r = ""; for (int i = 1; i < 4; ++i) { Copied a = local(i); Copied b = param(a); Copied c = either(a, i % 2 == 0); Copied d = a; r += `${a.n} ${b.n} ${c.n} ${d.n} | `; } return `${r}${copies}`; }
				run();
			)JAI", "run();" },
			       "1 201 201 101 | 2 202 5 102 | 3 203 203 103 | 14#1 201 201 101 | 2 202 5 102 | 3 203 203 103 | 14", "copies of returned locals and parameters");
		});

		test("a_reload_gives_the_returned_class_a_copy_constructor", [this]() {
			agrees({ R"JAI(
				[[warn_mode]];
				class Grown { int n = 1; }
				Grown local(int i) { Grown c; c.n = i; return c; }
				Grown param(Grown c) { return c; }
				string run() { string r = ""; for (int i = 1; i < 3; ++i) { Grown a = local(i); Grown b = param(a); r += `${a.n} ${b.n} | `; } return r; }
				run();
			)JAI", "[[warn_mode]]; class Grown { int n = 1; Grown() {} Grown(const Grown& o) { n = o.n + 100; } } run();", "[[warn_mode]]; class Grown { int n = 1; } run();" },
			       "1 1 | 2 2 | #1 201 | 2 202 | #1 1 | 2 2 | ", "a copy constructor gained and lost");
		});

		test("declared_objects_die_in_reverse_and_once", [this]() {
			agrees({ R"JAI(
				string log = "";
				class Loud { int n = 0; Loud() {} Loud(int k) { n = k; } ~Loud() { log += `~${n};`; } }
				Loud pass(Loud l) { return l; }
				string run() { log = ""; for (int i = 1; i < 4; ++i) { Loud a = Loud(i); if (i == 2) { log += "skip;"; continue; } Loud b = Loud(i * 10); log += "."; } return log; }
				run() + "|" + run();
			)JAI" },
			       ".~10;~1;skip;~2;.~30;~3;|.~10;~1;skip;~2;.~30;~3;", "destructors");
		});

		test("an_element_is_copied_and_a_host_object_is_its_own", [this]() {
			agrees({ R"JAI(
				array<array<int>> kept = [[1], [2], [3]];
				string elements() { string r = ""; for (int i = 0; i < 3; ++i) { array<int> l = kept[i]; l.push(i); var v = kept[i]; v.push(7); r += `${l} ${v} `; } return `${r}${kept}`; }
				Host host(int i) { Host h; h.n = i; return h; }
				string hosts() { string r = ""; for (int i = 0; i < 3; ++i) { Host a = host(i); auto b = host(i + 10); var c = a; a.n += 1; r += `${a.n} ${b.n} ${c.n} | `; } return r; }
				elements() + " / " + hosts();
			)JAI" },
			       "[1, 0] [1, 7] [2, 1] [2, 7] [3, 2] [3, 7] [[1], [2], [3]] / 1 10 0 | 2 11 1 | 3 12 2 | ", "elements and host objects");
		});

		test("more_declarations_than_a_function_has_rows", [this]() {
			std::string many = "string one(int i) { return `${i}`; }\nstring run() { int sum = 0;\n";
			for (int i = 0; i < 300; ++i) { many += "{ string s = one(" + std::to_string(i) + "); var v = [s.size()]; sum += v[0]; }\n"; }
			agrees({ many + "return `${sum}`; }\nrun() + \" \" + run();" }, "790 790", "600 declarations");
		});

		test("declarations_in_a_parallel_body", [this]() {
			agrees({ R"JAI(
				class Orc { int hp = 1; }
				Orc orc(int i) { Orc o; o.hp = i; return o; }
				array<int> list(int i) { return [i, i * 2]; }
				array<int> run() { array<int> out; out.resize(64); parallel_for (int i = 0; i < 64; ++i) { Orc a = orc(i); auto l = list(i); string s = `t${i}`; out[i] = a.hp + l[1] + s.size(); } return [out[0], out[9], out[10], out[63]]; }
				run();
			)JAI", "run();" },
			       "[2, 29, 33, 192]#[2, 29, 33, 192]", "a parallel body");
		});
	}
};
}

using declaration_landing_tests = jai::foundry::tests::declaration_landing_tests;
FOUNDRY_REGISTER(declaration_landing_tests)
