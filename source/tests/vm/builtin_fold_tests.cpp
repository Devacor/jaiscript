// A pure builtin over literal arguments (a math:: row, a result-only string method on a string literal) compiles to the constant the
// run would compute; an error, a value of another kind, a rebindable name and the reference mode keep the call. Every case holds the
// interpreter, the vm and its reference mode to one text, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class builtin_fold_tests : public suite {
public:
	builtin_fold_tests() : suite("Builtin Folds") {}

	enum class mode { interp, vm, reference };
	struct outcome { std::string text; std::string listing; };

	static outcome run_on(mode m, const std::string& script, bool proofs, uint32_t miss_every = 0, bool listed = false) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		outcome result;
		if (listed) { e->disassembly_sink([&result](const std::string& listing, const std::string&) { result.listing += listing; result.listing += "\n"; }); }
		try { result.text = e->execute(script).to_string(); }
		catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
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

	both three(const std::string& script, const std::string& expected, const std::string& what) {
		both proven;
		for (bool proofs : { true, false }) {
			const outcome interp = run_on(mode::interp, script, proofs);
			const outcome vm = run_on(mode::vm, script, proofs);
			const outcome reference = run_on(mode::reference, script, proofs);
			const std::string tag = what + (proofs ? "" : " (proofs off)");
			check_eq(expected, interp.text, tag + ": the interpreter");
			check_eq(interp.text, vm.text, tag + ": the vm");
			check_eq(interp.text, reference.text, tag + ": the reference mode");
			if (proofs) {
				proven = { run_on(mode::vm, script, proofs, 0, true), run_on(mode::reference, script, proofs, 0, true) };
				check_eq(interp.text, proven.vm.text, tag + ": the vm, listed");
				check_eq(interp.text, proven.reference.text, tag + ": the reference mode, listed");
			}
			if (engine::miss_injection_available()) {
				for (uint32_t every : { 1u, 2u, 3u }) { check_eq(interp.text, run_on(mode::vm, script, proofs, every).text, tag + ": a miss every " + std::to_string(every)); }
			}
		}
		return proven;
	}

	void forge_tests() override {
		test("math_rows_over_literals_compile_to_their_values", [this]() {
			const both r = three(R"JAI(
float root() { return math::sqrt(2.0); }
int ints() { return math::abs(-7) + math::min(3, 9) * 10 + math::sign(-2.5) * 100 + math::itrunc(7.9) * 1000 + math::wrap_add(9223372036854775807, 2) * 0; }
float nested() { return math::sqrt(math::abs(-16.0)) + math::pow(2.0, math::max(3, 2)); }
bool flags() { return math::is_nan(math::sqrt(-1.0)) && !math::is_inf(1.0); }
float signed_zero() { return math::round(-0.25); }
to_string(root()) + " " + to_string(ints()) + " " + to_string(nested()) + " " + to_string(flags()) + " " + to_string(signed_zero());
)JAI", "1.4142135623730951 6937 12.0 true -0.0", "unary, pair, nested, bool and signed-zero rows");
			for (const char* fn : { "root", "ints", "nested", "flags", "signed_zero" }) {
				const std::string body = listing_of(r.vm.listing, fn);
				check_true(!body.empty() && !has(body, "MATH"), std::string(fn) + " folds every math call:\n" + body);
			}
			check_true(has(listing_of(r.reference.listing, "root"), "MATH"), "the reference mode keeps the call:\n" + listing_of(r.reference.listing, "root"));
		});

		test("a_folded_value_lands_as_a_literal_does", [this]() {
			const both r = three(R"JAI(
float declared(float x) { float k = math::sqrt(4.0); return k * x; }
float widened(float x) { float k = math::abs(-3); return k + x; }
float stored(float x) { float k = 0.0; k = math::pow(2.0, 3); return k + x; }
float looped(float x) { float acc = 0.0; for (int i = 0; i < 10; ++i) { acc += x * math::sqrt(4.0); } return acc; }
to_string(declared(1.5)) + " " + to_string(widened(0.5)) + " " + to_string(stored(0.5)) + " " + to_string(looped(1.0));
)JAI", "3.0 3.5 8.5 20.0", "a declaration, a widening declaration, a store, a loop's operand");
			const std::string loop = listing_of(r.vm.listing, "looped");
			check_true(!has(loop, "MATH"), "the loop closes around the constant:\n" + loop);
		});

		test("string_methods_on_a_literal_receiver_compile_to_their_values", [this]() {
			const both r = three(R"JAI(
int found() { return ("abc b").find("b") + ("hello").size() * 10 + ("42").to_int(0) * 100; }
string cut() { return ("hello").substr(1, 3); }
char letter() { return ("abc").at(1); }
bool starts() { return ("abc").starts_with("ab") && !("abc").contains("z"); }
string own() { string s = ("hello").substr(1); s.append("!"); return s; }
to_string(found()) + " " + cut() + " " + to_string(letter()) + " " + to_string(starts()) + " " + own() + own();
)JAI", "4251 ell b true ello!ello!", "find, size, to_int, substr, at, starts_with, contains, a copy appended");
			for (const char* fn : { "found", "cut", "letter", "starts" }) {
				const std::string body = listing_of(r.vm.listing, fn);
				check_true(!body.empty() && !has(body, "CALL_BUILTIN") && !has(body, "CALL_METHOD"), std::string(fn) + " folds every method call:\n" + body);
			}
		});

		test("an_error_a_null_or_a_rebindable_name_keeps_the_call", [this]() {
			const both r = three(R"JAI(
int overflow() { return math::abs(-9223372036854775807 - 1); }
char outside() { return ("abc").at(10); }
var no_fallback() { return ("x").to_int(); }
string host_entry() { return string::repeat("ab", 2); }
namespace math { float sqrt(float x) { return 1.0; } }
float reserved() { return math::sqrt(9.0); }
string r = "";
try { overflow(); } catch (e) { r += e + "|"; }
try { outside(); } catch (e) { r += e + "|"; }
r += to_string(no_fallback()) + "|" + host_entry() + "|" + to_string(reserved());
)JAI", "Integer overflow in math::abs|at() index out of bounds|null|abab|3.0", "an overflow, an index error, a null result, a host entry, the reserved namespace");
			check_true(has(listing_of(r.vm.listing, "overflow"), "MATH"), "the overflowing call stays:\n" + listing_of(r.vm.listing, "overflow"));
			check_true(has(listing_of(r.vm.listing, "outside"), "CALL_BUILTIN"), "the failing method stays:\n" + listing_of(r.vm.listing, "outside"));
			check_true(has(listing_of(r.vm.listing, "no_fallback"), "CALL_BUILTIN"), "a null result stays a call:\n" + listing_of(r.vm.listing, "no_fallback"));
			check_true(has(listing_of(r.vm.listing, "host_entry"), "CALL"), "a host entry's name may be rebound: its call stays:\n" + listing_of(r.vm.listing, "host_entry"));
			check_true(!has(listing_of(r.vm.listing, "reserved"), "MATH"), "math:: names the intrinsic whatever the script declares:\n" + listing_of(r.vm.listing, "reserved"));
		});
	}
};

}

using builtin_fold_tests = jai::foundry::tests::builtin_fold_tests;
FOUNDRY_REGISTER(builtin_fold_tests)
