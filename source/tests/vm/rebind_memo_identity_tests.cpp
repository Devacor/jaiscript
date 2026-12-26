// An element alias's memo of a loop (the field slots its sites found for the element's class) belongs to one compiled chunk: when the
// chunk compiles again in place (a grafted callee bound to another body moves the loops of its caller), on the main thread or in a
// parallel region's workers, or another chunk takes a freed chunk's address (a later top-level unit of one engine, a lambda compiled
// after earlier lambdas' chunks were retired), a loop at the memo's copy position reads its own fields, never the earlier loop's. Each case holds the vm and the vm-reference backend to the interpreter,
// the element class boxed and inline.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class rebind_memo_identity_tests : public suite {
public:
	rebind_memo_identity_tests() : suite("Rebind Memo Identity") {}

	enum class form { interpreter, vm, vm_reference };

	static std::string run_on(form a_form, const std::vector<std::string>& a_units, size_t a_workers = 0) {
		auto e = jai::foundry::make_default_engine();
		if (a_workers) { e->parallel_thread_count(a_workers); }
		e->set_backend(a_form == form::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_form == form::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		std::string result;
		for (const std::string& unit : a_units) {
			try { result += e->execute(unit).to_string(); } catch (const std::exception& ex) { result += std::string("throw:") + ex.what(); }
			result += ";";
		}
		return result;
	}

	void agrees(const std::vector<std::string>& a_units, const std::string& a_expected, const std::string& a_what, size_t a_workers = 0) {
		check_eq(a_expected, run_on(form::interpreter, a_units, a_workers), a_what + ": the interpreter");
		check_eq(a_expected, run_on(form::vm, a_units, a_workers), a_what + ": the vm");
		check_eq(a_expected, run_on(form::vm_reference, a_units, a_workers), a_what + ": the vm's reference mode");
	}

	static std::string element(bool a_boxed) {
		return std::string("class P { int x = 0; int y = 0; ") + (a_boxed ? "string tag = \"t\"; " : "") + "P(int a, int b) { x = a; y = b; } }\n";
	}

	void forge_tests() override {
		test("a_caller_compiled_again_in_place_reads_its_second_loops_own_field", [this]() {
			// walk's first loop reads x; a grafted h bound to another body compiles walk again in place, and its second loop's alias moves
			// to the first loop's copy position
			for (const bool boxed : {true, false}) {
				const std::string first = element(boxed) +
					"int h(int v) { return v + 1; }\n"
					"int walk(array<P>& a, int mode) { int s = 0; if (mode == 0) { for (P& p : a) { s = s + p.x; s = s + 1; s = s + 2; } } else { for (P& p : a) { s = s + p.y; } } if (mode == 2) { s = h(s) + h(s); } return s; }\n"
					"array<P> ps = [P(1, 10), P(2, 20)];\nwalk(ps, 0);";
				agrees({first, "int h(int v) { return v + 2; }\nwalk(ps, 1);"}, "9;30;", boxed ? "boxed" : "inline");
			}
		});

		test("a_walk_in_parallel_regions_and_between_them_reads_its_second_loops_own_field_after_its_callee_is_rebound", [this]() {
			// the walk runs in a region's workers and on the main thread, then h is bound to another body between two regions
			for (const bool boxed : {true, false}) {
				const std::string first = element(boxed) +
					"int h(int v) { return v + 1; }\n"
					"int walk(const array<P>& a, int mode) { int s = 0; if (mode == 0) { for (const P& p : a) { s = s + p.x; s = s + 1; s = s + 2; } } else { for (const P& p : a) { s = s + p.y; } } if (mode == 2) { s = h(s) + h(s); } return s; }\n"
					"array<P> ps = [P(1, 10), P(2, 20)];\narray<int> out = [0, 0, 0, 0, 0, 0, 0, 0];\n"
					"parallel_for (int i = 0; i < out.size(); ++i) { out[i] = walk(ps, 0); }\nto_string(out) + \" \" + to_string(walk(ps, 0));";
				const std::string second = "int h(int v) { return v + 2; }\nint s = walk(ps, 1);\n"
					"parallel_for (int i = 0; i < out.size(); ++i) { out[i] = walk(ps, 1); }\nto_string(s) + \" \" + to_string(out);";
				for (const size_t workers : {size_t{1}, size_t{2}, size_t{8}}) {
					agrees({first, second}, "[9, 9, 9, 9, 9, 9, 9, 9] 9;30 [30, 30, 30, 30, 30, 30, 30, 30];",
					       std::string(boxed ? "boxed" : "inline") + " under " + std::to_string(workers) + " workers", workers);
				}
			}
		});

		test("a_later_unit_whose_loop_sits_where_an_earlier_units_did_reads_its_own_field", [this]() {
			// two top-level units of one engine, each a loop over the same class's elements at the same copy position, reading different fields
			for (const bool boxed : {true, false}) {
				const std::string setup = element(boxed) + "array<P> ps = [P(1, 10), P(2, 20)];\n0;";
				agrees({setup, "int s = 0; for (P& p : ps) { s = s + p.x; } s;", "int s = 0; for (P& p : ps) { s = s + p.y; } s;",
				        "int s = 0; for (P& p : ps) { s = s + p.x; } s;"}, "0;3;30;3;", boxed ? "boxed" : "inline");
			}
		});

		test("a_lambda_compiled_after_earlier_lambdas_chunks_were_freed_reads_its_own_field_at_every_depth", [this]() {
			// seventy lambdas each walk at its own call depth (a memo a call record), a unit of seventy more cache entries lets the backend
			// free their chunks, and one new lambda reading the other field then walks at every depth, wherever its chunk was allocated
			for (const bool boxed : {true, false}) {
				const std::string walk_of = "[](array<P>& a) { int s = 0; for (P& p : a) { s = s + p.";
				std::string first = "int t = 0; ", filler;
				for (int i = 0; i < 70; ++i) {
					first += "t = t + at(" + std::to_string(i) + ", " + walk_of + "x; } return s; }); ";
					filler += "{ var q = [](int v) { return v + " + std::to_string(i) + "; }; } ";
				}
				const std::string setup = element(boxed) + "array<P> ps = [P(1, 10), P(2, 20)];\nint at(int d, var f) { if (d == 0) { return f(ps); } return at(d - 1, f); }\n0;";
				const std::string last = "var g = " + walk_of + "y; } return s; };\nint wrong = 0;\nfor (int d = 0; d < 70; ++d) { if (at(d, g) != 30) { wrong = wrong + 1; } }\nwrong;";
				agrees({setup, first + "t;", filler + "0;", last}, "0;210;0;0;", boxed ? "boxed" : "inline");
			}
		});

		test("a_unit_past_the_purge_of_expired_programs_reads_its_own_field", [this]() {
			// the backend frees its expired top-level units' storage in steps (at 64, 128 units): the units on either side of each step
			// walk the same array at the same copy position and read different fields
			for (const bool boxed : {true, false}) {
				std::vector<std::string> units{element(boxed) + "array<P> ps = [P(1, 10), P(2, 20)];\n0;"};
				std::string expected = "0;";
				for (int i = 0; i < 140; ++i) {
					units.push_back(std::string("int s") + std::to_string(i) + " = 0; for (P& p : ps) { s" + std::to_string(i) + " = s" + std::to_string(i) + " + p." + (i % 2 ? "y" : "x") + "; } s" + std::to_string(i) + ";");
					expected += i % 2 ? "30;" : "3;";
				}
				agrees(units, expected, boxed ? "boxed" : "inline");
			}
		});
	}
};

}

using rebind_memo_identity_tests = jai::foundry::tests::rebind_memo_identity_tests;
FOUNDRY_REGISTER(rebind_memo_identity_tests)
