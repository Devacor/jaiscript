#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// A value against a text literal in register form: a string compares where it is kept, anything else as the general compare does
class register_str_eq_tests : public suite {
public:
	register_str_eq_tests() : suite("Register Text Compare") {}

	void forge_tests() override {
		test("a_chain_of_literals_answers_over_every_place_a_string_is_kept", [this]() {
			check_forms({"pick", "pick_ref", "code", "scan"}, R"(
				string word = "beta";
				class Tok { string kind = "op"; string code() { if (kind == "op") { return "O"; } else if (this.kind != "num") { return "?"; } return "N"; } }
				string pick(string op) { if (op == "add") { return "1"; } else if (op == "sub") { return "2"; } else if (op != "mul") { return "x"; } return "3"; }
				string pick_ref(const string& op) { if (op == "add") { return "1"; } else if (op == "sub") { return "2"; } else if (op != "mul") { return "x"; } return "3"; }
				string scan(const array<string>& xs, const map<string, string>& m, const Tok& t) {
					string o = "";
					for (int i = 0; i < xs.size(); ++i) {
						if (xs[i] == "sub") { o += "e"; }
						string w = xs[i];
						bool b = w == "ad"; bool c = w != "";
						o += b ? "B" : "b"; o += c ? "C" : "c";
					}
					if (m["k"] == "kept") { o += "m"; }
					if (word == "beta") { o += "g"; }
					if (t.kind == "op") { o += "f"; }
					if (pick(xs[0]) == "1") { o += "r"; }
					return o;
				}
				string run() {
					array<string> xs = ["add", "sub", "mul", "zzz", "", "ad", "addd"]; map<string, string> m; m["k"] = "kept";
					string o = "";
					for (auto& w : xs) { o += pick(w) + pick_ref(w) + pick_ref(w + "") + " "; }
					Tok t = Tok(); Tok u = Tok(); u.kind = "num"; Tok v = Tok(); v.kind = "";
					o += pick(m["k"]) + pick_ref(m["k"]) + pick_ref(word) + pick_ref(t.kind);
					return o + t.code() + u.code() + v.code() + scan(xs, m, t);
				}
				run();
			)", "111 222 333 xxx xxx xxx xxx xxxxON?bCebCbCbCbcBCbCmgfr");
		});

		// == and != against a literal on the right take the literal without a register; a literal on the left, an ordering and a side that is no
		// literal are the general compare's
		test("a_literal_on_the_right_is_compared_in_place", [this]() {
			const std::string source = R"(
				string word = "x";
				int places(string s, const string& r, const array<string>& xs, var v) {
					int n = 0;
					if (s == "a") { n += 1; } if (r != "b") { n += 2; } if (xs[0] == "c") { n += 4; } if (word == "x") { n += 8; } if (v == "v") { n += 16; }
					bool b = s == "a"; bool c = s != "a"; if (b && !c) { n += 32; }
					while (s != "aaa") { s += "a"; n += 64; }
					switch (s) { case "aaa": n += 256; break; case "b": n += 512; break; }
					return n;
				}
				int others(string s, const string& r) { int n = 0; if ("a" == s) { n += 1; } if (s < "b") { n += 2; } if (s != r) { n += 4; } return n; }
				`${places("a", "z", ["c"], "v")} ${others("a", "z")}`;
			)";
			check_forms({"places", "others"}, source, "447 7");
			const std::string places = listing_of("places", source), others = listing_of("others", source);
			check_true(count_of(places, "LOAD_K_EQ") >= 10 && count_of(places, "LOAD_K_V") == 1, "one literal is a value, the s += of places: " + places);
			check_true(count_of(others, "LOAD_K_EQ") == 0 && count_of(others, "LOAD_K_V") == 2, "the literals of others are values: " + others);
		});

		// a char is its one-character text; a number, a bool, a null or an array is no text; a class answers by its operator, on either side
		test("a_value_that_is_no_string_compares_as_the_general_form_does", [this]() {
			check_forms({"both", "both_ref"}, R"(
				string calls = "";
				class Path { string text = ""; Path(string t) { text = t; } bool operator==(const string& o) { calls += "=" + o; return text == o; } }
				class Text { string t = "x"; Text(string s) { t = s; } operator string() { return t; } }
				class Bare { int q = 1; }
				enum Tone { low, high }
				string both(var v) {
					string o = "";
					try { if (v == "a") { o += "Y"; } else { o += "n"; } } catch (e) { o += `[${e}]`; }
					try { bool b = v != "a"; o += b ? "D" : "s"; } catch (e) { o += `[${e}]`; }
					try { if ("a" == v) { o += "L"; } else { o += "l"; } } catch (e) { o += `[${e}]`; }
					return o;
				}
				string both_ref(const var& v) { string o = ""; try { if (v == "a") { o += "Y"; } else { o += "n"; } } catch (e) { o += `[${e}]`; } return o; }
				string run() {
					array<var> vs = [1, 2.5, 'a', "a", true, null, "b", 'b', "", Tone::low, Path("a"), Path("b"), Text("a"), Bare(), [1], ["a"]];
					string o = "";
					for (auto& v : vs) { o += both(v) + both_ref(v) + " "; }
					return o + calls;
				}
				run();
			)");
			check_forms({"chars"}, R"(
				string chars(string word, char c) {
					string o = "";
					for (int i = 0; i < word.size(); ++i) {
						if (word[i] == "a") { o += "A"; } else if (word[i] == "bc") { o += "bad"; } else if (word[i] != "") { o += "."; }
						if ("c" == word[i]) { o += "C"; }
					}
					if (c == "q") { o += "q"; }
					if (c != "qq") { o += "!"; }
					return o;
				}
				chars("abca", 'q');
			)", "A..CAq!");
		});

		test("equal_lengths_and_zero_bytes_are_compared_to_the_end", [this]() {
			check_forms({"eq"}, R"(
				string eq(const string& s, string t) {
					string o = "";
					if (s == "a\x00b") { o += "1"; } if (t == "a\x00b") { o += "2"; } if (s == "a\x00c") { o += "3"; } if (t != "a") { o += "4"; }
					if (s == "a\x00bx") { o += "5"; } if (t == "0123456789abcdef0123456789abcdeF") { o += "6"; } if (t == "0123456789abcdef0123456789abcdef") { o += "7"; }
					return o + "|";
				}
				string long_text = "0123456789abcdef"; long_text += long_text;
				eq("a\x00b", "a\x00b") + eq("a\x00c", "a\x00c") + eq("a", "a") + eq(long_text, long_text);
			)", "124|34||47|");
		});

		// the string literal on the left, the same variable twice, and a side whose evaluation writes the other
		test("each_side_is_taken_in_its_turn", [this]() {
			check_forms({"run"}, R"(
				string change(string& s) { s = "after"; return "before"; }
				string flip(string& s) { s = s == "one" ? "two" : "one"; return s; }
				string run() {
					string o = "";
					string x = "before"; if (x == change(x)) { o += "L"; }
					x = "before"; if (change(x) == x) { o += "bad"; } else { o += "R"; }
					string y = "one"; if ("two" == flip(y)) { o += "F"; } if (y == "two") { o += "W"; }
					if (y == y) { o += "S"; } if (y != y) { o += "bad"; }
					string a = "ab"; string b = "a"; b += "b"; string c = a; if (a == b) { o += "E"; } if (a != c) { o += "bad"; }
					if ((a = "z") == "z") { o += "A"; }
					if (a == "z" && b == "ab" || c == "none") { o += "&"; }
					return o;
				}
				run();
			)", "LRFWSEA&");
		});

		test("the_answer_lands_over_a_string", [this]() {
			check_forms({"over"}, R"(
				string over(string w, const string& r) {
					var a = w; var b = w; var c = "kept"; string o = "";
					a = a == "one"; b = b != "one"; c = r == "one";
					o += `${a} ${b} ${c} `;
					a = w; a = w == "one"; c = w + r; c = c != "oneone";
					return o + `${a} ${c}|`;
				}
				over("one", "one") + over("two", "one");
			)", "true false true true false|false true true false true|");
		});

		test("a_reference_to_a_removed_string_raises", [this]() {
			check_forms({"reads"}, R"(
				string test_of(const string& s) { if (s == "beta") { return "yes"; } return "no"; }
				string reads() {
					array<string> xs = ["a", "beta"]; map<string, string> m; m["k"] = "beta"; array<var> vs = [1, "beta"];
					string& r = xs[1]; string& e = m["k"]; var& v = vs[1];
					string o = "";
					if (r == "beta") { o += "r"; } if (e == "beta") { o += "e"; } if (v == "beta") { o += "v"; }
					o += test_of(r) + test_of(e) + test_of(v);
					r = "other"; if (xs[1] == "other" && r == "other") { o += "w"; }
					xs.pop(); m.erase("k"); vs.pop();
					try { if (r == "beta") { o += "bad"; } else { o += "bad"; } } catch (x) { o += `[${x} ${x.line}]`; }
					try { bool b = e != "beta"; o += "bad"; } catch (x) { o += `[${x} ${x.line}]`; }
					try { if (v == "beta") { o += "bad"; } } catch (x) { o += `[${x} ${x.line}]`; }
					try { o += test_of(r); } catch (x) { o += `[${x} ${x.line}]`; }
					return o;
				}
				reads();
			)");
		});

		test("a_loop_tests_its_string_at_the_back_edge", [this]() {
			check_forms({"run"}, R"(
				int run(int rounds) {
					int n = 0;
					for (int i = 0; i < rounds; ++i) {
						string s = "";
						while (s != "xxxx") { s += "x"; ++n; }
						while (s == "xxxx") { s += "y"; ++n; }
						do { s = "z"; ++n; } while (s != "z");
					}
					return n;
				}
				`${run(700)}`;
			)", "4200");
		});

		test("a_switch_over_strings_takes_its_case", [this]() {
			check_forms({"pick", "pick_any"}, R"(
				class Path { string text = ""; Path(string t) { text = t; } bool operator==(const string& o) { return text == o; } }
				string pick(string s) { switch (s) { case "one": return "1"; case "two": return "2"; case "": return "e"; default: return "d"; } }
				string pick_any(var s) { try { switch (s) { case "a": return "A"; case "two": return "2"; default: return "d"; } } catch (e) { return `[${e}]`; } }
				pick("one") + pick("two") + pick("") + pick("on") + pick_any("a") + pick_any('a') + pick_any(1) + pick_any("two") + pick_any(Path("two")) + pick_any(null);
			)");
		});

		// what no class value may lose: each temporary object goes at its own point, a compare that throws unwinds with its operands
		test("a_temporary_and_a_throwing_operator_unwind_as_before", [this]() {
			check_forms({"run"}, R"(
				string calls = "";
				class Loud { string t = ""; Loud(string s) { t = s; } ~Loud() { calls += "~" + t; } bool operator==(const string& o) { if (t == "bad") { throw "no"; } return t == o; } string name() { return t; } }
				Loud make(string s) { return Loud(s); }
				string run() {
					string o = "";
					for (auto w : ["a", "bad", "b"]) {
						try { if (make(w) == "a") { o += "Y"; } else { o += "n"; } } catch (e) { o += `[${e}]`; }
						if (make(w).name() == "b") { o += "B"; }
						if (make(w).t == "a") { o += "A"; }
						calls += "|";
					}
					return o + calls;
				}
				run();
			)");
		});
	}

private:
	static std::string answer(engine& eng, const std::string& source) {
		try {
			return eng.execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string("raised: ") + error.what() + "\n" + eng.format_stack_trace();
		}
	}

	static size_t count_of(const std::string& listing, const std::string& text) {
		size_t found = 0;
		for (size_t at = listing.find(text); at != std::string::npos; at = listing.find(text, at + text.size())) { ++found; }
		return found;
	}

	// function's register listing once source ran with its loops in registers
	std::string listing_of(const std::string& function, const std::string& source) {
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		jai::detail::engine_access::register_vm(*eng, true);
		jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never);
		std::string found;
		eng->disassembly_sink([&](const std::string& listing, const std::string&) {
			const size_t at = listing.find("== reg " + function + " (");
			if (at != std::string::npos) { found = listing.substr(at, listing.find("\n== ", at + 1) - at); }
		});
		eng->execute(source);
		return found;
	}

	// One answer from the interpreter, the VM and the register form with its loops placed each way, where every named function runs in registers;
	// an empty expected is the interpreter's value
	void check_forms(const std::vector<std::string>& functions, const std::string& source, std::string expected = {}) {
		using loops = jai::detail::engine_access::loops;
		auto oracle = make_default_engine();
		oracle->set_backend(backend_type::interpreter);
		const std::string spelled = answer(*oracle, source);
		check_true(spelled.find("raised: ") != 0, "the oracle ran the program to its value: " + spelled);
		if (expected.empty()) { expected = spelled; }
		check_eq(expected, spelled, "interpreter");
		auto plain = make_default_engine();
		plain->set_backend(backend_type::vm);
		check_eq(expected, answer(*plain, source), "vm");
		for (const loops place : {loops::when_hot, loops::never, loops::at_once}) {
			auto eng = make_default_engine();
			eng->set_backend(backend_type::vm);
			jai::detail::engine_access::register_vm(*eng, true);
			jai::detail::engine_access::register_loops(*eng, place);
			std::string listed;
			eng->disassembly_sink([&](const std::string& listing, const std::string&) { listed += listing; });
			check_eq(expected, answer(*eng, source), "registers, loops " + std::to_string(static_cast<int>(place)));
			for (const std::string& function : functions) { check_true(listed.find("== reg " + function + " (") != std::string::npos, function + " runs in register form"); }
		}
	}
};

} // namespace jai::foundry::tests

using register_str_eq_tests = jai::foundry::tests::register_str_eq_tests;
FOUNDRY_REGISTER(register_str_eq_tests)
