#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/vm/disassembler.hpp>
#include <jaiscript/vm/reg_chunk.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// A function of more variables than an instruction names: the first of them stand below its registers, and it answers as any other
class register_far_slot_tests : public suite {
public:
	register_far_slot_tests() : suite("Register Far Slots") {}

	void forge_tests() override {
		test("numbers_and_bools_are_read_stored_and_stepped", [this]() {
			agree("of", R"(
				string of(int n, float f, bool b) {
					int a = n; float x = f; bool on = b; int big = 9223372036854775807; int count = 0; string s = "";
					@pad@
					for (int i = 0; i < 5; ++i) {
						a += i; a -= 1; a *= 2; x += i; x -= 0.5; x *= 2; x /= 3; x = x + a; s += `${x} `; x = i; x += f; on = !on; if (on) { s += "on "; } on = a > 7;
						int old = a++; int next = ++a; int low = a--; int down = --a;
						if (on) { count += old + next * 2 + low * 3 + down; }
						s += `${a} ${x} ${on} ${count} ${(a += 3)} ${(x *= 2)};`;
						a = a % 1000; a = a & 255; a = a | 1; a = a ^ 5; a <<= 1; a >>= 1; a %= 97; x = -x; a = -a;
					}
					try { big += 1; } catch (e) { s += e; } s += `${big}`;
					try { ++big; } catch (e) { s += e; } s += `${big}`;
					try { int kept = big++; s += `${kept}`; } catch (e) { s += e; } s += `${big}`;
					try { big *= 2; } catch (e) { s += e; }
					try { count /= 0; } catch (e) { s += e; } s += `${count}`;
					return s + `${big} ${a} ${x} ${n} ${f} ${b} ${@sum@}`;
				}
				of(7, 2.5, true) + of(-3, 0.25, false);
			)");
		});

		test("a_variable_of_any_type_reads_and_changes_as_ever", [this]() {
			agree("of", R"(
				enum Shade { dark, pale = 4 }
				class P { int v = 0; P(int a) { v = a; } P(const P& o) { v = o.v + 100; } ~P() { gone += `~${v} `; } }
				string gone = "";
				string of(string t, P p, shared_ptr<P> h, var any, char c, Shade e, const string& k, array<int> xs, map<string, int> m) {
					string s = t; P own = p; shared_ptr<P> held = h; var v = any; char d = c; Shade shade = e; array<int> ys = xs; map<string, int> table = m; auto pair = [1, 2];
					@pad@
					for (int i = 0; i < 4; ++i) {
						s += "x"; s = s + d; own.v += i; own = P(i); held = make_shared<P>(i * 10); held.v += 1; v = i % 2 == 0 ? s : i; d = 'q'; shade = Shade.pale;
						ys[i % 2] += i; ys.push(i); table[`k${i}`] = i; table["k0"] += 5; pair[0] = ys.size();
						{ P inner = P(1000 + i); shared_ptr<P> also = held; s += `${inner.v} ${also.use_count()} `; }
						s += `${own.v} ${held.v} ${v} ${d} ${shade == Shade.pale} ${ys} ${table} ${pair} ${t} ${k} ${p.v} ${h.v};`;
					}
					return s + ` ${@sum@}`;
				}
				string run() { P given = P(1); return of("ab", given, make_shared<P>(2), 3, 'c', Shade.dark, "key", [1, 2], {"a": 1}); }
				run() + gone;
			)");
		});

		test("a_reference_a_closure_and_a_reference_parameter_share_the_variable", [this]() {
			agree("of", R"(
				void bump(int& n, float& f, bool& b, string& s) { n += 1; f += 0.5; b = !b; s += "!"; }
				void put(array<int>& a, var& v) { a.push(a.size()); v = a.size(); }
				string of(int& out, const int& seen, string& text) {
					int n = 1; float f = 1; bool b = false; string s = "s"; array<int> a = [1]; var v = 0; int late = 5; int alone = 3;
					@pad@
					int& r = n; auto by_ref = [&n, &late]() { n += 10; late *= 2; return n; }; auto by_value = [n, alone]() { return n + alone; };
					string log = "";
					for (int i = 0; i < 4; ++i) {
						bump(n, f, b, s); put(a, v); r += 2; log += `${by_ref()} ${by_value()} `;
						n = n + 1; n += 1; ++n; late = late + n; f = f * 2; b = b || i == 2; alone += i; out += n; text += s;
						int& inner = alone; inner += 1; bump(alone, f, b, text);
						if (late > 100) { late -= 90; }
						log += `${n} ${f} ${b} ${s} ${a} ${v} ${late} ${alone} ${r} ${out} ${seen} ${text}; `;
					}
					return log + `${@sum@}`;
				}
				string run() { int o = 1; string t = "t"; string first = of(o, o, t); return first + of(o, 5, t) + `${o} ${t}`; }
				run();
			)");
		});

		test("loops_switches_and_handlers_keep_their_variables", [this]() {
			agree("of", R"(
				enum Way { left, right }
				string of(int kind, string word, Way way) {
					string s = ""; int total = 0; array<int> xs = [3, 1, 2]; map<string, int> m = {"a": 1, "b": 2}; int what = kind;
					@pad@
					for (int x : xs) { total += x; } for (int& x : xs) { x *= 2; total += x; } for (auto [k, v] : m) { s += k; total += v; } for (auto x : xs) { s += `${x}`; }
					auto [one, two] = [10, 20]; total += one * two;
					for (int i = 0; i < 6; ++i) {
						switch (what) { case 0: total += 1; break; case 1: total += 10; case 2: total += 100; break; default: total -= 1; }
						switch (word) { case "a": s += "A"; break; case "b": s += "B"; break; default: s += "-"; }
						switch (way) { case Way.left: s += "l"; break; case Way.right: s += "r"; }
						what = (what + 1) % 4; if (i == 3) { word = "b"; continue; } way = i % 2 == 0 ? Way.left : Way.right;
						try { if (i == 2) { throw `at ${i}`; } if (i == 4) { int z = 0; total += 1 / z; } total += xs[i]; } catch (string e) { s += e; } catch (e) { s += e; } total += 1000;
						while (total > 5000) { total -= 999; }
					}
					return s + `${total} ${xs} ${what} ${@sum@}`;
				}
				of(0, "a", Way.left) + of(3, "z", Way.right);
			)");
		});

		test("a_coroutine_a_recursion_and_a_throw_keep_each_frames_own", [this]() {
			agree("deep", R"(
				class D { string n = ""; D(string a) { n = a; } ~D() { log += `~${n} `; } }
				string log = "";
				coroutine int steps(int from, string tag) {
					int a = from; float f = 0.5; string s = tag; D d = D(tag);
					@pad@
					for (int i = 0; i < 4; ++i) { a += i; f *= 2; s += `${i}`; int got = 0; try { yield a; a += 100; got = i; yield int(f) + s.size(); } catch (e) { s += e; } a += got; }
					log += `${a} ${f} ${s} ${@sum@}`;
				}
				int deep(int d, int k) {
					int here = d * 10 + k; D held = D(`d${d}`); string mine = `m${d}`;
					@pad@
					if (d == 0) { if (k == 1) { throw "bottom"; } return here; }
					int below = deep(d - 1, k); log += `${mine} `;
					return below + here + @sum@;
				}
				int tail(int n, int sum) { int a = n; int b = sum; @pad@ if (a == 0) { return b; } return tail(a - 1, b + a); }
				string run() {
					auto c = steps(5, "one"); auto also = steps(50, "two"); int got = 0; string r = "";
					while (c.advance(got)) { r += `${got} `; if (also.advance(got)) { r += `${got} `; } }
					r += `${deep(3, 0)} `; try { r += `${deep(3, 1)} `; } catch (string e) { r += e; } r += `${tail(50, 0)}`; return r;
				}
				run() + log;
			)");
		});

		test("a_method_a_constructor_and_a_getter_with_many_variables", [this]() {
			agree("run", R"(
				class K {
					int f = 2; array<int> xs = [1, 2, 3]; string name = "k";
					K(int a, int b) { int x = a; int y = b; @pad@ f = x + y; xs.push(x); }
					int _get_value() { int g = f; @pad@ g += 1; return g; } void _set_value(int v) { int before = f; @pad@ f = v + before; }
					int sum(int from) { int t = from; int at = 0; @pad@ while (at < xs.size()) { t += xs[at] + f; f += 1; at += 1; name += `${at}`; } return t + f; }
					K operator+(const K& o) { int mine = f; int theirs = o.f; @pad@ return K(mine, theirs); }
				}
				string run() {
					K k = K(1, 2); int at = 0; int seen = 0; string s = "";
					@pad@
					for (int i = 0; i < 5; ++i) { seen += k.sum(i) + k.xs[at]; at = (at + 1) % 3; k.value = i; seen += k.value; k.f -= 100; k = k + K(i, at); s += `${seen} ${k.f} ${k.xs} ${k.name}; `; }
					return s + `${@sum@}`;
				}
				run();
			)");
		});

		// what a call runs may bind a reference to one of the caller's variables, and the caller leaves its registers within the call
		test("a_call_that_takes_its_callers_registers_finds_them_where_they_stood", [this]() {
			const std::string classes = R"(
				string log = "";
				class C { float g = 0.5; C() {} C(float a) { g = a; } }
				class S {
					var any = 9; float sum = 0.0;
					bool operator<(const C& o) { any = o.g; return sum < o.g; }
					float operator+(const C& o) { any = o.g; return o.g * 2; }
					S& operator+=(C& o) { any = o.g; sum += o.g; o.g += 1; return this; }
					float operator[](const C& o) { any = o.g; return o.g; }
					float operator()(const C& o) { any = o.g; return o.g + 3; }
					float under(const C& o) { any = o.g; return o.g; }
					float two(const C& o, int k) { any = o.g; return o.g * k; }
				}
				float free(C& o, int k) { var any = o.g; o.g += k; return any; }
				shared_ptr<C> held(const C& o) { var any = o.g; return make_shared<C>(any + 1); }
				S one; array<var> vs = [C(1), C(2), C(3), C(4), C(5), C(6), C(7), C(8)];
			)";
			const std::vector<std::string> uses{
				"bool less = one < v; s += `${less} `;", "one < v;", "float got = one + v; s += `${got} `;", "one += v; s += `${one.sum} `;", "s += `${one[v]} `;", "float got = one(v); s += `${got} `;",
				"s += `${one.under(v)} `;", "float got = one.two(v, i); s += `${got} `;", "s += `${free(v, i)} `;", "x = free(v, i);", "auto got = held(v); s += `${got.g} `;",
				"if (one < vs[i % 8] || one < v) { s += \"less \"; }", "x += one + v; n += 1;", "try { if (one < v && i == 5) { throw i; } } catch (int e) { s += `threw ${e} `; }",
			};
			for (const std::string& use : uses) {
				agree("of", classes + "string of() { int a = 11; string s = \"\"; int n = 0; float x = 0.5; @pad@ int last = 21; for (int i = 0; i < 9; ++i) { var v = vs[i % 8]; " + use +
				            " a += i; s += `${i} ${a} ${n} ${x} ${last} ${v.g};`; } return s + ` ${@sum@}`; } string run() { return of() + of(); } run();");
			}
		});

		test("a_lambda_over_its_makers_variables_leaves_the_others_where_they_stood", [this]() {
			for (const std::string use : { "auto step = [&n]() { n += 1; return n; }; s += `${step()} `;", "auto step = [&last, i]() { last += i; }; step();", "auto step = [v]() { return v; }; s += `${step()} `;",
			                               "auto step = [&n, &x]() { x += n; }; for (int k = 0; k < 3; ++k) { step(); }", "var& name = n; name += 2;", "int& name = last; name += i; s += `${name} `;" }) {
				agree("of", "string of() { int a = 11; string s = \"\"; int n = 0; float x = 0.5; @pad@ int last = 21; for (int i = 0; i < 9; ++i) { int v = i * 2; " + use +
				            " a += i; s += `${i} ${a} ${n} ${x} ${last} ${v};`; } return s + ` ${@sum@}`; } string run() { return of() + of(); } run();");
			}
		});

		// the poll of the limits falls on one call in 1,024, whose arguments the general call binds: a null named by an array<int>& raises where the body reads it, on that call too
		test("the_call_the_limits_are_polled_at_binds_its_arguments_once", [this]() {
			agree("of", R"(
				int ran = 0;
				void take(int a, array<int>& k) { ran += 1; k[0] += 1; }
				class Holder {
					array<var> all = [];
					Holder() { for (int i = 0; i < 6; ++i) { all.push([i]); } all[1] = null; all[4] = 7; }
					void keep(int a, array<int>& k) { ran += 1; k[0] += 1; }
					int by_function(int i) { int was = ran; try { take(i, all[i]); } catch (e) { return ran - was == 1 ? 1 : 100; } return 0; }
					int by_method(int i) { int was = ran; try { keep(i, all[i]); } catch (e) { return ran - was == 1 ? 1 : 100; } return 0; }
				}
				string of() {
					Holder h; int f = 0; int m = 0; @pad@
					for (int i = 0; i < 3600; ++i) { f += h.by_function(i % 6); }
					for (int i = 0; i < 3600; ++i) { m += h.by_method(i % 6); }
					return `${f} ${m} ${@sum@}`;
				}
				of();
			)");
		});

		test("the_first_variables_stand_below_the_registers", [this]() {
			const std::string source = filled(R"(int of(int n) { int s = n; @pad@ for (int i = 0; i < 10; ++i) { s = s * 3 + i; s += 1; } return s; } of(3);)", 300, true);
			const std::string text = listing(source, "of", 0);
			check_true(text.find(" far + ") != std::string::npos, "some of the slots are far: " + text.substr(0, 200));
			check_true(text.find("FAR_GET") != std::string::npos && text.find("FAR_PUT") != std::string::npos, "s is one of them");
			check_eq(std::string(), listing(source, "of", 0, true), "nothing in it is left to the general form");
			check_true(listing(filled(R"(int of(int n) { int s = n; @pad@ return s; } of(3);)", 100), "of", 0).find("FAR_") == std::string::npos, "a function whose variables fit has none");
		});

		test("a_loops_test_of_one_word_behind_a_far_read", [this]() {
			std::string flags, loops;
			for (int i = 0; i < 60; ++i) {
				const std::string n = std::to_string(i);
				flags += "bool on" + n + " = true; bool off" + n + " = false; ";
				loops += "while (on" + n + ") { on" + n + " = n % 3 == 1; n += 1; } while (!(off" + n + " || off" + n + ") && n % 7 != 3) { n += 1; }\n";
			}
			const std::string source = "string of() { int n = 0; " + flags + " @pad@ " + loops + " return `${n} ${@sum@}`; } of();";
			for (const int more : { 0, 130, 240 }) { agree_at(filled(source, more), more, "of"); }
		});

		test("a_loop_over_far_variables_tests_once_a_pass", [this]() {
			const std::string text = listing(filled("int of(int n) { int s = 0; int i = 0; @pad@ while (i < n) { s += i; ++i; } return s; } of(9);", 300, true), "of", 0);
			check_true(text.find("FAR_GET") != std::string::npos && text.find(" back") != std::string::npos, "its test stands at the bottom too: " + text.substr(0, 400));
		});

		test("a_returned_numbers_temporaries_die_ahead_of_far_locals", [this]() {
			agree("of", R"(
				string log = "";
				class T { int n; T(int k) { n = k; } T next() { return T(n + 1); } ~T() { log += `~${n} `; if (n == 9) { throw "nine"; } } }
				T made(int k) { return T(k); }
				int of(int k) { T l = T(41); @pad@ if (k < 0) { return @sum@; } return made(k).next().n + made(k + 5).n; }
				for (int i = 0; i < 6; ++i) { try { log += `= ${of(i)};`; } catch (e) { log += `!${e};`; } }
				log;
			)");
		});

		test("a_branch_over_more_words_than_its_operand_counts", [this]() {
			std::string body;
			for (int i = 0; i < 9000; ++i) { body += "a += b; b = a - b; a -= 2; b += 1;\n"; }
			agree_at("int of(bool on, int n) { int a = n; int b = 1; if (on) { " + body + " } return a * 1000 + b; } int got = 0; for (int i = 0; i < 3; ++i) { got += of(i != 1, i); } `${got}`;", 0, "of");
		});
	}

private:
	static std::string replaced(std::string text, const std::string& what, const std::string& with) {
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + with.size())) { text.replace(at, what.size(), with); }
		return text;
	}
	// @pad@: so many more variables, a third of them no int (numbers: none a string). @sum@: what they hold, read last
	static std::string filled(const std::string& source, int more, bool numbers = false) {
		std::string pad, sum = "0";
		for (int i = 0; i < more; ++i) {
			const std::string n = std::to_string(i);
			pad += i % 6 == 4 && !numbers ? "string p" + n + " = \"p" + n + "\"; " : i % 6 == 5 ? "float p" + n + " = " + n + ".5; " : "int p" + n + " = " + n + "; ";
			if (i % 6 < 2) { sum += " + p" + n; }
		}
		return replaced(replaced(source, "@pad@", pad), "@sum@", "(" + sum + ")");
	}

	static std::shared_ptr<engine> engine_for(bool interpreted, uint32_t slots) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(interpreted ? backend_type::interpreter : backend_type::vm);
		if (!interpreted) { jai::detail::engine_access::register_slot_limit(*eng, slots); }
		return eng;
	}
	static std::string answer(engine& eng, const std::string& source) {
		try {
			const script_value result = eng.execute(source);
			return result.is_string() ? result.as_string() : std::string("no text");
		} catch (const std::exception& error) {
			return std::string(error.what());
		}
	}

	void agree(const std::string& function, const std::string& source) {
		for (const int more : { 0, 3, 210, 300 }) { agree_at(filled(source, more), more, function); }
	}
	void agree_at(const std::string& source, int more, const std::string& function) {
		const std::string expected = answer(*engine_for(true, 0), source);
		check_true(expected.find("parse failed") == std::string::npos && expected.find("static check failed") == std::string::npos && expected != "no text", expected.substr(0, 600));
		for (const uint32_t slots : { 0u, 1u, 2u, 3u, 4u, 5u, 11u }) {
			const std::string label = std::to_string(more) + " more, " + std::to_string(slots) + " in registers";
			check_eq(expected, answer(*engine_for(false, slots), source), label);
			check_true(!listing(source, function, slots).empty(), function + " runs in registers: " + label);
		}
	}

	// the register form's words; left: its words that leave a source op to the general form
	static std::string listing(const std::string& source, const std::string& function, uint32_t slots, bool left = false) {
		auto eng = engine_for(false, slots);
		(void)answer(*eng, source);
		const script_value named = eng->execute(function);
		const auto* thunk = named.as_function().target<jai::script_callable_thunk>();
		const auto* body = thunk && thunk->payload.fn ? static_cast<const jai::vm::chunk*>(thunk->payload.fn->backend_body_cache.get()) : nullptr;
		const std::string text = body && body->reg_body ? jai::vm::disassemble(*body->reg_body, jai::detail::engine_access::get_symbolizer(*eng)) : std::string();
		if (!left) { return text; }
		std::string result;
		for (size_t at = text.find(" stack "); at != std::string::npos; at = text.find(" stack ", at + 1)) { result += text.substr(at, text.find('\n', at) - at) + "\n"; }
		return result;
	}
};

} // namespace jai::foundry::tests

using register_far_slot_tests = jai::foundry::tests::register_far_slot_tests;
FOUNDRY_REGISTER(register_far_slot_tests)
