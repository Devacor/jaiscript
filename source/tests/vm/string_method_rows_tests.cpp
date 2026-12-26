// A string method the checker cannot pin to a string receiver (a `const string&` or `var` parameter) takes the builtin row its name
// has, guarded on the receiver's kind at run time (op_call_builtin's open rule): a string runs the builtin, anything else the general
// call. A string mutator on a frame-slot receiver runs the builtin on the slot itself (the in-place rule), as the general call binds the
// variable. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class string_method_rows_tests : public suite {
public:
	string_method_rows_tests() : suite("String Method Rows") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& program, bool proofs) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->type_proofs(proofs);
		stdlib::register_all(*e);
		try { return e->execute(program).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& program, const std::string& expected, const std::string& label) {
		for (bool proofs : { true, false }) {
			const std::string tag = label + (proofs ? "" : " (proofs off)");
			check_eq(expected, run(which::interp, program, proofs), tag + ": interpreter");
			check_eq(expected, run(which::vm, program, proofs), tag + ": vm");
			check_eq(expected, run(which::vm_reference, program, proofs), tag + ": vm-reference");
		}
	}

	static std::string listing(const std::string& a_program) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend_type::vm);
		stdlib::register_all(*e);
		std::string out;
		e->disassembly_sink([&out](const std::string& a_listing, const std::string&) { out += a_listing; out += "\n"; });
		try { e->execute(a_program); } catch (const std::exception& ex) { out += std::string("threw: ") + ex.what(); }
		return out;
	}

	static size_t occurrences(const std::string& a_text, const std::string& a_word) {
		size_t result = 0;
		for (size_t at = a_text.find(a_word); at != std::string::npos; at = a_text.find(a_word, at + 1)) { ++result; }
		return result;
	}

	void forge_tests() override {
		test("reading_methods_on_an_open_receiver_take_the_guarded_row", [this]() {
			// a `const string&` parameter (a proven string receiver) and a `var` one (the open rule): substr, find, contains, the prefix tests,
			// at, size and split on a string; the same names on a class with methods of its own, on an int (the general call's text) and with
			// arguments the builtin refuses; either rule checks the receiver's kind at run time
			const std::string program = R"JAI(class Finder { string find(string s) { return "F:" + s; } string substr(int a) { return "S" + to_string(a); } }
function reads(const string& w, var v) -> string {
	string out = w.substr(0, 1) + "|" + w.substr(1) + "|" + to_string(w.find("b")) + "|" + to_string(w.contains("c")) + "|" + to_string(w.starts_with("a")) + "|" + to_string(w.ends_with("d")) + "|" + to_string(w.at(1)) + "|" + to_string(w.size());
	out += "|" + to_string(w.split("b"));
	out += "|" + v.substr(1) + "|" + to_string(v.find("x"));
	return out;
}
// covers the row's run-time texts, which the load refuses: warn_mode keeps it loading
function bad(const string& w) -> string {
	[[warn_mode]] string out = "";
	try { out += w.substr("x"); } catch (e) { out += "[" + e + "]"; }
	try { out += to_string(w.at(99)); } catch (e) { out += "[" + e + "]"; }
	return out;
}
string out = reads("abcd", "wxyz") + "#" + reads("abcd", Finder()) + "#";
try { out += reads("abcd", 5); } catch (e) { out += "[" + e + "]"; }
out + "#" + bad("abc");)JAI";
			all(program, "a|bcd|1|true|true|true|b|4|[\"a\", \"cd\"]|xyz|1#a|bcd|1|true|true|true|b|4|[\"a\", \"cd\"]|S1|F:x#[int has no member 'substr']#"
			             "[substr() start argument must be an integer][at() index out of bounds]", "reads");
			const std::string l = listing(program);
			check_true(occurrences(l, "kind=1") >= 11 && occurrences(l, "kind=5") >= 2, "the parameter's names take the string rule, the var's the open rule: " + l);
		});

		test("a_mutator_on_a_slot_receiver_changes_the_variable_in_place", [this]() {
			// replace, to_upper and append on a local string, a copy of it left as it was, the builtin's own text, a reference alias and an
			// element (the general call), a string the loop rebuilds
			const std::string program = R"JAI(function mut() -> string {
	string clean = "a,b.c,d";
	string shared = clean;
	clean.replace(",", "");
	clean.replace(".", "-");
	string out = clean + "|" + shared;
	try { clean.replace("", "x"); } catch (e) { out += "[" + e + "]"; }
	string& r = clean;
	r.replace("-", "+");
	out += "|" + clean;
	array<string> xs = ["p,q"];
	xs[0].replace(",", ";");
	out += "|" + xs[0];
	clean.to_upper();
	clean.append("!");
	out += "|" + clean;
	array<string> lines = ["x,y.", "z.,"];
	for (const string& line : lines) {
		string c = string::to_lower(line);
		c.replace(",", "");
		c.replace(".", "");
		out += "|" + c;
	}
	return out;
}
mut();)JAI";
			all(program, "ab-cd|a,b.c,d[replace() search string cannot be empty]|ab+cd|p;q|AB+CD!|xy|z", "mutators");
			const std::string l = listing(program);
			check_true(occurrences(l, "kind=6") >= 6, "the slot receivers take the in-place rule: " + l);
		});

		test("a_var_receiver_holding_another_kind_takes_the_general_call", [this]() {
			const std::string program = R"JAI(function each(var v) -> string { string s = ""; try { s = to_string(v.substr(1)); } catch (e) { s = "[" + e + "]"; } return s; }
function mutate(var v) -> string { try { v.replace("a", "b"); return to_string(v); } catch (e) { return "[" + e + "]"; } }
each("hello") + each(null) + each([1, 2]) + mutate("banana") + mutate(7);)JAI";
			const std::string expected = run(which::interp, program, true);
			check_true(expected.rfind("ello", 0) == 0, "the string runs the builtin: " + expected);
			all(program, expected, "other kinds");
		});
	}
};

}

using string_method_rows_tests = jai::foundry::tests::string_method_rows_tests;
FOUNDRY_REGISTER(string_method_rows_tests)
