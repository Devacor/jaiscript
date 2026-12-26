// The serial vm's fast paths run on workers through each worker's own rows of the shared chunks: call-site callees, inline
// guards, method grafts, constructors entered in the loop, this-field stores in methods. Each case holds both backends to one
// result and to the serial loop's, across regions and across a redefinition between them.
#include "../agreed_answer.hpp"
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace parallel_lanes_hosts {
	struct gauge { int64_t n = 0; gauge() = default; explicit gauge(int64_t a_n) : n(a_n) {} };
}

namespace jai::foundry::tests {

class parallel_lanes_tests : public suite {
public:
	parallel_lanes_tests() : suite("Parallel Lanes") {}

	static std::string run(bool vm, size_t workers, const std::vector<std::string>& steps) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
		stdlib::register_all(*e);
		e->parallel_thread_count(workers);
		std::string result;
		for (const auto& step : steps) {
			try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
		}
		return result;
	}

	// each step's value on both backends with 1 and 4 workers: one answer everywhere, and it is the expected one when given
	void same_everywhere(const std::vector<std::string>& steps, const std::string& expected, const std::string& what) {
		const std::string reference = run(false, 1, steps);
		check_answer(expected, reference, what + ": the value");
		for (size_t workers : { size_t(1), size_t(4) }) {
			for (bool vm : { false, true }) {
				check_eq(reference, run(vm, workers, steps), what + (vm ? " (vm, " : " (interpreter, ") + std::to_string(workers) + " workers)");
			}
		}
	}

	// the VM in registers with one worker, whose own counters a body reads through count(what)
	static std::shared_ptr<engine> counting_engine() {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(backend_type::vm);
		detail::engine_access::register_vm(*e, true);
		stdlib::register_all(*e);
		e->parallel_thread_count(1);
		e->add_function("count", [host = e.get()](const std::string& what) {
			const auto counters = detail::engine_access::calling_backend(*host)->cells_counters();
			return static_cast<int64_t>(what == "places" ? counters.element_places : what == "operators" ? counters.class_operator_frames : what == "general" ? counters.general_named_calls :
			                            what == "constructions" ? counters.frameless_constructions + counters.lean_constructions : counters.name_rows_filled);
		});
		return e;
	}

	void forge_tests() override {
		test("a_workers_call_rows_follow_a_redefinition_between_regions", [this]() {
			same_everywhere({ R"JAI(
function sq(int x) -> int { return x * x; }
function cube(int x) -> int { return x * x * x; }
function body(var& v) -> void { int acc = 0; for (int k = 0; k < 6; ++k) { if (v % 3 == 0) { acc = acc + cube(k + v % 5); } else { acc = acc + sq(k + v % 5); } } v = acc; }
function serial(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } for (auto& v : xs) { body(v); } return to_string(xs); }
function par(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } parallel_for (auto& v : xs) { body(v); } return to_string(xs); }
0;)JAI", "par(300) == serial(300);", "par(300) == serial(300);", "function sq(int x) -> int { return x + 1000; } 0;", "par(300) == serial(300);" },
				"0|true|true|0|true|", "callee rows");
		});

		test("field_layouts_and_declared_types_follow_redefinitions_under_many_workers", [this]() {
			// each round redefines the class (a field added or retyped, so the layout and its declared-type table move) and runs a region
			// that stores into typed fields from every worker: the workers read the tables the definition built, never build them
			std::vector<std::string> steps{ R"JAI(
class P { int a = 0; float b = 0.0; }
function par(int n) -> float { array<P> ps = []; for (int i = 0; i < n; ++i) { ps.push(P()); } parallel_for (auto& p : ps) { for (int k = 0; k < 8; ++k) { p.a = p.a + k; p.b = p.b + 0.5; } } float s = 0.0; for (auto& p : ps) { s = s + p.a + p.b; } return s; }
0;)JAI" };
			std::string expected = "0|";
			for (int round = 0; round < 24; ++round) {
				steps.push_back(round % 2 == 0 ? "class P { int a = 0; float b = 0.0; int c" + std::to_string(round) + " = 1; } 0;" : "class P { int a = 0; float b = 0.0; } 0;");
				steps.push_back("par(512);");
				expected += "0|16384.0|";
			}
			for (int repeat = 0; repeat < 4; ++repeat) {
				for (bool vm : { false, true }) { check_eq(expected, run(vm, 8, steps), std::string("typed field stores across redefinitions (") + (vm ? "vm" : "interpreter") + ")"); }
			}
		});

		test("a_workers_method_graft_follows_a_class_reload_between_regions", [this]() {
			same_everywhere({ R"JAI(
class V { float x = 0.0; float y = 0.0; function len2() -> float { return x * x + y * y; } }
function fill(int n) -> array<V> { array<V> vs = []; for (int i = 0; i < n; ++i) { V v = V(); v.x = i % 7; v.y = i % 5; vs.push(v); } return vs; }
function serial(int n) -> float { array<V> vs = fill(n); float s = 0.0; for (auto& v : vs) { for (int k = 0; k < 4; ++k) { v.x = v.x + v.len2() * 0.001; } s = s + v.x; } return s; }
function par(int n) -> float { array<V> vs = fill(n); parallel_for (auto& v : vs) { for (int k = 0; k < 4; ++k) { v.x = v.x + v.len2() * 0.001; } } float s = 0.0; for (auto& v : vs) { s = s + v.x; } return s; }
0;)JAI", "par(400) == serial(400);", "par(400) == serial(400);",
				"class V { float x = 0.0; float y = 0.0; function len2() -> float { return x - y; } } 0;", "par(400) == serial(400);", "par(400) == serial(400);" },
				"0|true|true|0|true|true|", "method grafts");
		});

		test("constructions_in_a_body_enter_their_constructors_in_the_loop", [this]() {
			same_everywhere({ R"JAI(
class P { float x = 0.0; float y = 1.5; }
class Q { float a; float b; int made = 7; Q(float a0, float b0) { a = a0; b = b0 * 2.0; } function len2() -> float { return a * a + b * b; } }
class R { Q q = Q(0.0, 0.0); int k = 0; R(int n) { q = Q(n, n + 1); k = n; } }
function body(var& v) -> void {
	float s = 0.0;
	for (int k = 0; k < 6; ++k) { P p = P(); p.x = k; Q q = Q(p.x, p.y + v % 3); R r = R(k + v % 4); s = s + q.len2() + r.q.b + r.k + q.made; }
	v = math::itrunc(s);
}
function serial(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } for (auto& v : xs) { body(v); } return to_string(xs); }
function par(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } parallel_for (auto& v : xs) { body(v); } return to_string(xs); }
0;)JAI", "par(200) == serial(200);", "par(5);" },
				"", "constructors");
		});

		test("inherited_methods_run_on_elements_and_on_objects_a_body_makes", [this]() {
			same_everywhere({ R"JAI(
class Base { float x = 1.0; function twice() -> float { return x * 2.0; } function bump() -> void { x = x + 1.0; } }
class D : Base { float y = 0.5; function sum() -> float { return this.twice() + y; } }
class E : Base { int k = 3; }
function fill(int n) -> array<D> { array<D> ds = []; for (int i = 0; i < n; ++i) { D d = D(); d.x = i % 9; d.y = i % 4; ds.push(d); } return ds; }
function serial(int n) -> float { array<D> ds = fill(n); float s = 0.0; for (auto& d : ds) { d.bump(); E e = E(); e.x = d.y; e.bump(); s = s + d.sum() + e.twice() + e.k; } return s; }
function par(int n) -> float {
	array<D> ds = fill(n); array<float> out = []; for (int i = 0; i < n; ++i) { out.push(0.0); }
	parallel_for (auto& d, auto& o : ds, out) { d.bump(); E e = E(); e.x = d.y; e.bump(); o = d.sum() + e.twice() + e.k; }
	float s = 0.0; for (auto& o : out) { s = s + o; } return s;
}
0;)JAI", "par(200) == serial(200);", "par(200) == serial(200);" },
				"0|true|true|", "inherited methods");
		});

		test("class_operators_run_through_their_pins_on_workers", [this]() {
			same_everywhere({ R"JAI(
class V2 {
	float x = 0.0; float y = 0.0;
	V2 operator+(V2 o) { V2 r; r.x = x + o.x; r.y = y + o.y; return r; }
	V2 operator-(V2 o) { V2 r; r.x = x - o.x; r.y = y - o.y; return r; }
	V2 operator*(float k) { V2 r; r.x = x * k; r.y = y * k; return r; }
	V2 operator-() { V2 r; r.x = -x; r.y = -y; return r; }
	bool operator==(V2 o) { return x == o.x && y == o.y; }
	int operator<=>(V2 o) { float a = x * x + y * y; float b = o.x * o.x + o.y * o.y; if (a < b) { return -1; } if (a > b) { return 1; } return 0; }
	float operator[](int i) { if (i == 0) { return x; } return y; }
	function to_string() -> string { return `(${x},${y})`; }
}
class Body { V2 p; V2 v; int near = 0; string tag = ""; }
function fill(int n) -> array<Body> { array<Body> bs = []; for (int i = 0; i < n; ++i) { Body b = Body(); b.p.x = i % 7; b.p.y = i % 3; b.v.x = 0.5; b.v.y = -0.25; bs.push(b); } return bs; }
function step(var& b) -> void {
	V2 origin;
	for (int k = 0; k < 5; ++k) { b.p = b.p + b.v * 0.1; b.v = -b.v; }
	if (b.p < b.v || b.p == origin) { b.near = b.near + 1; }
	if (b.p != b.v) { b.near = b.near + 10; }
	b.near = b.near + math::itrunc(b.p[0] * 100.0);
	b.tag = to_string(b.p);
}
function sum(var& bs) -> string { int n = 0; string t = ""; for (auto& b : bs) { n = n + b.near; t = b.tag; } return `${to_string(n)} ${t}`; }
function serial(int n) -> string { array<Body> bs = fill(n); for (auto& b : bs) { step(b); } return sum(bs); }
function par(int n) -> string { array<Body> bs = fill(n); parallel_for (auto& b : bs) { step(b); } return sum(bs); }
0;)JAI", "par(200) == serial(200);", "par(200) == serial(200);" },
				"0|true|true|", "operators");
		});

		test("bound_operators_run_through_their_pins_on_workers", [this]() {
			// a C++ class's operators: the const ones on any object, op= on the chunk's own objects (an element, one it made)
			using parallel_lanes_hosts::gauge;
			auto run_bound = [](bool vm, size_t workers) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
				stdlib::register_all(*e);
				e->parallel_thread_count(workers);
				dynamic_binder<gauge>(*e, "Gauge")
					.constructor<int64_t>()
					.property("n", &gauge::n)
					.method("+", [](const gauge& a_self, const gauge& a_other) { return gauge(a_self.n + a_other.n); })
					.method("-", [](const gauge& a_self, const gauge& a_other) { return gauge(a_self.n - a_other.n); })
					.method("==", [](const gauge& a_self, int64_t a_other) { return a_self.n == a_other; })
					.method("<", [](const gauge& a_self, const gauge& a_other) { return a_self.n < a_other.n; })
					.method("+=", [](gauge& a_self, const gauge& a_other) -> gauge& { a_self.n += 10 * a_other.n; return a_self; })
					.build();
				std::string out;
				try {
					out = e->execute(R"JAI(
function step(var& g) -> void { Gauge one = Gauge(1); Gauge h = g + one; h += one; if (h == 23 || h < g) { g += one; } g += h - one; }
function fill(int n) -> array<Gauge> { array<Gauge> gs = []; for (int i = 0; i < n; ++i) { gs.push(Gauge(i % 9)); } return gs; }
function total(var& gs) -> int { int t = 0; for (auto& g : gs) { t = t + g.n; } return t; }
array<Gauge> a = fill(300); array<Gauge> b = fill(300);
for (auto& g : a) { step(g); }
parallel_for (auto& g : b) { step(g); }
to_string(total(a)) + " " + to_string(total(b));
)JAI").to_string();
				} catch (const std::exception& ex) { out = std::string("throw:") + ex.what(); }
				return out;
			};
			const std::string reference = run_bound(false, 1);
			check(reference.find("throw") == std::string::npos, "the bound operators run: " + reference);
			const size_t space = reference.find(' ');
			check_eq(reference.substr(0, space), reference.substr(space + 1), "the parallel loop lands the serial loop's totals");
			for (size_t workers : { size_t(1), size_t(4) }) {
				for (bool vm : { false, true }) { check_eq(reference, run_bound(vm, workers), std::string(vm ? "vm " : "interpreter ") + std::to_string(workers)); }
			}
		});

		test("bare_sibling_calls_and_enum_values_run_on_workers", [this]() {
			same_everywhere({ R"JAI(
enum Mode { Idle, Walk, Run }
class Unit {
	int mode = 0; float x = 0.0; int ticks = 0;
	function speed() -> float { if (mode == Mode::Run) { return 2.0; } if (mode == Mode::Walk) { return 1.0; } return 0.0; }
	function advance(float dt) -> void { x = x + speed() * dt; ticks = ticks + 1; }
	function run(int n) -> void { for (int k = 0; k < n; ++k) { advance(0.5); } if (ticks > 10) { mode = Mode::Idle; } }
}
function fill(int n) -> array<Unit> { array<Unit> us = []; for (int i = 0; i < n; ++i) { Unit u = Unit(); u.mode = i % 3; us.push(u); } return us; }
function sum(var& us) -> string { float x = 0.0; int idle = 0; for (auto& u : us) { x = x + u.x; if (u.mode == Mode::Idle) { idle = idle + 1; } } return to_string(x) + " " + to_string(idle); }
function serial(int n) -> string { array<Unit> us = fill(n); for (auto& u : us) { u.run(12); } return sum(us); }
function par(int n) -> string { array<Unit> us = fill(n); parallel_for (auto& u : us) { u.run(12); if (u.mode == Mode::Walk) { u.x = u.x + 1.0; } } return sum(us); }
function par_serial(int n) -> string { array<Unit> us = fill(n); for (auto& u : us) { u.run(12); if (u.mode == Mode::Walk) { u.x = u.x + 1.0; } } return sum(us); }
0;)JAI", "par(240) == par_serial(240);", "par(240) == par_serial(240);" },
				"0|true|true|", "siblings and enums");
		});

		test("scoped_const_reads_fold_before_the_region_and_follow_a_redeclaration", [this]() {
			same_everywhere({ R"JAI(
enum Mode { Idle, Walk, Run }
class Tune { static const int K = 7; }
function body(var& v) -> void { int acc = 0; for (int k = 0; k < 8; ++k) { if (v % 3 == Mode::Run) { acc = acc + Tune::K; } else { acc = acc + Mode::Walk; } } v = acc + Mode::Idle * 100; }
function serial(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } for (auto& v : xs) { body(v); } return to_string(xs); }
function par(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } parallel_for (auto& v : xs) { body(v); } return to_string(xs); }
0;)JAI", "par(300) == serial(300);", "par(300) == serial(300);", "enum Mode { Run, Idle, Walk } 0;", "par(300) == serial(300);", "par(300) == serial(300);",
				  "class Tune { static int K = 7; } 0;", "try { par(30); } catch (err) { return err; } return \"ran\";" },
				"0|true|true|0|true|true|0|ran|", "scoped const folds");
		});

		// a namespace's class constant (ns::C::K) is pinned like C::K: the namespace and the class are no captured names
		test("a_namespaced_class_constant_reads_in_a_region_as_its_class_does", [this]() {
			same_everywhere({ R"JAI(
namespace ns { class Q { static const int B = 11; static int W = 5; } }
namespace outer { namespace inner { class R { static const int C = 13; } } }
function body(var& v) -> void { v = v * 2 + ns::Q::B + outer::inner::R::C + ns::Q::W; }
function serial(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } for (auto& v : xs) { body(v); } return to_string(xs); }
function par(int n) -> string { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } parallel_for (auto& v : xs) { body(v); } return to_string(xs); }
function mapped(int n) -> int { array<int> xs = []; for (int i = 0; i < n; ++i) { xs.push(i); } var ys = parallel_transform(xs, [](int i) { return i + ns::Q::B; }); int s = 0; for (int y : ys) { s += y; } return s; }
0;)JAI", "par(300) == serial(300);", "mapped(100);", "namespace ns { class Q { static int B = 12; static int W = 5; static void set(int v) { B = v; } } } ns::Q::set(20); 0;", "par(300) == serial(300);", "mapped(100);" },
				"0|true|6050|0|true|6950|", "namespaced class constants");
		});

		// a body that reads a non-public static from outside its class raises as the serial loop does; the class's own code reads it
		test("a_region_reads_a_non_public_static_as_the_serial_loop_does", [this]() {
			same_everywhere({ R"JAI([[warn_mode]];
class K { private: static const int P = 3; static int Q = 4; public: static const int R = 7; }
namespace ns { class Q { private: static const int Z = 2; } }
array<int> idx = [1, 2];
string o = "";
try { var a = parallel_transform(idx, [](int i) { return i + K::P; }); o += to_string(a); } catch (e) { o += e; }
try { var a = parallel_transform(idx, [](int i) { return i + K::Q; }); o += to_string(a); } catch (e) { o += "," + e; }
try { var a = parallel_transform(idx, [](int i) { return i + ns::Q::Z; }); o += to_string(a); } catch (e) { o += "," + e; }
try { var a = parallel_transform(idx, [](int i) { return i + K::R; }); o += "," + to_string(a); } catch (e) { o += "," + e; }
try { int s = 0; for (int i : idx) { s += i + K::P; } o += to_string(s); } catch (e) { o += "," + e; }
o;)JAI" }, "Cannot access private member 'P' of class 'K',Cannot access private member 'Q' of class 'K',Cannot access private member 'Z' of class 'ns::Q',[8, 9],"
				"Cannot access private member 'P' of class 'K'|", "non-public statics");
		});

		test("a_slots_kept_pins_follow_the_element_classes_between_regions", [this]() {
			same_everywhere({ R"JAI(
class Ka { int n = 0; function f(int k) -> int { return k * 2 + n; } }
class Kb { int n = 0; function f(int k) -> int { return k * 3 - n; } }
class Kc { float x = 0.0; Kc operator+(Kc o) { Kc r; r.x = x + o.x; return r; } }
class Kd { int n = 0; Kc c; function f(int k) -> int { Kc one; one.x = 1.5; c = c + one; return k + n + math::itrunc(c.x); } }
function step(var& v) -> void { int s = 0; for (int k = 0; k < 6; ++k) { s = s + v.f(k); } v.n = s; }
function sum(var& vs) -> int { int t = 0; for (auto& v : vs) { t = t + v.n; } return t; }
function make_a(int n) -> array<Ka> { array<Ka> vs = []; for (int i = 0; i < n; ++i) { Ka v = Ka(); v.n = i % 5; vs.push(v); } return vs; }
function make_b(int n) -> array<Kb> { array<Kb> vs = []; for (int i = 0; i < n; ++i) { Kb v = Kb(); v.n = i % 7; vs.push(v); } return vs; }
function make_d(int n) -> array<Kd> { array<Kd> vs = []; for (int i = 0; i < n; ++i) { Kd v = Kd(); v.n = i % 3; vs.push(v); } return vs; }
function run(var& vs) -> int { parallel_for (auto& v : vs) { step(v); } return sum(vs); }
function ser(var& vs) -> int { for (auto& v : vs) { step(v); } return sum(vs); }
function par_a(int n) -> int { var vs = make_a(n); return run(vs); }
function par_b(int n) -> int { var vs = make_b(n); return run(vs); }
function par_d(int n) -> int { var vs = make_d(n); return run(vs); }
function ser_a(int n) -> int { var vs = make_a(n); return ser(vs); }
function ser_b(int n) -> int { var vs = make_b(n); return ser(vs); }
function ser_d(int n) -> int { var vs = make_d(n); return ser(vs); }
0;)JAI", "par_a(200) == ser_a(200) && par_b(200) == ser_b(200) && par_d(200) == ser_d(200);",
				"par_d(200) == ser_d(200) && par_a(200) == ser_a(200) && par_a(200) == ser_a(200) && par_b(200) == ser_b(200);",
				"class Kb { int n = 0; function f(int k) -> int { return k * 5 + n; } } 0;", "par_b(200) == ser_b(200) && par_a(200) == ser_a(200);" },
				"0|true|true|0|true|", "kept pins");
		});

		test("method_field_stores_run_on_workers_as_on_the_engine", [this]() {
			same_everywhere({ R"JAI(
class Body {
	float x = 0.0; float v = 1.0; int hits = 0; int tag = 0; int last = 0;
	function step(float dt) -> void { x = x + v * dt; if (x > 1.0) { x = x - 1.0; hits = hits + 1; tag = hits * 2; } v = v + 1; }
	function run(int n) -> void { for (int k = 0; k < n; ++k) { this.step(0.01); } last = hits + n; }
}
function fill(int n) -> array<Body> { array<Body> bs = []; for (int i = 0; i < n; ++i) { Body b = Body(); b.v = (i % 17) * 0.3; bs.push(b); } return bs; }
function sum(var& bs) -> string { int h = 0; float xs = 0.0; int tags = 0; int t = 0; for (auto& b : bs) { h = h + b.hits; xs = xs + b.x; tags = tags + b.tag; t = t + b.last; } return to_string(h) + " " + to_string(xs) + " " + to_string(tags) + " " + to_string(t); }
function serial(int n) -> string { array<Body> bs = fill(n); for (auto& b : bs) { b.run(25); } return sum(bs); }
function par(int n) -> string { array<Body> bs = fill(n); parallel_for (auto& b : bs) { b.run(25); } return sum(bs); }
0;)JAI", "par(300) == serial(300);", "par(300) == serial(300);" },
				"0|true|true|", "field stores");
		});

		// A reference bound in a body moves with its element or entry, and raises once its container let that go
		test("a_reference_in_a_body_follows_its_element_as_in_the_serial_loop", [this]() {
			same_everywhere({ R"JAI(
class Kid { int v = 0; }
class Tree { array<Kid> kids = [Kid(), Kid(), Kid()]; map<string, int> marks = {"a": 1, "b": 2}; Kid one; int id = 0; string log = ""; }
Tree& same(Tree& t) { return t; }
void put(Kid& k, int v) { k.v = v; }
string moved(Tree& t) {
	string s = "";
	{ Kid& k = t.kids[1]; k.v = 5; t.kids.insert(0, Kid()); k.v += t.id; t.kids.erase(0); k.v += 1; t.kids.push(Kid()); k.v *= 2; put(k, k.v + 1); s += `${k.v} ${t.kids[1].v} ${t.kids[0].v}; `; }
	{ Kid& k = t.kids[0]; t.kids.erase(0); try { k.v = 9; s += "kept"; } catch (e) { s += `${e}`; } s += ` ${t.kids[0].v}; `; }
	{ int& f = t.kids[1].v; t.kids.insert(0, Kid()); f = 30 + t.id; s += `${t.kids[1].v} ${t.kids[2].v}; `; t.kids.clear(); try { f = 1; s += "kept; "; } catch (e) { s += `${e}; `; } }
	{ int& m = t.marks["b"]; t.marks["c"] = 7; m += 10; s += `${t.marks["b"]} `; t.marks.erase("b"); try { m = 1; s += "kept"; } catch (e) { s += `${e}`; } s += ` ${t.marks.size()}; `; }
	{ array<int> own = [1, 2, 3]; int& n = own[2]; own.insert(0, 9); n = 8; s += `${own} `; own = [4, 5]; try { n = 7; s += "kept"; } catch (e) { s += `${e}`; } s += ` ${own}; `; }
	{ array<string> own = ["x", "y"]; string& n = own[1]; own.insert(1, "z"); n += "!"; own.pop(); try { n = "q"; s += "kept"; } catch (e) { s += `${e}`; } s += ` ${own}; `; }
	{ array<array<int>> own = [[1, 2], [3, 4]]; int& n = own[1][0]; own.insert(0, [0]); own[2].insert(0, 6); n = 5; s += `${own}; `; }
	{ put(same(t).one, 4 + t.id); same(t).log.append("~"); s += `${t.one.v}${t.log}; `; }
	return s;
}
array<Tree> grove(int n) { array<Tree> r = []; for (int i = 0; i < n; ++i) { Tree t; t.id = i; r.push(t); } return r; }
string told(const array<Tree>& trees) { string s = ""; for (const Tree& t : trees) { s += t.log + "\n"; } return s; }
string serial(int n) { array<Tree> trees = grove(n); for (Tree& t : trees) { t.log = moved(t); { array<Kid> own = [Kid(), Kid()]; Kid& k = own[1]; own.insert(0, Kid()); k.v = 3; t.log += `${own[1].v}${own[2].v}`; } } return told(trees); }
string par(int n) { array<Tree> trees = grove(n); parallel_for (Tree& t : trees) { t.log = moved(t); { array<Kid> own = [Kid(), Kid()]; Kid& k = own[1]; own.insert(0, Kid()); k.v = 3; t.log += `${own[1].v}${own[2].v}`; } } return told(trees); }
string rows(int n) { array<array<int>> a = []; array<array<int>> b = []; for (int i = 0; i < n; ++i) { a.push([i, 1, 2]); b.push([i, 1, 2]); }
	parallel_for (array<int>& r : a) { int& c = r[1]; r.insert(0, 5); c = 7; }
	for (array<int>& r : b) { int& c = r[1]; r.insert(0, 5); c = 7; }
	return a == b ? `${b[1]}` : `${a} for ${b}`; }
0;)JAI", "par(1);", "par(40) == serial(40);", "rows(6);" },
				"0|13 13 0; Reference to a removed array element 13; 13 30; Reference to a removed array element; 12 Reference to a removed map entry 2; [9, 1, 2, 8] Reference to a removed array element [4, 5]; "
				"Reference to a removed array element [\"x\", \"z\"]; [[0], [1, 2], [6, 5, 4]]; 4~; 03\n|true|[5, 1, 7, 2]|",
				"references that follow");
		});

		// what a body binds in arrays of its own and passes on, while a reference of the caller stands on an element whose array a worker changes
		test("references_to_elements_stand_in_a_region_as_in_the_serial_loop", [this]() {
			same_everywhere({ R"JAI(
class Kid { int v = 0; }
class Tree { float x = 1.0; array<Kid> kids = [Kid(), Kid()]; int id = 0; }
array<Tree> grove(int n) { array<Tree> r = []; for (int i = 0; i < n; ++i) { Tree t; t.id = i; t.x = i; r.push(t); } return r; }
string held() { array<Tree> trees = grove(6); Kid& mine = trees[0].kids[0]; mine.v = 3;
	parallel_for (Tree& t : trees) { Kid& k = t.kids[1]; k.v = 5; t.kids.insert(0, Kid()); k.v += t.id; t.kids[0].v = 9; }
	mine.v += 1; string s = ""; for (const Tree& t : trees) { for (const Kid& k : t.kids) { s += `${k.v} `; } s += "| "; } return s; }
void bump(int& n, Tree& t) { n += 1; t.id += n; }
int twice(int& n, Tree& t) { bump(n, t); bump(n, t); return n; }
string passed() { array<int> out = [0, 1, 2, 3, 4, 5, 6, 7];
	parallel_for (int& o : out) { array<Tree> own = grove(3); int n = o; Tree mine; o = twice(n, own[o % 3]) + twice(n, mine) * 10; o = o * 1000 + n * 100 + mine.id + own[1].id; } return `${out}`; }
string walked() { array<Tree> trees = grove(40); array<int> sums; sums.resize(40);
	parallel_for (Tree& t, int& s : trees, sums) { for (Kid& k : t.kids) { k.v += t.id; for (int n : [1, 2, 3]) { k.v += n; } s += k.v; Kid& same = k; same = Kid(); s += k.v; } array<int> own = [1, 2]; for (int& n : own) { n = s; } s += own[1]; }
	return `${sums[0]} ${sums[39]}`; }
0;)JAI", "held();", "passed();", "walked();" },
				"0|9 4 5 | 9 0 6 | 9 0 7 | 9 0 8 | 9 0 9 | 9 0 10 | |[42408, 53515, 64612, 75714, 86827, 97918, 109020, 120139]|24 180|",
				"element references");
		});

		// `const Tree& tree = trees[i]` and a reference argument stand on the element in a worker's frame as in the engine's, with no holder made: the
		// VM that runs the body counts a place while the name lives
		test("a_body_names_an_element_by_its_place", [this]() {
			auto e = counting_engine();
			e->execute(R"JAI(
class Tree { float x = 1.0; float sway = 2.0; }
array<Tree> trees = [Tree(), Tree(), Tree(), Tree()];
int within(const Tree& tree) { return (count("places") > 1 ? 1000 : 0) + cast<int>(tree.x * 100.0); }
string serial() { string s = ""; for (int i = 0; i < 3; ++i) { const Tree& tree = trees[i]; s += `${(count("places") > 0 ? 1000 : 0) + cast<int>(tree.sway * 100.0)} `; } return s; }
string named() { array<int> out = [0, 1, 2]; parallel_for (int& o : out) { const Tree& tree = trees[o]; o = (count("places") > 1 ? 1000 : 0) + cast<int>(tree.sway * 100.0); } return out.join(" "); }
string given() { array<int> out = [0, 1, 2]; parallel_for (int& o : out) { o = within(trees[o]); } return out.join(" "); }
string bare() { array<int> out = [0, 1, 2]; parallel_for (int& o : out) { o = count("places"); } return out.join(" "); }
)JAI");
			check_eq(std::string("1200 1200 1200 "), e->execute("serial();").to_string());
			for (int run = 0; run < 3; ++run) {
				check_eq(std::string("1200 1200 1200"), e->execute("named();").to_string());
				check_eq(std::string(run ? "1100 1100 1100" : "100 1100 1100"), e->execute("given();").to_string(), "a region's first body asks for its callees, and a call that asks binds its element by the general path; a text that declares nothing keeps them");
				check_eq(std::string("1 1 1"), e->execute("bare();").to_string(), "a body that names no element holds its loop variable's place alone, as a plain loop does");
			}
			check_eq((int64_t)0, static_cast<int64_t>(detail::engine_access::cells_counters(*e).element_places));
		});

		// a class loaded again counts the sites that held a field of it: a worker's sites keep the fields its body reads
		test("a_bodys_field_reads_keep_their_class", [this]() {
			const auto forgotten = [](bool region) {
				auto e = counting_engine();
				e->execute(R"JAI(
class Tree { float x = 1.0; float sway = 2.0; float y = 3.0; float speed = 4.0; }
array<Tree> trees = [Tree(), Tree(), Tree(), Tree()];
float par() { array<float> sums = [0.0, 0.0, 0.0, 0.0];
	parallel_for (float& s : sums) { for (int i = 0; i < 4; ++i) { const Tree& tree = trees[i]; s += tree.x * tree.sway + tree.y + tree.speed; } }
	return sums[3]; }
)JAI");
				if (region) { e->execute("par();"); }
				const auto before = detail::engine_access::cells_counters(*e).class_sites_forgotten;
				e->execute("class Tree { float x = 1.0; float sway = 2.0; float y = 3.0; float speed = 5.0; } 0;");
				const auto after = detail::engine_access::cells_counters(*e).class_sites_forgotten;
				e->execute("par();");
				return static_cast<int64_t>(after - before);
			};
			const int64_t read = forgotten(true), unread = forgotten(false);
			check_true(read >= unread + 4, "sites that kept the class: " + std::to_string(read) + " after a region, " + std::to_string(unread) + " without one");
		});

		// a captured name is looked up once in a body, though what the body calls opens scopes of its own
		test("a_body_looks_a_captured_name_up_once", [this]() {
			auto e = counting_engine();
			const auto looked = e->execute(R"JAI(
int scoped(int a) { int k = 0; try { if (a == 7) { throw "seven"; } k = a; } catch (e) { k = 1; } return k + 1; }
int par() { array<int> table = [1, 2, 3, 4]; array<int> out = []; for (int i = 0; i < 400; ++i) { out.push(i); }
	parallel_for (int& o : out) { int k = scoped(o); k += table[o & 3] + table[(o + 1) & 3]; o = k > 0 ? count("names") : 0; }
	return out[399] - out[1]; }
par();)JAI").as_int();
			check_true(looked < 20, "lookups of names in 398 elements: " + std::to_string(looked));
		});

		test("a_body_enters_a_class_operator_from_its_sites_row", [this]() {
			auto e = counting_engine();
			check_true(e->execute(R"JAI(
class V { int x = 0; V operator+(const V& o) { V r; for (int i = 0; i < 3; ++i) { r.x += x + o.x * i; } return r; } }
int par() { array<int> out = []; for (int i = 0; i < 40; ++i) { out.push(i); }
	parallel_for (int& o : out) { V a; a.x = o; V b = a + a; o = b.x > 0 ? count("operators") : 0; }
	return out[39]; }
par();)JAI").as_int() > 0, "an operator with a loop is called on a method frame, from the row its first call left");
		});

		test("a_var_reference_operands_object_enters_from_the_sites_row", [this]() {
			auto e = counting_engine();
			check_true(e->execute(R"JAI(
class V { var x = 1; var operator*(var& o) { var r = 0; for (var i = 0; i < 3; ++i) { r += x * o.x; } return r; } var over(var& q) { return this * q; } }
var w(var n) { var a = V(); var b = V(); var t = 0; for (var i = 0; i < n; ++i) { t += a.over(b); } return t; }
w(40) == 120 ? count("operators") : 0;)JAI").as_int() > 30, "this * q goes by the row its first call left");
		});

		test("a_body_constructs_from_its_sites_rows", [this]() {
			auto e = counting_engine();
			const auto made = e->execute(R"JAI(
class V { int x = 0; int y = 0; V(int a, int b) { x = a; y = b; } } class Ring { int n = 0; Ring(int a) { for (int i = 0; i < a; ++i) { n += i; } } } class Plain { int n = 1; }
int weigh(V a, V b) { int t = 0; for (int i = 0; i < 2; ++i) { t += a.x * b.y - i; } return t; }
int par(string what) { array<int> out = []; for (int i = 0; i < 40; ++i) { out.push(i); }
	parallel_for (int& o : out) { int t = 0; for (int i = 0; i < 20; ++i) { V a(o, i); V b = V(i, 2); Ring r(3); Plain p; auto h = make_shared<Ring>(i); t += weigh(a, b) + r.n + p.n + h.n; } o = count(what) + t * 0; }
	return out[39] - out[1]; }
int general = par("general"); int rows = par("constructions");
[general, rows];)JAI");
			const auto counted = made.to_string();
			const int64_t general = std::stoll(counted.substr(1)), rows = std::stoll(counted.substr(counted.find(' ') + 1));
			// of 4560: the 38 calls of count, a host function, and a construction now and then as the budget's poll falls due on it, as in a plain loop
			check_true(general < 2 * 38, "constructions and calls 38 elements made the general way: " + std::to_string(general));
			check_true(rows >= 38 * 20, "constructions their sites' rows made: " + std::to_string(rows));
		});

		// a class's static, a namespace's variable or function, and a call that leaves arguments out stand in their sites' rows from the first pass
		test("a_body_keeps_the_qualified_names_and_the_shorter_calls_it_found", [this]() {
			const auto counted = [](const std::string& what, const std::string& reads, const std::string& calls) {
				auto e = counting_engine();
				return e->execute(R"JAI(
class Ink { static int A = 1; static int B = 2; static array<int> STEPS = [1, 2, 3]; }
class Tint { int r = 1; int g = 2; Tint(int a, int b = 5) { r = a; g = b; } }
namespace util { int scale = 3; int bias = 4; const int DEEP = 5; int looped(int v, int n = 3) { int s = 0; for (int i = 0; i < n; ++i) { s += v; } return s; } }
int looped(int a, int n = 2) { int s = 0; for (int i = 0; i < n; ++i) { s += a; } return s; }
array<int> out = []; for (int i = 0; i < 40; ++i) { out.push(i); }
parallel_for (int& o : out) { int t = 0; for (int i = 0; i < 20; ++i) { t += )JAI" + reads + "; " + calls + " } o = count(\"" + what + "\") + t * 0; } out[39];").as_int();
			};
			const int64_t with_reads = counted("rows", "Ink::A + Ink::B + Ink::STEPS[i % 3] + util::scale + util::bias + util::DEEP", ""), without = counted("rows", "1", "");
			check_true(with_reads >= without + 5 && with_reads <= without + 60, "of 4800 reads, those that asked for their cell: " + std::to_string(with_reads) + " to " + std::to_string(without));
			const int64_t general = counted("general", "1", "Tint c(i); t += looped(i) + util::looped(i) + looped(i, 1) + util::looped(i, 1) + c.g + Tint(i).g;") - counted("general", "1", "");
			check_true(general < 60, "of 4800 calls, those made the general way: " + std::to_string(general));
		});

		// the counts of an array, a map or an object are no thread's but its owner's: whatever a body names (a borrowed table's number or text, a copied
		// capture's element or field, its own element of the range and of a zipped array), the program's own nodes keep the counts the region began with
		test("a_body_counts_in_no_array_map_or_object_workers_share", [this]() {
			for (size_t workers : { size_t(1), size_t(4), size_t(8) }) {
				for (bool vm : { false, true }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
					stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					auto arrays = std::make_shared<std::vector<script_array*>>();
					auto maps = std::make_shared<std::vector<script_map*>>();
					auto objects = std::make_shared<std::vector<script_value::object_holder*>>();
					const auto total = [objects, arrays, maps]() {
						size_t result = 0;
						for (script_value::object_holder* object : *objects) { result += detail::cb_from_object(object)->get_strong_count() + detail::cb_from_object(object)->weak_count; }
						for (script_array* node : *arrays) { result += detail::cb_from_object(node)->get_strong_count() + node->live_elem_refs + node->elem_places; }
						for (script_map* node : *maps) { result += detail::cb_from_object(node)->get_strong_count() + node->live_entry_refs; }
						return static_cast<int64_t>(result);
					};
					e->add_function("counts", total);
					e->execute(R"JAI(
class Gate { float open = 1.0; }
class Yard { array<Gate> gates = [Gate(), Gate()]; array<float> marks = [1.0, 2.0]; map<string, Gate> named = {"k": Gate()}; Gate door; int id = 0; }
array<float> BIG = [1.0, 2.0, 3.0, 4.0]; array<string> NAMES = ["a name longer than any small text", "b", "c", "d"]; map<string, float> RATES = {"k": 2.0};
array<Yard> TABLE = [Yard(), Yard(), Yard(), Yard()]; map<string, Yard> PLACES = {"k": Yard()}; shared_ptr<Yard> HELD = make_shared<Yard>(Yard());
array<Yard> ES; array<int> OUT; for (int i = 0; i < 64; ++i) { ES.push(Yard()); OUT.push(i); }
int off(int seen, int base) { return seen == base ? 0 : 1; }
int number(const float& f) { return counts() + cast<int>(f * 0.0); }
int text(const string& s) { return counts() + s.size() * 0; }
int gate(const Gate& g) { return counts() + cast<int>(g.open * 0.0); }
int opened(Gate& g) { g.open += 1.0; return counts(); }
Yard& same(Yard& y) { return y; }
int sum(const array<int>& a) { int s = 0; for (int n : a) { s += n; } return s; }
Gate ONE; array<shared_ptr<Gate>> DOORS; for (int i = 0; i < 64; ++i) { DOORS.push(make_shared<Gate>()); }
int twice(const Gate& g) { int seen = gate(g); return seen == gate(g) ? seen : 0; }
int given() { array<int> out = OUT;
	parallel_for (int& o : out) { int base = counts(); int moved = 0; for (int k = 0; k < 20; ++k) { moved += off(gate(ONE), base) + off(twice(ONE), base) + off(gate(HELD.door), base); } o = moved; }
	parallel_for (int& o, shared_ptr<Gate>& d : out, DOORS) { int base = counts(); shared_ptr<Gate> own = make_shared<Gate>(); for (int k = 0; k < 20; ++k) { o += off(gate(d), base) + off(twice(d), base) + off(twice(own), base); } }
	return sum(out); }
int borrowed() { array<int> out = OUT;
	parallel_for (int& o : out) { int at = o % 4; int base = counts(); int moved = 0;
		const float& f = BIG[at]; moved += off(counts(), base) + off(number(BIG[at]), base) + off(number(f), base);
		const string& s = NAMES[at]; moved += off(counts(), base) + off(text(NAMES[at]), base) + off(text(s), base);
		const float& r = RATES["k"]; moved += off(counts(), base) + off(number(RATES["k"]), base);
		o = moved + cast<int>((f + r) * 0.0) + s.size() * 0; }
	return sum(out); }
int copied() { array<int> out = OUT;
	parallel_for (int& o : out) { int at = o % 4; int base = counts(); int moved = 0;
		for (const float& x : BIG) { moved += off(counts(), base); } for (const string& s : NAMES) { moved += off(counts(), base); } for (const auto& [k, v] : RATES) { moved += off(counts(), base); }
		const Yard& y = TABLE[at]; const float& m = TABLE[at].marks[1]; moved += off(counts(), base) + off(number(m), base) + off(gate(TABLE[at].gates[0]), base) + off(gate(y.door), base);
		const Yard& p = PLACES["k"]; moved += off(counts(), base) + off(gate(p.gates[1]), base) + off(gate(PLACES["k"].named["k"]), base);
		moved += off(gate(HELD.gates[0]), base) + off(gate(HELD.door), base) + off(number(HELD.marks[0]), base); for (const Gate& g : HELD.gates) { moved += off(counts(), base); }
		o = moved; }
	return sum(out); }
int walked() { array<int> out = OUT; bool yes = true;
	parallel_for (int& o, Yard& e : out, ES) { int base = counts(); int moved = 0;
		Gate& d = e.door; Gate& g = e.gates[1]; moved += off(counts(), base) + off(opened(d), base) + off(opened(g), base) + off(opened(e.door), base) + off(opened(e.gates[0]), base) + off(opened(e.named["k"]), base);
		moved += off(opened(same(e).door), base) + off(opened(same(e).gates[0]), base); (yes ? e : e).door.open += 1.0; moved += off(counts(), base);
		Yard& again = e; moved += off(opened(again.door), base) + off(opened(same(again).gates[1]), base);
		o = moved; }
	parallel_for (Yard& e : ES) { int base = counts(); e.id = off(opened(same(e).door), base) + off(opened(e.gates[0]), base); }
	int s = sum(out); for (const Yard& e : ES) { s += e.id; } return s; }
array<Gate> GATES = [Gate(), Gate(), Gate(), Gate()];
float width(const Gate& g) { return g.open; }
float popped(const Gate& low, array<Gate>& own) { Gate last = own.pop(); float seen = last.open + low.open; own.push(last); return seen; }
int passed() { array<int> out = OUT;
	parallel_for (int& o : out) { int base = counts(); array<Gate> own = [Gate(), Gate(), Gate()]; float seen = 0.0;
		for (int k = 0; k < 1600; ++k) { seen += width(GATES[k & 3]); if (k % 16 == 0) { Gate& low = own[1]; seen += popped(own[0], own) + low.open; } }
		o = off(counts(), base) + (seen == 1900.0 ? 0 : 1); }
	return sum(out); }
0;)JAI");
					for (const char* name : { "BIG", "NAMES", "TABLE", "ES", "GATES" }) { arrays->push_back(e->get_variable(name).get_array_storage().get()); }
					for (const char* name : { "RATES", "PLACES" }) { maps->push_back(e->get_variable(name).get_map_storage().get()); }
					for (const char* name : { "HELD", "ONE" }) { objects->push_back(e->get_variable(name).deref().unchecked_object_handle().get()); }
					const std::string where = std::string(vm ? " (vm, " : " (interpreter, ") + std::to_string(workers) + " workers)";
					const int64_t began = total();
					check_true(began >= 10, "the nodes are the program's" + where);
					for (const char* named : { "borrowed();", "copied();", "walked();", "given();", "passed();" }) {
						check_eq((int64_t)0, e->execute(named).as_int(), std::string("counts moved in ") + named + where);
						check_eq(began, total(), std::string("counts after ") + named + where);
					}
				}
			}
		});

		// a name of a part of the element ends with its scope, however the body leaves that, and what it counted in the part's array ends with it: a count
		// kept past the element would be given back in a later region, while another thread runs the element
		test("a_named_part_of_an_element_leaves_no_count_behind", [this]() {
			for (size_t workers : { size_t(1), size_t(4) }) {
				for (bool vm : { false, true }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
					stdlib::register_all(*e);
					e->parallel_thread_count(workers);
					e->execute(R"JAI(
class Color { float r = 0.0; void add(float v) { r += v; } }
class Other { int n = 2; }
class Strip { array<Color> pixels; array<Color> more; array<int> marks = [1, 2]; int id = 0; Strip(int i) { id = i; pixels.resize(8); more.resize(8); } Color& at(int i) { return pixels[i]; } }
void stain(Color& p, const Other& o) { Color& q = p; Other mine = o; q.r += float(mine.n); }
void dab(Strip& s, int x) { Color& p = s.pixels[x]; p.r += 0.5; }
void returns(Strip& s) { Other o; for (int x = 0; x < 8; ++x) { Color& p = s.pixels[x]; array<int> t = [x]; if (x == 3) { return; } } }
int answers(Strip& s) { Other o; for (int x = 0; x < 8; ++x) { Color& p = s.pixels[x]; if (x == 3) { return o.n; } } return 0; }
void raises(Strip& s, int at) { Other o; Color& p = s.pixels[0]; for (int x = 0; x < 8; ++x) { Color& q = s.more[x]; if (x == at) { throw 7; } } }
array<Strip> strips; for (int i = 0; i < 24; ++i) { strips.push(Strip(i)); }
0;)JAI");
					std::vector<script_array*> parts;
					{
						script_value strips = e->get_variable("strips");
						string_symbolizer* const symbols = detail::engine_access::get_symbolizer(*e);
						const strong_ptr<script_array> node = strips.get_array_storage();
						for (size_t i = 0; i < node->size(); ++i) {
							const script_value strip = node->get(i, e.get());
							for (const char* name : { "pixels", "more" }) { parts.push_back(const_cast<script_array*>(strip.peek_class_instance()->find_field_value(symbols->intern(name))->unchecked_array_node())); }
						}
					}
					const auto counted = [&parts]() {
						size_t result = 0;
						for (script_array* part : parts) { result += detail::cb_from_object(part)->get_strong_count() + part->live_elem_refs; }
						return result;
					};
					const size_t began = counted();
					check_eq(parts.size(), began, "one owner each, and no reference");
					for (const char* body : {
						"Other o; for (int x = 0; x < 8; ++x) { Color& p = s.pixels[x]; p.r += 0.5; }",                       // beside a class-value local
						"for (int x = 0; x < 8; ++x) { Color& p = s.pixels[x]; array<int> t = [x]; p.r += 0.5; }",              // under a container local
						"{ Other o; const Color& p = s.pixels[1]; }",
						"Other o; for (int x = 0; x < 8; ++x) { for (int y : s.marks) { Color& p = s.pixels[x]; if (y == 1) { break; } } }",
						"Other o; for (int x = 0; x < 8; ++x) { for (int y : s.marks) { Color& p = s.pixels[x]; if (y == 1) { continue; } p.r += 0.5; } }",
						"returns(s);",
						"int n = answers(s);",
						"for (int x = 0; x < 8; ++x) { try { Other o; Color& p = s.pixels[x]; if (x == o.n) { throw 7; } } catch (int z) { Color& q = s.more[x]; q.r += float(z); } }",
						"try { raises(s, 5); } catch (int z) { s.id += 0; }",
						"raises(s, s.id == 7 ? 4 : 99);",                                                                      // ends the region
						"Other o; for (int x = 0; x < 8; ++x) { Color& p = x % 2 == 0 ? s.pixels[x] : s.more[x]; p.r += 0.5; Color& q = p; stain(q, o); q.add(0.5); }",
						"Other o; for (int x = 0; x < 8; ++x) { dab(s, x); stain(s.at(x), o); stain(s.pixels[x], o); }",
						"Other o; for (Color& p : s.pixels) { Color& q = s.more[1]; q.r += p.r; }",
						"Other o; int i = 0; while (i < 8) { Color& p = s.pixels[i]; switch (i) { case 3: { Color& q = s.more[i]; q.r += 1.0; break; } default: p.r += 1.0; } ++i; }" }) {
						const std::string what = std::string(body) + (vm ? " (vm, " : " (interpreter, ") + std::to_string(workers) + " workers)";
						std::string raised;
						try { e->execute("for (int k = 0; k < 3; ++k) { parallel_for (Strip& s : strips) { " + std::string(body) + " } }"); } catch (const std::exception& error) { raised = error.what(); }
						check_eq(std::string(body).starts_with("raises") ? std::string("7") : std::string(), raised.substr(0, raised.find('\n')), what);
						check_eq(began, counted(), what);
					}
				}
			}
		});

		// a later argument that may run code (a field read, a call) has the class's one method value asked how it binds the earlier ones: a lane
		// that copies the value to ask moves the count every lane shares (JAISCRIPT_LANE_COUNTS asserts in a Debug build)
		test("lanes_ask_a_shared_method_how_it_binds_and_count_nothing", [this]() {
			std::vector<std::string> steps{ R"JAI(
class Dot { float u = 0.5; float v = 2.0; }
class Camera { array<float> lens = [1.0, 2.0]; float ray(float u, float v) { return u * 2.0 + v; } void mark(float& at, float by) { at += by; } float both(const Dot& d) { return ray(d.u, lens[1]) + this.ray(lens[0], d.v); } }
class Wide : Camera { float ray(float u, float v) override { return u + v; } }
class Strip { array<float> pixels; array<Dot> dots; Camera own; Strip() { pixels.resize(16); dots.resize(16); } }
array<Strip> strips; for (int i = 0; i < 16; ++i) { strips.push(Strip()); }
Camera camera; Wide wide;
float total() { float sum = 0.0; for (const Strip& s : strips) { for (float p : s.pixels) { sum += p; } } return sum; }
float shade(const Camera& c, const Dot& d) { return c.ray(d.u, d.v); }
0;)JAI" };
			for (const char* body : {
				"dot.u = x * 0.5; s.pixels[x] = camera.ray(dot.u, dot.v);",
				"s.pixels[x] = s.own.ray(s.dots[x].u, s.dots[x].v);",
				"s.pixels[x] = camera.both(dot);",
				"camera.mark(s.pixels[x], dot.v);",
				"s.pixels[x] = held.ray(s.dots[x].u, s.dots[x].v);",
				"s.pixels[x] = camera.ray(dot.u, camera.ray(dot.v, dot.u));",
				"s.pixels[x] = wide.ray(dot.u, dot.v) + wide.both(dot);",
				"s.pixels[x] = shade(camera, dot);",
			}) {
				steps.push_back("parallel_for (Strip& s : strips) { Dot dot; shared_ptr<Camera> held = make_shared<Camera>(); for (int x = 0; x < 16; ++x) { " + std::string(body) + " } } total();");
			}
			same_everywhere(steps, "0|2432.0|768.0|1792.0|2304.0|768.0|1408.0|2048.0|768.0|", "a method asked how it binds, by every lane");
		});

		// inside a region ns::x, C::s, a class's own static and ::x are the worker's copy whether read or bound: a T& that reached the program's
		// own cell boxed it in place, from every lane at once
		test("a_reference_in_a_body_binds_the_copy_its_region_reads", [this]() {
			std::string source = R"JAI(
class V { float x = 1.0; string n = "vv"; array<float> w = [1.0, 2.0]; float get() { return x; } }
class Pair { V a; V b; }
float two() { return 2.0; }
V plain; float pk = 2.0; const array<int> pi = [1, 2]; string pt = "a text of the program";
namespace art { const V ORIGIN; V loose; const Pair PAIR; const array<V> ALL = [V(), V()]; const array<int> INTS = [1, 2]; const string TEXT = "a text of the namespace"; const map<string, int> M = {"a": 1}; const float K = two() * 1.5; namespace deep { const V BASE; float d = 4.0; } }
using art::deep::BASE;
float take(const V& v) { return v.x; } float num(const float& k) { return k; } float text(const string& t) { return t.size(); } float ints(const array<int>& a) { return a[1]; }
float usual(const V& v = art::loose) { return v.x; }
class Held {
	static V loose = V(); static const V KEPT = V(); static float rate = 3.0; static string name = "a text of the class"; static array<int> list = [4, 5];
	float read() { const V& a = loose; const auto& b = KEPT; const float& r = rate; const string& t = name; const array<int>& l = list; return a.x + b.x + r + t.size() + l[1]; }
	float pass() { return take(loose) + take(KEPT) + num(rate) + text(name) + ints(list) + num(loose.x); }
	V& pick() { return loose; }
}
V& pick() { return art::loose; } V& kept() { return Held::loose; } V& own() { return ::plain; } float& part() { return art::loose.x; }
float inner(const V& v) { const V& o = art::loose; const float& k = art::K; return v.x + o.x + k + take(art::PAIR.b); }
float outer() { const V& v = art::ORIGIN; return inner(v) + inner(art::ALL[1]) + inner(::plain); }
class Strip { array<float> pixels; Strip() { pixels.resize(16); } }
array<Strip> strips; for (int i = 0; i < 16; ++i) { strips.push(Strip()); }
Held held;
float total() { float sum = 0.0; for (const Strip& s : strips) { for (float p : s.pixels) { sum += p; } } return sum; }
)JAI";
			std::string serial, lanes;
			int64_t count = 0;
			for (const char* body : {
				R"JAI(const V& o = art::loose; const auto& q = art::ORIGIN; s.pixels[x] = o.x + q.x;)JAI",
				R"JAI(const float& k = art::K; const string& t = art::TEXT; const array<int>& a = art::INTS; const auto& m = art::M; s.pixels[x] = k + t.size() + a[1] + m["a"];)JAI",
				R"JAI(s.pixels[x] = take(art::loose) + num(art::K) + text(art::TEXT) + ints(art::INTS) + take(art::ALL[1]);)JAI",
				R"JAI(const V& o = art::PAIR.b; const float& f = art::PAIR.a.x; s.pixels[x] = o.x + f + take(art::PAIR.b) + num(art::PAIR.b.w[1]);)JAI",
				R"JAI(const V& o = art::deep::BASE; const V& u = BASE; s.pixels[x] = o.x + u.x + num(art::deep::d) + take(BASE);)JAI",
				R"JAI(const V& o = x % 2 == 0 ? art::loose : art::ORIGIN; const V& g = x % 2 == 0 ? ::plain : art::loose; s.pixels[x] = o.x + g.x;)JAI",
				R"JAI(s.pixels[x] = held.read();)JAI",
				R"JAI(s.pixels[x] = held.pass() + held.pick().x;)JAI",
				R"JAI(const V& o = Held::loose; const auto& k = Held::KEPT; s.pixels[x] = o.x + k.x + take(Held::loose) + num(Held::rate);)JAI",
				R"JAI(const V& o = ::plain; const float& k = ::pk; s.pixels[x] = o.x + k + take(::plain) + num(::pk) + ints(::pi) + text(::pt) + num(::plain.x);)JAI",
				R"JAI(s.pixels[x] = outer();)JAI",
				R"JAI(s.pixels[x] = pick().x + kept().x + own().x + part();)JAI",
				R"JAI(const V& e = art::ALL[1]; const auto& w = art::ALL[1].w; const int& i = art::INTS[1]; const auto& v = art::M["a"]; s.pixels[x] = e.x + w[1] + i + v;)JAI",
				R"JAI(s.pixels[x] = usual() + usual(art::ORIGIN);)JAI",
			}) {
				const std::string n = std::to_string(count++);
				for (const auto& [name, loop, calls] : { std::tuple{ "s", "for", &serial }, std::tuple{ "p", "parallel_for", &lanes } }) {
					source += "float " + (name + n) + "() { " + loop + " (Strip& s : strips) { for (int x = 0; x < 16; ++x) { " + body + " } } return total(); }\n";
					*calls += (n == "0" ? "${" : " ${") + (name + n) + "()}";
				}
			}
			const std::string read = "`" + serial + "|" + lanes + "`;";
			same_everywhere({ source + "0;", read, "art::loose.x = 5.0; Held::loose.x = 6.0; Held::rate = 7.0; ::plain.x = 8.0; art::deep::d = 9.0; 0;", read,
				"namespace art { const float K = two() * 5.0; const V ORIGIN = V(); float later = 1.0; } art::loose.w[1] = 3.0; 0;", read },
				"0|512.0 7424.0 7680.0 1280.0 1792.0 512.0 7424.0 7936.0 1536.0 7680.0 4608.0 1024.0 1536.0 512.0|"
				"512.0 7424.0 7680.0 1280.0 1792.0 512.0 7424.0 7936.0 1536.0 7680.0 4608.0 1024.0 1536.0 512.0|0|"
				"1536.0 7424.0 8704.0 1280.0 3072.0 2432.0 9728.0 12800.0 5120.0 13056.0 9472.0 6144.0 1536.0 1536.0|"
				"1536.0 7424.0 8704.0 1280.0 3072.0 2432.0 9728.0 12800.0 5120.0 13056.0 9472.0 6144.0 1536.0 1536.0|0|"
				"1536.0 9216.0 10496.0 1280.0 3072.0 2432.0 9728.0 12800.0 5120.0 13056.0 14848.0 6144.0 1536.0 1536.0|"
				"1536.0 9216.0 10496.0 1280.0 3072.0 2432.0 9728.0 12800.0 5120.0 13056.0 14848.0 6144.0 1536.0 1536.0|",
				"references bound in a body");
		});

		test("a_reference_in_a_body_leaves_the_programs_cells_as_they_were", [this]() {
			for (bool vm : { false, true }) {
				for (size_t workers : { size_t(1), size_t(4) }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(vm ? backend_type::vm : backend_type::interpreter);
					e->parallel_thread_count(workers);
					(void)e->execute(R"JAI(
class V { float x = 1.0; }
namespace art { const float K = 2.0; V loose; }
V plain;
float take(const V& v, const float& k) { return v.x * k; }
class Held { static V kept = V(); static float rate = 3.0; static const float TOP = 2.0; float use() { const float& r = rate; const float& t = TOP; return take(kept, rate) + r + take(kept, TOP) + t; } }
Held held;
array<float> out; out.resize(64);
)JAI");
					(void)e->execute("parallel_for (float& f : out) { const float& k = art::K; const V& o = art::loose; f = take(art::loose, art::K) + o.x * k + held.use() + take(::plain, k) + take(::plain, Held::TOP); }");
					check_eq(std::string("18.0"), e->execute("out[63];").to_string());
					auto id = [&](const char* name) { return detail::engine_access::symbolize(*e, name); };
					environment& space = *detail::engine_access::script_namespaces(*e).at(id("art"))->scope;
					const auto held = detail::engine_access::get_class_definition(*e, "Held");
					const std::string where = std::string(vm ? "vm, " : "interpreter, ") + std::to_string(workers) + " workers";
					check_false(space.get_own_value_ptr(id("K"))->is_reference(), "art::K, " + where);
					check_false(space.get_own_value_ptr(id("loose"))->is_reference(), "art::loose, " + where);
					check_false(held->get_static_field_ptr(id("kept"))->is_reference(), "Held::kept, " + where);
					check_false(held->get_static_field_ptr(id("rate"))->is_reference(), "Held::rate, " + where);
					check_false(held->get_static_field_ptr(id("TOP"))->is_reference(), "Held::TOP, " + where);
					check_false(detail::engine_access::get_global_environment(*e)->get_own_value_ptr(id("plain"))->is_reference(), "::plain, " + where);
				}
			}
		});

		// math::pi and an enum's value have no storage, nor has a constant static in a body: a const T& holds the value
		test("a_const_reference_holds_a_constant_that_has_no_storage", [this]() {
			const std::string no_place = "Cannot take reference of non-lvalue expression (var&/auto& declarations bind locals, subscript chains like arr[i] or grid[y][x], map entries, "
				"object fields like obj.field and C++ properties; computed script properties are not ref-bindable)";
			same_everywhere({ R"JAI(
class C { static const float K = 2.0; } class Made { float v; Made(const float& a) : v(a) {} }
namespace art { enum Kind { a, b = 5 } } int kind(const art::Kind& e) { return cast<int>(e); }
float num(const float& k) { return k; } float usual(const float& k = math::pi) { return k; } float only_read(float& k) { return k; } void put(float& k) { k = 1.0; } float& back() { return math::pi; }
string held() { const float& p = math::pi; const auto& q = math::pi; const float& r = q > 3.0 ? math::pi : C::K; Made made(math::pi);
	return `${p == math::pi} ${q == math::pi} ${r == math::pi} ${made.v == math::pi} ${num(math::pi) == math::pi} ${usual() == math::pi} ${only_read(math::pi) == math::pi}`; }
string refused() { string s; try { auto& p = math::pi; s = "bound"; } catch (e) { s = e; } try { put(math::pi); } catch (e) { s += "; " + e; } try { print(back()); } catch (e) { s += "; " + e; } return s; }
array<float> out; out.resize(8); 0;)JAI", "held();", "refused();", R"JAI(
parallel_for (float& f : out) {
	const float& k = C::K; const float& p = math::pi; const auto& e = art::Kind::b; const float& c = f > 100.0 ? C::K : f; const float& d = f > 100.0 ? f : math::pi;
	f = k + cast<int>(e) * 100 + kind(art::Kind::b) * 1000 + (c == f ? 10000.0 : 0.0) + (d == p ? 20000.0 : 0.0) + (num(math::pi) == p ? 40000.0 : 0.0) + num(C::K);
}
out[7];)JAI", "parallel_for (float& f : out) { auto& p = math::pi; f = p; } out[7];" },
				"0|true true true true true true true|" + no_place + "; Cannot pass non-lvalue to reference parameter 'k' of 'put'; Function with reference return type must return an lvalue reference|75504.0|throw:" +
				"parallel_for: reference declaration reaches captured state 'math' (captured reads are read-only) at 1:49|", "constants held by a const reference");
		});

		test("parallel_reduce_folds_class_instances_through_the_element_proof", [this]() {
			same_everywhere({ R"JAI(
class V2 {
	float x = 0.0; float y = 0.0;
	V2 operator+(V2 o) { V2 r; r.x = x + o.x; r.y = y + o.y; return r; }
}
class Body {
	V2 p; int mass = 1; string tag = "";
	function weight() -> int { return mass * 2 + tag.size(); }
}
function fill(int n) -> array<Body> { array<Body> bs = []; for (int i = 0; i < n; ++i) { Body b = Body(); b.p.x = i % 7; b.p.y = i % 3; b.mass = i % 11; b.tag = `t${(i % 5)}`; bs.push(b); } return bs; }
function step_w(int acc, Body b) -> int { return acc + b.weight() + b.mass; }
function add(int a, int b) -> int { return a + b; }
function step_v(V2 acc, Body b) -> V2 { return acc + b.p; }
function join(V2 a, V2 b) -> V2 { return a + b; }
function serial(int n) -> string { array<Body> bs = fill(n); int w = 0; V2 v; for (auto& b : bs) { w = step_w(w, b); v = step_v(v, b); } return `${to_string(w)} ${to_string(v.x)} ${to_string(v.y)}`; }
function par(int n) -> string { array<Body> bs = fill(n); V2 zero; V2 v = parallel_reduce(bs, zero, step_v, join); return `${to_string(parallel_reduce(bs, 0, step_w, add))} ${to_string(v.x)} ${to_string(v.y)}`; }
function untyped(int n) -> int { var bs = []; for (int i = 0; i < n; ++i) { Body b = Body(); b.mass = i; bs.push(b); } return parallel_reduce(bs, 0, [](int acc, var b) -> int { return acc + b.mass; }, add); }
function aliased() -> string { var hs = []; shared_ptr<Body> h = new Body(); for (int i = 0; i < 40; ++i) { hs.push(h); } try { parallel_reduce(hs, 0, [](int acc, var b) -> int { return acc + 1; }, add); } catch (err) { return err; } return "ran"; }
0;)JAI", "par(900) == serial(900);", "untyped(500);", "aliased();" },
				"0|true|124750|parallel_reduce: input elements 0 and 1 hold the same object (an object the step reaches through a handle element belongs to one element)|",
				"reduce over objects");
		});
	}
};

}

using parallel_lanes_tests = jai::foundry::tests::parallel_lanes_tests;
FOUNDRY_REGISTER(parallel_lanes_tests)
