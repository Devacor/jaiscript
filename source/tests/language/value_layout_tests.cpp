// Value classes ("Value classes"): the class fact and flattened leaves the VM's slot groups will hold, and
// the checker's record of which declared constructor a construction calls. Facts only: nothing here changes what a program does.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

namespace jai::foundry::tests {

class value_layout_tests : public suite {
public:
	value_layout_tests() : suite("Value Layout") {}

	// the leaves of a class as text: slot.sub:kind, a scalar's stamp named after it
	static std::string leaves_of(engine& a_engine, const std::string& a_class) {
		const auto cls = detail::engine_access::get_class_definition(a_engine, a_class);
		if (!cls) { return "no class"; }
		const auto& leaves = cls->value_leaves();
		if (leaves.empty()) { return "none"; }
		std::string result;
		for (const auto& leaf : leaves) {
			const char* kind = leaf.storage == script_value::TYPEID_INT ? "i" : leaf.storage == script_value::TYPEID_FLOAT ? "f"
			                 : leaf.storage == script_value::TYPEID_BOOL ? "b" : leaf.storage == script_value::TYPEID_CHAR ? "c" : "?";
			result += (result.empty() ? "" : " ") + std::to_string(leaf.slot) + "." + std::to_string(leaf.sub) + ":" + kind;
			if (leaf.stamp) { result += "=" + leaf.stamp->canonical_name(); }
		}
		return result;
	}

	// the declarations of one function's body: a declaration's initializer and a return's value, each a construction or not
	static std::vector<const expression*> body_values(const std::vector<declaration_ptr>& a_decls, const std::string& a_function) {
		std::vector<const expression*> result;
		for (const auto& d : a_decls) {
			if (!d || d->get_type() != node_type::function_decl || static_cast<const function_decl*>(d.get())->name != a_function) { continue; }
			for (const auto& s : static_cast<const function_decl*>(d.get())->body->declarations) {
				if (s->get_type() == node_type::variable_decl) { result.push_back(static_cast<const variable_decl*>(s.get())->initializer.get()); }
				if (s->get_type() != node_type::statement_decl) { continue; }
				const statement* st = static_cast<const statement_decl*>(s.get())->statement.get();
				if (st && st->get_type() == node_type::return_stmt) { result.push_back(static_cast<const return_stmt*>(st)->value.get()); }
			}
		}
		return result;
	}

	// per construction of the function's body, in order: "ctor/<arity>" for the constructor the checker named, "-" for none
	static std::string constructors_named(const std::string& a_source, const std::string& a_function, bool a_proofs = true) {
		auto e = make_engine();
		auto* symbolizer = detail::engine_access::get_symbolizer(*e);
		lexer lex(a_source, symbolizer);
		auto tokens = lex.tokenize();
		parser p(tokens, symbolizer, e.get(), detail::engine_access::get_registered_template_types(*e));
		auto parsed = p.parse();
		if (!parsed.has_value()) { return "parse error"; }
		detail::check_options options;
		options.proofs = a_proofs ? detail::check_options::proofs_t::stamp : detail::check_options::proofs_t::clear;
		(void)detail::run_static_check(*e, parsed.value(), nullptr, options);
		std::string result;
		for (const expression* v : body_values(parsed.value(), a_function)) {
			std::shared_ptr<const function_decl> named;
			if (v && v->get_type() == node_type::call_expr) { named = static_cast<const call_expr*>(v)->proven_constructor_decl.lock(); }
			else if (v && v->get_type() == node_type::new_expr) { named = static_cast<const new_expr*>(v)->proven_constructor_decl.lock(); }
			else { continue; }
			result += (result.empty() ? "" : " ") + (named ? "ctor/" + std::to_string(named->parameters.size()) +
			          (named->parameters.empty() || !named->parameters[0].type ? "" : ":" + named->parameters[0].type->canonical_name()) : std::string("-"));
		}
		return result;
	}

	void forge_tests() override {
		test("a_class_of_scalar_fields_is_a_value_class_of_one_leaf_a_field", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->execute(R"(
				enum Mode { a, b }
				class P { int x = 0; float y = 0.0; bool on = false; char c = 'a'; Mode m = Mode.a; }
			)");
			check_eq(std::string("0.0:i=int 1.0:f=float 2.0:b=bool 3.0:c=char 4.0:i=Mode"), leaves_of(*e, "P"));
		});

		test("vector_fields_and_value_class_fields_flatten_depth_first", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			e->execute(R"(
				class V { float x = 0.0; float y = 0.0; }
				class B { math::vec2 p; math::ivec3 q; float w = 0.0; }
				class H { V at; V dir; int n = 0; }
				class G { H h; math::color tint; }
			)");
			check_eq(std::string("0.0:f 0.1:f 1.0:i 1.1:i 1.2:i 2.0:f=float"), leaves_of(*e, "B"));
			check_eq(std::string("0.0:f=float 0.1:f=float 1.0:f=float 1.1:f=float 2.0:i=int"), leaves_of(*e, "H"));
			check_eq(std::string("0.0:f=float 0.1:f=float 0.2:f=float 0.3:f=float 0.4:i=int 1.0:f 1.1:f 1.2:f 1.3:f"), leaves_of(*e, "G"));
		});

		test("a_leaf_class_with_a_base_is_a_value_class_and_its_base_is_not", [this]() {
			auto e = make_engine();
			e->execute("class A { int a = 0; } class D : A { float d = 0.0; }");
			check_eq(std::string("0.0:i=int 1.0:f=float"), leaves_of(*e, "D"));
			check_eq(std::string("none"), leaves_of(*e, "A"));
		});

		test("a_counted_field_a_handle_a_destructor_a_copy_constructor_or_an_assignment_keeps_a_class_boxed", [this]() {
			auto e = make_engine();
			e->execute(R"(
				class S { string name = ""; }
				class R { shared_ptr<S> s = null; }
				class U { var v = 0; }
				class L { array<int> xs; }
				class T { int x = 0; ~T() {} }
				class K { int x = 0; K() {} K(const K& o) { x = o.x; } }
				class Q { int x = 0; void operator=(const Q& o) { x = o.x; } }
				class N { T t; }
				class E { }
			)");
			for (const char* name : {"S", "R", "U", "L", "T", "K", "Q", "N", "E"}) { check_eq(std::string("none"), leaves_of(*e, name), name); }
		});

		test("a_subclass_loaded_later_ends_the_fact_at_the_next_definition_epoch", [this]() {
			auto e = make_engine();
			e->execute("class A { int a = 0; } class O { A inner; }");
			check_eq(std::string("0.0:i=int"), leaves_of(*e, "A"));
			check_eq(std::string("0.0:i=int"), leaves_of(*e, "O"));
			e->execute("class A2 : A { int b = 0; }");
			check_eq(std::string("none"), leaves_of(*e, "A"));
			check_eq(std::string("none"), leaves_of(*e, "O"));
			check_eq(std::string("0.0:i=int 1.0:i=int"), leaves_of(*e, "A2"));
		});

		test("the_checker_names_the_one_constructor_a_construction_calls", [this]() {
			const std::string source = R"(
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } }
				class W { int n = 0; W(int a) { n = a; } W(string s) { n = s.size(); } }
				V make(float a) {
					V v = V(a, 1.0);
					W w = W(3);
					W t = W("text");
					shared_ptr<V> h = new V(a, 2.0);
					return V(v.x, a);
				}
			)";
			check_eq(std::string("ctor/2:float ctor/1:int ctor/1:string ctor/2:float ctor/2:float"), constructors_named(source, "make"));
		});

		test("a_construction_the_checker_cannot_pin_to_one_constructor_names_none", [this]() {
			const std::string source = R"(
				class V { float x = 0.0; float y = 0.0; V(float a, float b) { x = a; y = b; } }
				class D { int a = 0; int b = 0; D(int x, int y = 2) { a = x; b = y; } }
				class E { int a = 0; }
				V make(var u, V w) {
					V v = V(u, 1.0);
					V c = V(w);
					D d = D(1);
					E e = E();
					return V(1.0, 2.0);
				}
			)";
			check_eq(std::string("- - - - ctor/2:float"), constructors_named(source, "make"));
			check_eq(std::string("- - - - -"), constructors_named(source, "make", false));
		});
	}
};

} // namespace jai::foundry::tests

using value_layout_tests = jai::foundry::tests::value_layout_tests;
FOUNDRY_REGISTER(value_layout_tests)
