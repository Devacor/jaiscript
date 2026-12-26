#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// `items[i - 1] = items[i];` over class values an array keeps inline, chars and bools held across a loop: the copy runs nothing, so it is done where
// the arrays stand, and every reference and subscript error is the interpreter's
class register_element_shift_tests : public suite {
public:
	register_element_shift_tests() : suite("Register Element Shift") {}

	void forge_tests() override {
		test("elements_moved_in_a_loop_are_seen_by_references_and_raise_out_of_range", [this]() {
			const std::string source = R"(
				class P { int id = 0; float w = 0.0; bool on = false; P() {} P(int i) { id = i; w = i * 0.5; on = i % 2 == 0; } }
				class H {
					array<P> items; array<P> other; array<char> text; array<bool> marks;
					void fill(int n) { items.clear(); other.clear(); text.clear(); marks.clear(); for (int i = 0; i < n; ++i) { items.push(P(i)); other.push(P(100 + i)); text.push('a'); text[i] = "abcdefgh"[i % 8]; marks.push(i % 3 == 0); } }
					string all() { string r = ""; for (const P& p : items) { r += `${p.id}/${p.w}/${p.on} `; } for (const P& p : other) { r += `${p.id} `; } return `${r}${text} ${marks}`; }
					array<P> made(int n) { array<P> r; for (int i = 0; i < n; ++i) { r.push(P(500 + i)); } return r; }
					string named() {
						P& third = items[2]; string r = "";
						for (int i = 1; i < items.size(); ++i) { items[i - 1] = items[i]; text[i - 1] = text[i]; marks[i - 1] = marks[i]; r += `${third.id} `; items[i] = items[i]; }
						third.id = -7; items[0] = items[2]; other[1] = items[2]; items[3] = other[0]; r += `${items[0].id} ${other[1].id} ${third.id}`;
						return r;
					}
					string grown() {
						for (int i = 1; i < 6; ++i) { items[i - 1] = items[i]; if (i == 3) { items.push(P(77)); } if (i == 4) { array<P> fresh; fresh.push(P(1)); fresh.push(P(2)); fresh.push(P(3)); fresh.push(P(4)); fresh.push(P(5)); fresh.push(P(6)); items = fresh; } }
						return all();
					}
					void past(int to, int from) { items[to] = items[from]; }
					void across(int to, int from) { items[to] = other[from]; }
					void given(int to, int from) { items[to] = made(3)[from]; }
					void letter(int to, int from) { text[to] = text[from]; }
				}
				string run() {
					H h; h.fill(6); string r = `${h.named()} | ${h.all()} | `; h.fill(6); r += `${h.grown()} | `; h.fill(3);
					for (int to = -1; to < 4; ++to) { for (int from = -1; from < 4; ++from) {
						try { h.past(to, from); } catch (var e) { r += `p ${e}; `; }
						try { h.across(to, from); } catch (var e) { r += `x ${e}; `; }
						try { h.given(to, from); } catch (var e) { r += `g ${e}; `; }
						try { h.letter(to, from); } catch (var e) { r += `t ${e}; `; }
					} }
					return r + h.all();
				}
				run();
			)";
			const std::string expected = answer(0, source);
			check_eq(std::string("2 2 3 3 3 -7 -7 -7 |"), expected.substr(0, 20), expected);
			for (int way = 1; way < 3; ++way) { check_eq(expected, answer(way, source), way == 1 ? "general form" : "registers"); }
		});
	}

private:
	static std::string answer(int way, const std::string& source) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way > 0) { jai::detail::engine_access::register_vm(*eng, way == 2); }
		try {
			return eng->execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + eng->format_stack_trace();
		}
	}
};

} // namespace jai::foundry::tests

using register_element_shift_tests = jai::foundry::tests::register_element_shift_tests;
FOUNDRY_REGISTER(register_element_shift_tests)
