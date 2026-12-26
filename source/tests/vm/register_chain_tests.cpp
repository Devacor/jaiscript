#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "foundry/small_stack.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A loop of typed words runs in the chain (typed_words): whatever it cannot do leaves it at that word, and the loop goes on as if it never had been there
namespace jai::foundry::tests {
class register_chain_tests : public suite {
	using loops = jai::detail::engine_access::loops;
#ifdef JAI_MUST_TAIL
	static constexpr bool typed_pairs = true;
#else
	static constexpr bool typed_pairs = false;   // no chain, no pairs
#endif

public:
	register_chain_tests() : suite("Register Chained Loops") {}

	void forge_tests() override {
		test("the_typed_words_agree", [this]() {
			const std::string source = R"(
				string ints(int n) {
					int a = 7; int b = 3; int c = -5; int d = 1; bool odd = false;
					for (int i = 1; i < n; ++i) { a = (a * 3 + i) % 1009; b = b ^ a; c = (c | i) & 1023; d = (d << 1) % 4093 + (a >> 2); odd = !odd; if (odd) { b -= c / i; } else { d = -d; } if (a == 5) { a = math::abs(c); } }
					return `${a} ${b} ${c} ${d} ${odd}`;
				}
				string floats(int n) {
					float x = 0.5; float y = -2.0; float z = 1.0; int k = 0;
					while (k < n) { x = x * 0.5 + y; y = -y / 1.25; z = math::sqrt(x * x + y * y) + k; if (z > 100.0) { z = z - 99.5; } ++k; }
					return `${x} ${y} ${z}`;
				}
				string maths(int n) {
					float s = 0.0; float x = -3.0; int k = 0;
					for (int i = 0; i < n; ++i) {
						x = x + 0.01; k = k + math::min(i, 7) + math::clamp(i, 2, 5);
						s = s * 0.5 + math::min(x, 1.0) + math::max(-1.0, x) + math::clamp(x, -0.5, 0.5) + math::lerp(x, 2.0, 0.25) + math::sin(x) * math::pow(2.0, x) + math::floor(x) + math::remap(x, 0.0, 1.0, 2.0, 5.0);
					}
					return `${s} ${x} ${k}`;
				}
				int prime(int n) { for (int i = 2; i < n; ++i) { if (n % i == 0) { return i; } } return n; }
				int general(int n) { var s = 0; for (int i = 0; i < n; ++i) { s = s + `${i}`.size(); } return s; }
				`${ints(1)} ${ints(5000)} ${floats(0)} ${floats(3000)} ${maths(0)} ${maths(900)} ${prime(2)} ${prime(91)} ${prime(2003)} ${general(200)}`;
			)";
			for (const char* const loop : { "ints", "floats", "maths", "prime", "general" }) {
				const std::string listing = agree(source, loop);
				check_true(listing.find("LOOP_ENTER") == std::string::npos, "a loop that holds no container has no entry of its own: " + listing);
			}
		});

		test("a_fault_in_the_chain_is_caught_where_the_loop_raised_it", [this]() {
			agree(R"(
				int at = 0;
				int divide(int n) { int s = 0; for (int i = 5; i > n; --i) { s = s * 3 + 100 / i; } return s; }
				int modulo(int n) { int s = 0; for (int i = 5; i > n; --i) { s = s * 3 + 100 % i; } return s; }
				int grow(int n) { int s = 3; for (int i = 0; i < n; ++i) { s = s * s; } return s; }
				int up(int n) { int s = 9223372036854775800; for (int i = 0; i < n; ++i) { s += 3; } return s; }
				int step(int from) { int s = 0; for (int i = from; i < 9223372036854775807; i += 100) { s ^= i; } return s; }
				int shift(int n) { int s = 1; for (int i = 60; i < n; ++i) { s = 1 << i; } return s; }
				int past(array<int>& a, int n) { int s = 0; for (int i = 0; i < n; ++i) { s += a[i]; } return s; }
				string tried(int way, int n) {
					try {
						array<int> a = [1, 2, 3];
						int r = way == 0 ? divide(n) : way == 1 ? modulo(n) : way == 2 ? grow(n) : way == 3 ? up(n) : way == 4 ? step(9223372036854775000 + n) : way == 5 ? shift(n) : past(a, n);
						return `${r}`;
					} catch (error) { return error; }
				}
				string r = "";
				for (int way = 0; way < 7; ++way) { r += tried(way, way < 2 ? 0 : 3) + ";" + tried(way, way < 2 ? -1 : 70) + ";"; }
				r;
			)", "divide");
			agree(R"(
				int go() { int s = 0; int d = 3; for (int i = 0; i < 5000; ++i) { try { s = (s + 100 / d) % 100003; d = d - 1; } catch (error) { d = 4; s = s + 7; } } return s; }
				go();
			)", "go");
		});

		test("an_array_is_read_as_it_is_now_and_as_another_kind", [this]() {
			const std::string listing = agree(R"(
				array<int> G = []; for (int i = 0; i < 64; ++i) { G.push(i * 37 % 101); }
				int total(array<int>& a, int n) { int s = 0; for (int r = 0; r < n; ++r) { for (int i = 0; i < 64; ++i) { s = (s * 5 + a[i] + G[63 - i]) % 1000003; } } return s; }
				float half(array<float> a) { float s = 0.0; for (int i = 0; i < 8; ++i) { s = s * 0.5 + a[i]; } return s; }
				int loose(var a) { int s = 0; for (int i = 0; i < 4; ++i) { int v = a[i]; s = s * 10 + v; } return s; }
				string tried(var a) { try { return `${loose(a)}`; } catch (error) { return error; } }
				array<int> mine = G; mine[3] = 1000;
				string r = `${total(G, 1)} ${total(mine, 40)} ${half([1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0])}`;
				G = [5]; try { total(mine, 1); } catch (error) { r += error; }
				r + tried([1, 2, 3, 4]) + tried([1.5, 2.5, 3.5, 4.5]) + tried([1, "2", 3, 4]) + tried([1, 2]);
			)", "total");
			check_true(listing.find("LOOP_ENTER") != std::string::npos, "the nest holds its arrays: " + listing);
		});

		// a chained loop's back edges count toward every limit the others' do
		test("a_limit_stops_a_chained_loop", [this]() {
			const char* source = "int go() { int s = 0; for (int i = 0; i < 2000000000; ++i) { s = s ^ i; } return s; } go();";
			for (int way = 0; way < 3; ++way) {
				const std::string steps = run(source, way, nullptr, "go", [](engine& e) { e.execution_step_budget(50); });
				check_eq(run(source, -2, nullptr, "go", [](engine& e) { e.execution_step_budget(50); }), steps, "the step budget stops it, way " + std::to_string(way));
				check_true(steps.rfind("raised: ", 0) == 0, "it is stopped: " + steps);
			}
		});

		// every 1024th back edge the loop answers a poll, and the compare that jumps back is made again: its text is still there
		test("a_text_compared_at_a_back_edge_stands_through_a_poll", [this]() {
			agree(R"(
				class Token { string kind = "space"; int at = 0; Token(string k) { kind = k; } string name() { return kind; } }
				array<string> words = []; array<Token> tokens = []; array<shared_ptr<Token>> held = []; map<int, string> names; array<var> loose = [];
				for (int i = 0; i < 2600; ++i) { words.push("w"); tokens.push(Token("space")); held.push(make_shared<Token>("space")); names[i] = "w"; loose.push("w"); }
				words.push("end"); tokens.push(Token("end")); held.push(make_shared<Token>("end")); names[2600] = "end"; loose.push("end");
				string pick(int i) { return i < 2600 ? "w" : "end"; }
				class Reader { string now = "go"; array<string> w = []; Token t = Token("space"); int at = 0;
					int wait(int n) { now = "go"; int k = 0; while (now == "go") { ++k; if (k == n) { now = "stop"; } } return k; }
					int wait_not(int n) { now = "go"; int k = 0; while (!(now != "go")) { ++k; if (k == n) { now = "stop"; } } return k; }
					int skip() { at = 0; while (w[at] == "w") { ++at; } return at; }
					int inner(int n) { t.kind = "space"; int k = 0; while (t.kind == "space") { ++k; if (k == n) { t.kind = "x"; } } return k; }
					int told(int n) { t.kind = "space"; int k = 0; do { ++k; if (k == n) { t.kind = "x"; } } while (t.name() == "space"); return k; } }
				int literals(int n) { int k = 0; while (!("b" != "b") && k < n) { k = k + 1; } return k; }
				int word() { int i = 0; while (words[i] == "w") { ++i; } return i; }
				int token() { int i = 0; while (tokens[i].kind == "space") { ++i; } return i; }
				int handle() { int i = 0; while (held[i].kind == "space") { ++i; } return i; }
				int entry() { int i = 0; while (names[i] == "w") { ++i; } return i; }
				int any() { int i = 0; while (loose[i] == "w") { ++i; } return i; }
				int lent(const array<string>& a) { int i = 0; while (a[i] == "w") { ++i; } return i; }
				int called() { int i = 0; while (pick(i) == "w") { ++i; } return i; }
				int joined() { int i = 0; while ("w" + words[i] == "ww") { ++i; } return i; }
				int local(string s, int n) { int k = 0; while (s == "a") { ++k; if (k == n) { s = "b"; } } return k; }
				int kept(int n) { int k = 0; bool same = true; while (same) { ++k; same = words[k] == "w"; } return k; }
				Reader r; r.w = words;
				`${literals(2600)} ${word()} ${token()} ${handle()} ${entry()} ${any()} ${lent(words)} ${called()} ${joined()} ${local("a", 2600)} ${kept(1)} ${r.wait(2600)} ${r.wait_not(2600)} ${r.skip()} ${r.inner(2600)} ${r.told(2600)}`;
			)", "literals");
		});

		// a build without the optimizer jumps from word to word too: the loop's thousands of words would fill this stack as calls
		test("a_long_loop_takes_no_stack_for_its_words", [this]() {
			on_small_stack([this]() {
				const std::string listing = agree(R"(
					string go(int n) {
						array<int> a = [1, 2, 3, 4]; array<float> b = [0.5, 1.5, 2.5, 3.5]; array<var> flags = [true, false]; var on = true; int s = 0; float f = 0.0;
						for (int i = 0; i < n; ++i) {
							int k = i & 3;
							s = (s + a[k] + a[3 - k] * a[k] + a[k] + a[3 - k] + a[k] + a[k] + a[3 - k]) & 65535;
							f = f * 0.5 + b[k] + b[3 - k] * b[k] + b[k] + b[3 - k] + b[k] + b[k] + b[3 - k];
							if (on) { s += 1; } if (!on) { s += 2; } if (flags[k & 1]) { s += 3; } if (on && flags[1]) { s += 4; } if (on || flags[0]) { s += 5; }
						}
						return `${s} ${f}`;
					}
					go(4000);
				)", "go");
				for (const char* const word : { "ARR_GET_SI ", "ARR_GET_SF ", "JTRUE_V ", "JFALSE_V " }) { check_true(listing.find(word) != std::string::npos, std::string(word) + "is in the loop: " + listing); }
			});
		});

		// A float + - * and the word that takes its value go in one dispatch (JAI_FLOAT_PAIRS): each pair, either way round, over values with a sign, no end or no number
		test("two_float_words_in_one_dispatch_give_what_they_give_apart", [this]() {
			const std::vector<std::pair<std::string, std::string>> firsts = { {"ADD_FF", "a + b"}, {"SUB_FF", "a - b"}, {"MUL_FF", "a * b"} };
			const std::vector<std::pair<std::string, std::string>> seconds = { {"ADD_FF", "+"}, {"SUB_FF", "-"}, {"MUL_FF", "*"}, {"DIV_FF", "/"} };
			std::string body, wanted;
			for (const auto& [first, one] : firsts) {
				for (const auto& [second, sign] : seconds) { body += "r = (" + one + ") " + sign + " c; s = s * 0.5 + (r == r ? r : 1.0); r = c " + sign + " (" + one + "); s = s * 0.5 + (r == r ? r : 2.0); "; }
				body += "r = (" + one + ") * (" + one + "); s = s * 0.5 + (r == r ? r : 3.0); ";
			}
			std::string listing = agree("string all(float a, float b, float c, int n) { float s = 0.0; float r = 0.0; for (int i = 0; i < n; ++i) { " + body + R"( a = a + 0.25; b = b - 0.125; } return `${s} ${r}`; }
				string got = "";
				for (float a : [1.5, -0.0, 1e308, math::inf, math::nan]) { for (float b : [0.0, -2.25, 3e-310, -math::inf]) { for (float c : [0.75, -0.0, -1e300]) { got += all(a, b, c, 1) + "," + all(a, b, c, 7) + ";"; } } }
				got;)", "all");
			for (const auto& [first, one] : firsts) {
				for (const auto& [second, sign] : seconds) { if (!joined(listing, first, second)) { wanted += first + " with " + second + ", "; } }
			}
			check_true(!typed_pairs || wanted.empty(), "pairs that no word stands for: " + wanted + listing);
			agree(R"(
				float at(float x) { return x; }
				string rounded(int n) { math::vec3 v = math::vec3(0.1, 0.2, 0.3); float k = 1.1; for (int i = 0; i < n; ++i) { v = v * k + v - v * 0.5; k = k * 0.99; } return to_string(v); }
				string joined(int n) {
					float x = 0.1; float y = 0.7; float s = 0.0;
					for (int i = 0; i < n; ++i) { float p = x * y; float q = (i % 3 == 0 ? p + x : p - y) * p; s = s + q; x = x * 1.01; if (i % 5 == 0) { x = x * 0.9; } y = x * x + s * 0.001; }
					return `${s} ${x} ${y}`;
				}
				rounded(60) + joined(1) + joined(400);
			)", "joined");
		});

		// what counts, stops or watches a loop meets the two words one after the other
		test("a_hooked_loop_runs_the_two_words_of_a_pair_apart", [this]() {
			const std::string source = "string go(int n) { float s = 0.5; float x = 0.1; for (int i = 0; i < n; ++i) { s = s * x + x; x = (x + 0.01) * 0.98; } return `${s} ${x}`; } go(900);";
			const std::string expected = run(source, -2, nullptr, "go");
			for (int way = 0; way < 3; ++way) {
				for (const uint32_t every : { 1u, 2u, 3u, 7u }) { check_eq(expected, run(source, way, nullptr, "go", [every](engine& e) { jai::detail::engine_access::leaf_exit_every(e, every); }), "an exit at every " + std::to_string(every) + ", way " + std::to_string(way)); }
				check_eq(expected, run(source, way, nullptr, "go", [](engine& e) { e.execution_step_budget(1000000000); }), "under a step budget, way " + std::to_string(way));
			}
		});

		test("a_long_nest_goes_back_into_the_chain_after_each_poll", [this]() {
			agree(R"(
				int go(int n) { int s = 1; int i = 0; while (i < n) { int j = 0; while (j < 7) { s = (s * 31 + i * j) % 65521; ++j; } ++i; } return s; }
				`${go(0)} ${go(1)} ${go(9000)}`;
			)", "go");
		});
	}

private:
	static std::string run(const std::string& a_source, int a_way, std::string* a_listing, const std::string& a_function, const std::function<void(engine&)>& a_set = {}) {
		auto e = make_default_engine();
		if (a_way == -2) { e->set_backend(backend_type::interpreter); }
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		if (a_set) { a_set(*e); }
		if (a_listing) {
			e->disassembly_sink([&](const std::string& a_text, const std::string&) { if (a_text.find("== reg " + a_function + " (") == 0) { *a_listing = a_text; } });
		}
		try {   // a source's parts run one after another: each declares names the ones before it did not know
			std::string result;
			for (size_t at = 0, next = 0; at != std::string::npos; at = next) {
				next = a_source.find("//---", at + 1);
				result += e->execute(a_source.substr(at, next == std::string::npos ? next : next - at)).to_string() + "\n";
			}
			return result;
		}
		catch (const std::exception& error) { return std::string("raised: ") + error.what() + "\n" + e->format_stack_trace(); }
	}

	// a word of the first name and the one of the second behind it go in one dispatch somewhere in the listing
	static bool joined(const std::string& a_listing, const std::string& a_first, const std::string& a_second) {
		static constexpr std::string_view mark = " with the next\n";
		for (size_t at = a_listing.find(mark); at != std::string::npos; at = a_listing.find(mark, at + 1)) {
			const size_t line = a_listing.rfind('\n', at) + 1, next = at + mark.size();
			if (a_listing.substr(line, at - line).find("\t" + a_first + " ") != std::string::npos && a_listing.substr(next, a_listing.find('\n', next) - next).find("\t" + a_second + " ") != std::string::npos) { return true; }
		}
		return false;
	}

	// the same answer on the interpreter, the shipped VM and each way a register body's loops run; a_function's listing with its loops in registers
	std::string agree(const std::string& a_source, const std::string& a_function) {
		const std::string expected = run(a_source, -2, nullptr, a_function);
		check_true(expected.rfind("raised: ", 0) != 0, "the program runs: " + expected);
		std::string listing;
		for (int way = -1; way < 3; ++way) { check_eq(expected, run(a_source, way, way == static_cast<int>(loops::never) ? &listing : nullptr, a_function), "way " + std::to_string(way) + ": " + a_source); }
		return listing;
	}
};
}
using register_chain_tests = jai::foundry::tests::register_chain_tests;
FOUNDRY_REGISTER(register_chain_tests)
