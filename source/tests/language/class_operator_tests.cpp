// A class operator the checker proved (binary_expr::proven_operator) runs in the VM as a call of the left operand's operator method on a
// method frame (op_class_operator), or grafted at its site when it is a value operation (value_graft_tests.cpp), the general operation
// behind both. Every program here prints the same text on every backend; the VM's count of operators off the general operation (frames
// and grafts) shows which path ran, and the interpreter and the reference VM count none.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "../case_table.hpp"

namespace jai::foundry::tests {

class class_operator_tests : public suite {
public:
	class_operator_tests() : suite("Class Operator Calls") {}

	static constexpr const char* k_vec = R"(
		class Vec {
			float x = 0.0;
			float y = 0.0;
			Vec(float a_x, float a_y) { x = a_x; y = a_y; }
			Vec operator+(Vec o) { return Vec(x + o.x, y + o.y); }
			Vec operator-(Vec o) { return Vec(x - o.x, y - o.y); }
			Vec operator*(float k) { return Vec(x * k, y * k); }
			Vec operator/(float k) { if (k == 0.0) { throw "divide by zero"; } return Vec(x / k, y / k); }
			bool operator<(Vec o) { return x < o.x || (x == o.x && y < o.y); }
			bool operator>=(Vec o) { return !(x < o.x || (x == o.x && y < o.y)); }
			float dot(Vec o) { return x * o.x + y * o.y; }
			string text() { return `(${x}, ${y})`; }
		}
	)";

	static std::string run(const std::string& a_program, const std::function<void(engine&)>& a_setup = {}, bool a_registers = true) {
		auto out = std::make_shared<std::ostringstream>();
		auto eng = make_engine();
		if (!a_registers) { detail::engine_access::register_vm(*eng, false); }
		jai::stdlib::register_all(*eng);
		eng->set_output_stream(out);
		if (a_setup) { a_setup(*eng); }
		try {
			execute_units(*eng, a_program);
		} catch (const std::exception& e) {
			*out << "raised: " << e.what() << "\n";
		}
		return out->str();
	}

	struct named_way { const char* takes; const char* given; const char* name; };
	static constexpr const char* k_text_operators = R"(
		class V { int n = 0; int operator+(string a) { return 1; } }
		class M { int n = 1; int operator+=(string a) { n += 9; return n; } bool operator+=(float a) { n += 1; return true; } }
		class D { string n = ""; D(string s) { n = s; LOG += "+" + n; } D(const D& o) { n = o.n; LOG += "c" + n; } ~D() { LOG += "-" + n; } }
		class W { D operator+(string a) { return D(a); } }
		class T { string to_string() { return "T"; } string name = "abc"; string title() { return "def"; } }
		class P { string n = "p"; P operator+(string a) { P r; r.n = n + a; return r; } }
		class Has { V v; M sum; P text; }
		string LOG = ""; int fi(int k) { return k; } var any(var x) { return x; }
	)";
	// a_use, over a_text for each @, in a function that takes the object a_way's way; "a|b" expects both texts of an error
	void answers(const std::string& a_expected, const named_way& a_way, std::string a_use, const std::string& a_text) {
		for (size_t at = a_use.find('@'); at != std::string::npos; at = a_use.find('@', at + a_text.size())) { a_use.replace(at, 1, a_text); }
		const std::string program = std::string(k_text_operators) + "var go(" + a_way.takes + ") { " + a_use + " }\nV o; M m; W w; T t; P p; Has has; float f = 1.5; array<M> sums = [m]; array<P> texts = [p]; print(go(" + a_way.given + "));";
		for (const bool registers : { true, false }) {
			const std::string seen = run(program, {}, registers);
			const size_t bar = a_expected.find('|');
			const bool raises = seen.starts_with("raised: ") && bar != std::string::npos && seen.find(a_expected.substr(0, bar)) != std::string::npos && seen.find(a_expected.substr(bar + 1)) != std::string::npos;
			check_eq(a_expected + "\n", raises ? a_expected + "\n" : seen, std::string(a_way.takes) + ": " + a_use);
		}
	}

	// each function's listing holds that many CLASS_OP and no other call or operation of theirs
	void check_listing(const std::string& a_program, const std::vector<std::pair<std::string, size_t>>& a_functions) {
		auto eng = make_default_engine();
		eng->set_backend(backend_type::vm);
		std::string listing;
		eng->disassembly_sink([&listing](const std::string& text, const std::string&) { listing += text; });
		eng->execute(a_program);
		for (const auto& [name, calls] : a_functions) {
			const size_t from = listing.find("== " + name + " (");
			check_true(from != std::string::npos, listing);
			const std::string body = listing.substr(from, listing.find("written form", from) - from);
			size_t found = 0;
			for (size_t at = body.find("CLASS_OP"); at != std::string::npos; at = body.find("CLASS_OP", at + 1)) { ++found; }
			check_eq(calls, found, body);
			check_true(body.find("CALL") == std::string::npos, body);
		}
	}

	// the program prints a_expected in registers and in the general form
	void check_forms(const std::string& a_program, const std::string& a_expected, const std::function<void(engine&)>& a_setup = {}) {
		check_eq(a_expected, run(a_program, a_setup), "registers");
		check_eq(a_expected, run(a_program, a_setup, false), "general form");
	}

	static constexpr const char* k_v = R"(
		class V {
			float x = 0.0;
			float y = 0.0;
			V(float a_x, float a_y) { x = a_x; y = a_y; }
			V operator+(const V& o) { return V(x + o.x, y + o.y); }
			V operator*(float k) { return V(x * k, y * k); }
			float dot(const V& o) { return x * o.x + y * o.y; }
			void bump() { x += 1.0; }
			V& self() { return this; }
			function keeper() { return [this]() { return x + y; }; }
			float reload_inside() { redefine(); return x + y; }
		}
	)";

	void forge_tests() override {
		// a local used as a receiver, an operand, an argument by value and by reference, through a reference a method returns, and stored
		// into: its slot holds a view over its cells, every instruction runs on the view, and a closure that keeps `this` keeps the object
		test("a_viewed_local_is_its_object_for_every_use_and_its_cells_hold_the_fields", [this]() {
			check_forms(std::string(k_v) + R"(
				void push_x(V& v) { v.x += 10.0; }
				float twice(V v) { v.x *= 2.0; return v.x; }
				var kept = [];
				function run() {
					V a = V(1.0, 2.0);
					V b = V(0.5, 0.25);
					float total = 0.0;
					for (int i = 0; i < 6; ++i) {
						V c = a + b;
						total += c.dot(b);
						c.bump();
						total += c.x;
						V& r = c.self();
						r.y += 3.0;
						total += c.y;
						push_x(c);
						total += c.x + twice(c) + c.x;
						V d = c * 2.0;
						d = d + c;
						d.x = d.x - 1.0;
						total += d.dot(d);
						if (i == 2) { kept.push(c.keeper()); }
					}
					print(total);
					print(kept[0]());
				}
				run();
			)", "9836.25\n17.75\n", [](engine& a_engine) { a_engine.add_function("redefine", []() {}); });
		});

		// a class with constructors of other counts: the plan reads the one that takes the call's count, and the declaration lands
		test("a_class_with_constructors_of_other_counts_lands_through_the_one_the_call_takes", [this]() {
			check_forms(R"(
				class W {
					float x = 0.0;
					float y = 0.0;
					W() {}
					W(float a_x) { x = a_x; y = a_x; }
					W(float a_x, float a_y) { x = a_x; y = a_y; }
					W operator+(const W& o) { return W(x + o.x, y + o.y); }
				}
				function run() {
					W a = W(1.0, 2.0);
					W b = W(0.5);
					W z;
					float total = z.x;
					for (int i = 0; i < 5; ++i) { W c = a + b; total += c.x * c.y; }
					print(total);
				}
				run();
			)", "18.75\n");
		});

		// reflect::instances inside a method on a viewed local lists it where the boxed local stands, and the value stack's growth under a
		// live view moves the cells the view names
		test("a_view_keeps_its_place_in_reflect_order_and_follows_its_cells_when_the_stack_moves", [this]() {
			std::string literal;
			for (int i = 0; i < 600; ++i) { literal += (i ? ", " : "") + std::to_string(i); }
			check_forms(R"(
				class P {
					int n = 0;
					P(int a_n) { n = a_n; }
					P operator+(const P& o) { return P(n + o.n); }
					string seen() {
						string out = "";
						for (var p : reflect::instances("P")) { out += `${p.n} `; }
						return out;
					}
					int grow() { var big = [)" + literal + R"(]; n += big.size(); return big[599]; }
				}
				function run() {
					P a = P(1);
					P b = P(2);
					for (int i = 0; i < 2; ++i) {
						P c = a + b;
						print(c.seen());
						print(c.grow());
						print(c.n);
						P d = c + a;
						print(d.seen());
					}
				}
				run();
			)", "1 2 3 \n599\n603\n1 2 603 604 \n1 2 3 \n599\n603\n1 2 603 604 \n");
		});

		// a viewed local bound to a method's const reference parameter: the callee's read boxes the local's slot into a shared cell (the place
		// a reference binding mints), and the view behind it still follows its cells when the stack moves and leaves with its frame
		test("a_viewed_local_behind_a_reference_follows_its_cells_when_the_stack_moves", [this]() {
			std::string literal;
			for (int i = 0; i < 600; ++i) { literal += (i ? ", " : "") + std::to_string(i); }
			check_forms(R"(
				class V {
					float x = 0.0;
					float y = 0.0;
					V(float a_x, float a_y) { x = a_x; y = a_y; }
					V operator+(const V& o) { return V(x + o.x, y + o.y); }
					float dot(const V& o) { return x * o.x + y * o.y; }
				}
				class Holder {
					float use(const V& v) { var big = [)" + literal + R"(]; return v.x + v.y + big.size(); }
				}
				function run() {
					V a = V(1.0, 2.0);
					V b = V(3.0, 4.0);
					Holder h;
					float total = 0.0;
					for (int i = 0; i < 3; ++i) {
						V c = a + b;
						total += h.use(c);
						total += c.x;
						total += c.dot(a);
					}
					print(total);
				}
				run();
			)", "1890.0\n");
		});

		// a viewed local's return takes its cells' values on every path, the box row's and its miss's: the caller's reference to the returned
		// object reads them after the returning frame's window is another frame's (Gator Quest's make_item into pack_add's const Item&)
		test("a_viewed_local_returned_where_its_box_row_misses_takes_its_cells_values", [this]() {
			const std::string program = R"(
				class ItemDef { int kind = 0; }
				class Item {
					int base = -1;
					int qty = 0;
					int ser = 0;
					Item(int b, int q) { base = b; qty = q; }
				}
				class Character { array<Item> pack; }
				array<ItemDef> ITEMS;
				array<Character> CHARS;
				int NEXT_SER = 1;
				Item make_item(int base, int qty) {
					Item it = Item(base, qty);
					it.ser = NEXT_SER;
					NEXT_SER = NEXT_SER + 1;
					return it;
				}
				string pack_add(int slot, const Item& it) {
					Character& c = CHARS[slot];
					if (ITEMS[it.base].kind == 9) {
						for (int i = 0; i < c.pack.size(); ++i) {}
					}
					return `${ITEMS[it.base].kind}:${it.qty}:${it.ser} `;
				}
				string player_create(int slot) {
					while (CHARS.size() <= slot) { CHARS.push(Character()); }
					return pack_add(slot, make_item(2, 8)) + pack_add(slot, make_item(3, 1));
				}
				for (int i = 0; i < 12; ++i) { ItemDef d; d.kind = i * 10; ITEMS.push(d); }
				string out = "";
				for (int s = 0; s < 3; ++s) { out += player_create(s); }
				print(out);
			)";
			const std::string expected = "20:8:1 30:1:2 20:8:3 30:1:4 20:8:5 30:1:6 \n";
			check_eq(expected, run(program));
			if (!engine::miss_injection_available()) { return; }
			for (const uint32_t every : {1u, 2u, 3u, 5u}) {
				const std::string r = run(program, [every](engine& a_engine) { if (a_engine.get_backend_type() == backend_type::vm) { a_engine.cells_miss_every(every); } });
				check_eq(expected, r, "an injected miss every " + std::to_string(every));
			}
		});

		// a function a builtin calls back (sort's comparator) runs on a frame no call record holds: its locals take their objects there
		test("a_local_of_a_function_a_builtin_calls_back_takes_its_object", [this]() {
			const std::string program = std::string(k_v) + R"(
				bool closer(V a, V b) { V s = a + b; return a.dot(s) < b.dot(s); }
				function run() {
					array<V> vs = [V(3.0, 1.0), V(1.0, 1.0), V(2.0, 5.0), V(0.5, 0.5)];
					vs.sort(closer);
					string out = "";
					for (V v : vs) { out += `${v.x} `; }
					print(out);
				}
				run();
			)";
			auto setup = [](engine& a_engine) { a_engine.add_function("redefine", []() {}); };
			const std::string cells = run(program, setup);
			const std::string boxed = run(program, setup, false);
			check_eq(std::string("0.5 1.0 3.0 2.0 \n"), cells);
			check_eq(cells, boxed);
		});

		// a redefinition of the class while a method runs on a viewed local: the view becomes the instance it stands for before the
		// instances migrate, and the local reads its fields from it
		test("a_reload_inside_a_method_on_a_viewed_local_migrates_the_object_it_is", [this]() {
			const std::string program = std::string(k_v) + R"(
				function run() {
					V a = V(1.0, 2.0);
					V b = V(3.0, 4.0);
					V c = a + b;
					print(c.reload_inside());
					print(c.x + c.y);
					V d = c + a;
					print(d.x);
				}
				run();
			)";
			auto setup = [](engine& a_engine) {
				engine* raw = &a_engine;
				a_engine.add_function("redefine", [raw]() {
					raw->execute(R"(class V {
						float x = 0.0;
						float y = 0.0;
						float z = 5.0;
						V(float a_x, float a_y) { x = a_x; y = a_y; }
						V operator+(const V& o) { return V(x + o.x, y + o.y); }
						float reload_inside() { return x + y + z; }
					})");
				});
			};
			const std::string cells = run(program, setup);
			const std::string boxed = run(program, setup, false);
			check_eq(boxed, cells);
			check_eq(std::string("10.0\n10.0\n5.0\n"), cells);
		});

		// `T y = a op b` and `T y = a.m(b)` whose callee returns `T(args)`: the callee's return writes y's cells, no object is made
		test("a_declaration_from_an_operator_or_a_method_lands_in_the_locals_cells", [this]() {
			check_forms(std::string(k_vec) + R"(
				class Shape {
					Vec scaled(Vec v, float k) { return Vec(v.x * k, v.y * k); }
				}
				function run() {
					Vec a = Vec(1.0, 2.0);
					Vec b = Vec(0.5, -1.0);
					Shape s;
					float total = 0.0;
					for (int i = 0; i < 10; ++i) {
						Vec c = a + b;
						total += c.x + c.y;
						Vec d = s.scaled(a, 2.0);
						total += d.x * d.y;
					}
					print(total);
				}
				run();
			)", "105.0\n");
		});

		// a declaration from a free function's call and from a method's lands as an operator's does, the call entered where its operands
		// stand, and so does a callee's named return of an inline local (the copy C++ elides for it)
		// a callee whose parameters are const T& binds them as places over the caller's slots on the head, and lands as one over scalars
		test("a_declaration_from_a_call_over_const_references_lands_in_the_locals_cells", [this]() {
			check_forms(std::string(k_vec) + R"(
				Vec half(const Vec& v) { return Vec(v.x * 0.5, v.y * 0.5); }
				Vec mixed(const Vec& v, float k) { Vec r = Vec(v.x + k, v.y - k); return r; }
				class Shape {
					Vec scaled(const Vec& v, float k) { return Vec(v.x * k, v.y * k); }
				}
				function run() {
					Vec a = Vec(1.0, 2.0);
					Shape s;
					float total = 0.0;
					for (int i = 0; i < 10; ++i) {
						Vec h = half(a);
						Vec d = s.scaled(a, 2.0);
						Vec m = mixed(a, 1.0);
						total += h.x + h.y + d.x * d.y + m.x - m.y;
					}
					print(total);
				}
				run();
			)", "105.0\n");
		});

		test("a_declaration_from_a_function_or_a_method_call_lands_in_the_locals_cells", [this]() {
			check_forms(std::string(k_vec) + R"(
				Vec half(float x, float y) { return Vec(x * 0.5, y * 0.5); }
				Vec mixed(float x, float y, float k) { Vec r = Vec(x + k, y - k); return r; }
				class Shape {
					float scale = 2.0;
					Vec scaled(float x, float y) { return Vec(x * scale, y * scale); }
				}
				function run() {
					Shape s;
					float total = 0.0;
					for (int i = 0; i < 10; ++i) {
						Vec h = half(1.0, 2.0);
						Vec d = s.scaled(1.0, 2.0);
						Vec m = mixed(1.0, 2.0, 1.0);
						total += h.x + h.y + d.x * d.y + m.x - m.y;
					}
					print(total);
				}
				run();
			)", "105.0\n");
		});

		// the local is the object the boxed declaration would have made wherever a reader asks: reflect::instances, a store of it, a return
		test("a_landed_local_is_the_object_its_declaration_makes_for_every_reader", [this]() {
			check_forms(std::string(k_vec) + R"(
				array<Vec> kept;
				function run() {
					Vec a = Vec(1.0, 2.0);
					Vec b = Vec(3.0, 4.0);
					for (int i = 0; i < 3; ++i) {
						Vec c = a + b;
						kept.push(c);
						string seen = "";
						for (var v : reflect::instances("Vec")) { seen += v.text() + " "; }
						print(seen);
					}
					print(kept.size());
				}
				run();
			)", "(1.0, 2.0) (3.0, 4.0) (4.0, 6.0) (4.0, 6.0) \n(1.0, 2.0) (3.0, 4.0) (4.0, 6.0) (4.0, 6.0) (4.0, 6.0) \n(1.0, 2.0) (3.0, 4.0) (4.0, 6.0) (4.0, 6.0) (4.0, 6.0) (4.0, 6.0) \n3\n");
		});

		// a callee that may throw runs on its frame (no value graft takes a body that raises): the declaration never happens and the handler runs
		test("a_callee_that_throws_before_its_return_lands_nothing", [this]() {
			check_forms(R"(
				class Num {
					float v = 0.0;
					Num(float a_v) { v = a_v; }
					Num operator/(float k) { if (k == 0.0) { throw "zero"; } return Num(v / k); }
				}
				function run() {
					Num n = Num(8.0);
					float total = 0.0;
					for (int i = 0; i < 4; ++i) {
						try { Num q = n / (2.0 - i); total += q.v; } catch (e) { print(e); }
					}
					print(total);
				}
				run();
			)", "zero\n4.0\n");
		});

		// a redefinition of the class between calls: the facts the landing rests on no longer hold, the declaration takes the object
		test("a_reload_of_the_class_between_calls_lands_only_while_its_facts_hold", [this]() {
			const std::string program = std::string(k_vec) + R"(
				function sum() {
					Vec a = Vec(1.0, 1.0);
					float total = 0.0;
					for (int i = 0; i < 3; ++i) { Vec c = a + a; total += c.x; }
					return total;
				}
				print(sum());
				redefine();
				print(sum());
			)";
			auto setup = [](engine& a_engine) {
				engine* raw = &a_engine;
				a_engine.add_function("redefine", [raw]() {
					raw->execute(R"(class Vec {
						float x = 0.0;
						float y = 0.0;
						float z = 0.0;
						Vec(float a_x, float a_y) { x = a_x; y = a_y; }
						Vec operator+(Vec o) { return Vec(x + o.x * 3.0, y + o.y); }
						string text() { return `[${x}, ${y}]`; }
					})");
				});
			};
			const std::string cells = run(program, setup);
			const std::string boxed = run(program, setup, false);
			check_eq(std::string("6.0\n12.0\n"), cells);
			check_eq(cells, boxed);
		});

		test("class_operators_give_one_answer_on_every_backend_and_run_on_frames_in_the_vm", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				Vec step(Vec a, Vec b, float k) {
					Vec d = a - b;
					Vec e = a + d * k;
					return e / 2.0;
				}
				function run() {
					Vec a = Vec(1.0, 2.0);
					Vec b = Vec(0.5, -1.0);
					float acc = 0.0;
					int less = 0;
					for (int i = 0; i < 40; ++i) {
						Vec c = step(a, b, i * 0.25);
						acc += c.dot(b);
						if (c < a) { ++less; }
						if (a >= c) { ++less; }
						a = c + b * 0.5;
					}
					print(`${a.text()} ${acc} ${less}`);
				}
				run();
				Vec t = Vec(3.0, 4.0) - Vec(1.0, 1.0);
				print(t.text());
			)");
			check_eq(std::string("(3787616023170045.0, 22725696139020272.0) -25626170689477136.0 20\n(2.0, 3.0)\n"), r);
		});

		// a site's first sight runs the general operation, which arms the site's row; every later call enters the operator on a frame
		test("a_site_enters_its_operator_on_a_frame_after_its_first_sight", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				function run() {
					Vec a = Vec(0.0, 0.0);
					Vec one = Vec(1.0, 2.0);
					for (int i = 0; i < 100; ++i) { a = a + one; }
					print(a.text());
				}
				run();
			)");
			check_eq(std::string("(100.0, 200.0)\n"), r);
		});

		// the general operation compiles an operator's body at its first sight, and a builtin's callback compiles a method's: the body
		// reads its class's layout on every frame after it, as one a call's lane compiled first does
		test("a_body_the_general_operation_or_a_callback_compiled_first_reads_its_class_layout", [this]() {
			const std::string program = std::string(k_vec) + R"(
				class Scaler {
					float k = 2.0;
					float scale(float v) { return v * k + offset(); }
					float offset() { return 0.5; }
				}
				function run() {
					Vec a = Vec(0.0, 0.0);
					Vec one = Vec(1.0, 2.0);
					for (int i = 0; i < 20; ++i) { a = a + one * 0.5; }
					Scaler s;
					array<float> xs = [1.0, 2.0];
					array<float> ys = array::map(xs, reflect::bind(s, "scale"));
					float t = 0.0;
					for (int i = 0; i < 20; ++i) { t += s.scale(1.0); }
					print(`${a.text()} ${ys[1]} ${t}`);
				}
				run();
			)";
			check_eq(std::string("(10.0, 20.0) 4.5 50.0\n"), run(program));
		});

		// an operator's reference parameter takes the operand as the general operation's call does: the variable written is never
		// named, so it stays a value local (reflect::instances lists it among the frame's locals, in their order)
		test("an_operators_reference_parameter_binds_the_operand_as_the_general_operation_does", [this]() {
			const std::string r = run(R"(
				class P {
					int n = 0;
					P(int a_n) { n = a_n; }
					P operator+(const P& o) { return P(n + o.n); }
				}
				function order() { string out = ""; for (var p : reflect::instances("P")) { out += `${p.n} `; } return out; }
				function run() {
					P a = P(1);
					P b = P(2);
					for (int i = 0; i < 3; ++i) { P c = a + b; print(order()); }
					print(order());
				}
				run();
			)");
			check_eq(std::string("1 2 3 \n1 2 3 \n1 2 3 \n1 2 \n"), r);
		});

		// an operator in a statement whose call the graft inlines keeps the checker's verdict in the graft's clone of the statement
		test("an_operator_beside_a_grafted_call_runs_on_a_frame", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				function run() {
					Vec a = Vec(1.0, 2.0);
					Vec b = Vec(0.5, 0.25);
					float total = 0.0;
					for (int i = 0; i < 20; ++i) {
						Vec r = a - b * (2.0 * a.dot(b));
						total += r.x;
					}
					print(total);
				}
				run();
			)");
			check_eq(std::string("0.0\n"), r);
		});

		// a by-value operand is a copy, made and destroyed where the general operation makes and destroys it
		test("an_operators_by_value_operand_copies_and_dies_as_the_general_operation_lets_it", [this]() {
			const std::string r = run(R"(
				int SERIAL = 0;
				class Res {
					int id = 0;
					int n = 0;
					Res(int a_n) { n = a_n; SERIAL += 1; id = SERIAL; print(`make ${id}`); }
					Res(const Res& o) { n = o.n; SERIAL += 1; id = SERIAL; print(`copy ${id} of ${o.id}`); }
					~Res() { print(`die ${id}`); }
					Res operator+(Res o) { print(`add ${id} ${o.id}`); return Res(n + o.n); }
				}
				function run() {
					Res a = Res(1);
					Res b = Res(2);
					for (int i = 0; i < 2; ++i) {
						Res c = a + b;
						print(`sum ${c.n}`);
					}
					print("end");
				}
				run();
			)");
			check_eq(std::string("make 1\nmake 2\ncopy 3 of 2\nadd 1 3\nmake 4\ndie 3\nsum 3\ndie 4\ncopy 5 of 2\nadd 1 5\nmake 6\ndie 5\nsum 3\ndie 6\nend\ndie 2\ndie 1\n"), r);
		});

		test("a_throwing_operator_raises_where_the_general_operation_raises", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				function run() {
					Vec a = Vec(4.0, 2.0);
					for (int i = 0; i < 3; ++i) {
						try { Vec z = a / (1.0 - i); print(z.text()); } catch (e) { print(`caught ${e}`); }
					}
					Vec q = a / 0.0;
					print("not reached");
				}
				run();
			)");
			check_true(r.find("(4.0, 2.0)\ncaught divide by zero\n(-4.0, -2.0)\nraised: ") == 0, r);
			check_true(r.find("divide by zero", r.find("raised: ")) != std::string::npos, "the uncaught throw raises with its text");
			check_true(r.find("not reached") == std::string::npos, "nothing runs past the throw");
		});

		// an operand of another kind than the parameter's converts as the parameter binds it, on a frame (the general bind) or not
		test("an_operand_that_needs_a_conversion_binds_as_the_parameter_binds_it", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				function run() {
					Vec a = Vec(1.5, 2.0);
					Vec s = Vec(0.0, 0.0);
					for (int i = 0; i < 5; ++i) { s = s + a * 2; }
					print(s.text());
					var text = "x";
					try { Vec bad = a * text; print(bad.text()); } catch (e) { print(`caught ${e}`); }
				}
				run();
			)");
			check_eq(std::string("(15.0, 20.0)\ncaught Cannot pass string to parameter 'k' of '*' (declared float)\n"), r);
		});

		// a reference parameter or loop variable as the left operand: the checker reads its referent's class for the operator (the row
		// checks it at run time), an operand that is a reference binds its referent, and a method called through the reference writes it
		test("an_operator_on_a_reference_runs_on_its_referent_and_a_write_through_the_reference_lands", [this]() {
			const std::string r = run(R"(
				class P {
					float x = 0.0;
					float y = 0.0;
					P(float a_x, float a_y) { x = a_x; y = a_y; }
					P operator-(const P& o) { return P(x - o.x, y - o.y); }
					P operator*(float k) { return P(x * k, y * k); }
					float dot(const P& o) { return x * o.x + y * o.y; }
					void grow(float k) { x += k; y -= k; }
				}
				function f(const P& a, const P& b) {
					P d = a - b;
					return d.dot(d) + (a * 2.0).x + a.dot(b);
				}
				function bump(P& a, const P& b) {
					a.grow(b.x);
					P e = a - b;
					return e.x;
				}
				float total = 0.0;
				for (int i = 0; i < 5; ++i) {
					P p = P(i, 1.0);
					P q = P(1.0, i);
					total += f(p, q);
					total += bump(p, q);
					total += p.x * 10.0 + p.y;
				}
				print(total);
				function walk(array<P>& list, float total) {
					P q = P(0.5, 0.25);
					for (P& p : list) { total += p.dot(q); P r = p - q; total += r.y; p.grow(1.0); }
					return total;
				}
				array<P> list = [P(1.0, 2.0), P(3.0, 4.0)];
				print(walk(list, total), " ", list[0].x, " ", list[1].y);
			)");
			check_eq(std::string("230.0\n239.0 2.0 3.0\n"), r);
			// each site's first sight runs the general operation, which arms its row
		});

		// a typed reference whose variable takes another class mid-call: the operator declines at its row and the read raises as the
		// general path's does
		test("a_reference_whose_variable_changes_class_declines_and_raises_as_the_general_path", [this]() {
			const std::string r = run(R"(
				class A {
					float v = 0.0;
					A(float a) { v = a; }
					float operator+(const A& o) { return v + o.v; }
					float get() { return v; }
				}
				class B {
					float v = 0.0;
					B(float a) { v = a; }
					float operator+(const B& o) { return v * 100.0 + o.v; }
					float get() { return -v; }
				}
				var g = A(1.0);
				function swap() { g = B(2.0); return 0.0; }
				function f(const A& a) {
					float r = a + a;
					r += a.get();
					swap();
					r += a.get();
					r += a + a;
					return r;
				}
				for (int i = 0; i < 3; ++i) {
					g = A(i);
					try { print(f(g)); } catch (e) { print(`caught ${e}`); }
				}
			)");
			check_eq(std::string("caught Reference to an 'A' now names a 'B'\ncaught Reference to an 'A' now names a 'B'\ncaught Reference to an 'A' now names a 'B'\n"), r);
		});

		// a redefinition of the class between calls: the site's row no longer holds, the general operation arms it for the new class and the
		// new operator answers
		test("a_reload_that_redefines_the_operator_between_calls_runs_the_new_operator", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				function twice() {
					Vec a = Vec(1.0, 1.0);
					Vec s = Vec(0.0, 0.0);
					for (int i = 0; i < 3; ++i) { s = s + a; }
					return s;
				}
				print(twice().text());
				redefine();
				print(twice().text());
			)", [](engine& a_engine) {
				engine* raw = &a_engine;
				a_engine.add_function("redefine", [raw]() {
					raw->execute(R"(class Vec {
						float x = 0.0;
						float y = 0.0;
						Vec(float a_x, float a_y) { x = a_x; y = a_y; }
						Vec operator+(Vec o) { return Vec(x + o.x * 10.0, y + o.y * 10.0); }
						string text() { return `[${x}, ${y}]`; }
					})");
				});
			});
			check_eq(std::string("(3.0, 3.0)\n[30.0, 30.0]\n"), r);
		});

		// a host operator registered between calls (for a host class) takes no script class operand: the script class's operator answers
		test("a_host_operator_registered_between_calls_leaves_the_class_operator_answering", [this]() {
			struct thing { script_int n = 0; };
			const std::string r = run(std::string(k_vec) + R"(
				function sum() {
					Vec a = Vec(1.0, 2.0);
					Vec s = Vec(0.0, 0.0);
					for (int i = 0; i < 3; ++i) { s = s + a; }
					return s;
				}
				print(sum().text());
				register_host_operator();
				print(sum().text());
				Thing t; t.n = 4;
				print(t + 3);
			)", [](engine& a_engine) {
				engine* raw = &a_engine;
				dynamic_binder<thing>(a_engine, "Thing").constructor<>().property("n", &thing::n).build();
				a_engine.add_function("register_host_operator", [raw]() { raw->add_function("+", [](const thing& a, script_int b) { return a.n * 100 + b; }); });
			});
			check_eq(std::string("(3.0, 6.0)\n(3.0, 6.0)\n403\n"), r);
		});

		// a subclass's override answers for its instances: the site keeps a row per class
		test("a_subclass_override_answers_for_its_instances_at_one_site", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				class Wide : Vec {
					Wide(float a_x, float a_y) : Vec(a_x, a_y) {}
					Vec operator-(Vec o) override { return Vec(x - o.x * 2.0, y - o.y * 2.0); }
				}
				Vec diff(Vec a, Vec b) { return a - b; }
				function run() {
					Vec b = Vec(1.0, 1.0);
					string out = "";
					for (int i = 0; i < 4; ++i) {
						Vec d = i % 2 == 0 ? diff(Vec(5.0, 5.0), b) : diff(Wide(5.0, 5.0), b);
						out += d.text() + " ";
					}
					print(out);
				}
				run();
			)");
			check_eq(std::string("(4.0, 4.0) (3.0, 3.0) (4.0, 4.0) (3.0, 3.0) \n"), r);
		});

		// a site whose frames entered one class's operator meets another class, runs it on frames, and meets the first again: each call
		// enters its own class's operator, never the plan the row kept for the class it held before (a field operand: the lane's site)
		test("an_operator_site_that_ran_one_classs_operator_on_frames_enters_the_next_classs_own", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				class Wide : Vec {
					Wide(float a_x, float a_y) : Vec(a_x, a_y) {}
					Vec operator*(float k) override { return Vec(x * k * 10.0, y * k * 10.0); }
				}
				class Holder { Vec v = Vec(0.0, 0.0); }
				function run() {
					Holder h;
					string out = "";
					for (int i = 0; i < 12; ++i) {
						if (i % 3 == 0) {
							if ((i / 3) % 2 == 0) { h.v = Vec(1.0, 2.0); } else { h.v = Wide(1.0, 2.0); }
						}
						Vec d = h.v * 2.0;
						out += d.text() + " ";
					}
					print(out);
				}
				run();
			)");
			std::string expected;
			for (int i = 0; i < 12; ++i) { expected += (i / 3) % 2 == 0 ? "(2.0, 4.0) " : "(20.0, 40.0) "; }
			check_eq(expected + "\n", r);
		});

		// a reload that redefines the operator after the site's frames ran it: the next calls enter the new operator
		test("an_operator_site_that_ran_on_frames_enters_the_redefined_operator_after_a_reload", [this]() {
			const std::string r = run(std::string(k_vec) + R"(
				class Holder { Vec v = Vec(1.0, 2.0); }
				Vec scaled(Holder h) { return h.v * 2.0; }
				function three() {
					Holder h;
					string out = "";
					for (int i = 0; i < 3; ++i) { out += scaled(h).text() + " "; }
					return out;
				}
				print(three());
				redefine();
				print(three());
			)", [](engine& a_engine) {
				engine* raw = &a_engine;
				a_engine.add_function("redefine", [raw]() {
					raw->execute(R"(class Vec {
						float x = 0.0;
						float y = 0.0;
						Vec(float a_x, float a_y) { x = a_x; y = a_y; }
						Vec operator*(float k) { return Vec(x * k * 10.0, y * k * 10.0); }
						string text() { return `[${x}, ${y}]`; }
					})");
				});
			});
			check_eq(std::string("(2.0, 4.0) (2.0, 4.0) (2.0, 4.0) \n[20.0, 40.0] [20.0, 40.0] [20.0, 40.0] \n"), r);
		});

		// reflect::instances inside an operator lists the operands and the locals of the frames below it as the general operation does
		test("reflect_instances_inside_an_operator_lists_what_the_general_operation_lists", [this]() {
			const std::string r = run(R"(
				class P {
					int n = 0;
					P(int a_n) { n = a_n; }
					P operator+(P o) {
						string seen = "";
						for (var p : reflect::instances("P")) { seen += `${p.n} `; }
						print(seen);
						return P(n + o.n);
					}
				}
				function run() {
					P a = P(1);
					P b = P(2);
					for (int i = 0; i < 2; ++i) { P c = a + b; print(c.n); }
				}
				run();
			)");
			check_eq(std::string("1 2 2 \n3\n1 2 2 \n3\n"), r);
		});

		test("a_debugger_stop_inside_an_operator_shows_the_callers_locals", [this]() {
			for (const backend_type type : {backend_type::interpreter, backend_type::vm}) {
				auto eng = jai::foundry::make_default_engine();
				eng->set_backend(type);
				jai::stdlib::register_all(*eng);
				auto& dbg = eng->debugger();
				std::mutex m;
				std::condition_variable cv;
				int stops = 0;
				dbg.set_on_stopped([&](const jai::debug::stop_info&) {
					std::lock_guard<std::mutex> lk(m);
					++stops;
					cv.notify_all();
				});
				dbg.set_breakpoints("<script>", {5});
				dbg.set_enabled(true);
				const std::string src =
					"class Vec {\n"                                          // 1
					"    float x = 0.0;\n"                                    // 2
					"    Vec(float a_x) { x = a_x; }\n"                       // 3
					"    Vec operator-(Vec o) {\n"                            // 4
					"        return Vec(x - o.x);\n"                          // 5 (breakpoint)
					"    }\n"                                                 // 6
					"}\n"                                                     // 7
					"function run() {\n"                                      // 8
					"    Vec a = Vec(7.0);\n"                                 // 9
					"    Vec b = Vec(2.0);\n"                                 // 10
					"    Vec p = Vec(5.0); float total = 0.0;\n"              // 11
					"    for (int i = 0; i < 3; ++i) { Vec d = a - b; total += d.x + p.x; }\n"   // 12
					"    return total;\n"                                     // 13
					"}\n"                                                     // 14
					"var r = run();\n";                                       // 15
				std::thread script([&] { eng->execute(src); });
				std::vector<std::vector<jai::debug::variable_info>> callers;
				for (int k = 0; k < 3; ++k) {
					bool got = false;
					{
						std::unique_lock<std::mutex> lk(m);
						got = cv.wait_for(lk, std::chrono::minutes(10), [&] { return stops > k; });
					}
					if (!got) { break; }
					std::promise<std::vector<jai::debug::variable_info>> pv;
					auto fut = pv.get_future();
					dbg.post_command([&] { pv.set_value(dbg.list_locals(1)); });
					if (fut.wait_for(std::chrono::minutes(10)) == std::future_status::ready) { callers.push_back(fut.get()); }
					dbg.resume();
				}
				dbg.detach();
				script.join();
				check_eq(static_cast<size_t>(3), callers.size(), "three stops");
				for (const auto& locals : callers) {
					std::string a_text = "<missing>", p_text = "<missing>";
					for (const auto& v : locals) {
						if (v.name == "a") { a_text = v.value; }
						if (v.name == "p") { p_text = v.value; }
					}
					check_true(a_text.find("7.0") != std::string::npos, a_text);
					check_true(p_text.find("5.0") != std::string::npos, p_text);
				}
				check_eq(30.0, eng->get_variable("r").as_float());
			}
		});

		// m[i] and f(args) on a class value are calls of its operator[] and operator() (binary_expr::proven_operator, call_expr::proven_operator)
		test("a_subscript_and_a_call_of_a_class_value_print_the_same_in_every_form", [this]() {
			const std::vector<std::pair<const char*, const char*>> cases{
				{R"JAI(class R { array<int> xs = [1, 2, 3]; int& operator[](int i) { return xs[i]; } int& operator()(int i) { return xs[i]; } }
void bump(int& n) { n += 10; }
void go() { R r; for (int i = 0; i < 3; ++i) { bump(r[i]); bump(r(i)); r[i] += 1; r(i) = r(i) * 2; ++r[i]; int& e = r[i]; e += 1; int c = r[i]; ++c; print(c); } print(r.xs); }
go();)JAI", "47\n49\n51\n[46, 48, 50]\n"},   // places: a T& argument, a store, ++, a reference
				{R"JAI(class Cell { int x = 0; }
class Row { array<Cell> cells; Row() { cells.resize(3); } Cell& operator[](int i) { return cells[i]; } int sum() { int s = 0; for (Cell& c : cells) { s += c.x; } return s; } }
class Grid { array<Row> rows; Grid() { rows.resize(2); } Row& operator[](int i) { return rows[i]; } Cell& operator()(int i, int j) { return rows[i][j]; } }
void go() { Grid g; for (int k = 0; k < 3; ++k) { for (int i = 0; i < 2; ++i) { for (int j = 0; j < 3; ++j) { g[i][j].x += i * 10 + j; g(i, j).x += 1; } } } print(`${g[0].sum()} ${g[1].sum()} ${g[1][2].x} ${g(1, 2).x}`); }
go();)JAI", "18 108 39 39\n"},   // chains
				{R"JAI(class L { array<int> a = [1, 2]; array<int> operator[](int i) { return [i, i + 1]; } array<int>& operator()(int i) { return a; } }
void go() { L l; int s = 0; for (int k = 0; k < 2; ++k) { for (int x : l[k]) { s = s * 10 + x; } for (int& x : l(k)) { ++x; } } print(`${s} ${l.a}`); }
go();)JAI", "112 [3, 4]\n"},   // a range
				{R"JAI(class By { int operator[](int i) { return i; } }
class Var : By { override int operator[](int i) { return 100 + i; } }
class W { int k = 0; W(int a) { k = a; } W operator()(int i) { return W(k + i); } W operator[](int i) { return W(k * i); } }
void go() { array<By> bs = [By(), By()]; int s = 0; for (int i = 0; i < 2; ++i) { s += bs[i][i]; } Var v; By& b = v; print(`${s} ${b[1]}`); W w(2); for (int i = 1; i < 3; ++i) { print(`${w(i)(i).k} ${w[i][i].k} ${w(i)[i].k} ${w[i](i).k}`); } }
go();)JAI", "1 101\n4 2 3 3\n6 8 8 6\n"},   // chains of values; an override below a by-value element
				{R"JAI(class Base { int k = 1; int operator[](int i) { return i + k; } int operator()(int i) { return i * 2 + k; } }
class Mid : Base { int extra = 5; }
class Der : Base { override int operator[](int i) { return i - 100; } override int operator()(int i) { return i - 200; } }
int ask(Base& b, int i) { return b[i] * 1000 + b(i); }
int cask(const Base& b, int i) { return b[i] * 1000 + b(i); }
void go() { Base b; Mid m; Der d; for (int i = 0; i < 3; ++i) { print(`${ask(b, i)} ${ask(m, i)} ${ask(d, i)} ${cask(b, i)} ${cask(d, i)} ${m[i]} ${d(i)}`); } }
go();)JAI", "1001 1001 -100200 1001 -100200 1 -200\n2003 2003 -99199 2003 -99199 2 -199\n3005 3005 -98198 3005 -98198 3 -198\n"},   // inherited, overridden, const
				{R"JAI(class C { int n = 0; int operator[](int i) { ++n; return n; } int operator()(int i) { ++n; return n; } }
class D { int n = 4; int operator[](int i) { return n + i; } int operator()(int i) { return n * i; } }
int rd(const D& d, int i) { return d[i] + d(i); }
void go() { D d; C c; const D e; for (int i = 0; i < 3; ++i) { print(`${rd(d, i)} ${rd(e, i)} ${e[i]} ${e(i)} ${c[i]} ${c(i)}`); } }
go();)JAI", "4 4 4 0 1 2\n9 9 5 4 3 4\n14 14 6 8 5 6\n"},   // const objects
				{R"JAI(class M { int k = 1; int operator()(int a, int b = 7, string c = "z") { return k * 100 + a * 10 + b + c.size(); } }
void go() { M m; for (int i = 0; i < 3; ++i) { print(`${m(i)} ${m(i, 1)} ${m(i, 1, "abc")}`); } }
go();)JAI", "108 102 104\n118 112 114\n128 122 124\n"},   // defaults
				{R"JAI(class T { int s = 0; void operator()(int i) { s += i; } void operator()(int i, int j) { s += i * j; } }
class W { T add; int run(int n) { for (int i = 0; i < n; ++i) { add(i); this.add(i, 2); } return add.s; } }
void go() { W w; print(w.run(5)); w.add(1); w.add(2, 3); print(w.add.s); }
go();)JAI", "30\n37\n"},   // no result, by count
				{R"JAI(class F { int k = 0; F(int a) { k = a; } int operator()(int i) { if (i <= 0) { return k; } return this(i - 1) + i; } }
void go() { F f(3); print(f(10)); array<F> fs = [F(1), F(2)]; int s = 0; for (F& g : fs) { s += g(2); } for (int i = 0; i < 2; ++i) { s += fs[i](1); } print(s); print(F(9)(1)); }
go();)JAI", "58\n14\n10\n"},   // this, elements, a temporary
				{R"JAI(class S { int operator[](const string& s) { return s.size(); } int operator()(const string& a, string b) { b += "!"; return a.size() * 10 + b.size(); } }
class E2 { enum Color { red, green } int operator[](Color c) { return c == Color::green ? 1 : 0; } }
string G = "four";
void go() { S s; string a = "abc"; for (int i = 0; i < 2; ++i) { print(`${s[a]} ${s["xy"]} ${s[a + "d"]} ${s[G]} ${s(a, a)} ${s("q", G)} ${a}`); } E2 e; print(e[E2::Color::green] + e[E2::Color::red]); }
go();)JAI", "3 2 4 4 34 15 abc\n3 2 4 4 34 15 abc\n1\n"},   // texts and an enum
				{R"JAI(int G = 1;
class K { int operator[](const int& i) { G = 99; return i; } int operator()(const int& i) { G = 77; return i; } }
void go() { K k; for (int j = 0; j < 3; ++j) { G = 1; int x = k[G]; G = 1; int y = k(G); int n = 5; int& r = n; print(`${x} ${y} ${k[r]} ${k(n)}`); } }
go();)JAI", "1 77 5 5\n1 77 5 5\n1 77 5 5\n"},   // a subscript gives the operator the variable's value, a call the variable
				{R"JAI(class I { int operator[](int i) { return i; } int operator()(int i) { return i; } float half(int i) { return i / 2.0; } }
void go() { I m; int s = 0; for (int i = 0; i < 100; ++i) { s += m[i % 3] * m(i % 5); if (m[i] == 50) { s += 1000; } } print(s); float f = m[3]; print(f); print(m[7] / 2); auto x = m(4); print(reflect::type_of(x)); }
go();)JAI", "1197\n3.0\n3\nint\n"},   // kinds
				{R"JAI(class I { float operator[](int i) { return i * 0.5; } int operator()(float f) { return 2; } }
void go() { I m; float s = 0.0; for (int i = 0; i < 9; ++i) { s += m[i]; s -= m(i); s += m(m[i]); } print(s); int n = 2; print(m(n)); }
go();)JAI", "18.0\n2\n"},   // floats
				{R"JAI(class V { int k = 0; V(int a) { k = a; } int operator[](int i) { return k + i; } int operator()(int i) { return k * i; } }
class H { V v = V(3); map<string, V> named = {"a": V(4)}; array<V> vs = [V(5), V(6)]; int all(int i) { return v[i] + v(i) + named["a"][i] + named["a"](i) + vs[1][i] + vs[1](i); } }
void go() { H h; for (int i = 0; i < 3; ++i) { print(`${h.all(i)} ${h.v[i]} ${h.v(i)} ${h.vs[0](i)} ${h.named["a"](i)} ${h.vs[0][i]}`); } }
go();)JAI", "13 3 0 0 0 5\n29 4 3 5 4 6\n45 5 6 10 8 7\n"},   // fields, entries and elements
				{R"JAI(class Late { int a = early(); M m; int early() { for (int i = 0; i < 2; ++i) { print(t([&]() { return m(i); })); print(t([&]() { return m[i]; })); print(t([&]() { return this.m(i); })); print(t([&]() { return asks(i); })); } return 1; } int asks(int i) { return m(i, i); } }
class M { int k = 5; int operator[](int i) { return k + i; } int operator()(int i, int j = 0) { return k * i; } }
class Hold { Late l; }
string t(function f) { try { return `${f()}`; } catch (e) { return `ERR ${e}`; } }
int of(Late& l) { return l.m(2) + l.m[2]; }
void go() { Late l; print(l.asks(3)); print(of(l)); }
go();)JAI", "ERR Cannot call 'm': it is null, not a function\nERR Subscript can only be used on arrays, maps, or types with [] operator\nERR Cannot call 'm': it is null, not a function\nERR Cannot call 'm': it is null, not a function\nERR Cannot call 'm': it is null, not a function\nERR Subscript can only be used on arrays, maps, or types with [] operator\nERR Cannot call 'm': it is null, not a function\nERR Cannot call 'm': it is null, not a function\n15\n17\n"},   // a field not made yet
				{R"JAI(class M { int operator()(int i) { return i; } int operator[](int i) { return i; } }
int say(string s, int v) { print(s); return v; }
M& pick(M& m) { print("callee"); return m; }
void go() { M m; for (int i = 0; i < 2; ++i) { print(pick(m)(say("arg", 1))); print(pick(m)[say("index", 2)]); } }
go();)JAI", "callee\narg\n1\ncallee\nindex\n2\ncallee\narg\n1\ncallee\nindex\n2\n"},   // the order of receiver and argument
				{R"JAI(class M { int k = 2; int operator[](int i) { return i * k; } int operator()(int i) { return i + k; } }
class U { M m; array<int> go() { array<int> out; out.resize(8); parallel_for (int i = 0; i < 8; ++i) { out[i] = m[i] * 100; } return out; } }
void go() { M m; array<int> out; out.resize(8); parallel_for (int i = 0; i < 8; ++i) { out[i] = m[i] * 100; } print(out); U u; print(u.go()); }
go();)JAI", "[0, 200, 400, 600, 800, 1000, 1200, 1400]\n[0, 200, 400, 600, 800, 1000, 1200, 1400]\n"},   // workers
				{R"JAI(class G { int n = 3; coroutine int operator()(int from) { for (int i = from; i < n; ++i) { yield i; } return -1; } }
void go() { G g; for (int k = 0; k < 2; ++k) { auto c = g(k); int s = 0; while (!c.done()) { s = s * 10 + c.next(); } print(s); } }
go();)JAI", "119\n119\n"},   // a coroutine
				{R"JAI(class M { int k = 2; int operator[](int i) { return k * i; } int operator()(int i) { return k + i; } }
class W { M m; int go(int i) { return m[i] * 100 + m(i); } }
string t(function f) { try { return `${f()}`; } catch (e) { return `ERR ${e}`; } }
void show() { for (int i = 0; i < 2; ++i) { print(t([&]() { return w.go(i); })); } }
W w; show();
@@ class M { int k = 2; int operator[](int i) { return k * i + 1; } int operator()(int i, int j = 5) { return k + i + j; } } show();
@@ class M { int k = 2; int operator[](var i) { return 9; } int operator()(int& i) { ++i; return i; } } show();
@@ class M { int k = 2; } show();
@@ class M { int k = 4; int operator[](int i) { return k * i; } int operator()(int i) { return k + i; } } show();)JAI",
				 "2\n203\n107\n308\n901\n902\nERR Subscript can only be used on arrays, maps, or types with [] operator\nERR Subscript can only be used on arrays, maps, or types with [] operator\n2\n203\n"},   // reloads: an object keeps its fields' values
			};
			check_each(cases, [this](const auto& c) { check_forms(c.first, c.second); });
		});

		// what an uncaught raise names: the operator's frame below its caller's
		test("a_raise_inside_a_subscript_or_a_call_operator_names_the_operator_in_its_trace", [this]() {
			for (const auto& [use, name] : std::vector<std::pair<std::string, std::string>>{ {"e[i]", "[]"}, {"e(i)", "()"} }) {
				auto eng = make_engine();
				std::string raised;
				try {
					eng->execute("class E { int operator" + name + "(int i) { if (i == 2) { throw `no ${i}`; } return i; } }\nint at(E& e, int i) { return " + use + "; }\nvoid go() { E e; for (int i = 0; i < 4; ++i) { at(e, i); } }\ngo();");
				} catch (const std::exception& e) { raised = e.what(); }
				check_true(raised.starts_with("no 2"), raised);
				const std::string trace = eng->format_stack_trace();
				check_true(trace.find("at " + name + " (<script>:1)\n  at at (<script>:2)\n  at go (<script>:3)\n  at <script> (<script>:4)") != std::string::npos, trace);
			}
		});

		test("a_subscript_and_a_call_of_a_class_value_compile_to_the_methods_call", [this]() {
			check_listing(R"(
				class M { int k = 2; int operator[](int i) { return k * i; } int operator()(int i, int j) { return k + i * j; } }
				class W { M m; int go(int i) { return m[i] + this.m(i, 1); } }
				int walk(M& m, W& w, array<M>& ms, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += m[i % 3] + m(i, 2) + w.m[i] + w.m(i, i) + ms[0][i] + ms[0](i, 1); } return s; }
				M m; W w; array<M> ms = [M()]; walk(m, w, ms, 9); w.go(1);
			)", { {"walk", 6}, {"go", 2} });
		});

		// a class T& name holds an object and never a handle (var_entry::names_object), so a comparison of two asks the operator, where two
		// handles of one object are equal before it; a loop's T& may hold a handle
		// `V r = q[1];` and `V r = q.made;` hold what the operator or the getter returned, as `V r = q.at(1);` does; what a name holds, and a part of a temporary, are copied
		test("what_a_subscript_or_a_getter_makes_initializes_as_a_calls_result_does", [this]() {
			const std::string round =
				"typed |~ |~ |~\nauto |~ |~ |~\nvar |~ |~ |~\nvar base |~ |~ |~\nkept c|~ c|~ c|~\neither |~ |~ |~\nliteral |~~ |~~ |~~\nahead m|~ m|~ m|~\nmap |~ |~ |~\n"
				"return |~ |~ |~ |~\ncapture |~ |~ |~\nfield |~ |~ |~\ncopied c|~ c|~ c|~ c|~ c|~ c|~ mc|~\nreturned c|~ c|~ c|~ c|~ c|~\npart c~~~|~ c~~~|~ c~~~|~\nyield |~|~|~c|~\n";
			check_eq(round + round + round, run(R"jai(string LOG = "";
class V { int k = 0; V(int i) { k = i; } V(const V& o) { k = o.k; LOG += "c"; } ~V() { LOG += "~"; } }
class Q { V operator[](int i) { return V(i); } V _get_made() { return V(4); } V at(int i) { return V(i); } }
class K { V kept = V(1); V operator[](int i) { return kept; } V _get_made() { return kept; } V at(int i) { return kept; } }
class P { V v = V(1); array<V> vs = [V(2)]; map<string, V> ms = {"a": V(3)}; V own() { return this.v; } V& ref() { return v; } }
Q q; K hold; P p;
class F1 { V v = q[1]; } class F2 { V v = q.made; } class F3 { V v = q.at(1); }
int mark() { LOG += "m"; return 0; }
V b1(int i) { return q[i]; } V b2() { return q.made; } V b3(int i) { return q.at(i); } V b4(bool y) { return y ? q[1] : q[2]; } V b5(bool y, V& o) { return y ? o : q[2]; }
V b6() { return p.v; } V b7(int i) { return p.vs[i]; } V b8() { return p.ms["a"]; } P mk() { return P(); }
coroutine V y1() { yield q[1]; yield q.made; yield q.at(1); yield p.v; }
void row(string what, array<function<void()>> fs) { string out = what; for (auto& f : fs) { LOG = ""; f(); out += " " + LOG; } print(out); }
for (int z = 0; z < 3; ++z) {
	row("typed", [[]() { V r = q[1]; LOG += "|"; }, []() { V r = q.made; LOG += "|"; }, []() { V r = q.at(1); LOG += "|"; }]);
	row("auto", [[]() { auto r = q[1]; LOG += "|"; }, []() { auto r = q.made; LOG += "|"; }, []() { auto r = q.at(1); LOG += "|"; }]);
	row("var", [[]() { var r = q[1]; LOG += "|"; }, []() { var r = q.made; LOG += "|"; }, []() { var r = q.at(1); LOG += "|"; }]);
	row("var base", [[]() { var b = q; V r = b[1]; LOG += "|"; }, []() { var b = q; V r = b.made; LOG += "|"; }, []() { var b = q; V r = b.at(1); LOG += "|"; }]);
	row("kept", [[]() { V r = hold[1]; LOG += "|"; }, []() { V r = hold.made; LOG += "|"; }, []() { V r = hold.at(1); LOG += "|"; }]);
	row("either", [[]() { V r = hold.kept.k == 1 ? q[1] : q[2]; LOG += "|"; }, []() { V r = hold.kept.k == 1 ? q.made : q[2]; LOG += "|"; }, []() { V r = hold.kept.k == 1 ? q.at(1) : q.at(2); LOG += "|"; }]);
	row("literal", [[]() { array<V> a = [q[1], q[2]]; LOG += "|"; }, []() { array<V> a = [q.made, q.made]; LOG += "|"; }, []() { array<V> a = [q.at(1), q.at(2)]; LOG += "|"; }]);
	row("ahead", [[]() { array<var> a = [q[1], mark()]; LOG += "|"; }, []() { array<var> a = [q.made, mark()]; LOG += "|"; }, []() { array<var> a = [q.at(1), mark()]; LOG += "|"; }]);
	row("map", [[]() { map<string, V> a = {"a": q[1]}; LOG += "|"; }, []() { map<string, V> a = {"a": q.made}; LOG += "|"; }, []() { map<string, V> a = {"a": q.at(1)}; LOG += "|"; }]);
	row("return", [[]() { V r = b1(1); LOG += "|"; }, []() { V r = b2(); LOG += "|"; }, []() { V r = b3(1); LOG += "|"; }, []() { V r = b4(true); LOG += "|"; }]);
	row("capture", [[]() { auto f = [c = q[1]]() { return c.k; }; LOG += "|"; }, []() { auto f = [c = q.made]() { return c.k; }; LOG += "|"; }, []() { auto f = [c = q.at(1)]() { return c.k; }; LOG += "|"; }]);
	row("field", [[]() { F1 f; LOG += "|"; }, []() { F2 f; LOG += "|"; }, []() { F3 f; LOG += "|"; }]);
	row("copied", [[]() { V r = p.v; LOG += "|"; }, []() { V r = p.vs[0]; LOG += "|"; }, []() { V r = p.ms["a"]; LOG += "|"; }, []() { V r = p.ref(); LOG += "|"; }, []() { V r = hold.kept.k == 1 ? p.v : q[1]; LOG += "|"; }, []() { array<V> a = [p.v]; LOG += "|"; }, []() { array<var> a = [p.v, mark()]; LOG += "|"; a[0].k = 9; }]);
	row("returned", [[]() { V r = p.own(); LOG += "|"; }, []() { V r = b6(); LOG += "|"; }, []() { V r = b7(0); LOG += "|"; }, []() { V r = b8(); LOG += "|"; }, []() { V r = b5(true, p.v); LOG += "|"; }]);
	row("part", [[]() { V r = mk().v; LOG += "|"; }, []() { V r = mk().vs[0]; LOG += "|"; }, []() { V r = hold.kept.k == 1 ? mk().v : p.v; LOG += "|"; }]);
	row("yield", [[]() { auto g = y1(); for (int i = 0; i < 4; ++i) { auto r = g.next(); LOG += "|"; } }]);
})jai"));
		});

		test("a_comparison_of_two_class_names_prints_the_same_in_every_form", [this]() {
			check_forms(R"JAI(int runs = 0;
class V { float x = 1.0; V(float a) { x = a; } bool operator<(const V& o) { ++runs; return x <= o.x; } bool operator==(const V& o) { ++runs; return x == o.x; } int operator<=>(const V& o) { ++runs; return 1; } }
class E { V v = V(1.0); shared_ptr<V> h = make_shared<V>(2.0); }
bool lt(const V& a, const V& b) { return a < b; }
bool eq(V& a, V& b) { return a == b; }
int four(const V& a, const V& b) { return (a != b ? 1 : 0) + (a >= b ? 10 : 0) + (a <=> b) * 100; }
bool capt(const V& a, const V& b) { auto f = [&]() { return a < b; }; auto g = [=]() { return a < b; }; auto k = [a, b]() { return a < b; }; return f() && g() && k(); }
bool gen<T>(const T& a, const T& b) { return a < b; }
bool own(shared_ptr<V> a, shared_ptr<V> b) { return a < b || !(a == b); }
int loops(array<shared_ptr<V>>& hs) { int n = 0; for (V& a : hs) { for (V& b : hs) { if (a < b) { ++n; } if (a == b) { ++n; } if (lt(a, b)) { ++n; } } } return n; }
int fields(E& e) { int n = 0; V& r = e.h; V& q = e.h; V& z = e.v; if (r < q) { ++n; } if (z < z) { ++n; } if (z < e.h) { ++n; } if (e.h < z) { n += 10; } if (e.h < e.h) { n += 100; } if (r < e.h) { ++n; } return n; }
int elements(array<shared_ptr<V>>& hs, map<string, shared_ptr<V>>& ms) { int n = 0; for (int i = 0; i < hs.size(); ++i) { V& r = hs[i]; V& q = ms["a"]; if (r < q) { ++n; } if (q == r) { ++n; } } return n; }
void go() {
	shared_ptr<V> h = make_shared<V>(2.0); shared_ptr<V> k = h; auto a = h; var w = h; V v(1.0); array<shared_ptr<V>> hs = [h, k, h]; map<string, shared_ptr<V>> ms = {"a": h}; E e;
	for (int i = 0; i < 4; ++i) {
		runs = 0; print(`${lt(h, k)} ${eq(h, k)} ${four(h, k)} ${lt(a, w)} ${lt(v, h)} ${lt(h, v)} ${eq(v, v)} ${four(v, h)} ${capt(h, h)} ${gen<V>(h, h)} ${own(h, k)} ${runs}`);
		runs = 0; print(`${loops(hs)} ${fields(e)} ${elements(hs, ms)} ${runs}`);
	}
	array<shared_ptr<V>> many; for (int i = 0; i < 9; ++i) { many.push(i % 3 == 0 ? h : make_shared<V>(9.5 - i)); }
	many.sort([](const V& a, const V& b) { return a < b && a.x != b.x; }); string s; for (auto m : many) { s += `${m.x} `; } print(s);
}
go();)JAI",
			            "true true 110 true true false true 111 true true false 16\n27 4 6 38\ntrue true 110 true true false true 111 true true false 16\n27 4 6 38\ntrue true 110 true true false true 111 true true false 16\n27 4 6 38\ntrue true 110 true true false true 111 true true false 16\n27 4 6 38\n1.5 2.0 2.0 2.0 2.5 4.5 5.5 7.5 8.5 \n");
		});

		// ==, != and the orderings give a bool: whatever the operator gives, read as a condition reads it, wherever the language asks one
		test("a_comparison_operators_result_is_read_as_a_condition", [this]() {
			const std::string program = R"JAI(class P { int v = 0; P(int a) { v = a; } int hash() { return 1; } RESULT operator==(const P& o) { return gives(v % 10 == o.v % 10); } RESULT operator==(int n) { return gives(v == n); } }
class Q { int v = 0; Q(int a) { v = a; } RESULT operator!=(const Q& o) { return gives(v > o.v); } }
class R { int v = 0; R(int a) { v = a; } RESULT operator<(const R& o) { return gives(v < o.v); } RESULT operator>=(const R& o) { return gives(v >= o.v); } }
class Holds { P p = P(0); int n = 1; Holds(int a) { p = P(a); } }
string run(P a, P b, P c, array<P>& xs, shared_ptr<P> h) {
	string s = "";
	for (int i = 0; i < 3; ++i) {
		s = `${a == b} ${a == c} ${a != b} ${a != c} ${xs[i] == a} ${h == a} ${a == 1} ${1 == a} ${a != 2} ${2 == a}`;
		if (a == b) { s += " if"; } if (a == c) { s += " no"; } s += a == b && !(a == c) ? " and" : " or"; var kept = a == b; s += ` ${kept} ${reflect::type_of(kept)}`;
		s += ` | ${xs.contains(b)} ${xs.index_of(P(23))} ${xs.index_of(P(4))} ${xs == [P(12), P(3), P(1)]} ${xs == [P(12), P(3), P(2)]} ${Holds(1) == Holds(11)} ${Holds(1) == Holds(2)}`;
		map<P, int> m; m[a] = 1; m[c] = 2; m[b] = 3; s += ` | ${m.size()} ${m.get(P(21), -1)} ${m.contains(P(5))} | ${Q(2) != Q(1)} ${Q(1) != Q(2)}`;
		array<R> rs = [R(3), R(1), R(2)]; rs.sort(); s += ` | ${R(1) < R(2)} ${R(2) < R(1)} ${R(2) >= R(1)} ${R(1) >= R(2)} ${rs[0].v}${rs[1].v}${rs[2].v}`;
	}
	array<int> out(8, 0); parallel_for (int k = 0; k < 8; ++k) { P p(k); out[k] = (p == P(k + 10) ? 1 : 0) + (p != P(k + 1) ? 2 : 0) + (R(k) < R(4) ? 4 : 0); }
	return s + ` | ${out}`;
}
array<P> xs = [P(2), P(3), P(11)];
print(run(P(1), P(11), P(2), xs, make_shared<P>(21)));
)JAI";
			const std::vector<std::pair<std::string, std::string>> results = {
				{ "bool", "bool gives(bool b) { return b; }" },
				{ "int", "int gives(bool b) { return b ? 7 : 0; }" },
				{ "auto", "int gives(bool b) { return b ? 7 : 0; }" },
				{ "var", "int gives(bool b) { return b ? 7 : 0; }" },
				{ "function", "int gives(bool b) { return b ? 7 : 0; }" },
				{ "float", "float gives(bool b) { return b ? 0.5 : 0.0; }" },
				{ "char", "char gives(bool b) { return b ? 'y' : cast<char>(0); }" },
				{ "Yes", "class Yes { bool on = false; Yes(bool b) { on = b; } bool to_bool() { return on; } } Yes gives(bool b) { return Yes(b); }" },
				{ "shared_ptr<Box>", "class Box { int n = 0; } shared_ptr<Box> gives(bool b) { if (b) { return make_shared<Box>(); } return null; }" },
				{ "auto", "bool gives(bool b) { return b; }" },
			};
			for (const auto& [type, gives] : results) {
				std::string text = program;
				for (size_t at = 0; (at = text.find("RESULT", at)) != std::string::npos;) { text.replace(at, 6, type); }
				check_forms(gives + "\n" + text, "true false false true true true true true true false if and true bool | true 1 -1 true false true false | 2 3 false | true false | true false true false 123 | [7, 7, 7, 7, 3, 3, 3, 3]" "\n");
			}
		});

		test("a_comparison_operators_result_no_condition_takes_raises_the_conditions_text", [this]() {
			const std::string program = R"JAI(enum_flags F { x, y } class Plain { int n = 1; }
class P { int v = 0; P(int a) { v = a; } int hash() { return 1; } auto operator==(const P& o) { return GIVEN; } } class R { int v = 0; R(int a) { v = a; } auto operator<(const R& o) { return GIVEN; } }
string t(function f) { try { return `${f()}`; } catch (e) { return `(${e})`; } }
void run() {
	P a(1); P b(2); array<P> xs = [P(3)]; array<R> rs = [R(2), R(1)]; string s = "";
	for (int i = 0; i < 2; ++i) {
		s = t([&]() { return a == b; }) + t([&]() { return a != b; }) + t([&]() { return xs.contains(a); }) + t([&]() { return xs == [P(4)]; });
		s += t([&]() { map<P, int> m; m[a] = 1; m[b] = 2; return m.size(); }) + t([&]() { return rs[0] < rs[1]; }) + t([&]() { rs.sort(); return rs[0].v; });
	}
	print(s);
}
run();
)JAI";
			const std::vector<std::pair<std::string, std::string>> results = {
				{ "\"x\"", "(a string is not a condition: write !s.empty())" },
				{ "[1]", "(an array is not a condition: write !a.empty())" },
				{ "{\"a\": 1}", "(a map is not a condition: write !m.empty())" },
				{ "Plain()", "('Plain' is not a condition: declare bool to_bool() in class 'Plain')" },
				{ "F::x", "(a 'F' is not a condition: write !x.empty() or x.contains(f))" },
			};
			for (const auto& [given, raised] : results) {
				std::string text = program, expected;
				for (size_t at = 0; (at = text.find("GIVEN", at)) != std::string::npos;) { text.replace(at, 5, given); }
				for (int place = 0; place < 7; ++place) { expected += raised; }
				check_forms(text, expected + "\n");
			}
		});

		test("a_comparison_operator_declared_void_is_refused_at_load", [this]() {
			for (const std::string op : { "==", "!=", "<", "<=", ">", ">=", "<=>" }) {
				const std::string text = "operator" + op + " returns nothing, but a " + op + " b needs a value from it";
				for (const std::string& method : { "void operator" + op + "(const P& o) { }", "function operator" + op + "(const P& o) -> void { }" }) {
					const std::string out = run("class P { int v = 0; " + method + " } print(1);");
					check_true(out.find(text) != std::string::npos, out);
				}
			}
			check_eq(std::string("3\n"), run("class P { int v = 0; void operator+=(int n) { v += n; } void operator()(int n) { v += n; } } P p; p += 1; p(2); print(p.v);"));
		});

		// as a < make(2) and a.same(make(1)) do; a <=> that gives no number leaves both operands to be compared, so it is given a copy
		test("an_equality_takes_a_temporary_operand_as_its_parameter_without_a_copy", [this]() {
			check_forms(R"JAI(string gone = "";
class V {
	int v = 0; V(int a) { v = a; gone += `+${v} `; } V(const V& o) { v = o.v + 100; gone += `c${v} `; } ~V() { gone += `~${v} `; }
	bool operator==(V o) { gone += `[${o.v}] `; if (o.v == 9) { throw "nine"; } return v == o.v; }
}
class N { int v = 0; N(int a) { v = a; gone += `+${v} `; } N(const N& o) { v = o.v + 100; gone += `c${v} `; } ~N() { gone += `~${v} `; } bool operator!=(N o) { gone += `[${o.v}] `; return v != o.v; } }
class S { int v = 0; S(int a) { v = a; gone += `+${v} `; } S(const S& o) { v = o.v; gone += `c${v} `; } ~S() { gone += `~${v} `; } var operator<=>(S o) { gone += `[${o.v}] `; if (o.v == 3) { return "none"; } return v - o.v; } }
V make(int i) { return V(i); } N n_of(int i) { return N(i); } S s_of(int i) { return S(i); }
V a = V(1); N b = N(1); S c = S(3); array<V> xs = [V(1)];
void f0() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = a == make(1); out = `${r} ${gone}`; } print(out); }
f0(); { gone = ""; bool r = a == make(1); print(`${r} ${gone}`); }
void f1() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = a == V(1); out = `${r} ${gone}`; } print(out); }
f1(); { gone = ""; bool r = a == V(1); print(`${r} ${gone}`); }
void f2() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = make(1) == a; out = `${r} ${gone}`; } print(out); }
f2(); { gone = ""; bool r = make(1) == a; print(`${r} ${gone}`); }
void f3() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = make(1) == make(1); out = `${r} ${gone}`; } print(out); }
f3(); { gone = ""; bool r = make(1) == make(1); print(`${r} ${gone}`); }
void f4() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = a == xs[0]; out = `${r} ${gone}`; } print(out); }
f4(); { gone = ""; bool r = a == xs[0]; print(`${r} ${gone}`); }
void f5() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = a != make(1); out = `${r} ${gone}`; } print(out); }
f5(); { gone = ""; bool r = a != make(1); print(`${r} ${gone}`); }
void f6() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = xs[0] == make(1); out = `${r} ${gone}`; } print(out); }
f6(); { gone = ""; bool r = xs[0] == make(1); print(`${r} ${gone}`); }
void f7() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = (a == make(1)) && (a == make(2)); out = `${r} ${gone}`; } print(out); }
f7(); { gone = ""; bool r = (a == make(1)) && (a == make(2)); print(`${r} ${gone}`); }
void f8() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = b != n_of(1); out = `${r} ${gone}`; } print(out); }
f8(); { gone = ""; bool r = b != n_of(1); print(`${r} ${gone}`); }
void f9() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = b != n_of(2); out = `${r} ${gone}`; } print(out); }
f9(); { gone = ""; bool r = b != n_of(2); print(`${r} ${gone}`); }
void f10() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = c == s_of(3); out = `${r} ${gone}`; } print(out); }
f10(); { gone = ""; bool r = c == s_of(3); print(`${r} ${gone}`); }
void f11() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = c != s_of(3); out = `${r} ${gone}`; } print(out); }
f11(); { gone = ""; bool r = c != s_of(3); print(`${r} ${gone}`); }
void f12() { string out; for (int i = 0; i < 3; ++i) { gone = ""; bool r = c == s_of(4); out = `${r} ${gone}`; } print(out); }
f12(); { gone = ""; bool r = c == s_of(4); print(`${r} ${gone}`); }
void thrown() { string out; for (int i = 0; i < 3; ++i) { gone = ""; try { if (a == make(9)) { gone += "yes"; } } catch (e) { gone += e; } out = gone; } print(out); }
thrown();
)JAI",
			            "true +1 [1] ~1 \n"
			            "true +1 [1] ~1 \n"
			            "true +1 [1] ~1 \n"
			            "true +1 [1] ~1 \n"
			            "false +1 c101 [101] ~101 ~1 \n"
			            "false +1 c101 [101] ~101 ~1 \n"
			            "true +1 +1 [1] ~1 ~1 \n"
			            "true +1 +1 [1] ~1 ~1 \n"
			            "false c101 [101] ~101 \n"
			            "false c101 [101] ~101 \n"
			            "false +1 [1] ~1 \n"
			            "false +1 [1] ~1 \n"
			            "true +1 [1] ~1 \n"
			            "true +1 [1] ~1 \n"
			            "false +1 [1] ~1 +2 [2] ~2 \n"
			            "false +1 [1] ~1 +2 [2] ~2 \n"
			            "false +1 [1] ~1 \n"
			            "false +1 [1] ~1 \n"
			            "true +2 [2] ~2 \n"
			            "true +2 [2] ~2 \n"
			            "true +3 c3 [3] ~3 c3 [3] ~3 ~3 \n"
			            "true +3 c3 [3] ~3 c3 [3] ~3 ~3 \n"
			            "false +3 c3 [3] ~3 c3 [3] ~3 ~3 \n"
			            "false +3 c3 [3] ~3 c3 [3] ~3 ~3 \n"
			            "false +4 c4 [4] ~4 ~4 \n"
			            "false +4 c4 [4] ~4 ~4 \n"
			            "+9 [9] ~9 nine\n");
		});

		test("a_comparison_of_two_class_names_compiles_to_the_methods_call", [this]() {
			check_listing(R"(
				class V { float x = 1.0; bool operator<(const V& o) { return x < o.x; } bool operator==(const V& o) { return x == o.x; } int operator<=>(const V& o) { return x <=> o.x; } }
				int all(const V& a, const V& b, V& c) { int n = 0; const V& d = c; if (a < b) { ++n; } if (a == b) { ++n; } if (a != c) { ++n; } if (d >= b) { ++n; } return n + (c <=> d); }
				V a; V b; V c; all(a, b, c);
			)", { {"all", 5} });
		});

		// an operator's operand, a setter's value and a host's argument come as the handle itself: the T& names its object all the same
		test("a_reference_parameter_given_a_handle_names_its_object_whoever_calls", [this]() {
			check_forms(R"JAI(array<var> kept;
class V { float x = 2.0; V(float a) { x = a; } bool operator<(const V& o) { return x <= o.x; }
	bool operator>(const V& o) { return o < o; } bool gt(const V& o) { return o < o; }
	float operator+(V& o) { var q = o; q.x = 9.0; auto z = o; z.x = 8.0; return o.x; } float plus(V& o) { var q = o; q.x = 9.0; auto z = o; z.x = 8.0; return o.x; }
	float operator-(const V& o) { kept.push(o); kept[0].x = 7.0; kept.clear(); return o.x; } float minus(const V& o) { kept.push(o); kept[0].x = 7.0; kept.clear(); return o.x; }
	float operator/(V& o) { o = V(3.0); return o.x; } float over(V& o) { o = V(3.0); return o.x; }
	V operator%(V& o) { return o; } V rest(V& o) { return o; }
	bool operator[](const V& o) { return o < o; } bool operator()(const V& o) { return o < o; }
	void operator+=(V& o) { var q = o; q.x = 9.0; x = o.x; }
	float w = 0.0; void _set_s(const V& o) { var q = o; q.x = 6.0; w = o < o ? o.x : -1.0; } }
void go() {
	V v(1.0);
	for (int i = 0; i < 5; ++i) {
		shared_ptr<V> h = make_shared<V>(2.0); string a = `${v > h} ${v + h} ${v - h} ${v[h]} ${v(h)}`; string b = `${v.gt(h)} ${v.plus(h)} ${v.minus(h)} ${v[h]} ${v(h)}`;
		V c = v % h; c.x = 0.5; V d = v.rest(h); d.x = 0.5; v += h; v.s = h; print(`${a} ${b} ${h.x} ${v.x} ${v.w}`);
		string e = `${v / h} ${h.x}`; h.x = 2.0; print(`${e} ${v.over(h)} ${h.x}`);
	}
}
go();)JAI",
			            "true 2.0 2.0 true true true 2.0 2.0 true true 2.0 2.0 2.0\n3.0 3.0 3.0 3.0\ntrue 2.0 2.0 true true true 2.0 2.0 true true 2.0 2.0 2.0\n3.0 3.0 3.0 3.0\ntrue 2.0 2.0 true true true 2.0 2.0 true true 2.0 2.0 2.0\n3.0 3.0 3.0 3.0\ntrue 2.0 2.0 true true true 2.0 2.0 true true 2.0 2.0 2.0\n3.0 3.0 3.0 3.0\ntrue 2.0 2.0 true true true 2.0 2.0 true true 2.0 2.0 2.0\n3.0 3.0 3.0 3.0\n");
			check_forms(R"JAI(class V { float x = 2.0; float got = 0.0; V(float a) { x = a; } bool operator<(const V& o) { G = null; return x < o.x; } float operator+(const V& o) { G = null; return o.x; } float operator[](const V& o) { G = null; return o.x; } float operator()(const V& o) { G = null; return o.x; }
	float m(const V& o) { G = null; return o.x; } void _set_s(const V& o) { G = null; got = o.x; } V& operator|(V& o) { return o; } V operator&(const V& o) { return o; } }
class I { V& operator[](V& o) { return o; } }
shared_ptr<V> G;
shared_ptr<V> made(float x) { G = make_shared<V>(x); return G; }
string t(function f) { try { return `${f()}`; } catch (e) { return `ERR ${e}`; } }
void go() {
	V v(1.0); I n;
	for (int i = 0; i < 6; ++i) {
		G = make_shared<V>(3.0); string r = t([&]() { return v < G; }); G = make_shared<V>(3.0); r += " " + t([&]() { return v + G; }); G = make_shared<V>(3.0); r += " " + t([&]() { return v[G]; });
		G = make_shared<V>(3.0); v.s = G; r += ` ${v.got} ${v + made(4.0)} ${v[made(5.0)]} ${(v | make_shared<V>(6.0)).x} ${(v & make_shared<V>(7.0)).x} ${n[make_shared<V>(8.0)].x}`; v.s = make_shared<V>(9.0); r += ` ${v.got}`;
		G = make_shared<V>(3.0); r += " " + t([&]() { return v(G); }); G = make_shared<V>(3.0); r += " " + t([&]() { return v.m(G); }); print(r);
	}
}
go();)JAI",   // a T& borrows a variable's handle, an operator's as a method's; a temporary lives to the end of the statement
			            "ERR Reference to a destroyed object ERR Reference to a destroyed object ERR Reference to a destroyed object 3.0 4.0 5.0 6.0 7.0 8.0 9.0 ERR Reference to a destroyed object ERR Reference to a destroyed object\nERR Reference to a destroyed object ERR Reference to a destroyed object ERR Reference to a destroyed object 3.0 4.0 5.0 6.0 7.0 8.0 9.0 ERR Reference to a destroyed object ERR Reference to a destroyed object\nERR Reference to a destroyed object ERR Reference to a destroyed object ERR Reference to a destroyed object 3.0 4.0 5.0 6.0 7.0 8.0 9.0 ERR Reference to a destroyed object ERR Reference to a destroyed object\nERR Reference to a destroyed object ERR Reference to a destroyed object ERR Reference to a destroyed object 3.0 4.0 5.0 6.0 7.0 8.0 9.0 ERR Reference to a destroyed object ERR Reference to a destroyed object\nERR Reference to a destroyed object ERR Reference to a destroyed object ERR Reference to a destroyed object 3.0 4.0 5.0 6.0 7.0 8.0 9.0 ERR Reference to a destroyed object ERR Reference to a destroyed object\nERR Reference to a destroyed object ERR Reference to a destroyed object ERR Reference to a destroyed object 3.0 4.0 5.0 6.0 7.0 8.0 9.0 ERR Reference to a destroyed object ERR Reference to a destroyed object\n");
			auto eng = make_engine();
			eng->execute("class V { float x = 1.0; bool operator<(const V& o) { return x <= o.x; } bool operator==(const V& o) { return x != o.x; } }\n"
			             "shared_ptr<V> h = make_shared<V>(); int ask(const V& a, V& b) { var q = b; q.x = 5.0; return (a < b ? 1 : 0) + (a == b ? 10 : 0) + (b.x == 1.0 ? 100 : 0); }");
			const script_value handle = eng->get_variable("h");
			for (int i = 0; i < 4; ++i) { check_eq(int64_t{101}, eng->get_variable("ask").as_function()({ handle, handle }).value().as_int()); }
		});

		// the operand's object ends with the call: the number or the text is read ahead of it, whichever operator handed the reference back
		test("a_member_read_over_what_a_subscript_hands_back_is_read_while_its_object_lives", [this]() {
			const std::string turn = "6.0 ~5.0 ~P tell \n7.0 ~6.0 ~P tell \n8.0 ~7.0 ~P tell \n4.0 ~8.0 ~P tell \n5.0 ~9.0 ~P tell \nab1.0 ~2.0 ~P tell \ntrue ~3.0 ~P tell \n";
			check_forms(R"JAI(string log = ""; class P { int k = 3; ~P() { log += "~P "; } }
class V { float x = 0.0; string s = "ab"; P q; math::ivec2 at = math::ivec2(4, 5); V(float a) { x = a; } ~V() { log += `~${x} `; } V& operator|(V& o) { return o; } }
class N { V& operator[](V& o) { return o; } }
shared_ptr<V> made(float x) { return make_shared<V>(x); } float tell() { log += "tell "; return 1.0; }
void go() {
	N n; var m = N(); V v(1.0);
	for (int i = 0; i < 3; ++i) {
		log = ""; float a = (v | made(5.0)).x + tell(); print(`${a} ${log}`);
		log = ""; float b = n[made(6.0)].x + tell(); print(`${b} ${log}`);
		log = ""; float c = m[made(7.0)].x + tell(); print(`${c} ${log}`);
		log = ""; float d = n[made(8.0)].q.k + tell(); print(`${d} ${log}`);
		log = ""; float e = n[made(9.0)].at.y * tell(); print(`${e} ${log}`);
		log = ""; string f = n[made(2.0)].s + `${tell()}`; print(`${f} ${log}`);
		log = ""; bool g = n[made(3.0)].x > tell(); print(`${g} ${log}`);
	}
}
go();)JAI", turn + turn + turn);
		});

		// C++ elides a function's own local, never what a reference names: `return o;` of a T& parameter copies, a temporary's object too
		test("a_returned_reference_parameter_is_copied_whoever_calls", [this]() {
			const std::string twice = "f ~9.0 ~5.0 ~5.5 | ~9.0 ~5.0 ~5.5 ~8.0 2.0 4.0\nid ~9.0 ~5.0 ~5.5 | ~9.0 ~5.0 ~5.5 ~8.0 2.0 4.0\n% ~9.0 ~5.0 ~5.5 | ~9.0 ~5.0 ~5.5 ~8.0 2.0 4.0\n"
			                          "[] ~9.0 ~5.0 ~9.0 | ~9.0 ~5.0 ~5.5 ~8.0 2.0 4.0\na ~9.0 ~9.0 ~9.0 ~7.0 ~7.0 ~6.0 ~6.0 ~2.0 ~2.0 2.0\nc c3 | c5 | c6 | c3 | c7 | c5 | 3\n[1] [1, 2] [4, 5, 6] 4 9 7 true\n";
			std::string expected;
			for (int i = 0; i < 4; ++i) { expected += twice; }
			check_forms(R"JAI(string log = "";
class V { float x = 1.0; V(float a) { x = a; } ~V() { log += `~${x} `; } V id(V& o) { return o; } V cid(const V& o) { return o; } V operator%(V& o) { return o; } V operator+(const V& o) { return o; } V operator[](const V& o) { return o; } V operator()(V& o) { return o; } }
class C { int n = 0; C(int a) { n = a; } C(const C& o) { n = o.n; log += `c${n} `; } C operator%(C& o) { return o; } }
class P { int n = 0; P(int a) { n = a; } }
C cc(C& o) { return o; } C ccc(const C& o) { return o; } C bc(C o) { return o; } P pp(P& o) { return o; } array<int> ar(array<int>& a) { return a; } shared_ptr<V> sh(shared_ptr<V>& s) { return s; }
V f(V& o) { return o; } V cf(const V& o) { return o; } auto af(V& o) { return o; } var vf(var& o) { return o; } T gf<T>(T& o) { return o; } V kept() { const V& l = V(7.0); return l; } void bump(V r) { r.x = 9.0; } V own() { V l(2.0); f(l); return l; }
void go() {
	V v(1.0); V w(2.0); C c(3); P p(4); shared_ptr<V> h = make_shared<V>(4.0); array<int> xs = [1];
	for (int i = 0; i < 4; ++i) {
		log = ""; { V r = f(w); r.x = 9.0; } { V r = f(V(5.0)); r.x += 0.5; } log += "| "; { V r = cf(w); r.x = 9.0; } { V r = cf(V(5.0)); r.x += 0.5; } { V r = cf(h); r.x = 8.0; } print(`f ${log}${w.x} ${h.x}`);
		log = ""; { V r = v.id(w); r.x = 9.0; } { V r = v.id(V(5.0)); r.x += 0.5; } log += "| "; { V r = v.cid(w); r.x = 9.0; } { V r = v.cid(V(5.0)); r.x += 0.5; } { V r = v.cid(h); r.x = 8.0; } print(`id ${log}${w.x} ${h.x}`);
		log = ""; { V r = v % w; r.x = 9.0; } { V r = v % V(5.0); r.x += 0.5; } log += "| "; { V r = v + w; r.x = 9.0; } { V r = v + V(5.0); r.x += 0.5; } { V r = v + h; r.x = 8.0; } print(`% ${log}${w.x} ${h.x}`);
		log = ""; { bump(v[w]); } { bump(v[V(5.0)]); } log += "| "; { V r = v(w); r.x = 9.0; } { V r = v(V(5.0)); r.x += 0.5; } { V r = v(h); r.x = 8.0; } print(`[] ${log}${w.x} ${h.x}`);
		log = ""; { auto r = af(w); r.x = 9.0; } { var r = vf(w); r.x = 9.0; } { V r = gf<V>(w); r.x = 9.0; } { kept().x; } { vf(V(6.0)).x; } { own().x; } print(`a ${log}${w.x}`);
		log = ""; { C r = cc(c); r.n = 9; } log += "| "; { C r = cc(C(5)); r.n = 9; } log += "| "; { C r = ccc(C(6)); r.n = 9; } log += "| "; { C r = c % c; r.n = 9; } log += "| "; { C r = c % C(7); r.n = 9; } log += "| "; { C r = bc(C(5)); r.n = 9; } print(`c ${log}| ${c.n}`);
		P q = pp(p); q.n = 9; P t = pp(P(6)); t.n += 1; array<int> ys = ar(xs); ys.push(2); array<int> zs = ar([4, 5]); zs.push(6); print(`${xs} ${ys} ${zs} ${p.n} ${q.n} ${t.n} ${same_object(sh(h), h)}`);
	}
}
go();)JAI", expected);
		});

		// g.w whose class line declares _get_w is a call of it (member_expr::proven_getter)
		// text joined to an object the program names through a var, a T&, a field or an element: the object's own operator answers
		test("text_beside_an_object_of_no_known_type_is_what_its_operator_gives", [this]() {
			static const named_way ways[] = {
				{ "V c", "o", "c" }, { "const V& c", "o", "c" }, { "V& c", "o", "c" }, { "shared_ptr<V> c", "make_shared<V>()", "c" }, { "var c", "o", "c" }, { "Has& h", "has", "h.v" },
				{ "const Has& h", "has", "h.v" }, { "array<V>& all", "[o]", "all[0]" }, { "array<var> all", "[o]", "all[0]" },
			};
			static const std::pair<const char*, const char*> uses[] = {
				{ "int s = @; return s;", "1" }, { "int s = 0; s = @; return s;", "1" }, { "int s{@}; return s;", "1" }, { "return fi(@);", "1" }, { "return @ == 1;", "true" }, { "if (@) { return 2; } return 3;", "2" },
				{ "return -@;", "-1" }, { "return @ * 2;", "2" }, { "return @ + 1;", "2" }, { "return 1 + @;", "2" }, { "int k = 1; k += @; return k;", "2" }, { "array<int> s = [@]; return s[0];", "1" },
				{ "map<string, int> s = {\"a\": @}; return s[\"a\"];", "1" }, { "array<int> s = [7, 8]; return s[@];", "8" }, { "array<int> s; s.push(@); return s[0];", "1" }, { "return cast<int>(@);", "1" },
				{ "return math::max(@, 0);", "1" }, { "int s = true ? @ : 2; return s;", "1" }, { "auto s = @; return s + 1;", "2" }, { "auto f = [q = @](int a) { return a + q; }; return f(1);", "2" },
				{ "return reflect::type_of(@);", "int" },
			};
			for (const named_way& w : ways) {
				for (const auto& [use, expected] : uses) { answers(expected, w, use, std::string("(") + w.name + " + \"x\")"); }
			}
		});
		test("a_compounds_value_is_what_the_classs_own_operator_gives", [this]() {
			static const named_way ways[] = {
				{ "M c", "m", "c" }, { "M& c", "m", "c" }, { "shared_ptr<M> c", "make_shared<M>()", "c" }, { "var c", "m", "c" }, { "Has h", "has", "h.sum" }, { "Has& h", "has", "h.sum" },
				{ "array<M> all", "[m]", "all[0]" }, { "array<M>& all", "sums", "all[0]" }, { "array<var> all", "[m]", "all[0]" },
			};
			static const std::pair<const char*, const char*> uses[] = {
				{ "int s = @; return s;", "10" }, { "int s = 0; s = @; return s;", "10" }, { "return fi(@);", "10" }, { "return @ == 10;", "true" }, { "auto s = @; return s + 1;", "11" },
				{ "return reflect::type_of(@);", "int" }, { "@; return \"ran\";", "ran" },
			};
			for (const named_way& w : ways) {
				for (const auto& [use, expected] : uses) { answers(expected, w, use, std::string("(") + w.name + " += \"x\")"); }
				answers("true", w, "bool s = @; return s;", std::string("(") + w.name + " += 0.5)");
				answers("19", w, "(@) += \"y\"; return " + std::string(w.name) + ".n;", std::string(w.name) + " += \"x\"");   // as a target it is the object
			}
			static const named_way value { "M c", "m", "c" };
			answers("static check failed:|cannot initialize 's' declared 'string' with 'int'", value, "string s = @; return s;", "(c += \"x\")");
		});
		test("text_beside_an_operand_of_no_known_type_is_a_guess", [this]() {
			static const std::tuple<named_way, const char*, const char*> rows[] = {
				{ { "var c", "\"t\"", "c" }, "auto s = c + \"x\"; s = 5; return s;", "5" },
				{ { "var c", "1", "c" }, "auto s = (c += 1); s = \"q\"; return s;", "q" },
				{ { "var c", "1", "c" }, "auto s = (c += 0.5); return s;", "1.5" },
				{ { "float& c", "f", "c" }, "auto s = (c += 1); s = 2.5; return s;", "2.5" },
				{ { "var c", "t", "c" }, "string s = c + \"x\" + c + 'z'; return s;", "TxTz" },
				{ { "const T& c", "t", "c" }, "return c.name + \"x\" + c.title() + \"y\" + c;", "abcxdefyT" },
				{ { "var c", "t", "c" }, "string s = \"\"; for (int i = 0; i < 300; ++i) { s = s + c + \"a\"; } return s.size();", "600" },
				// what an operand of a known type gives stays refused
				{ { "const string& c", "\"t\"", "c" }, "int s = c + \"x\"; return s;", "static check failed:|cannot initialize 's' declared 'int' with 'string'" },
				{ { "const string& c", "\"t\"", "c" }, "auto s = c + \"x\"; s = 5; return s;", "static check failed:|cannot assign 'int' to 's' declared 'string'" },
				{ { "const T& c", "t", "c" }, "int s = c.name + \"x\"; return s;", "static check failed:|cannot initialize 's' declared 'int' with 'string'" },
				{ { "const T& c", "t", "c" }, "int s = c.title() + \"x\"; return s;", "static check failed:|cannot initialize 's' declared 'int' with 'string'" },
				{ { "const T& c", "t", "c" }, "int s = c + \"x\"; return s;", "static check failed:|cannot initialize 's' declared 'int' with 'string'" },
				{ { "var c", "t", "c" }, "int s = \"x\" + c; return s;", "static check failed:|cannot initialize 's' declared 'int' with 'string'" },
				{ { "V c", "o", "c" }, "string s = c + \"x\"; return s;", "static check failed:|cannot initialize 's' declared 'string' with 'int'" },
				{ { "V& c", "o", "c" }, "string s = c + \"x\"; return s;", "static check failed:|cannot initialize 's' declared 'string' with 'int'" },
				{ { "var c", "o", "c" }, "string s = c + \"x\"; return s;", "Cannot initialize 's' (declared string) with int|" },
			};
			for (const auto& [way, use, expected] : rows) { answers(expected, way, use, ""); }
		});
		// the object an operator makes lives to the end of its full expression, whatever the checker guessed of it
		test("what_an_operator_beside_text_makes_dies_where_its_expression_ends", [this]() {
			for (const char* takes : { "W c", "const W& c", "W& c", "shared_ptr<W> c", "var c" }) {
				const named_way w { takes, std::string_view(takes).find("ptr") == std::string_view::npos ? "w" : "make_shared<W>()", "c" };
				answers("+x<x> -x+ycy-y-y +z-z|", w, "LOG = \"\"; LOG += `<${(c + \"x\").n}> `; any(c + \"y\"); LOG += \" \"; if ((c + \"z\").n == \"z\") { LOG += \"|\"; } return LOG;", "");
			}
		});
		// x += "text" with operator+ alone is x = x + "text", whatever names x
		test("a_compound_over_text_runs_the_classs_plus_where_it_has_no_compound", [this]() {
			static const named_way ways[] = {
				{ "P c", "p", "c" }, { "P& c", "p", "c" }, { "shared_ptr<P> c", "make_shared<P>()", "c" }, { "var c", "p", "c" }, { "Has h", "has", "h.text" }, { "Has& h", "has", "h.text" },
				{ "array<P> all", "[p]", "all[0]" }, { "array<P>& all", "texts", "all[0]" }, { "array<var> all", "[p]", "all[0]" }, { "map<string, P> all", "{\"a\": p}", "all[\"a\"]" },
				{ "array<shared_ptr<P>> all", "[make_shared<P>()]", "all[0]" },
			};
			for (const named_way& w : ways) {
				answers("pxy", w, std::string(w.name) + " += \"x\"; " + w.name + " += any(\"y\"); return " + w.name + ".n;", "");
			}
			static const named_way value { "V c", "o", "c" };
			answers("static check failed:|cannot assign 'int' to 'c' declared 'V'", value, "c += \"x\"; return c.n;", "");
			static const named_way plain { "array<T> all", "[t]", "all[0]" };
			answers("Cannot apply '+=' to T and string|", plain, "all[0] += any(\"x\"); return all[0].name;", "");
		});
		test("a_property_read_prints_the_same_in_every_form", [this]() {
			const std::vector<std::pair<std::string, std::string>> cases = {
				{R"JAI(class G { int k = 3; int _get_w() { return k * 2; } int own() { return this.w; } int other(G& o) { return o.w; } }
class F { int w = 7; int _get_w() { return w * 10; } int own() { return this.w + w; } }
class PF { private: int w = 8; public: int _get_w() { return w * 10; } int own() { return this.w + w; } }
class D : G { int w = 5; int mine() { return w + this.w; } }
class DO : G { override int _get_w() { return 100; } }
class DP : G { private: override int _get_w() { return 200; } }
class S : G { void _set_w(int v) { k = v; } }
class M { int w() { return 1; } int _get_w() { return 2; } }
class A1 { int _get_w() { return 11; } } class A2 { int _get_w() { return 22; } } class AB : A1, A2 { }
class PG { private: int _get_w() { return 9; } public: int own() { return this.w; } int fr(PG& o) { return o.w; } }
class Dflt { int _get_w(int a = 4) { return a; } }
class Ovl { int _get_w() { return 1; } int _get_w(int a) { return a; } }
class Th { int _get_w() { throw "no w"; } int _get_deep() { return this.w + 1; } }
class Vd { int n = 0; void _get_w() { ++n; } }
class Nul { shared_ptr<G> g; int gow() { return g.w; } }
string t(function f) { try { return `${f()}`; } catch (e) { return `ERR ${e}`; } }
int rd(G& g) { return g.w; }
int crd(const G& g) { return g.w; }
int hd(shared_ptr<G> g) { return g.w; }
int rs(S& s) { s.w = 9; s.w += 1; ++s.w; int o = s.w++; return s.w * 100 + o; }
void bump(int& n) { ++n; }
int bmp(G& g) { bump(g.w); return g.w; }
string row() {
	G g; F f; PF pf; D d; DO dd; DP dp; S s; Nul n; AB ab; PG pg; Dflt df; Ovl ov; Th th; Vd vd; M m; shared_ptr<G> nul = null; const G cg; var u = g; auto h = make_shared<DO>();
	string r = `${rd(g)} ${rd(d)} ${rd(dd)} ${t([&]() { return rd(dp); })} ${rd(s)} ${crd(cg)} ${cg.w} ${hd(h)} ${h.w} ${u.w} ${t([&]() { return hd(nul); })} ${t([&]() { return n.gow(); })}\n`;
	r += `${f.w} ${f.own()} ${pf.own()} ${d.mine()} ${d.w} ${g.own()} ${t([&]() { return dp.own(); })} ${g.other(dd)} ${t([&]() { return g.other(dp); })} ${rs(s)} ${t([&]() { return bmp(g); })}\n`;
	return r + `${ab.w} ${pg.own()} ${pg.fr(pg)} ${df.w} ${ov.w} ${t([&]() { return th.deep; })} ${vd.w} ${vd.n} ${m.w}`;
}
void go() { string first = row(); print(first); for (int i = 0; i < 5; ++i) { if (string r = row(); r != first) { print(r); } } }
go();)JAI",
				 "6 6 100 ERR Cannot access private member 'w' of class 'DP' 6 6 6 100 100 6 ERR Cannot access 'w' on null ('g' is null) ERR Cannot access 'w' on null ('g' is null)\n70 77 88 11 6 6 ERR Cannot access private member 'w' of class 'DP' 100 ERR Cannot access private member 'w' of class 'DP' 15878 ERR Cannot pass non-lvalue to reference parameter 'n' of 'bump'\n11 9 9 4 1 ERR no w null 1 2\n"},   // reach: overrides, fields and methods of the name, private and overloaded getters, setters
				{R"JAI(class V { float x = 0.0; float y = 0.0; V() {} V(float a) : x(a) {} float len() { return x + y; } V operator+(const V& o) { return V(x + o.x); } }
class G {
	V at; int n = 0; array<int> a = [1, 2, 3]; bool on = true;
	V& _get_pos() { ++n; return at; } V _get_copy() { ++n; return at; } array<int>& _get_list() { return a; } int& _get_cnt() { return n; } var _get_any() { return n; }
	string _get_name() { return `g${n}`; } shared_ptr<V> _get_h() { return make_shared<V>(at.x); } function _get_f() { return [this](int k) { return k + n; }; } bool _get_live() { return on; } float _get_half() { return n; }
	int own() { return this.pos.x > 1.0 ? 1 : this.cnt; }
}
class H { G g; shared_ptr<G> s = make_shared<G>(); array<G> gs = [G(), G()]; map<string, G> ms = {"a": G()}; G& ref() { return g; } G _get_gg() { return g; } G& _get_gr() { return g; } }
void bump(V& v) { v.x += 1.0; }
void bumpi(int& v) { v += 1; }
float cx(const V& v) { return v.x; }
T twice<T>(G& g, T t) { return t + g.cnt; }
string row(int i) {
	G g; H h; string r = "";
	g.pos.x = 1.5 + i; g.pos.x += 1.0; V c = g.pos; c.x = 100.0; V& p = g.pos; p.y = 2.0; var q = g.pos; q.x = 50.0; auto z = g.pos; z.x = 60.0; V k = g.copy; k.x = 70.0;
	r += `${g.pos.x} ${g.pos.len()} ${g.copy.x} ${g.copy.len()} ${g.cnt} ${g.any} ${g.name} ${g.h.x} ${g.f(3)} ${g.live} ${g.half}\n`;
	bump(g.pos); r += `${g.at.x} ${cx(g.pos)} ${cx(g.copy)} ${(g.pos + g.copy).x} ${(g.pos + g.pos).x} `;
	bumpi(g.cnt); g.list.push(i); r += `${g.list.size()} ${g.list[0]} ${g.list[g.list.size() - 1]} ${g.a.size()} ${g.cnt}`;
	int s = 0; for (int v : g.list) { s += v * g.cnt; } r += ` ${s}\n`;
	h.g.pos.x = 3.0; h.s.pos.x = 4.0; h.gs[i % 2].pos.x += 5.0; h.gr.pos.y = 6.0;
	r += `${h.g.pos.x} ${h.s.pos.x} ${h.gs[0].pos.x} ${h.gs[1].copy.x} ${h.ref().pos.x} ${h.gg.pos.y} ${h.gg.name} ${h.gr.name} ${G().name} ${H().g.copy.x} ${h.ms["a"].cnt}\n`;
	return r + `${g.own()} ${g.name + "z"} ${g.cnt * 2 + g.any} ${-g.cnt} ${g.cnt > 3 ? g.name : "no"} ${!g.live} ${twice<int>(g, g.cnt)} ${g.live && g.cnt > 5}`;
}
void go() { string first = row(0); print(first); for (int i = 0; i < 6; ++i) { string r = row(i); if (i % 6 == 0 ? r != first : i == 5) { print(r); } } }
go();)JAI",
				 "2.5 4.5 2.5 4.5 11 11 g11 2.5 14 true 11.0\n3.5 3.5 3.5 7.0 7.0 4 1 0 4 19 114\n3.0 4.0 5.0 0.0 3.0 6.0 g4 g4 g0 0.0 0\n1 g20z 60 -20 g20 false 40 true\n7.5 9.5 7.5 9.5 11 11 g11 7.5 14 true 11.0\n8.5 8.5 8.5 17.0 17.0 4 1 5 4 19 209\n3.0 4.0 0.0 5.0 3.0 6.0 g4 g4 g0 0.0 0\n1 g20z 60 -20 g20 false 40 true\n"},   // what a getter gives, as a value and as a place
				{R"JAI(string LOG = "";
class V { int x = 0; V(int a) : x(a) {} ~V() { LOG += `~V${x} `; } }
class G { int k = 0; V v = V(1); G(int a) : k(a) {} ~G() { LOG += `~G${k} `; } int _get_w() { return k; } V _get_c() { return v; } V& _get_r() { return v; } shared_ptr<V> _get_h() { return make_shared<V>(k); }
	int _get_z() { ONE = null; HS.clear(); MS.clear(); LOG += "| "; return k; } int z2() { ONE = null; HS.clear(); MS.clear(); LOG += "| "; return k; } }
shared_ptr<G> ONE; array<shared_ptr<G>> HS; map<string, shared_ptr<G>> MS;
G make(int a) { return G(a); }
shared_ptr<G> hmake(int a) { return make_shared<G>(a); }
int byref(G& g) { return g.z; } int byref2(G& g) { return g.z2(); }
int byval(shared_ptr<G> g) { return g.z; } int byval2(shared_ptr<G> g) { return g.z2(); }
string row(int i) {
	LOG = ""; string r;
	{ G g(7); r = `${make(2).w} ${hmake(6).w} ${make(2).c.x} ${make(2).r.x} ${hmake(6).h.x} `; LOG += "1 "; g.c; g.w; make(9).c; V c = g.c; V d = g.r; auto e = g.c; c.x = 40; d.x = 20; e.x = 30; shared_ptr<V> f = g.h; f.x = 50; LOG += "2 "; r += `${g.v.x}\n`; }
	ONE = hmake(3); r += `${ONE.z} `; ONE = hmake(3); r += `${ONE.z2()} `; ONE = hmake(4); r += `${byref(ONE)} `; ONE = hmake(4); r += `${byref2(ONE)} `; ONE = hmake(5); r += `${byval(ONE)} `; ONE = hmake(5); r += `${byval2(ONE)} `;
	HS.push(hmake(6)); r += `${HS[0].z} `; HS.push(hmake(6)); r += `${HS[0].z2()} `; MS["a"] = hmake(7); r += `${MS["a"].z} `; MS["a"] = hmake(7); r += `${MS["a"].z2()}\n`;
	return r + LOG;
}
void go() { string first = row(0); print(first); for (int i = 0; i < 5; ++i) { if (string r = row(i); r != first) { print(r); } } }
go();)JAI",
				 "2 6 1 1 6 1\n3 3 4 4 5 5 6 6 7 7\n~V1 ~V6 ~G6 ~V1 ~G2 ~V1 ~G2 ~V1 ~G6 ~V1 ~G2 ~V1 1 ~V1 ~V1 ~G9 ~V1 2 ~V50 ~V30 ~V20 ~V40 ~G7 ~V1 | ~G3 ~V1 | ~G3 ~V1 | ~G4 ~V1 | ~G4 ~V1 | ~G5 ~V1 | ~G5 ~V1 | ~G6 ~V1 | ~G6 ~V1 | ~G7 ~V1 | ~G7 ~V1 \n"},   // temporaries and handles: when each object dies
				{R"JAI(class V { int x = 0; V(int a) : x(a) {} ~V() { LOG += `~V${x} `; } } string LOG;
class G { int k = 0; V v = V(1); G(int a) : k(a) {} ~G() { LOG += `~G${k} `; } int _get_z() { GS.clear(); LOG += "| "; return k; } int z2() { GS.clear(); LOG += "| "; return k; } int _get_y() { GM.clear(); LOG += "| "; return k; } int y2() { GM.clear(); LOG += "| "; return k; } int _get_x() { B.g = G(99); LOG += "| "; return k; } int x2() { B.g = G(99); LOG += "| "; return k; } }
class Box { G g = G(0); shared_ptr<G> h = make_shared<G>(1); } Box B; array<G> GS; map<string, G> GM;
string t(function f) { string r; try { r = `${f()}`; } catch (e) { r = `ERR ${e}`; } r += " " + LOG; LOG = ""; return r; }
void go() { for (int i = 0; i < 4; ++i) {
	LOG = ""; GS.push(G(5)); LOG = ""; print("a " + t([]() { return GS[0].z; })); GS.push(G(5)); LOG = ""; print("b " + t([]() { return GS[0].z2(); }));
	GM["a"] = G(6); LOG = ""; print("c " + t([]() { return GM["a"].y; })); GM["a"] = G(6); LOG = ""; print("d " + t([]() { return GM["a"].y2(); }));
	B.g = G(7); LOG = ""; print("e " + t([]() { return B.g.x; })); B.g = G(7); LOG = ""; print("f " + t([]() { return B.g.x2(); }));
} }
go();)JAI",
				 "a 5 | ~G5 ~V1 \nb 5 | ~G5 ~V1 \nc 6 | ~G6 ~V1 \nd 6 | ~G6 ~V1 \ne 99 ~G99 ~V1 | \nf 99 ~G99 ~V1 | \na 5 | ~G5 ~V1 \nb 5 | ~G5 ~V1 \nc 6 | ~G6 ~V1 \nd 6 | ~G6 ~V1 \ne 99 ~G99 ~V1 | \nf 99 ~G99 ~V1 | \na 5 | ~G5 ~V1 \nb 5 | ~G5 ~V1 \nc 6 | ~G6 ~V1 \nd 6 | ~G6 ~V1 \ne 99 ~G99 ~V1 | \nf 99 ~G99 ~V1 | \na 5 | ~G5 ~V1 \nb 5 | ~G5 ~V1 \nc 6 | ~G6 ~V1 \nd 6 | ~G6 ~V1 \ne 99 ~G99 ~V1 | \nf 99 ~G99 ~V1 | \n"},   // the element, the entry or the field it is read on goes while it runs
				{R"JAI(class V { int x = 1; } class G { int k = 2; V v; int _get_w() { return k * 3; } V& _get_r() { return v; } int calc(int i) { return this.w * i; } }
class F { int w = 1; int _get_w() { return 50; } int calc() { return this.w; } }
int rd(G& g) { return g.w + g.r.x; }
coroutine int steps(shared_ptr<G> g) { for (int i = 0; i < 3; ++i) { yield g.w + g.r.x * i; } return g.calc(2); }
string t(function f) { try { return `${f()}`; } catch (e) { return `ERR ${e}`; } }
void go() { G g; F f; array<int> out; out.resize(8);
	for (int n = 0; n < 3; ++n) {
		string s = ""; for (int i = 0; i < 6; ++i) { s += `${g.calc(i)} ${rd(g)} ${f.calc()} `; } auto c = steps(make_shared<G>()); while (!c.done()) { s += `${c.next()} `; } print(s);
		print(t([&]() { parallel_for (int i = 0; i < 8; ++i) { out[i] = g.w * i; } return 0; }));
		print(t([&]() { parallel_for (int i = 0; i < 8; ++i) { out[i] = g.calc(i); } return 0; }));
		print(t([&]() { parallel_for (int i = 0; i < 8; ++i) { out[i] = rd(g); } return 0; }));
	}
}
go();)JAI",
				 "0 7 50 6 7 50 12 7 50 18 7 50 24 7 50 30 7 50 6 7 8 12 \nERR only direct field access on class instances is allowed in a parallel body\nERR only direct field access on class instances is allowed in a parallel body\nERR parallel_for: argument passes enclosing state 'g' to reference parameter 'g' of 'rd' (captured reads are read-only; 'rd' only reads it: declare it const G& g) at 11:70\n0 7 50 6 7 50 12 7 50 18 7 50 24 7 50 30 7 50 6 7 8 12 \nERR only direct field access on class instances is allowed in a parallel body\nERR only direct field access on class instances is allowed in a parallel body\nERR parallel_for: argument passes enclosing state 'g' to reference parameter 'g' of 'rd' (captured reads are read-only; 'rd' only reads it: declare it const G& g) at 11:70\n0 7 50 6 7 50 12 7 50 18 7 50 24 7 50 30 7 50 6 7 8 12 \nERR only direct field access on class instances is allowed in a parallel body\nERR only direct field access on class instances is allowed in a parallel body\nERR parallel_for: argument passes enclosing state 'g' to reference parameter 'g' of 'rd' (captured reads are read-only; 'rd' only reads it: declare it const G& g) at 11:70\n"},   // workers refuse a getter, warm or not; coroutines
				{R"JAI(class G { int k = 3; int _get_w() { return k * 2; } }
class D : G { int z = 1; }
int rd(G& g) { return g.w; }
int run(G& g) { int s = 0; for (int i = 0; i < 4; ++i) { s = s * 10 + g.w; } return s; }
G g; D d;
string t(function f) { string first; for (int i = 0; i < 4; ++i) { string r; try { r = `${f()}`; } catch (e) { r = `ERR ${e}`; } if (i == 0) { first = r; } else if (r != first) { return `${first}, then ${r}`; } } return first; }
void all() { print(t([]() { return rd(g); }) + " | " + t([]() { return run(d); })); }
all();
@@ class G { int k = 3; int _get_w() { return k * 3; } } all();
@@ class D : G { int z = 1; int w = 5; } all();
@@ class D : G { int z = 1; override int _get_w() { return 8; } } all();
@@ class D : G { int z = 1; private: override int _get_w() { return 8; } } all();
@@ class D : G { int z = 1; } all();
@@ class G { int k = 3; int w = 4; } all();
@@ class G { int k = 3; int w = 4; int _get_w() { return w + 1; } } all();
@@ class G { int k = 3; private: int w = 4; public: int _get_w() { return w + 1; } } all();
@@ class G { int k = 3; private: int _get_w() { return 1; } } all();
@@ class G { int k = 3; int _get_w(int a) { return a; } } all();
@@ class G { int k = 3; int _get_w(int a = 9) { return a; } } all();
@@ class G { int k = 3; int _get_w(const G& o = g) { return o.k; } } all();
@@ class G { int k = 3; static int w = 2; } all();
@@ class G { int k = 3; void _get_w() { ++k; } } all();
@@ class G { int k = 3; string _get_w() { return "s"; } } all();
@@ class G { int k = 3; int w() { return 1; } } all();
@@ class G { int k = 3; int _get_w() { return k; } } all();)JAI",
				 "6 | 6666\n9 | 9999\n9 | 9999\n9 | 8888\n9 | ERR Cannot access private member 'w' of class 'D'\n9 | 9999\n4 | 4444\n5 | 5555\nERR Cannot access private member 'w' of class 'G' | ERR Cannot access private member 'w' of class 'G'\nERR Cannot access private member 'w' of class 'G' | ERR Cannot access private member 'w' of class 'G'\nERR '_get_w' expects 1 argument, got 0 | ERR '_get_w' expects 1 argument, got 0\n9 | 9999\n3 | 3333\nERR G has no member 'w' | ERR D has no member 'w'\nERR Cannot return null from 'rd' (declared -> int) | ERR Invalid operands for + operator\nERR Cannot return string from 'rd' (declared -> int) | ERR cannot apply '+' to 'int' and 'string': stringify it with to_string(x) or `${x}`\nERR 'w' is a method of G; call it with g.w() or bind it with reflect::bind(g, \"w\") | ERR 'w' is a method of D; call it with g.w() or bind it with reflect::bind(g, \"w\")\n7 | 7777\n"},   // reloads
			};
			check_each(cases, [this](const auto& c) { check_forms(c.first, c.second); });
		});

		test("a_raise_inside_a_getter_names_the_getter_in_its_trace", [this]() {
			auto eng = make_engine();
			std::string raised;
			try {
				eng->execute("class E { int n = 0; int _get_w() { if (++n > 3) { throw `no ${n}`; } return n; }\nint _get_deep() { return this.w + 1; } }\nint at(E& e) { return e.deep; }\nvoid go() { E e; for (int i = 0; i < 6; ++i) { at(e); } }\ngo();");
			} catch (const std::exception& e) { raised = e.what(); }
			check_true(raised.starts_with("no 4"), raised);
			const std::string trace = eng->format_stack_trace();
			check_true(trace.find("at _get_w (<script>:1)\n  at _get_deep (<script>:2)\n  at at (<script>:3)\n  at go (<script>:4)\n  at <script> (<script>:5)") != std::string::npos, trace);
		});

		test("a_property_read_compiles_to_the_getters_call", [this]() {
			check_listing(R"(
				class V { float x = 1.0; } class G { int k = 2; V v; int _get_w() { return k * 3; } V& _get_r() { return v; } int own() { return this.w; } } class D : G { int w = 1; }
				class S { int n = 1; private: int p = 1; int _get_q() { return 5; } public: int _get_n() { return n; } void _set_n(int a) { n = a; } int _get_p() { return p; } int inside() { return this.p + this.q; } }
				class W { G g; int go(int i) { return g.w + this.g.w; } }
				float walk(G& g, D& d, W& w, shared_ptr<G> h, array<G>& gs, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { s += g.w + d.w + h.w + gs[0].w + w.g.w + g.r.x; } return s; }
				int kept(S& s, shared_ptr<S> h) { s.n += 2; ++s.n; s.n = 4; return h?.n; }
				G g; D d; W w; S s; array<G> gs = [G()]; walk(g, d, w, make_shared<G>(), gs, 9); w.go(1); g.own(); kept(s, make_shared<S>()); s.inside();
			)", { {"walk", 6}, {"go", 2}, {"own", 1}, {"kept", 0}, {"inside", 2} });
		});
	}
};

} // namespace jai::foundry::tests

using class_operator_tests = jai::foundry::tests::class_operator_tests;
FOUNDRY_REGISTER(class_operator_tests)
