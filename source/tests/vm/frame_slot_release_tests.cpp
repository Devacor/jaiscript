#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"

#include <string>
#include <utility>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A call's frame releases its slots at its pop: the locals last declared first, then the parameters, whatever kind each slot
// holds, through every push (a method's planned frame, a sibling or probed call, a plain function, a constructor) and every
// exit (a return of a value, of a name or of a binary, a fall-off, a raise). A destructor that runs there may raise, write
// another slot of its frame, or call deep enough to move the value stack; each call below runs three times, so the lanes and
// the entry plans take the later ones.
class frame_slot_release_tests : public suite {
public:
	frame_slot_release_tests() : suite("Frame Slot Release") {}

	static constexpr const char* k_prelude = R"(
		string LOG = "";
		class Token { string name = ""; Token() {} Token(string n) { name = n; } ~Token() { LOG = LOG + name; } }
	)";

	void expect_log(const std::string& program, const std::string& expected) {
		for (int variant = 0; variant < 2; ++variant) {
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			if (variant == 1) {
				eng->type_proofs(false);
			}
			std::string got;
			try {
				got = eng->execute(std::string(k_prelude) + program).as_string();
			} catch (const std::exception& e) {
				got = std::string("threw: ") + e.what();
			}
			check_eq(expected, got, variant == 0 ? "default engine" : "proofs off");
		}
	}

	void forge_tests() override {
		test("slots_die_last_declared_first_at_every_pop", [this]() {
			const std::pair<std::string, std::string> cases[] = {
				{R"(
				class C {
					int ret(Token p, int q) { int a = 1; Token x = Token("x"); float b = 2.0; Token y = Token("y"); string s = "s"; Token z = Token("z"); return a + q; }
					void fall(Token p) { Token x = Token("x"); int a = 1; Token y = Token("y"); }
					int ident(Token p) { Token x = Token("x"); int r = 3; Token y = Token("y"); return r; }
					int binary(int q) { Token x = Token("x"); int r = 3; Token y = Token("y"); return r + q; }
					int inner() { Token x = Token("x"); int r = 1; Token y = Token("y"); return r; }
					int sib(Token p, int q) { Token x = Token("x"); bool f = true; Token y = Token("y"); return q; }
					int outer() { int s = 0; for (int i = 0; i < 3; ++i) { s += inner(); LOG = LOG + "/"; s += sib(Token("p"), i); LOG = LOG + "/"; } return s; }
				}
				class D { int v = 0; D(Token p, int q) { Token x = Token("x"); int a = q; Token y = Token("y"); v = a; } }
				function plain(Token p, int q) -> int { Token x = Token("x"); int a = q; char c = 'c'; Token y = Token("y"); return a; }
				function run() -> void {
					shared_ptr<C> c = new C();
					for (int i = 0; i < 3; ++i) {
						c.ret(Token("p"), i); LOG = LOG + "|";
						c.fall(Token("p")); LOG = LOG + "|";
						c.ident(Token("p")); LOG = LOG + "|";
						c.binary(i); LOG = LOG + "|";
						plain(Token("p"), i); LOG = LOG + "|";
						shared_ptr<D> d = new D(Token("p"), i); LOG = LOG + "|";
						c.outer(); LOG = LOG + "#";
					}
				}
				run(); LOG;
			)", "zyxp|yxp|yxp|yx|yxp|yxp|yx/yxp/yx/yxp/yx/yxp/#zyxp|yxp|yxp|yx|yxp|yxp|yx/yxp/yx/yxp/yx/yxp/#zyxp|yxp|yxp|yx|yxp|yxp|yx/yxp/yx/yxp/yx/yxp/#"},
			};
			check_each(cases, [&](const auto& c) { expect_log(c.first, c.second); });
		});

		test("a_destructor_that_raises_at_a_pop_leaves_the_rest_to_die", [this]() {
			expect_log(R"(
				class Bad { ~Bad() { LOG = LOG + "B"; throw "bad"; } }
				class C { int m(Token p) { Token a = Token("a"); int i = 1; Bad b; Token c = Token("c"); return i; } }
				function f(Token p) -> int { Token a = Token("a"); float g = 1.5; Bad b; Token c = Token("c"); return 2; }
				function run() -> void {
					shared_ptr<C> o = new C();
					for (int k = 0; k < 3; ++k) {
						try { o.m(Token("p")); } catch (e) { LOG = LOG + "!"; } LOG = LOG + "|";
						try { f(Token("q")); } catch (e) { LOG = LOG + "!"; } LOG = LOG + "|";
					}
				}
				run(); LOG;
			)", "cBap!|cBaq!|cBap!|cBaq!|cBap!|cBaq!|");
		});

		test("a_destructor_at_a_pop_writes_another_slot_of_its_frame", [this]() {
			expect_log(R"(
				class Sink { string got = ""; ~Sink() { LOG = LOG + "[" + got + "]"; } }
				class Writer { shared_ptr<Sink> to = null; string name = ""; ~Writer() { to.got = to.got + name; } }
				class Hook { var f = null; ~Hook() { f(); } }
				class C {
					int m(int q) { shared_ptr<Sink> s = new Sink(); int a = q; Writer w1; w1.to = s; w1.name = "1"; Writer w2; w2.to = s; w2.name = "2"; return a; }
				}
				function earlier() -> void { Token t = Token("t"); int n = 1; Hook h; h.f = [&t]() { t = Token("u"); }; }
				function later() -> void { Hook h; int n = 1; Token t = Token("t"); h.f = [&t]() { t = Token("v"); }; }
				function run() -> void {
					shared_ptr<C> c = new C();
					for (int k = 0; k < 3; ++k) {
						c.m(k); LOG = LOG + "|";
						earlier(); LOG = LOG + "|";
						later(); LOG = LOG + "#";
					}
				}
				run(); LOG;
			)", "[21]|uu|vv#[21]|uu|vv#[21]|uu|vv#");
		});

		// the destructors call 150 frames of 17 slots each while the pop walks: the value stack moves under the walk
		test("a_destructor_at_a_pop_that_moves_the_value_stack", [this]() {
			expect_log(R"(
				function deep(int n) -> int {
					if (n == 0) { return 0; }
					int a = n; int b = n + 1; int c = n + 2; int d = n + 3; int e = n + 4; int f = n + 5; int g = n + 6; int h = n + 7;
					string s = "s"; int i = n + 8; int j = n + 9; int k = n + 10; int l = n + 11; int m = n + 12; int o = n + 13; int p = n + 14;
					return deep(n - 1) + 1;
				}
				class Grow { string tag = ""; ~Grow() { LOG = LOG + tag + to_string(deep(150)); } }
				class C { int m(Token p, int q) { Token a = Token("a"); Grow g; g.tag = "g"; Token b = Token("b"); int i = q; Grow h; h.tag = "h"; Token c = Token("c"); return i; } }
				function run() -> void {
					shared_ptr<C> o = new C();
					for (int k = 0; k < 3; ++k) { o.m(Token("p"), k); LOG = LOG + "|"; }
				}
				run(); LOG;
			)", "ch150bg150ap|ch150bg150ap|ch150bg150ap|");
		});
	}
};

}

using frame_slot_release_tests = jai::foundry::tests::frame_slot_release_tests;
FOUNDRY_REGISTER(frame_slot_release_tests)
