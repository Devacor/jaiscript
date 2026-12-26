// A verdict kept for a definition epoch (a read-only parameter or local that binds its source, a map binding that takes its entry's
// values, a landing that re-checks nothing) sees through a call only where the function cannot be
// exchanged without moving the epoch. Every program is one unit, as each top-level run moves the epoch.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

class alias_proof_callee_tests : public suite {
public:
	alias_proof_callee_tests() : suite("Alias Proof Callees") {}

	struct outcome { std::string text; uint64_t aliases = 0; };
	static auto started(const std::string& backend) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend == "interpreter" ? backend_type::interpreter : backend_type::vm);
		if (backend == "vm-reference") { e->vm_reference_mode(true); }
		if (backend == "register form") { detail::engine_access::register_vm(*e, true); }
		stdlib::register_all(*e);
		return e;
	}
	static std::string told(engine& e, const std::string& program) {
		try { return e.execute(program).to_string(); } catch (const std::exception& ex) { return std::string("throw: ") + ex.what(); }
	}
	static outcome run(const std::string& backend, const std::string& program) {
		auto e = started(backend);
		outcome o;
		o.text = told(*e, program);
		o.aliases = detail::engine_access::parameter_alias_binds(*e);
		return o;
	}
	void all(const std::string& name, const std::string& program, const std::string& expected) {
		for (const char* backend : { "interpreter", "vm", "vm-reference", "register form" }) { check_eq(expected, run(backend, prelude() + program).text, name + ", " + backend); }
	}

	static std::string prelude() {
		return "class P { int x = 1; }\n"
		       "P gp;\n"
		       "map<string, int> m = {\"a\": 1, \"b\": 2};\n"
		       "int still() { return 0; }\n"
		       "int touch() { gp.x = gp.x + 1; m[\"b\"] = m[\"b\"] + 1; return gp.x; }\n";
	}

	void forge_tests() override {
		test("a_by_value_parameter_keeps_its_value_when_a_variable_gets_another_function", [this]() {
			all("a function", R"(
				function<int()> f = still;
				int h(P v) { int a = f(); return a * 10 + v.x; }
				string s = `${h(gp)}`; f = touch; s += ` ${h(gp)} ${h(gp)}`; s;
			)", "1 21 32");
			all("a lambda", R"(
				function<int()> f = []() { return 0; };
				int h(P v) { int a = f(); return a * 10 + v.x; }
				string s = `${h(gp)}`; f = []() { return touch(); }; s += ` ${h(gp)} ${h(gp)}`; s;
			)", "1 21 32");
			all("a call further down", R"(
				function<int()> f = still;
				int middle() { return f(); }
				int h(P v) { int a = middle(); return a * 10 + v.x; }
				string s = `${h(gp)}`; f = touch; s += ` ${h(gp)} ${h(gp)}`; s;
			)", "1 21 32");
			all("a var parameter", R"(
				function<int()> f = still;
				int h(var v) { int a = f(); return a * 10 + v.x; }
				string s = `${h(gp)}`; f = touch; s += ` ${h(gp)} ${h(gp)}`; s;
			)", "1 21 32");
			all("a lambda's parameter", R"(
				function<int()> f = still;
				function<int(P)> h = [](P v) -> int { int a = f(); return a * 10 + v.x; };
				string s = `${h(gp)}`; f = touch; s += ` ${h(gp)} ${h(gp)}`; s;
			)", "1 21 32");
			all("a writing reference parameter", R"(
				void reads(int& r) { }
				void writes(int& r) { r = 9; }
				var f = reads;
				int h(P v) { f(v.x); return v.x * 10 + gp.x; }
				string s = `${h(gp)}`; f = writes; s += ` ${h(gp)} ${h(gp)}`; s;
			)", "11 91 91");
		});

		test("a_local_and_a_map_binding_keep_theirs", [this]() {
			all("a local", R"(
				function<int()> f = still;
				int h() { P v = gp; int a = f(); return a * 10 + v.x; }
				string s = `${h()}`; f = touch; s += ` ${h()} ${h()}`; s;
			)", "1 21 32");
			all("a map binding", R"(
				function<int()> f = still;
				string h() { string s = ""; for (auto& [k, v] : m) { int a = f(); s += `${v} `; } return s; }
				string s = h(); f = touch; s += h(); s += h(); s;
			)", "1 2 1 4 1 6 ");
			all("a map binding, a class in the variable", R"(
				class A { int z = 1; }
				class C { int z = touch(); }
				var made = A;
				string h() { string s = ""; for (auto& [k, v] : m) { made(); s += `${v} `; } return s; }
				string s = h(); made = C; s += h(); s += h(); s;
			)", "1 2 1 4 1 6 ");
		});

		test("a_loop_reads_again_what_a_variables_function_wrote", [this]() {
			const std::string walk = R"(
				int G = 1;
				array<int> A = [1, 2, 3, 4, 5, 6, 7, 8];
				int grow() { G = G + 1; return 0; }
				function<int()> f = still;
				int middle(int i) { array<int> s = [i, 1]; return s[1] + f(); }
				int direct(int i) { array<int> s = [i, 1]; return s[1] + f(); }
				int deeper(int i) { array<int> s = [i, 1]; return s[1] + middle(i); }
			)";
			for (const char* callee : { "direct", "deeper" }) {
				all(callee, walk + "int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { s = s + G + A[i & 7] + " + callee + R"((i); } return s; }
					string s = `${walk(40)}`; f = grow; s += ` ${walk(40)} ${G}`; s;
				)", callee == std::string("direct") ? "260 1040 41" : "300 1080 41");
			}
		});

		test("a_parallel_body_constructs_the_class_its_variable_holds_now", [this]() {
			all("a class in a variable", R"(
				class A { int z = 1; }
				class C { int z = 2; }
				var made = A;
				array<int> h() { array<int> o = [0, 0, 0]; parallel_for (int i = 0; i < 3; ++i) { o[i] = made().z; } return o; }
				string s = `${h()}`; made = C; s += ` ${h()}`; made = A; s += ` ${h()}`; s;
			)", "[1, 1, 1] [2, 2, 2] [1, 1, 1]");
		});

		test("a_function_declared_in_a_body_or_a_block_is_not_the_programs_of_its_name", [this]() {
			all("a parameter in a body", R"(
				int outer() { int still() { return touch(); } int h(P v) { int a = still(); return a * 10 + v.x; } return h(gp); }
				`${outer()} ${outer()}`;
			)", "21 32");
			all("a parameter in a block", R"(
				string s = "";
				{ int still() { return touch(); } int h(P v) { int a = still(); return a * 10 + v.x; } s += `${h(gp)} ${h(gp)}`; }
				s;
			)", "21 32");
			all("a local beside it", R"(
				int h() { int still() { return touch(); } int r = 0; if (true) { P v = gp; int a = still(); r = a * 10 + v.x; } return r; }
				`${h()} ${h()}`;
			)", "21 32");
			all("a local of a function beside it", R"(
				int outer() { int still() { return touch(); } int h() { P v = gp; int a = still(); return a * 10 + v.x; } return h(); }
				`${outer()} ${outer()}`;
			)", "21 32");
			all("a map binding", R"(
				string h() { int still() { return touch(); } string s = ""; for (auto& [k, v] : m) { int a = still(); s += `${v} `; } return s; }
				string s = h(); s += h(); s;
			)", "1 4 1 6 ");
			all("a reference parameter", R"(
				void set(int& r) { }
				int outer() { void set(int& r) { r = 9; } int h(P v) { set(v.x); return v.x; } return h(gp); }
				`${outer()} ${gp.x}`;
			)", "9 1");
			all("a block's variable", R"(
				class W { int operator+(int o) { return touch(); } }
				int step = 5;
				string s = "";
				{ var step = W(); auto h = [=](P v) { int a = step + 1; return a * 10 + v.x; }; s += `${h(gp)} ${h(gp)}`; }
				s;
			)", "21 32");
		});

		// What a function writes through one parameter another by-value one never sees, whichever holds the other
		test("a_by_value_parameter_keeps_its_value_when_another_names_what_holds_it", [this]() {
			const std::string pre = R"(
class Tree { float x = 1.0; float y = 2.0; array<int> ids = [1]; }
class Leafy : Tree { float z = 1.0; }
class Grove { array<Tree> trees = [Tree(), Tree()]; Tree best; float s = 0.0; map<string, Tree> named = {"a": Tree()}; array<array<float>> rows = [[1.0], [1.0]]; void bump() { trees[0].x = 5.0; } }
class Wood { array<Grove> groves = [Grove()]; }
class Holder { shared_ptr<Grove> h; }
Grove g; Wood w; shared_ptr<Grove> h = new Grove(); Holder hold; hold.h = h; Leafy leaf;
void reset2() { g = Grove(); w = Wood(); leaf = Leafy(); h.trees = [Tree(), Tree()]; }
void hit(Grove& q) { q.trees[0].x = 5.0; }
void hit2(Grove& q) { hit(q); }
void hitall(Grove& q) { for (Tree& k : q.trees) { k.x = 5.0; } }
void hitarr(array<Tree>& q) { q[0].x = 5.0; }
void hitf(float& r) { r = 5.0; }
void hitvar(var& q) { q.trees[0].x = 5.0; }
void hith(shared_ptr<Grove> q) { q.trees[0].x = 5.0; }
void hitholder(Holder& q) { q.h.trees[0].x = 5.0; }
)";
			const std::vector<std::pair<std::string, std::string>> forms = {
				{ R"(float f0(Tree t, Grove& q) { q.trees[0].x = 5.0; return t.x; })", R"(f0(g.trees[0], g))" },
				{ R"(float f1(Tree t, Grove& q) { q.trees[0].x += 5.0; return t.x; })", R"(f1(g.trees[0], g))" },
				{ R"(float f2(Tree t, Grove& q) { q.trees[0].x++; return t.x; })", R"(f2(g.trees[0], g))" },
				{ R"(float f3(Tree t, Grove& q) { q.best.x = 5.0; return t.x; })", R"(f3(g.best, g))" },
				{ R"(float f4(Tree t, Grove& q) { q.best = Tree(); q.best.x = 5.0; return t.x; })", R"(f4(g.best, g))" },
				{ R"(float f5(Tree t, Grove& q) { q.named["a"].x = 5.0; return t.x; })", R"(f5(g.named["a"], g))" },
				{ R"(float f6(Tree t, Grove& q) { q.trees[0].ids.push(4); return t.ids.size() * 1.0; })", R"(f6(g.trees[0], g))" },
				{ R"(float f7(array<int> t, Grove& q) { q.trees[0].ids.push(4); return t.size() * 1.0; })", R"(f7(g.trees[0].ids, g))" },
				{ R"(float f8(array<int> t, Grove& q) { q.trees[0].ids[0] = 4; return t[0] * 1.0; })", R"(f8(g.trees[0].ids, g))" },
				{ R"(float f9(array<float> t, Grove& q) { q.rows[0][0] = 4.0; return t[0]; })", R"(f9(g.rows[0], g))" },
				{ R"(float f10(Tree t, Grove& q) { hit(q); return t.x; })", R"(f10(g.trees[0], g))" },
				{ R"(float f11(Tree t, Grove& q) { hit2(q); return t.x; })", R"(f11(g.trees[0], g))" },
				{ R"(float f12(Tree t, Grove& q) { hitvar(q); return t.x; })", R"(f12(g.trees[0], g))" },
				{ R"(float f13(Tree t, Grove& q) { hitall(q); return t.x; })", R"(f13(g.trees[0], g))" },
				{ R"(float f14(Tree t, Grove& q) { hitarr(q.trees); return t.x; })", R"(f14(g.trees[0], g))" },
				{ R"(float f15(Tree t, Grove& q) { hitf(q.trees[0].x); return t.x; })", R"(f15(g.trees[0], g))" },
				{ R"(float f16(Tree t, Grove& q) { for (Tree& k : q.trees) { k.x = 5.0; } return t.x; })", R"(f16(g.trees[0], g))" },
				{ R"(float f17(Tree t, Wood& q) { for (Grove& k : q.groves) { k.trees[0].x = 5.0; } return t.x; })", R"(f17(w.groves[0].trees[0], w))" },
				{ R"(float f18(Grove t, Wood& q) { q.groves[0].trees[0].x = 5.0; return t.trees[0].x; })", R"(f18(w.groves[0], w))" },
				{ R"(float f19(Tree t, Grove& q) { q.bump(); return t.x; })", R"(f19(g.trees[0], g))" },
				{ R"(float f20(Tree t, Grove& q) { auto w2 = [&q]() { q.trees[0].x = 5.0; }; w2(); return t.x; })", R"(f20(g.trees[0], g))" },
				{ R"(float f21(Tree t, Grove& q) { auto w2 = [&]() { hit2(q); }; w2(); return t.x; })", R"(f21(g.trees[0], g))" },
				{ R"(float f22(Tree t, Grove& q) { Tree& k = q.trees[0]; k.x = 5.0; return t.x; })", R"(f22(g.trees[0], g))" },
				{ R"(float f23(var t, Grove& q) { q.trees[0].x = 5.0; return t.x; })", R"(f23(g.trees[0], g))" },
				{ R"(float f24(var t, Grove& q) { hit2(q); return t.x; })", R"(f24(g.trees[0], g))" },
				{ R"(float f25(var t, var& q) { q.trees[0].x = 5.0; return t.x; })", R"(f25(g.trees[0], g))" },
				{ R"(float f26(Tree t, var& q) { q.trees[0].x = 5.0; return t.x; })", R"(f26(g.trees[0], g))" },
				{ R"(float f27(Tree t, auto& q) { q.trees[0].x = 5.0; return t.x; })", R"(f27(g.trees[0], g))" },
				{ R"(float f28(Leafy t, Tree& q) { q.x = 5.0; return t.x; })", R"(f28(leaf, leaf))" },
				{ R"(float f29(Tree t, Leafy& q) { q.x = 5.0; return t.x; })", R"(f29(leaf, leaf))" },
				{ R"(float f30(Tree t, shared_ptr<Grove> q) { q.trees[0].x = 5.0; return t.x; })", R"(f30(h.trees[0], h))" },
				{ R"(float f31(Tree t, shared_ptr<Grove> q) { hith(q); return t.x; })", R"(f31(h.trees[0], h))" },
				{ R"(float f32(Tree t, shared_ptr<Grove> q) { hit(q); return t.x; })", R"(f32(h.trees[0], h))" },
				{ R"(float f33(Tree t, var q) { hith(q); return t.x; })", R"(f33(h.trees[0], h))" },
				{ R"(float f34(Tree t, var q) { hit(q); return t.x; })", R"(f34(h.trees[0], h))" },
				{ R"(float f35(Tree t, var q) { hitvar(q); return t.x; })", R"(f35(h.trees[0], h))" },
				{ R"(float f36(Tree t, Holder& q) { q.h.trees[0].x = 5.0; return t.x; })", R"(f36(h.trees[0], hold))" },
				{ R"(float f37(Tree t, Holder& q) { hitholder(q); return t.x; })", R"(f37(h.trees[0], hold))" },
				{ R"(float f38(Tree t, Holder& q) { hit(q.h); return t.x; })", R"(f38(h.trees[0], hold))" },
				{ R"(float f39(Tree t, Holder q) { hit(q.h); return t.x; })", R"(f39(h.trees[0], hold))" },
				{ R"(float f40(Grove& q) { Tree t = q.trees[0]; q.trees[0].x = 5.0; return t.x; })", R"(f40(g))" },
				{ R"(float f41(Grove& q) { Tree t = q.trees[0]; hit2(q); return t.x; })", R"(f41(g))" },
				{ R"(float f42(Grove q) { Tree t = q.trees[0]; hit2(q); return t.x; })", R"(f42(g))" },
				{ R"(float f43(Wood& q) { Tree t = q.groves[0].trees[0]; hit(q.groves[0]); return t.x; })", R"(f43(w))" },
				{ R"(float f44(Wood q) { Tree t = q.groves[0].trees[0]; hit2(q.groves[0]); return t.x; })", R"(f44(w))" },
				{ R"(float f45(Grove q, Grove& r) { Tree t = q.trees[0]; hit2(r); return t.x; })", R"(f45(g, g))" },
				{ R"(float f46(Grove q, Wood& r) { Tree t = q.trees[0]; r.groves[0].trees[0].x = 5.0; return t.x; })", R"(f46(w.groves[0], w))" },
				{ R"(float f47(Grove q, Wood& r) { Tree t = q.trees[0]; hit2(r.groves[0]); return t.x; })", R"(f47(w.groves[0], w))" },
				{ R"(float f48() { Tree t = g.trees[0]; hit2(g); return t.x; })", R"(f48())" },
				{ R"(float k2(Grove& r) { r.trees[0].x = 5.0; return 0.0; } float f49(Grove& r) { Tree t = g.trees[0]; k2(r); return t.x; })", R"(f49(g))" },
				{ R"(float f50(Grove& q) { float r = 0.0; for (Tree t : q.trees) { q.trees[0].x = 5.0; r = t.x; break; } return r; })", R"(f50(g))" },
				{ R"(float f51(Grove& q) { float r = 0.0; for (Tree t : q.trees) { hit2(q); r = t.x; break; } return r; })", R"(f51(g))" },
				{ R"(float f52(Wood& q) { float r = 0.0; for (Tree t : q.groves[0].trees) { hit2(q.groves[0]); r = t.x; break; } return r; })", R"(f52(w))" },
				{ R"(float f53(array<Tree>& a, Grove& q) { float r = 0.0; for (Tree t : a) { hit2(q); r = t.x; break; } return r; })", R"(f53(g.trees, g))" },
				{ R"(float f54(array<Tree> a, Grove& q) { float r = 0.0; for (Tree t : a) { hit2(q); r = t.x; break; } return r; })", R"(f54(g.trees, g))" },
				{ R"(float f55(Tree t, Grove& q) { q.s = 5.0; return t.x; })", R"(f55(g.trees[0], g))" },
				{ R"(float f56(Tree t) { g.trees[0].x = 5.0; return t.x; })", R"(f56(g.trees[0]))" },
				{ R"(auto f57 = (Tree t, Grove& q) => { q.trees[0].x = 5.0; return t.x; };)", R"(f57(g.trees[0], g))" },
				{ R"(auto f58 = (t, Grove& q) => { hit2(q); return t.x; };)", R"(f58(g.trees[0], g))" },
				{ R"(float f59() { Tree t = h.trees[0]; hit(h); return t.x; })", R"(f59())" },
				{ R"(float f60(shared_ptr<Grove> q) { Tree t = q.trees[0]; q.trees[0].x = 5.0; return t.x; })", R"(f60(h))" },
				{ R"(float f61(shared_ptr<Grove> q) { float r = 0.0; for (Tree t : q.trees) { hit(q); r = t.x; break; } return r; })", R"(f61(h))" },
				{ R"(float f62(Holder& q) { float r = 0.0; for (Tree t : q.h.trees) { hith(h); r = t.x; break; } return r; })", R"(f62(hold))" },
				{ R"(float f63(array<Tree> t, Grove& q) { hit2(q); return t[0].x; })", R"(f63(g.trees, g))" },
				{ R"(float f64(map<string, Tree> t, Grove& q) { q.named["a"].x = 5.0; return t["a"].x; })", R"(f64(g.named, g))" },
			};
			// a write to what can hold no part of the argument keeps the proof
			const std::vector<std::pair<std::string, std::string>> kept = {
				{ "float k0(Tree t, Grove& q) { q.s += t.x; return t.x; }", "k0(g.trees[0], g)" },
				{ "float k1(Tree t, Grove& q) { q.s = 5.0; ++q.s; return t.x; }", "k1(g.trees[0], g)" },
				{ "float k3(Tree t, Tally& q) { q.log.push(t.x); q.n += 1; return t.x; }", "k3(g.trees[0], tally)" },
				{ "float k4(Tree t, Tally& q, const Tally& o) { q = o; return t.x; }", "k4(g.trees[0], tally, spare)" },
				{ "void note(Tally& q, float v) { q.log.push(v); } float k5(Tree t, Tally& q) { note(q, t.x); return t.x; }", "k5(g.trees[0], tally)" },
			};
			for (const char* backend : { "interpreter", "vm", "vm-reference", "register form" }) {
				auto e = started(backend);
				told(*e, pre + "class Tally { int n = 0; array<float> log; } Tally tally; Tally spare;");
				for (const auto& [declared, called] : forms) {
					check_eq(std::string("1.0 1.0"), told(*e, declared + "\nreset2(); string first = `${" + called + "}`; reset2(); first + ` ${" + called + "}`;"), declared + ", " + backend);
				}
				for (const auto& [declared, called] : kept) {
					const uint64_t before = detail::engine_access::parameter_alias_binds(*e);
					check_eq(std::string("1.0"), told(*e, declared + "\nreset2(); `${" + called + "}`;"), declared + ", " + backend);
					check_eq(e->parameter_alias(), detail::engine_access::parameter_alias_binds(*e) > before, declared + ", " + backend + ": reads its argument where it lies");
				}
			}
		});
		test("a_function_called_by_its_name_keeps_the_proof", [this]() {
			const outcome vm = run("vm", prelude() + "int h(P v) { int a = still(); return a * 10 + v.x; } int s = 0; for (int i = 0; i < 50; ++i) { s += h(gp); } s;");
			check_eq(std::string("50"), vm.text);
			check_true(vm.aliases > 0, std::to_string(vm.aliases) + " alias binds");
		});
	}
};

} // namespace jai::foundry::tests

using alias_proof_callee_tests = jai::foundry::tests::alias_proof_callee_tests;
FOUNDRY_REGISTER(alias_proof_callee_tests)
