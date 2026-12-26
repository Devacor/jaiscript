// A method's bare name finds a member the receiver's class declares before the program scope. The vm reads a program-scope const the
// class hierarchy proves no member takes as a constant, and gives the read back when that changes: a class defined or reloaded (a later
// execute, an import inside a running frame), the const declared again. Every row runs on the interpreter, the vm and vm-reference.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class proven_program_read_tests : public suite {
public:
	proven_program_read_tests() : suite("Proven Program Reads") {}

	enum class mode { interp, vm, vm_reference };

	static std::shared_ptr<engine> engine_for(mode m) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::vm_reference) { e->vm_reference_mode(true); }
		e->import_recheck_interval(0);
		stdlib::register_all(*e);
		return e;
	}

	// each step's result joined by '|'; a step that throws ends the run with its text
	static std::string run_steps(mode m, const std::vector<std::string>& steps) {
		auto e = engine_for(m);
		std::string result;
		for (const std::string& step : steps) {
			try {
				const script_value v = e->execute(step);
				if (!v.is_null()) { result += (result.empty() ? "" : "|") + v.to_string(); }
			} catch (const std::exception& ex) { result += std::string("|throw:") + ex.what(); break; }
		}
		return result;
	}

	void rows(const std::vector<std::string>& steps, const std::string& expected, const std::string& what) {
		check_eq(expected, run_steps(mode::interp, steps), what + ": the interpreter");
		check_eq(expected, run_steps(mode::vm, steps), what + ": the vm");
		check_eq(expected, run_steps(mode::vm_reference, steps), what + ": vm-reference");
	}

	static std::string write_file(const std::string& name, const std::string& text) {
		const std::filesystem::path p = std::filesystem::temp_directory_path() / name;
		std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
		return p.generic_string();
	}

	// every operand form a method's read of a program-scope const takes: a LOAD, a typed op's right and left side, a fused compare, a
	// fused binary, a graft of a method that reads it
	static constexpr const char* k_class_body = R"JAI(
	int v = 4;
	int store() { v = K; return v; }
	int andr() { return v & MASK; }
	int subl() { return MASK - v; }
	int cmp() { if (v == K) { return 1; } return 0; }
	bool ne() { return v != K; }
	int via() { return andr() + cmp(); }
	string row() { int s = store(); return to_string(s) + "," + to_string(andr()) + "," + to_string(subl()) + "," + to_string(cmp()) + "," + to_string(ne()) + "," + to_string(via()); }
)JAI";

	static std::string base_class() { return std::string("class B {\npublic:\n") + k_class_body + "}\n"; }
	static std::string warm() { return "string w = \"\"; for (int i = 0; i < 4; ++i) { w = b.row(); } w;"; }

	void forge_tests() override {
		test("a_derived_object_answers_with_its_members", [this]() {
			rows({R"JAI(
int x = 5;
function helper() -> string { return "program"; }
class Base {
public:
	int own = 1;
	int read_x() { return x; }
	string call_helper() { return helper(); }
	string speak() { return "base"; }
	string call_speak() { return speak(); }
	int read_own() { return own; }
	int lambda_x() { auto l = [this]() { return x; }; return l(); }
	coroutine int co_x() { yield x; }
	int static_x() { return sx(); }
	static int sx() { return x; }
}
class Derived : Base {
public:
	int x = 9;
	static int s = 0;
	string helper() { return "derived"; }
	string speak() override { return "derived"; }
}
Derived d = Derived();
var c = d.co_x();
string r = "";
for (int i = 0; i < 3; ++i) { r = to_string(d.read_x()) + " " + d.call_helper() + " " + d.call_speak() + " " + to_string(d.read_own()) + " " + to_string(d.lambda_x()) + " " + to_string(d.static_x()); }
r + " " + to_string(c.next());
)JAI"}, "9 derived derived 1 9 5 9", "the receiver's members first");
		});

		test("a_subclass_declared_later_takes_the_name", [this]() {
			const std::string head = "const int K = 5;\nconst int MASK = 6;\n" + base_class() + "B b = B();\n";
			rows({head, warm(), R"JAI(
class D : B { public: int K = 9; int MASK = 1; }
D d = D();
d.row() + " " + b.row();
)JAI", "d.row() + \" \" + b.row();"}, "5,4,1,1,false,5|9,1,-8,1,false,2 5,4,1,1,false,5|9,1,-8,1,false,2 5,4,1,1,false,5",
			     "a later execute");
		});

		test("a_reload_gives_the_class_the_name", [this]() {
			const std::string head = "const int K = 5;\nconst int MASK = 6;\n" + base_class() + "B b = B();\n";
			const std::string reloaded = std::string("class B {\npublic:\n\tint K = 7;\n") + k_class_body + "}\n";
			rows({head, warm(), reloaded, "b.row();"}, "5,4,1,1,false,5|7,6,-1,1,false,7", "the receiver's class reloaded with a field of the name");
		});

		test("a_running_frame_sees_it_at_its_next_instruction", [this]() {
			// the reads after the call folded on the calls before it: the frame that reloads its own receiver's class reads the new member
			const std::string body = std::string(k_class_body) + "\tint across(bool reload) { int a = MASK - K; if (reload) { again(); } int b = MASK - K; return a * 100 + b; }\n";
			const std::string module = write_file("jai_proven_reads_reload.jai", std::string("class B {\npublic:\n\tint K = 7;\n") + body + "}\n");
			const std::string head = "const int K = 5;\nconst int MASK = 6;\nfunction again() { import \"" + module + "\"; }\n" +
			                         "class B {\npublic:\n" + body + "}\nB b = B();\n";
			rows({head, warm(), "b.across(false) + b.across(false);", "b.across(true);", "b.row();"}, "5,4,1,1,false,5|202|99|7,6,-1,1,false,7", "a reload inside the method");
		});

		test("the_const_declared_again", [this]() {
			const std::string path = write_file("jai_proven_reads_k.jai", "const int K = 5;\nconst int MASK = 6;\n");
			const std::string head = "import \"" + path + "\";\n" + base_class() + "B b = B();\n" +
			                         "function again() { import \"" + path + "\"; }\n";
			// each rewrite gets a stamp later than every earlier one, so two same-size saves in one file-time tick still differ
			const auto base = std::filesystem::file_time_type::clock::now();
			int tick = 0;
			auto rerun = [path, base, &tick]() { std::filesystem::last_write_time(path, base + std::chrono::seconds(2 * ++tick)); };
			// the file changes between the warm-up and the import that runs it again: a same-unit re-run with new values
			check_eq(std::string("5,4,1,1,false,5"), run_steps(mode::interp, {head, warm()}), "the warm-up");
			for (mode m : {mode::interp, mode::vm, mode::vm_reference}) {
				write_file("jai_proven_reads_k.jai", "const int K = 5;\nconst int MASK = 6;\n");
				auto e = engine_for(m);
				e->execute(head);
				const std::string warmed = e->execute(warm()).to_string();
				write_file("jai_proven_reads_k.jai", "const int K = 66;\nconst int MASK = 70;\n");
				rerun();
				e->execute("again();");
				const std::string after = e->execute("b.row();").to_string();
				write_file("jai_proven_reads_k.jai", "const int K = 77;\nconst int MASK = 70;\n");
				rerun();
				const std::string across = e->execute("class C : B { public: int across(bool rerun) { int a = MASK - K; if (rerun) { again(); } int b = MASK - K; return a * 1000 + b; } } C c = C(); c.across(false); c.across(false); c.across(true);").to_string();
				const std::string shadowed = e->execute("const int K = 8; b.row();").to_string();
				check_eq(std::string("5,4,1,1,false,5 66,66,4,1,false,67 3993 8,0,62,1,false,1"), warmed + " " + after + " " + across + " " + shadowed,
				         std::string("a re-run of the const's unit, inside a running frame too, and another unit's K (a forward reference reads the newest): ") +
				         (m == mode::interp ? "the interpreter" : m == mode::vm ? "the vm" : "vm-reference"));
			}
		});
	}
};

}
using proven_program_read_tests = jai::foundry::tests::proven_program_read_tests;
FOUNDRY_REGISTER(proven_program_read_tests)
