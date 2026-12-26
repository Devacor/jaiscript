// A char in the vm's dynamic arithmetic rows takes part as its byte, an int 0..255, as binary_general promotes it, and a string's
// range-for into a char variable binds each byte as range_for_bind does. Every case holds the interpreter, the vm and its reference
// mode to one text, proofs on and off, under miss injection where the build has it.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class char_row_tests : public suite {
public:
	char_row_tests() : suite("Char Rows") {}

	enum class mode { interp, vm, reference };

	static std::string run_on(mode m, const std::string& script, bool proofs, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		auto capture = std::make_shared<std::ostringstream>();
		e->set_output_stream(capture);
		try { e->execute(script); }
		catch (const std::exception& ex) { *capture << "throw:" << ex.what(); }
		return capture->str();
	}

	void three(const std::string& script, const std::string& expected, const std::string& what) {
		for (bool proofs : { true, false }) {
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			const std::string interp = run_on(mode::interp, script, proofs);
			check_eq(expected, interp, tag + ": the interpreter");
			check_eq(interp, run_on(mode::vm, script, proofs), tag + ": the vm");
			check_eq(interp, run_on(mode::reference, script, proofs), tag + ": the reference mode");
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(interp, run_on(mode::vm, script, proofs, every), tag + ": a miss every " + std::to_string(every)); }
			}
		}
	}

	void forge_tests() override {
		test("a_char_in_typed_arithmetic_takes_part_as_its_byte", [this]() {
			three(R"JAI(
int hash_string(const string& text) {
	int h = 17;
	for (char c : text) {
		h = (h * 31 + c) & 0xFFFFFFFF;
	}
	return h;
}
int mix(const string& s) {
	int total = 0;
	float f = 0.0;
	for (int i = 0; i < s.size(); ++i) {
		char c = s[i];
		total = total + c - 'a' + (c & 0x7F) + (c << 2) + (c >> 1) + (c % 7) + (c / 3) + c * c;
		f = f + c * 0.5;
	}
	return total + math::itrunc(f);
}
print(hash_string("hello, world"), " ", hash_string("\xC3\xA9t\xC3\xA9"), " ", mix("Zebra\xFF"));
)JAI", "2961474589 671934531 120178\n", "a hash, every operator, a high byte");
		});

		test("a_char_row_that_cannot_compute_raises_the_general_text", [this]() {
			three(R"JAI(
void edges() {
	char c = 'z';
	int big = 9223372036854775807;
	try { int x = big + c; print(x); } catch (e) { print(e.kind, " ", e); }
	try { int y = 0; int x = c / y; print(x); } catch (e) { print(e.kind, " ", e); }
	try { int y = 0; int x = c % y; print(x); } catch (e) { print(e.kind, " ", e); }
	try { int s = 64; int x = c << s; print(x); } catch (e) { print(e.kind, " ", e); }
	var v = 'q';
	print(v + 1, " ", 'a' + 'b', " ", reflect::type_of('a' + 1), " ", '\xC3' + 0, " ", 2.5 + c);
}
edges();
)JAI", "arithmetic Integer overflow in '+'\narithmetic Division by zero\narithmetic Modulo by zero\ntype Shift amount must be between 0 and 63\n114 195 int 195 124.5\n", "overflow, zero divisors, a wide shift, promotions");
		});

		test("a_range_for_over_a_string_binds_each_byte_into_a_char_variable", [this]() {
			three(R"JAI(
void shrink() {
	string s = "abcdef";
	string seen = "";
	for (char c : s) { seen += c; if (c == 'b') { s = "ab"; } }
	print(seen, " ", s, " ", reflect::type_of(s[0]));
	string t = "xyz";
	for (auto c : t) { seen += c; }
	for (var c : t) { seen += c; }
	utf8_string u = "h\xC3\xA9";
	for (auto c : u) { seen += c; }
	print(seen);
	for (char c : "q\xFFr") { print(c + 0, " ", reflect::type_of(c)); }
}
shrink();
string top = "";
for (char c : "top") { top += c; }
print(top);
)JAI", "abcdef ab char\nabcdefxyzxyzh\xC3\xA9\n113 char\n255 char\n114 char\ntop\n", "a shrinking string, auto, var, utf8 and top-level loops");
		});

		test("char_comparisons_in_branch_and_value_positions_match_general_semantics", [this]() {
			three(R"JAI(
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
int count_classes(const string& s) {
	int d = 0; int l = 0; int hi = 0; int eq = 0;
	for (int i = 0; i < s.size(); ++i) {
		char c = s[i];
		if (is_digit(c)) { d += 1; }
		if (is_letter(c)) { l += 1; }
		if (c >= '\x80' && c <= '\xFF') { hi += 1; }
		if (c == 65 || 90 == c) { eq += 1; }
		if (c != '0' && c < 58 && c > 47) { eq += 10; }
	}
	return d * 10000 + l * 100 + hi * 10 + eq;
}
void check_edges() {
	char a = 'A'; char z = 'z'; char hi = '\xFF'; char mid = '\x80'; char lo = '\x7F';
	var va = 'A'; var vi = 65; var vs = "A"; var vs2 = "AA"; var vf = 65.0;
	bool b1 = hi > z;
	bool b2 = mid > lo;
	bool b3 = a == 65 && 65 == a && a <= 65 && a >= 65 && !(a < 65) && !(a > 65);
	bool b4 = hi == 255 && 255 == hi && hi > 127 && 127 < hi;
	bool b5 = (a == "A") && ("A" == a) && !(a == "AA") && (a < "B") && ("@" < a) && (a != "B");
	bool b6 = (va == vi) && (vi == va) && (va == vs) && !(va == vs2) && (va == vf) && (a == 65.0);
	int br = 0;
	if (hi > z) { br += 1; }
	if (mid > lo) { br += 2; }
	if (a == 65) { br += 4; }
	if (65 == a) { br += 8; }
	if (a == "A") { br += 16; }
	if ("A" == a) { br += 32; }
	if (a == "AA") { br += 64; }
	if (va == vi) { br += 128; }
	print(count_classes("A019_zZ\x80\xFF"), " ", b1, b2, b3, b4, b5, b6, " ", br);
}
check_edges();
)JAI", "30442 truetruetruetruetruetrue 191\n", "char comparisons: branch, value, high bytes, int, string, float, var");
		});
	}
};

}

using char_row_tests = jai::foundry::tests::char_row_tests;
FOUNDRY_REGISTER(char_row_tests)
