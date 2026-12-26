#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// A value read where branches meet, in a typed block or out of one, and a value that leaves a block: what the source's own slot would hold there. Each program gives the
// interpreter's answer on the VM, with and without its proofs, on the reference VM and in registers with its loops placed each way
class typed_block_join_tests : public suite {
public:
	typed_block_join_tests() : suite("Typed Block Joins") {}

	void forge_tests() override {
		// One arm is a value of no known kind and the other an int or a float: each function sums what its loop read after them
		test("the_arms_of_an_inlined_body_land_in_one_value", [this]() {
			agree(sums(R"(
				function name_first(a) { if (a % 2 == 0) { return a; } return a * 7; }
				function name_last(a) { if (a % 2 == 0) { return a * 7; } return a; }
				function halved(int a) { if (a % 2 == 0) { return a; } return a * 0.5; }
				function two_kinds(a) { if (a % 2 == 0) { return a * 3; } return a * 0.5; }
				function ternary(a) { return a % 2 == 0 ? a : a * 7; }
				function and_test(a) { return a % 2 == 0 && a * 7 > 3 ? -a : 5; }
				function or_test(a) { return a % 2 == 0 || a > 30 ? 5 : a; }
				float s0(int n) { float l = 0; for (int i = 0; i < n; ++i) { auto y = name_first(i); l += y; } return l; }
				float s1(int n) { float l = 0; for (int i = 0; i < n; ++i) { auto y = name_last(i); l += y; } return l; }
				float s2(int n) { float l = 0; for (int i = 0; i < n; ++i) { var y = halved(i); l += y; } return l; }
				float s3(int n) { float l = 0; for (int i = 0; i < n; ++i) { var y = two_kinds(i); l += y; } return l; }
				float s4(int n) { float l = 0; for (int i = 0; i < n; ++i) { float y = ternary(i); l += y; } return l; }
				float s5(int n) { float l = 0; for (int i = 0; i < n; ++i) { l += and_test(i); } return l; }
				float s6(int n) { float l = 0; for (int i = 0; i < n; ++i) { l += or_test(i) * 2 - or_test(i); } return l; }
				float s7(int n) { int l = 0; for (int i = 0; i < n; ++i) { if (name_first(i) > 100) { ++l; } } return l; }
				float s8(int n) { int l = 0; for (int i = 0; i < n; ++i) { int y = name_last(i); l += y; } return l; }
			)", 9));
		});
		test("three_arms_and_more_land_in_one_value", [this]() {
			agree(sums(R"(
				function three(a) { if (a % 3 == 0) { return a; } if (a % 3 == 1) { return a * 7; } return 5; }
				function negated(a) { if (a % 3 == 0) { return 5; } if (a % 3 == 1) { return a; } return -a; }
				function four(a) { if (a % 4 == 0) { return a; } if (a % 4 == 1) { return a * 7; } if (a % 4 == 2) { return 5; } return a * 0.5; }
				function nested(a) { return a % 3 == 0 ? a : a % 3 == 1 ? a * 7 : 5; }
				function switched(a) { switch (a % 3) { case 0: return a; case 1: return a * 7; default: return 5; } }
				float s0(int n) { float l = 0; for (int i = 0; i < n; ++i) { auto y = three(i); l += y; } return l; }
				float s1(int n) { float l = 0; for (int i = 0; i < n; ++i) { auto y = negated(i); l += y; } return l; }
				float s2(int n) { float l = 0; for (int i = 0; i < n; ++i) { l += four(i); } return l; }
				float s3(int n) { float l = 0; for (int i = 0; i < n; ++i) { int y = nested(i); l += y; } return l; }
				float s4(int n) { float l = 0; for (int i = 0; i < n; ++i) { auto y = switched(i); l += y; } return l; }
			)", 5));
		});
		// The loop's own ternary, given to an inlined call or added to another
		test("the_arms_of_a_loops_own_ternary_land_in_one_value", [this]() {
			agree(sums(R"(
				function twice(q) { return q * 2; }
				float s0(int n) { float l = 0; array<int> ks = [4, 5, 6]; for (int i = 0; i < n; ++i) { var v = i; l += twice(v % 2 == 0 ? 5 : ks[v % 3]); } return l; }
				float s1(int n) { float l = 0; array<int> ks = [4, 5, 6]; for (int i = 0; i < n; ++i) { var v = i; l += twice(v % 2 == 0 || v * 7 > 90 ? ks[v % 3] : 5); } return l; }
				float s2(int n) { float l = 0; var z = 0; for (int i = 0; i < n; ++i) { z = i; float y = (i % 2 == 0 ? z : z * 7) + (i % 3 == 0 ? z * 0.5 : z); l += y; } return l; }
			)", 3));
		});
		// An auto parameter locks to the type of a typed value and takes any from a var
		test("a_var_that_leaves_a_block_is_still_a_var", [this]() {
			agree(R"(
				function tk(auto q) { try { q = "u"; } catch (e) { return "locked"; } return "var"; }
				function id(a) { return a; }
				function v1(int n) { var s = 0; for (int i = 0; i < n; ++i) { s += i; } return s; }
				function v2(int n) { var s = 0.5; for (int i = 0; i < n; ++i) { s += i; } if (s > 3.0) { return s; } return n; }
				function v3(int n) { var s = false; for (int i = 0; i < n; ++i) { s = !s; } return s; }
				function v4(int n) { var s = 0; for (int i = 0; i < n; ++i) { s += i; } return s + 1; }
				int v5(int n) { var s = 0; for (int i = 0; i < n; ++i) { s += i; } return s; }
				function a1(int n) { string r = ""; for (int i = 0; i < n; ++i) { auto y = id(i); if (i == n - 1) { r = tk(y); } } return r; }
				function a2(int n) { string r = ""; for (int i = 0; i < n; ++i) { var z = i; auto y = z; if (i == n - 1) { r = tk(y); } } return r; }
				function a3(int n) { string r = ""; for (int i = 0; i < n; ++i) { auto y = i; if (i == n - 1) { r = tk(y); } } return r; }
				function a4(int n) { string r = ""; for (int i = 0; i < n; ++i) { var y = 1; y = i; if (i == n - 1) { r = tk(y); } } return r; }
				string all = "";
				for (int k = 0; k < 2; ++k) { all += `${tk(v1(3000))} ${tk(v2(3000))} ${tk(v2(1))} ${tk(v3(3000))} ${tk(v4(3000))} ${tk(v5(3000))} ${a1(3000)} ${a2(3000)} ${a3(3000)} ${a4(3000)};`; }
				all;
			)");
		});
		test("an_inlined_bodys_untyped_result_is_a_var", [this]() {
			agree(R"(
				function tk(auto q) { try { q = "u"; } catch (e) { return "locked"; } return "var"; }
				function one(a) { return a; }
				var named(var a) { return a; }
				int whole(var a) { return a; }
				function sum(a) { return a + 1; }
				function sel(a, b) { if (a > 5) { return a; } return b; }
				function pick(a, int b) { return a > 5 ? a : b; }
				function local(int a) { var x = a; x += 1; return x; }
				class P { static function same(a) { return a; } };
				function r1(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return one(n); }
				function r2(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return named(n); }
				function r3(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return whole(n); }
				function r4(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return sum(n); }
				function r5(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return sel(n, 3); }
				function r6(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return pick(n, 3); }
				function r7(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return local(n); }
				function r8(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += i; } return P::same(n); }
				`${tk(r1(40))} ${tk(r2(40))} ${tk(r3(40))} ${tk(r4(40))} ${tk(r5(40))} ${tk(r5(2))} ${tk(r6(40))} ${tk(r6(2))} ${tk(r7(40))} ${tk(r8(40))}`;
			)");
		});
		test("what_a_leaf_hands_on_of_a_var_is_a_var", [this]() {
			agree(R"(
				function tk(auto q) { try { q = "u"; } catch (e) { return "locked"; } return "var"; }
				function one(a) { return a; }
				function local(int a) { var x = a; return x; }
				function typed(int a) { return a; }
				function more(a) { return a + 1; }
				class H {
					var x = 0; int n = 4; var xs = [1, 2, 3];
					function same(a) { return a; }
					function held() { var v = n; return v; }
					function put(a) { xs[0] = a; }
					function put_typed(int a) { xs[0] = a; }
					function put_more(a) { xs[0] = a + 1; }
				};
				function write(var& xs, a) { xs[1] = a; }
				H h = H();
				function returned(int n) { return one(n); }
				function chosen(int n) { return n > 2 ? one(n) : 3; }
				function coalesced(int n) { return local(n) ?? 3; }
				function method(int n) { return h.same(n); }
				function field_local(int n) { return h.held(); }
				function given(int n) { return `${tk(one(n))} ${tk(local(n))} ${tk(h.same(n))} ${tk(h.held())} ${tk(typed(n))} ${tk(more(n))}`; }
				function bound(int n) { const auto& y = one(n); const auto& z = h.same(n); const auto& w = more(n); return `${tk(y)} ${tk(z)} ${tk(w)}`; }
				function kept(int n) { h.x = one(n); return tk(h.x); }
				function stored(int n) { h.put(n); string r = tk(h.xs[0]); h.put_typed(n); r += tk(h.xs[0]); h.put_more(n); return r + tk(h.xs[0]); }
				function through(int n) { var gs = [1, 2, "x"]; write(gs, n); return tk(gs[1]); }
				function summed(int n) { int s = one(n); s += one(n) * local(n) + h.same(n); one(n); return s; }
				string all = "";
				for (int k = 0; k < 4; ++k) {
					all += `${tk(returned(9))} ${tk(chosen(9))} ${tk(chosen(1))} ${tk(coalesced(9))} ${tk(method(9))} ${tk(field_local(9))} ${given(9)} ${bound(9)} ${kept(9)} ${stored(9)} ${through(9)} ${summed(9)};`;
				}
				all;
			)");
		});
		// The left side of a ?? that stands jumps past the right side's last instruction: what takes the value waits for both
		test("a_coalesced_value_is_taken_whichever_side_gave_it", [this]() {
			agree(R"(
				var g = 0;
				function declared(a, b) { var y = a ?? b * 7; return y; }
				function converted(a, b) { float y = a ?? b * 7; return y; }
				function element(a, b) { array<int> ks = [4, 5, 6]; auto y = a ?? ks[b % 3]; return y; }
				function assigned(a, b) { var y = 0; y = a ?? b * 7; return y; }
				function chained(a, b) { var y = 0; var z = y = a ?? b * 7; return [y, z]; }
				function added(a, b) { float l = 1; l += a ?? b * 7; return l; }
				function global(a, b) { g = a ?? b * 7; g += a ?? b * 7; return g; }
				function nested(a, b, c) { var y = a ?? b ?? c * 7; return y; }
				function branch(a, b) { if (a ?? b < 4) { return 1; } return 2; }
				function picked(a, b) { return (a ?? b < 4) ? 1 : 2; }
				function both(a, b) { return (a ?? b < 4) && b > 1; }
				function turns(a) { int n = 0; while (a ?? n < 4) { if (++n > 9) { break; } } return n; }
				function whole(a, b) { var y = (a ?? b) * 7; return y; }
				string all = "";
				string of(a, b) {
					return `${declared(a, b)} ${converted(a, b)} ${element(a, b)} ${assigned(a, b)} ${chained(a, b)} ${added(a, b)} ${global(a, b)} ${nested(null, a, b)} ` +
					       `${branch(a, b)} ${picked(a, b)} ${both(a, b)} ${turns(a)} ${whole(a, b)}`;
				}
				for (int k = 0; k < 3; ++k) { all += `${of(3, 2)}; ${of(null, 2)}; ${of(null, 5)}; ${of(0, 2)}; `; }
				var at_top = 3 ?? g * 7;
				all += `${at_top} ${branch(false, 2)} ${picked(false, 2)} ${both(false, 2)} ${turns(false)}`;
				all;
			)");
			agree(sums(R"(
				float s0(int n) { float l = 0; array<var> xs = [null, 7]; for (int i = 0; i < n; ++i) { var v = i; auto y = xs[v % 2] ?? v * 7; l += y; } return l; }
				float s1(int n) { float l = 0; array<var> xs = [null, 7]; for (int i = 0; i < n; ++i) { var v = i; l += (xs[v % 2] ?? v * 0.5); } return l; }
				float s2(int n) { float l = 0; for (int i = 0; i < n; ++i) { var v = i; float y = (v % 2 == 0 ? null : v) ?? v * 7; l += y; } return l; }
				float s3(int n) { float l = 0; array<var> xs = [null, 0]; for (int i = 0; i < n; ++i) { if (xs[i % 2] ?? i < 40) { ++l; } } return l; }
			)", 4));
		});
	}

private:
	// Each function's sums over a few lengths, or its error, on a line of its own
	static std::string sums(const std::string& a_functions, int a_count) {
		std::string result = a_functions + "\nstring all = \"\";\n";
		for (int i = 0; i < a_count; ++i) {
			const std::string name = "s" + std::to_string(i);
			result += "try { for (int k = 0; k < 3; ++k) { all += `${" + name + "(300 + k)} `; } } catch (e) { all += `" + name + " ${e} `; }\n";
		}
		return result + "all;";
	}

	void agree(const std::string& a_source) {
		using access = jai::detail::engine_access;
		const std::string expected = answer(*engine_of(backend_type::interpreter), a_source);
		check_eq(expected, answer(*engine_of(backend_type::vm), a_source), "the vm");
		auto unproven = engine_of(backend_type::vm);
		unproven->type_proofs(false);
		check_eq(expected, answer(*unproven, a_source), "the vm without proofs");
		auto reference = engine_of(backend_type::vm);
		reference->vm_reference_mode(true);
		check_eq(expected, answer(*reference, a_source), "the reference vm");
		for (const access::loops place : { access::loops::when_hot, access::loops::never, access::loops::at_once, access::loops::watched }) {
			auto registers = engine_of(backend_type::vm);
			access::register_vm(*registers, true);
			access::register_loops(*registers, place);
			check_eq(expected, answer(*registers, a_source), "registers, loops " + std::to_string(static_cast<int>(place)));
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

using typed_block_join_tests = jai::foundry::tests::typed_block_join_tests;
FOUNDRY_REGISTER(typed_block_join_tests)
