// Pure methods (R name(params) = 0;): a class that leaves one without an override in it or a base between is abstract, so a construction
// of it fails at load where the checker sees it and raises where it cannot; a super:: call of one is a silent no-op as a statement of
// effect-free arguments and a load error otherwise; another call that reaches one raises; a reload that makes a class with live instances
// abstract is rejected
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/jaibite.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace jai::foundry::tests {

class pure_virtual_tests : public suite {
public:
	pure_virtual_tests() : suite("Pure Virtual") {}

	static constexpr const char* k_shapes = R"JAI(class Shape { float area() = 0; string label() { return "area " + to_string(area()); } }
class Circle : Shape { float r = 1.0; Circle(float a) { r = a; } float area() override { return 3.0 * r * r; } }
class Square : Shape { }
class Three { int a() = 0; int b() = 0; int c() = 0; }
)JAI";

	static std::string printed(const std::string& a_script) {
		auto eng = make_engine();
		stdlib::register_all(eng);
		auto text = std::make_shared<std::ostringstream>();
		eng->set_output_stream(text);
		try {
			eng->execute(a_script);
		} catch (const static_check_error& err) {
			return text->str() + "load: " + err.what();
		} catch (const std::exception& ex) {
			return text->str() + "raised: " + ex.what();
		}
		return text->str();
	}

	static bool load_refuses(const std::string& a_script, const std::string& a_text) {
		const std::string result = printed(a_script);
		return result.find("load: ") == 0 && result.find(a_text) != std::string::npos;
	}

	void forge_tests() override {
		test("a_pure_method_is_declared_and_overridden", [this]() {
			check_eq(std::string("area 3.0\narea 12.0\n12.0\n"), printed(std::string(k_shapes) + R"JAI(
Shape s = Circle(1.0);
print(s.label());
shared_ptr<Shape> held = make_shared<Circle>(2.0);
print(held->label());
array<Shape> all = [Circle(2.0)];
print("{}", all[0].area());
)JAI"));
		});

		test("a_construction_of_an_abstract_class_is_refused_at_load", [this]() {
			const std::string shape = "cannot construct 'Shape': it does not implement 'area' (declared = 0 in 'Shape')";
			const std::string square = "cannot construct 'Square': it does not implement 'area' (declared = 0 in 'Shape')";
			check(load_refuses(std::string(k_shapes) + "Shape();", shape), "T()");
			check(load_refuses(std::string(k_shapes) + "var h = new Shape();", shape), "new T()");
			check(load_refuses(std::string(k_shapes) + "var h = make_shared<Square>();", square), "make_shared<T>()");
			check(load_refuses(std::string(k_shapes) + "Square q;", square), "a declaration");
			check(load_refuses(std::string(k_shapes) + "class Holder { Square held; }", square), "a by-value field");
			check(load_refuses(std::string(k_shapes) + "Three();", "cannot construct 'Three': it does not implement 'a' (declared = 0 in 'Three') and 2 other pure methods"),
			      "the first and the count");
			check(load_refuses("class A { int f() = 0; }\nclass B : A { int f() override { return 1; } }\nclass C : B { int f() override = 0; }\nC();",
			                   "cannot construct 'C': it does not implement 'f' (declared = 0 in 'C')"), "a derived class makes a method pure again");
			check_eq(std::string("1\n"), printed("class A { int f() = 0; }\nclass B : A { int f() override { return 1; } }\nclass C : B { }\nprint(\"{}\", C().f());"),
			         "an override in a base between implements it");
		});

		test("a_construction_the_checker_cannot_see_raises", [this]() {
			const std::string square = "cannot construct 'Square': it does not implement 'area' (declared = 0 in 'Shape')";
			check_eq("caught " + square + "\ncaught " + square + "\n", printed(std::string("[[warn_mode]];\n") + k_shapes + R"JAI(
try { Square q; } catch (e) { print("caught {}", e); }
try { var made = from_json<Square>("{}"); } catch (e) { print("caught {}", e); }
)JAI"));
		});

		// The load sees no class a value carries: a class reached through a var, reflect::construct, and a reload that leaves an
		// abstract class behind a value constructed through before raise each time, on every route that constructs
		test("a_construction_through_a_value_the_load_cannot_see_raises", [this]() {
			const std::string square = "cannot construct 'Square': it does not implement 'area' (declared = 0 in 'Shape')";
			check_eq("caught " + square + "\ncaught " + square + "\ncaught " + square + "\n3.0\n", printed(std::string(k_shapes) + R"JAI(
var made = Square;
for (int i = 0; i < 2; ++i) { try { var q = made(); } catch (e) { print("caught {}", e); } }
try { var r = reflect::construct("Square"); } catch (e) { print("caught {}", e); }
var round = Circle;
print("{}", round(1.0).area());
)JAI"));
			auto eng = make_engine();
			stdlib::register_all(eng);
			eng->disable(permissions::filesystem);
			auto text = std::make_shared<std::ostringstream>();
			eng->set_output_stream(text);
			const std::string path = "D:/virtual/pure/maker.jai";
			eng->execute_file_source(path, "class Shape { float area() = 0; }\nclass Box : Shape { float area() override { return 2.0; } }");
			eng->execute(R"JAI(var maker = Box;
function make() { var b = maker(); return b.area(); }
float t = 0.0;
for (int i = 0; i < 3; ++i) { t += make(); }
print("{}", t);
)JAI");
			eng->execute_file_source(path, "class Shape { float area() = 0; }\nclass Box : Shape { }");
			eng->execute(R"JAI(try { make(); } catch (e) { print("caught {}", e); }
)JAI");
			eng->execute(R"JAI([[warn_mode]];
try { var y = Box(); } catch (e) { print("caught {}", e); }
try { var z = reflect::construct("Box"); } catch (e) { print("caught {}", e); }
)JAI");
			const std::string box = "caught cannot construct 'Box': it does not implement 'area' (declared = 0 in 'Shape')\n";
			check_eq("6.0\n" + box + box + box, text->str());
		});

		// A reload that makes a base method pure, or gives it its body back, reaches a derived class's super:: call that already ran: the
		// call yields the result type's default under [[warn_mode]] while the method is pure, and runs the body once it is back
		test("a_reload_of_a_base_method_reaches_a_super_call_that_already_ran", [this]() {
			auto eng = make_engine();
			stdlib::register_all(eng);
			eng->disable(permissions::filesystem);
			auto text = std::make_shared<std::ostringstream>();
			eng->set_output_stream(text);
			const std::string path = "D:/virtual/pure/q.jai";
			eng->execute_file_source(path, "class Q { int w() { return 1; } }");
			eng->execute(R"JAI([[warn_mode]];
class S : Q { int w() override { return super::w() + 20; } }
S s;
int twice() { return s.w() + s.w(); }
print("{} {}", s.w(), twice());
)JAI");
			eng->execute_file_source(path, "class Q { int w() = 0; }");
			eng->execute(R"JAI(print("{} {}", s.w(), twice());
)JAI");
			eng->execute_file_source(path, "class Q { int w() { return 1; } }");
			eng->execute(R"JAI(print("{} {}", s.w(), twice());
)JAI");
			check_eq(std::string("21 42\n20 40\n21 42\n"), text->str());

			// the same reloads made by a host's call while a frame runs, and the body brought back by a string the host executes
			auto nested = make_engine();
			stdlib::register_all(nested);
			nested->disable(permissions::filesystem);
			auto out = std::make_shared<std::ostringstream>();
			nested->set_output_stream(out);
			engine* raw = nested.get();
			nested->add_function("reload_q", [raw, path](int pure) {
				if (pure == 1) { raw->execute_file_source(path, "class Q { int w() = 0; }\n// pure now\n"); }
				else if (pure == 0) { raw->execute_file_source(path, "class Q { int w() { return 1; } }\n// a body again, longer\n"); }
				else { raw->execute("class Q { int w() { return 1; } }\n"); }
			});
			nested->execute_file_source(path, "class Q { int w() { return 1; } }");
			nested->execute(R"JAI([[warn_mode]];
class S : Q { int w() override { return super::w() + 20; } }
S s;
int run(int step) { reload_q(step); return s.w(); }
print("{}", s.w());
print("{}", run(1));
print("{} {}", s.w(), run(0));
print("{}", run(1));
print("{} {}", run(2), s.w());
)JAI");
			check_eq(std::string("21\n20\n20 21\n20\n21 21\n"), out->str());
		});

		test("a_super_statement_of_a_pure_method_with_plain_arguments_is_a_silent_no_op", [this]() {
			check_eq(std::string("10 13 3\n"), printed(R"JAI(class Actor { int doAction(int a) = 0; void touch(int a) = 0; }
class Hero : Actor {
	int doAction(int a) override { super::doAction(a); super::touch(a + 1); return a * 2; }
	void touch(int a) override { int n = a; super::touch(n); for (int i = 0; i < 3; ++i) { super::touch(i); } }
}
Hero h;
h.touch(4);
print("{} {} {}", h.doAction(5), h.doAction(6) + 1, [1, 2, 3].size());
)JAI"));
		});

		test("a_super_call_of_a_pure_method_that_uses_its_result_or_runs_an_effect_is_refused_at_load", [this]() {
			const std::string actor = "class Actor { float area() = 0; void doAction(int a) = 0; }\nint compute() { return 1; }\n";
			check(load_refuses(actor + "class Hero : Actor { float area() override { return super::area(); } void doAction(int a) override { } }",
			                   "super::area() has no value: 'Actor::area' is pure virtual with no body; drop the call or give Actor::area a body"), "a return");
			check(load_refuses(actor + "class Hero : Actor { float area() override { float x = super::area() + 1.0; return x; } void doAction(int a) override { } }",
			                   "super::area() has no value"), "an operand and an initializer");
			check(load_refuses(actor + "class Hero : Actor { float area() override { return 1.0; } void doAction(int a) override { super::doAction(compute()); } }",
			                   "super::doAction runs no body, so its argument 'compute()' would run for nothing: 'Actor::doAction' is pure virtual"), "a call argument");
			check(load_refuses(actor + "class Hero : Actor { float area() override { return 1.0; } void doAction(int a) override { super::doAction(a++); } }",
			                   "its argument 'a++' would run for nothing"), "an increment argument");
			check(load_refuses(actor + "class Hero : Actor { float area() override { return 1.0; } void doAction(int a) override { super::doAction(a = 2); } }",
			                   "its argument 'a = ...' would run for nothing"), "an assignment argument");
		});

		test("warn_mode_downgrades_a_used_result_and_an_effect_and_the_call_runs_its_arguments", [this]() {
			check_eq(std::string("1 []\n5;\n"), printed(R"JAI([[warn_mode]];
class Base { int count(int x) = 0; string name() = 0; }
string log = "";
int note(int x) { log += to_string(x) + ";"; return x; }
class Leaf : Base {
	int count(int x) override { return super::count(note(x)) + 1; }
	string name() override { return "[" + super::name() + "]"; }
}
Leaf leaf;
print("{} {}", leaf.count(5), leaf.name());
print(log);
)JAI"));
		});

		test("a_reload_that_makes_a_base_method_pure_rechecks_the_derived_body", [this]() {
			auto eng = make_engine();
			stdlib::register_all(eng);
			eng->disable(permissions::filesystem);
			eng->execute_file_source("D:/virtual/pure/base.jai", "class Base { int f() { return 1; } }");
			eng->execute_file_source("D:/virtual/pure/leaf.jai", "class Leaf : Base { int f() override { return super::f() + 1; } }");
			std::string refused = "no error";
			try {
				eng->execute_file_source("D:/virtual/pure/base.jai", "class Base { int f() = 0; }");
			} catch (const std::exception& ex) {
				refused = ex.what();
			}
			check(refused.find("super::f() has no value: 'Base::f' is pure virtual with no body; drop the call or give Base::f a body") != std::string::npos, refused);
			check_eq(static_cast<script_int>(2), eng->execute("Leaf().f();").as<script_int>(), "the base keeps its body");
		});

		// a construction's verdict is worked out once per check: the check after a reload makes an imported base pure refuses the
		// construction at load, and the one after the base has a body again constructs it
		test("a_construction_is_judged_again_after_a_reload_makes_its_base_pure", [this]() {
			const std::filesystem::path dir = jai::foundry::test_temp_directory();
			const std::string base = (dir / "judged_base.jai").generic_string();
			const std::string leaf = (dir / "judged_leaf.jai").generic_string();
			const auto write = [](const std::string& a_path, const std::string& a_text) { std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text; };
			write(base, "class Base { int f() { return 1; } }\n");
			write(leaf, "class Leaf : Base { int g() { return 2; } }\n");
			auto eng = make_engine();
			stdlib::register_all(eng);
			eng->import_recheck_interval(0);
			auto text = std::make_shared<std::ostringstream>();
			eng->set_output_stream(text);
			const std::string imports = "import \"" + base + "\";\nimport \"" + leaf + "\";\n";
			const auto construct = [&]() {   // a load refusal runs nothing: the print shows whether the unit ran
				text->str("");
				try {
					const script_int sum = eng->execute(imports + "print(\"ran\");\nLeaf().f() + Leaf().g() + Leaf().g();").as<script_int>();
					return text->str() + std::to_string(sum);
				} catch (const static_check_error& err) {
					return text->str() + "load: " + err.what();
				} catch (const std::exception& ex) {
					return text->str() + "raised: " + ex.what();
				}
			};
			check_eq(std::string("ran\n5"), construct(), "the base has a body");
			write(base, "class Base { int f() = 0; }\n// pure now\n");
			const std::string refused = construct();
			check(refused.rfind("load: ", 0) == 0 && refused.find("cannot construct 'Leaf': it does not implement 'f' (declared = 0 in 'Base')") != std::string::npos, refused);
			write(base, "class Base { int f() { return 3; } }\n// a body again, longer than before\n");
			check_eq(std::string("ran\n7"), construct(), "the base has a body again");
		});

		test("a_call_that_reaches_a_pure_method_another_way_raises", [this]() {
			check_eq(std::string("caught 'Panel::size' is pure virtual and has no body\n"), printed(R"JAI(class Panel { Panel() { print("{}", size()); } int size() = 0; }
class Wide : Panel { int size() override { return 9; } }
try { Wide w; } catch (e) { print("caught {}", e); }
)JAI"), "a constructor calls its own class's method, which is pure");
			check(printed("class A { int f(int x) = 0; }").find("load:") == std::string::npos, "a pure method with parameters declares");
			check(printed("class A { static int f() = 0; }").find("a static method cannot be pure (= 0): it is not virtual") != std::string::npos);
			check(printed("class A { int f() = 1; }").find("expected '0' after '=': a pure method is declared R name(params) = 0;") != std::string::npos);
		});

		test("a_reload_that_makes_a_class_with_live_instances_abstract_is_rejected", [this]() {
			auto eng = make_engine();
			stdlib::register_all(eng);
			eng->disable(permissions::filesystem);
			const std::string path = "D:/virtual/pure/shapes.jai";
			eng->execute_file_source(path, "class Shape { float area() = 0; }\nclass Box : Shape { float area() override { return 2.0; } }\nBox kept = Box();");
			std::string rejected = "no error";
			try {
				eng->execute_file_source(path, "class Shape { float area() = 0; }\nclass Box : Shape { }\nBox kept = Box();");
			} catch (const std::exception& ex) {
				rejected = ex.what();
			}
			check(rejected.find("class 'Box' cannot become abstract while instances of it live: it does not implement 'area' (declared = 0 in 'Shape')") != std::string::npos, rejected);
			check_eq(2.0, eng->execute("kept.area();").as<double>(), "the class keeps its method");
			auto fresh = make_engine();
			stdlib::register_all(fresh);
			fresh->disable(permissions::filesystem);
			fresh->execute_file_source(path, "class Shape { float area() = 0; }\nclass Box : Shape { float area() override { return 2.0; } }");
			fresh->execute_file_source(path, "class Shape { float area() = 0; }\nclass Box : Shape { float area() override { return 4.0; } }");
			check_eq(4.0, fresh->execute("Box().area();").as<double>(), "a reload that leaves it concrete goes through");
		});

		test("a_pure_method_survives_a_jaibite_round_trip", [this]() {
			const std::string source = std::string("[[warn_mode]];\n") + k_shapes + R"JAI(
string out = to_string(Circle(1.0).area());
try { Square q; } catch (e) { out += " | " + e; }
out;
)JAI";
			auto saving = make_engine();
			stdlib::register_all(saving);
			const auto bytes = saving->jaibite(source).save_bytes();
			auto loading = make_engine();
			stdlib::register_all(loading);
			auto bite = loading->jaibite_load_bytes(bytes);
			check_eq(std::string("3.0 | cannot construct 'Square': it does not implement 'area' (declared = 0 in 'Shape')"), bite.execute().to_string());
		});

		// fuzz reload band seed 50158: while the program runs, the host's execute_file of a module makes Q::w pure, and a reload of another
		// module stamps the program's units again; S's super:: call stays a pure one
		test("a_base_made_pure_by_execute_file_stays_pure_to_a_super_call_when_another_module_reloads", [this]() {
			const std::filesystem::path dir = jai::foundry::test_temp_directory();
			const std::string base = (dir / "pure_rerun_base.jai").generic_string();
			const std::string other = (dir / "pure_rerun_other.jai").generic_string();
			auto eng = make_engine();
			stdlib::register_all(eng);
			eng->import_recheck_interval(0);
			engine* raw = eng.get();
			eng->add_function("put", [](const std::string& a_path, const std::string& a_text) { std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text; });
			eng->add_function("run_file", [raw](const std::string& a_path) { raw->execute_file(a_path); });
			const std::string script = R"JAI([[warn_mode]];
string base = "@B@";
string other = "@O@";
put(base, "class Q { int w() { return 1; } }\n");
import(base);
put(other, "int pure_rerun_value = 1;\n");
import(other);
class S : Q { int w() override { return super::w() + 20; } }
S s;
void step() {
	put(base, "class Q { int w() = 0; }\n// pure now\n");
	run_file(base);
	put(other, "int pure_rerun_value = 1;\n// loaded again, a longer file\n");
	import(other);
}
step();
to_string(s.w());
)JAI";
			std::string text = script;
			text.replace(text.find("@B@"), 3, base);
			text.replace(text.find("@O@"), 3, other);
			std::string result;
			try { result = eng->execute(text).to_string(); } catch (const std::exception& ex) { result = ex.what(); }
			check_eq(std::string("20"), result);
		});

		// fuzz reload band seeds 1401472 and 602992: an import makes Q::w pure, a string the host executes gives it its body back, then a reload
		// of another module checks every loaded unit again, reading Q from the import's text. What a super:: call runs is the live class's, in
		// every place one stands
		test("a_super_call_follows_the_live_base_in_every_place_it_stands", [this]() {
			struct shape { const char* name; const char* declaration; const char* use; const char* plain; const char* pure; };
			const shape shapes[] = {
				{"a method", "class S : Q { int w() override { return super::w() + 20; } }", "s.w()", "21", "20"},
				{"an overload", "class S : Q { int w() override { return super::w() + 20; } int w(int k) { return super::w() + k; } }", "s.w() + s.w(100)", "122", "120"},
				{"an overload beside one without", "class S : Q { int w() override { return super::w() + 20; } int w(string k) { return 0; } int both() { int t = 0; for (int i = 0; i < 3; ++i) { t = w() + w(\"x\"); } return t; } }", "s.both()", "21", "20"},
				{"a default", "class S : Q { int w() override { return 7; } int g(int a = super::w() + 20) { return a; } int both() { int t = 0; for (int i = 0; i < 3; ++i) { t = g(); } return t; } }", "s.g() * 100 + s.both()", "2121", "2020"},
				{"a constructor's default", "class S : Q { int w() override { return 7; } int v = 0; S(int a = super::w() + 20) { v = a; } }", "S().v", "21", "20"},
				{"a lambda's default", "class S : Q { int w() override { return 7; } int g() { auto l = [this](int a = super::w() + 20) { return a; }; return l(); } }", "s.g()", "21", "20"},
				{"a lambda", "class S : Q { int g() { auto l = [this]() { return super::w() + 20; }; return l(); } }", "s.g()", "21", "20"},
				{"a generic method", "class S : Q { int g<T>(T x) { return super::w() + 20; } }", "s.g<int>(1)", "21", "20"},
				{"a class between", "class M : Q { int m = 0; } class S : M { int g() { return super::w() + 20; } }", "s.g()", "21", "20"},
				{"a constructor", "class S : Q { int w() override { return 7; } int v = 0; S() { v = super::w() + 20; } }", "S().v", "21", "20"},
				{"a field's initializer", "class S : Q { int w() override { return 7; } int f = super::w() + 20; }", "S().f", "21", "20"},
				{"a coroutine", "class S : Q { int w() override { return 7; } coroutine int c() { yield super::w() + 20; return 0; } }", "s.c().next()", "21", "20"},
			};
			const std::filesystem::path dir = jai::foundry::test_temp_directory();
			const std::string base = (dir / "live_base.jai").generic_string();
			const std::string other = (dir / "live_other.jai").generic_string();
			const auto write = [](const std::string& a_path, const std::string& a_text) { std::ofstream(a_path, std::ios::binary | std::ios::trunc) << a_text; };
			for (const shape& each : shapes) {
				write(base, "class Q { int w() { return 1; } }\n");
				write(other, "int live_other = 1;\n");
				auto eng = make_engine();
				stdlib::register_all(eng);
				eng->import_recheck_interval(0);
				const std::string imports = "import(\"" + base + "\"); import(\"" + other + "\");\n";
				const std::string use = "to_string(" + std::string(each.use) + ");";
				eng->execute("[[warn_mode]];\n" + imports + each.declaration + "\nS s = S();");
				check_eq(std::string(each.plain), eng->execute(use).to_string(), each.name);
				write(base, "class Q { int w() = 0; }\n// pure now\n");
				eng->execute(imports);
				check_eq(std::string(each.pure), eng->execute(use).to_string(), std::string(each.name) + ", pure");
				eng->execute("class Q { int w() { return 1; } }");
				check_eq(std::string(each.plain), eng->execute(use).to_string(), std::string(each.name) + ", its body back");
				write(other, "int live_other = 2;\n// loaded again, a longer file\n");
				eng->execute(imports);
				check_eq(std::string(each.plain), eng->execute(use).to_string(), std::string(each.name) + ", another module reloaded");
			}
		});

		test("a_super_call_of_an_overloaded_name_is_pure_by_the_overload_its_arguments_count", [this]() {
			for (const std::string members : {"int w() = 0; int w(int k) { return k; }", "int w(int k) { return k; } int w() = 0;"}) {
				const std::string base = "class Q { " + members + " }\n";
				check_eq(std::string("8 5\n"), printed(base + "class S : Q { int w() override { super::w(); return 5; } int g() { return super::w(8); } }\nprint(\"{} {}\", S().g(), S().w());"), members);
				check(load_refuses(base + "class S : Q { int w() override { return super::w(); } }", "super::w() has no value"), members);
			}
		});

		test("a_cloned_engine_keeps_a_super_call_of_a_pure_method", [this]() {
			auto eng = make_engine();
			eng->execute("[[warn_mode]];\nclass Q { int w() = 0; }\nclass S : Q { int w() override { return super::w() + 20; } }\nS s;");
			check_eq(static_cast<script_int>(20), eng->clone()->execute("s.w();").as<script_int>());
			check_eq(static_cast<script_int>(20), eng->execute("s.w();").as<script_int>());
		});
	}
};

} // namespace jai::foundry::tests

using pure_virtual_tests = jai::foundry::tests::pure_virtual_tests;
FOUNDRY_REGISTER(pure_virtual_tests)
