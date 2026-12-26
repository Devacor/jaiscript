// A builtin that reaches a class's method by name on a parallel region's chunk (a conversion, a comparison, a sort, a map's
// key, the text of an instance) runs it through the region's pin of that method on the chunk's own backend: the barrier walks
// it as it walks an operator, and a hook the walk refused raises the walk's text on every backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/records.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_hook_tests : public suite {
public:
	parallel_hook_tests() : suite("Parallel Hooks") {}

	enum class mode { interpreter, vm, vm_reference };
	static const char* mode_name(mode m) { return m == mode::interpreter ? "interpreter" : m == mode::vm ? "vm" : "vm-reference"; }

	static std::string run_on(mode m, const std::string& script, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(m == mode::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		e->parallel_thread_count(workers);
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{4} }) {
			for (const mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
				check_eq(expected, run_on(m, script, workers), what + " (" + std::to_string(workers) + " workers): " + mode_name(m));
			}
		}
	}

	void raises_everywhere(const std::string& script, const std::string& text, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{4} }) {
			for (const mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
				const std::string got = run_on(m, script, workers);
				check(got.rfind("throw:", 0) == 0 && got.find(text) != std::string::npos,
				      what + " (" + std::to_string(workers) + " workers): " + mode_name(m) + " raises its text (" + got + ")");
			}
		}
	}

	// hooks: the class's methods; body: the parallel_for body over v; field: what each element shows after the region
	static std::string hook_program(const std::string& hooks, const std::string& body, const std::string& field) {
		return "int g = 0;\n"
		       "class V { public: int x = 0; int n = 0; string s; V() {} V(int a) { x = a; } " + hooks + " }\n"
		       "array<V> xs = [V(1), V(2), V(3), V(4), V(5), V(6), V(7), V(8)];\n"
		       "string verdict = \"ran\";\n"
		       "try { parallel_for (auto& v : xs) { " + body + " } } catch (e) { verdict = \"refused\"; }\n"
		       "string seen = \"\";\n"
		       "for (auto& v : xs) { seen += format(\"{} \", v." + field + "); }\n"
		       "verdict + \": \" + seen + \"g=\" + to_string(g)";
	}

	void forge_tests() override {
		test("a_global_qualified_call_in_a_method_a_lane_runs_reaches_the_free_function", [this]() {
			everywhere(R"JAI(
class V { public: int x = 0; V() {} V(int a) { x = a; } string to_string() { return "V" + ::to_string(x); } }
function f(V v) -> string { return to_string(v) + "!"; }
array<V> xs = [V(1), V(2), V(3), V(4), V(5), V(6), V(7), V(8)];
string seen = "";
for (auto& s : parallel_transform(xs, f)) { seen += s + " "; }
seen
)JAI", "V1! V2! V3! V4! V5! V6! V7! V8! ", "a free to_string reaching the class's, which calls ::to_string");
			everywhere(R"JAI(
class V { public: int x = 0; string s; V() {} V(int a) { x = a; } string to_string() { return "V" + ::to_string(x); } }
array<V> xs = [V(1), V(2), V(3), V(4)];
parallel_for (auto& v : xs) { v.s = v.to_string(); }
xs[0].s + " " + xs[3].s
)JAI", "V1 V4", "a method named as the free function it calls");
			everywhere(R"JAI(
function size(array<int> a) -> int { return a.size() * 10; }
class V { public: int x = 0; int n = 0; V() {} V(int a) { x = a; } int size() { return 7; } int count() { return ::size([1, 2]) + size(); } }
array<V> xs = [V(1), V(2), V(3), V(4)];
parallel_for (auto& v : xs) { v.n = v.count(); }
to_string(xs[0].n)
)JAI", "27", "::size beside the class's own size");
		});

		test("a_builtin_sort_compares_a_lanes_instances_through_the_pin_of_less", [this]() {
			const std::string less = "bool operator<(const V& o) { return x < o.x; }";
			const std::string body = "array<V> a = [V(3), v, V(1)]; a.sort(); v.n = a[0].x * 100 + a[1].x * 10 + a[2].x;";
			everywhere(hook_program(less, body, "n"), "ran: 113 123 133 134 135 136 137 138 g=0", "sort by the class's <");
			const std::string writes = "bool operator<(const V& o) { g = g + 1; return x < o.x; }";
			everywhere(hook_program(writes, body, "n"), "refused: 0 0 0 0 0 0 0 0 g=0", "sort by a < that writes a global");
			raises_everywhere(R"JAI(
int g = 0;
class V { public: int x = 0; int n = 0; V() {} V(int a) { x = a; } bool operator<(const V& o) { g = g + 1; return x < o.x; } }
array<V> xs = [V(1), V(2), V(3), V(4)];
parallel_for (auto& v : xs) { array<V> a = [V(3), v]; a.sort(); v.n = a[0].x; }
)JAI", "body writes enclosing state 'g' in operator '<' of 'V'", "sort by a < that writes a global");
		});

		test("a_class_map_key_hashes_through_the_pin_of_hash", [this]() {
			const std::string hashed = "int hash() { return x; } bool operator==(const V& o) { return x == o.x; }";
			const std::string body = "map<V, int> m; m[V(3)] = 3; m[v] = 7; v.n = m.size() * 10 + m[V(3)];";
			everywhere(hook_program(hashed, body, "n"), "ran: 23 23 17 23 23 23 23 23 g=0", "a map keyed by hash() and ==");
			const std::string writes = "int hash() { g = g + 1; return x; } bool operator==(const V& o) { return x == o.x; }";
			everywhere(hook_program(writes, body, "n"), "refused: 0 0 0 0 0 0 0 0 g=0", "a hash() that writes a global");
			raises_everywhere(R"JAI(
int g = 0;
class V { public: int x = 0; int n = 0; V() {} V(int a) { x = a; } int hash() { g = g + 1; return x; } bool operator==(const V& o) { return x == o.x; } }
array<V> xs = [V(1), V(2), V(3), V(4)];
parallel_for (auto& v : xs) { map<V, int> m; m[v] = 1; v.n = m.size(); }
)JAI", "body writes enclosing state 'g' in operator 'hash' of 'V'", "a hash() that writes a global");
		});

		// The run's pin count is one plain int: a chunk's comparison callbacks leave it alone, so the sleep after the region suspends
		test("a_lanes_comparisons_leave_the_runs_pin_count_alone", [this]() {
			for (const mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
				e->vm_reference_mode(m == mode::vm_reference);
				stdlib::register_all(*e);
				e->execution_budget(0);
				e->parallel_thread_count(4);
				std::vector<std::string> warnings;
				e->set_script_warning_handler([&warnings](const std::string& w) { warnings.push_back(w); });
				script_run run = e->start(R"JAI(
class V { public: int x = 0; int n = 0; V() {} V(int a) { x = a; } bool operator<(const V& o) { return x < o.x; } bool operator==(const V& o) { return x == o.x; } }
array<V> xs;
for (int i = 0; i < 4000; ++i) { xs.push(V(i)); }
parallel_for (auto& v : xs) { map<V, int> m; m[V(2)] = 1; m[V(1)] = 2; array<V> a = [V(3), V(1)]; a.sort(); v.n = m.size() + (a.contains(V(1)) ? a[0].x : 0); }
sleep(0.001);
to_string(xs[7].n)
)JAI");
				check_true(run.state() == script_run::status::suspended, std::string("the sleep after the region suspends: ") + mode_name(m));
				while (!run.done()) {
					const auto now = e->time().monotonic_now();
					if (run.wake_at() > now) { e->time().sleep_for(run.wake_at() - now); }
					run.resume();
				}
				check_eq(std::string("3"), run.result() ? run.result().value().to_string() : std::string("failed"), std::string("the region's result: ") + mode_name(m));
				check_eq(size_t{0}, warnings.size(), std::string("no sleep warned: ") + mode_name(m));
			}
		});

		// A host call on a chunk that runs a script callback shelves the call in flight on the chunk's backend, never the engine's
		test("a_callback_a_lanes_host_call_runs_shelves_on_the_lanes_backend", [this]() {
			const std::string script = R"JAI(
function twice(int a) -> int { return a * 2; }
class V { public: int x = 0; int n = 0; V() {} V(int a) { x = a; } }
keep(twice);
array<V> xs;
for (int i = 0; i < 2000; ++i) { xs.push(V(i)); }
parallel_for (auto& v : xs) { v.n = stored(v.x); }
int sum = 0;
for (auto& v : xs) { sum += v.n; }
to_string(sum)
)JAI";
			for (const size_t workers : { size_t{1}, size_t{4} }) {
				for (const mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(m == mode::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					auto held = std::make_shared<std::function<int64_t(int64_t)>>();
					e->add_function("keep", [held](std::function<int64_t(int64_t)> f) { *held = std::move(f); }, jai::serial);
					e->add_function("stored", [held](int64_t x) { return (*held)(x); });
					std::string got;
					try { got = e->execute(script).to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					check_eq(std::string("3998000"), got, std::string("a stored callback (") + std::to_string(workers) + " workers): " + mode_name(m));
					*held = nullptr;
				}
			}
		});

		// A function the region never names, first called by every lane at once through a host call, compiles on each lane's
		// backend: the lanes filled the function's one shared body cache together and a chunk freed under another's pin
		test("a_callback_every_lane_calls_first_compiles_on_each_lanes_backend", [this]() {
			const std::string script = R"JAI(
function twice(int a) -> int { return a * 2; }
class V { public: int x = 0; int n = 0; V() {} V(int a) { x = a; } }
keep(twice);
array<V> xs;
for (int i = 0; i < 800; ++i) { xs.push(V(i)); }
parallel_for (auto& v : xs) { v.n = stored(v.x); }
int sum = 0;
for (auto& v : xs) { sum += v.n; }
to_string(sum)
)JAI";
			for (const mode m : { mode::vm, mode::vm_reference }) {
				for (int round = 0; round < 120; ++round) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(backend_type::vm);
					e->vm_reference_mode(m == mode::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(8);
					auto held = std::make_shared<std::function<int64_t(int64_t)>>();
					e->add_function("keep", [held](std::function<int64_t(int64_t)> f) { *held = std::move(f); }, jai::serial);
					e->add_function("stored", [held](int64_t x) { return (*held)(x); });
					std::string got;
					try { got = e->execute(script).to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					check_eq(std::string("639200"), got, std::string("round ") + std::to_string(round) + ": " + mode_name(m));
					*held = nullptr;
				}
			}
		});

		// resize(n) builds its new elements with T(): the walk notes the construction where it types the array, and a chunk builds
		// with its own constructor value (the engine's is one value whose count no two chunks may move)
		test("a_resize_on_a_lane_builds_its_elements_with_the_chunks_constructor", [this]() {
			everywhere(R"JAI(
class V { public: int x = 3; V() {} }
function f(int n) -> int { array<V> a = []; a.resize(n); return a.size() + a[0].x; }
array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
to_string(parallel_transform(xs, f))
)JAI", "[4, 5, 6, 7, 8, 9, 10, 11]", "a local array of a class the body never names otherwise");
			everywhere(R"JAI(
class V { public: int x = 3; V() {} }
class W { public: array<V> items; int n = 0; W() {} void grow(int k) { items.resize(k); n = items.size() * 10 + items[0].x; } }
array<W> ws = [W(), W(), W(), W()];
parallel_for (auto& w : ws) { w.items.resize(2); w.n = w.items.size() + w.items[1].x; }
string seen = to_string(ws[0].n);
parallel_for (auto& w : ws) { w.grow(3); }
seen + " " + to_string(ws[3].n)
)JAI", "5 33", "an element's array field, and a method's own field");
			everywhere(R"JAI(
class V { public: int x = 3; V() {} }
function f(int n) -> int { array<array<V>> a = [[], []]; a[1].resize(n); return a[1].size() + a[1][0].x; }
array<int> xs = [1, 2, 3, 4];
to_string(parallel_transform(xs, f))
)JAI", "[4, 5, 6, 7]", "an element of a nested typed array");
		});

		test("a_resize_of_an_array_the_walk_cannot_type_raises_its_text", [this]() {
			raises_everywhere(R"JAI(
class V { public: int x = 3; V() {} }
function mk() -> array<V> { array<V> a = []; return a; }
function f(int n) -> int { var a = mk(); a.resize(n); return a.size() + a[0].x; }
array<int> xs = [1, 2, 3, 4];
parallel_transform(xs, f);
)JAI", "default constructor of 'V' was not admitted in this parallel body (a resize builds its new elements with it where the statement can type the array)",
			   "a var local holding an array of a class");
			everywhere(R"JAI(
class V { public: int x = 3; V() {} }
function mk() -> array<V> { array<V> a = []; return a; }
function f(int n) -> int { var a = mk(); a.resize(n); return a.size() + a[0].x; }
to_string(f(3))
)JAI", "6", "the same function called serially");
		});

		test("a_resize_whose_default_constructor_breaks_the_rules_is_refused_before_any_element", [this]() {
			everywhere(R"JAI(
int made = 0;
class V { public: int x = 3; V() { made = made + 1; } }
function f(int n) -> int { array<V> a = []; a.resize(n); return a.size(); }
array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8];
string seen = "ran";
try { seen = to_string(parallel_transform(xs, f)); } catch (e) { seen = "refused"; }
seen + " made=" + to_string(made)
)JAI", "refused made=0", "a default constructor that writes a global");
			raises_everywhere(R"JAI(
int made = 0;
class V { public: int x = 3; V() { made = made + 1; } }
function f(int n) -> int { array<V> a = []; a.resize(n); return a.size(); }
array<int> xs = [1, 2, 3, 4];
parallel_transform(xs, f);
)JAI", "body writes enclosing state 'made' in the constructor of 'V'", "a default constructor that writes a global");
		});

		// jai::make_record builds on the engine's own load state (its constructor value, the access waiver, the typed-load name): a
		// host call on a chunk that builds one is refused, and the same call outside the region builds it
		test("a_record_a_lanes_host_call_builds_is_refused", [this]() {
			const std::string text = "jai::make_record was not admitted in this parallel body (a record builds on the engine's own load state: a host "
			                         "function that makes one is registered jai::serial)";
			for (const size_t workers : { size_t{1}, size_t{4} }) {
				for (const mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(m == mode::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					engine* raw = e.get();
					auto record_type = std::make_shared<type_info_ptr>();
					// "built", or the text of the error that refused the record
					e->add_function("record_text", [raw, record_type](int64_t x) -> std::string {
						auto made = make_record(*raw, script_type(*record_type), record_field_list{{"x", script_value(x, raw)}}, "record_text");
						return made ? std::string("built") : raw->format_error(made);
					});
					const std::string tag = std::string(" (") + std::to_string(workers) + " workers): " + mode_name(m);
					std::string got;
					try {
						e->execute("class V { public: int x = 0; string s; V() {} }");
						*record_type = detail::engine_access::get_class_definition(*raw, "V")->get_type_info();
						got = e->execute("array<V> xs = [V(), V(), V(), V()]; parallel_for (auto& v : xs) { v.s = record_text(7); } record_text(5) + \" \" + xs[3].s").to_string();
					} catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					check_eq("built " + text, got, "a record built outside the region, and one a lane's host call builds" + tag);
				}
			}
		});

		// jai::record_fields reads a record through the engine's own archive and text state: a host call on a chunk that reads one
		// is refused, and the same call outside the region reads it
		test("record_fields_a_lanes_host_call_reads_is_refused", [this]() {
			const std::string text = "jai::record_fields was not admitted in this parallel body (a record's fields are read through the engine's "
			                         "own archive state: a host function that reads them is registered jai::serial)";
			for (const size_t workers : { size_t{1}, size_t{4} }) {
				for (const mode m : { mode::interpreter, mode::vm, mode::vm_reference }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(m == mode::interpreter ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(m == mode::vm_reference);
					stdlib::register_all(*e);
					e->execution_budget(0);
					e->parallel_thread_count(workers);
					engine* raw = e.get();
					// the record's field count, or the text of the error that refused the read
					e->add_function("fields_text", [raw](const script_value& record) -> std::string {
						auto fields = record_fields(*raw, record, "fields_text");
						return fields ? std::to_string(fields.value().size()) : raw->format_error(fields);
					});
					std::string got;
					try {
						got = e->execute("class V { public: int x = 1; array<int> a = [1, 2]; string s; V() {} } array<V> xs = [V(), V(), V(), V()]; "
						                 "parallel_for (auto& v : xs) { v.s = fields_text(v); } fields_text(xs[0]) + \" \" + xs[3].s").to_string();
					} catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
					check_eq("3 " + text, got, std::string("a record read outside the region, and one a lane's host call reads (") + std::to_string(workers) + " workers): " + mode_name(m));
				}
			}
		});

		// Every builtin that reaches a class's method by name: admitted when the method follows the body rules, refused (and
		// never run) when it writes a global
		test("every_hook_a_builtin_reaches_by_name_runs_through_its_pin", [this]() {
			struct hook_case { const char* name; const char* hooks; const char* body; const char* field; const char* expected; };
			const hook_case cases[] = {
				{ "free to_string", "string to_string() { %s return \"V\" + format(\"{}\", x); }", "v.s = to_string(v);", "s", "V1 V2 V3 V4 V5 V6 V7 V8 " },
				{ "format", "string to_string() { %s return \"V\" + format(\"{}\", x); }", "v.s = format(\"{}\", v);", "s", "V1 V2 V3 V4 V5 V6 V7 V8 " },
				{ "template string", "string to_string() { %s return \"V\" + format(\"{}\", x); }", "v.s = `<${v}>`;", "s", "<V1> <V2> <V3> <V4> <V5> <V6> <V7> <V8> " },
				{ "string slot", "string to_string() { %s return \"V\" + format(\"{}\", x); }", "string t = v; v.s = t;", "s", "V1 V2 V3 V4 V5 V6 V7 V8 " },
				{ "join", "string to_string() { %s return \"V\" + format(\"{}\", x); }", "array<V> a = [v]; v.s = a.join(\",\");", "s", "V1 V2 V3 V4 V5 V6 V7 V8 " },
				{ "condition", "bool to_bool() { %s return x > 2; }", "if (v) { v.n = 1; }", "n", "0 0 1 1 1 1 1 1 " },
				{ "bool slot", "bool to_bool() { %s return x > 2; }", "bool b = v; v.n = b ? 1 : 2;", "n", "2 2 1 1 1 1 1 1 " },
				{ "int slot", "int to_int() { %s return x * 10; }", "int k = v; v.n = k;", "n", "10 20 30 40 50 60 70 80 " },
				{ "float slot", "float to_float() { %s return x * 0.5; }", "float k = v; v.n = int(k * 2.0);", "n", "1 2 3 4 5 6 7 8 " },
				{ "==", "bool operator==(const V& o) { %s return x == o.x; }", "v.n = v == v ? 1 : 2;", "n", "1 1 1 1 1 1 1 1 " },
				{ "contains", "bool operator==(const V& o) { %s return x == o.x; }", "array<V> a = [V(1), V(3)]; v.n = a.contains(v) ? 1 : 2;", "n", "1 2 1 2 2 2 2 2 " },
				{ "index_of", "bool operator==(const V& o) { %s return x == o.x; }", "array<V> a = [V(1), V(3)]; v.n = a.index_of(v);", "n", "0 -1 1 -1 -1 -1 -1 -1 " },
				{ "<", "bool operator<(const V& o) { %s return x < o.x; }", "v.n = v < V(3) ? 1 : 2;", "n", "1 1 2 2 2 2 2 2 " },
				{ "<=>", "int operator<=>(const V& o) { %s return x - o.x; }", "v.n = (v <=> V(3)) < 0 ? 1 : 2;", "n", "1 1 2 2 2 2 2 2 " },
				{ "map ordered by <", "bool operator<(const V& o) { %s return x < o.x; }", "map<V, int> m; m[V(3)] = 3; m[v] = 7; v.n = m.size() * 10 + m[V(3)];", "n", "23 23 17 23 23 23 23 23 " },
			};
			for (const hook_case& c : cases) {
				std::string admitted = c.hooks;
				std::string refused = c.hooks;
				admitted.replace(admitted.find("%s"), 2, "");
				refused.replace(refused.find("%s"), 2, "g = g + 1;");
				everywhere(hook_program(admitted, c.body, c.field), std::string("ran: ") + c.expected + "g=0", std::string(c.name) + ", admitted");
				const std::string untouched = c.field[0] == 's' ? "        " : "0 0 0 0 0 0 0 0 ";
				everywhere(hook_program(refused, c.body, c.field), "refused: " + untouched + "g=0", std::string(c.name) + ", a hook that writes a global");
			}
		});
	}
};

}

using parallel_hook_tests = jai::foundry::tests::parallel_hook_tests;
FOUNDRY_REGISTER(parallel_hook_tests)
