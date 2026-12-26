#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <array>
#include <functional>
#include <string>
#include <utility>

// An auto local over an int, a float or a bool is held as the spelled one is. Its declaration tests its first value, whose type the slot locks to,
// since a name the checker typed it by may be bound again by a later unit
namespace jai::foundry::tests {
class register_auto_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_auto_tests() : suite("Register Auto Locals") {}

	void forge_tests() override {
		test("auto_locals_are_held_as_the_spelled_ones_are", [this]() {
			const std::string source = R"(
				array<int> xs = [3, 1, 4, 1, 5, 9, 2, 6];
				int twice(int a) { INT b = a * 2; return b + 1; }
				float work(int n) {
					INT total = 0; FLOAT mean = 0.5; BOOL odd = false;
					for (INT k = 0; k < n; ++k) {
						for (INT i = 0; i < 8; ++i) { INT x = xs[i]; total += twice(x) + x; FLOAT part = x * 0.25; mean = mean * 0.5 + part; odd = total % 2 == 1; if (odd) { total -= 1; } }
					}
					return total + mean;
				}
				work(50);
			)";
			auto spelled = [&](bool a_auto) {
				std::string text = source;
				for (const auto& [mark, type] : { std::pair<std::string, std::string>{ "INT", "int" }, { "FLOAT", "float" }, { "BOOL", "bool" } }) {
					for (size_t at; (at = text.find(mark)) != std::string::npos;) { text.replace(at, mark.size(), a_auto ? "auto" : type); }
				}
				return text;
			};
			auto words = [&](bool a_auto) {
				const std::string listing = agree(spelled(a_auto), "work");
				return listing.substr(listing.find('\n') + 1);   // the first line counts the source's instructions
			};
			check_eq(words(false), words(true), "the same words");
		});

		test("a_first_value_of_another_kind_locks_the_slot_to_that_one", [this]() {
			const std::string source = R"(
				A g(int i) { return AV; }
				string use(int n) {
					string r = ""; float s = 0.0;
					for (int i = 0; i < n; ++i) { auto x = g(i); auto y = x; for (int j = 0; j < 3; ++j) { y += x; s += y; } r += `${x} ${y} ${reflect::type_name(x)};`; }
					return `${r} ${s}`;
				}
				use(4);
				//---
				B g(int i) { return BV; }
				//---
				use(4);
				//---
				A g(int i) { return AV; }
				//---
				use(4);
			)";
			for (const auto& [a, av, b, bv] : { std::array<std::string, 4>{ "int", "i + 1", "float", "i + 0.5" }, { "float", "i + 0.5", "int", "i + 1" }, { "int", "i * 7", "var", "i % 2 == 0 ? i : i * 1.5" } }) {
				std::string text = source;
				for (const auto& [mark, value] : { std::pair<std::string, std::string>{ "AV", av }, { "BV", bv }, { "A g", a + " g" }, { "B g", b + " g" } }) {
					for (size_t at; (at = text.find(mark)) != std::string::npos;) { text.replace(at, mark.size(), value); }
				}
				const std::string listing = agree(text, "use");
				check_true(listing.find("DECL_V") == listing.rfind("DECL_V"), "the text alone is declared untyped: " + listing);
			}
		});

		test("operands_below_the_declaration_are_kept_when_it_leaves_the_registers", [this]() {
			agree(R"(
				int g(int i) { return i; }
				float inner(int i) { auto x = g(i); float s = 0.0; for (int j = 0; j < 4; ++j) { s += j; if (j == 2) { auto z = g(j); s = s * 2 + (1.5 + z) * z; } } return s + x * 10; }
				string use() { string r = ""; for (int i = 0; i < 3; ++i) { r = r + `${i}:` + to_string(inner(i)) + ";"; } return r; }
				use();
				//---
				float g(int i) { return i + 0.25; }
				//---
				use();
			)", "inner");
		});

		test("a_locked_auto_refuses_and_converts_as_the_spelled_one", [this]() {
			for (const char* first : { "5", "1.5", "true", "g()" }) {
				agree(std::string(R"(
					enum Kind { a, b }
					int g() { return 9; }
					var give(int k) { switch (k) { case 0: return 7; case 1: return 2.5; case 2: return true; case 3: return "s"; case 4: return Kind::b; case 5: return 'c'; default: return null; } }
					string take(int k) {
						auto n = )") + first + R"(;
						try { n = give(k); } catch (e) { return `refused ${k}: ${e} keeps ${n};`; }
						return `${n} ${reflect::type_name(n)};`;
					}
					string run() { string r = ""; for (int k = 0; k < 7; ++k) { r += take(k); } return r; }
					run();
				)", "take");
			}
		});

		test("autos_a_lambda_a_reference_or_a_coroutine_reaches", [this]() {
			agree(R"(
				float g(int i) { return i * 0.5; }
				string run() {
					auto n = 1; auto f = 0.5; auto on = false;
					auto up = [&]() { n += 2; f = f * 1.5; on = !on; };
					int& same = n; same += 4;
					for (auto i = 0; i < 5; ++i) { up(); if (on) { n += i; } }
					return `${n} ${f} ${on} ${same}`;
				}
				coroutine float walk(int n) { auto s = 0.0; for (auto i = 0; i < n; ++i) { auto x = g(i); s += x; yield s; } }
				string pulled() { string r = ""; for (auto v : walk(6)) { r += `${v} `; } return r; }
				run() + pulled();
				//---
				int g(int i) { return i * 2; }
				//---
				run() + pulled();
			)", "run");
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
		e->add_include_path(jai::foundry::test_temp_directory().string());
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
using register_auto_tests = jai::foundry::tests::register_auto_tests;
FOUNDRY_REGISTER(register_auto_tests)
