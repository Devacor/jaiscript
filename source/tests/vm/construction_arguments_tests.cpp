#include "../case_table.hpp"

#include <jaiscript/core/engine.hpp>
#include <jaiscript/testing/foundry.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// What a construction is given (a local, an element, a map's entry, a field, a call's result), by what its field or parameter takes, by how it is
// spelled: every backend makes the same copies, and neither side sees the other's later writes
class construction_arguments_tests : public suite {
	struct kind { std::string type, made, shown, changed, initial; };
	struct form { std::string name, members, built; };

	static std::string put(std::string text, char mark, const std::string& with) {
		for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + with.size())) { text.replace(at, 1, with); }
		return text;
	}

	static std::string program(const kind& k, const form& f) {
		const std::string field = k.type + " v" + k.initial + "; " + k.type + " w" + k.initial + "; int n = 7;";
		std::string out = "enum E { a, b }; class P { int x = 0; int y = 0; } class D { int n = 0; D(int i) { n = i; } ~D() { print(`~${n}`); } } "
			"class C { int n = 0; C(int i) { n = i; } C(const C& o) { n = o.n; print(`copy ${n}`); } } "
			"class H { " + k.type + " f" + k.initial + "; } class R { " + field + " " + put(f.members, 'T', k.type) + " } "
			+ k.type + " made(int i) { return " + k.made + "; }\n";
		int at = 0;
		std::string calls;
		for (const auto& [setup, named, other] : std::vector<std::array<std::string, 3>>{
			{"T s = " + k.made + "; T o = " + k.made + ";", "s", "o"},
			{"array<T> xs; xs.push(" + k.made + "); xs.push(" + k.made + ");", "xs[0]", "xs[1]"},
			{"map<string, T> m; m[\"a\"] = " + k.made + "; m[\"b\"] = " + k.made + ";", "m[\"a\"]", "m[\"b\"]"},
			{"H h; h.f = " + k.made + "; H g; g.f = " + k.made + ";", "h.f", "g.f"},
			{"", "made(i)", "made(i + 1)"},
		}) {
			const std::string source = "s" + std::to_string(at++);
			out += "void " + source + "(int i) { " + put(setup, 'T', k.type) + " " + put(put(f.built, '@', named), '#', other) + " print(`" + put(k.shown, '@', "r.v") + "`); ";
			if (!setup.empty()) { out += put(k.changed, '@', named) + " print(`" + put(k.shown, '@', "r.v") + " " + put(k.shown, '@', named) + "`); "; }
			out += put(k.changed, '@', "r.v") + " print(`" + put(k.shown, '@', setup.empty() ? "r.v" : named) + "`);" + " }\n";
			calls += source + "(i); ";
		}
		return out + "for (int i = 0; i < 4; ++i) { " + calls + "}\n";
	}

	static std::string run(const std::string& code, backend_type backend, bool reference) {
		auto e = make_default_engine();
		e->set_backend(backend);
		if (reference) { e->vm_reference_mode(true); }
		return printed_output(*e, code);
	}

public:
	construction_arguments_tests() : suite("Construction Arguments") {}

	void forge_tests() override {
		test("every_argument_by_every_form", [this]() {
			const std::vector<kind> kinds{
				{"int", "i + 3", "${@}", "@ = 90;", ""},
				{"float", "i + 0.5", "${@}", "@ = 90.5;", ""},
				{"string", "`s${i}`", "${@}", "@ += \"!\";", ""},
				{"E", "i % 2 == 0 ? E::a : E::b", "${@}", "@ = E::b;", ""},
				{"shared_ptr<P>", "make_shared<P>(i, 1)", "${@.x}/${@.use_count()}", "@.x += 50;", ""},
				{"P", "P{i, 1}", "${@.x}", "@.x += 50;", ""},
				{"D", "D(i)", "${@.n}", "@.n += 50;", " = D(0)"},
				{"C", "C(i)", "${@.n}", "@.n += 50;", " = C(0)"},
				{"array<int>", "[i, 1]", "${@}", "@.push(77);", ""},
				{"map<string, int>", "{\"k\": i}", "${@}", "@[\"z\"] = 1;", ""},
			};
			const std::vector<form> forms{
				{"braces", "", "R r{@, #};"},
				{"make_shared", "", "auto r = make_shared<R>(@, #, i);"},
				{"pushed", "", "array<R> rs; rs.push(R{@, #}); R& r = rs[0];"},
				{"by value", "R(T a, T b) { v = a; w = b; }", "R r(@, #);"},
				{"by const reference", "R(const T& a, const T& b, int k) { v = a; w = b; n = k; }", "R r(@, #, i);"},
				{"initializers", "R(T a, T b) : v(a), w(b) {}", "R r{@, #};"},
			};
			std::string failures;
			for (const auto& k : kinds) {
				for (const auto& f : forms) {
					const std::string code = program(k, f);
					const std::string oracle = run(code, backend_type::interpreter, false);
					for (const bool reference : {false, true}) {
						const std::string got = run(code, backend_type::vm, reference);
						if (got != oracle || got.rfind("ERROR", 0) == 0) { failures += k.type + ", " + f.name + (reference ? " (reference)" : "") + "\n" + code + "\n" + got + "\ninterpreter:\n" + oracle + "\n"; }
					}
				}
			}
			check_true(failures.empty(), failures.substr(0, 4000));
		});

		// C++17: a temporary that initializes a slot is that object, and a copy taken where the argument was evaluated is one too
		test("an_aggregate_makes_no_second_copy", [this]() {
			const std::string classes = "class D { int n = 0; D(int i) { n = i; } ~D() { print(`~${n}`); } } class C { int n = 0; C(int i) { n = i; } C(const C& o) { n = o.n; print(`copy ${n}`); } } "
				"class R { D v = D(0); D w = D(0); } class S { C v = C(0); C w = C(0); } D made(int i) { return D(i); } ";
			for (const auto& [code, shown] : std::vector<std::pair<std::string, std::string>>{
				{"void f() { R r{D(1), made(2)}; print(\"built\"); } f();", "built\n~2\n~1"},
				{"void f(array<D>& xs) { R r{xs[0], xs[1]}; print(\"built\"); } array<D> own = [D(1), D(2)]; print(\"own\"); f(own); print(\"end\"); own[0].n = 8; own[1].n = 9;", "own\nbuilt\n~2\n~1\nend"},
				{"void f(D& a, D& b) { R r{a, b}; print(\"built\"); } D a(1); D b(2); f(a, b); print(\"end\");", "built\n~2\n~1\nend"},
				{"void f() { S s{C(1), C(2)}; print(\"built\"); } f();", "built"},
				{"void f(array<C>& cs) { S s{cs[0], cs[1]}; print(\"built\"); } array<C> own; own.push(C(1)); own.push(C(2)); print(\"own\"); f(own);", "own\ncopy 1\ncopy 2\nbuilt"},
			}) {
				for (const auto backend : {backend_type::vm, backend_type::interpreter}) {
					const std::string got = run(classes + code, backend, false);
					check_true(got.find(shown) != std::string::npos, code + "\n" + got);
				}
			}
		});

		test("an_aggregate_copies_a_local_of_a_program_block_once", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"{ C s(3); H h{s}; print(h.f.n); }", "copy 3\n3"},
				{"{ C s(3); H h(s); print(h.f.n); }", "copy 3\n3"},
				{"{ C s(3); var h = H{s}; print(h.f.n); }", "copy 3\n3"},
				{"{ C s(3); var h = new H{s}; print(h.f.n); }", "copy 3\n3"},
				{"{ C s(3); { C s(4); H h{s}; print(h.f.n); } H h{s}; print(h.f.n); }", "copy 4\n4\ncopy 3\n3"},
				{"for (int i = 0; i < 2; ++i) { C s(i); H h{s}; print(h.f.n); }", "copy 0\n0\ncopy 1\n1"},
			}, "class C { int n = 0; C() {} C(int i) { n = i; } C(const C& o) { n = o.n; print(`copy ${n}`); } } class H { C f; }\n");
		});

		test("an_enum_takes_a_semicolon_as_a_class_does", [this]() {
			for (const auto backend : {backend_type::vm, backend_type::interpreter}) {
				check_eq(std::string("4 1 2"), run("enum A { x = 4 }; namespace n { enum B { y = 1 }; } class Q { enum F { z = 2 }; int k = 0; }; print(`${A::x + 0} ${n::B::y + 0} ${Q::F::z + 0}`);", backend, false));
			}
		});
	}
};

}

using construction_arguments_tests = jai::foundry::tests::construction_arguments_tests;
FOUNDRY_REGISTER(construction_arguments_tests)
