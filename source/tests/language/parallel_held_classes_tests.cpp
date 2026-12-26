// A class whose instances a region's elements hold below their top level (in an array, a map or a nested array an element
// holds), or that a region's inputs, accumulators, zipped arrays and captures hold, is one of the region's classes: the barrier
// primes its memos (a worker's copy or destruction reads them), pins its operators and walks its destructor, as it does for an
// element's own class.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_held_classes_tests : public suite {
public:
	parallel_held_classes_tests() : suite("Parallel Held Classes") {}

	enum class which { interp, vm, vm_reference };

	static std::string run_on(which w, const std::string& script, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(w == which::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string with_class(std::string text, const std::string& cls) {
		for (size_t at = text.find("$S"); at != std::string::npos; at = text.find("$S", at)) { text.replace(at, 2, cls); }
		return text;
	}

	static std::string serial_form(std::string text) {
		for (size_t at = text.find("parallel_for"); at != std::string::npos; at = text.find("parallel_for", at)) { text.replace(at, 12, "for"); }
		return text;
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{4} }) {
			const std::string tag = what + " (" + std::to_string(workers) + (workers == 1 ? " worker)" : " workers)");
			check_eq(expected, run_on(which::interp, script, workers), tag + ": interpreter");
			check_eq(expected, run_on(which::vm, script, workers), tag + ": vm");
			check_eq(expected, run_on(which::vm_reference, script, workers), tag + ": vm-reference");
		}
	}

	// the statement against its serial loop (a zip's is spelled out)
	void matches_serial(const std::string& script, const std::string& what, const std::string& serial = {}) {
		const std::string expected = run_on(which::interp, serial.empty() ? serial_form(script) : serial, 0);
		check_true(expected.rfind("throw:", 0) != 0, what + ": the serial loop runs (" + expected + ")");
		everywhere(script, expected, what);
	}

	// a plain class, one with a copy constructor (its copy care) and one with a destructor (its destructor tree)
	static constexpr const char* k_classes = R"JAI(
class P { int v = 0; P() {} P(int a) { v = a; } bool operator<(const P& o) { return v < o.v; } bool operator==(const P& o) { return v == o.v; } }
class C { int v = 0; C() {} C(int a) { v = a; } C(const C& o) { v = o.v + 100; } bool operator<(const C& o) { return v < o.v; } bool operator==(const C& o) { return v == o.v; } }
class D { int v = 0; D() {} D(int a) { v = a; } ~D() { int k = v; } bool operator<(const D& o) { return v < o.v; } bool operator==(const D& o) { return v == o.v; } }
)JAI";

	void forge_tests() override {
		test("an_element_container_of_instances_copies_on_a_lane", [this]() {
			struct shape { const char* text; bool captured; const char* serial = nullptr; };
			const shape shapes[] = {
				// an array of instances
				{ R"JAI(array<array<$S>> xs; for (int i = 0; i < 64; ++i) { xs.push([$S(i), $S(i + 1)]); }
parallel_for (auto& c : xs) { auto s = c; c[0].v = s[1].v * 2; }
to_string(xs[5][0].v) + " " + to_string(xs[63][1].v))JAI", false },
				// a map of instances
				{ R"JAI(array<map<string, $S>> xs; for (int i = 0; i < 64; ++i) { xs.push({"a": $S(i), "b": $S(i + 1)}); }
parallel_for (auto& m : xs) { auto t = m; m["a"].v = t["b"].v + 1; }
to_string(xs[5]["a"].v) + " " + to_string(xs[63]["b"].v))JAI", false },
				// an array of arrays of instances
				{ R"JAI(array<array<array<$S>>> xs; for (int i = 0; i < 64; ++i) { xs.push([[$S(i)], [$S(i + 1), $S(2)]]); }
parallel_for (auto& d : xs) { auto t = d; d[0][0].v = t[1][1].v + t[1][0].v; }
to_string(xs[5][0][0].v) + " " + to_string(xs[63][1][0].v))JAI", false },
				// an untyped array holding instances
				{ R"JAI(array<var> xs; for (int i = 0; i < 64; ++i) { xs.push([$S(i), 5]); }
parallel_for (auto& x : xs) { auto t = x; x[1] = t[0].v; }
to_string(xs[5][1]) + " " + to_string(xs[63][0].v))JAI", false },
				// a field of the element's class
				{ R"JAI(class E { array<$S> items; } array<E> xs; for (int i = 0; i < 64; ++i) { E e; e.items = [$S(i), $S(i + 1)]; xs.push(e); }
parallel_for (auto& e : xs) { auto t = e.items; e.items[0].v = t[1].v; }
to_string(xs[5].items[0].v) + " " + to_string(xs[63].items[1].v))JAI", false },
				// a zipped array
				{ R"JAI(array<array<$S>> xs; array<int> outs; for (int i = 0; i < 64; ++i) { xs.push([$S(i), $S(i + 1)]); outs.push(0); }
parallel_for (auto& o, auto& c : outs, xs) { auto s = c; o = s[0].v + s[1].v; }
to_string(outs[5]) + " " + to_string(outs[63]))JAI", false,
				  "for (int k = 0; k < 64; ++k) { auto s = xs[k]; outs[k] = s[0].v + s[1].v; }" },
				// a captured array, read by index into an index-written array
				{ R"JAI(array<array<$S>> xs; array<int> outs; for (int i = 0; i < 64; ++i) { xs.push([$S(i), $S(i + 1)]); outs.push(0); }
parallel_for (int i = 0; i < 64; ++i) { auto s = xs[i]; outs[i] = s[1].v; }
to_string(outs[5]) + " " + to_string(outs[63]))JAI", true },
				// an index-written array of arrays of instances
				{ R"JAI(array<array<$S>> xs; array<array<$S>> outs; for (int i = 0; i < 64; ++i) { xs.push([$S(i), $S(i + 1)]); outs.push([]); }
parallel_for (int i = 0; i < 64; ++i) { outs[i] = xs[i]; }
to_string(outs[5][0].v) + " " + to_string(outs[63][1].v))JAI", true },
			};
			for (const char* cls : { "P", "C", "D" }) {
				size_t index = 0;
				for (const shape& s : shapes) {
					const std::string what = std::string(cls) + " shape " + std::to_string(index++);
					if (s.captured && std::string(cls) != "P") { continue; }   // a captured D is refused, and a worker's view of a captured C is itself a copy
					const std::string script = std::string(k_classes) + with_class(s.text, cls);
					if (!s.serial) {
						matches_serial(script, what);
						continue;
					}
					const size_t statement = script.find("parallel_for");
					matches_serial(script, what, script.substr(0, statement) + with_class(s.serial, cls) + script.substr(script.find('\n', statement)));
				}
			}
		});

		// a map's key objects are its own and found by their value: an element's map, a captured one and a captured object's answer as the plain
		// loop does, the keys' texts included, and the program finds its keys afterwards. A class without an order or a hash keys by identity,
		// which a worker's copy loses: that map stays refused
		test("a_map_with_class_keys_is_an_elements_or_a_captured_values_like_any_other", [this]() {
			const auto program = [](const std::string& operators, const std::string& body) {
				return "class Name { string text = \"\"; int n = 0; Name() {} Name(string t, int i) { text = t + \" of a length no small buffer holds\"; n = i; } " + operators + R"JAI( }
class Shelf { map<Name, int> stock; map<Name, array<string>> notes; int out = 0;
	Shelf() { for (int i = 0; i < 5; ++i) { stock[Name("key", i)] = i * 10; notes[Name("key", i)] = ["a note", `${i}`]; } }
	int ask(int i) { return stock.get(Name("key", i), -1); } }
Shelf one; map<Name, int> alone = one.stock; array<Shelf> many = [Shelf(), Shelf()]; array<Shelf> shelves; for (int i = 0; i < 24; ++i) { shelves.push(Shelf()); }
parallel_for (auto& s : shelves) { )JAI" + body + R"JAI( }
int total = 0; for (const auto& s : shelves) { total += s.out; for (const auto& [name, v] : s.stock) { total += v * name.n; } }
`${total} ${shelves[5].stock.has(Name("key", 3))} ${shelves[5].stock.size()} ${shelves[23].stock.keys()[0].text.size()} ${one.stock.size()} ${alone.has(Name("key", 4))}`)JAI";
			};
			for (const char* operators : { "bool operator<(const Name& o) { return n < o.n || (n == o.n && text < o.text); }", "int operator<=>(const Name& o) { return n - o.n; }",
			                               "int hash() { return n; } bool operator==(const Name& o) { return n == o.n && text == o.text; }" }) {
				for (const char* body : {
					R"(s.out = s.stock[Name("key", 3)] + s.ask(2);)",
					R"(s.stock[Name("key", 3)] += 1; s.stock[Name("new", 9)] = 4; s.out = s.stock.size();)",
					R"(for (const auto& [name, v] : s.stock) { s.out += v + name.text.size(); })",
					R"(s.stock.erase(Name("key", 1)); s.out = s.stock.size() + s.notes[Name("key", 2)][1].size();)",
					R"(s.out = alone[Name("key", 3)] + alone.size();)",
					R"(for (const auto& [name, v] : alone) { s.out += v + name.text.size(); })",
					R"(s.out = one.ask(4) + one.notes[Name("key", 2)].size();)",
					R"(s.out = many[1].ask(4) + (many[0].stock.has(Name("key", 7)) ? 1 : 0);)",
					R"(map<Name, int> mine = alone; mine[Name("own", 8)] = 1; s.out = mine.size();)",
				}) { matches_serial(program(operators, body), std::string(body) + " with " + operators); }
			}
			for (const char* operators : { "", "int hash() { return n; }" }) {
				for (const char* body : {
					R"(for (const auto& [name, v] : alone) { s.out += v + name.text.size(); })",
					R"(for (const auto& [name, v] : one.stock) { s.out += v + one.stock[name]; })",
					R"(s.out = one.ask(4) + many[1].stock.size();)",
					R"(map<Name, int> mine = alone; for (const auto& [name, v] : mine) { s.out += mine[name]; })",
				}) { matches_serial(program(operators, body), std::string(body) + " with keys by identity, " + operators); }
			}
		});

		test("every_region_primes_what_its_lanes_read", [this]() {
			// each run moves the definition epoch, so each region's lanes would fill the held classes' memos at once: a copy
			// constructor that a half-filled copy fact skips shows as a wrong sum
			const std::string setup = std::string(k_classes) + "array<array<C>> xs; for (int i = 0; i < 512; ++i) { xs.push([C(i), C(1)]); } int total = 0;";
			const std::string expected = run_on(which::interp, setup + "for (auto& c : xs) { auto s = c; c[0].v = s[1].v; } for (auto& c : xs) { total += c[0].v; } total;", 0);
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
				e->vm_reference_mode(w == which::vm_reference);
				stdlib::register_all(*e);
				e->execution_budget(0);
				e->parallel_thread_count(8);
				e->execute(setup);
				const std::string tag = w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference";
				for (int run = 0; run < 40; ++run) {
					const std::string got = e->execute(R"JAI(
parallel_for (auto& c : xs) { auto s = c; c[0].v = s[1].v; }
total = 0; for (auto& c : xs) { total += c[0].v; } total;)JAI").to_string();
					check_eq(expected, got, tag + " run " + std::to_string(run));
				}
			}
		});

		test("a_method_reads_a_global_container_of_instances", [this]() {
			// a pinned method's capture: its classes copy on the lane as the body's captures' do
			for (const char* cls : { "P" }) {
				matches_serial(std::string(k_classes) + with_class(R"JAI(
array<array<$S>> G; for (int i = 0; i < 3; ++i) { G.push([$S(i)]); }
class H { array<$S> items; }
H HOLDER; HOLDER.items = [$S(4), $S(5)];
class E { int n = 0; int m() { auto t = G; auto u = HOLDER.items; return t.size() + u[1].v; } }
array<E> xs; for (int i = 0; i < 64; ++i) { xs.push(E()); }
parallel_for (auto& e : xs) { e.n = e.m(); }
to_string(xs[5].n) + " " + to_string(xs[63].n))JAI", cls), std::string(cls) + " method capture");
			}
		});

		test("transform_and_reduce_copy_the_instances_their_elements_hold", [this]() {
			for (const char* cls : { "P", "C", "D" }) {
				const std::string decls = std::string(k_classes) + with_class(R"JAI(
array<array<$S>> xs; for (int i = 0; i < 64; ++i) { xs.push([$S(i), $S(i + 1)]); }
array<int> ns; for (int i = 0; i < 64; ++i) { ns.push(i); }
int first(array<$S> c) { c[0].v = 7; return c[0].v + c[1].v; }
int add_first(int acc, array<$S> c) { return acc + c[1].v; }
int plus(int a, int b) { return a + b; }
void fold(array<$S>& acc, int x) { auto t = acc; acc[0].v = t[0].v + x; }
array<$S> merge(array<$S> a, array<$S> b) { a[0].v = a[0].v + b[0].v; return a; }
)JAI", cls);
				const std::string transformed = run_on(which::interp, decls + "int sum = 0; for (auto& c : xs) { sum += first(c); } sum;", 0);
				everywhere(decls + "int sum = 0; for (int r : parallel_transform(xs, first)) { sum += r; } sum;", transformed, std::string(cls) + " transform");
				const std::string reduced = run_on(which::interp, decls + "int sum = 0; for (auto& c : xs) { sum = add_first(sum, c); } sum;", 0);
				everywhere(decls + "parallel_reduce(xs, 0, add_first, plus);", reduced, std::string(cls) + " reduce input");
				// 64 elements fold in four chunks of 16, each from its own copy of init, combined left to right
				const std::string folded = run_on(which::interp, decls + with_class(R"JAI(
array<$S> init = [$S(0)]; array<$S> result;
for (int c = 0; c < 4; ++c) {
	array<$S> acc = init;
	for (int k = c * 16; k < c * 16 + 16; ++k) { fold(acc, ns[k]); }
	if (c == 0) { result = acc; } else { result = merge(result, acc); }
}
result[0].v;)JAI", cls), 0);
				const std::string reduce = decls + with_class("parallel_reduce(ns, [$S(0)], fold, merge)[0].v;", cls);
				if (std::string(cls) == "C") {   // its copies count: held to the one-worker region's value on every backend
					const std::string one_worker = run_on(which::interp, reduce, 1);
					check_true(one_worker.rfind("throw:", 0) != 0, "C reduce accumulator runs (" + one_worker + ")");
					everywhere(reduce, one_worker, "C reduce accumulator");
				} else {
					everywhere(reduce, folded, std::string(cls) + " reduce accumulator");
				}
			}
		});

		// a slot declared P holds a D whose handle reaches an object every element shares: the object's class is judged, not the slot's
		test("a_base_slot_is_judged_by_the_object_it_holds", [this]() {
			const std::string decls = R"JAI(class S { int n = 0; } auto s = make_shared<S>(); string r = "ran";
class P { int k = 0; void step() { k += 1; } }
class D : P { shared_ptr<S> s; void step() override { s.n += 1; k += 2; } }
class H { P p; } class HH { H h; } class HA { array<P> ps; } class HM { map<int, P> ps; }
P made() { D d; d.s = s; P q = d; return q; }
array<int> ns; for (int i = 0; i < 64; ++i) { ns.push(i); }
)JAI";
			const std::string shapes = " (only value-semantic shapes are: primitives, strings, math vectors, value containers, flat value-class instances and distinct handles to them)";
			const std::string captured = "' is not value-semantic (an object holding a handle, a function, a var field or a C++ object)";
			const struct { const char* build; const char* region; std::string refused; } rows[] = {
				{ "array<P> b; for (int i : ns) { b.push(made()); }", "parallel_for (auto& x : b) { x.step(); }",
				  "parallel_for: element 0 (D) cannot be proven exclusive: field 's' holds shared_ptr<S>" + shapes },
				{ "array<H> b; for (int i : ns) { H h; h.p = made(); b.push(h); }", "parallel_for (auto& x : b) { x.p.step(); }",
				  "parallel_for: element 0 (H) cannot be proven exclusive: field 'p.s' holds shared_ptr<S>" + shapes },
				{ "array<H> b; for (int i : ns) { b.push(H{made()}); }", "parallel_for (auto& x : b) { x.p.step(); }",
				  "parallel_for: element 0 (H) cannot be proven exclusive: field 'p.s' holds shared_ptr<S>" + shapes },
				{ "array<HH> b; for (int i : ns) { HH h; h.h.p = made(); b.push(h); }", "parallel_for (auto& x : b) { x.h.p.step(); }",
				  "parallel_for: element 0 (HH) cannot be proven exclusive: field 'h.p.s' holds shared_ptr<S>" + shapes },
				{ "array<HA> b; for (int i : ns) { HA h; h.ps.push(made()); b.push(h); }", "parallel_for (auto& x : b) { x.ps[0].step(); }",
				  "parallel_for: element 0 (HA) cannot be proven exclusive" + shapes },
				{ "array<HM> b; for (int i : ns) { HM h; h.ps[1] = made(); b.push(h); }", "parallel_for (auto& x : b) { x.ps[1].step(); }",
				  "parallel_for: element 0 (HM) cannot be proven exclusive" + shapes },
				{ "array<array<P>> b; for (int i : ns) { b.push([made()]); }", "parallel_for (auto& x : b) { x[0].step(); }",
				  "parallel_for: element 0 (array<P>) cannot be proven exclusive" + shapes },
				{ "array<map<int, P>> b; for (int i : ns) { map<int, P> m; m[1] = made(); b.push(m); }", "parallel_for (auto& x : b) { x[1].step(); }",
				  "parallel_for: element 0 (map<int,P>) cannot be proven exclusive" + shapes },
				{ "array<shared_ptr<P>> b; for (int i : ns) { b.push(make_shared<D>(D{0, s})); }", "parallel_for (auto& x : b) { x.step(); }",
				  "parallel_for: element 0 (D) cannot be proven exclusive: field 's' holds shared_ptr<S>" + shapes },
				{ "array<P> b; for (int i : ns) { b.push(made()); }", "parallel_for (auto& n, auto& x : ns, b) { x.step(); }",
				  "parallel_for: zipped array 2 element 0 (D) cannot be proven exclusive: field 's' holds shared_ptr<S>" },
				{ "array<P> b; for (int i : ns) { b.push(made()); }", "auto ks = parallel_transform(b, (P x) => { x.step(); return x.k; });",
				  "parallel_transform: element 0: value is not value-semantic (object)" },
				{ "array<H> b; for (int i : ns) { b.push(H{made()}); }", "auto ks = parallel_transform(b, (H x) => { x.p.step(); return x.p.k; });",
				  "parallel_transform: element 0: value is not value-semantic (object)" },
				{ "array<P> b; for (int i : ns) { b.push(made()); }", "auto k = parallel_reduce(b, 0, (int a, P x) => a + x.k, (int a, int c) => a + c);",
				  "parallel_reduce: input element 0 (D) cannot be proven exclusive: field 's' holds shared_ptr<S>" },
				{ "P q = made();", "parallel_for (auto& n : ns) { P c = q; n = c.k; }", "parallel_for: captured name 'q" + captured },
				{ "HA h; h.ps.push(made());", "parallel_for (auto& n : ns) { P c = h.ps[0]; n = c.k; }", "parallel_for: captured name 'h" + captured },
				{ "HM h; h.ps[1] = made();", "parallel_for (auto& n : ns) { P c = h.ps[1]; n = c.k; }", "parallel_for: captured name 'h" + captured },
				{ "HA h; h.ps.push(made()); array<HA> hs = [h];", "parallel_for (auto& n : ns) { P c = hs[0].ps[0]; n = c.k; }", "parallel_for: captured name 'hs" + captured },
			};
			for (const auto& row : rows) {
				everywhere(decls + row.build + " try { " + row.region + " } catch (e) { r = e; } r + \" \" + to_string(s.n);", row.refused + " 0", row.region);
			}
		});

		// a D of values alone runs, whatever the slot's class: each element steps once, by its own class's method, and a text its
		// objects share stays each one's own
		test("a_base_slot_that_holds_a_derived_value_runs_exactly", [this]() {
			const std::string decls = R"JAI(string big = "a text the objects share, longer than a small one";
class P { int k = 0; void step() { k += 1; } }
class D : P { int z = 0; void step() override { k += 2; z += 1; } }
class E : P { string t = ""; void step() override { t += "x"; k += t.size(); } }
class H { P p; } class HA { array<P> ps; }
P make(int i) { if (i % 3 == 0) { return P(); } if (i % 3 == 1) { return D(); } E e; e.t = big; return e; }
int sum = 0;
)JAI";
			matches_serial(decls + "array<P> b; for (int i = 0; i < 600; ++i) { P q = make(i); b.push(q); } parallel_for (auto& x : b) { x.step(); } for (auto& x : b) { sum += x.k; } to_string(sum) + big;", "elements");
			matches_serial(decls + "array<H> b; for (int i = 0; i < 600; ++i) { b.push(H{make(i)}); } parallel_for (auto& x : b) { x.p.step(); } for (auto& x : b) { sum += x.p.k; } to_string(sum) + big;", "fields");
			matches_serial(decls + "array<HA> b; for (int i = 0; i < 600; ++i) { b.push(HA{[make(i)]}); } parallel_for (auto& x : b) { x.ps[0].step(); } for (auto& x : b) { sum += x.ps[0].k; } to_string(sum) + big;", "a field's array");
		});

		// a reload that takes D's base away leaves its objects in the slots declared P
		test("an_object_whose_class_lost_its_base_is_judged_by_its_class", [this]() {
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
				e->vm_reference_mode(w == which::vm_reference);
				stdlib::register_all(*e);
				e->parallel_thread_count(4);
				e->execute("class S { int n = 0; } auto s = make_shared<S>(); class P { int k = 0; } class D : P { int z = 0; } class H { P p; } "
				           "var made = D(); array<P> b; array<H> hs; for (int i = 0; i < 64; ++i) { P q = made; b.push(q); hs.push(H{q}); }");
				e->execute("class D { shared_ptr<S> held = s; }");
				const auto refusal = [&](const std::string& region) { return e->execute("string r = \"ran\"; try { " + region + " } catch (e) { r = e; } r;").as_string(); };
				check_true(refusal("parallel_for (auto& x : b) { P c = x; }").find("element 0 (D) cannot be proven exclusive: field 'held' holds shared_ptr<S>") != std::string::npos, "the element");
				check_true(refusal("parallel_for (auto& x : hs) { P c = x.p; }").find("element 0 (H) cannot be proven exclusive: field 'p.held' holds shared_ptr<S>") != std::string::npos, "the field");
			}
		});

		test("method_forms_admit_what_their_namespace_forms_admit", [this]() {
			// c.sort() orders an element's held instances by their class's operator< as array::sort(c) does, and an operator< that
			// writes enclosing state is refused alike in both forms; the comparing observers run on held instances too
			const std::string decls = std::string(k_classes) + R"JAI(
int calls = 0;
class Counted { int v = 0; Counted() {} Counted(int a) { v = a; } bool operator<(const Counted& o) { calls = calls + 1; return v < o.v; } }
array<array<P>> ps; array<array<C>> cs; array<array<D>> ds; array<array<Counted>> ks;
for (int i = 0; i < 64; ++i) {
	ps.push([P(i % 5), P(i % 3), P(4)]); cs.push([C(i % 5), C(i % 3), C(4)]); ds.push([D(i % 5), D(i % 3), D(4)]);
	ks.push([Counted(2), Counted(1)]);
}
)JAI";
			matches_serial(decls + R"JAI(
parallel_for (auto& c : ps) { c.sort(); }
parallel_for (auto& c : cs) { c.sort(); }
parallel_for (auto& c : ds) { c.sort(); }
to_string(ps[7][0].v) + to_string(ps[7][2].v) + to_string(cs[7][0].v) + to_string(ds[63][0].v))JAI", "the method form");
			matches_serial(decls + R"JAI(
parallel_for (auto& c : ps) { c = array::sort(c); }
parallel_for (auto& c : cs) { c = array::sort(c); }
parallel_for (auto& c : ds) { c = array::sort(c); }
to_string(ps[7][0].v) + to_string(ps[7][2].v) + to_string(cs[7][0].v) + to_string(ds[63][0].v))JAI", "the namespace form");
			matches_serial(decls + R"JAI(
parallel_for (auto& c : ps) { c.push(P((c.contains(P(4)) ? 100 : 0) + c.index_of(P(1)) + (c.has(P(3)) ? 10 : 0))); }
parallel_for (auto& c : ds) { c.erase(c.index_of(D(4))); c.reverse(); }
parallel_for (auto& c : cs) { auto r = array::reverse(c); c[0].v = r[0].v; }
to_string(ps[1][3].v) + " " + to_string(ps[13][3].v) + " " + to_string(ds[9].size()) + to_string(ds[9][0].v) + " " + to_string(cs[9][0].v))JAI",
			               "the comparing observers and reverse");
			// a resize builds its new elements with T() wherever the statement can type the array, in either form: the element by
			// the range's declared type, a typed local, a field of the element's class
			matches_serial(decls + R"JAI(
class E { array<C> items; } array<E> es; for (int i = 0; i < 64; ++i) { es.push(E()); }
parallel_for (auto& c : ps) { c.resize(4); }
parallel_for (auto& c : cs) { c = array::resize(c, 5); }
parallel_for (auto& c : ds) { array<D> t = c; t = array::resize(t, 6); c = t; }
parallel_for (auto& e : es) { e.items = array::resize(e.items, 2); e.items.resize(3); }
to_string(ps[7].size()) + to_string(cs[7].size()) + to_string(cs[7][4].v) + to_string(ds[7].size()) + to_string(es[7].items.size()))JAI",
			               "resize in both forms");
			const std::string refused = run_on(which::interp, decls + "parallel_for (auto& c : ks) { c = array::sort(c); } calls;", 4);
			check_true(refused.rfind("throw:body writes enclosing state 'calls' in operator '<' of 'Counted' at 7:", 0) == 0, "the namespace form's refusal: " + refused);
			for (const char* body : { "parallel_for (auto& c : ks) { c.sort(); }", "parallel_for (auto& c : ks) { c = array::sort(c); }" }) {
				everywhere(decls + body + " calls;", refused, body);
			}
		});
	}
};

}

using parallel_held_classes_tests = jai::foundry::tests::parallel_held_classes_tests;
FOUNDRY_REGISTER(parallel_held_classes_tests)
