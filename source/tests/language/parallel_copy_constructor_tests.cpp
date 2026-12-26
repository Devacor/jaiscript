// A copy of an instance made on a parallel region's chunk runs the class's copy constructor through the chunk's own constructor
// value, in the chunk's sandbox: the barrier walks the copy constructor of every class the region's objects can be
// (detail::copy_construct_instance, admit_region_extras). The engine's constructor value is one value every chunk would count.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <atomic>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_copy_constructor_tests : public suite {
public:
	parallel_copy_constructor_tests() : suite("Parallel Copy Constructors") {}

	static std::string run_on(bool vm, const std::string& script, size_t workers, bool reference = false) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		e->vm_reference_mode(reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string printed_on(bool vm, const std::string& script, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->execution_budget(0);
		e->parallel_thread_count(workers);
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		try { e->execute(script); } catch (const std::exception& ex) { return out->str() + "throw:" + ex.what(); }
		return out->str();
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{4} }) {
			const std::string tag = what + " (" + std::to_string(workers) + (workers == 1 ? " worker)" : " workers)");
			check_eq(expected, run_on(false, script, workers), tag + ": interpreter");
			check_eq(expected, run_on(true, script, workers), tag + ": vm");
			check_eq(expected, run_on(true, script, workers, true), tag + ": vm-reference");
		}
	}

	void forge_tests() override {
		test("a_copy_the_body_never_spells_runs_the_copy_constructor", [this]() {
			// the push copies its argument: no declaration or call in the body names V
			everywhere(R"JAI(
function bump(int a) -> int { return a + 1000; }
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = bump(o.x); } }
function f(V v) -> int { var out = []; out.push(v); return out[0].x; }
array<V> xs = [V(1), V(2), V(3), V(4), V(5), V(6), V(7), V(8)];
to_string(parallel_transform(xs, f))
)JAI", "[2001, 2002, 2003, 2004, 2005, 2006, 2007, 2008]", "a copy constructor that calls a function");
			everywhere(R"JAI(
int k = 1000;
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + k; } }
function f(V v) -> int { var out = []; out.push(v); return out[0].x; }
array<V> xs = [V(1), V(2), V(3), V(4), V(5), V(6), V(7), V(8)];
to_string(parallel_transform(xs, f))
)JAI", "[2001, 2002, 2003, 2004, 2005, 2006, 2007, 2008]", "a copy constructor that reads a global");
			everywhere(R"JAI(
int k = 1000;
int step() { return k; }
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o, int more = step()) { x = o.x + more; } }
function f(V v) -> int { var out = []; out.push(v); return out[0].x; }
array<V> xs = [V(1), V(2), V(3), V(4), V(5), V(6), V(7), V(8)];
to_string(parallel_transform(xs, f))
)JAI", "[2001, 2002, 2003, 2004, 2005, 2006, 2007, 2008]", "a copy constructor whose further parameter has a default that calls a function");
		});

		test("a_lane_that_returns_copies_builds_them_with_its_own_constructor", [this]() {
			everywhere(R"JAI(
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; } }
function row(int i) -> array<V> { array<V> out = []; out.push(V(i)); return out; }
array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
var rows = parallel_transform(xs, row);
string seen = "";
for (int i = 0; i < 8; ++i) { seen += to_string(rows[i][0].x) + " "; }
seen
)JAI", "1001 1002 1003 1004 1005 1006 1007 1008 ", "an array of instances per element");
		});

		test("a_base_class_copy_constructor_builds_a_derived_copy", [this]() {
			everywhere(R"JAI(
class B { public: int x = 0; B() {} B(const B& o) { x = o.x + 1000; } }
class D : B { public: int y = 5; D() {} D(int a) { x = a; } }
function f(D d) -> int { var out = []; out.push(d); return out[0].x + out[0].y; }
array<D> xs = [D(1), D(2), D(3), D(4)];
to_string(parallel_transform(xs, f))
)JAI", "[2006, 2007, 2008, 2009]", "the base's constructor, the derived class's fields");
		});

		test("a_copy_constructor_the_walk_refuses_never_runs_on_a_chunk", [this]() {
			const std::string script = R"JAI(
int copies = 0;
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; copies = copies + 1; } }
function f(V v) -> int { var out = []; out.push(v); return out[0].x; }
array<V> xs = [V(1), V(2), V(3), V(4)];
string seen = "";
try { seen = to_string(parallel_transform(xs, f)); } catch (e) { seen = "refused"; }
seen + " " + to_string(copies)
)JAI";
			everywhere(script, "refused 0", "a copy constructor that writes a global");
			const std::string raised = R"JAI(
int copies = 0;
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; copies = copies + 1; } }
function f(V v) -> int { var out = []; out.push(v); return out[0].x; }
array<V> xs = [V(1), V(2), V(3), V(4)];
to_string(parallel_transform(xs, f))
)JAI";
			const std::string text = "copy constructor of 'V' was not admitted in this parallel body (a body copies an instance whose copy constructor follows the body rules)";
			for (const bool vm : { false, true }) {
				const std::string got = run_on(vm, raised, 1);
				check(got.rfind("throw:", 0) == 0 && got.find(text) != std::string::npos, std::string(vm ? "vm" : "interpreter") + ": the copy raises its text (" + got + ")");
			}
		});

		// A region binds a by-value element as a call binds a by-value parameter: with the copy constructor
		test("a_regions_by_value_element_binding_runs_the_copy_constructor", [this]() {
			everywhere(R"JAI(
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; } }
function f(V v) -> int { return v.x; }
array<V> xs = [V(1), V(2)];
to_string(f(xs[0])) + " " + to_string(parallel_transform(xs, f)) + " " + to_string(xs[0].x)
)JAI", "1001 [1001, 1002] 1", "a call, then a region whose fn only reads its parameter");
		});

		test("a_by_value_loop_variable_is_copy_constructed_for_every_element", [this]() {
			everywhere(R"JAI(
class V { public: int x = 0; V() {} V(int x_) { x = x_; } V(const V& o) { x = o.x + 1000; } }
array<V> xs = [V(1), V(2)];
array<int> reads = [0, 0];
parallel_for (V v, int& o : xs, reads) { o = v.x; }
array<int> writes = [0, 0];
parallel_for (V v, int& o : xs, writes) { v.x = v.x + 1; o = v.x; }
array<int> wholes = [0, 0];
parallel_for (V v, int& o : xs, wholes) { V w = v; o = w.x; }
int serial = 0;
for (V v : xs) { serial += v.x; }
to_string(reads) + " " + to_string(writes) + " " + to_string(wholes) + " " + to_string(serial) + " " + to_string(xs[1].x)
)JAI", "[1001, 1002] [1002, 1003] [2001, 2002] 2003 2", "a body that reads, writes and copies its by-value loop variable");
		});

		// One copy as an element's turn starts and one end as it ends, on whichever chunk runs it: the lines of the serial loop
		test("a_by_value_loop_variable_lives_one_iteration_as_in_the_serial_loop", [this]() {
			const auto as_serial = [this](const std::string& element, const std::string& values, const std::string& spelled, const std::string& body) {
				const auto program = [&](const char* keyword) {
					return R"JAI(
class V { int x = 0; V(int a = 0) { x = a; } V(const V& o) { x = o.x + 100; print(`copy ${x}`); } ~V() { print(`end ${x}`); } }
class H { V v; int k = 0; H(int a) { v.x = a; k = a; } }
class G { int x = 0; G(int a) { x = a; } ~G() { print(`gone ${x}`); } }
void run() { array<)JAI" + element + "> xs = " + values + "; print(\"loop\"); " + keyword + " (" + spelled + " e : xs) { " + body + " } print(\"done\"); } run(); run();";
				};
				const std::string serial = printed_on(false, program("for"), 1);
				check_true(serial.find("throw:") == std::string::npos, serial);
				for (const size_t workers : { size_t{1}, size_t{4} }) {
					check_eq(serial, printed_on(false, program("parallel_for"), workers), program("parallel_for") + ": interpreter");
					check_eq(serial, printed_on(true, program("parallel_for"), workers), program("parallel_for") + ": vm");
				}
			};
			struct loop { const char *element, *values, *read; };
			for (const loop& l : { loop{"V", "[V(1), V(2), V(3), V(4), V(5)]", "e.x"}, loop{"H", "[H(1), H(2), H(3), H(4), H(5)]", "e.v.x"}, loop{"G", "[G(1), G(2), G(3), G(4), G(5)]", "e.x"},
			                       loop{"shared_ptr<G>", "[make_shared<G>(1), make_shared<G>(2), make_shared<G>(3)]", "e.x"}, loop{"int", "[1, 2, 3, 4, 5]", "e"} }) {
				for (const std::string spelled : { "auto", "var", l.element }) {
					for (std::string body : { "print(@R);", "@R = @R * 10; print(@R);", "if (@R % 2 == 0) { continue; } print(@R);", "auto c = e; print(@R);", "for (int j = 0; j < 2; ++j) { if (j == 1) { print(@R + j); } }" }) {
						for (size_t at = body.find("@R"); at != std::string::npos; at = body.find("@R")) { body.replace(at, 2, l.read); }
						as_serial(l.element, l.values, spelled, body);
					}
				}
			}
			for (const char* spelled : { "auto", "var" }) {   // elements without a static type: each one's own, whichever its chunk ran before
				for (const char* body : { "print(e);", "e = \"x\"; print(e);", "e = [e, e]; print(e);" }) { as_serial("var", "[1, \"b\", 3.5, true, [4], V(6)]", spelled, body); }
			}
		});

		test("a_regions_constructor_chunks_compile_at_its_barrier", [this]() {
			// each worker's constructor chunks (a prologue ahead of the body) compile on the engine's thread at the barrier: a worker that
			// compiled its own at its first construction made the chunk count hang on how many workers the schedule woke
			const char* script = R"JAI(
string PREFIX = "hit-";
class Vec { float x = 0.0; float y = 0.0; Vec() {} Vec(float a, float b) { x = a; y = b; } }
class Hit { int ray = -1; Vec at; string tag = PREFIX; Hit() {} Hit(int r, float d) { ray = r; at = Vec(d, d * 2.0); tag = tag + to_string(r); } }
array<Hit> hits = [Hit(), Hit(), Hit(), Hit(), Hit(), Hit(), Hit(), Hit()];
parallel_for (int r = 0; r < 8; r++) { hits[r] = Hit(r, r * 0.5); }
hits[7].tag + " " + to_string(hits[7].at.y)
)JAI";
			for (int run = 0; run < 4; ++run) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(backend_type::vm);
				stdlib::register_all(*e);
				e->execution_budget(0);
				e->parallel_thread_count(4);
				const std::thread::id engine_thread = std::this_thread::get_id();
				auto off_thread = std::make_shared<std::atomic<int>>(0);
				e->disassembly_sink([off_thread, engine_thread](const std::string&, const std::string&) { if (std::this_thread::get_id() != engine_thread) { ++*off_thread; } });
				check_eq(std::string("hit-7 7.0"), e->execute(script).to_string(), "the region's result");
				check_eq(0, off_thread->load(), "chunks a worker compiled inside the region, run " + std::to_string(run));
			}
		});
	}
};

}

using parallel_copy_constructor_tests = jai::foundry::tests::parallel_copy_constructor_tests;
FOUNDRY_REGISTER(parallel_copy_constructor_tests)
