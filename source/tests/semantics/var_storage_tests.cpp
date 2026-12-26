#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// docs/site/guide/03-value-semantics.html "Reference declarations": a store through a reference obeys the declared type of the storage it
// names. An element, a map entry or a field with no type of its own is a var, whatever it holds. The same answer on every backend
class var_storage_tests : public suite {
public:
	var_storage_tests() : suite("Var Storage") {}

	void forge_tests() override {
		test("a_compound_store_through_a_reference_to_var_storage_takes_any_result", [this]() {
			answers({
				{"var a = [3]; var& r = a[0]; r *= 0.5;", "to_string(a)", "[1.5]"},
				{"array<var> a = [3]; var& r = a[0]; r *= 0.5;", "to_string(a)", "[1.5]"},
				{"var a = [3, 5]; for (var& r : a) { r *= 0.5; }", "to_string(a)", "[1.5, 2.5]"},
				{"array<var> a = [3, 5]; for (auto& r : a) { r *= 0.5; }", "to_string(a)", "[1.5, 2.5]"},
				{"var m = {\"a\": 3}; var& r = m[\"a\"]; r *= 0.5;", "to_string(m[\"a\"])", "1.5"},
				{"var m = {\"a\": 3}; for (auto& [k, v] : m) { v *= 0.5; }", "to_string(m[\"a\"])", "1.5"},
				{"F p; var& r = p.v; r *= 0.5;", "to_string(p.v)", "1.5"},
				{"F p; p.by_this();", "to_string(p.v)", "1.5"},
				{"F p; p.by_name();", "to_string(p.v)", "1.5"},
				{"var p = new F(); var& r = p.v; r *= 0.5;", "to_string(p.v)", "1.5"},
				{"var a = [3]; var& r = a[0]; var& s = r; s *= 0.5;", "to_string(a)", "[1.5]"},
				{"var a = [3]; scale(a[0], 0.5);", "to_string(a)", "[1.5]"},
				{"var a = [3]; auto f = [&a]() { var& r = a[0]; r *= 0.5; }; f();", "to_string(a)", "[1.5]"},
				{"var a = [6]; var& r = a[0]; r %= 2.5;", "to_string(a)", "[1.0]"},
				{"var a = [6]; var& r = a[0]; r /= 4.0; r += 1;", "to_string(a)", "[2.5]"},
				{"var a = [Co::red]; var& r = a[0]; r += 1;", "to_string(a) + reflect::type_of(a[0])", "[1]int"},
				{"var a = ['a']; var& r = a[0]; r += 1;", "to_string(a)", "[98]"},
				{"var a = ['a']; var& r = a[0]; r++;", "to_string(a)", "[98]"},
				{"array<var> a = ['b']; for (var& r : a) { --r; }", "to_string(a)", "[97]"},
				{"F p; var& r = p.c; ++r;", "to_string(p.c)", "98"},
				{"var a = [T()]; var& r = a[0]; r += 2;", "to_string(a)", "[\"text\"]"},
				{"array<var> a = [new T()]; var& r = a[0]; r += 2;", "to_string(a)", "[\"text\"]"},
				{"var a = [new U()]; var& r = a[0]; r += 2;", "reflect::type_name(a[0])", "T"},
			});
		});
		test("a_type_keeps_the_twin_a_var_holds_its_values_as", [this]() {
			using access = jai::detail::engine_access;
			auto eng = engine_of(backend_type::vm);
			eng->execute("class U { int n = 1; } enum Co { red, blue } shared_ptr<U> h = make_shared<U>(); array<int> a = [1]; map<string, int> m = {\"k\": 1}; var held = h; held = a; held = m; held = Co::red;");
			auto other = eng->clone([](engine& target) { jai::stdlib::register_all(target); });
			const auto types = [](engine& a_engine) {
				type_info* const whole = access::get_type_info_int(a_engine);
				return std::vector<type_info*>{ access::get_type_info_shared_ptr(a_engine, access::get_type_info_object(a_engine, std::string("U"))), access::get_type_info_array(a_engine, whole),
				                                access::get_type_info_map(a_engine, access::get_type_info_string(a_engine), whole), access::get_type_info_object(a_engine, std::string("Co"))->enum_value_type };
			};
			const auto mine = types(*eng), its = types(*other);
			for (size_t i = 0; i < mine.size(); ++i) {
				type_info* const twin = access::get_type_info_var(*eng, mine[i]);
				check_true(twin && twin != mine[i] && (i == 0 ? twin->dynamic_pointee : twin->dynamic_slot), std::to_string(i));
				check_true(mine[i]->var_type == twin && access::get_type_info_var(*eng, twin) == twin, std::to_string(i) + ", kept");
				type_info* const cloned = its[i] ? access::get_type_info_var(*other, its[i]) : nullptr;
				check_true(cloned && cloned != twin && cloned != its[i], std::to_string(i) + ", a clone's");
			}
		});
		test("a_loop_of_them_answers_like_one", [this]() {
			answers({
				{"void run(var& b) { for (var& r : b) { r += 1; r *= 0.5; } } var a = []; for (int i = 0; i < 3000; ++i) { a.push(4); } run(a);", "to_string(a[2999])", "2.5"},
				{"string run() { var a = []; for (int i = 0; i < 3000; ++i) { a.push(3); } for (int i = 0; i < 3000; ++i) { var& r = a[i]; if (i > 2990) { r *= 0.5; } else { r *= 2; } } return to_string(a[2999]) + \" \" + to_string(a[0]); }", "run()", "1.5 6"},
				{"string run() { F p; var& r = p.v; for (int i = 0; i < 3000; ++i) { if (i == 2990) { r *= 0.5; } else { r += 1; } } return to_string(p.v); }", "run()", "1505.5"},
				{"string run() { var a = [3]; for (int i = 0; i < 3000; ++i) { scale(a[0], 1); } scale(a[0], 0.5); return to_string(a); }", "run()", "[1.5]"},
			});
		});
		test("a_typed_storage_goes_on_refusing", [this]() {
			answers({
				{"int hp = 3; var& r = hp; r *= 0.5;", "to_string(hp)", "ERR Cannot assign float to 'r' (declared int&)"},
				{"char c = 'a'; var& r = c; r++;", "to_string(c)", "ERR Cannot assign int to 'r' (declared char)"},
				{"array<int> a = [3]; var& r = a[0]; r *= 0.5;", "to_string(a)", "ERR Cannot assign 'float' to element of type 'int'"},
				{"array<int> a = [3]; for (var& r : a) { r *= 0.5; }", "to_string(a)", "ERR Cannot assign 'float' to element of type 'int'"},
				{"F p; var& r = p.n; r *= 0.5;", "to_string(p.n)", "ERR Cannot assign float to field 'n' of F (declared int)"},
				{"var a = [3]; int& r = a[0]; var h = 0.5; r *= h;", "to_string(a)", "ERR Cannot assign float to 'r' (declared int&)"},
				{"var a = [Co::red]; Co& r = a[0]; var n = 1; r += n;", "to_string(a)", "ERR Cannot assign int to 'r' (declared Co&)"},
				{"var a = ['a']; char& r = a[0]; var n = 1; r += n;", "to_string(a)", "ERR Cannot assign int to 'r' (declared char&)"},
				{"var a = [new U()]; shared_ptr<U>& r = a[0]; var n = 1; r += n;", "to_string(a)", "ERR Cannot assign T to 'r' (declared shared_ptr<U>&)"},
				{"var a = [3]; var& r = a[0]; r += \"x\";", "to_string(a)", "ERR Cannot apply '+=' to int and string"},
				{"var a = [9223372036854775807]; var& r = a[0]; r += 1;", "to_string(a)", "ERR Integer overflow in '+='"},
			});
		});
		// docs/site/guide/02-type-ladder.html "auto copies a value": only a literal is given a type
		test("an_auto_copy_of_a_container_has_the_type_its_source_declares", [this]() {
			answers({
				{"array<var> a = [1, \"q\"]; auto x = a; x.push(2.5); a.clear();", "reflect::type_name(x) + to_string(x)", "array<var>[1, \"q\", 2.5]"},
				{"array<var> a = [1, 2]; auto x = a; x.push(\"s\"); x[0] = 0.5;", "reflect::type_name(x) + to_string(x)", "array<var>[0.5, 2, \"s\"]"},
				{"map<string, var> m = {\"a\": 1, \"b\": \"q\"}; auto x = m; x[\"a\"] = \"s\";", "reflect::type_name(x) + to_string(x[\"a\"]) + to_string(m[\"a\"])", "map<string,var>s1"},
				{"map<var, int> m = {\"a\": 1}; m[3] = 2; auto x = m;", "reflect::type_name(x) + to_string(x.size())", "map<var,int>2"},
				{"H h; auto x = h.xs; auto y = h.m; x.push(\"s\"); y[\"b\"] = \"s\";", "reflect::type_name(x) + reflect::type_name(y) + to_string(h.xs)", "array<var>map<string,var>[1, 2]"},
				{"auto x = made(); x.push(\"s\");", "reflect::type_name(x) + to_string(x)", "array<var>[1, 2, \"s\"]"},
				{"array<array<var>> g = [[1, \"q\"], []]; auto x = g; auto y = g[0]; y.push(2.5);", "reflect::type_name(x) + reflect::type_name(y) + to_string(y)", "array<array<var>>array<var>[1, \"q\", 2.5]"},
				{"map<string, array<var>> g = {\"k\": [1, \"q\"]}; auto x = g; auto y = g[\"k\"];", "reflect::type_name(x) + reflect::type_name(y)", "map<string,array<var>>array<var>"},
				{"", "by_value([1, 2]) + by_value([1, \"q\"]) + by_generic<var>([1, \"q\"])", "array<var>[1, 2, \"s\"]array<var>[1, \"q\", \"s\"]array<var>"},
				{"array<var> a = [1, \"q\"]; auto x = array::slice(a, 0, 2);", "reflect::type_name(x) + to_string(x)", "array<var>[1, \"q\"]"},
				{"array<var> a = [1, 2]; auto x = a; string r = \"\"; try { var s = \"s\"; x = s; } catch (e) { r = \"refused\"; }", "r", "refused"},
				{"array<Base> a = [Derived(), Derived()]; auto x = a; x.push(Base());", "reflect::type_name(x) + to_string(x.size())", "array<Base>3"},
				{"array<shared_ptr<Base>> a = [new Derived()]; auto x = a; x.push(new Base());", "reflect::type_name(x) + to_string(x.size())", "array<shared_ptr<Base>>2"},
				{"array<array<int>> a = [[], []]; auto x = a;", "reflect::type_name(x)", "array<array<int>>"},
				{"string run() { int n = 0; for (int i = 0; i < 3000; ++i) { array<var> a = [i, 2]; auto x = a; x.push(\"s\"); n += x.size(); } return to_string(n); }", "run()", "9000"},
			});
		});
		test("an_auto_initialized_by_no_literal_takes_the_container_as_it_is", [this]() {
			answers({
				{"array<var> a = [1, \"q\"]; bool c = true; auto x = c ? a : [3, 4]; x.push(2.5);", "to_string(x)", "[1, \"q\", 2.5]"},
				{"array<var> a = [1, \"q\"]; bool c = false; auto x = c ? a : [3, 4]; x.push(\"s\");", "to_string(x)", "[3, 4, \"s\"]"},
				{"array<var> a = [1, \"q\"]; auto x = a ?? [1]; x.push(2.5);", "to_string(x)", "[1, \"q\", 2.5]"},
				{"array<var> a = [1, \"q\"]; auto x = array::map(a, (var e) => e); x.push(2.5);", "to_string(x)", "[1, \"q\", 2.5]"},
				{"array<int> a = [1, 2]; bool c = true; auto x = c ? a : [3, 4]; auto y = c ? [3, 4] : a;", "reflect::type_name(x) + reflect::type_name(y)", "array<int>array<int>"},
				{"map<string, int> m = {\"a\": 1}; bool c = false; auto x = c ? m : {\"b\": 2};", "reflect::type_name(x)", "map<string,int>"},
				{"", "map_by_value({\"a\": 1})", "map<string,int>"},
			});
		});
		test("an_auto_over_a_library_calls_array_takes_the_type_its_values_share", [this]() {
			answers({
				{"array<int> a = [5, 3]; auto x = array::map(a, e => e % 3); auto y = array::map(a, e => e > 4); auto z = array::map(a, e => [e]);", "reflect::type_name(x) + reflect::type_name(y) + reflect::type_name(z)", "array<int>array<bool>array<array<int>>"},
				{"array<int> a = [5, 3]; auto x = array::map(a, e => e % 3); var s = \"s\"; x.push(s);", "to_string(x)", "ERR Cannot push 'string' to array<int>"},
				{"array<int> a = [5, 3]; auto x = array::map(a, [](int e) { if (e > 4) { return \"a\"; } return 1; }); x.push(2.5);", "reflect::type_name(x) + to_string(x)", "array<var>[\"a\", 1, 2.5]"},
				{"array<int> a = [5, 3]; auto x = array::map(a, e => e > 4 ? [\"a\"] : [1]); x.push(2.5);", "to_string(x)", "[[\"a\"], [1], 2.5]"},
				{"array<int> a = [0, 2]; auto x = array::map(a, (int e) => { if (e > 1) { return 1; } });", "to_string(x)", "[null, 1]"},
				{"array<int> a = [5, 3]; auto x = array::map(a, [](int e) -> var { return e; }); x.push(\"s\");", "reflect::type_name(x) + to_string(x)", "array<var>[5, 3, \"s\"]"},
				{"array<int> a = [5, 3]; var f = [](int e) -> var { return e; }; auto x = array::map(a, f); x.push(\"s\");", "reflect::type_name(x) + to_string(x)", "array<var>[5, 3, \"s\"]"},
				{"array<int> a = [5, 3]; array<int> x = array::map(a, [](int e) -> var { return e; }); var y = array::map(a, [](int e) -> var { return e; }); y.push(\"s\");", "reflect::type_name(x) + to_string(y)", "array<int>[5, 3, \"s\"]"},
				{"array<int> a = []; auto x = array::map(a, e => e % 3); auto y = array::map(a, [](int e) -> int { return e; }); x.push(\"s\");", "to_string(x) + reflect::type_name(y)", "[\"s\"]array<int>"},
				{"array<int> a = [5, 3]; bool c = true; auto x = c ? array::map(a, e => e % 3) : [7]; auto y = c ? array::map(a, [](int e) { if (e > 4) { return \"a\"; } return 1; }) : [7];", "reflect::type_name(x) + to_string(y)", "array<int>[\"a\", 1]"},
				{"var v = [2, 1]; auto x = array::sort(v); var w = [1, \"q\"]; auto y = array::reverse(w);", "reflect::type_name(x) + to_string(y)", "array<int>[\"q\", 1]"},
			});
		});
		test("a_row_of_an_auto_literal_that_has_a_type_keeps_it", [this]() {
			answers({
				{"array<var> a = [1, \"q\"]; auto x = [a, a]; x[0].push(2.5);", "reflect::type_name(x) + to_string(x) + to_string(a)", "array<array<var>>[[1, \"q\", 2.5], [1, \"q\"]][1, \"q\"]"},
				{"array<var> a = [1, \"q\"]; auto x = [[a], []];", "reflect::type_name(x)", "array<array<array<var>>>"},
				{"array<var> a = [1, \"q\"]; auto x = [a, [2, 3], []]; x[1].push(\"s\");", "reflect::type_name(x) + to_string(x[1])", "array<array<var>>[2, 3, \"s\"]"},
				{"array<var> a = [1, \"q\"]; array<int> b = [2]; auto x = [b, a];", "reflect::type_name(x) + to_string(x)", "array<array<var>>[[2], [1, \"q\"]]"},
				{"array<var> a = [1, \"q\"]; map<string, var> m = {\"k\": 1, \"l\": \"s\"}; auto x = {\"a\": a}; auto y = [m];", "reflect::type_name(x) + reflect::type_name(y)", "map<string,array<var>>array<map<string,var>>"},
				{"array<Base> a = [Derived()]; auto x = [a];", "reflect::type_name(x)", "array<array<Base>>"},
				{"array<array<int>> a = [[], []]; auto x = [a];", "reflect::type_name(x)", "array<array<array<int>>>"},
				{"", "rows([1, \"q\"])", "array<array<var>>"},
			});
		});
		test("an_auto_literal_still_takes_one_type", [this]() {
			answers({
				{"var q = \"q\"; auto x = [1, q];", "to_string(x)", "ERR Array 'auto' requires homogeneous elements - type mismatch at index 1"},
				{"auto x = [1, 2];", "reflect::type_name(x)", "array<int>"},
				{"bool c = true; auto x = c ? [1, 2] : [3];", "reflect::type_name(x)", "array<int>"},
				{"array<int> a = [1, 2]; auto x = a; var s = \"s\"; x.push(s);", "to_string(x)", "ERR Cannot push 'string' to array<int>"},
			});
		});
	}

private:
	struct row {
		std::string setup, shown, expected;
	};

	static constexpr const char* k_declared = R"(
		enum Co { red, green }
		class Base { }
		class Derived : Base { }
		class T { int n = 1; string operator+(int o) { return "text"; } }
		class U { int n = 1; shared_ptr<T> operator+(int o) { return new T(); } }
		class F {
			int n = 3; var v = 3; var c = 'a';
			void by_this() { var& r = this.v; r *= 0.5; }
			void by_name() { var& r = v; r *= 0.5; }
		}
		class H { array<var> xs = [1, 2]; map<string, var> m = {"a": 1}; }
		void scale(var& x, var k) { x *= k; }
		array<var> made() { return [1, 2]; }
		string by_value(array<var> a) { auto x = a; x.push("s"); return reflect::type_name(x) + to_string(x); }
		string rows(array<var> a) { auto x = [a, a]; return reflect::type_name(x); }
		string map_by_value(map<string, int> m) { auto x = m; return reflect::type_name(x); }
		string by_generic<E>(array<E> a) { auto x = a; return reflect::type_name(x); }
	)";

	void answers(const std::vector<row>& a_rows) {
		using access = jai::detail::engine_access;
		for (const row& r : a_rows) {
			const std::string body = "string out = \"\"; try { " + r.setup + " out = " + r.shown + "; } catch (e) { out = `ERR ${e}`; }";
			const std::string source = std::string(k_declared) + "string in_a_function() { " + body + " return out; }\n" + body +
			                           "\nout == in_a_function() ? out : out + \" at program scope, in a function \" + in_a_function();";
			const std::string what = r.setup + " " + r.shown;
			check_eq(r.expected, answer(*engine_of(backend_type::interpreter), source), "the interpreter: " + what);
			check_eq(r.expected, answer(*engine_of(backend_type::vm), source), "the vm: " + what);
			auto unproven = engine_of(backend_type::vm);
			unproven->type_proofs(false);
			check_eq(r.expected, answer(*unproven, source), "the vm without proofs: " + what);
			auto reference = engine_of(backend_type::vm);
			reference->vm_reference_mode(true);
			check_eq(r.expected, answer(*reference, source), "the reference vm: " + what);
			for (const access::loops place : { access::loops::when_hot, access::loops::never, access::loops::at_once }) {
				auto registers = engine_of(backend_type::vm);
				access::register_vm(*registers, true);
				access::register_loops(*registers, place);
				check_eq(r.expected, answer(*registers, source), "registers, loops " + std::to_string(static_cast<int>(place)) + ": " + what);
			}
		}
	}

	static std::shared_ptr<engine> engine_of(backend_type a_backend) {
		auto result = make_default_engine();
		result->set_backend(a_backend);
		jai::stdlib::register_all(*result);
		return result;
	}

	static std::string answer(engine& a_engine, const std::string& a_source) {
		try {
			return a_engine.execute(a_source).to_string();
		} catch (const std::exception& error) {
			return std::string("raised: ") + error.what();
		}
	}
};

} // namespace jai::foundry::tests

using var_storage_tests = jai::foundry::tests::var_storage_tests;
FOUNDRY_REGISTER(var_storage_tests)
