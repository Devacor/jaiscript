#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <sstream>

using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {

std::string printed_by(const std::string& a_code) {
	auto engine = make_engine();
	stdlib::register_all(*engine);
	auto capture = std::make_shared<std::ostringstream>();
	engine->set_output_stream(capture);
	engine->execute(a_code);
	return capture->str();
}

std::string load_error_of(const std::string& a_code) {
	auto engine = make_engine();
	stdlib::register_all(*engine);
	try {
		engine->execute(a_code);
	} catch (const std::exception& e) {
		return e.what();
	}
	return {};
}

}

class template_string_tests : public suite {
public:
	template_string_tests() : suite("Template Strings") {}

	void forge_tests() override {
		// a '#' name is the engine's own (format#splice, the template library's): a host's registration of one is refused, so no
		// backend can bind a splice to a host's function
		test("a_host_registration_of_a_name_containing_hash_is_refused", [this]() {
			auto engine = make_engine();
			stdlib::register_all(*engine);
			auto refusal = [](auto&& a_register) {
				try { a_register(); } catch (const std::exception& e) { return std::string(e.what()); }
				return std::string("registered");
			};
			check_eq(std::string("cannot register 'format#splice': a name containing '#' is the engine's own"),
				refusal([&] { engine->add_function("format#splice", [](int a_value) { return a_value; }); }), "add_function");
			check_eq(std::string("cannot register 'mine#': a name containing '#' is the engine's own"),
				refusal([&] { engine->add_variadic_function("mine#", [](const std::vector<script_value>& a_args) -> script_value { return script_value(static_cast<script_int>(a_args.size()), nullptr); }); }),
				"add_variadic_function");
			check_eq(std::string("cannot register 'template#splice': a name containing '#' is the engine's own"),
				refusal([&] { engine->add_global("template#splice", static_cast<script_int>(1)); }), "add_global");
			check_eq(std::string("cannot register 'ns::f#': a name containing '#' is the engine's own"),
				refusal([&] { engine->add_function("ns::f#", []() { return 1; }); }), "a qualified name");
			check_eq(std::string("registered"), refusal([&] { engine->add_function("plain_name", []() { return 2; }); }), "a name without '#'");
			check_eq(std::string("[  7] 2"), engine->execute(R"(`[${7:>3}] ${plain_name()}`;)").as<std::string>(), "the splice keeps the builtin");
		});

		// a splice's spec runs the built-in formatter; a script's own format_value is an ordinary function, called where it is called
		test("a_splice_spec_runs_the_builtin_whatever_a_script_names_format_value", [this]() {
			check_eq(std::string("template with spec: [   7]\ntemplate without spec: [7]\nformat(): [   7]\nprint placeholder: [   7]\ndirect call: [X]\n"),
				printed_by(R"(
					string format_value(var v, string s) { return "X"; }
					int a = 7;
					print(`template with spec: [${a:>4}]`);
					print(`template without spec: [${a}]`);
					print(format("format(): [{:>4}]", a));
					print("print placeholder: [{:>4}]", a);
					print("direct call: [" + format_value(a, ">4") + "]");
				)"));
		});

		test("a_one_parameter_format_value_loads_beside_spec_splices", [this]() {
			check_eq(std::string("[   7] mine\n"), printed_by(R"(
				string format_value(int x) { return "mine"; }
				int a = 7;
				print(`[${a:>4}] ${format_value(a)}`);
			)"));
		});

		test("a_namespace_function_method_or_local_named_format_value_reaches_no_splice", [this]() {
			check_eq(std::string("[   7]\n[  8] ui\n[ 9] hud\n[ 10] 5\n"), printed_by(R"(
				namespace ui {
					string format_value(var v, string s) { return "ui"; }
					void show(int a) { print(`[${a:>4}]`); }
					void both(int a) { print(`[${a:>3}] ${format_value(a, "")}`); }
				}
				class Hud {
					int hp = 9;
					string format_value(var v, string s) { return "hud"; }
					string line() { return `[${hp:>2}] ${format_value(hp, "")}`; }
				}
				void local_name() {
					int format_value = 5;
					print(`[${10:>3}] ${format_value}`);
				}
				ui::show(7);
				ui::both(8);
				Hud h;
				print(h.line());
				local_name();
			)"));
		});

		// untrusted text: only a backtick literal in source splices, only a literal format text has placeholders, and vformat is
		// the one entry that formats a run-time text
		test("text_from_a_value_is_never_spliced_or_formatted", [this]() {
			check_eq(std::string(
				"1 plain: {not a placeholder} ${not a splice}\n"
				"user {:q} {} {0} ${x}\n"
				"3 as an argument:user {:q} {} {0} ${x}\n"
				"user {:q} {} {0} ${x}5\n"
				"5 user {:q} {} {0} ${x}\n"
				"6 template: user {:q} {} {0} ${x}\n"
				"7 escaped: ${not a splice}\n"
				"8 vformat raised: Unsupported format spec ':q' in format string\n"),
				printed_by(R"(
					string u = "user {:q} {} {0} ${x}";
					print("1 plain: {not a placeholder} ${not a splice}");
					print(u);
					print("3 as an argument:", u);
					print(u, 5);
					print(format("5 {}", u));
					print(`6 template: ${u}`);
					print(`7 escaped: \${not a splice}`);
					try { print(vformat(u, 5)); } catch (e) { print("8 vformat raised: ", e); }
				)"));
			check(load_error_of(R"(string u = "x {}"; print(format(u, 5));)").find("the format text of 'format' must be a string literal") != std::string::npos,
				"format() over a run-time text fails the load");
		});

		test("the_escapes_keep_braces_and_dollar_braces", [this]() {
			check_eq(std::string("a {literal} brace and 5\n{x} 5\ntemplate {braces} and $ sign and $x and ${y}\nraw ${z} {w}\n"),
				printed_by(R"JAI(
					print("a {{literal}} brace and {}", 5);
					print(format("{{x}} {}", 5));
					print(`template {braces} and $ sign and $x and \${y}`);
					print(R"(raw ${z} {w})");
				)JAI"));
		});

		// formatted pieces: each splice is evaluated and formatted at its own step, in order, and a spec that does not fit raises there
		test("splices_evaluate_and_format_at_their_own_step", [this]() {
			check_eq(std::string("a\nb\n[  1|2   |02|+3]\nlate never ran: host format spec ':.2f' does not apply to string value\n"),
				printed_by(R"(
					int n = 0;
					int next(string tag) { print(tag); return ++n; }
					void f() {
						string name = "Bob";
						print(`[${next("a"):>3}|${next("b"):<4}|${n:02}|${n + 1:+}]`);
						try { string t = `${name:.2f}${next("late")}`; print(t); } catch (e) { print("late never ran: ", e.kind, " ", e); }
					}
					f();
				)"));
		});

		test("a_class_value_under_a_width_spec_pads_its_to_string", [this]() {
			check_eq(std::string("ts\nts\n[   C1] [C1   ]\ncaught boom\n"), printed_by(R"(
				class C {
					int v = 1;
					bool loud = false;
					string to_string() {
						if (loud) { throw "boom"; }
						print("ts");
						return `C${v}`;
					}
				}
				void f() {
					C c;
					string pad = `[${c:>5}] `;
					print(pad + `[${c:<5}]`);
					c.loud = true;
					try { print(`[${c:>5}]`); } catch (e) { print("caught ", e); }
				}
				f();
			)"));
		});

		test("templates_join_every_scalar_kind_and_nest", [this]() {
			check_eq(std::string("3|2.5|true|c|null|[1, 2]| 3.1  |0x00ff\n"), printed_by(R"(
				void f() {
					var nothing = null;
					array<int> xs = [1, 2];
					int i = 255;
					float pi = 3.14159;
					print(`${3}|${2.5}|${true}|${'c'}|${nothing}|${xs}|${`${pi:.1f}`:^6}|0x${i:04x}`);
				}
				f();
			)"));
		});

		// `s += template` onto a local appends each piece into s; a raise leaves s as it was, and the pieces keep their order
		test("appending_a_template_to_a_local_formats_each_piece_in_place", [this]() {
			check_eq(std::string("head| 7|Bob  |0.25|x|true\n"), printed_by(R"(
				void f() {
					string s = "head";
					int id = 7;
					string name = "Bob";
					int cents = 25;
					s += `| ${id:>1}|${name:<5}|${cents / 100}.${cents % 100:02}|${'x'}|${id > 3}`;
					print(s);
				}
				f();
			)"));
		});

		test("appending_a_template_that_raises_leaves_the_local_as_it_was", [this]() {
			check_eq(std::string("caught host format spec ':.2f' does not apply to string value: head\ncaught boom: head\n"), printed_by(R"(
				class Loud { string to_string() { throw "boom"; } }
				void f() {
					string s = "head";
					string name = "Bob";
					int id = 3;
					try { s += `|${id:>4}|${name:.2f}|`; } catch (e) { print("caught ", e.kind, " ", e, ": ", s); }
					Loud l;
					try { s += `|${id:>4}|${l}|`; } catch (e) { print("caught ", e, ": ", s); }
				}
				f();
			)"));
		});

		test("appending_a_template_keeps_conversions_in_order_with_later_calls", [this]() {
			check_eq(std::string("ts 1\ncall\nts 2\nhead[C1|1|C2]\ncaught host format spec ':x' does not apply to float value\nhead[C1|1|C2]\n"), printed_by(R"(
				int n = 0;
				class C { string to_string() { ++n; print("ts ", n); return `C${n}`; } }
				int call() { print("call"); return 1; }
				int late() { print("late"); return 2; }
				void f() {
					C c;
					string s = "head";
					s += `[${c}|${call()}|${c}]`;
					print(s);
					float g = 0.5;
					try { s += `${g:x}${late()}`; } catch (e) { print("caught ", e.kind, " ", e); }
					print(s);
				}
				f();
			)"));
		});

		// a splice's temporary dies once its text is made, before the next splice runs; a splice that writes a name an earlier one read
		// leaves the earlier text as it was read
		test("a_temporary_dies_at_its_splice_and_a_later_write_leaves_an_earlier_read", [this]() {
			check_eq(std::string("dtor 1|b|dtor 2|c|[  D1|7|D2| 7]|dtor 3|d|s[  D3|7]|u11 2 22 3|w0599|"), [&] {
				std::string text = printed_by(R"(
					class D {
						int v = 0;
						D(int a) { v = a; }
						~D() { print("dtor ", v); }
						string to_string() { return `D${v}`; }
					}
					D make(int a) { return D(a); }
					int next(string tag) { print(tag); return 7; }
					void f() {
						string t = `[${make(1):>4}|${next("b")}|${make(2)}|${next("c"):>2}]`;
						print(t);
						string s = "s";
						s += `[${make(3):>4}|${next("d")}]`;
						print(s);
						int x = 1;
						string u = "u";
						u += `${x}${x++}${x:>2}`;
						print(u, " ", `${x}${x++}${x:>2}`);
						int y = 5;
						string w = "w";
						w += `${y:02}${y = 9}${y}`;
						print(w);
					}
					f();
				)");
				for (char& c : text) { if (c == '\n') { c = '|'; } }
				return text;
			}());
		});
	}
};

}

using template_string_tests = jai::foundry::tests::template_string_tests;
FOUNDRY_REGISTER(template_string_tests)
