#pragma once

// Receiver band: a method's loop reads and writes its receiver's int and var fields by their bare names and as `this.name` while another
// name in the same loop may be the receiver itself: a reference parameter, a shared_ptr parameter, or the array the receiver is an element
// of (a range-for variable or an indexed alias over it). Each call draws whether the other name is the receiver or another object, so a
// block that holds the fields in cells meets both. Its own RNG stream and name prefix `zw`: the main program's draws are unchanged. Under
// the block-shapes switch. The result is a string.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	class receiver_band {
	public:
		explicit receiver_band(uint64_t seed) : rng_(mix64(seed + 0x9E3779B97F4A7C15ULL * 31)) {}

		bool roll() { return rng_.chance(35); }

		std::string emit() {
			static constexpr const char* const fields[] = { "zwa", "zwb", "zwv" };
			static constexpr const char* const ops[] = { " += ", " -= ", " = " };
			auto field = [&]() { return std::string(fields[rng_.below(3)]); };
			auto constant = [&]() { return std::to_string(rng_.range(1, 9)); };
			// one statement of the loop: a store or a read through the other name (zwo), the bare name or this.name
			auto statement = [&]() -> std::string {
				const std::string f = field();
				switch (rng_.below(8)) {
				case 0: return "zwo." + f + ops[rng_.below(3)] + constant() + ";";
				case 1: return f + ops[rng_.below(3)] + constant() + ";";
				case 2: return "this." + f + ops[rng_.below(2)] + constant() + ";";
				case 3: return "zws = (zws * 3 + " + f + ") % 100003;";
				case 4: return "zws = (zws * 5 + zwo." + f + ") % 100003;";
				case 5: return "++zwo." + f + ";";
				case 6: return "if (zwo." + f + " > " + f + ") { zws += 1; } else { " + field() + " += 1; }";
				default: return "zws = (zws * 7 + this." + f + " + zwk) % 100003;";
				}
			};
			std::string body;
			const int count = static_cast<int>(rng_.range(3, 6));
			for (int k = 0; k < count; ++k) { body += " " + statement(); }
			const int form = static_cast<int>(rng_.below(4));   // 0 a reference, 1 a handle, 2 a range over the receiver's array, 3 an indexed alias over it
			std::string out = "class zwP {\n\tint zwa = " + constant() + ";\n\tint zwb = " + constant() + ";\n\tvar zwv = " + constant() + ";\n";
			if (form == 0) { out += "\tint zwm(zwP& zwo, int zwn) { int zws = 0; for (int zwk = 0; zwk < zwn; ++zwk) {" + body + " } return zws; }\n"; }
			else if (form == 1) { out += "\tint zwm(shared_ptr<zwP> zwo, int zwn) { int zws = 0; for (int zwk = 0; zwk < zwn; ++zwk) {" + body + " } return zws; }\n"; }
			else if (form == 2) { out += "\tint zwm(array<zwP>& zwes, int zwn) { int zws = 0; int zwk = 0; for (zwP& zwo : zwes) {" + body + " ++zwk; } return zws + zwn; }\n"; }
			else { out += "\tint zwm(array<zwP>& zwes, int zwn) { int zws = 0; for (int zwk = 0; zwk < zwes.size(); ++zwk) { zwP& zwo = zwes[zwk];" + body + " } return zws + zwn; }\n"; }
			out += "}\nint zwout = 0;\n";
			const int n = static_cast<int>(rng_.range(4, 9));
			const int rounds = static_cast<int>(rng_.range(2, 4));
			if (form == 0) {
				out += "zwP zwx; zwP zwy;\n";
				for (int r = 0; r < rounds; ++r) { out += std::string("zwout = (zwout * 31 + zwx.zwm(") + (rng_.chance(50) ? "zwx" : "zwy") + ", " + std::to_string(n) + ")) % 1000003;\n"; }
				out += "to_string(zwout) + \" \" + to_string(zwx.zwa) + \" \" + to_string(zwx.zwb) + \" \" + to_string(zwx.zwv) + \" \" + to_string(zwy.zwa) + \" \" + to_string(zwy.zwv);\n";
			} else if (form == 1) {
				out += "shared_ptr<zwP> zwx = make_shared<zwP>(); shared_ptr<zwP> zwy = make_shared<zwP>();\n";
				for (int r = 0; r < rounds; ++r) { out += std::string("zwout = (zwout * 31 + zwx.zwm(") + (rng_.chance(50) ? "zwx" : "zwy") + ", " + std::to_string(n) + ")) % 1000003;\n"; }
				out += "to_string(zwout) + \" \" + to_string(zwx.zwa) + \" \" + to_string(zwx.zwb) + \" \" + to_string(zwx.zwv) + \" \" + to_string(zwy.zwa) + \" \" + to_string(zwy.zwv);\n";
			} else {
				out += "array<zwP> zwes; for (int zwi = 0; zwi < " + std::to_string(n) + "; ++zwi) { zwes.push(zwP()); }\nzwP zwz;\n";
				for (int r = 0; r < rounds; ++r) { out += std::string("zwout = (zwout * 31 + ") + (rng_.chance(60) ? "zwes[" + std::to_string(rng_.below(static_cast<uint32_t>(n))) + "]" : "zwz") + ".zwm(zwes, " + std::to_string(r) + ")) % 1000003;\n"; }
				out += "for (int zwi = 0; zwi < " + std::to_string(n) + "; ++zwi) { zwout = (zwout * 13 + zwes[zwi].zwa + zwes[zwi].zwb + zwes[zwi].zwv) % 1000003; }\nto_string(zwout) + \" \" + to_string(zwz.zwa) + \" \" + to_string(zwz.zwv);\n";
			}
			return out;
		}

	private:
		fuzz_rng rng_;
	};

} // namespace jai::fuzz
