#pragma once

// Kinds band: a function whose loop runs over variables of no declared type, called until its body was compiled again around the one kind they
// held, then called with values of the others: the compiled form's every write of such a variable tests what it takes. Its own RNG stream and
// name prefix `zkd`: the main program's draws are unchanged.

#include "fuzz_harness.hpp"

#include <array>
#include <string>

namespace jai::fuzz {

	class kinds_band {
	public:
		explicit kinds_band(uint64_t seed) : rng_(mix64(seed + 0xA54FF53A5F1D36F1ULL)) {}

		bool roll() { return rng_.chance(30); }

		std::string emit() {
			struct loop { const char* type; const char* element; const char* text; };   // %: the values' own literal, #: its position, $: the statements that read v
			static constexpr std::array<loop, 14> k_loops{{
				{ "map<string, var>", "\"k#\": %", "for (auto [k, v] : a) { $ }" },
				{ "map<int, var>", "#: %", "for (var [k, v] : a) { $ n += k; }" },
				{ "map<var, int>", "%: #", "for (auto [v, q] : a) { $ n += q; }" },
				{ "map<string, var>", "\"k#\": %", "for (const auto& [k, v] : a) { $ }" },
				{ "map<string, var>", "\"k#\": %", "for (auto e : a) { var v = e.second; $ }" },
				{ "map<string, var>", "\"k#\": %", "for (int q : [1, 2]) { for (auto [k, v] : a) { try { $ } catch (e) { last = e; } } }" },
				{ "array<var>", "%", "for (auto v : a) { $ }" },
				{ "array<var>", "%", "for (var v : a) { $ v = 1; n += v; }" },
				{ "array<var>", "%", "var v = a[0]; for (int i = 0; i < a.size(); ++i) { v = a[i]; $ }" },
				{ "array<var>", "%", "for (int i = 0; i < a.size(); ++i) { var [v, u] = [a[i], a[0]]; $ last = u; }" },
				{ "array<var>", "%", "for (int i = 0; i < a.size(); ++i) { try { if (i == 1) { throw \"e\"; } var v = a[i]; $ } catch (v) { last = v; } }" },
				{ "array<var>", "%", "var v = a[0]; for (int i = 0; i < a.size(); ++i) { $ try { v += a[i]; } catch (e) { v = a[i]; } }" },
				{ "array<var>", "%", "var v = a[0]; for (int i = 0; i < a.size(); ++i) { zkd_put(v, a[i]); $ }" },
				{ "array<var>", "%", "for (int i = 0; i < a.size(); ++i) { var v = i == 1 ? a[1] : a[2]; $ }" },
			}};
			static constexpr std::array<const char*, 5> k_reads{
				"if (v == 2) { n += 1; } last = v; s += `${v};`;",
				"var w = v; w = v; last = w; n += (v == w ? 1 : 0); s += `${w}|`;",
				"out.push(v); last = v; if (v != 1) { n += 1; }",
				"try { last = v + v; } catch (e) { last = \"none\"; } s += `${last} `;",
				"try { last = v < 2 ? v : 9; } catch (e) { last = \"none\"; } s += `${last} `;",
			};
			static constexpr std::array<std::array<const char*, 3>, 5> k_values{{
				{ "1", "2", "3" }, { "1.5", "2.0", "0.25" }, { "true", "false", "true" }, { "\"x\"", "\"yy\"", "\"z\"" }, { "1", "2.5", "\"q\"" }
			}};
			const loop& chosen = k_loops[rng_.below(k_loops.size())];
			const std::string reads = k_reads[rng_.below(k_reads.size())];
			const bool keyed = std::string(chosen.element).starts_with("%:");   // a key of every kind the map orders
			const uint32_t kinds = keyed ? 2 : static_cast<uint32_t>(k_values.size());
			const uint32_t trained = rng_.below(keyed ? 2 : 4);
			std::string text = "void zkd_put(var& to, const var& from) { to = from; }\n"
			                   "string zkd_walk(const " + std::string(chosen.type) + "& a) {\n\tvar last = 0; int n = 0; string s = \"\"; array<var> out;\n\t" +
			                   replaced(chosen.text, "$", reads) + "\n\treturn `${n} ${last} ${s} ${out}`;\n}\nstring zkd_said = \"\";\n";
			const auto literal = [&](uint32_t kind) {
				std::string elements;
				for (size_t k = 0; k < 3; ++k) { elements += (k ? ", " : "") + replaced(replaced(chosen.element, "%", k_values[kind][k]), "#", std::to_string(k)); }
				return chosen.type[0] == 'm' ? "{" + elements + "}" : "[" + elements + "]";
			};
			for (uint32_t kind = 0; kind < kinds; ++kind) { text += std::string(chosen.type) + " zkd_" + std::to_string(kind) + " = " + literal(kind) + ";\n"; }
			text += "for (int z = 0; z < " + std::to_string(rng_.range(100, 900)) + "; ++z) { zkd_said = zkd_walk(zkd_" + std::to_string(trained) + "); }\n";
			for (size_t turn = 0; turn < 6; ++turn) { text += "zkd_said += \"/\" + zkd_walk(zkd_" + std::to_string(rng_.below(kinds)) + ");\n"; }
			return text + "zkd_said;\n";
		}

	private:
		static std::string replaced(std::string text, const std::string& mark, const std::string& by) {
			for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + by.size())) {
				text.replace(at, mark.size(), by);
			}
			return text;
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
