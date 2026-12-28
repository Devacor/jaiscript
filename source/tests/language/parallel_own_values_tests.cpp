// What a parallel body holds for itself (its element and what the element holds, an object it made, a value a builtin handed
// it) behaves as it does in the serial loop on every backend, at one worker and at eight.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_own_values_tests : public suite {
public:
	parallel_own_values_tests() : suite("Parallel Own Values") {}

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

	static std::string serial_form(std::string text) {
		for (size_t at = text.find("parallel_for"); at != std::string::npos; at = text.find("parallel_for", at)) { text.replace(at, 12, "for"); }
		return text;
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{8} }) {
			const std::string tag = what + " (" + std::to_string(workers) + (workers == 1 ? " worker)" : " workers)");
			check_eq(expected, run_on(which::interp, script, workers), tag + ": interpreter");
			check_eq(expected, run_on(which::vm, script, workers), tag + ": vm");
			check_eq(expected, run_on(which::vm_reference, script, workers), tag + ": vm-reference");
		}
	}

	// the statement against its serial loop, and against the text the test states
	void matches_serial(const std::string& script, const std::string& expected, const std::string& what) {
		check_eq(expected, run_on(which::interp, serial_form(script), 0), what + ": the serial loop");
		everywhere(script, expected, what);
	}

	// the statement against its serial loop, whose result the interpreter gives
	void as_serial(const std::string& script, const std::string& what, const std::string& serial = {}) {
		const std::string expected = run_on(which::interp, serial.empty() ? serial_form(script) : serial, 0);
		check_true(expected.rfind("throw:", 0) != 0, what + ": the serial loop runs (" + expected + ")");
		everywhere(script, expected, what);
	}

	void refused(const std::string& script, const std::string& text, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{8} }) {
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				const std::string got = run_on(w, script, workers);
				check_true(got.rfind("throw:", 0) == 0 && got.find(text) != std::string::npos, what + " (" + std::to_string(workers) + "): " + got);
			}
		}
	}

	// The routes by which code could write a part of a by-value element (o is the route's result; tmp a Leaf the body made).
	// core: the routes the forms that share parallel_transform's walk run beside it
	struct part_route { std::string name; std::string body; bool core; };
	static const std::vector<part_route>& part_routes() {
		static const std::vector<part_route> routes{
			{ "method_named_as_a_builtin", "o = n.child.size();", true },
			{ "method_named_as_a_builtin_with_an_argument", "o = n.child.get(1);", false },
			{ "nested_part", "o = n.mid.child.size();", false },
			{ "array_element", "o = n.items[0].size();", true },
			{ "map_value", R"(o = n.kids["a"].size();)", true },
			{ "operator", "o = n.child + 1;", true },
			{ "operator_on_an_array_element", "o = n.items[0] + 1;", false },
			{ "unary_operator", "o = -n.child;", false },
			{ "comparison", "o = n.child < 3 ? 1 : 0;", false },
			{ "equality", "o = n.child == PROBE ? 1 : 0;", false },
			{ "subscript_operator", "o = n.child[2];", false },
			{ "conversion", "int x = n.child; o = x;", true },
			{ "conversion_of_a_map_value", R"(int x = n.kids["a"]; o = x;)", false },
			{ "cast", "o = cast<int>(n.child);", false },
			{ "condition", "if (n.child) { o = 1; }", false },
			{ "text", R"(string s = "a" + n.child; o = s.size();)", true },
			{ "format", R"(string s = format("{}", n.child); o = s.size();)", false },
			{ "method_reference_parameter", "o = tmp.take(n.child);", true },
			{ "operator_reference_parameter", "o = tmp * n.child;", false },
			{ "constructor_reference_parameter", "Taker t(n.child); o = t.got;", false },
			{ "primitive_to_a_method_reference_parameter", "o = tmp.poke(n.id);", true },
			{ "primitive_to_a_constructor_reference_parameter", "IntTaker t(n.id); o = t.got;", true },
			{ "primitive_to_a_constructor_call", "IntTaker t = IntTaker(n.id); o = t.got;", false },
			{ "primitive_to_a_function_reference_parameter", "bump(n.id); o = n.id;", false },
			{ "reference_a_builtin_hands_back", "o = n.items.first().size();", true },
			{ "mutator_on_a_reference_a_builtin_hands_back", "n.rows.first().push(9); o = n.rows.first().size();", false },
			{ "map_get", R"(o = n.kids.get("a").size();)", false },
			{ "loop_by_reference_over_a_reference_a_builtin_hands_back", "for (auto& x : n.rows.first()) { x = 50; } o = n.rows[0][0];", false },
			{ "contains_runs_the_elements_operator", "o = n.items.contains(PROBE) ? 1 : 0;", true },
			{ "index_of_runs_the_elements_operator", "o = n.items.index_of(PROBE);", false },
			{ "conditional_receiver", "o = (n.id == 0 ? n.child : n.mid.child).size();", false },
			{ "by_value_argument", "o = byval(n.child);", false },
			{ "by_value_loop_variable", "for (auto l : n.items) { o += l.size(); }", false },
			{ "a_nested_blocks_own_n", "{ Node n = OTHER; o += n.child.size(); } o += n.child.size();", true },
			{ "plain_reads", R"(o = n.id + n.ids[0] + n.rows[0][0] + n.name.size() + n.ids.size() + n.child.v + n.kids["a"].v + n.items[0].v + n.ids.index_of(1);)", true },
		};
		return routes;
	}

	static std::string part_routes_head() {
		return R"JAI(class Leaf { int v = 0;
	int size() { v += 1; return v; }
	int get(int i) { v += 1; return v + i; }
	int operator+(int x) { v += 1; return v + x; }
	int operator-() { v += 1; return v; }
	bool operator<(int x) { v += 1; return v < x; }
	bool operator==(const Leaf& o) { v += 1; return false; }
	int operator[](int i) { v += 1; return v + i; }
	operator int() { v += 1; return v; }
	explicit operator bool() { v += 1; return true; }
	string to_string() { v += 1; return "leaf"; }
	int take(Leaf& o) { o.v += 1; return o.v; }
	int operator*(Leaf& o) { o.v += 1; return o.v; }
	int poke(int& x) { x += 100; return x; }
}
class Taker { int got = 0; Taker() {} Taker(Leaf& l) { l.v += 1; got = l.v; } }
class IntTaker { int got = 0; IntTaker() {} IntTaker(int& x) { x += 100; got = x; } }
class Mid { Leaf child; }
class Node { Leaf child; Mid mid; array<Leaf> items; map<string, Leaf> kids; array<array<int>> rows; array<int> ids; int id = 0; string name = "nm"; }
function mk() -> array<Node> {
	array<Node> ns;
	for (int i = 0; i < 16; ++i) { Node n; n.id = i; n.items.push(Leaf()); n.kids["a"] = Leaf(); n.rows.push([1]); n.ids.push(1); ns.push(n); }
	return ns;
}
function state(array<Node>& ns) -> int {
	int s = 0;
	for (const auto& n : ns) { s += n.child.v + n.mid.child.v + n.items[0].v + n.kids["a"].v + n.rows[0].size() + n.rows[0][0] + n.ids[0] + n.id + n.name.size(); }
	return s;
}
function bump(int& x) { x += 100; }
function byval(Leaf l) -> int { return l.size(); }
function sink(int v) {}
function add(int a, int b) -> int { return a + b; }
Leaf PROBE;
Node OTHER;
string r = "";
int moved = 0;
)JAI";
	}

	// One program over the routes. form 't': parallel_transform, 'p': parallel_for over a by-value loop variable, 'r':
	// parallel_reduce (serial: the loop each one is); 'a': a function's by-value parameter, 'l': a by-value local, both serial code
	static std::string part_routes_script(const std::string& forms, bool serial) {
		std::string text = part_routes_head();
		const auto& routes = part_routes();
		for (const char form : forms) {
			for (size_t i = 0; i < routes.size(); ++i) {
				if (form != 't' && form != 'a' && form != 'l' && !routes[i].core) { continue; }
				const std::string k = std::string(1, form) + std::to_string(i), body = routes[i].body;
				const std::string source = "array<Node> ns" + k + " = mk(); int before" + k + " = state(ns" + k + ");\n";
				const std::string tally = "if (state(ns" + k + ") != before" + k + ") { moved += 1; r += \"[" + std::string(1, form) + " " + routes[i].name + " wrote its source] \"; }\n";
				if (form == 't') {
					text += "function f" + k + "(Node n) -> int { Leaf tmp; int o = 0; " + body + " return o; }\n" + source;
					text += serial ? "array<int> out" + k + "; for (auto n : ns" + k + ") { out" + k + ".push(f" + k + "(n)); }\n"
					               : "auto out" + k + " = parallel_transform(ns" + k + ", f" + k + ");\n";
					text += "{ int total = 0; for (auto v : out" + k + ") { total += v; } r += to_string(total) + \" \"; }\n" + tally;
				} else if (form == 'p') {
					text += source + std::string(serial ? "for" : "parallel_for") + " (Node n : ns" + k + ") { Leaf tmp; int o = 0; " + body + " sink(o); }\n" + tally;
				} else if (form == 'r') {
					text += "function f" + k + "(int acc, Node n) -> int { Leaf tmp; int o = 0; " + body + " return acc + o; }\n" + source;
					text += serial ? "int got" + k + " = 0; for (auto n : ns" + k + ") { got" + k + " = f" + k + "(got" + k + ", n); }\n"
					               : "int got" + k + " = parallel_reduce(ns" + k + ", 0, f" + k + ", add);\n";
					text += "r += to_string(got" + k + ") + \" \";\n" + tally;
				} else if (form == 'a') {
					text += "function f" + k + "(Node n) -> int { Leaf tmp; int o = 0; " + body + " return o; }\n" + source;
					text += "for (int i = 0; i < 16; ++i) { sink(f" + k + "(ns" + k + "[i])); }\n" + tally;
				} else {
					text += "function f" + k + "(array<Node>& ns, int i) -> int { Node n = ns[i]; Leaf tmp; int o = 0; " + body + " return o; }\n" + source;
					text += "for (int i = 0; i < 16; ++i) { sink(f" + k + "(ns" + k + ", i)); }\n" + tally;
				}
			}
		}
		return text + "r + \"moved \" + to_string(moved)";
	}

	static bool ends_with(const std::string& text, const std::string& tail) {
		return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
	}

	// whether two elements' field named `field` still share one string node
	static bool strings_shared(engine& e, const std::string& array, const std::string& field) {
		const script_value a = e.execute(array + "[0]." + field), b = e.execute(array + "[1]." + field);
		return a.unchecked_string_handle().get() == b.unchecked_string_handle().get();
	}

	void forge_tests() override {
		// The workers share the array their loop variables view, and its count is no atomic one: a reference to a part of the element
		// that counted in it would lose counts between threads, and the array would die under the loop
		test("a_reference_to_a_part_of_the_element_counts_in_nothing_the_workers_share", [this]() {
			const std::string before = R"JAI(class Gate { float open = 1.0; }
class Yard { Gate door; math::vec3 pos = math::vec3(1.0, 2.0, 3.0); }
Yard& same(Yard& y) { return y; }
int by_gate(Gate& g) { return holders(); }
int by_float(float& f) { return holders(); }
void widen(Gate& g) { g.open += 1.0; }
bool c = false; array<Yard> ES; array<int> out; for (int i = 0; i < 256; ++i) { ES.push(Yard()); out.push(0); }
)JAI";
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
					const std::string tag = std::string(w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference") + ", " + std::to_string(workers) + " workers: ";
					auto e = jai::foundry::make_default_engine();
					e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(w == which::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					script_array* shared = nullptr;
					const auto holders = [&shared]() -> int64_t { return shared ? static_cast<int64_t>(jai::detail::cb_from_object(shared)->get_strong_count()) : 0; };
					e->add_function("holders", holders);
					e->execute(before);
					shared = const_cast<script_array*>(e->get_variable("ES").deref().unchecked_array_node());
					e->execute("parallel_for (auto& o, auto& e : out, ES) { widen(e.door); }");
					const int64_t outside = holders();
					const uint32_t references = shared->live_elem_refs;
					if (workers == 1) {   // one thread: the count a bound reference would add stands still while the callee reads it
						const auto seen = [&](const std::string& value) { return e->execute("parallel_for (auto& o, auto& e : out, ES) { o = " + value + "; }\nto_json(out)").as<std::string>(); };
						const std::string unbound = seen("holders()");
						for (const char* value : { "by_gate(e.door)", "by_gate(same(e).door)", "by_float(e.pos.x)", "by_float(same(e).pos.x)" }) { check_eq(unbound, seen(value), tag + value); }
					}
					for (const char* body : { "widen(same(e).door);", "(c ? e : e).pos.x += 1.0;" }) {
						e->execute(std::string("for (int k = 0; k < 100; ++k) { parallel_for (auto& o, auto& e : out, ES) { ") + body + " } }");
						check_eq(outside, holders(), tag + body + " the array's holders");
						check_eq(references, shared->live_elem_refs, tag + body + " the array's references");
					}
					check_eq(std::string("256 26112 25856"),
					         e->execute("float open = 0.0; float x = 0.0; for (const auto& y : ES) { open += y.door.open; x += y.pos.x; } `${ES.size()} ${cast<int>(open)} ${cast<int>(x)}`").as<std::string>(),
					         tag + "every element's writes");
				}
			}
		});

		test("a_string_mutator_writes_the_part_of_the_element_it_names", [this]() {
			matches_serial(R"JAI(class T { string name = "abc"; utf8_string u = "üb"; array<string> parts; }
array<T> ts; for (int i = 0; i < 64; ++i) { T t; t.parts = ["xy" + to_string(i)]; ts.push(t); }
parallel_for (auto& t : ts) { t.name.reverse(); t.parts[0].reverse(); t.u.append("!"); t.name.pad_left(5, "-"); }
ts[7].name + " " + ts[7].parts[0] + " " + ts[7].u + " " + ts[63].parts[0])JAI", "--cba 7yx üb! 36yx", "a field, a field's element");
			matches_serial(R"JAI(array<array<string>> rows; for (int i = 0; i < 64; ++i) { rows.push(["ab" + to_string(i), "q"]); }
parallel_for (auto& r : rows) { r[0].reverse(); r[1].append("!"); r[0].to_upper(); }
rows[7][0] + " " + rows[63][0] + " " + rows[63][1])JAI", "7BA 36BA q!", "an element's element");
			matches_serial(R"JAI(array<map<string, string>> tags; for (int i = 0; i < 64; ++i) { tags.push({"k": "ab" + to_string(i)}); }
parallel_for (auto& t : tags) { t["k"].reverse(); }
tags[7]["k"] + " " + tags[63]["k"])JAI", "7ba 36ba", "an element's map value");
			matches_serial(R"JAI(class In { string s = "in"; }
class Out { In a; array<In> more; }
array<Out> xs; for (int i = 0; i < 64; ++i) { Out o; o.more = [In(), In()]; xs.push(o); }
parallel_for (auto& o : xs) { o.a.s.append("1"); o.more[1].s.reverse(); In local; local.s.to_upper(); o.more[0].s = local.s; }
xs[9].a.s + " " + xs[9].more[1].s + " " + xs[63].more[0].s)JAI", "in1 ni IN", "a held instance's field and a local's");
		});

		// reset() is the handle's, not a method of the class it holds, whatever code its argument runs
		test("a_reset_repoints_a_handle_of_the_bodys_own", [this]() {
			const std::string defs = R"JAI(class K { int a = 1; K() {} K(int n) : a(n) {} }
class R { int n = 3; void reset(int v) { n = v; } }
class C { shared_ptr<K> in = make_shared<K>(5); void put(int n) { in.reset(made(n)); } }
shared_ptr<K> made(int n) { return make_shared<K>(n); }
void swap_in(shared_ptr<K>& h) { h.reset(made(6)); }
void swap_copy(shared_ptr<K> h) { h.reset(made(6)); }
shared_ptr<K> gh = made(3); array<shared_ptr<K>> hs; array<int> idx; array<int> out; for (int i = 0; i < 64; ++i) { idx.push(i); out.push(0); hs.push(made(i)); }
)JAI";
			const std::string shown = "\nint t = 0; for (auto& h : hs) { t = t * 3 % 1000 + h.a; } `${out} ${gh.a} ${t}`;";
			const std::vector<std::string> bodies{
				"(int i : idx) { auto h = made(1); h.reset(made(7 + i)); out[i] = h.a; }",
				"(int i : idx) { auto h = made(1); auto m = made(7); h.reset(m); m.a = 9 + i; out[i] = h.a; }",
				"(int i : idx) { auto h = made(1); auto m = made(2); h.reset(m); m.reset(made(5)); out[i] = h.a * 10 + m.a; }",
				"(int i : idx) { auto h = made(1); h.reset(); out[i] = h == null ? 5 : 0; h.reset(made(3)); out[i] += h.a; }",
				"(int i : idx) { shared_ptr<K> h; h.reset(made(4)); out[i] = h.a; }",
				"(int i : idx) { C c = C(); c.in.reset(made(7)); out[i] = c.in.a; c.put(8 + i); out[i] += c.in.a; }",
				"(int i : idx) { array<shared_ptr<K>> own = [made(1)]; own[0].reset(made(6)); out[i] = own[0].a; }",
				"(int i : idx) { auto h = made(1); swap_copy(h); out[i] = h.a; swap_in(h); out[i] += h.a; }",
				"(int i : idx) { auto r = make_shared<R>(); r.reset(4 + i); out[i] = r.n; }",
				"(auto& h : hs) { h.reset(made(h.a + 1)); }",
				"(auto& h : hs) { auto own = made(h.a + 2); h.reset(own); }",
				"(auto h : hs) { h.reset(made(9)); }",
			};
			std::string wrong;
			for (const std::string& body : bodies) {
				const std::string expected = run_on(which::interp, defs + "for " + body + shown, 0);
				if (expected.starts_with("throw:")) { wrong += body + " as a plain loop: " + expected + "\n"; }
				for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
					for (const which w : { which::interp, which::vm, which::vm_reference }) {
						const std::string got = run_on(w, defs + "parallel_for " + body + shown, workers);
						if (got != expected) { wrong += body + " on " + std::to_string(workers) + " workers, backend " + std::to_string(static_cast<int>(w)) + ": " + got + ", a plain loop: " + expected + "\n"; }
					}
				}
			}
			check_eq(std::string(), wrong);
			refused(defs + "parallel_for (int i : idx) { gh.reset(made(7)); }", "method 'reset' may mutate captured state 'gh'", "a captured handle");
		});

		test("a_by_value_element_written_through_a_reference_is_the_copy", [this]() {
			// parallel_transform's function writes a part of its by-value parameter through a by-reference loop variable and through a
			// reference parameter of a function it calls: the source array keeps its values
			for (const size_t workers : { size_t{1}, size_t{8} }) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					check_eq(std::string("10 10 10"), run_on(w, R"JAI(class P { int v = 0; }
class H { P s; array<P> ps; }
function poke(P& p) { p.v += 1; }
function f1(H h) -> int { for (auto& p : h.ps) { p.v += 1; } return h.ps[0].v; }
function f3(H h) -> int { poke(h.s); return h.s.v; }
function f6(H h) -> int { for (auto& p : h.ps) { poke(p); } return h.ps[0].v; }
array<H> xs; for (int i = 0; i < 64; ++i) { H h; h.ps = [P()]; xs.push(h); }
string r = "";
auto o1 = parallel_transform(xs, f1); r += to_string(o1[9]) + to_string(xs[9].ps[0].v);
auto o3 = parallel_transform(xs, f3); r += " " + to_string(o3[9]) + to_string(xs[9].s.v);
auto o6 = parallel_transform(xs, f6); r += " " + to_string(o6[9]) + to_string(xs[9].ps[0].v);
r)JAI", workers), "stores through a loop variable and a reference parameter");
				}
			}
		});

		test("a_held_instance_runs_its_own_methods", [this]() {
			// what an element holds in a field, an array or a map, a by-reference loop over it and a copy of it
			matches_serial(R"JAI(class P { int v = 0; string name = "p"; void bump() { v += 1; } void tag() { name.append("!"); } int get() { return v; } }
class H { P s; array<P> ps; map<string, P> m; }
array<H> xs; for (int i = 0; i < 64; ++i) { H h; h.ps = [P(), P()]; h.m = {"a": P()}; xs.push(h); }
parallel_for (auto& c : xs) { c.s.bump(); c.ps[1].bump(); c.ps[1].bump(); c.m["a"].tag(); c.s.tag(); for (auto& p : c.ps) { p.bump(); } auto q = c.s; q.bump(); c.ps[0] = q; }
to_string(xs[9].s.v) + " " + to_string(xs[9].ps[1].get()) + " " + xs[63].m["a"].name + " " + xs[63].s.name + " " + to_string(xs[63].ps[0].v))JAI", "1 3 p! p! 2", "a field, an array, a map");
			matches_serial(R"JAI(class P { int v = 0; void bump() { v += 1; } }
array<array<P>> xs; for (int i = 0; i < 64; ++i) { xs.push([P(), P()]); }
array<map<string, P>> ms; for (int i = 0; i < 64; ++i) { ms.push({"a": P()}); }
array<var> ys; for (int i = 0; i < 64; ++i) { ys.push([P(), 7]); }
parallel_for (auto& c : xs) { c[0].bump(); c[1].bump(); c[1].bump(); }
parallel_for (auto& m : ms) { m["a"].bump(); }
parallel_for (auto& y : ys) { y[0].bump(); y[0].bump(); y[0].bump(); }
to_string(xs[9][0].v) + " " + to_string(xs[63][1].v) + " " + to_string(ms[63]["a"].v) + " " + to_string(ys[63][0].v))JAI", "1 2 1 3", "an element that is the container");
			as_serial(R"JAI(class P { int v = 0; void bump() { v += 1; } }
array<array<P>> xs; for (int i = 0; i < 64; ++i) { xs.push([P(), P()]); }
array<map<string, P>> ms; for (int i = 0; i < 64; ++i) { ms.push({"a": P()}); }
parallel_for (auto& c, auto& m : xs, ms) { c[0].bump(); m["a"].bump(); m["a"].bump(); }
to_string(xs[9][0].v) + " " + to_string(ms[63]["a"].v))JAI", "zipped containers", R"JAI(class P { int v = 0; void bump() { v += 1; } }
array<array<P>> xs; for (int i = 0; i < 64; ++i) { xs.push([P(), P()]); }
array<map<string, P>> ms; for (int i = 0; i < 64; ++i) { ms.push({"a": P()}); }
for (int i = 0; i < 64; ++i) { xs[i][0].bump(); ms[i]["a"].bump(); ms[i]["a"].bump(); }
to_string(xs[9][0].v) + " " + to_string(ms[63]["a"].v))JAI");
			// an inherited method, a sibling call, a captured read, a function call and a construction inside the method
			matches_serial(R"JAI(int K = 3;
function twice(int a) -> int { return a * 2; }
class Tip { int t = 0; void poke(int by) { t += by; } }
class Base { int v = 0; Tip tip; void step() { v += K; } void bump() { step(); tip.poke(twice(v)); } }
class Leaf : Base { int extra = 0; void grow() { bump(); extra = v + 1; Tip made; made.poke(extra); tip.t += made.t; } }
class H { Leaf leaf; array<Base> bases; }
array<H> xs; for (int i = 0; i < 64; ++i) { H h; h.bases = [Base(), Leaf()]; xs.push(h); }
parallel_for (auto& c : xs) { c.leaf.grow(); c.bases[0].bump(); c.bases[1].bump(); }
to_string(xs[9].leaf.v) + " " + to_string(xs[9].leaf.extra) + " " + to_string(xs[9].leaf.tip.t) + " " + to_string(xs[63].bases[0].tip.t) + " " + to_string(xs[63].bases[1].v))JAI", "3 4 10 6 3", "what a held method reaches");
		});

		test("a_held_method_that_breaks_the_rules_is_refused_when_it_runs", [this]() {
			// P::go writes a global: the element's go() runs and P's bump() beside it; P::go raises where it is called
			matches_serial(R"JAI(int G = 0;
class P { int v = 0; void go() { G += 1; v += 1; } void bump() { v += 1; } }
class E { int n = 0; P s; void go() { n += 1; } }
array<E> xs; for (int i = 0; i < 64; ++i) { xs.push(E()); }
parallel_for (auto& e : xs) { e.go(); e.s.bump(); }
to_string(xs[9].n) + " " + to_string(xs[9].s.v) + " " + to_string(G))JAI", "1 1 0", "the element's method of the same name");
			refused(R"JAI(int G = 0;
class P { int v = 0; void go() { G += 1; v += 1; } }
class E { int n = 0; P s; }
array<E> xs; for (int i = 0; i < 64; ++i) { xs.push(E()); }
parallel_for (auto& e : xs) { e.s.go(); }
to_string(xs[9].s.v) + " " + to_string(G))JAI", "method 'go' was not admitted in this parallel body", "a held method that writes a global");
			// a captured object of the held class reads through its methods and is written by none
			matches_serial(R"JAI(class P { int v = 0; void bump() { v += 1; } int peek() { return v; } }
class E { int n = 0; P s; }
P CAP;
array<E> xs; for (int i = 0; i < 64; ++i) { xs.push(E()); }
parallel_for (auto& e : xs) { e.s.bump(); e.n = CAP.peek() + e.s.v; }
to_string(xs[9].n))JAI", "1", "a captured object beside a held one");
			refused(R"JAI(class P { int v = 0; void bump() { v += 1; } }
class E { int n = 0; P s; }
P CAP;
array<E> xs; for (int i = 0; i < 64; ++i) { xs.push(E()); }
parallel_for (auto& e : xs) { e.s.bump(); CAP.bump(); }
to_string(xs[9].s.v))JAI", "method 'bump' of 'P' writes its object, and captured 'CAP' is read-only", "a captured object's writing method");
		});

		test("a_by_value_element_runs_its_methods_on_its_copy", [this]() {
			// parallel_transform's function and parallel_reduce's step take their element by value: its methods and the methods of what
			// it holds run on the copy, and the source keeps its values
			for (const size_t workers : { size_t{1}, size_t{8} }) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					check_eq(std::string("2 0"), run_on(w, R"JAI(class P { int v = 0; void bump() { v += 1; } }
class H { P s; array<P> ps; }
array<H> xs; for (int i = 0; i < 64; ++i) { H h; h.ps = [P()]; xs.push(h); }
function f(H h) -> int { h.s.bump(); h.ps[0].bump(); return h.s.v + h.ps[0].v; }
auto out = parallel_transform(xs, f);
to_string(out[9]) + " " + to_string(xs[9].s.v))JAI", workers), "a held instance's method in parallel_transform");
					// a method named as a read-only builtin that writes its object writes the copy
					check_eq(std::string("1 0 5 0 2 0 64 0 576 0"), run_on(w, R"JAI(class Leaf { int v = 0; int size() { v += 1; return v; } int get() { return v; } }
class Node { Leaf child; int score() { return child.v + 5; } void grow() { child.v += 2; } }
function fn(Node n) -> int { return n.child.size(); }
function fn2(Node n) -> int { return n.child.get() + n.score(); }
function fn3(Node n) -> int { n.grow(); return n.child.v; }
function step(int acc, Node n) -> int { return acc + n.child.size(); }
function step2(int acc, Node n) -> int { n.grow(); return acc + n.child.get() + n.score(); }
function add(int a, int b) -> int { return a + b; }
array<Node> ns; for (int i = 0; i < 64; ++i) { ns.push(Node()); }
string r = "";
try { auto out = parallel_transform(ns, fn); r += to_string(out[3]); } catch (e) { r += "refused"; }
r += " " + to_string(ns[3].child.v);
auto out2 = parallel_transform(ns, fn2); r += " " + to_string(out2[3]) + " " + to_string(ns[3].child.v);
auto out3 = parallel_transform(ns, fn3); r += " " + to_string(out3[3]) + " " + to_string(ns[3].child.v);
try { r += " " + to_string(parallel_reduce(ns, 0, step, add)); } catch (e) { r += " refused"; }
r += " " + to_string(ns[3].child.v);
r += " " + to_string(parallel_reduce(ns, 0, step2, add)) + " " + to_string(ns[3].child.v);
r)JAI", workers), "methods of the element and of what it holds");
					// a method reached through a by-reference loop variable, an alias, a reference parameter and a copy
					check_eq(std::string("10 10 200 10 00"), run_on(w, R"JAI(class P { int v = 0; void bump() { v += 1; } }
class H { P s; array<P> ps; }
function poke(P& p) { p.bump(); }
function peek(const P& p) -> int { return p.v; }
function f1(H h) -> int { for (auto& p : h.ps) { p.bump(); } return h.ps[0].v; }
function f2(H h) -> int { auto& c = h.s; c.bump(); return h.s.v; }
function f3(H h) -> int { poke(h.s); poke(h.ps[0]); return h.s.v + h.ps[0].v; }
function f4(H h) -> int { P c = h.s; c.bump(); return c.v + peek(h.s); }
function f5(H h) -> int { for (auto p : h.ps) { p.bump(); } return h.ps[0].v; }
array<H> xs; for (int i = 0; i < 64; ++i) { H h; h.ps = [P()]; xs.push(h); }
string r = "";
auto o1 = parallel_transform(xs, f1); r += to_string(o1[9]) + to_string(xs[9].ps[0].v);
auto o2 = parallel_transform(xs, f2); r += " " + to_string(o2[9]) + to_string(xs[9].s.v);
auto o3 = parallel_transform(xs, f3); r += " " + to_string(o3[9]) + to_string(xs[9].s.v) + to_string(xs[9].ps[0].v);
auto o4 = parallel_transform(xs, f4); r += " " + to_string(o4[9]) + to_string(xs[9].s.v);
auto o5 = parallel_transform(xs, f5); r += " " + to_string(o5[9]) + to_string(xs[9].ps[0].v);
r)JAI", workers), "methods through references to the element's parts");
				}
			}
		});

		test("a_by_value_element_keeps_its_copy_wherever_code_could_write_a_part_of_it", [this]() {
			// a method named as a read-only builtin, an operator, a conversion, a reference parameter, a reference a builtin hands
			// back, an element's own operator inside a builtin: each on a part of the by-value element, the source left as it was
			const std::string expected = run_on(which::interp, part_routes_script("tpr", true), 0);
			check_true(expected.rfind("throw:", 0) != 0 && ends_with(expected, "moved 0"), "the serial loops leave the source (" + expected + ")");
			everywhere(part_routes_script("tpr", false), expected, "parallel_transform, parallel_for and parallel_reduce");
		});

		test("a_method_named_as_a_builtin_runs_on_the_by_value_elements_copy", [this]() {
			// Leaf is a class the region pins outright (the body constructs one): its size() writes its object, the copy's
			matches_serial(R"JAI(class Leaf { int v = 0; int size() { v += 1; return v; } }
class Node { Leaf child; }
function fn(Node n) -> int { Leaf tmp; return n.child.size() + tmp.size(); }
array<Node> ns; for (int i = 0; i < 64; ++i) { ns.push(Node()); }
auto out = parallel_transform(ns, fn);
to_string(out[3]) + " " + to_string(ns[3].child.v))JAI", "2 0", "a held class the body also constructs");
		});

		test("a_nested_blocks_local_named_as_the_loop_variable_is_no_loop_variable", [this]() {
			// out[i] is the disjoint index write only where i is the loop variable itself: every element would write out[5]
			refused(R"JAI(array<string> out; out.resize(64);
array<int> idx; for (int i = 0; i < 64; ++i) { idx.push(i); }
parallel_for (int i : idx) { { int i = 5; out[i] = "value " + to_string(i); } }
out[5])JAI", "parallel_for: body writes enclosing state 'out'", "an index write through a local that hides the loop variable");
			matches_serial(R"JAI(array<string> out; out.resize(64);
array<int> idx; for (int i = 0; i < 64; ++i) { idx.push(i); }
parallel_for (int i : idx) { int k = 0; { int i = 5; k = i; } out[i] = "value " + to_string(i + k); }
out[5] + " " + out[63])JAI", "value 10 value 68", "the loop variable beside a local that hides it");
		});

		test("a_class_defined_later_is_judged_before_the_next_region", [this]() {
			// the walk's verdict stands on the classes as they were: Probe2 arrives with a peek that writes its argument, and the
			// function, unchanged, keeps its element's copy from then on
			for (const size_t workers : { size_t{1}, size_t{8} }) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(w == which::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					const std::string first = e->execute(R"JAI(class Probe { int peek(int x) { return x; } }
class Node { int id = 1; }
var HELPER = Probe();
function fn(Node n) -> int { return HELPER.peek(n.id); }
array<Node> ns; for (int i = 0; i < 64; ++i) { ns.push(Node()); }
function total() -> int { int s = 0; for (const auto& n : ns) { s += n.id; } return s; }
auto out = parallel_transform(ns, fn);
to_string(out[9]) + " " + to_string(total()))JAI").to_string();
					check_eq(std::string("1 64"), first, "the first region");
					const std::string second = e->execute(R"JAI(class Probe2 { int peek(int& x) { x += 100; return x; } }
HELPER = Probe2();
auto out2 = parallel_transform(ns, fn);
to_string(out2[9]) + " " + to_string(total()))JAI").to_string();
					check_eq(std::string("101 64"), second, "the region after Probe2 is defined");
				}
			}
		});

		test("a_read_only_parameter_or_local_is_proven_by_declarations_not_names", [this]() {
			// the serial proofs that bind a by-value parameter or local to its source (no region here)
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				// a callee's parameter and a nested block's local named as the proven parameter are their own
				check_eq(std::string("1 1"), run_on(w, R"JAI(class Bag { int part = 0; array<int> pad; }
Bag one;
class Leaf { int v = 0; int operator+(int x) { one.part = 99; return v + x; } }
class Leafy { Leaf part; }
Leafy LEAFY;
function g(Leafy p) -> int { return p.part + 1; }
function f1(Bag p) -> int { int r = g(LEAFY); return r + p.part; }
function f2(Bag p) -> int { int r = 0; { Leafy p = LEAFY; r = p.part + 1; } return r + p.part; }
int a = f1(one); one.part = 0;
int b = f2(one);
to_string(a) + " " + to_string(b))JAI", 0), "a name the proven parameter shares");
				// a builtin that compares or orders the instances a container holds runs their operators on them
				check_eq(std::string("false 0 -1 0 -1 0 true 0"), run_on(w, R"JAI(class Leaf { int v = 0; bool operator==(const Leaf& o) { v += 1; return false; } }
class Key { int k = 0; int seen = 0; Key() {} Key(int a) { k = a; } bool operator<(const Key& o) { seen += 1; return k < o.k; } }
class Bag { array<Leaf> items; map<Key, int> m; }
Leaf PROBE;
Key WANTED = Key(2);
function mk() -> Bag { Bag b; b.items.push(Leaf()); b.items.push(Leaf()); b.m[Key(1)] = 10; b.m[Key(2)] = 20; b.m[Key(3)] = 30; return b; }
function state(Bag& b) -> int { int s = b.items[0].v + b.items[1].v; for (auto k : b.m.keys()) { s += k.seen; } return s; }
function f_contains(Bag b) -> bool { return b.items.contains(PROBE); }
function f_index(Bag b) -> int { return b.items.index_of(PROBE); }
function f_local(Bag& source) -> int { Bag c = source; return c.items.index_of(PROBE); }
function f_has(Bag b) -> bool { return b.m.has(WANTED); }
Bag one = mk();
string r = "";
int before = state(one);
r += to_string(f_contains(one)) + " " + to_string(state(one) - before); before = state(one);
r += " " + to_string(f_index(one)) + " " + to_string(state(one) - before); before = state(one);
r += " " + to_string(f_local(one)) + " " + to_string(state(one) - before); before = state(one);
r += " " + to_string(f_has(one)) + " " + to_string(state(one) - before);
r)JAI", 0), "a builtin over a container of instances");
				// every route of the region's test, on a by-value parameter and on a by-value local
				check_eq(std::string("moved 0"), run_on(w, part_routes_script("a", true), 0), "a by-value parameter's source");
				check_eq(std::string("moved 0"), run_on(w, part_routes_script("l", true), 0), "a by-value local's source");
			}
		});

		test("a_copied_element_shares_no_string_with_the_source", [this]() {
			// a by-value binding that keeps its copy copies every field, the ones the body never names too: the barrier detaches
			// the strings the elements share before a worker's copy counts on them
			struct shape { const char* name; const char* region; };
			const shape shapes[] = {
				{ "a by-value loop variable the body writes", "parallel_for (Node n : ms) { n.id += 1; sink(n.id); }" },
				{ "an untyped by-value loop variable", "parallel_for (auto n : ms) { sink(n.id); }" },
				{ "parallel_transform's function that writes its element", "function fn(Node n) -> int { n.id += 1; return n.id; }\nauto out = parallel_transform(ms, fn);" },
				{ "parallel_transform's function whose element's copy runs a copy constructor", "function fn(Tagged n) -> int { return n.id; }\nauto out = parallel_transform(ts, fn);" },
			};
			for (const shape& s : shapes) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(w == which::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(8);
					e->execute(R"JAI(class Node { int id = 0; string name; }
class Tag { int t = 0; Tag() {} Tag(const Tag& o) { t = o.t; } }
class Tagged { int id = 0; string name; Tag tag; }
string shared = "a string long enough to live in a node of its own, shared by every element";
array<Node> ms; for (int i = 0; i < 64; ++i) { Node n; n.id = i; n.name = shared; ms.push(n); }
array<Tagged> ts; for (int i = 0; i < 64; ++i) { Tagged t; t.id = i; t.name = shared; ts.push(t); }
function sink(int v) {})JAI");
					const std::string array = std::string(s.region).find("(ts") != std::string::npos ? "ts" : "ms";
					check_true(strings_shared(*e, array, "name"), std::string(s.name) + ": the elements share the string before the region");
					e->execute(s.region);
					check_true(!strings_shared(*e, array, "name"), std::string(s.name) + ": each element holds its own string once a worker copied it");
				}
			}
			// an element read where it lies keeps the field no worker can name as it was
			auto e = jai::foundry::make_default_engine();
			stdlib::register_all(*e);
			e->parallel_thread_count(8);
			e->execute(R"JAI(class Node { int id = 0; string name; }
string shared = "a string long enough to live in a node of its own, shared by every element";
array<Node> ms; for (int i = 0; i < 64; ++i) { Node n; n.id = i; n.name = shared; ms.push(n); }
function fn(Node n) -> int { return n.id; }
auto out = parallel_transform(ms, fn);)JAI");
			check_true(strings_shared(*e, "ms", "name"), "a by-value element the body only reads is read in place");
		});

		test("a_captured_objects_view_runs_no_copy_constructor", [this]() {
			// the serial loop copies a captured object never; a worker's view of one is its members, at any worker count
			const char* program = R"JAI(int COPIES = 0;
class C { int v = 0; C() {} C(int a) { v = a; } C(const C& o) { v = o.v; COPIES += 1; } }
class Holder { C inner; array<C> list; map<string, C> named; }
C one = C(1);
array<C> table; table.push(C(2)); table.push(C(3));
map<string, C> by_name; by_name["k"] = C(4);
Holder holder; holder.inner = C(5); holder.list.push(C(6)); holder.named["k"] = C(7);
array<Holder> holders; holders.push(Holder()); holders[0].inner = C(8);
shared_ptr<C> handle = make_shared<C>(C(9));
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
COPIES = 0;
parallel_for (auto& x : xs) { x = one.v + table[1].v + by_name["k"].v + holder.inner.v + holder.list[0].v + holder.named["k"].v + holders[0].inner.v + handle.v; }
to_string(xs[0]) + " " + to_string(xs[63]) + " " + to_string(COPIES))JAI";
			check_eq(std::string("43 43 0"), run_on(which::interp, serial_form(program), 0), "the serial loop");
			for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					check_eq(std::string("43 43 0"), run_on(w, program, workers), "captured objects at " + std::to_string(workers) + " workers");
				}
			}
			// a method's capture is a view of the same kind
			matches_serial(R"JAI(int COPIES = 0;
class C { int v = 0; C() {} C(int a) { v = a; } C(const C& o) { v = o.v; COPIES += 1; } }
C LIMIT = C(3);
class E { int n = 0; void clamp() { if (n > LIMIT.v) { n = LIMIT.v; } } }
array<E> es; for (int i = 0; i < 64; ++i) { E e; e.n = i; es.push(e); }
COPIES = 0;
parallel_for (auto& e : es) { e.clamp(); }
to_string(es[1].n) + " " + to_string(es[63].n) + " " + to_string(COPIES))JAI", "1 3 0", "an object a method captures");
		});

		test("a_method_named_as_a_builtin_on_a_part_of_a_captured_object_is_judged_by_its_receiver", [this]() {
			// Leaf's size() and get() write their object: on a part of captured BOX each worker's view would count its own calls
			refused(R"JAI(class Leaf { int v = 0; int size() { v += 1; return v; } }
class Box { Leaf inner; }
Box BOX;
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
parallel_for (auto& x : xs) { x = BOX.inner.size(); }
xs[63])JAI", "method 'size' of 'Leaf' writes its object, and captured 'BOX' is read-only", "a writing method on a field");
			refused(R"JAI(class Leaf { int v = 0; int get(int i) { v += 1; return v + i; } }
class Box { array<Leaf> items; }
Box BOX; BOX.items.push(Leaf());
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
parallel_for (auto& x : xs) { x = BOX.items[0].get(1); }
xs[63])JAI", "method 'get' of 'Leaf' writes its object, and captured 'BOX' is read-only", "a writing method on an element of an array a field holds");
			refused(R"JAI(class Leaf { int v = 0; int size() { v += 1; return v; } }
class Box { Leaf inner; }
array<Box> BOXES; BOXES.push(Box()); BOXES.push(Box());
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i % 2); }
parallel_for (auto& x : xs) { x = BOXES[x].inner.size(); }
xs[63])JAI", "method 'size' of 'Leaf' writes its object, and captured 'BOXES' is read-only", "a writing method below a captured array's element");
			// a container's builtin of the same name beside it, and a method of a builtin's name that only reads, are the serial loop's
			matches_serial(R"JAI(class Leaf { int v = 3; int size() { v += 1; return v; } int get(int i) { return v + i; } }
class Box { Leaf inner; array<Leaf> items; map<string, Leaf> named; string label = "box"; }
Box BOX; BOX.items.push(Leaf()); BOX.items.push(Leaf()); BOX.named["k"] = Leaf();
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
parallel_for (auto& x : xs) { x = BOX.items.size() + BOX.named.size() + BOX.label.size() + BOX.inner.get(1) + BOX.items[1].get(2) + BOX.named["k"].get(3); }
to_string(xs[0]) + " " + to_string(xs[63]) + " " + to_string(BOX.inner.v))JAI", "21 21 3", "a container's builtin and a reading method");
		});

		test("an_observer_builtin_reads_a_captured_value", [this]() {
			// every builtin the catalog lists as observing or copying its receiver: a string's, a utf8_string's, an array's and a map's,
			// and a captured object's field
			as_serial(R"JAI(string S = "a,b c\nd,42";
string N = "42"; string C = "a";
array<string> WORDS = ["x y", "z"];
array<string> out; for (int i = 0; i < 64; ++i) { out.push(""); }
parallel_for (auto& o : out) {
	o = to_string(S.split(",")) + "|" + to_string(S.split(",", 1).size()) + "|" + to_string(S.explode(" ")) + "|" + to_string(S.lines().size()) + "|" + to_string(S.partition(",")) + "|" +
	    to_string(S.count(",")) + to_string(S.starts_with("a")) + to_string(S.ends_with("2")) + to_string(S.compare("b")) + "|" + to_string(N.to_int() + 1) + to_string(N.to_float()) + "|" +
	    to_string(S.to_utf8().size()) + to_string(S.byte_size()) + to_string(S.utf8_length()) + to_string(S.utf8_chars().size()) + to_string(C.code()) + "|" +
	    to_string(S.is_valid_utf8()) + to_string(N.is_digit()) + to_string(S.is_alpha()) + to_string(N.is_alnum()) + to_string(S.is_space()) + to_string(S.is_upper()) + to_string(S.is_lower()) + "|" +
	    to_string(S.to_bytes().size()) + to_string(S.to_bytes(1, 2)) + to_string(S.reader().size()) + "|" + S.substr(1, 2) + to_string(S.find(",")) + to_string(S.rfind(",")) +
	    to_string(S.find_first_of("bc")) + to_string(S.find_last_of("bc")) + to_string(S.find_first_not_of("a")) + to_string(S.find_last_not_of("2")) + to_string(S.contains(",")) +
	    to_string(S.at(0)) + to_string(S.front()) + to_string(S.back()) + to_string(S.size()) + to_string(S.length()) + to_string(S.empty()) + "|" + to_string(WORDS[0].split(" ")) + WORDS.join("-");
}
out[7] + " # " + (out[7] == out[63] ? "same" : "differs"))JAI", "a captured string");
			as_serial(R"JAI(utf8_string U = "ü,b c\nd,42";
utf8_string N = "42"; utf8_string C = "ü";
array<string> out; for (int i = 0; i < 64; ++i) { out.push(""); }
parallel_for (auto& o : out) {
	o = to_string(U.split(",")) + "|" + to_string(U.explode(" ").size()) + "|" + to_string(U.lines().size()) + "|" + to_string(U.partition(",")) + "|" +
	    to_string(U.count(",")) + to_string(U.starts_with("ü")) + to_string(U.ends_with("2")) + to_string(U.compare("b")) + "|" + to_string(N.to_int() + 1) + to_string(N.to_float()) + "|" +
	    to_string(U.byte_size()) + to_string(U.utf8_length()) + to_string(U.utf8_chars().size()) + to_string(C.code()) + "|" +
	    to_string(U.is_valid_utf8()) + to_string(N.is_digit()) + to_string(U.is_alpha()) + to_string(N.is_alnum()) + to_string(U.is_space()) + to_string(U.is_upper()) + to_string(U.is_lower()) + "|" +
	    to_string(U.to_bytes().size()) + to_string(U.reader().size()) + "|" + to_string(U.substr(1, 2)) + to_string(U.find(",")) + to_string(U.rfind(",")) +
	    to_string(U.find_first_of("bc")) + to_string(U.find_last_of("bc")) + to_string(U.find_first_not_of("ü")) + to_string(U.find_last_not_of("2")) + to_string(U.contains(",")) +
	    to_string(U.at(0)) + to_string(U.front()) + to_string(U.back()) + to_string(U.size()) + to_string(U.length()) + to_string(U.empty());
}
out[7] + " # " + (out[7] == out[63] ? "same" : "differs"))JAI", "a captured utf8_string");
			as_serial(R"JAI(array<int> NUMS = [3, 1, 2];
map<string, int> AGES = {"a": 1, "b": 2};
class Bag { string text = "p q r"; array<int> ids; }
Bag BAG; BAG.ids = [4, 5, 6];
array<Bag> BAGS = [Bag(), Bag()];
array<string> out; for (int i = 0; i < 64; ++i) { out.push(""); }
parallel_for (auto& o : out) {
	o = to_string(NUMS.size()) + to_string(NUMS.length()) + to_string(NUMS.empty()) + to_string(NUMS.front()) + to_string(NUMS.back()) + to_string(NUMS.first()) + to_string(NUMS.last()) +
	    to_string(NUMS.index_of(1)) + to_string(NUMS.has(2)) + to_string(NUMS.contains(9)) + NUMS.join(",") + "|" +
	    to_string(AGES.size()) + to_string(AGES.length()) + to_string(AGES.empty()) + to_string(AGES.contains("a")) + to_string(AGES.has("z")) + to_string(AGES.keys()) + to_string(AGES.values()) +
	    to_string(AGES.get("b", 0)) + to_string(AGES.to_array()) + "|" +
	    to_string(BAG.text.split(" ")) + to_string(BAGS[1].text.split(" ").size()) + to_string(BAG.ids.size()) + to_string(BAG.text.count(" ")) + to_string(BAGS[0].text.starts_with("p"));
}
out[7] + " # " + (out[7] == out[63] ? "same" : "differs"))JAI", "a captured array, map and object");
		});

		test("an_in_place_slice_writes_its_array", [this]() {
			// a by-value parameter, a local copy and parallel_transform's element keep their source whole
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				check_eq(std::string("252515 25"), run_on(w, R"JAI(class Bag { array<int> ids; }
function f(Bag b) -> int { b.ids.slice(1, 3); return b.ids.size(); }
function g(array<int> a) -> int { a.slice(1, 3); return a.size(); }
function main() -> string {
	Bag bag; bag.ids = [1, 2, 3, 4, 5];
	array<int> xs = [1, 2, 3, 4, 5];
	string result = to_string(f(bag)) + to_string(bag.ids.size()) + to_string(g(xs)) + to_string(xs.size());
	Bag local = bag; local.ids.slice(0, 1);
	return result + to_string(local.ids.size()) + to_string(bag.ids.size());
}
array<Bag> bags; for (int i = 0; i < 64; ++i) { Bag b; b.ids = [1, 2, 3, 4, 5]; bags.push(b); }
function h(Bag b) -> int { b.ids.slice(1, 3); return b.ids.size(); }
auto out = parallel_transform(bags, h);
main() + " " + to_string(out[9]) + to_string(bags[9].ids.size()))JAI", 8), "slice on a copy");
			}
			refused(R"JAI(array<int> G = [1, 2, 3, 4, 5];
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }
parallel_for (auto& x : xs) { G.slice(1, 3); x = G.size(); }
xs[1])JAI", "method 'slice' may mutate captured state 'G'", "slice on a captured array");
		});

		test("a_reader_a_string_hands_the_body_is_the_bodys", [this]() {
			matches_serial(R"JAI(array<string> xs; for (int i = 0; i < 64; ++i) { xs.push("abcdefgh" + to_string(i)); }
array<string> ys = xs;
string S = "wxyz";
parallel_for (auto& t : xs) { auto rd = t.reader(); rd.skip(1); auto b = rd.bytes(2); t = to_string(b) + to_string(rd.pos()) + rd.text(3) + to_string(t.reader().seek(2).uint8()) + to_string(S.reader().skip(1).bytes(2)); }
parallel_for (auto& t : ys) { auto rd = binary::reader(t); rd.skip(1); auto b = rd.bytes(2); t = to_string(b) + to_string(rd.pos()) + rd.text(3) + to_string(binary::reader(t).seek(2).uint8()) + to_string(binary::reader(S).skip(1).bytes(2)); }
xs[7] + " " + xs[63] + (xs[9] == ys[9] ? " same" : " differs"))JAI", "[98, 99]3def99[120, 121] [98, 99]3def99[120, 121] same", "string.reader() beside binary::reader(string)");
		});

		test("a_body_makes_weak_handles_and_empty_containers", [this]() {
			matches_serial(R"JAI(class P { int v = 3; }
array<shared_ptr<P>> ps; for (int i = 0; i < 64; ++i) { ps.push(make_shared<P>()); }
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }
parallel_for (auto& x : xs) {
	auto sp = make_shared<P>(); auto w = weak_ptr<P>(sp); weak_ptr<P> none = weak_ptr<P>(); auto gone = weak_ptr<P>(make_shared<P>());
	auto a = array<int>(); a.push(x); a.push(x); auto m = map<string, int>(); m["k"] = 2;
	x = w.lock().v + (none.expired() ? 10 : 20) + (gone.expired() ? 100 : 200) + a.size() * 1000 + m["k"] * 10000 + (w.expired() ? 100000 : 0);
}
parallel_for (auto& p : ps) { auto w = weak_ptr<P>(p); p.v = w.lock().v + (w.expired() ? 0 : 4); }
to_string(xs[9]) + " " + to_string(ps[63].v))JAI", "22113 7", "weak_ptr<T>(x), weak_ptr<T>(), array<T>() and map<K, V>()");
			refused(R"JAI(array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }
parallel_for (auto& x : xs) { auto r = new int(4); x = 1; }
xs[1])JAI", "parallel_for: 'int' is not a type a parallel body constructs (a class, an array, a map or a weak_ptr) at 2:40", "new int(4)");
			refused(R"JAI(array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }
parallel_for (auto& x : xs) { auto r = shared_ptr<int>(); x = 1; }
xs[1])JAI", "parallel_for: 'int' is not a type a parallel body constructs (a class, an array, a map or a weak_ptr) at 2:40", "shared_ptr<int>()");
			refused(R"JAI(class P { int v = 3; }
shared_ptr<P> CAP = make_shared<P>();
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }
parallel_for (auto& x : xs) { auto w = weak_ptr<P>(CAP); x = w.lock().v; }
xs[1])JAI", "parallel_for: captured handle 'CAP' is read through its members and methods only", "a weak_ptr to a captured handle");
		});

		test("a_write_to_an_outside_number_bool_or_text_is_a_load_error", [this]() {
			const std::string head = "array<int> xs = [1, 2, 3]; ";
			const auto at_load = [&](const std::string& script, const std::string& name, const std::string& what) {
				for (const which w : { which::interp, which::vm, which::vm_reference }) {
					const std::string got = run_on(w, "try { " + head + script + " } catch (e) { `caught ${e}`; }", 1);
					check_true(got.find("static check failed") != std::string::npos && got.find("error: parallel_for: body writes enclosing state '" + name + "'") != std::string::npos, what + ": " + got);
				}
			};
			at_load("int total = 0; parallel_for (auto& x : xs) { total += x; }", "total", "an int");
			at_load("float total = 0.0; parallel_for (auto& x : xs) { total = 1.0; }", "total", "a float");
			at_load("bool any = false; parallel_for (auto& x : xs) { any = true; }", "any", "a bool");
			at_load("string all; parallel_for (auto& x : xs) { all += \"x\"; }", "all", "text");
			at_load("auto n = 0; parallel_for (auto& x : xs) { if (x > 100) { ++n; } }", "n", "an auto, in a branch no element takes");
			at_load("int n = 0; parallel_for (int i = 0; i < 3; i++) { n--; }", "n", "a counted loop");
			at_load("int n = 0; auto go = [&n, xs]() { parallel_for (int x : xs) { n = x; } }; go();", "n", "a captured one");
		});

		test("what_the_load_cannot_know_of_a_parallel_body_is_left_to_the_run", [this]() {
			const std::string head = "array<int> xs = [1, 2, 3]; ";
			everywhere(head + "int n = 5; string s = \"kept\"; parallel_for (auto& x : xs) { int n = x; string s = \"own\"; n += 1; s += \"!\"; x = n + s.size(); } `${xs} ${n} ${s}`;", "[6, 7, 8] 5 kept", "locals of the outside names");
			everywhere(head + "int n = 0; parallel_for (auto& x : xs) { x += n; } n += 1; for (auto& x : xs) { n += x; } n;", "7", "a write before or after the loop");
			everywhere(head + "var n = 0; string got; try { parallel_for (auto& x : xs) { n += x; } } catch (e) { got = e.message; } got.contains(\"body writes enclosing state 'n'\");", "true", "a var");
			everywhere("class C { int n = 0; string go(array<int> xs) { try { parallel_for (auto& x : xs) { n += x; } } catch (e) { return e.message; } return \"ran\"; } } C c; c.go([1]).contains(\"body writes enclosing state 'n'\");", "true", "a field");
			everywhere("[[warn_mode]] string go() { int n = 0; array<int> xs = [1]; try { parallel_for (auto& x : xs) { n += x; } } catch (e) { return e.message; } return \"ran\"; } go().contains(\"body writes enclosing state 'n'\");", "true", "a [[warn_mode]] region");
		});
	}
};

}

using parallel_own_values_tests = jai::foundry::tests::parallel_own_values_tests;
FOUNDRY_REGISTER(parallel_own_values_tests)
