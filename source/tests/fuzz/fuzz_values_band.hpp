#pragma once

// Values band: value classes (scalar fields, a nested value class, a math vector) through the positions the VM may hold as slot groups
// ("Value classes"): locals and whole copies, a by-value and a const& parameter fed one source, a mutable
// reference aliasing a const one, a class-valued return (recursive), temporaries of operator chains, methods writing this on a local,
// an element, a field and a map value, self-assignment through a method's result, a constructor raising in a declaration and in an
// assignment, captures by value and by reference, a reference declaration, a local a recursive callee reads, program-scope locals of a
// loop, and a later segment that loads a subclass (the class stops being a value class) and assigns one into a value slot. The fuzz
// engine registers no library (no reflect::, no to_json): every step folds into a string. Its own RNG stream and name prefix `zv`: the
// main program's draws are unchanged. Every draw is its own statement. The result is the text the steps built.

#include "fuzz_harness.hpp"

#include <string>
#include <vector>

namespace jai::fuzz {

	class values_band {
	public:
		explicit values_band(uint64_t seed) : rng_(mix64(seed + 0x7A646F5C0F1E3B29ULL)) {}

		bool roll() { return rng_.chance(20); }

		struct emitted {
			std::vector<std::string> segments;
			std::vector<std::string> labels;
		};

		emitted emit() {
			emitted result;
			std::string out =
				"class zvV {\n\tfloat x = 0.0;\n\tfloat y = 0.0;\n\tzvV() {}\n"
				"\tzvV(float a, float b) { x = a; if (b < -100.0) { throw `low${b}`; } y = b; }\n"
				"\tzvV operator+(const zvV& o) { return zvV(x + o.x, y + o.y); }\n"
				"\tzvV scaled(float k) { return zvV(x * k, y * k); }\n"
				"\tvoid bump(float d) { x += d; y -= d; }\n"
				"\tfloat dot(const zvV& o) { return x * o.x + y * o.y; }\n}\n"
				"class zvR {\n\tzvV at;\n\tzvV dir;\n\tmath::vec2 m;\n\tint hits = 0;\n\tzvR() {}\n"
				"\tzvR(zvV a, zvV d) { at = a; dir = d; m = math::vec2(a.x, d.y); hits = 1; }\n"
				"\tvoid step() { at = at + dir; m = m + math::vec2(1.0, 0.5); hits += 1; }\n}\n"
				"string zvt = \"\";\nzvV zvacc = zvV(0.0, 0.0);\n"
				"string zvs(const zvV& v) { return `${v.x},${v.y}`; }\n"
				"zvV zv_sum(zvV a, const zvV& b) { a.bump(1.0); return a + b; }\n"
				"void zv_add(zvV& a, const zvV& b) { a.x += b.x; a.y += b.x; }\n"
				"zvV zv_rec(zvV v, int n) { if (n <= 0) { return v; } return zv_rec(v.scaled(0.5) + zvV(1.0, 1.0), n - 1); }\n"
				"zvR zv_ray(float a) { zvR r = zvR(zvV(a, a + 1.0), zvV(0.5, 0.25)); r.step(); return r; }\n"
				"zvV zv_pick(array<zvV>& all, int i) { zvV e = all[i % all.size()]; e.bump(0.25); return e; }\n";
			const int steps = static_cast<int>(rng_.range(4, 10));
			for (int s = 0; s < steps; ++s) { out += step(); }
			out += "zvt + zvs(zvacc);\n";
			result.segments.push_back(std::move(out));
			result.labels.push_back("values");
			if (rng_.chance(50)) {
				const std::string a = num();
				const std::string b = num();
				std::string sub = "class zvW : zvV {\n\tint tag = 7;\n\tzvW() {}\n}\n";
				sub += "zvV zvq = zvV(" + a + ", " + b + ");\nzvq = zvW();\nzvq.bump(1.0);\n";
				sub += "string zvt2 = zvs(zv_sum(zvq, zvV(1.0, 1.0))) + \"|\" + zvs(zv_rec(zvV(" + b + ", 2.0), 1)) + \"|\" + zvs(zvq);\n";
				sub += "{ zvV v = zvV(" + a + ", 1.0); zv_add(v, v); zvt2 += \"|\" + zvs(v); }\nzvt2;\n";
				result.segments.push_back(std::move(sub));
				result.labels.push_back("values-sub");
			}
			return result;
		}

	private:
		// an exact binary32 value: a small integer or a half
		std::string num() {
			const int64_t whole = rng_.range(-8, 8);
			const bool half = rng_.chance(40);
			return std::to_string(whole) + (half ? ".5" : ".0");
		}

		std::string step() {
			const int pick = static_cast<int>(rng_.below(16));
			const std::string a = num();
			const std::string b = num();
			const std::string c = num();
			const std::string n = std::to_string(rng_.range(0, 3));
			switch (pick) {
				case 0: return "{ zvV v = zvV(" + a + ", " + b + "); v.x += " + c + "; zvV w = v; w.bump(1.0); zvt += zvs(v) + \"/\" + zvs(w) + \";\"; }\n";
				case 1: return "{ zvV v = zvV(" + a + ", " + b + "); v = v.scaled(2.0) + v; zvt += zvs(v) + \";\"; }\n";
				case 2: return "{ zvV v = zvV(" + a + ", " + b + "); zv_add(v, v); zvt += zvs(v) + \";\"; }\n";
				case 3: return "{ zvV v = zvV(" + a + ", " + b + "); zvV w = zv_sum(v, v); zvt += zvs(v) + \"/\" + zvs(w) + \";\"; }\n";
				case 4: return "zvt += zvs(zv_rec(zvV(" + a + ", " + b + "), " + n + ")) + \";\";\n";
				case 5: return "{ zvR r = zv_ray(" + a + "); r.at.x += 1.0; zvR s = r; s.step(); zvt += `${r.hits}${s.hits}${s.m}` + zvs(r.at) + zvs(s.at) + \";\"; }\n";
				case 6: return "{ zvV v = zvV(" + a + ", " + b + "); try { v = zvV(" + c + ", -200.0); } catch (e) { zvt += `${e}`; } zvt += zvs(v) + \";\"; }\n";
				case 7: return "try { zvV v = zvV(" + a + ", -300.0); zvt += \"no\"; } catch (e) { zvt += `d${e};`; }\n";
				case 8:
					return "{ array<zvV> all = [zvV(" + a + ", " + b + "), zvV(" + c + ", " + a + ")]; all.push(all[0].scaled(2.0)); all[1].bump(1.0); var held = all[2]; "
					       "all[2].x = 9.0; for (zvV& e : all) { e.bump(0.5); } zvt += zvs(zv_pick(all, " + n + ")) + `${held.x}`; for (zvV q : all) { zvt += zvs(q); } zvt += \";\"; }\n";
				case 9: return "{ zvV v = zvV(" + a + ", " + b + "); auto f = [=]() { return v.x; }; auto g = [&]() { v.x += 1.0; }; g(); zvt += `${f()}/${v.x};`; }\n";
				case 10: return "{ zvV v = zvV(" + a + ", " + b + "); zvV& r = v; r.bump(2.0); r = zvV(" + c + ", " + c + "); zvt += zvs(v) + \";\"; }\n";
				case 11: return "{ map<string, zvV> m; m[\"k\"] = zvV(" + a + ", " + b + "); m[\"k\"].bump(1.0); zvV c = m[\"k\"]; c.x = 0.0; zvt += zvs(m[\"k\"]) + zvs(c) + \";\"; }\n";
				case 12: return "{ zvV v = zvV(" + a + ", " + b + "); zvV w = zvV(" + a + ", " + b + "); zvt += `${v.dot(w)}` + (zvs(v) == zvs(w) ? \"eq;\" : \"ne;\"); }\n";
				case 13: return "{ zvV v = zvV(" + a + ", " + b + "); zvt += zvs(zv_rec(v, " + n + ")) + zvs(v) + \";\"; }\n";
				case 14: return "for (int zi = 0; zi < " + n + "; ++zi) { zvV p = zvV(zi, " + a + ") + zvV(1.0, 2.0); zvacc = zvacc + p; }\n";
				default: return "{ zvR r = zvR(); r.at.bump(" + a + "); r.dir = r.at.scaled(0.5); r.step(); zvt += zvs(r.at) + zvs(r.dir) + `${r.hits};`; }\n";
			}
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
