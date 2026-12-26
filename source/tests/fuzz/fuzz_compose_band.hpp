#pragma once

// Compose band: one driver loop whose context, places and effects are drawn from orthogonal tables, so a block meets a callee that
// changes what it holds, a try, a lambda's captures and a method's fields in the same program (the defects the fuzzer missed were
// such combinations, each part common). A program is a plan (every draw made once) rendered as text; a twin
// renders the same plan with one change of spelling that must not change what it prints (the loop in a try that never fires, a
// no-op raw / kept / grafted call, a literal as a program const, typed locals as var / auto, a store through an alias of its place,
// the body under a program-scope true, the counted loop as a while, a statement moved into a helper, bare fields spelled this.).
// The harness runs a twin on the vm, and on the interpreter where the vm's twin differs, against the original (the band's segment
// comes first, so its results are the run's first). Places use the order band's place kinds. Its own RNG stream and name prefixes
// (zc, ZG, ZQ for a twin's own names): the other parts' draws are unchanged. The segment's first line lists its features for the
// suppressions of open defects (`// zc-features: ...`).

#include "fuzz_harness.hpp"
#include "fuzz_order_band.hpp"

#include <string>
#include <vector>

namespace jai::fuzz {

	class compose_band {
	public:
		enum class context : uint8_t { function, method, try_around, try_inside, outer, lambda, while_loop, range_for, range_objects, count };
		enum class twin : uint8_t { none, try_wrap, nop_raw, nop_kept, nop_graft, constant, var_locals, alias, if_true, as_while, extract, this_fields, count };
		static const char* twin_name(twin t) {
			static constexpr const char* const names[] = { "none", "try-wrap", "nop-raw", "nop-kept", "nop-graft", "const", "var-locals", "alias", "if-true",
				"as-while", "extract", "this-fields" };
			return names[static_cast<size_t>(t)];
		}

		explicit compose_band(uint64_t seed) : rng_(mix64(seed + 0x2545F4914F6CDD1DULL)) {}

		bool roll() { return rng_.chance(40); }

		struct rendered {
			std::string text;
			std::vector<std::pair<twin, std::string>> twins;   // every twin the plan admits, rendered
			twin drawn = twin::none;                           // the one a gate run checks
		};

		// enum_flags is declared only for a plan that uses it, so a runner older than enum_flags still runs the rest
		bool uses_flags() const {
			for (const auto& s : body_) { if (s.kind == 37) return true; }
			return false;
		}

		rendered emit() {
			draw();
			rendered out;
			out.text = render(twin::none);
			std::vector<twin> admitted;
			for (uint8_t t = 1; t < static_cast<uint8_t>(twin::count); ++t) {
				if (admits(static_cast<twin>(t))) { admitted.push_back(static_cast<twin>(t)); out.twins.emplace_back(static_cast<twin>(t), render(static_cast<twin>(t))); }
			}
			if (!admitted.empty()) out.drawn = admitted[twin_pick_ % admitted.size()];
			return out;
		}

	private:
		// a place the loop reads and writes, as the order band names it, with its spelling and kind
		struct cplace { order::place p; std::string text; bool is_int = true; bool global = false; bool field_of_this = false; bool local = false; };
		// one statement of the loop body: its kind, the places and values it names, and the facts a twin asks
		struct cstmt {
			int kind = 0;
			cplace target, source;
			std::string value;      // an int value: a place, a literal, the counter, a call
			std::string effect;     // an effect statement's text
			int a = 0, b = 0;
			bool globals_only = false;   // every name it touches is program-scope or the counter (a helper can take it)
			bool alias_ok = false;       // a store whose target an auto& can name
		};

		fuzz_rng rng_;
		context ctx_ = context::function;
		int trips_ = 0, boom_at_ = 0, keep_slot_ = 0, outer_trips_ = 2, mul_throws_ = 2, flags_row_ = 0;   // flags_row_: row 37's spelling
		bool sum_bound_ = false, fat_ = false;   // a head summing its bound (i < n - 1); a callee with a frame of 150 locals
		std::vector<cstmt> body_;
		std::string tail_;   // a break or continue at a drawn pass ("" none)
		std::vector<int> lits_;
		uint32_t twin_pick_ = 0;
		std::vector<cplace> ints_, vars_;

		int lit() { return static_cast<int>(rng_.range(0, 9)); }
		bool in_method() const { return ctx_ == context::method; }
		bool has_try() const { return ctx_ == context::try_around || ctx_ == context::try_inside; }
		bool counted() const { return ctx_ != context::while_loop && ctx_ != context::range_for && ctx_ != context::range_objects; }

		static cplace mk(order::pk kind, bool global, const std::string& name, const std::string& text, bool is_int, bool field_of_this = false, bool local = false) {
			cplace c;
			c.p.kind = kind; c.p.global = global; c.p.name = name;
			c.text = text; c.is_int = is_int; c.global = global; c.field_of_this = field_of_this; c.local = local;
			return c;
		}

		void places() {
			using order::pk;
			ints_ = {
				mk(pk::var, false, "zcacc", "zcacc", true, false, true), mk(pk::var, false, "zcloc", "zcloc", true, false, true),
				mk(pk::var, true, "ZG0", "ZG0", true), mk(pk::var, true, "ZG1", "ZG1", true), mk(pk::var, true, "ZG2", "ZG2", true),
				mk(pk::elem, false, "zcla", "zcla[i % 10]", true, false, true), mk(pk::elem, true, "ZGA", "ZGA[i % 8]", true),
				mk(pk::field, false, "zchp", "zchp.f", true), mk(pk::field, false, "zchr", "zchr.f", true),
				mk(pk::field, true, "ZHS", "ZHS[i % 3].f", true), mk(pk::map, true, "ZGI", "ZGI[i & 3]", true), mk(pk::map, true, "ZGT", "ZGT[\"a\"]", true),
			};
			vars_ = {
				mk(pk::var, true, "ZGV", "ZGV", false), mk(pk::elem, true, "ZGU", "ZGU[i % 8]", false), mk(pk::map, true, "ZGM", "ZGM[i & 3]", false),
				mk(pk::map, false, "zclm", "zclm[i & 3]", false, false, true), mk(pk::field, false, "zchr", "zchr.v", false),
			};
			if (in_method()) {
				ints_.push_back(mk(pk::field, false, "this", "f", true, true));
				ints_.push_back(mk(pk::field, false, "this", "this.f", true, true));
				ints_.push_back(mk(pk::elem, false, "this", "xs[i % 8]", true, true));
				vars_.push_back(mk(pk::field, false, "this", "v", false, true));
			} else {
				ints_.push_back(mk(pk::field, false, "zcself", "zcself.f", true, false, true));
				ints_.push_back(mk(pk::elem, false, "zcself", "zcself.xs[i % 8]", true, false, true));
				vars_.push_back(mk(pk::field, false, "zcself", "zcself.v", false, false, true));
			}
			if (ctx_ == context::range_for) { ints_.push_back(mk(pk::var, false, "zce", "zce", true, false, true)); }
		}

		const cplace& int_place() { return ints_[rng_.below(static_cast<uint32_t>(ints_.size()))]; }
		const cplace& var_place() { return vars_[rng_.below(static_cast<uint32_t>(vars_.size()))]; }

		// an int value and whether it names only program-scope state or the counter
		std::string int_value(bool& globals_only) {
			if (in_method() && rng_.chance(25)) { globals_only = false; return "zcsib(i, " + std::to_string(rng_.range(0, 2)) + ")"; }
			switch (rng_.below(11)) {
				case 0: { const cplace& p = int_place(); globals_only = globals_only && p.global; return p.text; }
				case 1: return std::to_string(lit());
				case 2: return "i";
				case 3: return "zcleaf(i)";
				case 4: return "zcleafg(i)";
				case 5: return "zckept(i)";
				case 6: return "zcrec(i, " + std::to_string(rng_.range(0, 2)) + ")";
				case 7: if (has_try()) { return "zcboom(i)"; } return "zcleaf(i + 1)";
				case 8: globals_only = false; return "zchr.vget(i)";
				case 9: return "ZGT[\"a\"]";
				default: return "ZK";
			}
		}

		void draw() {
			ctx_ = static_cast<context>(rng_.below(static_cast<uint32_t>(context::count)));
			sum_bound_ = counted() && rng_.chance(30);
			fat_ = rng_.chance(10);
			mul_throws_ = static_cast<int>(rng_.range(2, 5));
			flags_row_ = static_cast<int>(rng_.below(4));
			places();
			trips_ = static_cast<int>(rng_.range(3, 9));
			boom_at_ = static_cast<int>(rng_.range(2, 12));
			keep_slot_ = static_cast<int>(rng_.below(4));
			for (int k = 0; k < 24; ++k) lits_.push_back(lit());
			const int n = static_cast<int>(rng_.range(2, 6));
			for (int k = 0; k < n; ++k) {
				cstmt s;
				s.kind = rng_.chance(50) ? static_cast<int>(rng_.below(13)) : 13 + static_cast<int>(rng_.below(k_lifetime_and_more));
				if (s.kind >= 13) {   // a row whose text is fixed (lifetimes, strings, deep callees, enums, the rarer block operations)
					s.globals_only = s.kind == 17 || s.kind == 24 || s.kind == 39 || (s.kind == 37 && flags_row_ == 3);
					if (s.kind == 38) { s.a = static_cast<int>(rng_.below(7)); s.b = k; }
					body_.push_back(std::move(s));
					continue;
				}
				s.globals_only = true;
				switch (s.kind) {
					case 0: s.target = int_place(); s.source = int_place(); s.value = int_value(s.globals_only);
						s.globals_only = s.globals_only && s.target.global && s.source.global; s.alias_ok = true; break;
					case 1: s.target = int_place(); s.value = int_value(s.globals_only); s.globals_only = s.globals_only && s.target.global; s.alias_ok = true; break;
					case 2: {
						s.target = var_place();
						static constexpr const char* const vals[] = { "i", "ZGF", "\"s\"", "[i]", "7", "ZTS[i & 3]", "ZHT" };   // an object among them, and a handle
						const uint32_t v = rng_.below(8);
						s.value = v < 7 ? vals[v] : int_value(s.globals_only);
						s.globals_only = s.globals_only && s.target.global;
						s.alias_ok = true;
						break;
					}
					case 3: s.source = int_place(); s.globals_only = false; break;
					case 4: {
						static constexpr const char* const effects[] = { "zcgrow();", "zcclear();", "zcreplace();", "zcerase();", "zcsetg(i);", "zcrelease(i);", "zctick();",
							"zcreseat(i);", "ZGT[\"a\"] = ZGT[\"a\"] + 1;", "zclm[i & 3] = i;", "ZGI[i & 3] = ZGI[i & 3] + i;" };
						const uint32_t e = rng_.below(11);
						s.effect = effects[e];
						s.globals_only = e != 9;
						if (in_method() && rng_.chance(30)) { s.effect = rng_.chance(50) ? "zcsibw(i);" : "this.zcsibw(i + 1);"; s.globals_only = false; }
						break;
					}
					case 5: {
						static constexpr const char* const effects[] = { "zcsetf(zchr, i);", "zcseth(zchp, i);", "zchr.bump(i);", "zchp.bump(1);", "ZHS[i % 3].bump(i);" };
						const uint32_t e = rng_.below(5);
						s.effect = effects[e];
						s.globals_only = e == 4;
						break;
					}
					case 6: s.target = int_place(); s.value = int_value(s.globals_only); s.globals_only = false; break;   // an alias written as such
					case 7: s.target = int_place(); s.a = static_cast<int>(rng_.range(5, 40)); s.globals_only = false; break;   // its else writes zcacc
					case 8: s.a = static_cast<int>(rng_.range(0, 2)); s.b = static_cast<int>(rng_.range(0, 3)); s.globals_only = false; break;
					case 9: { static constexpr const char* const vals[] = { "1.5", "i", "ZGF" }; s.value = vals[rng_.below(3)]; break; }
					case 10: { static constexpr const char* const sizes[] = { "ZGA.size()", "ZGU.size()", "ZGM.size()", "zcla.size()" }; s.value = sizes[rng_.below(4)]; s.globals_only = false; break; }
					case 11: s.target = int_place(); s.globals_only = s.target.global; break;
					default: if (has_try()) { s.value = "zcboom(i)"; } else { s.value = "zcleaf(i)"; } s.globals_only = false; break;
				}
				body_.push_back(std::move(s));
			}
			if (rng_.chance(50)) {
				// a site of a program-scope container and a callee that changes the container, around each other: the landing's
				// re-check of the sites the block holds (the defect class the fuzzer missed most)
				static constexpr const char* const containers[] = { "ZGA", "ZGU", "ZHS" };
				static constexpr const char* const changers[3][2] = { { "zcgrow();", "zcreplace();" }, { "zcclear();", "zcerase();" }, { "zcreseat(i);", "zcreseat(i + 1);" } };
				const uint32_t c = rng_.below(3);
				cstmt site, change;
				for (const auto& p : c == 1 ? vars_ : ints_) { if (p.p.name == containers[c]) site.source = site.target = p; }
				if (c == 1) { site.kind = 2; site.value = "i"; site.globals_only = true; site.alias_ok = true; }
				else { site.kind = 3; site.globals_only = false; }
				change.kind = 4;
				change.effect = changers[c][rng_.below(2)];
				change.globals_only = true;
				const bool site_first = rng_.chance(50);
				body_.insert(body_.begin() + static_cast<std::ptrdiff_t>(rng_.below(static_cast<uint32_t>(body_.size() + 1))), site_first ? site : change);
				body_.insert(body_.begin() + static_cast<std::ptrdiff_t>(rng_.below(static_cast<uint32_t>(body_.size() + 1))), site_first ? change : site);
			}
			if (rng_.chance(15) && ctx_ != context::while_loop) { tail_ =std::string("if (i == ") + std::to_string(rng_.range(1, 5)) + (rng_.chance(50) ? ") { break; }" : ") { continue; }"); }
			twin_pick_ = static_cast<uint32_t>(rng_.below(1000));
		}

		bool admits(twin t) const {
			switch (t) {
				case twin::as_while: return counted() && ctx_ != context::outer;
				case twin::alias: { for (const auto& s : body_) if (s.alias_ok) return true; return false; }
				case twin::extract: { for (const auto& s : body_) if (s.globals_only) return true; return false; }
				case twin::this_fields: return in_method();
				default: return true;
			}
		}

		// a bare field of the method's receiver spelled with this. under the this-fields twin
		std::string spell(const cplace& p, twin t) const {
			if (t == twin::this_fields && p.field_of_this && p.text.rfind("this.", 0) != 0) return "this." + p.text;
			return p.text;
		}
		std::string modulus(const char* lit_text, twin t) const {
			if (t != twin::constant) return lit_text;
			return std::string(lit_text) == "100003" ? "ZQK0" : "ZQK1";
		}

		static constexpr uint32_t k_lifetime_and_more = 27;   // rows 13..39

		// rows 13..39: lifetimes (13-19), strings (20-23), a callee that runs a range-for and deep or fat callees under an alias (24-26),
		// enums (27-29), the block operations the census found unexecuted (30-33, 35, 36, 38), use_count on elements (34), enum_flags (37);
		// row 37 takes one spelling a plan, since an enum_flags value in a loop keeps the loop off the cells; row 38 is a var or auto
		// declared from a typed element; row 39 a method's stores of objects into its var fields, over an object and over a handle
		std::string fixed_row(const cstmt& s, twin t) const {
			const std::string v = "zcv" + std::to_string(s.b);
			switch (s.kind) {
				case 13: return "try { zcacc += (ZGEN.make() * (i % 6)).val(); } catch (e) { ZLOG += \"!\"; }";
				case 14: return "zcacc += (ZGEN.make() * (ZLB + 1)).val();";   // a temporary that never raises (row 13 raises under its try)
				case 15: return "switch (ZGEN.make()) { default: zcacc = zcacc + i; zcacc += ZGEN.make().val(); }";
				case 16: return "{ zcL zct = zcL(i); zcacc += zct.val(); }";
				case 17: return "ZLA[i % 3] = zcL(i + 10);";
				case 18: return "zcpass(ZLA[0], zcreset());";
				case 19: return "try { try { zcacc += zcboom(i); } catch (e) { zcL zch = zcL(500 + i); throw; } } catch (e) { zcL zcq = zcL(600); ZLOG += \"!\"; }";
				case 20: return "zcacc += (zcs = zcs + \"x\").size() % 7;";
				case 21: return "string zcs2 = (zcs = zcs + \"y\"); zcacc += zcs2.size() % 5;";
				case 22: return "zcapp(zcs);";
				case 23: return "zcs += \"z\"; zcs = zcs + \"q\" + \"r\";";
				case 24: return "zcwalk();";
				case 25: return "{ var& zcrow = zcnest[i & 3]; zcacc = (zcacc + zcrow[1] + zcdeep(i % 3, 40)) % " + modulus("100003", t) + "; zcrow[1] = zcrow[1] + 1; }";
				case 26: return std::string(fat_ ? "zcland = zcfat(i); " : "zcland = zcdeep(i, 20); ") + "zcacc = (zcacc + zcland) % " + modulus("100003", t) + ";";
				case 27: return "zcen = cast<ZE>(i % 3); zcacc += cast<int>(zcen);";
				case 28: return "zcev = zcev + 1; zcacc = (zcacc + zcev) % " + modulus("100003", t) + ";";
				case 29: return "zcem[cast<ZE>(i % 3)] = i;";
				case 30: return "zcnb = !(zcacc > 5); if (zcnb && i > 1) { zcacc += ~i & 7; }";
				case 31: return "zcfa[i % 6] = zcfa[i % 6] * 0.5 + 1.0; zcff = zcff + zcfa[2]; zcfa[i % 6] += 0.25; if (zcff < 2.5) { zcff += 1.0; } else if (zcff < zcfa[1]) { zcff += 0.75; }";
				case 32: return "zcacc += cast<int>(zcff) % 7; zcff = zcfa[(i & 3) + 1] * 0.5 + math::sin(cast<float>(i)); zcfa[(i + 2) % 6] = zcff;";
				case 33: return "zcacc = zcacc + zcua[i % 4]; zcmi[i & 3] = zcmi[i & 3] + i; zcacc = zcacc + zcmi[(i + 1) & 3];";
				case 34: return "zcacc += ZHS[i % 3].use_count();";
				case 35: return "zcua.push(i);";
				case 36: return "for (int zcj = 0; zcj != 3; ++zcj) { zcacc += zcj; } profile::count(\"zc\", i & 1);";
				case 37:
					switch (flags_row_) {
						case 0: return "zcfl = zcfl ^ cast<ZF>(1 << (i % 4)); if (zcfl.contains(ZF.fa)) { zcacc += 1; } else if (zcfl.contains_all(ZF.fb, ZF.fc)) { zcacc += 2; }";
						case 1: return "zcfl |= ZF.fc; if (zcfl.contains_any(ZF.fb, ZF.fd)) { zcfl &= ~ZF.fb; } zcacc += cast<int>(zcfl);";
						case 2: return "zcfv = zcfv | ZF.fd; zcfv ^= ZF.fa; for (ZF zcx : zcfv) { zcacc = (zcacc + cast<int>(zcx)) % " + modulus("100003", t) + "; }";
						default: return "ZGFL = ZGFL ^ cast<ZF>(1 << (i & 3));";
					}
				case 39: return "ZVF.put(i);";
				default:   // the source written after the read: the declared local keeps the value it took
					switch (s.a) {
						case 0: return "var " + v + " = zcla[i % 10]; zcla[i % 10] += 1; zcacc = (zcacc + " + v + ") % " + modulus("100003", t) + ";";
						case 1: return "auto " + v + " = zcla[i % 10]; zcla[i % 10] += 1; zcacc = (zcacc + " + v + ") % " + modulus("100003", t) + ";";
						case 2: return "var " + v + " = ZGA[i % 8]; ZGA[i % 8] = " + v + " + 1; zcacc = (zcacc + " + v + ") % " + modulus("100003", t) + ";";
						case 3: return "var " + v + " = zcfa[i % 6]; zcfa[i % 6] = " + v + " * 0.5; zcff = zcff * 0.5 + " + v + ";";
						case 4: return "auto " + v + " = zcfa[i % 6]; zcfa[i % 6] += 0.25; zcff = zcff * 0.5 + " + v + ";";
						case 5: return "var " + v + " = zcsa[i & 3]; zcsa[i & 3] = " + v + " + \"x\"; zcs = zcs + " + v + ";";
						default: return "auto " + v + " = zcsa[i & 3]; zcsa[i & 3] += \"y\"; zcs = zcs + " + v + ";";
					}
			}
		}

		std::string fat_callee() const {
			std::string out = "int zcfat(int a) {\n\tint v0 = a;\n";
			for (int k = 1; k < 150; ++k) out += "\tint v" + std::to_string(k) + " = v" + std::to_string(k - 1) + " + " + std::to_string(k % 3) + ";\n";
			return out + "\treturn v149 % 7;\n}\n";
		}

		std::string statement(const cstmt& s, twin t, bool first_alias) const {
			if (s.kind >= 13) return fixed_row(s, t);
			const std::string tg = spell(s.target, t);
			switch (s.kind) {
				case 0: {
					const std::string v = "(" + spell(s.source, t) + " * 3 + " + s.value + ") % " + modulus("100003", t);
					if (t == twin::alias && first_alias) return "{ auto& zqr = " + tg + "; zqr = " + v + "; }";
					return tg + " = " + v + ";";
				}
				case 1:
					if (t == twin::alias && first_alias) return "{ auto& zqr = " + tg + "; zqr += " + s.value + "; }";
					return tg + " += " + s.value + ";";
				case 2:
					if (t == twin::alias && first_alias) return "{ auto& zqr = " + tg + "; zqr = " + s.value + "; }";
					return tg + " = " + s.value + ";";
				case 3: return "zcacc = (zcacc + " + spell(s.source, t) + ") % " + modulus("100003", t) + ";";
				case 4: case 5: return s.effect;
				case 6: return "{ auto& zcr = " + tg + "; zcr = (zcr + " + s.value + ") % " + modulus("1009", t) + "; }";
				case 7: return "if (" + tg + " > " + std::to_string(s.a) + ") { " + tg + " = " + tg + " - 1; } else { zcacc = zcacc + 1; }";
				case 8: return "if (zcrec(i, " + std::to_string(s.a) + ") == " + std::to_string(s.b) + ") { zcacc += 1; }";
				case 9: return "ZGF = ZGF * 0.5 + " + s.value + ";";
				case 10: return "zcacc = zcacc + " + s.value + ";";
				case 11: return tg + "++;";
				default: return "zcacc = zcacc + " + s.value + ";";
			}
		}

		std::string list(int n, int from) const {
			std::string s;
			for (int k = 0; k < n; ++k) { if (k) s += ", "; s += std::to_string(lits_[static_cast<size_t>((from + k) % lits_.size())]); }
			return s;
		}

		std::string prelude(twin t) const {
			std::string out;
			out += "int ZG0 = " + std::to_string(lits_[0]) + ";\nint ZG1 = " + std::to_string(lits_[1]) + ";\nint ZG2 = " + std::to_string(lits_[2]) +
			       ";\nfloat ZGF = 0.5;\nvar ZGV = " + std::to_string(lits_[3]) + ";\nstring ZLOG = \"\";\nconst int ZK = " + std::to_string(lits_[4]) + ";\n";
			out += "array<int> ZGA = [" + list(8, 5) + "];\narray<var> ZGU = [" + list(8, 9) + "];\nmap<int, var> ZGM = {0: 1, 1: 2, 2: 3, 3: 4};\n";
			out += "map<int, int> ZGI = {0: " + std::to_string(lits_[6]) + ", 1: 2, 2: 3, 3: 4};\nmap<string, int> ZGT = {\"a\": 1, \"b\": 2};\n";
			out += "class zcT { int id = 0; zcT(int i) { id = i; } ~zcT() { ZLOG += `-${id}@${ZG0}`; ZG1 = ZG1 + id; } string to_string() { return `T${id}`; } }\n";
			out += "array<zcT> ZTS = [zcT(301), zcT(302), zcT(303), zcT(304)];\nshared_ptr<zcT> ZHT = make_shared<zcT>(305);\n";
			out += "class zcVF { var a = 0; var b = 0; void put(int i) { a = ZTS[i & 3]; if (i % 4 == 0) { b = ZHT; } else { b = ZTS[i & 3]; } } }\nzcVF ZVF = zcVF();\n";
			out += "class zcH {\n\tint f = " + std::to_string(lits_[7]) + ";\n\tvar v = " + std::to_string(lits_[8]) + ";\n\tarray<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];\n"
			       "\tint bump(int a) { f = f + a; return f; }\n\tint vget(int a) { return f + a; }\n}\n";
			out += "class zcHK : zcH { override int vget(int a) { ZG2 = ZG2 + 1; return f - a; } }\n";
			out += "array<shared_ptr<zcH>> ZHS = [make_shared<zcH>(), make_shared<zcH>(), make_shared<zcH>()];\n";
			out += "int zcleaf(int a) { return a * 3 + 1; }\nint zcleafg(int a) { ZG0 = ZG0 + a; return a % 7; }\n";
			out += "int zccnt = 0;\nvoid zctick() { zccnt = zccnt + 1; }\nint zckept(int a) { zctick(); return a + 2; }\n";
			out += "int zcrec(int a, int d) { if (d > 0) { return zcrec(a, d - 1) + 1; } return a; }\n";
			out += "void zcgrow() { ZGA.push(ZG0 % 10); ZGU.push(ZG1); }\nvoid zcclear() { ZGU.clear(); for (int k = 0; k < 8; ++k) { ZGU.push(k); } }\n";
			out += "void zcreplace() { ZGA = [9, 8, 7, 6, 5, 4, 3, 2, 1]; }\nvoid zcerase() { ZGU.erase(0); ZGU.push(1); }\n";
			out += "void zcsetf(zcH& h, int a) { h.f = h.f + a; h.v = a; }\nvoid zcseth(shared_ptr<zcH> h, int a) { h.f = a; }\n";
			out += "void zcsetg(int a) { ZG2 = a; ZGF = ZGF + 0.25; }\nvoid zcreseat(int a) { ZHS[a % 3] = make_shared<zcH>(); }\n";
			out += "int zcboom(int a) { if (a == " + std::to_string(boom_at_) + ") { throw `boom${a}`; } return a; }\nvoid zcrelease(int k) { ZGM[k & 3] = k; }\n";
			out += "const int ZLB = " + std::to_string(mul_throws_) + ";\n";
			out += "class zcL { int id = 0; zcL() {} zcL(int i) { id = i; } zcL(const zcL& o) { id = o.id + 1000; ZLOG += `c${o.id};`; }\n"
			       "\t~zcL() { ZLOG += `~${id};`; ZG1 = ZG1 + 1; } int val() { return id; }\n"
			       "\tzcL operator*(int k) { if (k == ZLB) { throw `mul${k}`; } return zcL(id * k); } }\n";
			out += "class zcG { int c = 0; zcL make() { c = c + 1; return zcL(c); } }\nzcG ZGEN = zcG();\narray<zcL> ZLA = [zcL(1), zcL(2), zcL(3)];\n";
			out += "class zcV { int n = 0; zcV(int a) { n = a; } }\narray<zcV> ZVS = [zcV(1), zcV(2), zcV(3), zcV(4)];\nenum ZE { za, zb, zc }\n";
			if (uses_flags()) out += "enum_flags ZF { fa, fb, fc, fd }\nZF ZGFL = ZF.fb;\n";
			out += "void zcwalk() { int s = 0; for (auto& x : ZGA) { s += x; } ZG2 = s % 97; }\n";
			out += "int zcdeep(int a, int d) { if (d > 0) { return zcdeep(a, d - 1); } return a; }\nvoid zcapp(string& s) { s = s + \"!\"; }\n";
			out += "void zcpass(zcL p, int z) { ZLOG += `p${p.id};`; }\nint zcreset() { ZLA[0] = zcL(77); return 1; }\n";
			if (fat_) out += fat_callee();
			switch (t) {
				case twin::nop_raw: out += "int ZQnop(int a) { if (a < 0) { return ZQnop(a + 1); } return 0; }\n"; break;
				case twin::nop_kept: out += "void ZQnopc() { }\nint ZQnop(int a) { ZQnopc(); return 0; }\n"; break;
				case twin::nop_graft: out += "int ZQnop(int a) { return a - a; }\n"; break;
				case twin::constant: out += "const int ZQK0 = 100003;\nconst int ZQK1 = 1009;\n"; break;
				case twin::if_true: out += "bool ZQT = true;\n"; break;
				default: break;
			}
			return out;
		}

		std::string body(twin t, const std::string& indent) const {
			std::vector<std::string> lines;
			int first_alias = -1, first_extract = -1;
			for (size_t k = 0; k < body_.size(); ++k) {
				if (first_alias < 0 && body_[k].alias_ok) first_alias = static_cast<int>(k);
				if (first_extract < 0 && body_[k].globals_only) first_extract = static_cast<int>(k);
			}
			for (size_t k = 0; k < body_.size(); ++k) {
				if (t == twin::extract && static_cast<int>(k) == first_extract) { lines.push_back("ZQx(i);"); continue; }
				lines.push_back(statement(body_[k], t, static_cast<int>(k) == first_alias));
			}
			if (t == twin::nop_raw || t == twin::nop_kept || t == twin::nop_graft) lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(lines.size() / 2), "zcacc = zcacc + ZQnop(i);");
			if (ctx_ == context::range_for) lines.push_back("zce += 1;");
			if (!tail_.empty()) lines.push_back(tail_);
			if (ctx_ == context::try_inside) {
				std::string in;
				for (const auto& l : lines) in += " " + l;
				lines = { "try {" + in + " } catch (e) { ZLOG += `!${e}`; }" };
			}
			if (t == twin::if_true) {
				std::string in;
				for (const auto& l : lines) in += " " + l;
				lines = { "if (ZQT) {" + in + " }" };
			}
			std::string out;
			for (const auto& l : lines) out += indent + l + "\n";
			return out;
		}

		std::string loop(twin t, const std::string& ind) const {
			const std::string n = "n";
			std::string out;
			const bool as_while = t == twin::as_while;
			if (ctx_ == context::while_loop) {
				out += ind + "int i = 0;\n" + ind + "while (i < " + n + ") {\n" + body(t, ind + "\t") + ind + "\ti = i + 1;\n" + ind + "}\n";
			} else if (ctx_ == context::range_objects) {
				out += ind + "int i = 0;\n" + ind + "for (auto& zcv : ZVS) {\n" + ind + "\tzcv.n = zcv.n + i;\n" + body(t, ind + "\t") + ind + "\ti = i + 1;\n" + ind + "}\n";
			} else if (ctx_ == context::range_for) {
				out += ind + "int i = 0;\n" + ind + "for (auto& zce : zcla) {\n" + body(t, ind + "\t") + ind + "\ti = i + 1;\n" + ind + "}\n";
			} else if (as_while) {
				// a continue in the body steps the counter first, as the for's update would
				std::string b = body(t, ind + "\t");
				for (size_t at = b.find("continue;"); at != std::string::npos; at = b.find("continue;", at + 20)) b.replace(at, 9, "i = i + 1; continue;");
				out += ind + "int i = 0;\n" + ind + "while (i < " + n + (sum_bound_ ? " - 1" : "") + ") {\n" + b + ind + "\ti = i + 1;\n" + ind + "}\n";
			} else {
				out += ind + "for (int i = 0; i < " + n + (sum_bound_ ? " - 1" : "") + "; ++i) {\n" + body(t, ind + "\t") + ind + "}\n";
			}
			if (ctx_ == context::outer) {
				std::string in;
				std::string rest = out;
				size_t at = 0;
				while (at < rest.size()) { const size_t e = rest.find('\n', at); in += "\t" + rest.substr(at, e - at + 1); at = e + 1; }
				out = ind + "for (int zco = 0; zco < " + std::to_string(outer_trips_) + "; ++zco) {\n" + in + ind + "}\n";
			}
			if (ctx_ == context::try_around) out = ind + "try {\n" + out + ind + "} catch (e) { zcacc = zcacc - 1000; ZLOG += `!${e}`; }\n";
			if (t == twin::try_wrap) out = ind + "try {\n" + out + ind + "} catch { throw; }\n";
			if (ctx_ == context::lambda) out = ind + "auto zcrun = [&]() {\n" + out + ind + "};\n" + ind + "zcrun();\n";
			return out;
		}

		static bool names_parameter(const std::string& text) {
			return text.find("zchr") != std::string::npos || text.find("zchp") != std::string::npos || text.find("zcself") != std::string::npos;
		}

		// what the open defects' suppressions key on: an auto& in a [&] lambda's loop whose target is a captured parameter or a field
		// of one (lambda-alias-param), or a captured local while the loop names a parameter (lambda-alias-beside-param)
		std::string features(twin t) const {
			std::string f;
			bool alias_of_param = false, alias_of_local = false;
			int first_alias = -1;
			for (size_t k = 0; k < body_.size(); ++k) { if (first_alias < 0 && body_[k].alias_ok) first_alias = static_cast<int>(k); }
			for (size_t k = 0; k < body_.size(); ++k) {
				const cstmt& s = body_[k];
				if (s.kind == 6 || (t == twin::alias && static_cast<int>(k) == first_alias)) {
					(names_parameter(s.target.text) ? alias_of_param : alias_of_local) = true;
				}
			}
			if (ctx_ == context::lambda) f += " lambda";
			if (ctx_ == context::lambda && alias_of_param) f += " lambda-alias-param";
			if (ctx_ == context::lambda && alias_of_local && names_parameter(body(t, ""))) f += " lambda-alias-beside-param";
			if (has_try() || t == twin::try_wrap) f += " try";
			return f;
		}

		std::string render(twin t) const {
			std::string out = "// zc-features:" + features(t) + "\n" + prelude(t);
			if (t == twin::extract) {
				for (const auto& s : body_) {
					if (s.globals_only) { out += "void ZQx(int i) { " + statement(s, twin::none, false) + " }\n"; break; }
				}
			}
			const std::string head = std::string(t == twin::var_locals ? "auto" : "int") + " zcacc = 0;\n";
			std::string locals = "\t" + head + "\t" + (t == twin::var_locals ? "var" : "int") + " zcloc = " + std::to_string(lits_[10]) + ";\n" +
			                     "\tarray<int> zcla = [" + list(10, 11) + "];\n\tmap<int, var> zclm = {0: [make_shared<zcT>(" + std::to_string(100 + lits_[12]) +
			                     ")], 1: 2, 2: 3, 3: 4};\n\tshared_ptr<zcT> zckeep = make_shared<zcT>(" + std::to_string(200 + lits_[13]) + ");\n\tZGM[" +
			                     std::to_string(keep_slot_) + "] = [zckeep];\n\tzckeep = null;\n";
			locals += "\tstring zcs = \"s\";\n\tfloat zcff = 0.5;\n\tarray<float> zcfa = [0.5, 1.5, 2.5, 3.5, 4.5, 5.5];\n\tarray<var> zcua = [1, 2, 3, 4];\n"
			          "\tmap<int, int> zcmi = {0: 1, 1: 2, 2: 3, 3: 4};\n\tvar zcnest = [[1, 2], [3, 4], [5, 6], [7, 8]];\n\tZE zcen = ZE::za;\n\tvar zcev = ZE::zb;\n"
			          "\tmap<ZE, int> zcem = {};\n\tbool zcnb = false;\n\tint zcland = 0;\n\tarray<string> zcsa = [\"a\", \"bb\", \"c\", \"dd\"];\n";
			if (uses_flags()) locals += "\tZF zcfl = ZF.fa | ZF.fc;\n\tvar zcfv = ZF.fb;\n";
			const std::string ret = std::string("\tZLOG += `|${zcs}|${zcff}|${zcfa}|${zcua}|${zcmi}|${zcnest}|${zcen}|${zcev}|${zcem}") + (uses_flags() ? "|${zcfl}|${zcfv}" : "") +
			                        "|${zcnb}|${zcland}|${zcsa}`;\n\treturn zcacc * 7 + zcloc;\n";
			if (in_method()) {
				out += "class zcD : zcH {\n\tint zcsib(int a, int d) { if (d > 0) { return zcsib(a, d - 1) + 1; } return a + f; }\n"
				       "\tvoid zcsibw(int a) { f = f + a; ZG0 = ZG0 + 1; }\n\tint zcdrive(int n, shared_ptr<zcH> zchp, zcH& zchr) {\n";
				std::string inner = locals + loop(t, "\t") + ret, indented;
				size_t at = 0;
				while (at < inner.size()) { const size_t e = inner.find('\n', at); indented += "\t" + inner.substr(at, e - at + 1); at = e + 1; }
				out += indented + "\t}\n}\n";
				out += "zcD zcd = zcD();\nshared_ptr<zcH> zchp = make_shared<zcH>();\nzcH zchr = zcHK();\n";
				out += "string zcout = `${zcd.zcdrive(" + std::to_string(trips_) + ", zchp, zchr)}|${zcd.f}|${zcd.v}|${zcd.xs}|${zchp.f}|${zchr.f}|${zchr.v}|${ZHS[0].f}`;\n";
			} else {
				out += "int zcdrive(int n, zcH zcself, shared_ptr<zcH> zchp, zcH& zchr) {\n" + locals + loop(t, "\t") + ret + "}\n";
				out += "zcH zcself = zcH();\nshared_ptr<zcH> zchp = make_shared<zcH>();\nzcH zchr = zcHK();\n";
				out += "string zcout = `${zcdrive(" + std::to_string(trips_) + ", zcself, zchp, zchr)}|${zcself.f}|${zchp.f}|${zchr.f}|${zchr.v}|${ZHS[0].f}`;\n";
			}
			out += "zcout + `|${ZG0}|${ZG1}|${ZG2}|${ZGF}|${ZGV}|${zccnt}|${ZGA}|${ZGU}|${ZGM.size()}|${ZGI}|${ZGT}|${ZLOG}`;\n";
			return out;
		}
	};

} // namespace jai::fuzz
