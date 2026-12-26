// A value graft where another graft mechanism stands at the same site: value parameters bound from the operand stack beside a value operand
// read into its temp, a value graft inside a bound argument, a bool call over value operands in a condition (no branch landing), a qualified
// callee that returns a value class, auto locals as receivers. Every program prints the same text on every backend, with inline locals and
// without.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>

namespace jai::foundry::tests {

class value_graft_meeting_tests : public suite {
public:
	value_graft_meeting_tests() : suite("Value Graft Meetings") {}

	static constexpr const char* k_v = R"(
		class V {
			float x = 0.0;
			float y = 0.0;
			V(float a_x, float a_y) { x = a_x; y = a_y; }
			V operator-(const V& o) { return V(x - o.x, y - o.y); }
			V operator*(float k) { return V(x * k, y * k); }
			bool longer(const V& o) { return x * x + y * y > o.x * o.x + o.y * o.y; }
			string text() { return `(${x}, ${y})`; }
		}
		class Box { V pos = V(1.0, 2.0); V size = V(0.5, 0.5); }
		V scaled(float k, V v) { return V(v.x * k, v.y * k); }
		V mix(V a, float k, const V& b) { return V(a.x + b.x * k, a.y + b.y * k); }
		bool near(const V& a, const V& b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) < 1.0; }
	)";

	static std::string run(const std::string& a_program, bool a_registers = true) {
		auto out = std::make_shared<std::ostringstream>();
		auto eng = make_engine();
		if (!a_registers) { detail::engine_access::register_vm(*eng, false); }
		jai::stdlib::register_all(*eng);
		eng->set_output_stream(out);
		try {
			eng->execute(a_program);
		} catch (const std::exception& e) {
			*out << "raised: " << e.what() << "\n";
		}
		return out->str();
	}

	// the program prints a_expected in registers and in the general form
	void check_forms(const std::string& a_program, const std::string& a_expected) {
		check_eq(a_expected, run(a_program), "registers");
		check_eq(a_expected, run(a_program, false), "general form");
	}

	void forge_tests() override {
		// outside a loop a value parameter's argument stays on the operand stack until the bind; a const V& operand beside it lands in its temp,
		// a call among the arguments runs once in its place, a value graft in a bound argument is the bound object, and a bound object is a copy
		test("value_parameters_bound_from_the_stack_beside_a_value_operand", [this]() {
			check_forms(std::string(k_v) + R"(
				int bumps = 0;
				float bump() { bumps += 1; print(`bump ${bumps}`); return 1.5; }
				function run() {
					V a = V(3.0, 4.0);
					Box box;
					float k = 2.0;
					V c = scaled(k, box.pos);
					V d = mix(box.pos, k + 1.0, box.pos);
					V e = mix(a, k, box.size);
					V f = mix(box.pos, bump(), box.size);
					V g = scaled(k, a - box.pos);
					print(c.text() + " " + d.text() + " " + e.text() + " " + f.text() + " " + g.text());
					box.pos = V(9.0, 9.0);
					print(box.pos.text() + " " + c.text());
				}
				run();
				function looped() {
					Box box;
					V a = V(3.0, 4.0);
					float k = 2.0;
					string out = "";
					for (int i = 0; i < 2; ++i) {
						V d = mix(box.pos, k + 1.0, box.pos);
						V g = scaled(k, a - box.pos);
						out += d.text() + " " + g.text() + " ";
					}
					print(out);
				}
				looped();
			)", "bump 1\n(2.0, 4.0) (4.0, 8.0) (4.0, 5.0) (1.75, 2.75) (4.0, 4.0)\n(9.0, 9.0) (2.0, 4.0)\n(4.0, 8.0) (4.0, 4.0) (4.0, 8.0) (4.0, 4.0) \n");
		});

		// a bool method or function over value operands as a condition's leaf (if, !, else, &&, a ternary, while): it grafts through its result
		// temp, never as the condition's branches
		test("a_condition_over_value_operands_grafts_through_its_result", [this]() {
			check_forms(std::string(k_v) + R"(
				function conds() {
					Box box;
					V a = V(3.0, 4.0);
					string out = "";
					if (box.pos.longer(box.size)) { out += "longer "; }
					if (!box.size.longer(box.pos)) { out += "shorter "; }
					if (near(box.pos, box.size)) { out += "near "; } else { out += "far "; }
					bool both = box.pos.longer(box.size) && near(a, box.pos);
					out += `${both} `;
					out += box.size.longer(a) ? "yes " : "no ";
					int n = 0;
					while (box.pos.longer(box.size) && n < 5) { box.pos = box.pos * 0.5; n += 1; }
					out += `${n}`;
					print(out);
				}
				conds();
			)", "longer shorter far false no 2\n");
		});

		// a namespace's function or a class's static method that returns a value class: its body's construction names the class in its own
		// scope first, so the site stays a call
		test("a_qualified_callee_returning_a_value_class_stays_a_call", [this]() {
			check_forms(std::string(k_v) + R"(
				namespace geo { V make(float a, float b) { return V(a, b); } }
				class W {
					float x = 0.0;
					float y = 0.0;
					W(float a_x, float a_y) { x = a_x; y = a_y; }
					static W unit() { return W(1.0, 0.0); }
				}
				function qual() {
					string out = "";
					for (int i = 0; i < 2; ++i) { V p = geo::make(1.0, 2.0); W q = W::unit(); out += p.text() + ` ${q.x} `; }
					print(out);
				}
				qual();
			)", "(1.0, 2.0) 1.0 (1.0, 2.0) 1.0 \n");
		});

		// auto locals of a value class as an operator's operands and a method's receiver
		test("auto_locals_of_a_value_class_graft_as_operands", [this]() {
			check_forms(std::string(k_v) + R"(
				function autos() {
					auto a = V(3.0, 4.0);
					auto b = V(1.0, 1.0);
					string out = "";
					for (int i = 0; i < 2; ++i) { V d = a - b; auto e = a * 2.0; out += d.text() + " " + e.text() + ` ${a.longer(b)} `; }
					print(out);
				}
				autos();
			)", "(2.0, 3.0) (6.0, 8.0) true (2.0, 3.0) (6.0, 8.0) true \n");
		});

		// an outer call the plan refuses (a const T& argument that is another call's object, or a value result whose construction the graft
		// cannot prove) is probed as any call no graft takes, so the leaf inside its arguments grafts
		test("an_outer_call_the_plan_refuses_leaves_the_leaf_in_its_arguments_to_graft", [this]() {
			const std::string program = R"(
				int dropped = 0;
				class Item {
					int base = 0;
					int n = 0;
					Item(int a_base, int a_n) { base = a_base; n = a_n; }
					~Item() { dropped += 1; }
				}
				Item make(int b, int c) { return Item(b, c); }
				int twice(int x) { return x * 2; }
				int weigh(const Item& it, int w) { return it.base * w + it.n; }
				function run() {
					int r = 5;
					int single = weigh(make(3, 1 + twice(r)), r);
					int total = 0;
					for (int k = 0; k < 4; ++k) { total += weigh(make(3, 1 + twice(k)), k); }
					print(`${single} ${total} ${dropped}`);
				}
				run();
			)";
			check_forms(program, "26 34 5\n");
			const std::string value_outer = R"(
				class Rec {
					int base = 0;
					int n = 0;
					int rarity = 0;
					Rec(int a_base, int a_n) { base = a_base; n = a_n; }
				}
				array<Rec> TABLE = [Rec(0, 0), Rec(1, 0)];
				Rec fresh(int b, int c) { Rec r = Rec(b, c); r.rarity = TABLE[b % 2].base; return r; }
				int twice(int x) { return x * 2; }
				int weigh(const Rec& it, int w) { return it.base * w + it.n + it.rarity; }
				function run() {
					int r = 5;
					int single = weigh(fresh(3, 1 + twice(r)), r);
					int total = 0;
					for (int k = 0; k < 4; ++k) { total += weigh(fresh(3, 1 + twice(k)), k); }
					print(`${single} ${total}`);
				}
				run();
			)";
			check_forms(value_outer, "27 38\n");
		});
	}
};

} // namespace jai::foundry::tests

using value_graft_meeting_tests = jai::foundry::tests::value_graft_meeting_tests;
FOUNDRY_REGISTER(value_graft_meeting_tests)
