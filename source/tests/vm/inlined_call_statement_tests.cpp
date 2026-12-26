#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// The statement around a call the VM inlines is compiled again over the call's result: every statement the inliner admits comes out whole
class inlined_call_statement_tests : public suite {
public:
	inlined_call_statement_tests() : suite("Inlined Call Statements") {}

	void forge_tests() override {
		test("a_store_whose_target_is_a_call_or_a_conditional_takes_an_inlined_calls_value", [this]() {
			const std::vector<std::pair<std::string, std::string>> cases {
				{ "place(i) = next(2);", "3 5 | 1 2 | 1 2 3 | 0 1.0" },
				{ "place(i) += next(2);", "4 5 | 1 2 | 1 2 3 | 0 1.0" },
				{ "place(i) += i + next(2);", "5 5 | 1 2 | 1 2 3 | 0 1.0" },
				{ "place(i) = -next(1);", "-2 5 | 1 2 | 1 2 3 | 0 1.0" },
				{ "place(i) = place(j) = next(2);", "3 3 | 1 2 | 1 2 3 | 0 1.0" },
				{ "place(xs[next(0)]) = next(7);", "1 5 | 1 2 | 1 8 3 | 0 1.0" },
				{ "(i < 3 ? i : j) = next(4);", "5 5 | 1 2 | 1 2 3 | 0 1.0" },
				{ "(i > 3 ? i : j) += next(4);", "1 10 | 1 2 | 1 2 3 | 0 1.0" },
				{ "pick(a) = twice(b);", "1 5 | 4 2 | 1 2 3 | 0 1.0" },
				{ "pick(a) = V(next(6));", "1 5 | 7 2 | 1 2 3 | 0 1.0" },
				{ "(i < 3 ? a : b) = twice(b);", "1 5 | 4 2 | 1 2 3 | 0 1.0" },
				{ "a.self() = twice(b);", "1 5 | 4 2 | 1 2 3 | 0 1.0" },
				{ "h.count() += next(3);", "1 5 | 1 2 | 1 2 3 | 4 1.0" },
				{ "h.at() = twice(b);", "1 5 | 1 2 | 1 2 3 | 0 4.0" },
			};
			std::string source = R"(
				class V { int x = 0; V(int a) { x = a; } V& self() { return this; } }
				class H { V v = V(1); int k = 0; V& at() { return v; } int& count() { return k; } }
				int next(int k) { return k + 1; } V twice(const V& d) { return V(d.x * 2); } int& place(int& v) { return v; } V& pick(V& v) { return v; }
			)";
			std::string calls, expected;
			for (size_t n = 0; n < cases.size(); ++n) {
				source += "string s" + std::to_string(n) + "() { int i = 1; int j = 5; V a = V(1); V b = V(2); array<int> xs = [1, 2, 3]; H h; " + cases[n].first +
				          " return `${i} ${j} | ${a.x} ${b.x} | ${xs[0]} ${xs[1]} ${xs[2]} | ${h.k} ${h.v.x}.0`; }\n";
				calls += "s += s" + std::to_string(n) + "() + \"\\n\"; ";
				expected += cases[n].second + "\n";
			}
			agrees(source + "string run() { string s = \"\"; " + calls + "return s; }\nrun()", expected);
		});

		test("a_local_callable_around_a_call_that_is_kept_calls_what_it_named", [this]() {
			local_callables_agree("");
		});

		test("a_body_past_the_register_limit_calls_what_its_local_callable_named", [this]() {
			std::string locals;
			for (int n = 0; n < 260; ++n) { locals += "int z" + std::to_string(n) + " = i + " + std::to_string(n) + "; "; }
			local_callables_agree(locals + "if (z0 + z259 == -1) { return -1; } ");
		});

		test("a_field_read_beside_an_inlined_call_over_the_same_local_reads_the_local", [this]() {
			const std::vector<std::string> calls {
				"V a = twice(b); w = a.x;", "w = sum(b, 5);", "w = b.dbl();", "V c = V(7); w = two(b, c) + c.x;", "for (int i = 0; i < 3; ++i) { w += sum(b, i); }",
				"w = sum(b, b.x);", "w = b.x + sum(b, 1) * b.x;", "w = sum(twice(b), 1);" };
			const std::vector<std::string> reads {
				"s = to_string(b.x);", "s = `${b.x}`;", "s = to_string([b.x, 1]);", "s = to_json({\"k\": b.x});", "s = to_string([1, 2, 3][b.x]);", "s = to_string(b.x > 1 ? b.x : 0);",
				"map<string, int> m; m[\"a\"] = b.x; s = to_json(m);", "{ int k = b.x; s = to_string(math::max(k, b.x)); }", "s = to_string(id(b.x));", "s = to_string(sum(b, id(b.x)));",
				"int t = 0; for (int i = 0; i < b.x; ++i) { t += b.x; } s = to_string(t);", "switch (b.x) { case 2: s = \"two\"; break; default: s = \"other\"; }",
				"array<int> q; q.push(b.x); q[0] = q[0] + b.x; s = to_string(q);", "var v = b.x; float f = b.x; s = `${v} ${f}`;", "V c2 = V(b.x); s = to_string(c2.x);", "bump(b.x); s = to_string(b.x);" };
			std::string source = R"(
				class V { int x = 0; V(int a) { x = a; } int dbl() { return x * 2; } }
				V twice(const V& d) { return V(d.x * 2); } int sum(const V& d, int k) { return d.x + k; } int two(const V& d, const V& e) { return d.x * 10 + e.x; }
				int id(int a) { return a; } void bump(int& a) { a = a + 1; }
			)";
			std::string rows;
			size_t n = 0;
			for (const std::string& call : calls) {
				for (const std::string& read : reads) {
					for (const std::string& body : { call + " " + read, read + " " + call }) {
						source += "string f" + std::to_string(n) + "() { V b = V(2); int w = 0; string s = \"\"; " + body + " return `${s} ${w} ${b.x}`; }\n";
						rows += "try { out += f" + std::to_string(n) + "() + \"\\n\"; } catch (e) { out += \"" + std::to_string(n) + " raised \" + e + \"\\n\"; }\n";
						++n;
					}
				}
			}
			source += "string out = \"\";\n" + rows + "out";
			auto oracle = make_default_engine();
			oracle->set_backend(backend_type::interpreter);
			jai::stdlib::register_all(*oracle);
			const std::string expected = oracle->execute(source).to_string();
			check_true(expected.rfind("2 4 2\n2 4 2\n", 0) == 0 && expected.find("raised") == std::string::npos, "the interpreter runs every shape: " + expected.substr(0, 200));
			agrees(source, expected);
		});

		test("this_goes_to_a_handle_parameter_beside_an_inlined_call", [this]() {
			agrees(R"(
				string log = "";
				int next(int k) { return k + 1; }
				class O { int k = 5; array<shared_ptr<O>> all; void first() { give(next(1), this); } void last() { put(this, next(2)); } void both() { all.push(this); k = next(k) + all.size(); } }
				void give(int k, shared_ptr<O> o) { log += `give ${k} ${o.k}; `; }
				void put(shared_ptr<O> o, int k) { log += `put ${k} ${o.k}; `; }
				shared_ptr<O> o = make_shared<O>(); o.first(); o.last(); o.both(); int kept = o.k; o.all.clear();
				O plain; try { plain.first(); } catch (e) { log += `${e}; `; } try { plain.last(); } catch (e) { log += `${e}; `; }
				`${log}${kept}`)",
				"give 2 5; put 3 5; 'this' becomes a handle only on an object reached through a shared_ptr, and this one is a class value; "
				"'this' becomes a handle only on an object reached through a shared_ptr, and this one is a class value; 7");
		});
	}

private:
	// each statement in a body of its own, behind a_ahead
	void local_callables_agree(const std::string& a_ahead) {
		const std::vector<std::pair<std::string, std::string>> cases {
			{ "var h = (int x) => x * 2; int n = 0; n += h(big(add(i, 1), 2)); return n;", "144" },
			{ "var h = (int x) => x * 2; array<int> xs = [4]; int n = 1; n += h(mix(xs, add(i, 1))); return n;", "815" },
			{ "var h = (int x) => x * 2; O o; int n = 1; n += o.m(h(big(add(i, 1), 2))); return n;", "148" },
			{ "var h = (int x) => x * 2; var g = (var xs, int x) => xs.size() + x; array<int> xs = [4, 5]; int n = 1; n += h(g(xs, add(i, 1))); return n;", "19" },
			{ "var h = (int x) => x * 2; var g = (int x, int y) => x * 3 + y; int n = 1; n += h(g(big(add(i, 1), 2), big(i, add(i, 4)))); return n;", "573" },
			{ "var h = (int x) => x * 2; int n = 0; for (int k = 0; k < 3; ++k) { n += h(big(add(k, 1), 2)); } return n;", "132" },
			{ "var h = (int x) => x * 2; int n = 0; for (int k = 0; k < 3; ++k) { n += h(add(add(k, 1), 2)); } return n;", "24" },
			{ "var h = (int x) => x * 2; array<int> xs = [4]; int n = 0; for (int k = 0; k < 3; ++k) { n += h(mix(xs, add(add(k, 1), 2))); } return n;", "2424" },
			{ "var h = (int x) => x * 2; return h(h(big(add(i, 1), 2)));", "288" },
			{ "var h = (int x) => x * 2; array<int> xs = [4]; xs.push(h(mix(xs, add(i, 1)))); return xs[1];", "814" },
			{ "var h = (int x) => x * 2; return int(math::max(h(big(add(i, 1), 2)), 5));", "144" },
			{ "var h = (int x) => x * 2; O o; return h(o.two(big(i, 2), add(i, 1)));", "386" },
		};
		std::string source = R"(
			int add(int a, int b) { return a + b; } int big(int a, int b) { try { return a * 10 + b; } catch (e) { return -1; } }
			int mix(array<int>& xs, int b) { try { return xs[0] * 100 + b; } catch (e) { return -1; } }
			class O { int k = 3; int m(int a) { try { return a + k; } catch (e) { return -1; } } int two(int a, int b) { try { return a * k + b; } catch (e) { return -2; } } }
		)";
		std::string calls, expected;
		for (size_t n = 0; n < cases.size(); ++n) {
			source += "int s" + std::to_string(n) + "(int i) { " + a_ahead + cases[n].first + " }\n";
			calls += "try { s += to_string(s" + std::to_string(n) + "(6)) + \"\\n\"; } catch (e) { s += e + \"\\n\"; } ";
			expected += cases[n].second + "\n";
		}
		agrees(source + "string run() { string s = \"\"; " + calls + "return s; }\nrun()", expected);
	}

	void agrees(const std::string& a_source, const std::string& a_expected) {
		for (const char* way : { "the interpreter", "the vm", "the vm's reference mode", "register form" }) {
			const std::string on = way;
			auto e = make_default_engine();
			e->set_backend(on == "the interpreter" ? backend_type::interpreter : backend_type::vm);
			if (on == "the vm's reference mode") { e->vm_reference_mode(true); }
			jai::detail::engine_access::register_vm(*e, on == "register form");
			jai::stdlib::register_all(*e);
			check_eq(a_expected, e->execute(a_source).to_string(), on);
		}
	}
};
}
using inlined_call_statement_tests = jai::foundry::tests::inlined_call_statement_tests;
FOUNDRY_REGISTER(inlined_call_statement_tests)
