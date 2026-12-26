#pragma once

// The value-return shapes: a method returns a local of a plain value class (scalar fields, or nested value-class fields), and the caller
// reads one field of the call, declares a local from it, or passes it on; a callee whose local prints in its destructor (C++ order: the
// destructor runs before the caller reads), another unit's execute inside the callee redefining the returned class (a field more, or a
// constructor that is no field-by-field plan), and the control classes that must stay boxed (a field with a destructor, a shared_ptr
// field). The reload band carries the shapes in a share of its programs; their own RNG stream leaves the band's draws as they were.

#include "fuzz_harness.hpp"

#include <string>

namespace jai::fuzz {

	inline std::string value_return_section(uint64_t seed) {
		fuzz_rng rng(mix64(seed + 0x2545F4914F6CDD1DULL));
		enum consumer { field_read, nested_read, declaration, passed_on };
		enum twist { plain, loud_callee, add_field, unplanned_ctor, guarded_field, shared_field };
		const auto use = static_cast<consumer>(rng.below(4));
		const auto tw = static_cast<twist>(rng.below(6));
		const int steps = static_cast<int>(rng.range(3, 7));
		const int at = static_cast<int>(rng.range(1, steps - 1));
		const int base = static_cast<int>(rng.range(1, 9));

		std::string entry_fields = "int priority = 0; int cell = 0;";
		if (tw == guarded_field) entry_fields += " yvL guard = yvL(3);";
		if (tw == shared_field) entry_fields += " shared_ptr<yvV> keep = make_shared<yvV>();";
		const std::string entry_ctor = "yvP(int p, int c) { priority = p; cell = c; }";
		std::string out = "string yvlog = \"\";\nbool yvdone = false;\n";
		out += "class yvL { int v = 0; yvL(int a) { v = a; } ~yvL() { yvlog += `~${v}`; } }\n";
		out += "class yvV { float a = 1.0; float b = 2.0; float c = 3.0; }\n";
		out += "class yvH { float t = 0.0; yvV n = yvV(); yvV p = yvV(); int id = 0; }\n";
		out += "class yvP { " + entry_fields + " " + entry_ctor + " }\n";
		out += "int yvclamp(int v) { return v > 50 ? 50 : v; }\n";

		std::string redefine;
		if (tw == add_field) redefine = "class yvP { " + entry_fields + " int extra = 9; " + entry_ctor + " }";
		if (tw == unplanned_ctor) redefine = "class yvP { " + entry_fields + " yvP(int p, int c) { cell = c * 2; priority = yvclamp(p); } }";
		const std::string reload = redefine.empty() ? std::string()
		                         : "if (i == " + std::to_string(at) + " && !yvdone) { yvdone = true; yvlog += zr_exec(\"" + redefine + "\\n\"); } ";
		out += "class yvS { array<yvP> items; float k = 1.5;\n"
		       "\tyvP peek(int i) { " + std::string(tw == loud_callee ? "yvL l = yvL(i); " : "") + reload + "yvP top = items[i % items.size()]; return top; }\n"
		       "\tyvH probe(int i) { yvH h; h.t = k * i; h.n.a = h.n.a + i; h.p.c = h.p.c * 2.0; h.id = i; " + reload + "return h; }\n}\n";
		out += "float yvuse(yvP e, yvH h) { return e.cell + e.priority + h.t + h.n.a + h.p.c; }\n";
		// the unboxed return wants the call's receiver a local of the running function
		const std::string fill = "yvS yvs = yvS(); for (int q = 0; q < 3; ++q) { yvs.items.push(yvP(q + " + std::to_string(base) + ", q * 10 + 5)); } ";

		std::string body;
		switch (use) {
			case field_read: body = "int c = yvs.peek(i).cell; int p = yvs.peek(i).priority; t += c + p; yvlog += \"r\";"; break;
			case nested_read: body = "float a = yvs.probe(i).n.a; float c = yvs.probe(i).p.c; t += a + c + yvs.probe(i).t;"; break;
			case declaration: body = "yvP e = yvs.peek(i); yvH h = yvs.probe(i); t += e.cell + h.n.a + h.id;"; break;
			case passed_on: body = "t += yvuse(yvs.peek(i), yvs.probe(i));"; break;
		}
		out += "string yvrun(int n) { " + fill + "float t = 0.0; for (int i = 0; i < n; ++i) { " + body + " } return `${t}|${yvs.items}`; }\n";
		out += "yrout = yrout + \"#\" + yvrun(" + std::to_string(steps) + ") + \"|\" + yvlog;\n";
		return out;
	}

} // namespace jai::fuzz
