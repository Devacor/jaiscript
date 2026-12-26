// An auto member variable is the member of its initializer's type, as an auto local is (`auto hp = 100;` in a class is `int hp = 100;`);
// one with no initializer takes the one type every constructor gives it, and is refused otherwise. Each case holds the interpreter, the
// vm and its reference mode to one text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class auto_member_tests : public suite {
public:
	auto_member_tests() : suite("Auto Members") {}

	enum class mode { interp, vm, reference };

	// every unit in turn on one engine: the last unit's value as text, or the first failure's text
	static std::string run_on(mode m, const std::vector<std::string>& units) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		std::string result;
		try {
			for (const std::string& unit : units) { result = e->execute(unit).to_string(); }
		} catch (const std::exception& ex) { result = std::string("throw:") + ex.what(); }
		return result;
	}

	void three(const std::vector<std::string>& units, const std::string& expected, const std::string& what) {
		const std::string interp = run_on(mode::interp, units);
		check_eq(expected, interp, what + ": the interpreter");
		check_eq(interp, run_on(mode::vm, units), what + ": the vm");
		check_eq(interp, run_on(mode::reference, units), what + ": the reference mode");
	}
	void three(const std::string& unit, const std::string& expected, const std::string& what) { three(std::vector<std::string>{unit}, expected, what); }

	// the text the same program gives with the member spelled: the auto line and its spelled twin keep every column
	void as_spelled(const std::string& with_auto, const std::string& spelled, const std::string& what) {
		const std::string expected = run_on(mode::interp, {spelled});
		check_true(expected.rfind("throw:", 0) == 0, what + ": the spelled program fails: " + expected);
		three(with_auto, expected, what);
	}

	void refused(const std::string& unit, const std::string& message, const std::string& what) {
		const std::string text = run_on(mode::interp, {unit});
		check_true(text.find(message) != std::string::npos, what + ": " + text);
		three(unit, text, what);
	}

	static std::string member_text(const std::string& name, const std::string& why) {
		return "'" + name + "': an auto member variable takes its type from its initializer, or from every constructor giving it one type (" + why +
		       "): either pair auto with an assignment to a default value, declare an exact type, or use var";
	}

	void forge_tests() override {
		test("an_initializer_types_the_member_for_reads_and_arguments", [this]() {
			three(R"JAI(
class Animal { string sound() { return "?"; } }
class Cat : Animal { string sound() override { return "mew"; } }
class Box { auto hp = 100; auto name = "box"; auto ratio = 0.5; auto pet = new Cat(); auto tags = ["a"]; }
int twice(int n) { return n * 2; }
Box b;
int h = b.hp;
string s = b.name;
float r = b.ratio;
`${twice(b.hp)} ${h} ${s.size()} ${r} ${b.pet.sound()} ${b.tags.size()} ${reflect::type_name(b.hp)} ${reflect::type_name(b.tags)}`;
)JAI", "200 100 3 0.5 mew 1 int array<string>", "reads into typed locals and arguments");
		});

		test("a_wrong_store_fails_the_load_as_the_spelled_members_does", [this]() {
			as_spelled("class Box { auto  hp = 100; }\nBox b;\nb.hp = \"s\";", "class Box { int   hp = 100; }\nBox b;\nb.hp = \"s\";", "a store of another kind");
			as_spelled("class Box {\n\tauto  hp = 100;\n\tvoid set() { hp = \"s\"; }\n}", "class Box {\n\tint   hp = 100;\n\tvoid set() { hp = \"s\"; }\n}", "a method's bare store");
			as_spelled("class Animal {} class Cat : Animal {} class Dog : Animal {}\nclass Home { auto              pet = new Cat(); }\nHome h;\nh.pet = new Dog();",
			           "class Animal {} class Cat : Animal {} class Dog : Animal {}\nclass Home { shared_ptr<Cat>   pet = new Cat(); }\nHome h;\nh.pet = new Dog();", "auto pet = new Cat() refusing a Dog");
			// through a var the store raises at run time with the spelled member's text
			as_spelled("class Box { auto  hp = 100; }\nBox b;\nvar s = \"s\";\nb.hp = s;", "class Box { int   hp = 100; }\nBox b;\nvar s = \"s\";\nb.hp = s;", "a var store at run time");
		});

		test("both_construction_paths_are_judged_against_the_member", [this]() {
			as_spelled("class Box {\n\tauto  hp = 100;\n\tBox() : hp(\"s\") {}\n}", "class Box {\n\tint   hp = 100;\n\tBox() : hp(\"s\") {}\n}", "a constructor's initializer list");
			as_spelled("class P { auto  x = 0; }\nP p = P(\"a\");", "class P { int   x = 0; }\nP p = P(\"a\");", "memberwise construction");
		});

		test("a_class_used_above_its_declaration_and_from_another_unit_reads_the_type", [this]() {
			as_spelled("void poke(Box& b) { b.hp = \"s\"; }\nclass Box { auto  hp = 100; }", "void poke(Box& b) { b.hp = \"s\"; }\nclass Box { int   hp = 100; }", "a function above the class");
			const std::string spelled = run_on(mode::interp, {"class Box { int hp = 100; }", "Box b;\nb.hp = \"s\";"});
			check_true(spelled.rfind("throw:", 0) == 0, "the spelled program fails: " + spelled);
			three(std::vector<std::string>{"class Box { auto hp = 100; }", "Box b;\nb.hp = \"s\";"}, spelled, "another unit's class");
		});

		test("a_member_without_an_initializer_or_a_constructor_is_refused", [this]() {
			refused("class Box { auto n; }", member_text("n", "no constructor"), "no constructor");
			refused("class Box { static auto n; }", member_text("n", "a static member has no constructor"), "a static member");
			refused("class Box { auto n; Box(int a) : n(a) {} Box() {} }", member_text("n", "Box() does not assign it"), "a constructor that does not assign it");
			refused("class Box { auto n; Box(bool f) { if (f) { n = 1; } } }", member_text("n", "Box(bool) does not assign it"), "an assignment only under a condition");
			refused("class Box { auto n; Box(var a) : n(a) {} }", member_text("n", "Box(var) gives var"), "an untyped parameter");
			refused("class Box { auto n; Box(int a) : n(a) {} Box(string s) : n(s) {} }", member_text("n", "Box(int) gives int, Box(string) gives string"), "two constructors that disagree");
			refused("class Box { auto n; Box(int a) : n(a) {} Box(float f) { n = f; } }", member_text("n", "Box(int) gives int, Box(float) gives float"), "int and float disagree");
		});

		test("every_constructor_giving_one_type_types_the_member", [this]() {
			three(R"JAI(
class Box {
	auto n;
	string log = "";
	Box(int a) : n(a) {}
	Box(string s) { log = to_string(n); n = s.size(); }
	Box() : Box(7) {}
	Box(const Box& o) : n(o.n) { log = "copy"; }
}
Box a = Box(5);
Box b = Box("four");
Box c;
Box d = a;
`${a.n} ${b.n} ${b.log} ${c.n} ${d.n} ${d.log} ${reflect::type_name(a.n)}`;
)JAI", "5 4 0 7 5 copy int", "a list, a top-level body store, a delegation and a copy");
			as_spelled("class Box { auto  n; Box(int a) : n(a) {} }\nBox b = Box(1);\nb.n = \"s\";", "class Box { int   n; Box(int a) : n(a) {} }\nBox b = Box(1);\nb.n = \"s\";", "the deduced member refuses a wrong store");
		});

		test("a_reload_follows_the_spelled_members_rule", [this]() {
			three(std::vector<std::string>{"class W { auto v = 5; }\nW w1;\nW w2;", "class W { auto v = \"five\"; }\n`${w1.v} ${w2.v} ${reflect::type_name(w1.v)}`;"},
			      "5 5 string", "an initializer of another type converts the live value");
			three(std::vector<std::string>{"class Box { auto n; Box(int a) : n(a) {} }\nBox b = Box(5);", "class Box { auto n; Box(string a) : n(a) {} }\n`${b.n} ${reflect::type_name(b.n)}`;"},
			      "5 string", "a constructor whose parameter changed type retypes the member");
		});
	}
};

}

using auto_member_tests = jai::foundry::tests::auto_member_tests;
FOUNDRY_REGISTER(auto_member_tests)
