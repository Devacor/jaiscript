#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A function called from a method is no part of the method's class: a bare name in it never reads, writes or calls a member of
// the caller's class, and it reaches a private member no more than any other code outside the class. Each program runs its
// function and its caller both with and without a try, the two forms of frame a backend keeps.
class free_function_scope_tests : public suite {
public:
	free_function_scope_tests() : suite("Free Function Scope") {}

	void expect_result(const std::string& a_program, const std::string& a_expected) {
		for (int variant = 0; variant < 2; ++variant) {
			auto eng = make_engine();
			jai::stdlib::register_all(eng);
			if (variant == 1) {
				eng->type_proofs(false);
			}
			std::string got;
			try {
				got = eng->execute(a_program).as_string();
			} catch (const std::exception& e) {
				got = std::string("threw: ") + e.what();
			}
			check_eq(a_expected, got, variant == 0 ? "default engine" : "proofs off");
		}
	}

	void forge_tests() override {
		test("a_bare_name_reads_the_program_scope_variable_over_the_callers_field", [this]() {
			expect_result(R"(
				int x = 5;
				function plain_read() -> int { return x; }
				function try_read() -> int { try { return x; } catch (e) { return -1; } }
				class Base { public: int x = 9; }
				class Field { public: int x = 9;
					int a() { return plain_read(); }
					int b() { return try_read(); }
					int c() { try { return plain_read(); } catch (e) { return -2; } }
					int d() { try { return try_read(); } catch (e) { return -2; } }
				}
				class Derived : Base { public:
					int a() { return plain_read(); }
					int b() { return try_read(); }
					int c() { try { return plain_read(); } catch (e) { return -2; } }
					int d() { try { return try_read(); } catch (e) { return -2; } }
				}
				class Stat { public: static int x = 9;
					int a() { return plain_read(); }
					int b() { return try_read(); }
					int c() { try { return plain_read(); } catch (e) { return -2; } }
					int d() { try { return try_read(); } catch (e) { return -2; } }
					static int e() { return plain_read(); }
					static int f() { try { return try_read(); } catch (e) { return -2; } }
				}
				function row(var o) -> string { return to_string(o.a()) + to_string(o.b()) + to_string(o.c()) + to_string(o.d()); }
				row(Field()) + " " + row(Derived()) + " " + row(Stat()) + " " + to_string(Stat::e()) + to_string(Stat::f());
			)", "5555 5555 5555 55");
		});

		test("a_bare_name_writes_the_program_scope_variable_never_the_callers_field", [this]() {
			expect_result(R"(
				int x = 5;
				function plain_write() { x = x + 1; }
				function try_write() { try { x += 10; x++; } catch (e) { x = -1; } }
				class Field { public: int x = 900;
					int a() { plain_write(); return x; }
					int b() { try { try_write(); } catch (e) { return -2; } return x; }
				}
				Field f = Field();
				to_string(f.a()) + " " + to_string(f.b()) + " " + to_string(x);
			)", "900 900 17");
		});

		test("a_bare_call_reaches_the_program_scope_function_over_the_callers_method", [this]() {
			expect_result(R"(
				function who() -> string { return "function"; }
				function plain_call() -> string { return who(); }
				function try_call() -> string { try { return who(); } catch (e) { return "caught"; } }
				class Named { public:
					string who() { return "method"; }
					string a() { return plain_call(); }
					string b() { try { return try_call(); } catch (e) { return "caught"; } }
				}
				Named n = Named();
				n.a() + " " + n.b();
			)", "function function");
		});

		test("a_lambda_made_in_the_function_reads_the_program_scope_variable", [this]() {
			expect_result(R"(
				int x = 5;
				function plain_lambda() -> int { auto l = []() { return x; }; return l(); }
				function try_lambda() -> int { try { int k = 1; auto l = [k]() { return x * k; }; return l(); } catch (e) { return -1; } }
				class Field { public: int x = 9;
					int a() { return plain_lambda(); }
					int b() { try { return try_lambda(); } catch (e) { return -2; } }
				}
				Field f = Field();
				to_string(f.a()) + to_string(f.b());
			)", "55");
		});

		test("the_program_scope_variable_is_read_through_a_helper_a_lambda_and_a_coroutine_of_the_class", [this]() {
			expect_result(R"(
				int x = 5;
				function try_read() -> int { try { return x; } catch (e) { return -1; } }
				function helper() -> int { try { return try_read(); } catch (e) { return -1; } }
				class Field { public: int x = 9;
					int through_helper() { try { return helper(); } catch (e) { return -2; } }
					int through_lambda() { try { auto l = []() { return try_read(); }; return l(); } catch (e) { return -2; } }
					int through_this_lambda() { try { auto l = [this]() { return try_read() + x * 0; }; return l(); } catch (e) { return -2; } }
					coroutine int steps() { try { yield try_read(); yield x; } catch (e) { yield -2; } }
					int through_coroutine() { var c = steps(); return c.next() * 10 + c.next(); }
				}
				Field f = Field();
				to_string(f.through_helper()) + to_string(f.through_lambda()) + to_string(f.through_this_lambda()) + " " + to_string(f.through_coroutine());
			)", "555 59");
		});

		test("a_function_a_builtin_calls_back_or_a_variable_holds_reads_the_program_scope_variable", [this]() {
			expect_result(R"(
				int x = 5;
				function try_item(int v) -> int { try { return x * 10 + v; } catch (e) { return -1; } }
				class Field { public: int x = 9;
					string mapped() { try { array<int> xs = [1, 2]; array<int> ys = array::map(xs, try_item); return to_string(ys[0]) + to_string(ys[1]); } catch (e) { return "caught"; } }
					int held() { try { var f = try_item; return f(3); } catch (e) { return -2; } }
				}
				Field f = Field();
				f.mapped() + to_string(f.held());
			)", "515253");
		});

		// the load types the name as the call reads it: the program's, though the class declares a member of the name and another type
		test("the_load_types_a_bare_name_of_a_function_declared_in_a_method_as_the_members", [this]() {
			// a function declared in a method holds the method's object, as a [this] lambda does: its bare names are the members first
			expect_result(R"(
				int x = 5;
				function who() -> int { return 1; }
				class Field { public: string x = "nine";
					string who() { return "method"; }
					string own() { return x + who(); }
					string reads() { function inner() -> string { return x + "!"; } return inner(); }
					string calls() { function inner() -> string { return who() + "?"; } return inner(); }
					int writes() { function inner() { x = x + "+"; x += "-"; } inner(); return ::x; }
					string through_a_lambda() { function inner() -> string { auto l = [this]() { return x + x; }; return l(); } return inner(); }
					string in_a_try() { try { function inner() -> string { try { return x + who(); } catch (e) { return "caught"; } } return inner(); } catch (e) { return "outer"; } }
				}
				Field f = Field();
				f.own() + " " + f.reads() + " " + f.calls() + " " + f.through_a_lambda() + " " + f.in_a_try() + " " + to_string(f.writes()) + " " + f.x;
			)", "ninemethod nine! method? ninenine ninemethod 5 nine+-");
		});

		test("a_function_declared_in_a_method_finds_the_members_of_the_class_it_runs_for", [this]() {
			// a derived class's member takes a bare name of it ahead of the program's, whichever receiver comes first
			const std::string classes = R"(
				int count = 5; array<int> held = [1]; int free() { return 1; } int twice(int x) { return x * 2; }
				class Base { public:
					int call() { int inner() { return free(); } return inner(); }
					int nested() { int inner() { int deeper() { return free() + twice(3); } return deeper(); } return inner(); }
					int read() { int inner() { return count + held.size(); } return inner(); }
					int loop() { int inner() { int s = 0; for (int i = 0; i < 4; ++i) { s += twice(i) + free(); } return s; } return inner(); }
				}
				class Derived : Base { public: int count = 50; array<int> held = [7, 7, 7]; int free() { return 2; } int twice(int x) { return x * 20; } }
				string row(Base& o) { return `${o.call()} ${o.nested()} ${o.read()} ${o.loop()}, `; }
				Base b; Derived d;
			)";
			expect_result(classes + "row(b) + row(d) + row(b) + row(d)", "1 7 6 16, 2 62 53 128, 1 7 6 16, 2 62 53 128, ");
			expect_result(classes + "row(d) + row(b) + row(d) + row(b)", "2 62 53 128, 1 7 6 16, 2 62 53 128, 1 7 6 16, ");
		});

		test("a_named_function_declared_in_a_method_body_sees_the_members", [this]() {
			expect_result(R"(
				int x = 5;
				class Field { public: int x = 9;
					int a() { function inner() -> int { return x; } return inner(); }
					int b() { try { function inner() -> int { try { return x; } catch (e) { return -1; } } return inner(); } catch (e) { return -2; } }
				}
				Field f = Field();
				to_string(f.a()) + to_string(f.b());
			)", "99");
		});
	}
};

}

using free_function_scope_tests = jai::foundry::tests::free_function_scope_tests;
FOUNDRY_REGISTER(free_function_scope_tests)
