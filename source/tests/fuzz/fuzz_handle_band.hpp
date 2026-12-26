#pragma once

// Handle band: a list of instances held through shared_ptr handles, walked by a loop a handle's null test heads (it stays on the
// general form): handle fields of `this` read and stored, fields read and stored through a handle local, null and identity tests,
// handle moves and scope ends, a second class at the same sites, and sibling methods that return a handle field, a conditional between
// two, null and a local of their own (the handle-result graft's forms), then a self tail recursion over what a level may hold and loops over what a pass may hold. The destructors append to a program-scope log, so a count taken or
// given up at the wrong statement shows in the string as a destructor that ran early, late or never. Its own RNG stream and name
// prefix `zh`: the main program's draws are unchanged. The result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class handle_band {
	public:
		explicit handle_band(uint64_t seed) : rng_(mix64(seed + 0x8F1BBCDCCA62C1D6ULL)) {}

		bool roll() { return rng_.chance(25); }

		std::string emit() {
			const std::string wide = std::to_string(rng_.range(1, 5));
			const std::string cut = std::to_string(rng_.range(1, 5));
			const std::string drop = std::to_string(rng_.range(2, 6));
			const std::string count = std::to_string(rng_.range(3, 7));
			std::string out = "string zhlog = \"\";\n"
			                  "class zhN { int id = 0; float w = 0.5; shared_ptr<zhN> next = null; var any = 1;\n"
			                  "\tzhN(int zhi) { id = zhi; w = zhi * 0.5; }\n"
			                  "\t~zhN() { zhlog += `-${id}`; }\n"
			                  "\tint twice() { return id * 2; }\n}\n"
			                  "class zhW : zhN { int extra = 3;\n\tzhW(int zhi) : zhN(zhi) { extra = zhi + " + wide + "; }\n}\n";
			const std::string body[] = {
				"total = total + zhh.id;",
				"weight = weight + zhh.w;",
				"keep = zhh;",
				"if (zhh == keep) { zho += \"k\"; }",
				"if (zhh != head) { zho += \"n\"; }",
				"if (zhh.next == null) { zho += \"e\"; }",
				"shared_ptr<zhN> zha = zhh.next;\n\t\t\tif (zha != null) { zho += `${zha.id}`; }",
				"note = zhh.id;",
				"zho += `${zhh.use_count()}`;",
				"int zht = zhh.id * 2 + total;\n\t\t\ttotal = zht - total;",
				"zhh.any = zhh.id + limit;",
				"if (cur.id > limit) { zho += \">\"; }",
				"spare = cur;\n\t\t\tshared_ptr<zhN> zhs = spare;",
				"if (zhh.id == " + cut + ") { keep = null; }",
				"if (total > limit) { zhlog += \"<\"; head = zhh.next; zhlog += \">\"; }",
				"zho += `${zhh.twice()}`;",
				"shared_ptr<zhN> zhf = zhfirst();\n\t\t\tif (zhf == zhh) { zho += \"f\"; }",
				"if (head != null) { zho += `${zhfirst().use_count()}`; }",
				"shared_ptr<zhN> zhp = zhpick(zhh.id);\n\t\t\tif (zhp != null) { zho += `${zhp.id}:${zhp.use_count()}`; }",
				"if (zhnone() == null) { zho += \"0\"; }",
				"zhlog += \"(\";\n\t\t\tzhswap();\n\t\t\tzhlog += \")\";",
				"shared_ptr<zhN> zhq = zhswap();\n\t\t\tif (zhq != null) { zho += `${zhq.use_count()}`; }",
			};
			std::string chosen;
			for (const std::string& statement : body) {
				if (rng_.chance(65)) { chosen += "\t\t\t" + statement + "\n"; }
			}
			out += "class zhL { shared_ptr<zhN> head = null; shared_ptr<zhN> cur = null; shared_ptr<zhN> keep = null; shared_ptr<zhN> spare = null;\n"
			       "\tint total = 0; float weight = 0.0; var note = 0; int limit = " + drop + ";\n"
			       "\tshared_ptr<zhN> zhfirst() { return head; }\n"
			       "\tshared_ptr<zhN> zhpick(int zhk) { return zhk > limit ? keep : cur; }\n"
			       "\tshared_ptr<zhN> zhnone() { return null; }\n"
			       "\tshared_ptr<zhN> zhswap() { shared_ptr<zhN> zhold = spare; spare = cur; return zhold; }\n"
			       "\tvoid fill(int zhn) {\n\t\tint zhi = zhn;\n\t\twhile (zhi > 0) {\n\t\t\tshared_ptr<zhN> zhm = null;\n"
			       "\t\t\tif (zhi > " + wide + ") { zhm = new zhW(zhi); } else { zhm = new zhN(zhi); }\n"
			       "\t\t\tzhm.next = head;\n\t\t\thead = zhm;\n\t\t\tzhi -= 1;\n\t\t}\n\t}\n"
			       "\tstring walk() {\n\t\tstring zho = \"\";\n\t\tcur = head;\n\t\twhile (cur != null) {\n\t\t\tshared_ptr<zhN> zhh = cur;\n" + chosen +
			       "\t\t\tzho += \",\";\n\t\t\tcur = zhh.next;\n\t\t}\n\t\treturn zho + `${total}|${weight}|${note}`;\n\t}\n"
			       "\tstring clear() {\n\t\tstring zho = \"\";\n\t\twhile (head != null) {\n\t\t\tshared_ptr<zhN> zhh = head;\n"
			       "\t\t\tzho += `${zhh.use_count()}`;\n\t\t\thead = zhh.next;\n\t\t\tzhlog += \"<\";\n\t\t\tspare = zhh;\n\t\t\tzhlog += \">\";\n\t\t}\n"
			       "\t\tcur = null;\n\t\tkeep = null;\n\t\treturn zho;\n\t}\n}\n";
			out += "string zhrun(int zhn) {\n\tshared_ptr<zhL> zhl = new zhL();\n\tzhl.fill(zhn);\n\tstring zha = zhl.walk();\n\tzhlog += \"|\";\n"
			       "\tstring zhb = zhl.walk();\n\tzhlog += \"|\";\n\tstring zhc = zhl.clear();\n\treturn zha + \"#\" + zhb + \"#\" + zhc;\n}\n";
			out += down();
			out += "string zhres = zhrun(" + count + ");\nzhlog += \"|\";\nzhres += `${zhdown(" + std::to_string(rng_.range(1, 5)) + ", null)}`;\n";
			out += passes();
			out += "zhlog += \"|\";\nzhpasses();\nzhres + \"#\" + zhlog;\n";
			return out;
		}

	private:
		// `return zhdown(...)`: an ordinary call where a level holds a node, one that reuses its frame where it holds none
		std::string down() {
			static const char* const held[] = {
				"", "\tshared_ptr<zhN> zha = new zhN(zhn + 20);\n", "\tzhN zhb = zhN(zhn + 30);\n", "\tarray<shared_ptr<zhN>> zhc = [new zhN(zhn + 40), zhp];\n",
				"\tvar zhd = {\"a\": new zhW(zhn + 50)};\n", "\tconst zhN& zhe = zhN(zhn + 60);\n", "\t{ zhN zhf = zhN(zhn + 70); }\n",
				"\tauto zhg = [zhh = new zhN(zhn + 80)]() { return zhh.id; };\n", "\tauto zhi = zhp;\n"};
			static const char* const given[] = {"zhp", "null", "new zhN(zhn + 90)", "zhn % 2 == 0 ? zhp : new zhN(zhn + 90)"};
			std::string locals;
			for (int k = 1; k < 9; ++k) { if (rng_.chance(20)) { locals += held[k]; } }
			const std::string call = std::string("return zhdown(zhn - 1, ") + given[rng_.below(4)] + ");";
			const std::string left = rng_.chance(30) ? "\tfor (auto zhj : [new zhN(zhn), new zhN(zhn + 10)]) { if (zhj.id % 2 == 0) { " + call + " } }\n" : "";
			return "int zhdown(int zhn, shared_ptr<zhN> zhp) {\n\tif (zhn <= 0) { zhlog += \".\"; return zhp == null ? 0 : zhp.id; }\n" + locals + left + "\t" + call + "\n}\n";
		}

		// the value a pass of a loop holds: a copy, a handle, a value yielded or converted for it, an entry
		std::string passes() {
			static const char* const heads[] = {
				"auto zhv : zhcs", "zhC zhv : zhcs", "auto& zhv : zhcs", "auto zhv : zhhs", "const auto& zhv : zhhs", "auto zhv : zhgen(3)", "const auto& zhv : zhgen(3)",
				"zhC zhv : [1, 2, 3]", "const zhC& zhv : [1, 2, 3]", "auto [zhk, zhv] : zhms", "auto& [zhk, zhv] : zhms"};
			static const char* const body[] = {
				"zhlog += `b${zhv.id}`;", "zhC zhz = zhC(zhv.id + 50);", "if (zhv.id % 2 == 0) { continue; }", "if (zhv.id % 3 == 0) { break; }",
				"if (zhhs.size() > 1) { zhhs.erase(0); }", "if (zhcs.size() < 6) { zhcs.push(zhC(zhcs.size() + 7)); }", "zhlog += \"e\";"};
			std::string out = "class zhC { int id = 0; zhC(int zhi) { id = zhi; zhlog += `+${id}`; } zhC(const zhC& zho) { id = zho.id + 100; zhlog += `*${id}`; } ~zhC() { zhlog += `~${id}`; } }\n"
			                  "coroutine shared_ptr<zhC> zhgen(int zhn) { for (int zhi = 1; zhi <= zhn; ++zhi) { yield make_shared<zhC>(zhi); zhlog += \"r\"; } }\n"
			                  "void zhpasses() {\n\tarray<zhC> zhcs = [zhC(1), zhC(2), zhC(3)];\n\tarray<shared_ptr<zhC>> zhhs = [make_shared<zhC>(4), make_shared<zhC>(5), make_shared<zhC>(6)];\n"
			                  "\tmap<string, zhC> zhms = {\"a\": zhC(7), \"b\": zhC(8)};\n";
			for (int loop = 0; loop < 3; ++loop) {
				out += std::string("\tzhlog += \"/\";\n\tfor (") + heads[rng_.below(static_cast<uint32_t>(std::size(heads)))] + ") {\n";
				for (const char* statement : body) { if (rng_.chance(40)) { out += std::string("\t\t") + statement + "\n"; } }
				out += "\t}\n";
			}
			return out + "\tzhlog += \"/\";\n}\n";
		}

		fuzz_rng rng_;
	};

} // namespace jai::fuzz
