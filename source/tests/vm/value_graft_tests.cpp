// A call whose callee returns a value class by value through its planned constructor (an operator, a method or a free function) grafts at its
// site in the VM: the body fills the result's cells, a declaration of an inline local takes them, any other consumer takes their object.
// Every program prints the same text on every backend, with inline locals and without; the VM's counts show the grafts ran.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>

namespace jai::foundry::tests {

class value_graft_tests : public suite {
public:
	value_graft_tests() : suite("Value Grafts") {}

	static constexpr const char* k_vec3 = R"(
		class Vec3 {
			float x = 0.0;
			float y = 0.0;
			float z = 0.0;
			Vec3() {}
			Vec3(float a_x, float a_y, float a_z) { x = a_x; y = a_y; z = a_z; }
			Vec3 operator-(const Vec3& o) { return Vec3(x - o.x, y - o.y, z - o.z); }
			Vec3 operator+(const Vec3& o) { return Vec3(x + o.x, y + o.y, z + o.z); }
			Vec3 operator*(float k) { return Vec3(x * k, y * k, z * k); }
			Vec3 sub(const Vec3& o) { return Vec3(x - o.x, y - o.y, z - o.z); }
			Vec3 subv(Vec3 o) { return Vec3(x - o.x, y - o.y, z - o.z); }
			Vec3 subthis(const Vec3& o) { return Vec3(this.x - o.x, this.y - o.y, this.z - o.z); }
			float dot(const Vec3& o) { return x * o.x + y * o.y + z * o.z; }
			Vec3 normalized() { float s = 1.0 / math::sqrt(x * x + y * y + z * z); return Vec3(x * s, y * s, z * s); }
			string text() { return `(${x}, ${y}, ${z})`; }
		}
		Vec3 vsub(const Vec3& a, const Vec3& b) { return Vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
		Vec3 vsubv(Vec3 a, Vec3 b) { return Vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
	)";

	static std::string run(const std::string& a_program, const std::function<void(engine&)>& a_setup = {}, bool a_registers = true) {
		auto out = std::make_shared<std::ostringstream>();
		auto eng = make_engine();
		if (!a_registers) { detail::engine_access::register_vm(*eng, false); }
		jai::stdlib::register_all(*eng);
		eng->set_output_stream(out);
		if (a_setup) { a_setup(*eng); }
		try {
			eng->execute(a_program);
		} catch (const std::exception& e) {
			*out << "raised: " << e.what() << "\n";
		}
		return out->str();
	}

	// the program prints a_expected in registers and in the general form
	void check_forms(const std::string& a_program, const std::string& a_expected, const std::function<void(engine&)>& a_setup = {}) {
		check_eq(a_expected, run(a_program, a_setup), "registers");
		check_eq(a_expected, run(a_program, a_setup, false), "general form");
	}

	void forge_tests() override {
		// the operator, the method, the free function, their by-value forms, `this.x`, a chain, a store, a field store, a method on the result,
		// a receiver read through a range-for reference's field, a bare field's receiver, a temporary's normalized() and a method on a reference
		// parameter inside an operator's argument
		test("every_spelling_of_one_value_operation_grafts_and_gives_the_calls_answer", [this]() {
			check_forms(std::string(k_vec3) + R"(
				class Hold { Vec3 v; }
				class Ball { Vec3 center = Vec3(1.0, 1.0, 1.0); float r = 0.5; }
				class Scene {
					Vec3 light = Vec3(-3.0, 5.0, -2.0);
					array<Ball> balls;
					float walk(const Vec3& origin) {
						float total = 0.0;
						for (Ball& ball : balls) {
							Vec3 offset = origin - ball.center;
							total += offset.dot(offset);
							Vec3 toward = light - ball.center;
							total += toward.x;
							Hold h;
							h.v = (offset - ball.center).normalized();
							total += h.v.y;
							Vec3 bounce = origin - ball.center * (2.0 * origin.dot(ball.center));
							total += bounce.z;
						}
						return total;
					}
				}
				function run() {
					Vec3 a = Vec3(1.0, 2.0, 3.0);
					Vec3 b = Vec3(0.5, 0.25, 0.125);
					Hold h;
					Vec3 r;
					float s = 0.0;
					for (int i = 0; i < 4; ++i) {
						Vec3 p = a - b; s += p.x;
						Vec3 q = a.sub(b); s += q.y;
						Vec3 u = vsub(a, b); s += u.z;
						Vec3 w = a.subv(b); s += w.x;
						Vec3 t = vsubv(a, b); s += t.y;
						Vec3 c = a + b * 2.0; s += c.z;
						r = a - b; s += r.x;
						h.v = a - b; s += h.v.y;
						s += (a - b).dot(b);
						Vec3 m = a.subthis(b); s += m.z;
					}
					Scene sc;
					sc.balls.push(Ball());
					sc.balls.push(Ball());
					s += sc.walk(a);
					print(s);
					print(r.text() + " " + h.v.text());
				}
				run();
			)", "51.1875\n(0.5, 1.75, 2.875) (0.5, 1.75, 2.875)\n");
		});

		// a method on a reference parameter: one that reads grafts over the referent, one that writes the referent stays the call and the
		// caller's object sees every write
		test("a_reference_parameters_reading_method_grafts_and_its_writing_method_writes_the_callers_object", [this]() {
			check_forms(std::string(k_vec3) + R"(
				class Rng {
					int state = 7;
					int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; }
				}
				float pull(const Vec3& d, const Vec3& n) { float s = 0.0; for (int i = 0; i < 3; ++i) { Vec3 v = d - n * d.dot(n); s += v.z; } return s; }
				int roll(Rng& rng) { int s = 0; for (int i = 0; i < 3; ++i) { s += rng.next() % 100; } return s; }
				Rng r;
				print(pull(Vec3(1.0, 2.0, 3.0), Vec3(0.0, 0.0, 1.0)));
				print(roll(r));
				print(r.state);
			)", "0.0\n138\n712265938\n");
		});

		// a local a graft reads only through its fields, as a receiver and as a const T& argument, stays in cells with no view; one a call
		// that does not graft takes keeps its view
		test("a_local_grafts_read_through_its_fields_needs_no_view", [this]() {
			const std::string program = std::string(k_vec3) + R"(
				float keep(const Vec3& v) { print(v.text()); return v.x; }
				function run() {
					Vec3 a = Vec3(1.0, 2.0, 3.0);
					Vec3 b = Vec3(0.5, 0.25, 0.125);
					float s = 0.0;
					for (int i = 0; i < 4; ++i) {
						Vec3 o = a - b;
						s += o.dot(o) + b.dot(o);
						Vec3 n = (o * 2.0).normalized();
						s += n.dot(o);
					}
					Vec3 kept = a - b;
					s += kept.dot(a) + keep(kept);
					print(s);
				}
				run();
			)";
			const std::string cells = run(program);
			const std::string boxed = run(program, {}, false);
			check_eq(boxed, cells);
			check_eq(std::string("(0.5, 1.75, 2.875)\n"), cells.substr(0, cells.find('\n') + 1));
		});

		// a value that is no number in a field: the cells carry it as the object's fields would
		test("a_nan_or_an_infinity_rides_the_cells_as_the_objects_fields", [this]() {
			check_forms(std::string(k_vec3) + R"(
				function run() {
					Vec3 a = Vec3(1.0 / 0.0, 0.0 / 0.0, -1.0 / 0.0);
					Vec3 b = Vec3(1.0, 2.0, 3.0);
					for (int i = 0; i < 2; ++i) { Vec3 d = a - b; print(d.text()); Vec3 e = b * (0.0 / 0.0); print(e.x == e.x); }
				}
				run();
			)", "(inf, nan, -inf)\nfalse\n(inf, nan, -inf)\nfalse\n");
		});

		// a raise inside the grafted body (an int field's overflow): the call's text, at the body's line
		test("a_raise_inside_a_grafted_body_is_the_calls_raise", [this]() {
			check_forms(R"(
				class IV {
					int x = 0;
					IV(int a_x) { x = a_x; }
					IV operator*(int k) { return IV(x * k); }
				}
				function run() {
					IV a = IV(4611686018427387904);
					IV b = IV(3);
					for (int i = 0; i < 2; ++i) { IV c = b * 2; int v = c.x; print(v); }
					IV d = a * 4;
					print(d.x);
				}
				run();
			)", run(R"(
				class IV {
					int x = 0;
					IV(int a_x) { x = a_x; }
					IV operator*(int k) { return IV(x * k); }
				}
				function run() {
					IV a = IV(4611686018427387904);
					IV b = IV(3);
					for (int i = 0; i < 2; ++i) { IV c = b * 2; int v = c.x; print(v); }
					IV d = a * 4;
					print(d.x);
				}
				run();
			)", {}, false));
		});

		// a reload that redefines the operator between runs: the site's guard sends the call to the new body
		test("a_reload_that_redefines_the_operator_runs_the_new_body_at_a_grafted_site", [this]() {
			check_forms(std::string(k_vec3) + R"(
				function twice() {
					Vec3 a = Vec3(1.0, 1.0, 1.0);
					Vec3 b = Vec3(0.5, 0.5, 0.5);
					string out = "";
					for (int i = 0; i < 2; ++i) { Vec3 d = a - b; out += d.text() + " "; }
					return out;
				}
				print(twice());
				redefine();
				print(twice());
			)", "(0.5, 0.5, 0.5) (0.5, 0.5, 0.5) \n[0.5, 0.5, 0.5] [0.5, 0.5, 0.5] \n", [](engine& a_engine) {
				engine* raw = &a_engine;
				a_engine.add_function("redefine", [raw]() {
					raw->execute(R"(class Vec3 {
						float x = 0.0;
						float y = 0.0;
						float z = 0.0;
						Vec3(float a_x, float a_y, float a_z) { x = a_x; y = a_y; z = a_z; }
						Vec3 operator-(const Vec3& o) { Vec3 r = Vec3(x - o.x, y - o.y, z - o.z); return r; }
						string text() { return `[${x}, ${y}, ${z}]`; }
					})");
				});
			});
		});

		// a host operator registered between runs: the site's guard leaves the operation to the general path, which asks the table first
		test("a_host_operator_registered_between_runs_takes_the_site_to_the_general_operation", [this]() {
			struct thing { script_int n = 0; };
			check_forms(std::string(k_vec3) + R"(
				function diff() {
					Vec3 a = Vec3(3.0, 2.0, 1.0);
					Vec3 b = Vec3(1.0, 1.0, 1.0);
					string out = "";
					for (int i = 0; i < 2; ++i) { Vec3 d = a - b; out += d.text() + " "; }
					return out;
				}
				print(diff());
				register_host_operator();
				print(diff());
				Thing t; t.n = 4;
				print(t - 3);
			)", "(2.0, 1.0, 0.0) (2.0, 1.0, 0.0) \n(2.0, 1.0, 0.0) (2.0, 1.0, 0.0) \n397\n", [](engine& a_engine) {
				engine* raw = &a_engine;
				dynamic_binder<thing>(a_engine, "Thing").constructor<>().property("n", &thing::n).build();
				a_engine.add_function("register_host_operator", [raw]() { raw->add_function("-", [](const thing& a, script_int b) { return a.n * 100 - b; }); });
			});
		});

		// a host operator registered between runs sends each operator of a chain to its general operation, while the method beside it stays
		// grafted: an operator's fallback takes the method's result as its object, and the method takes the operator's fallback's object
		test("a_chain_whose_one_link_falls_back_takes_the_other_links_result_as_an_object", [this]() {
			struct thing { script_int n = 0; };
			check_forms(std::string(k_vec3) + R"(
				function chain() {
					Vec3 a = Vec3(3.0, 2.0, 1.0);
					Vec3 b = Vec3(1.0, 1.0, 1.0);
					string out = "";
					for (int i = 0; i < 2; ++i) {
						Vec3 d = a + b.sub(a);
						Vec3 e = a.sub(b * 2.0);
						out += d.text() + " " + e.text() + " ";
					}
					return out;
				}
				print(chain());
				register_host_operator();
				print(chain());
			)", "(1.0, 1.0, 1.0) (1.0, 0.0, -1.0) (1.0, 1.0, 1.0) (1.0, 0.0, -1.0) \n(1.0, 1.0, 1.0) (1.0, 0.0, -1.0) (1.0, 1.0, 1.0) (1.0, 0.0, -1.0) \n", [](engine& a_engine) {
				engine* raw = &a_engine;
				dynamic_binder<thing>(a_engine, "Thing").constructor<>().property("n", &thing::n).build();
				a_engine.add_function("register_host_operator", [raw]() { raw->add_function("+", [](const thing& a, script_int b) { return a.n + b; }); });
			});
		});

		// a class with a destructor or a copy constructor is no value class: its operators run on frames, their temporaries made and destroyed
		test("a_class_with_a_destructor_or_a_copy_constructor_keeps_its_calls", [this]() {
			const std::string program = R"(
				int made = 0;
				class Counted {
					float x = 0.0;
					Counted(float a_x) { x = a_x; }
					Counted(const Counted& o) { x = o.x; made += 1; }
					Counted operator-(const Counted& o) { return Counted(x - o.x); }
				}
				class Noisy {
					float x = 0.0;
					Noisy(float a_x) { x = a_x; }
					~Noisy() { made += 100; }
					Noisy operator-(const Noisy& o) { return Noisy(x - o.x); }
				}
				function run() {
					Counted a = Counted(3.0);
					Counted b = Counted(1.0);
					Noisy c = Noisy(5.0);
					Noisy d = Noisy(2.0);
					for (int i = 0; i < 2; ++i) { Counted e = a - b; Noisy f = c - d; print(e.x + f.x); }
				}
				run();
				print(made);
			)";
			const std::string cells = run(program);
			check_eq(run(program, {}, false), cells);
		});

		// reflect::instances from a call that takes the result: the temporary is the object the call made, listed where it is
		test("a_result_a_call_takes_is_the_object_reflect_lists", [this]() {
			check_forms(std::string(k_vec3) + R"(
				function seen() {
					string s = "";
					for (var v : reflect::instances("Vec3")) { s += v.text() + " "; }
					return s;
				}
				float probe(const Vec3& v, int unused = 0) { print(seen()); return v.x; }
				function run() {
					Vec3 a = Vec3(3.0, 2.0, 1.0);
					Vec3 b = Vec3(1.0, 1.0, 1.0);
					float k = 0.0;
					for (int i = 0; i < 2; ++i) { k += probe(a - b); }
					print(k);
				}
				run();
			)", "(2.0, 1.0, 0.0) (3.0, 2.0, 1.0) (1.0, 1.0, 1.0) \n(2.0, 1.0, 0.0) (3.0, 2.0, 1.0) (1.0, 1.0, 1.0) \n4.0\n");
		});
	}
};

} // namespace jai::foundry::tests

using value_graft_tests = jai::foundry::tests::value_graft_tests;
FOUNDRY_REGISTER(value_graft_tests)
