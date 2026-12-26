#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

namespace const_host_receiver_types {
	struct lamp {
		int64_t watts = 40;
		int64_t named(int64_t n) const { return n; }
	};
}

// A C++ method that writes its receiver is refused on a const and on an object a parallel body did not make, however the library registered it
class const_host_receiver_tests : public suite {
public:
	const_host_receiver_tests() : suite("Const Host Receivers") {}

	void forge_tests() override {
		const auto said = [this](const std::string& declared, const std::string& code) {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			dynamic_binder<const_host_receiver_types::lamp>(*e, "Lamp").constructor<>().property("watts", &const_host_receiver_types::lamp::watts).method("_set_name", &const_host_receiver_types::lamp::named)
				.property("half", [](const const_host_receiver_types::lamp& l) { return l.watts / 2; }, [](const_host_receiver_types::lamp& l, int64_t v) { l.watts = v * 2; }).build();
			try {
				return e->execute("string s = \"\"; array<int> k = [3, 1, 2]; random other(9); string wire = \"abcd\";\n" + declared + "\ntry { " + code + " } catch (x) { s += x.message; } s;").to_string();
			} catch (const std::exception& x) {
				const std::string text = x.what();   // a load's: `static check failed:`, then file:line:column: error: text
				const size_t from = text.find("error: ");
				return "load: " + (from == std::string::npos ? text : text.substr(from + 7, text.find('\n', from) - from - 7));
			}
		};
		struct receiver { const char* cls; const char* made; const char* call; const char* method; const char* shown; };
		static const std::vector<receiver> writes = {
			{ "random", "random(1)", "c.shuffle(k)", "shuffle", "c.state" },
			{ "random", "random(1)", "c._set_state(other.state)", "_set_state", "c.state" },
			{ "random", "random(1)", "c.next_int(1, 6)", "next_int", "c.state" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_year(2099)", "_set_year", "to_string(c)" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_month(2)", "_set_month", "to_string(c)" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_day(2)", "_set_day", "to_string(c)" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_hour(2)", "_set_hour", "to_string(c)" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_minute(2)", "_set_minute", "to_string(c)" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_second(2)", "_set_second", "to_string(c)" },
			{ "time::date", "time::date_from_unix(0.0)", "c._set_millisecond(2)", "_set_millisecond", "to_string(c)" },
			{ "binary::reader", "binary::reader(wire)", "c.unpack(\"a\", binary::int8)", "unpack", "to_string(c.pos())" },
			{ "binary::reader", "binary::reader(wire)", "c.unpack(\"a\", binary::int8, \"b\", binary::int8)", "unpack", "to_string(c.pos())" },
			{ "regex", "regex(\"a+\")", "c._set_pattern(\"b\")", "_set_pattern", "c.pattern" },
			{ "Lamp", "Lamp()", "c._set_watts(60)", "_set_watts", "to_string(c.watts)" },
			{ "Lamp", "Lamp()", "c._set_half(60)", "_set_half", "to_string(c.watts)" },
			{ "Lamp", "Lamp()", "c._set_watts(60, 1)", "_set_watts", "to_string(c.watts)" },
		};
		test("a_const_refuses_a_cpp_method_that_writes_it", [said]() {
			std::string failed;
			for (const receiver& w : writes) {
				const std::string by_var = said("const var c = " + std::string(w.made) + "; string was = " + w.shown + ";", std::string(w.call) + "; } catch (x) { s += x.message; } try { s += " + w.shown + " == was ? \"\" : \" WRITTEN\";");
				const std::string wanted = "Cannot call '" + std::string(w.method) + "' on 'c': 'c' is const and '" + w.method + "' is a non-const C++ method";
				if (by_var != wanted) { failed += std::string(w.call) + "\n  wanted " + wanted + "\n  got    " + by_var + "\n"; }
				const std::string typed = said("const " + std::string(w.cls) + " c = " + w.made + ";", std::string(w.call) + ";");
				if (!typed.starts_with("load: cannot call '" + std::string(w.method) + "' on 'c'")) { failed += "typed " + std::string(w.call) + "\n  got    " + typed + "\n"; }
			}
			check_true(failed.empty(), failed);
		});

		test("a_const_runs_a_cpp_method_that_reads_it", [this, said]() {
			check_eq(std::string("truetrue"), said("const var c = random(1);", "s += to_string(c.state == random(1).state) + to_string(c._get_state() == c.state);"), "random");
			check_eq(std::string("falsetrue0.02"), said("const time::date c = time::date_from_unix(0.0);", "s += to_string(c < c) + to_string(c == c) + to_string(c - c) + to_string(c.add_days(1).to_utc().day);"), "date");
			check_eq(std::string("40"), said("const binary::reader c = binary::reader(wire);", "s += to_string(c.size()) + to_string(c.pos());"), "reader");
			check_eq(std::string("true"), said("const regex c = regex(\"a+\");", "s += to_string(c.matches(\"aa\"));"), "regex");
			check_eq(std::string("4020"), said("const Lamp c = Lamp();", "s += to_string(c._get_watts()) + to_string(c.half);"), "a bound class");
			check_eq(std::string("60 1"), said("Lamp c; binary::reader d = binary::reader(wire); random e(1);", "c._set_watts(60); d.unpack(\"a\", binary::int8); e.shuffle(k); e._set_state(other.state); s += to_string(c.watts) + \" \" + to_string(d.pos());"), "no const");
		});

		test("a_conditional_over_a_const_cpp_object_is_judged_by_the_arm_that_ran", [this, said]() {
			const std::string held = "class A { int x = 1; int next_int(int a, int b) { x = 9; return x; } } bool yes = true; bool no = false; const var c = random(1); const var a = A(); string was = c.state;";
			check_eq(std::string("Cannot call 'next_int' on '(yes ? c : a)': 'c' is const and 'next_int' is a non-const C++ method"), said(held, "(yes ? c : a).next_int(1, 6); } catch (x) { s += x.message; } try { s += c.state == was ? \"\" : \" WRITTEN\";"));
			check_eq(std::string("Cannot call 'next_int' on '(no ? c : a)': 'c' is const and 'next_int' writes its receiver (line 2)1"), said(held, "(no ? c : a).next_int(1, 6); } catch (x) { s += x.message; } try { s += to_string(a.x);"));
		});

		test("a_parallel_body_writes_no_object_it_did_not_make", [this, said]() {
			const auto refused = [](std::string_view method, std::string_view cls) {
				return "C++ method '" + std::string(method) + "' of '" + std::string(cls) + "' changes an object this parallel body did not make (only its const methods may run on it)";
			};
			check_eq(refused("unpack", "binary::reader"), said("binary::reader c = binary::reader(wire); const var one = binary::layout(\"a\", binary::int8);", "parallel_for (int i = 0; i < 4; i++) { c.unpack(one); }"), "a captured reader");
			check_eq(refused("_set_year", "time::date"), said("time::date c = time::date_from_unix(0.0);", "parallel_for (int i = 0; i < 4; i++) { c._set_year(2099); }"), "a captured date");
			check_eq(refused("_set_watts", "Lamp"), said("Lamp c;", "parallel_for (int i = 0; i < 4; i++) { c._set_watts(60, 1); }"), "a captured object's setter, an argument too many");
			check_eq(std::string("true"), said("Lamp c;", "parallel_for (int i = 0; i < 4; i++) { c._set_name(3); } s += \"true\";"), "a const method of a setter's name");
			check_eq(std::string("[6,6,6]"), said("random c(1);", "parallel_for (auto& x : k) { array<int> q = [1, 2, 3]; c.shuffle(q); x = q[0] + q[1] + q[2]; } s += to_json(k);"), "a random draws for each element");
		});

		test("every_method_of_a_library_class_says_whether_it_writes_its_receiver", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			std::string silent;
			for (const std::string& name : e->registered_class_names()) {
				if (!detail::engine_access::is_library_class(*e, name)) { continue; }
				const auto cls = detail::engine_access::get_class_definition(*e, name);
				for (const auto& [id, method] : cls->method_values()) {
					const std::string called(detail::engine_access::get_symbolizer(*e)->get_string(id));
					if (!called.starts_with("_get_") && !cls->host_overloads(id)) { silent += name + "." + called + "\n"; }
				}
			}
			check_eq(std::string(), silent);
		});
	}
};

} // namespace jai::foundry::tests

using const_host_receiver_tests = jai::foundry::tests::const_host_receiver_tests;
FOUNDRY_REGISTER(const_host_receiver_tests)
