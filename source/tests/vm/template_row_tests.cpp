// A template string's splice with a spec formats inside its chain (no call), and `s += template` onto a private local string appends
// each piece into s in one op when every piece ahead of its last computed one makes its text quietly. Every case holds the interpreter,
// the vm and its reference mode (the general forms) to one text, proofs on and off, under miss injection where the build has it.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class template_row_tests : public suite {
public:
	template_row_tests() : suite("Template Rows") {}

	enum class mode { interp, vm, reference };
	struct outcome { std::string text; std::string listing; std::string manifest; };

	static outcome run_on(mode m, const std::string& script, bool proofs, uint32_t miss_every = 0) { return run_on(m, std::vector<std::string>{script}, proofs, miss_every); }

	// each unit is its own execute on the one engine: a later unit may define a function again
	static outcome run_on(mode m, const std::vector<std::string>& units, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		auto capture = std::make_shared<std::ostringstream>();
		e->set_output_stream(capture);
		outcome result;
		if (m != mode::interp) {
			e->disassembly_sink([&result](const std::string& listing, const std::string& manifest) {
				result.listing += listing; result.listing += "\n";
				result.manifest += manifest; result.manifest += "\n";
			});
		}
		try { for (const std::string& unit : units) { e->execute(unit); } }
		catch (const std::exception& ex) { *capture << "throw:" << ex.what(); }
		result.text = capture->str();
		return result;
	}

	static std::string listing_of(const std::string& listing, const std::string& function) {
		const size_t at = listing.find("== " + function + " (");
		if (at == std::string::npos) { return {}; }
		const size_t end = listing.find("\n== ", at);
		return listing.substr(at, end == std::string::npos ? std::string::npos : end - at);
	}

	static bool has(const std::string& text, const char* what) { return text.find(what) != std::string::npos; }

	struct both { outcome vm, reference; };

	both three(const std::string& script, const std::string& expected, const std::string& what) { return three(std::vector<std::string>{script}, expected, what); }

	both three(const std::vector<std::string>& script, const std::string& expected, const std::string& what) {
		both proven;
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(mode::interp, script, proofs);
			const outcome vm = run_on(mode::vm, script, proofs);
			const outcome reference = run_on(mode::reference, script, proofs);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, interp.text, tag + ": the interpreter");
			check_eq(interp.text, vm.text, tag + ": the vm");
			check_eq(interp.text, reference.text, tag + ": the reference mode");
			if (proofs) { proven = {vm, reference}; }
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(interp.text, run_on(mode::vm, script, proofs, every).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
		return proven;
	}

	void forge_tests() override {
		test("a_spec_splice_formats_in_its_chain", [this]() {
			three(R"JAI(
string row(int id, string name, float price, bool ok) {
	string tag = name;
	return `|${id:>5}|${name:<6}|${price:8.2f}|${id * 3:+}|${ok:^7}|${tag:.>4}|0x${id:04x}|${'c':2}|`;
}
string own() { return `${3:>3}${2.5:<5.1f}${"lit":^5}`; }
print(row(42, "Ada", 3.14159, true));
print(row(-7, "Grace", 1000.5, false));
print(own());
)JAI", "|   42|Ada   |    3.14|+126| true  |.Ada|0x002a|c |\n|   -7|Grace | 1000.50|-21| false |Grace|0x-007|c |\n  32.5   lit \n",
				"specs over names, literals and computed values");
		});

		test("a_spec_that_does_not_fit_raises_at_its_splice_with_the_builtins_text", [this]() {
			three(R"JAI(
int n = 0;
int next(string tag) { print(tag); return ++n; }
void f(string name, var v) {
	try { string t = `${next("a")}${name:.2f}${next("late")}`; print(t); } catch (e) { print(e.kind, ": ", e); }
	try { string t = `${v:x}${next("late")}`; print(t); } catch (e) { print(e.kind, ": ", e); }
	try { string s = "s"; s += `${next("b"):>3}${name:+}${next("late")}`; print(s); } catch (e) { print(e.kind, ": ", e); }
}
f("Bob", 2.5);
)JAI", "a\nhost: format spec ':.2f' does not apply to string value\nhost: format spec ':x' does not apply to float value\nb\nhost: format spec ':+' does not apply to string value\n",
				"a spec mismatch in each form");
		});

		test("appending_a_template_to_a_private_local_takes_one_text_append", [this]() {
			const both r = three(R"JAI(
string page(int rows) {
	string text = `Page of ${rows}\n`;
	for (int row = 0; row < rows; ++row) {
		int cents = row * 1234 + 5;
		string name = row % 2 == 0 ? "even" : "odd";
		text += `| ${row:>3} | ${name:<5} | ${cents / 100:>4}.${cents % 100:02} | ${row > 1} | ${cents * 0.5:.1f} |\n`;
	}
	text += `Total: ${rows * 2}`;
	return text;
}
print(page(4));
)JAI", "Page of 4\n|   0 | even  |    0.05 | false | 2.5 |\n|   1 | odd   |   12.39 | false | 619.5 |\n|   2 | even  |   24.73 | true | 1236.5 |\n|   3 | odd   |   37.07 | true | 1853.5 |\nTotal: 8\n",
				"a report built row by row");
			const std::string body = listing_of(r.vm.listing, "page");
			check_true(has(body, "TEXT_APPEND compound slot=") && !has(body, "COMPOUND_STORE") && !has(body, "CALL_FROM_SCRATCH"), "each append is one op:\n" + body);
		});

		test("a_piece_ahead_of_a_computed_one_that_runs_user_code_keeps_the_chain", [this]() {
			const both r = three(R"JAI(
int n = 0;
class C { string to_string() { ++n; print("ts ", n); return `C${n}`; } }
int call() { print("call"); return 1; }
int late() { print("late"); return 2; }
var anything = 5;
string loud(C c, float g) {
	string s = "head";
	s += `[${c}|${call()}|${c}]`;
	try { s += `${g:x}${late()}`; } catch (e) { print("caught ", e); }
	s += `<${anything}|${late()}>`;
	return s;
}
C c;
print(loud(c, 0.5));
)JAI", "ts 1\ncall\nts 2\ncaught format spec ':x' does not apply to float value\nlate\nhead[C1|1|C2]<5|2>\n",
				"a class piece, a spec that does not fit, an unproven name, each ahead of a call");
			const std::string body = listing_of(r.vm.listing, "loud");
			check_true(!body.empty() && !has(body, "TEXT_APPEND"), "every append keeps the chain:\n" + body);
		});

		test("a_template_append_keeps_reads_a_later_splice_writes_and_temporaries_die_at_their_splice", [this]() {
			three(R"JAI(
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
	int x = 1;
	string u = "u";
	u += `${x}${x++}${x:>2}${next("d")}`;
	print(u);
	int y = 5;
	string w = "w";
	w += `${y:02}${y = 9}${y}`;
	print(w);
}
f();
)JAI", "dtor 1\nb\ndtor 2\nc\n[  D1|7|D2| 7]\nd\nu11 27\nw0599\n", "temporaries and writes inside an append");
		});

		// the formatter of a spec splice is no call in the chain: a graft inside the splice stages no probe for it (one staged and never
		// taken parks a callee the enclosing call then takes for its own)
		test("a_call_grafted_inside_a_spec_splice_stages_no_probe_for_its_formatter", [this]() {
			const both r = three(R"JAI(
int imax(int a, int b) { return a > b ? a : b; }
int twice(int v) { return v * 2; }
int deep(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += i; } return t; }
int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
class Box {
	int v = 0;
	Box(int a) { v = a; }
	int get() { return v; }
	int plus(int n) { return v + n; }
}
string one(int played) { return `C ${imax(1, played):5} D`; }
string plain(int played) { return `C ${imax(1, played)} D`; }
string two(int a, int b) { return `[${imax(1, a) + imax(2, b):6}]`; }
string each(int a, int b) { return `[${imax(1, a):4}|${imax(2, b):<4}|${a:>3}]`; }
string nested(int a, int b) { return `[${imax(imax(1, a), twice(b)):5}]`; }
string method(Box box) { return `[${box.get():4}|${box.plus(twice(3)):>5}|${twice(box.get()):03}]`; }
string kept(int n) { return `[${deep(n):6}|${fact(n):>6}|${imax(deep(n), fact(n)):<6}]`; }
string inner(int a) { return `<${`(${imax(a, 3):3})`:>9}>`; }
string split(float sim, float rend, int played) { return `split: sim ${sim * 1000 / imax(1, played):.2}  render ${rend * 1000 / imax(1, played):.2}  worst ${sim * 1000:.1} ms  frame ${played} bytes`; }
void statement(int a) { print(`S ${imax(a, 2):3} T`); }
int as_value(int a) { string s = `V ${imax(a, 2):3} W`; return s.size() + imax(a, 1); }
string appended(int a) { string s = "s"; s += `<${imax(a, 4):3}|${twice(a):>4}>`; return s; }
bool tested(int a) { if (`${imax(a, 5):2}` == " 5") { return true; } return false; }
int main() { int played = 700; print(`C ${imax(1, played):5} D`); return 0; }
print(one(700));
print(plain(700));
print(two(5, 1));
print(each(5, 1));
print(nested(3, 4));
print(method(Box(9)));
print(kept(5));
print(inner(7));
print(split(0.5, 0.25, 700));
statement(1);
statement(12);
print(as_value(8));
print(appended(2));
print(tested(3), tested(8));
print(one(-3), one(2));
main();
)JAI", "C   700 D\nC 700 D\n[     7]\n[   5|2   |  5]\n[    8]\n[   9|   15|018]\n[    10|   120|120   ]\n<    (  7)>\n"
				"split: sim 0.71  render 0.36  worst 500.0 ms  frame 700 bytes\nS   2 T\nS  12 T\n15\ns<  4|   4>\ntruefalse\nC     1 DC     2 D\nC   700 D\n",
				"grafted calls, kept calls and methods inside spec splices");
			for (const char* fn : { "one", "two", "each", "nested", "method", "kept", "inner", "split", "statement", "as_value", "appended", "tested", "main" }) {
				const std::string body = listing_of(r.vm.listing, fn);
				check_true(!body.empty(), std::string(fn) + " has a listing");
			}
		});

		test("a_graft_whose_guard_fails_inside_a_spec_splice_runs_the_kept_call", [this]() {
			three(std::vector<std::string>{
				"int imax(int a, int b) { return a > b ? a : b; }\n"
				"string show(int p) { return `C ${imax(1, p):5} D`; }\n"
				"void say(int p) { print(`S ${imax(1, p):5}|${imax(p, 9):<3}T`); }\n"
				"print(show(7)); say(7);\n",
				"int imax(int a, int b) { return a < b ? a : b; }\n",
				"print(show(7)); say(7);\n"},
				"C     7 D\nS     7|9  T\nC     1 D\nS     1|7  T\n", "the callee defined again between two calls");
		});

		// a function compiled twice (its folded program const stands in a loop's block) frees the first compile's clones: what a graft
		// staged there answers no later chunk's node at a freed address, so every engine compiles the same chunks
		test("a_discarded_compile_stages_nothing_for_a_later_chunk", [this]() {
			std::string script = R"JAI(
const int K = 3;
int imax(int a, int b) { return a > b ? a : b; }
int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
string shown(int p) {
	int t = 0;
	for (int i = 0; i < 4; ++i) { t += i * K; }
	return `C ${imax(1, p + t):5} D`;
}
int helper(int a) { return fact(a) + 1; }
)JAI";
			const int functions = 40;
			for (int k = 0; k < functions; ++k) { script += "int u" + std::to_string(k) + "(int x) { return helper(x) + " + std::to_string(k) + "; }\n"; }
			script += "print(shown(7));\nint total = 0;\n";
			for (int k = 0; k < functions; ++k) { script += "total += u" + std::to_string(k) + "(3);\n"; }
			script += "print(total);\n";
			const std::string expected = "C    25 D\n" + std::to_string(7 * functions + functions * (functions - 1) / 2) + "\n";
			check_eq(expected, run_on(mode::interp, script, true).text, "the interpreter");
			const outcome first = run_on(mode::vm, script, true);
			check_eq(expected, first.text, "the vm");
			check_true(!first.manifest.empty(), "the vm's chunks have manifests");
			for (int engine = 2; engine <= 8; ++engine) {
				const outcome next = run_on(mode::vm, script, true);
				check_eq(expected, next.text, "the vm, engine " + std::to_string(engine));
				check_true(first.manifest == next.manifest, "engine " + std::to_string(engine) + " compiles the chunks the first did");
			}
		});
	}
};

}

using template_row_tests = jai::foundry::tests::template_row_tests;
FOUNDRY_REGISTER(template_row_tests)
