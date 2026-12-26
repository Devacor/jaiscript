// A captured object is read through a worker's own view: an operator, a conversion or a text that writes its object would count on
// each worker's view, so the result would follow the worker count. Such a use is refused where the body reaches it, as a writing
// method is, and a use that only reads runs as the serial loop does, on every backend at one, two and eight workers.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/builtin_api_arities.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_captured_operator_tests : public suite {
public:
	parallel_captured_operator_tests() : suite("Parallel Captured Operators") {}

	enum class which { interp, vm, vm_reference };

	// Each of the runner's passes answers for its own backends, so that no program here runs in both
	static std::vector<which> of_this_pass() {
		static const bool interpreter_pass = jai::foundry::make_engine()->get_backend_type() == backend_type::interpreter;
		return interpreter_pass ? std::vector<which>{ which::interp } : std::vector<which>{ which::vm, which::vm_reference };
	}
	static which backend_of_this_pass() { return of_this_pass().front(); }
	static std::string named(which w) { return w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference"; }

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
		for (const which w : of_this_pass()) {
			for (const size_t workers : w == which::vm_reference ? std::vector<size_t>{ 2 } : std::vector<size_t>{ 1, 2, 8 }) {
				check_eq(expected, run_on(w, script, workers), what + " (" + std::to_string(workers) + (workers == 1 ? " worker): " : " workers): ") + named(w));
			}
		}
	}

	// the statement against its serial loop, whose result the interpreter gives
	void as_serial(const std::string& script, const std::string& what) {
		const std::string expected = run_on(which::interp, serial_form(script), 0);
		check_true(expected.rfind("throw:", 0) != 0, what + ": the serial loop runs (" + expected + ")");
		everywhere(script, expected, what);
	}

	// one refusal, the same text on every backend and at every worker count
	void refused(const std::string& script, const std::string& text, const std::string& what) {
		everywhere(script, "throw:" + text, what);
	}

	// '@' in the body marks where the refusal stands
	void refused_at_mark(const std::string& before, const std::string& body, const std::string& after, const std::string& text) {
		const size_t mark = body.find('@');
		const std::string code = body.substr(0, mark) + body.substr(mark + 1);
		const auto line = 1 + std::count(before.begin(), before.end(), '\n');
		const size_t column = before.size() - (before.rfind('\n') + 1) + mark + 1;
		refused(before + code + after, "parallel_for: " + text + " at " + std::to_string(line) + ":" + std::to_string(column), code);
	}

	// a writing operator reached through a const name: the const rule refuses the program at load, before any body runs
	void refused_at_load(const std::string& script, const std::string& text, const std::string& what) {
		for (const which w : of_this_pass()) {
			const std::string got = run_on(w, script, 2);
			check_true(got.rfind("throw:static check failed", 0) == 0 && got.find(text) != std::string::npos, what + ", " + named(w) + ": " + got);
		}
	}

	// Leaf's operators, conversions and text all write the object they run on
	static std::string writing_leaf() {
		return R"JAI(class Leaf {
	int v = 0;
	int operator+(int x) { v += 1; return v + x; }
	int operator-() { v += 1; return -v; }
	int operator[](int i) { v += 1; return v + i; }
	bool operator==(const Leaf& o) { v += 1; return v > 3; }
	bool operator<(const Leaf& o) { v += 1; return v > 3; }
	operator int() { v += 1; return v; }
	operator bool() { v += 1; return v % 2 == 0; }
	string to_string() { v += 1; return "L" + ::to_string(v); }
}
class Box { Leaf inner; array<Leaf> items; map<string, Leaf> named; }
Box BOX; BOX.items.push(Leaf()); BOX.named["a"] = Leaf(); Leaf CAP; Leaf PROBE;
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
)JAI";
	}
	static std::string total() { return "\nint total = 0; for (auto x : xs) { total += x; } total"; }
	static std::string writes(const std::string& what, const std::string& name, const std::string& at) {
		return "parallel_for: " + what + " of 'Leaf' writes its object, and captured '" + name + "' is read-only (write a local copy, or the element) at " + at;
	}

	// ---- what a statement runs on the objects it is given, seen from outside: Cell counts each hook on the object it runs on (writing), or
	// only reads

	static std::string hooked_classes(bool writing) {
		const std::string text = R"JAI(class Other { int z = 1; }
class Cell {
	float h = 1.0; int seen = 0;
	Cell() {}
	Cell(float a) { h = a; }
	int bump() { seen++; return 1; }
	int weighed() { #return int(h) + 10; }
	string to_string() { #return `${h}`; }
	bool operator==(const Cell& b) { #return h == b.h; }
	bool operator==(int b) { #return int(h) == b; }
	bool operator==(const Other& b) { #return b.z == 1; }
	bool operator<(const Cell& b) { #return h < b.h; }
	int hash() { #return int(h); }
	operator int() { #return int(h); }
	operator float() { #return h; }
	operator bool() { #return h > 0.0; }
}
class Mid { Cell inner; }
map<Cell, int> two() { map<Cell, int> m; m[Cell(1.0)] = 1; m[Cell(2.0)] = 2; return m; }
class Row {
	array<Cell> cells = [Cell(1.0), Cell(2.0), Cell(3.0)]; map<string, Cell> named = {"k1": Cell(1.0)}; map<Cell, int> keyed = two();
	Cell one = Cell(1.0); array<array<Cell>> deep = [[Cell(1.0), Cell(2.0)]]; Mid mid;
	int all_seen() {
		int n = one.seen + mid.inner.seen;
		for (const Cell& c : cells) { n += c.seen; }
		for (const auto& [k, c] : named) { n += c.seen; }
		for (const auto& [k, z] : keyed) { n += k.seen; }
		for (const Cell& c : deep[0]) { n += c.seen; }
		return n;
	}
}
bool keep(const Cell& c) { return c.h > 1.0; } Cell again(const Cell& c) { return Cell(c.h); } float weigh(float t, const Cell& c) { return t + c.h; }
bool keep_entry(const Cell& k, int v) { return v > 1; } bool first_less(const Cell& a, const Cell& b) { return a.h < b.h; }
int words(string s) { return s.size(); } int const_words(const string& s) { return s.size(); } int whole(int i) { return i; }
int bumped(Cell& c) { return c.bump(); } string text_all(array<Cell>& cs) { return cs.join(","); }
class Taken { int v = 0; Taken() {} Taken(Cell& c) { v = c.weighed(); } } int taken(const Taken& t) { return t.v; }
class Reader { int texts(const string& s) { return s.size(); } int all(const array<Cell>& cs) { return cs.join(",").size(); } }
int const_whole(const int& i) { return i; } int const_texts(const Cell& c) { const string& s = @; return s.size(); }
int const_all(const array<Cell>& cs) { return cs.join(",").size(); } int const_keyed(const map<Cell, int>& m) { return m.get(Cell(1.0), 3); }
)JAI";
		std::string result;
		for (const char c : text) {
			if (c == '#') { result += writing ? "seen++; " : ""; }
			else if (c == '@') { result += writing ? "Cell(c.h)" : "c"; }   // the load refuses a const's own conversion where it writes
			else { result += c; }
		}
		return result;
	}
	enum class spot { body, method, function };
	struct sighting {
		bool loads = false, plain_runs = false, lanes_run = false, lanes_lose = false, same = false;
		std::string refusal;
	};
	// one statement over x, '#' before each captured part: in the loop's body, in a method of the captured object, in a function that takes it;
	// the parallel loop first, then the plain one, which shows whether a hook writes. declared: what the statement needs besides, '%' in both its number
	static sighting seen_at(engine& e, const std::string& statement, spot where, int number, const std::string& declared = {}) {
		const std::string n = std::to_string(number);
		const auto numbered = [&](const std::string& code, const std::string& owner) {
			std::string text;
			for (const char c : code) { if (c == '#') { text += owner; } else if (c == '%') { text += n; } else { text += c; } }
			return text;
		};
		const auto on = [&](const std::string& owner) { return numbered(statement, owner); };
		std::string use = on("rows[1]."), cls = "Row", program;
		if (where == spot::method) {
			cls = "Ask" + n;
			program = "class " + cls + " : Row { int ask() { int x = 0; " + on("") + " return x; } }\n";
			use = "x = rows[1].ask();";
		} else if (where == spot::function) {
			program = "int asked" + n + "(const Row& r) { int x = 0; " + on("r.") + " return x; }\n";
			use = "x = asked" + n + "(rows[1]);";
		}
		program = numbered(declared, "") + program;
		program += "array<" + cls + "> rows = [" + cls + "(), " + cls + "()]; array<int> xs = [0, 0, 0, 0]; string said = \"ran\"; string plain = \"ran\";\n"
		           "int before = rows[1].all_seen();\n"
		           "try { parallel_for (int& x : xs) { " + use + " } } catch (e) { said = `${e}`; }\n"
		           "int lanes = rows[1].all_seen() - before; int got = xs[0]; xs[0] = 0;\n"
		           "try { int& x = xs[0]; " + use + " } catch (e) { plain = `threw ${e}`; }\n"
		           "`${plain == \"ran\" ? 1 : 0}${rows[1].all_seen() - before - lanes != 0 ? 1 : 0}${got == xs[0] ? 1 : 0}${said}`";
		sighting result;
		std::string seen;
		try { seen = e.execute(program).to_string(); } catch (const std::exception&) { return result; }
		result.loads = seen.size() > 3;
		if (!result.loads) { return result; }
		result.plain_runs = seen[0] == '1';
		result.lanes_run = seen.substr(3) == "ran";
		result.lanes_lose = result.lanes_run && seen[1] == '1';
		result.same = seen[2] == '1';
		if (!result.lanes_run) { result.refusal = seen.substr(3); }
		return result;
	}
	static std::shared_ptr<engine> hooked_engine(which w, bool writing) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		stdlib::register_all(*e);
		e->execution_budget(0);
		e->parallel_thread_count(2);
		e->execute(hooked_classes(writing));
		return e;
	}
	struct hooked_statement {
		std::string text;
		bool may_be_refused = false;   // it writes the captured part or takes a function, whatever the hooks do
		std::string declared = {};
	};
	// Writing hooks: a body that runs has lost no write. Reading hooks: what the plain loop runs, the body runs, to the same value, but a
	// serial function
	void lanes_answer_for_the_hooks(const std::vector<hooked_statement>& statements, const std::vector<spot>& spots) {
		static const char* const spot_names[] = { "the body: ", "a method: ", "a function: " };
		for (const which w : { backend_of_this_pass() }) {
			for (const bool writing : { true, false }) {
				auto e = hooked_engine(w, writing);
				std::string wrong;
				int number = 0;
				for (const auto& statement : statements) {
					for (const spot where : spots) {
						const sighting s = seen_at(*e, statement.text, where, ++number, statement.declared);
						const std::string at = std::string(spot_names[static_cast<int>(where)]) + statement.text + (statement.declared.empty() ? "" : " with " + statement.declared);
						const bool may_be_refused = statement.may_be_refused || s.refusal.find("jai::serial") != std::string::npos;
						if (s.lanes_lose) { wrong += "\n  a write is lost in " + at; }
						else if (s.lanes_run && s.plain_runs && !s.same) { wrong += "\n  not the plain loop's value in " + at; }
						else if (!writing && s.loads && s.plain_runs && !s.lanes_run && !may_be_refused) { wrong += "\n  refused in " + at + ": " + s.refusal; }
						else if (!writing && !s.loads) { wrong += "\n  does not load in " + at; }
					}
				}
				check_eq(std::string(), wrong, std::string(w == which::interp ? "interpreter" : "vm") + (writing ? ", hooks that write" : ", hooks that only read"));
			}
		}
	}
	static std::vector<std::string> hooked_arguments(uint8_t shape) {
		if (shape == detail::shape_any) { return { "Cell(1.0)", "#one", "1", "\"k1\"", "#cells", "#keyed" }; }
		std::vector<std::string> result;
		if (shape & detail::shape_number) { result.push_back("1"); }
		if (shape & detail::shape_text) { result.push_back("\"k1\""); }
		if (shape & detail::shape_array) { result.push_back("#cells"); }
		if (shape & detail::shape_map) { result.push_back("#keyed"); }
		if (shape & detail::shape_function) { result.insert(result.end(), { "keep", "again", "weigh", "keep_entry", "first_less" }); }
		return result;
	}

	void forge_tests() override {
		// every builtin of the catalog on an array or a map, and every function of it that takes one of these: one added later is asked by itself
		test("whatever_a_builtin_runs_on_a_captured_part_loses_no_write_and_refuses_no_reader", [this]() {
			auto probe = hooked_engine(which::vm, false);
			std::vector<hooked_statement> statements;
			std::string missing;
			int number = 0;
			// a call that runs in a plain loop, its result used or, where it has none, not
			const auto takes = [&](const std::string& declared, const std::string& call, bool may_be_refused) {
				for (const std::string& text : { declared + "var q = " + call + "; x = `${q}`.size();", declared + call + "; x = 1;" }) {
					if (seen_at(*probe, text, spot::body, ++number).plain_runs) {
						statements.push_back({ text, may_be_refused });
						return true;
					}
				}
				return false;
			};
			for (const auto& builtin : detail::BUILTIN_ARITIES) {
				if (builtin.receiver > 1) { continue; }
				const auto effect = std::find_if(detail::BUILTIN_RECEIVER_EFFECTS.begin(), detail::BUILTIN_RECEIVER_EFFECTS.end(), [&](const auto& e) { return e.name == builtin.name; });
				const bool writes = effect != detail::BUILTIN_RECEIVER_EFFECTS.end() && effect->effect == detail::BuiltinReceiverEffect::writes;
				const std::vector<std::pair<std::string, std::string>> receivers = builtin.receiver == 0
					? std::vector<std::pair<std::string, std::string>>{ { "", "#cells" }, { "array<Cell> l = [Cell(1.0), Cell(9.0)]; ", "l" }, { "array<var> l = [5, Cell(1.0)]; ", "l" } }
					: std::vector<std::pair<std::string, std::string>>{ { "", "#keyed" }, { "", "#named" }, { "map<Cell, int> l = two(); ", "l" } };
				bool runs = false;
				for (const auto& [declared, receiver] : receivers) {
					for (const bool captured_argument : { false, true }) {   // one call of each kind
						bool found = false;
						for (int count = builtin.minimum; count <= std::min<int>(builtin.maximum, 2); ++count) {
							const std::vector<std::string> none{ "" };
							for (const std::string& first : count > 0 ? hooked_arguments(builtin.shapes[0]) : none) {
								for (const std::string& second : count > 1 ? hooked_arguments(builtin.shapes[1]) : none) {
									const std::string arguments = first + (count > 1 ? ", " : "") + second;
									if (found || (arguments.find('#') != std::string::npos) != captured_argument || (receiver == "l" && !captured_argument)) { continue; }
									const bool callback = count > 0 && (builtin.shapes[0] == detail::shape_function || (count > 1 && builtin.shapes[1] == detail::shape_function));
									found = takes(declared, receiver + "." + std::string(builtin.name) + "(" + arguments + ")", callback || (writes && receiver != "l"));
								}
							}
						}
						runs = runs || found;
					}
				}
				if (!runs) { missing += "\n  " + std::string(builtin.receiver == 0 ? "array." : "map.") + std::string(builtin.name); }
			}
			check_eq(std::string(), missing, "builtins no call here runs: hooked_arguments needs a value they take");
			for (const std::string_view function : detail::BUILTIN_OBSERVING_FUNCTIONS) {
				for (const char* arguments : { "#one", "#cells", "\"a\", #one", "#one, \">8\"", "#keyed, #keyed", "#cells, #cells" }) {
					(void)takes("", std::string(function) + "(" + arguments + ")", false);
				}
			}
			check_true(statements.size() > 100, "the table has " + std::to_string(statements.size()) + " statements");
			lanes_answer_for_the_hooks(statements, { spot::body, spot::method });
		});

		// the names are the catalog's: a method added later is asked by itself
		test("a_builtin_value_a_captured_one_holds_refuses_the_methods_that_write_it_and_no_other", [this]() {
			struct value_kind {
				std::string type, value, other;
				std::vector<std::pair<std::string, bool>> methods{};   // and whether it writes; a callback's elements are the test above's
				bool math = false;
			};
			std::vector<value_kind> kinds{ { "array<int>", "[3, 1, 2]", "[4]" }, { "map<string, int>", "{\"a\": 1}", "{\"b\": 2}" }, { "string", "\"7\"", "\"8\"" }, { "utf8_string", "utf8_string(\"7\")", "\"8\"" } };
			for (const auto& builtin : detail::BUILTIN_ARITIES) {
				const auto* effect = detail::findBuiltinEffect(builtin.name);
				if (builtin.receiver < kinds.size() && effect && effect->effect != detail::BuiltinReceiverEffect::element_callback && builtin.shapes[0] != detail::shape_function) {
					kinds[builtin.receiver].methods.emplace_back(builtin.name, effect->effect == detail::BuiltinReceiverEffect::writes);
				}
			}
			for (const std::string type : { "math::vec2", "math::vec3", "math::vec4", "math::ivec2", "math::ivec3", "math::color" }) {
				const std::string value = type + (type.back() == '2' ? "(1, 2)" : type.back() == '3' ? "(1, 2, 3)" : "(1, 2, 3, 4)");
				kinds.push_back({ type, value, value, {}, true });
				for (const auto& method : detail::MATH_RECEIVER_EFFECTS) { kinds.back().methods.emplace_back(method.name, method.effect == detail::BuiltinReceiverEffect::writes); }
			}
			const which on = backend_of_this_pass();
			std::string wrong;
			size_t asked = 0;
			std::vector<std::string> answered;
			for (const value_kind& kind : kinds) {
				for (const auto& [name, writes] : kind.methods) {
					// Taker's method of the name writes its argument: another class's says nothing of this one
					const auto script = [&](bool lanes, const std::string& in_method, const std::string& in_body) {
						return "class Taker { int " + name + "(" + kind.type + "& v) { v = " + kind.other + "; return 1; } }\nclass Holder { " + kind.type + " it = " + kind.value + "; " + kind.type + " other = " + kind.other +
						       "; array<" + kind.type + "> many = [it]; int use() { " + in_method + " return 1; } }\nHolder held; " + kind.type + " loose = " + kind.value + "; " + kind.type + " other = " + kind.other + "; array<" +
						       kind.type + "> several = [loose, loose]; array<int> out = [0, 0, 0]; " + (lanes ? "parallel_for" : "for") + " (int& x : out) { " + in_body + " x = held.use(); } `${out} ${held.it} ${held.many} ${loose} ${several}`";
					};
					std::string before, after;   // the statement around the receiver
					for (const std::string& arguments : { std::string(), std::string("0"), std::string("1"), std::string("\"a\""), std::string("other"), std::string("1, 1"), std::string("1, \"a\""), std::string("\"a\", 1"), std::string("\"a\", \"b\""), std::string("other, 1.0"), std::string("math::vec3(0, 0, 1), 1.0") }) {
						for (const std::string& kept : { std::string("var q = "), std::string() }) {
							const std::string call = "." + name + "(" + arguments + ");";
							if (after.empty() && run_on(on, script(false, kept + "it" + call, ""), 0).rfind("throw:", 0) != 0) { before = kept; after = call; }
						}
					}
					if (after.empty()) {   // a type without the method
						if (!kind.math) { wrong += "\n  no call here runs " + kind.type + "." + name; }
						continue;
					}
					answered.push_back(name);
					const std::vector<const char*> in_method = kind.math ? std::vector<const char*>{ "it", "this.it", "many[0]" } : std::vector<const char*>{ "it" };
					const std::vector<const char*> in_body = kind.math ? std::vector<const char*>{ "loose", "several[1]", "held.it", "held.many[0]" } : std::vector<const char*>{};
					const auto judged = [&](const std::string& receiver, bool method, const char* refusal) {
						const std::string statement = before + receiver + after, lanes = run_on(on, script(true, method ? statement : "", method ? "" : statement), 2);
						++asked;
						if (writes ? lanes.find(refusal) == std::string::npos : lanes != run_on(on, script(false, method ? statement : "", method ? "" : statement), 0)) {
							wrong += "\n  " + kind.type + (method ? " in a method: " : " in the body: ") + statement + " " + lanes;
						}
					};
					for (const char* receiver : in_method) { judged(receiver, true, "method 'use' of 'Holder' writes its object"); }
					for (const char* receiver : in_body) { judged(receiver, false, "may mutate captured state"); }
				}
			}
			for (const auto& method : detail::MATH_RECEIVER_EFFECTS) {
				if (std::find(answered.begin(), answered.end(), method.name) == answered.end()) { wrong += "\n  no call here runs a math type's " + std::string(method.name); }
			}
			check_eq(std::string(), wrong, "the methods of a builtin value");
			check_true(asked > 300, "asked " + std::to_string(asked) + " calls");
		});

		test("a_method_of_a_vector_reads_it_wherever_a_captured_value_holds_it", [this]() {
			const std::string classes = R"JAI(using math::vec3;
class Ray {
	vec3 from = vec3(1.0, 2.0, 3.0); vec3 way = vec3(0.0, 3.0, 4.0); array<vec3> path = [vec3(1.0, 0.0, 0.0), vec3(0.0, 2.0, 0.0)]; static vec3 up = vec3(0.0, 1.0, 0.0);
	float along(vec3 p) { return way.dot(p) + this.from.cross(way).x + from.dot(this.way); }
	float bent(vec3 p) { return way.rotated(up, 0.5).distance_to(p) + way.normalized().length_squared() + path[1].dot(from); }
	float walked(vec3 p) { float s = up.dot(p); for (vec3& at : path) { s += at.dot(way); } vec3& w = way; const vec3& f = from; return s + w.dot(f) + path.first().dot(p); }
	float lent(vec3 p) { vec3 l = p; return shadow(way, p) + l.dot(way); }
	float moves(vec3 p) { way += p; return way.dot(p); }
	float turns(vec3 p) { way.x = p.x; return way.length(); }
}
class Scene { Ray ray; float lit(vec3 p) { return ray.along(p); } }
float shadow(vec3& a, vec3 b) { return a.dot(b) + b.dot(a.normalized()) + a.dot(a); }
Scene scene; const Ray& seen = scene.ray; vec3 sun = vec3(1.0, 1.0, 2.0); array<vec3> lights = [sun, vec3(2.0, 0.0, 0.0)];
array<float> out = [0.0, 0.0, 0.0];
)JAI";
			for (const char* use : { "seen.along(p)", "seen.bent(p)", "seen.walked(p)", "seen.lent(p)", "scene.lit(p)", "scene.ray.way.dot(p)", "scene.ray.path[1].cross(p).z", "sun.dot(p)", "lights[1].distance_to(p)", "Ray::up.dot(p)", "shadow(p, sun)", "p.dot(sun.normalized())" }) {
				as_serial(classes + "parallel_for (int i = 0; i < 3; i++) { vec3 p = vec3(i * 1.0, 1.0, 2.0); out[i] = " + use + "; } to_json(out)", use);
			}
			for (const std::string name : { "moves", "turns" }) {
				for (const which w : of_this_pass()) {
					const std::string said = run_on(w, classes + "parallel_for (int i = 0; i < 3; i++) { out[i] = scene.ray." + name + "(sun); } to_json(out)", 2);
					check_true(said.find("method '" + name + "' of 'Ray' writes its object") != std::string::npos, name + ": " + said);
				}
			}
		});

		test("a_method_that_hands_back_parts_of_two_classes_is_judged_by_the_class_it_declares", [this]() {
			const auto script = [](const std::string& bump, const std::string& use) {
				return "class Stroke { float far = 1.0; float drawn(float at) { return far + at; } float bumped(float at) { return far + at; } } class Limb : Stroke { float thick = 2.0; } "
				       "class Tuft : Stroke { float tone = 3.0; float drawn(float at) override { return tone * at; } float bumped(float at) override { " + bump + " return tone + at; } }\n"
				       "class Foliage { int count() { return 0; } Stroke& stroke(int i) { throw \"none\"; } float paint(float at) { float s = 0.0; for (int i = 0; i < count(); ++i) { s += " + use + "; } return s; } }\n"
				       "class Tree : Foliage { array<Limb> limbs = [Limb(), Limb()]; array<Tuft> tufts = [Tuft()]; int count() override { return 3; } "
				       "Stroke& stroke(int i) override { if (i < 2) { return limbs[i]; } return tufts[i - 2]; } }\n"
				       "Tree tree; const Foliage& layer = tree; array<float> out = [1.0, 2.0, 3.0]; parallel_for (float& x : out) { x = layer.paint(x); } to_json(out)";
			};
			as_serial(script("", "stroke(i).drawn(at)"), "a method both classes answer reading");
			as_serial(script("", "stroke(i).far"), "a field of the declared class");
			for (const which w : of_this_pass()) {
				const std::string said = run_on(w, script("tone += 1.0;", "stroke(i).bumped(at)"), 2);
				check_true(said.find("method 'paint' of 'Tree' writes its object") != std::string::npos, "the override of one of them writes: " + said);
			}
		});

		// the uses that are no builtin's: operators, conversions, texts, subscripts, and the ways to name a part
		test("whatever_a_use_runs_on_a_captured_part_loses_no_write_and_refuses_no_reader", [this]() {
			std::vector<hooked_statement> statements;
			for (const char* text : {
				"x = `${#cells}`.size();", "x = `${#one}`.size();", "x = `${#mid}`.size();", "x = `${#deep}`.size();", "x = `${#named}`.size();", "x = `${#keyed}`.size();", "x = `a${#mid.inner}`.size();",
				"x = `${#one:>8}`.size();", "x = ::to_string(#one).size();", "string s = \"a\"; s += #one; x = s.size();", "string s = #one; x = s.size();", "const string& s = #one; x = s.size();",
				"string s = \"a\"; s = #one; x = s.size();", "x = words(#one);", "x = const_words(#one);", "x = whole(#one);", "int k = #one; x = k;", "float k = 0.0; k = #one; x = int(k);",
				"x = int(#one);", "x = int(cast<float>(#one));", "if (#one) { x = 1; }", "x = #one ? 1 : 2;", "x = !#one ? 1 : 2;", "x = #one && true ? 1 : 2;", "while (#one) { x = 1; break; }",
				"for (int i = 0; #one && i < 1; ++i) { x = 1; }", "switch (int(#one)) { case 1: x = 1; break; default: x = 2; }",
				"x = #cells == #cells ? 1 : 0;", "x = #cells != #cells ? 1 : 0;", "x = #named == #named ? 1 : 0;", "x = #keyed == #keyed ? 1 : 0;", "x = #deep == #deep ? 1 : 0;", "x = #mid == #mid ? 1 : 0;",
				"x = Mid() == #mid ? 1 : 0;", "x = #mid != Mid() ? 1 : 0;", "x = #one == Cell(2.0) ? 1 : 0;", "x = Cell(2.0) == #one ? 1 : 0;", "x = 5 == #one ? 1 : 0;", "x = 5 != #one ? 1 : 0;",
				"x = Other() == #one ? 1 : 0;", "var v = 5; x = v == #one ? 1 : 0;", "x = #one < Cell(2.0) ? 1 : 0;", "x = Cell(2.0) < #one ? 1 : 0;",
				"x = #keyed[Cell(1.0)];", "x = #keyed[#one];", "x = int(#named[\"k1\"].h);", "x = int(#cells[1].h);", "map<Cell, int> m = two(); x = m[#one];",
				"x = #deep[0].join(\",\").size();", "x = #deep[0].contains(Cell(1.0)) ? 1 : 0;", "x = (#cells.size() > 1 ? #cells : #deep[0]).join(\",\").size();",
				"x = `${(#cells.size() > 1 ? #cells : #deep[0])}`.size();", "const auto& cs = #cells; x = cs.join(\",\").size();", "const auto& cs = #cells; x = cs.contains(Cell(1.0)) ? 1 : 0;",
				"const auto& cs = #cells; x = int(cs[1].h);", "const auto& ks = #keyed; x = ks[Cell(1.0)];", "const auto& ks = #keyed; x = ks == #keyed ? 1 : 0;",
				"for (const auto& c : #cells) { x += int(c.h); }", "for (const auto& [k, v] : #keyed) { x += v; }", "for (auto c : #cells) { x += `${c}`.size(); }",
				"array<Cell> l = #cells; l.sort(); x = l.size();", "array<Cell> l = #cells; x = l.join(\",\").size();", "map<Cell, int> m = #keyed; x = m[Cell(1.0)];", "array<Cell> l = [#one]; x = l.join(\",\").size();",
				"map<Cell, int> m = two(); x = m == #keyed ? 1 : 0;", "map<Cell, int> m = two(); m.merge(#keyed); x = m.size();", "map<Cell, int> m = two(); x = map::merge(m, #keyed).size();",
				"array<Cell> l = [Cell(1.0)]; x = l == #cells ? 1 : 0;", "array<int> l = [1]; x = l.contains(#one) ? 1 : 0;",
				"x = `${#named.get(\"k1\", Cell(2.0))}`.size();", "x = #named.get(\"k1\", Cell(2.0)) == Cell(1.0) ? 1 : 0;", "x = int(#named.get(\"k1\", Cell(2.0)));",
				"map<string, Cell> w; x = `${w.get(\"z\", #one)}`.size();", "Cell c = #one; x = c.bump();", "array<Cell> l = [#one, #one]; x = l[0].bump();", "print(#mid);", "print(\"{}\", #one);",
				// a const T& and a loop's typed variable, made of the part itself, and what a const name of it is asked
				"const int& k = #one; x = k;", "x = const_whole(#one);", "x = Reader().texts(#one);", "Reader reader; x = reader.texts(#one);", "for (string s : #cells) { x += s.size(); }", "for (const string& s : #cells) { x += s.size(); }",
				"for (int k : #cells) { x += k; }", "for (const int& k : #cells) { x += k; }", "const Cell& c = #one; const string& s = c; x = s.size();", "const auto& c = #one; const auto& d = c; const string& s = d; x = s.size();",
				"x = const_texts(#one);", "const auto& c = #cells[1]; x = const_texts(c);", "for (const auto& c : #cells) { x += const_texts(c); }", "x = const_texts(#cells.size() > 1 ? #cells[1] : #one);",
				"x = const_all(#cells);", "const auto& cs = #cells; x = const_all(cs);", "Reader reader; x = reader.all(#cells);", "const auto& cs = #cells; for (const string& s : cs) { x += s.size(); }", "const auto& cs = #cells; x = `${cs}`.size();",
				"for (const auto& cs : #deep) { x += cs.join(\",\").size(); }", "const array<Cell>& cs = #deep[0]; x = cs.index_of(Cell(2.0));", "const auto& b = #cells.size() > 1 ? #cells : #deep[0]; x = b.join(\",\").size();",
				"const auto& b = #cells.size() > 1 ? #cells : #deep[0]; x = b.contains(Cell(1.0)) ? 1 : 0;", "const map<Cell, int>& m = #keyed; x = m.has(Cell(1.0)) ? 1 : 2;", "x = const_keyed(#keyed);",
				"for (const auto& [k, v] : #keyed) { const string& s = k; x += s.size(); }", "for (const auto& [k, v] : #keyed) { x += const_words(k); }", "for (const auto& e : #keyed) { x += const_whole(e.first); }",
				// a class made of the part by a constructor that takes it by Cell&
				"const Taken& t = #one; x = t.v;", "x = taken(#one);", "for (const Taken& t : #cells) { x += t.v; }", "for (Taken t : #cells) { x += t.v; }", "Taken t = #one; x = t.v;",
				"const auto& c = #one; x = taken(c);", "const auto& cs = #cells; for (const Taken& t : cs) { x += t.v; }",
				// a search on what no declaration types
				"const var& cs = #cells; x = cs.contains(Cell(1.0)) ? 1 : 0;", "const var& cs = #cells; x = cs.index_of(Cell(1.0));",
			}) { statements.push_back({ text, false }); }
			std::vector<hooked_statement> taking;   // through a Cell& a const Row& hands out no part to
			for (const char* text : { "x = #named.get(\"k1\", Cell(2.0)).bump();", "x = bumped(#named.get(\"k1\", #one));", "map<string, Cell> w; x = w.get(\"z\", #one).bump();", "map<string, Cell> w; x = bumped(w.get(\"z\", #one));",
			                          "auto& cs = #deep[0]; x = cs.join(\",\").size();", "for (auto& cs : #deep) { x += cs.join(\",\").size(); }", "for (auto& cs : #deep) { x += cs.contains(Cell(1.0)) ? 1 : 0; }",
			                          "for (auto& c : #cells) { x += `${c}`.size(); }", "x = text_all(#cells).size();" }) { taking.push_back({ text, true }); }
			lanes_answer_for_the_hooks(taking, { spot::body, spot::method });
			lanes_answer_for_the_hooks(statements, { spot::body, spot::method, spot::function });   // a function takes the object by const reference: only hooks that read load there
		});

		// a part handed by const T& to code of a class: a method, a constructor, an operator, a static, each by what it runs on the part
		test("whatever_a_callee_runs_on_a_captured_part_it_takes_by_const_reference_is_judged", [this]() {
			struct taker { const char* parameter; const char* body; const char* part; };
			static const taker takers[] = {
				{ "const array<Cell>& p", "return p.join(\",\").size();", "#cells" }, { "const array<Cell>& p", "return p.contains(Cell(1.0)) ? 1 : 0;", "#cells" }, { "const map<Cell, int>& p", "return p.get(Cell(1.0), 3);", "#keyed" },
				{ "const Cell& p", "const string& s = p; return s.size();", "#one" }, { "const array<Cell>& p", "int t = 0; for (const string& s : p) { t += s.size(); } return t;", "#deep[0]" },
				{ "const auto& p", "return p.join(\",\").size();", "#cells" }, { "const array<Cell>& p", "return int(p[0].h) + p.size();", "#cells" }, { "const Cell& p", "return int(p.h);", "#cells[1]" },
			};
			static const char* const uses[] = {
				"x = K%().ask(@);", "K% k; x = k.ask(@);", "x = K%().pass(@);", "x = K%(@).n;", "K% k = K%(@); x = k.n;", "x = make_shared<K%>(@).n;", "shared_ptr<K%> k = make_shared<K%>(); x = k.ask(@);", "x = K%() + @;", "x = K%::still(@);", "x = given%(@);",
				"array<K%> ks = [K%()]; x = ks[0].ask(@);", "const auto& a = @; x = K%().ask(a);", "const auto& a = @; x = K%(a).n;", "const auto& a = @; x = K%() + a;", "const auto& a = @; x = K%::still(a);",
			};
			std::vector<hooked_statement> statements;
			for (const taker& t : takers) {
				const std::string p = t.parameter, b = t.body;
				const std::string declared = "int given%(" + p + ") { " + b + " }\nclass K% { int n = 0; K%() {} K%(" + p + ") { n = given%(p); } int ask(" + p + ") { " + b + " } int pass(" + p + ") { return ask(p); } int operator+(" + p + ") { " + b +
				                             " } static int still(" + p + ") { " + b + " } }\n";
				for (const std::string use : uses) {
					const size_t at = use.find('@');
					statements.push_back({ use.substr(0, at) + t.part + use.substr(at + 1), false, declared });
				}
			}
			// a parameter no declaration types is judged by the part's own type
			static const taker untyped[] = {
				{ "", "return p.contains(Cell(1.0)) ? 1 : 0;", "#cells" }, { "", "return p.index_of(Cell(1.0));", "#cells" }, { "", "return p.get(Cell(1.0), 3);", "#keyed" }, { "", "return p.has(Cell(1.0)) ? 1 : 0;", "#keyed" },
				{ "", "const string& s = p; return s.size();", "#one" }, { "", "return `${p}`.size();", "#cells" }, { "", "return p == p ? 1 : 0;", "#cells" }, { "", "return p[0].join(\",\").size();", "#deep" }, { "", "return to_string(p).size();", "#cells" },
				{ "", "int t = 0; for (const string& s : p) { t += s.size(); } return t;", "#cells" }, { "", "int t = 0; for (const auto& c : p) { t += c.join(\",\").size(); } return t;", "#deep" }, { "", "const auto& q = p; return q.join(\",\").size();", "#cells" },
				{ "", "return int(p[0].h) + p.size();", "#cells" }, { "", "return int(p.h);", "#one" },
			};
			for (const char* parameter : { "const auto& p", "const var& p" }) {
				for (const taker& t : untyped) {
					const std::string p = parameter, b = t.body;
					statements.push_back({ "x = K%().ask(" + std::string(t.part) + ");", false, "class K% { int ask(" + p + ") { " + b + " } }\n" });
				}
			}
			lanes_answer_for_the_hooks(statements, { spot::body, spot::method });
		});

		// what a var holds, or an auto& method hands back, may be an object of any class the captured value holds, so a class whose text
		// writes refuses the use of a number there too; an array of numbers beside such objects is judged by its own type
		test("a_part_no_declaration_types_is_judged_by_every_class_its_value_holds", [this]() {
			const std::string text = R"JAI(class Cell { float h = 1.0; int seen = 0; Cell() {} Cell(float x) { h = x; } string to_string() { # return "c"; } bool operator==(const Cell& o) { # return h == o.h; } bool operator<(const Cell& o) { # return h < o.h; } }
class Box { array<Cell> cells = [Cell(1.0), Cell(2.0)]; array<int> plain = [1, 2]; array<Cell>& list() { return cells; } array<Cell> made() { return [Cell(4.0)]; }
	string name = "ab"; array<int>& numbers() { return plain; } auto& handed() { return plain; } int label() { return shown(name[0]); } int titled() { return shown(name); } }
int shown(const auto& c) { return `${c}`.size(); }
class K { int second(const auto& p) { return `${p[1]}`.size(); } int joined(const auto& p) { return p.join(",").size(); } int vars(const array<var>& p) { return p.join(",").size(); } int found(const array<var>& p) { return p.contains(Cell(1.0)) ? 1 : 0; } int text(const auto& p) { return `${p}`.size(); }
	int size(const var& p) { return p.size(); } int inner(const auto& p) { return joined(p[0]); } int handed(const array<int>& p) { return text(p); }
	int first(const auto& p) { return `${p.first()}`.size(); } int last(const auto& p) { return `${p.last()}`.size(); } int inner_first(const auto& p) { return first(p[0]); } int inner_last(const auto& p) { const auto& q = p[0]; return last(q); }
	int inner_key(const auto& p) { Cell k = Cell(1.0); return p[0][k]; } int inner_list(const auto& p) { return `${p[0].list()}`.size(); } int inner_read(const auto& p) { return int(p[0][0].h + p[0].first().h); } int fifth(const map<var, int>& m) { return m[5]; } }
int handed_cells(const array<Cell>& p) { return K().text(p); } int handed_plain(const array<int>& p) { return K().text(p); }
Box box; array<var> mixed = [Cell(1.0), 5]; array<var> nested = [[Cell(1.0)], 5]; map<string, var> named = {"a": Cell(1.0)};
map<Cell, int> by_cell; by_cell[Cell(1.0)] = 4; array<var> maps = [by_cell, 5]; array<var> boxes = [Box(), 5]; map<var, int> numbered; numbered[5] = 3; numbered[Cell(1.0)] = 4;
int all_seen() { int t = 0; const map<Cell, int>& m = maps[0]; for (const auto& [k, v] : m) { t += k.seen; } const Box& other = boxes[0]; for (const auto& c : other.cells) { t += c.seen; } for (const auto& c : box.cells) { t += c.seen; } const Cell& a = mixed[0]; const array<Cell>& b = nested[0]; const Cell& c = named["a"]; return t + a.seen + b[0].seen + c.seen; }
)JAI";
			enum class judged { writes, may_write, runs };
			struct row { const char* use; judged as; };
			static const row rows[] = {
				{ "x = K().first(mixed);", judged::writes }, { "x = K().last(mixed);", judged::may_write }, { "x = K().inner_first(nested);", judged::writes }, { "x = K().inner_last(nested);", judged::writes }, { "x = K().inner_key(maps);", judged::writes },
				{ "x = K().inner_list(boxes);", judged::writes }, { "x = K().inner_read(nested);", judged::runs }, { "x = K().fifth(numbered);", judged::runs },
				{ "x = K().second(mixed);", judged::may_write }, { "x = K().text(box.handed());", judged::may_write }, { "x = K().text(box.numbers());", judged::runs }, { "x = box.label();", judged::runs }, { "x = box.titled();", judged::runs },
				{ "x = K().joined(mixed);", judged::writes }, { "x = K().vars(mixed);", judged::writes }, { "x = K().found(mixed);", judged::writes }, { "x = K().text(mixed);", judged::writes }, { "x = K().text(named);", judged::writes }, { "x = K().text(nested);", judged::writes }, { "x = K().inner(nested);", judged::writes },
				{ "x = K().joined(box.list());", judged::writes }, { "x = K().text(box.list());", judged::writes }, { "x = handed_cells(box.cells);", judged::writes },
				{ "x = K().joined(box.made());", judged::runs }, { "x = K().joined(box.plain);", judged::runs }, { "x = K().text(box.plain);", judged::runs }, { "x = K().handed(box.plain);", judged::runs }, { "x = handed_plain(box.plain);", judged::runs }, { "x = K().size(mixed);", judged::runs }, { "x = K().size(box.list());", judged::runs },
			};
			for (const which w : { backend_of_this_pass() }) {
				for (const bool writing : { true, false }) {
					std::string classes;
					for (const char c : text) { if (c == '#') { classes += writing ? "seen++; " : ""; } else { classes += c; } }
					for (const row& r : rows) {
						const std::string at = std::string(w == which::interp ? "interpreter, " : "vm, ") + (writing ? "hooks that write, " : "hooks that only read, ") + r.use;
						const std::string said = run_on(w, classes + "array<int> xs = [0, 0, 0, 0]; parallel_for (int& x : xs) { " + r.use + " } `ran ${xs[1]}`", 2);
						const std::string plain = run_on(w, classes + "array<int> xs = [0, 0, 0, 0]; for (int& x : xs) { " + r.use + " } `${all_seen() > 0 ? \"wrote\" : \"ran\"} ${xs[1]}`", 0);
						if (writing && r.as != judged::runs) {
							check_true(said.rfind("throw:", 0) == 0, at + ": " + said);
							check_true(plain.rfind(r.as == judged::writes ? "wrote" : "ran", 0) == 0, at + ", plain: " + plain);
						} else {
							check_eq(plain, said, at);
						}
					}
				}
			}
		});

		// a call that leaves an argument out hands over the default: captured state, or a field of the object the method runs on
		test("a_default_is_judged_as_the_argument_a_call_leaves_out", [this]() {
			const std::string text = R"JAI(class Bit { int seen = 0; string to_string() { # return "b"; } }
class Cell { float h = 1.0; int seen = 0; array<Bit> bits = [Bit()]; Cell() {} Cell(float x) { h = x; } string to_string() { # return "c"; } bool operator==(const Cell& o) { # return h == o.h; } int bump() { seen++; return 1; } }
class Box { Cell one = Cell(3.0); array<Cell> cells = [Cell(1.0), Cell(2.0)]; int text(const Cell& c = one) { return c.bits.join(",").size(); } int joined(const array<Cell>& cs = cells) { return cs.join(",").size(); }
	int converted(string s = one) { return s.size(); } int nested() { return joined(); } int read(const Cell& c = one) { return int(c.h); } int bumped(Cell& c = one) { return c.bump(); } int mine(Cell& c = this.one) { return c.bump(); }
	int outer() { return bumped(); } int second(int k, Cell& c = cells[1]) { return c.bump() + k; } int given(Cell& c) { return bumped(c); } int all() { int t = one.seen + one.bits[0].seen; for (const auto& c : cells) { t += c.seen; } return t; } }
Box g; array<Cell> list = [Cell(1.0), Cell(2.0)];
class Reader { int n = 0; Reader() {} int text(const Cell& c = g.one) { return c.bits.join(",").size(); } int joined(const array<Cell>& cs = g.cells) { return cs.join(",").size(); } int found(const array<Cell>& cs = list) { return cs.contains(Cell(1.0)) ? 1 : 0; }
	static int still(const array<Cell>& cs = g.cells) { return cs.join(",").size(); } }
class Made { int n = 0; Made(const array<Cell>& cs = g.cells) { n = cs.join(",").size(); } }
int joined(const array<Cell>& cs = g.cells) { return cs.join(",").size(); } int converted(const Cell& c = g.one) { return c.bits.join(",").size(); } int found(const array<Cell>& cs = list) { return cs.contains(Cell(1.0)) ? 1 : 0; } int text(string s = g.one) { return s.size(); }
class Item { Box box; int x = 0; void by_function() { x = joined(); } void by_method() { x = Reader().joined(); } void by_class() { x = Made().n; } void by_captured() { x = g.joined(); } }
int all_seen() { int t = g.all(); for (const auto& c : list) { t += c.seen; } return t; }
)JAI";
			enum class judged { by_hooks, refused, runs };
			struct row { const char* use; judged as; };
			static const row rows[] = {
				{ "x.x = joined();", judged::by_hooks }, { "x.x = converted();", judged::by_hooks }, { "x.x = found();", judged::by_hooks }, { "x.x = text();", judged::by_hooks }, { "x.x = Reader().text();", judged::by_hooks },
				{ "x.x = Reader().joined();", judged::by_hooks }, { "Reader r; x.x = r.found();", judged::by_hooks }, { "x.x = Reader::still();", judged::by_hooks }, { "x.x = Made().n;", judged::by_hooks },
				{ "Made m; x.x = m.n;", judged::by_hooks }, { "x.x = make_shared<Made>().n;", judged::by_hooks }, { "x.by_function();", judged::by_hooks }, { "x.by_method();", judged::by_hooks }, { "x.by_class();", judged::by_hooks }, { "x.by_captured();", judged::by_hooks },
				{ "x.x = g.text();", judged::by_hooks }, { "x.x = g.joined();", judged::by_hooks }, { "x.x = g.converted();", judged::by_hooks }, { "x.x = g.nested();", judged::by_hooks },
				{ "x.x = g.bumped();", judged::refused }, { "x.x = g.mine();", judged::refused }, { "x.x = g.outer();", judged::refused }, { "x.x = g.second(1);", judged::refused },
				{ "x.x = g.read();", judged::runs }, { "Cell own; x.x = g.bumped(own);", judged::runs }, { "Cell own; x.x = g.mine(own);", judged::runs }, { "Cell own; x.x = g.second(1, own);", judged::runs }, { "Cell own; x.x = g.given(own);", judged::runs },
				{ "Cell own; x.x = g.text(own);", judged::runs }, { "x.x = joined(x.box.cells);", judged::runs }, { "x.x = x.box.bumped();", judged::runs }, { "x.x = x.box.mine();", judged::runs }, { "x.x = x.box.outer();", judged::runs },
				{ "x.x = x.box.second(1);", judged::runs }, { "x.x = x.box.joined();", judged::runs }, { "Box own; x.x = own.bumped() + own.one.seen;", judged::runs },
			};
			for (const which w : { backend_of_this_pass() }) {
				for (const bool writing : { true, false }) {
					std::string classes;
					for (const char c : text) { if (c == '#') { classes += writing ? "seen++; " : ""; } else { classes += c; } }
					for (const row& r : rows) {
						const std::string at = std::string(w == which::interp ? "interpreter, " : "vm, ") + (writing ? "hooks that write, " : "hooks that only read, ") + r.use;
						const std::string said = run_on(w, classes + "array<Item> xs = [Item(), Item(), Item(), Item()]; parallel_for (Item& x : xs) { " + r.use + " } `ran ${xs[1].x}`", 2);
						const std::string plain = run_on(w, classes + "array<Item> xs = [Item(), Item(), Item(), Item()]; for (Item& x : xs) { " + r.use + " } `${all_seen() > 0 ? \"wrote\" : \"ran\"} ${xs[1].x}`", 0);
						if (r.as == judged::refused || (r.as == judged::by_hooks && writing)) {
							check_true(said.rfind("throw:", 0) == 0, at + ": " + said);
							check_true(plain.rfind("wrote", 0) == 0, at + ", plain: " + plain);
						} else {
							check_eq(plain, said, at);
							check_true(plain.rfind("ran", 0) == 0, at + ", plain: " + plain);
						}
					}
				}
			}
		});

		// the same default taken by a call inside a method of a const object
		test("a_const_refuses_a_method_whose_call_takes_a_default_that_writes_a_field", [this]() {
			const std::string classes = "class Cell { int seen = 0; int bump() { seen++; return 1; } } class Box { Cell one; int bumped(Cell& c = one) { return c.bump(); } int outer() { return bumped(); } int given(Cell& c) { return bumped(c); }\n"
			                            "int read(const Cell& c = one) { return c.seen; } int over() { return read(); } } const Box k; Cell own;\n";
			for (const which w : of_this_pass()) {
				check_eq(std::string("1 0 1"), run_on(w, classes + "`${k.given(own)} ${k.over()} ${own.seen}`", 0));
				const std::string said = run_on(w, classes + "k.outer()", 0);
				check_true(said.find("'k' is const and 'outer' writes its receiver") != std::string::npos, said);
			}
		});

		// a Cell& that only reads by Cell's own method may be handed a Heavy, whose override writes
		test("a_constructor_that_takes_a_part_by_reference_is_judged_by_the_override_it_may_call", [this]() {
			for (const char* use : { "x = taken(row.cell);", "x = Taken(row.cell).v;", "const Taken& t = row.cell; x = t.v;" }) {
				for (const which w : of_this_pass()) {
					const std::string said = run_on(w, std::string("class Cell { int h = 3; int weighed() { return h; } } class Heavy : Cell { int weighed() override { h += 1; return h; } }\n"
					                                "class Taken { int v = 0; Taken(Cell& c) { v = c.weighed(); } } int taken(const Taken& t) { return t.v; } class Row { Heavy cell; } Row row; array<int> xs = [0, 0];\n"
					                                "parallel_for (int& x : xs) { ") + use + " } to_string(row.cell.h)", 2);
					check_true(said.find("reference parameter 'c' of 'Taken', which writes it") != std::string::npos, std::string(use) + ": " + said);
				}
			}
		});

		// a slot's type names its class; a name the code spells is the nearest namespace's
		test("a_slot_takes_the_class_its_type_names_where_a_namespace_declares_another_of_the_name", [this]() {
			const std::string program = R"JAI(class Coin { int v = 3; }
class Purse { int v = 0; Purse(Coin& c) { c.v += 1; v = c.v; } } int outer(const Purse& p) { return p.v; }
class Kind { int v = 0; Kind(const Coin& c) { v = c.v; } } int kind(const Kind& k) { return k.v; }
namespace N {
	class Purse { int v = 0; Purse(const Coin& c) { v = c.v; } } int inner(const Purse& p) { return p.v; }
	class Kind { int v = 0; Kind(Coin& c) { c.v += 1; v = c.v; } }
	class Lamp { Coin coin; int m() { @ } }
}
)JAI";
			struct row { const char* body; bool writes; };
			for (const row& r : { row{ "return outer(coin);", true }, row{ "return inner(coin);", false }, row{ "return Purse(coin).v;", false }, row{ "return kind(coin);", false }, row{ "return Kind(coin).v;", true }, row{ "Kind k(coin); return k.v;", true },
			                      row{ "Purse p(coin); return p.v;", false } }) {
				const size_t at = program.find('@');
				const std::string classes = program.substr(0, at) + r.body + program.substr(at + 1);
				for (const which w : of_this_pass()) {
					const std::string on_a_const = run_on(w, classes + "const N::Lamp lamp; to_string(lamp.m())", 1);
					const std::string in_lanes = run_on(w, classes + "N::Lamp lamp; array<int> xs = [0, 0]; parallel_for (int& x : xs) { x = lamp.m(); } to_string(xs[1])", 2);
					if (r.writes) {
						check_true(on_a_const.find("'lamp' is const") != std::string::npos, std::string(r.body) + ": " + on_a_const);
						check_true(in_lanes.find("writes its object") != std::string::npos, std::string(r.body) + ": " + in_lanes);
					} else {
						check_eq(std::string("3"), on_a_const, r.body);
						check_eq(std::string("3"), in_lanes, r.body);
					}
				}
			}
		});

		test("a_const_reference_and_a_loops_typed_variable_construct_their_class_as_in_the_plain_loop", [this]() {
			const std::string before = R"JAI(class Coin { int v = 3; }
class Purse { int v = 0; Purse() {} Purse(int a) { v = a; } Purse(const Coin& c) { v = c.v; } }
class Shop { int till = 5; Coin coin; array<Coin> coins = [Coin(), Coin()]; int ask() { const Purse& p = coin; int n = p.v; for (Purse q : coins) { n += q.v; } return n; } }
class Clerk { int counts(const Purse& p) { return p.v; } }
int held(const Purse& p) { return p.v; }
Shop shop; array<int> nums = [1, 2]; array<int> xs = [0, 0, 0, 0];
)JAI";
			for (const char* body : { "const Purse& p = 5; x = p.v;", "const Purse& p = shop.till; x = p.v;", "x = held(5);", "x = held(shop.till);", "x = held(nums[1]);", "const Purse& p = shop.coin; x = p.v;", "x = held(shop.coin);",
			                          "x = held(Coin());", "Coin c; const Purse& p = c; x = p.v;", "Coin c; x = held(c);", "Clerk k; Coin c; x = k.counts(c) + k.counts(4);", "for (const Purse& p : nums) { x += p.v; }",
			                          "for (Purse p : nums) { x += p.v; }", "for (const Purse& p : shop.coins) { x += p.v; }", "for (Purse p : shop.coins) { x += p.v; }", "x = shop.ask();" }) {
				as_serial(before + "parallel_for (int& x : xs) { " + body + " }" + total(), body);
			}
		});

		test("a_writing_operator_on_a_captured_object_is_refused", [this]() {
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = BOX.inner + 1; }" + total(), writes("operator '+'", "BOX", "15:45"), "a field's operator+");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = CAP + 1; }" + total(), writes("operator '+'", "CAP", "15:39"), "the captured object's operator+");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = BOX.items[0] + 1; }" + total(), writes("operator '+'", "BOX", "15:48"), "an element's operator+");
			refused(writing_leaf() + R"(parallel_for (auto& x : xs) { x = BOX.named["a"] + 1; })" + total(), writes("operator '+'", "BOX", "15:50"), "a map value's operator+");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = BOX.items.first() + 1; }" + total(), writes("operator '+'", "BOX", "15:53"),
			        "the element a builtin hands back");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = -CAP; }" + total(), writes("operator '-'", "CAP", "15:35"), "a unary operator");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = CAP[1]; }" + total(), writes("operator '[]'", "CAP", "15:35"), "operator[]");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = CAP == PROBE ? 1 : 0; }" + total(), writes("operator '=='", "CAP", "15:39"), "operator==");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = CAP != PROBE ? 1 : 0; }" + total(), writes("operator '=='", "CAP", "15:39"), "!= through operator==");
		});

		test("a_writing_operator_conversion_or_text_is_refused_by_whatever_path_the_body_names_the_object", [this]() {
			struct row { const char* body; const char* what; const char* captured; };
			static const row rows[] = {
				{ "x = (c ? PROBE : CAP) + 1;", "operator '+'", "PROBE" },
				{ "x = (c ? BOX : BOX).items.first() + 1;", "operator '+'", "BOX" },
				{ "x = lent() + 1;", "operator '+'", "CAP" },
				{ "x = -lent();", "operator '-'", "CAP" },
				{ "x = (c ? BOX : BOX).inner[2];", "operator '[]'", "BOX" },
				{ "x = lent() == PROBE ? 1 : 0;", "operator '=='", "CAP" },
				{ "if (lent()) { x = 1; }", "conversion 'operator bool'", "CAP" },
				{ "x = `${lent()}`.size();", "method 'to_string'", "CAP" },
				{ "x = `${(c ? PROBE : CAP)}`.size();", "method 'to_string'", "PROBE" },
			};
			for (const row& r : rows) {
				const std::string text = std::string("throw:parallel_for: ") + r.what + " of 'Leaf' writes its object, and captured '" + r.captured + "' is read-only";
				for (const size_t workers : { size_t{1}, size_t{4} }) {
					for (const which on : of_this_pass()) {
						const std::string got = run_on(on, writing_leaf() + "bool c = false; Leaf& lent() { return CAP; }\nparallel_for (auto& x : xs) { " + r.body + " }" + total(), workers);
						check_true(got.rfind(text, 0) == 0, std::string(r.body) + " at " + std::to_string(workers) + ": " + got);
					}
				}
			}
			as_serial(writing_leaf() + "Leaf& same(Leaf& l) { return l; }\nparallel_for (auto& x : xs) { Leaf l; Leaf k; x = same(l) + 1; x += (x > 1 ? k : l) + 1; x += `${same(k)}`.size(); }" + total(), "the body's own");
		});

		test("a_writing_conversion_on_a_captured_object_is_refused", [this]() {
			refused(writing_leaf() + "parallel_for (auto& x : xs) { int k = BOX.inner; x = k; }" + total(), writes("conversion 'operator int'", "BOX", "15:35"), "a declaration");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { int k = 0; k = CAP; x = k; }" + total(), writes("conversion 'operator int'", "CAP", "15:44"), "a store");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = int(CAP); }" + total(), writes("conversion 'operator int'", "CAP", "15:35"), "int(x)");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = cast<int>(CAP); }" + total(), writes("conversion 'operator int'", "CAP", "15:35"), "cast<int>(x)");
			refused(writing_leaf() + "int id(int a) { return a; }\nparallel_for (auto& x : xs) { x = id(CAP); }" + total(), writes("conversion 'operator int'", "CAP", "16:38"),
			        "an argument");
			refused(writing_leaf() + "int give() { return CAP; }\nparallel_for (auto& x : xs) { x = give(); }" + total(), writes("conversion 'operator int'", "CAP", "15:14"),
			        "a return in a function the body calls");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { if (CAP) { x = 1; } }" + total(), writes("conversion 'operator bool'", "CAP", "15:31"), "a condition");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = !CAP ? 1 : 2; }" + total(), writes("conversion 'operator bool'", "CAP", "15:35"), "operator!");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = (CAP && true) ? 1 : 2; }" + total(), writes("conversion 'operator bool'", "CAP", "15:40"), "&&");
		});

		test("a_writing_text_of_a_captured_object_is_refused", [this]() {
			refused(writing_leaf() + R"(parallel_for (auto& x : xs) { string s = "a" + CAP; x = s.size(); })" + total(), writes("method 'to_string'", "CAP", "15:46"),
			        "a string's +");
			refused(writing_leaf() + R"(parallel_for (auto& x : xs) { x = `${CAP}`.size(); })" + total(), writes("method 'to_string'", "CAP", "15:36"), "a template string");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { print(CAP); }" + total(), writes("method 'to_string'", "CAP", "15:40"), "print");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = to_string(CAP).size(); }" + total(), writes("method 'to_string'", "CAP", "15:48"), "to_string");
			refused(writing_leaf() + R"(parallel_for (auto& x : xs) { x = format("{}", CAP).size(); })" + total(), writes("method 'to_string'", "CAP", "15:51"), "format");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = to_string(BOX).size(); }" + total(), writes("method 'to_string'", "BOX", "15:48"),
			        "the text of an object that holds one");
			refused(writing_leaf() + R"(parallel_for (auto& x : xs) { x = BOX.items.join(",").size(); })" + total(), writes("method 'to_string'", "BOX", "15:45"),
			        "join makes the text of each element");
			as_serial(writing_leaf() + R"(parallel_for (auto& x : xs) { array<Leaf> l = [Leaf(), Leaf()]; x = l.join(",").size() + l.join("").size(); })" + total(), "the body's own array joins");
		});

		test("a_search_or_a_key_over_captured_objects_judges_their_comparisons", [this]() {
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = BOX.items.contains(PROBE) ? 1 : 0; }" + total(), writes("operator '=='", "BOX", "15:45"),
			        "contains compares the elements");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { x = BOX.items.index_of(PROBE); }" + total(), writes("operator '=='", "BOX", "15:45"),
			        "index_of compares the elements");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { map<Leaf, int> m; m[CAP] = 1; x = m.size(); }" + total(), writes("operator '<'", "CAP", "15:51"),
			        "a map orders its key");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { map<Leaf, int> m; m[BOX.inner] = 1; x = m.size(); }" + total(), writes("operator '<'", "BOX", "15:55"),
			        "a map orders a key that is a field");
			refused(writing_leaf() + "parallel_for (auto& x : xs) { map<Leaf, int> m; m[BOX.items[0]] = 1; x = m.size(); }" + total(), writes("operator '<'", "BOX", "15:55"),
			        "a map orders a key that is an element");
			// the operator that writes is the one that runs: an array asks ==, a map orders with <, a class's operator[] takes its argument
			const std::string before = R"JAI(class Low { int v = 1; int asked = 0; bool operator==(const Low& o) { return v == o.v; } bool operator<(const Low& o) { asked += 1; return v < o.v; } }
class Mark { int v = 1; bool operator==(const Mark& o) { return v == o.v; } bool operator<(Mark& o) { o.v += 1; return v < o.v; } }
class At { int k = 3; int operator[](const Low& l) { return k + l.v; } }
class S { int n = 0; At at; array<Low> lows = [Low()]; array<Mark> marks = [Mark()]; int find(const Low& l) { return lows.index_of(l); } }
Low LOW; Mark MARK; array<S> ss; ss.resize(24);
parallel_for ()JAI";
			const std::string after = R"JAI( }
to_json(ss[23]) + `${LOW.v} ${LOW.asked} ${MARK.v}`)JAI";
			for (const char* loop : { "S& s : ss) { ", "auto& s : ss) { " }) {
				for (const char* body : { "s.n = s.lows.index_of(LOW);", "s.n = s.lows.contains(LOW) ? 1 : 0;", "s.n = s.marks.index_of(MARK);", "s.n = s.find(LOW);", "s.n = s.at[LOW];",
				                          "At at; s.n = at[LOW];" }) {
					as_serial(before + loop + body + after, std::string(loop) + body);
				}
			}
			const std::string low = "operator '<' of 'Low' writes its object, and captured 'LOW' is read-only (write a local copy, or the element)";
			const std::string mark = "argument passes enclosing state 'MARK' to reference parameter 'o' of 'Mark::operator<', which writes it (captured reads are read-only; pass a copy, or take it as const T& where it is only read)";
			refused_at_mark(before + "S& s : ss) { ", "map<Low, int> m; m[@LOW] = 1; s.n = m.size();", after, low);
			refused_at_mark(before + "S& s : ss) { ", "map<Low, int> m; m[Low()] = 1; s.n = m[@LOW];", after, low);
			refused_at_mark(before + "S& s : ss) { ", "map<Low, int> m; s.n = m.@contains(LOW) ? 1 : 0;", after, low);
			refused_at_mark(before + "S& s : ss) { ", "map<Mark, int> m; m[Mark()] = 1; m[@MARK] = 1; s.n = m.size();", after, mark);
			refused_at_mark(before + "S& s : ss) { ", "map<Mark, int> m; m[Mark()] = 1; s.n = m.contains(@MARK) ? 1 : 0;", after, mark);
		});

		test("a_subscript_under_a_member_is_judged_as_one_alone", [this]() {
			const std::string before = R"JAI(class Cell { int a = 3; array<int> l = [4]; }
class Counting { int n = 0; array<Cell> cells = [Cell(), Cell()]; Cell& operator[](int i) { n += 1; return cells[i]; } }
class Key { int a = 1; int n = 0; bool operator<(const Key& o) { n += 1; return a < o.a; } }
class Hold { Counting one; array<Counting> all = [Counting()]; }
class X { map<Key, Cell> m; Key k; Counting own; int out = 0; }
Key KEY; map<Key, Cell> MAP; MAP[KEY] = Cell(); Counting ONE; array<Counting> ALL = [Counting()]; Hold HOLD;
array<X> xs; xs.resize(24); for (X& x : xs) { x.m[x.k] = Cell(); }
parallel_for (X& x : xs) { )JAI";
			const std::string after = R"JAI( }
`${xs[23].out} ${xs[23].own.n} ${xs[0].own[1].a} ${ONE.n}`)JAI";
			struct row { const char* body; const char* callee; const char* root; };
			const row refusals[] = {
				{ "x.out = @ONE[1].a;", "operator '[]' of 'Counting'", "ONE" }, { "x.out = @ALL[0][1].a;", "operator '[]' of 'Counting'", "ALL" },
				{ "x.out = HOLD.@one[1].a;", "operator '[]' of 'Counting'", "HOLD" }, { "x.out = HOLD.@all[0][1].a;", "operator '[]' of 'Counting'", "HOLD" },
				{ "const int& q = @ONE[1].a; x.out = q;", "operator '[]' of 'Counting'", "ONE" }, { "for (int v : @ONE[1].l) { x.out += v; }", "operator '[]' of 'Counting'", "ONE" },
				{ "x.out = @ONE[1].l.size();", "operator '[]' of 'Counting'", "ONE" },
				{ "x.out = MAP[@KEY].a;", "operator '<' of 'Key'", "KEY" }, { "x.out = @MAP[x.k].a;", "operator '<' of 'Key'", "MAP" },
				{ "x.out = x.m[@KEY].a;", "operator '<' of 'Key'", "KEY" }, { "x.m[@KEY].a = 5;", "operator '<' of 'Key'", "KEY" },
			};
			for (const row& r : refusals) {
				refused_at_mark(before, r.body, after, std::string(r.callee) + " writes its object, and captured '" + r.root + "' is read-only (write a local copy, or the element)");
			}
			for (const char* body : { "x.out = x.own[1].a + x.m[x.k].a;", "x.own[1].a = 5; x.out = x.own[1].a;", "Counting l = ONE; l[0].a = 6; x.out = l[0].a + l[1].a;", "Key k = KEY; x.out = x.m[k].a;" }) {
				as_serial(before + body + after, body);
			}
		});

		test("a_method_on_the_element_a_builtin_hands_back_is_judged_by_its_receiver", [this]() {
			refused(R"JAI(class Leaf { int v = 0; int size() { v += 1; return v; } }
class Box { array<Leaf> items; }
Box BOX; BOX.items.push(Leaf());
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
parallel_for (auto& x : xs) { x = BOX.items.first().size(); }
xs[63])JAI", "parallel_for: method 'size' of 'Leaf' writes its object, and captured 'BOX' is read-only (write a local copy, or the element) at 5:53", "first().size()");
		});

		// what a method's body writes of the object it runs on, by whatever path names the part; one that may return a part of the object
		// or another counts as the part
		test("a_method_writing_a_part_of_a_captured_object_is_refused_however_it_names_it", [this]() {
			const std::string before = R"JAI(class Cell { int n = 1; void grow() { n += 1; } int read() { return n; } }
class Calm { int k = 1; void go() { } int read() { return k; } }
class Wild : Calm { void go() override { k += 1; } }
class Q {
	Cell c; array<Cell> cs = [Cell()]; array<int> xs = [1]; array<array<int>> aa = [[1]]; map<string, array<int>> mm = {"k": [1]}; bool b = true; Calm calm; Wild wild;
	Cell& mine() { return c; }
	Cell& mine_or(bool own, Cell& other) { if (own) { return c; } return other; }
	Cell& same(Cell& t) { return t; }
	Cell& either(Cell& p, Cell& q, bool first) { return first ? p : q; }
	void put(array<int>& t) { t.push(1); }
	int count(array<int>& t) { return t.size(); }
	)JAI";
			const std::string after = R"JAI(
}
Q q; array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
parallel_for (auto& x : xs) { x = q.f(); }
int total = 0; for (auto x : xs) { total += x; } total)JAI";
			static const char* const writes[] = {
				"int f() { mine().grow(); return 0; }",
				"int f() { Cell l; mine_or(true, l).grow(); return 0; }",
				"int f() { cs.back().grow(); return 0; }",
				"int f() { aa.back().push(1); return 0; }",
				"int f() { mm.get(\"k\").push(1); return 0; }",
				"int f() { (b ? xs : aa[0]).push(1); return 0; }",
				"int f() { (b ? wild : calm).go(); return 0; }",
				"int f() { (b ? calm : wild).go(); return 0; }",
				"int f() { put(xs); return 0; }",
				"int f() { for (auto& [k, v] : mm) { v.push(1); } return 0; }",
			};
			for (const char* body : writes) {
				refused(before + body + after, "parallel_for: method 'f' of 'Q' writes its object, and captured 'q' is read-only (write a local copy, or the element) at 15:37", body);
			}
			static const char* const reads[] = {
				"int f() { return mine().read() + cs.back().read() + aa.back().size() + mm.get(\"k\").size(); }",
				"int f() { return (b ? xs : aa[0]).size() + (b ? calm : wild).read() + count(xs); }",
				"int f() { Cell l; l.n = 5; return mine_or(false, l).read() + mine_or(true, l).read(); }",
				"int f() { Cell l; same(l).grow(); return l.n; }",
				"int f() { Cell l; Cell m; either(l, m, true).grow(); either(l, m, false).grow(); return l.n * 10 + m.n; }",
				"int f() { Q own; own.mine().grow(); own.cs.back().grow(); own.aa.back().push(1); own.put(own.xs); return own.c.n + own.cs[0].n + own.count(own.aa[0]) + own.count(own.xs); }",
				"int f() { Cell l = mine(); l.grow(); auto t = aa.back(); t.push(1); return l.n + t.size(); }",
			};
			for (const char* body : reads) { as_serial(before + body + after, body); }
		});

		// A T& to a part of a captured value would write each worker's view of it: refused by whichever path the body names the part. Leak's
		// meet writes its object, Gate's reads it, so a write that runs shows in the objects at the end
		test("a_part_of_a_captured_value_is_captured_by_whatever_path_the_body_names_it", [this]() {
			const std::string before = R"JAI(class Gate { int open = 1; int meet(int x) { return x + open; } int look() { return open; } }
class Leak : Gate { int meet(int x) override { open += 1; return x + open; } }
class Yard {
	array<Gate> gates = [Gate()]; Gate door; map<string, Gate> named = {"k": Gate()}; int o = 0;
	Gate& front() { return door; }
	array<Gate>& all() { return gates; }
	Gate& lent() { return HOLD; }
	Gate& either(bool own) { return own ? door : HOLD; }
	Gate back() { return door; }
	Gate get(string k, Gate g) { return door; }
}
Gate HOLD = Leak(); bool c = false; var none = null;
array<Gate> A = [Gate(), Gate()]; array<Gate> B = [Leak(), Leak()]; array<array<Gate>> AA = [A, B]; map<string, array<Gate>> MA = {"k": B};
Yard Y; Yard Z; Z.gates = [Leak()]; Z.door = Leak(); Z.named = {"k": Leak()};
Gate& held() { return HOLD; }
array<Gate>& kept() { return B; }
Gate& hand(Gate& g) { return g; }
Gate& again(int n) { if (n > 0) { return again(n - 1); } return HOLD; }
int by_ref(Gate& g, int x) { return g.meet(x); }
int by_const(const Gate& g, int x) { return g.look() + x; }
int by_value(Gate g, int x) { return g.meet(x); }
int each(array<Gate>& gs, int x) { for (auto& g : gs) { x = g.meet(x); } return x; }
void grow(array<Gate>& gs) { gs.push(Gate()); }
int twice(Yard& y, int x) { return by_ref(y.front(), by_ref(y.gates.back(), x)); }
array<Yard> es; for (int i = 0; i < 64; ++i) { Yard y; y.o = i; if (i % 3 == 0) { y.door = Leak(); y.gates = [Leak()]; } es.push(y); }
parallel_for (auto& e : es) { )JAI";
			const std::string after = R"JAI( }
string r = ""; for (const auto& e : es) { r += `${e.o} ${e.door.open} ${e.gates[0].open} ${e.gates.size()} ${e.named["k"].open},`; }
for (const auto& y : [Y, Z]) { r += `|${y.door.open} ${y.gates[0].open} ${y.gates.size()} ${y.named["k"].open}`; }
for (const auto& a : [A, B, AA[0], AA[1], MA["k"]]) { r += "|"; for (const auto& g : a) { r += `${g.open} `; } }
r + `|${HOLD.open}`)JAI";
			struct row { const char* body; const char* text; };
			static const row writes[] = {
				{ "for (auto& g : (c ? A : B)) { e.o = g.meet(e.o); }", "cannot iterate captured state 'A' by reference" },
				{ "for (auto& g : (c ? Y : Z).gates) { e.o = g.meet(e.o); }", "cannot iterate captured state 'Y' by reference" },
				{ "for (auto& g : AA.back()) { e.o = g.meet(e.o); }", "cannot iterate captured state 'AA' by reference" },
				{ "for (auto& g : MA.get(\"k\")) { e.o = g.meet(e.o); }", "cannot iterate captured state 'MA' by reference" },
				{ "for (auto& g : MA.get(\"k\", e.gates)) { e.o = g.meet(e.o); }", "cannot iterate captured state 'MA' by reference" },
				{ "for (auto& g : Z.all()) { e.o = g.meet(e.o); }", "cannot iterate captured state 'Z' by reference" },
				{ "for (auto& g : kept()) { e.o = g.meet(e.o); }", "cannot iterate captured state 'B' by reference" },
				{ "for (auto& g : (none ?? B)) { e.o = g.meet(e.o); }", "cannot iterate captured state 'B' by reference" },
				{ "for (auto& [k, g] : (c ? Y : Z).named) { e.o = g.meet(e.o); }", "cannot iterate captured state 'Y' by reference" },
				{ "e.o = by_ref(B.back(), e.o);", "argument passes enclosing state 'B' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref((c ? A : B).back(), e.o);", "argument passes enclosing state 'A' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref((c ? e.gates : B).first(), e.o);", "argument passes enclosing state 'B' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(Z.named.get(\"k\", e.door), e.o);", "argument passes enclosing state 'Z' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(e.named.get(\"z\", HOLD), e.o);", "argument passes enclosing state 'HOLD' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(Z.front(), e.o);", "argument passes enclosing state 'Z' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(held(), e.o);", "argument passes enclosing state 'HOLD' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(again(3), e.o);", "argument passes enclosing state 'HOLD' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(e.lent(), e.o);", "argument passes enclosing state 'HOLD' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(e.either(false), e.o);", "argument passes enclosing state 'HOLD' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = by_ref(hand(Z.door), e.o);", "argument passes enclosing state 'Z' to reference parameter 'g' of 'by_ref'" },
				{ "e.o = each((c ? A : AA.back()), e.o);", "argument passes enclosing state 'A' to reference parameter 'gs' of 'each'" },
				{ "e.o = each(Z.all(), e.o);", "argument passes enclosing state 'Z' to reference parameter 'gs' of 'each'" },
				{ "grow(AA.back());", "argument passes enclosing state 'AA' to reference parameter 'gs' of 'grow'" },
				{ "e.o = (c ? A : B).back().meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'B' is read-only" },
				{ "e.o = (c ? Y : Z).gates.back().meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'Z' is read-only" },
				{ "e.o = Z.named.get(\"k\", e.door).meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'Z' is read-only" },
				{ "e.o = Y.named.get(\"z\", HOLD).meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'HOLD' is read-only" },
				{ "MA.get(\"k\", e.gates).push(Gate());", "method 'push' may mutate captured state 'MA'" },
				{ "e.o = Z.front().meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'Z' is read-only" },
				{ "e.o = Z.all().back().meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'Z' is read-only" },
				{ "e.o = held().meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'HOLD' is read-only" },
				{ "e.o = e.lent().meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'HOLD' is read-only" },
				{ "e.o = (none ?? Z).door.meet(e.o);", "method 'meet' of 'Leak' writes its object, and captured 'Z' is read-only" },
				{ "kept().push(Gate());", "method 'push' may mutate captured state 'B'" },
				{ "Z.all().push(Gate());", "method 'push' may mutate captured state 'Z'" },
			};
			for (const row& w : writes) {
				for (const size_t workers : { size_t{1}, size_t{4} }) {
					for (const which on : of_this_pass()) {
						const std::string got = run_on(on, before + w.body + after, workers);
						check_true(got.rfind(std::string("throw:parallel_for: ") + w.text, 0) == 0, std::string(w.body) + " at " + std::to_string(workers) + ": " + got);
					}
				}
			}
			// reads, copies and what the element or the body itself holds
			static const char* const accepted[] = {
				"for (auto g : (c ? A : B)) { e.o = g.meet(e.o); }",
				"for (const auto& g : (c ? A : B)) { e.o += g.look(); }",
				"e.o = by_const((c ? A : B).back(), e.o) + by_const(Z.front(), 0) + by_const(held(), 0);",
				"e.o = by_value((c ? A : B).back(), e.o) + by_value(Z.front(), 0);",
				"Gate g = (c ? A : B).back(); e.o = g.meet(e.o);",
				"e.o += (c ? A : B).back().look() + Z.front().look() + held().look() + e.lent().look() + (none ?? Z).door.look();",
				"e.o += Z.named.get(\"k\", HOLD).look() + MA.get(\"z\", B).size() + Y.named.get(\"k\", e.door).meet(0) + e.named.get(\"k\", A[0]).meet(0);",
				"Gate g = Z.named.get(\"k\", HOLD); e.o = g.meet(e.o) + e.named.get(\"z\", e.door).meet(0) + by_ref(e.named.get(\"k\", e.door), 0);",
				"e.o = Z.back().meet(e.o) + Z.get(\"k\", HOLD).meet(0);",
				"e.o = (c ? Y : Y).gates.back().meet(e.o) + A.back().meet(0) + Y.front().meet(0);",
				"for (auto& g : e.all()) { e.o = g.meet(e.o); }",
				"for (auto& g : (c ? e.gates : e.gates)) { e.o = g.meet(e.o); }",
				"e.o = by_ref(e.front(), e.o); e.o = by_ref(e.gates.back(), e.o); e.o = by_ref(hand(e.door), e.o);",
				"e.o = each(e.all(), e.o); grow(e.all()); grow((c ? e.gates : e.gates));",
				"e.all().push(Gate()); e.o = e.front().meet(e.o) + e.all().back().meet(0);",
				"e.o = twice(e, e.o);",
				"array<Gate> own = [Leak()]; Gate l = Leak(); for (auto& g : (c ? own : own)) { e.o = g.meet(e.o); } e.o = by_ref(hand(l), by_ref(own.back(), e.o)); grow(own); e.o += own.size() + l.open;",
			};
			for (const char* body : accepted) { as_serial(before + body + after, body); }
		});

		test("a_writing_operator_is_refused_wherever_the_body_reaches_the_captured_object", [this]() {
			const std::string leaf = R"JAI(class Leaf { int v = 0; int operator+(int x) { v += 1; return v + x; } }
class Box { Leaf inner; array<Leaf> items; int peek() { return inner + 1; } }
Box BOX; BOX.items.push(Leaf()); Leaf CAP;
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
)JAI";
			const std::string leaf_text = "parallel_for: operator '+' of 'Leaf' writes its object, and captured ";
			refused(leaf + "parallel_for (auto& x : xs) { x = BOX.peek(); }" + total(),
			        "parallel_for: method 'peek' of 'Box' writes its object, and captured 'BOX' is read-only (write a local copy, or the element) at 5:39",
			        "a method whose operator writes a field");
			refused_at_load(leaf + "parallel_for (auto& x : xs) { const Leaf& r = CAP; x = r + 1; }" + total(),
			                "5:58: error: cannot call 'operator+' on 'r': 'r' is const and 'operator+' writes its receiver (line 1)", "a const reference");
			refused_at_load(leaf + "parallel_for (auto& x : xs) { for (const auto& it : BOX.items) { x += it + 1; } }" + total(),
			                "error: cannot call 'operator+' on 'it': 'it' is const and 'operator+' writes its receiver (line 1)", "a const reference loop");
			refused_at_load(leaf + "int g(const Leaf& m) { return m + 1; }\nint f(const Leaf& l) { return g(l); }\nparallel_for (auto& x : xs) { x = f(BOX.inner); }" + total(),
			                "error: cannot call 'operator+' on 'm': 'm' is const and 'operator+' writes its receiver (line 1)", "a const reference parameter handed on");
			refused_at_load(leaf + "int f(const Box& b) { return b.peek(); }\nparallel_for (auto& x : xs) { x = f(BOX); }" + total(),
			                "error: cannot call 'peek' on 'b': 'b' is const and 'peek' writes its receiver (line 2)", "a method through a const reference parameter");
			refused(leaf + "int g() { return CAP + 1; }\nparallel_for (auto& x : xs) { x = g(); }" + total(), leaf_text + "'CAP' is read-only (write a local copy, or the element) at 5:22",
			        "a function the body calls");
			refused(leaf + "class E { int n = 0; void go() { n = CAP + 1; } }\narray<E> es; for (int i = 0; i < 64; ++i) { es.push(E()); }\nparallel_for (auto& e : es) { e.go(); }" + total(),
			        leaf_text + "'CAP' is read-only (write a local copy, or the element) at 5:42", "an element's method");
			refused(leaf + "int f(int v) { return CAP + v; }\nxs = parallel_transform(xs, f);" + total(),
			        "parallel_transform: operator '+' of 'Leaf' writes its object, and captured 'CAP' is read-only (write a local copy, or the element) at 5:27", "parallel_transform");
			refused(leaf + "int st(int a, int v) { return a + (CAP + v); }\nint add(int a, int b) { return a + b; }\nxs[0] = parallel_reduce(xs, 0, st, add);" + total(),
			        "parallel_reduce: operator '+' of 'Leaf' writes its object, and captured 'CAP' is read-only (write a local copy, or the element) at 5:40", "parallel_reduce");
			// the body's own objects, and a by-value copy of a captured one, are the body's to write
			as_serial(leaf + "parallel_for (auto& x : xs) { Leaf mine; x = mine + 1; }" + total(), "an object the body makes");
			as_serial(leaf + "int f(Leaf l) { return l + 1; }\nparallel_for (auto& x : xs) { x = f(BOX.inner); }" + total(), "a by-value parameter's copy");
		});

		test("an_operator_that_only_reads_or_never_runs_on_the_captured_object_is_admitted", [this]() {
			as_serial(R"JAI(class Vec {
	int v = 2;
	int operator+(int x) { return v + x; }
	bool operator==(const Vec& o) { return v == o.v; }
	bool operator<(const Vec& o) { return v < o.v; }
	operator int() { return v; }
	operator bool() { return v > 1; }
	string to_string() { return "V" + ::to_string(v); }
	int operator[](int i) { return v * i; }
}
class Box { Vec inner; array<Vec> items; int peek() { return inner + 1; } }
Box BOX; BOX.items.push(Vec()); Vec CAP; Vec PROBE;
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
parallel_for (auto& x : xs) {
	int k = CAP;
	string s = "a" + CAP;
	x = (CAP + 1) + k + s.size() + (CAP == PROBE ? 1 : 0) + (CAP ? 1 : 0) + CAP[2] + (BOX.items.contains(PROBE) ? 1 : 0) + BOX.items.index_of(PROBE) +
	    to_string(BOX).size() + BOX.items.join(",").size() + BOX.peek() + (BOX.inner < PROBE ? 1 : 0);
}
int total = 0; for (auto x : xs) { total += x; } total)JAI", "read-only operators, conversions and text");
			// Leaf's writing operators never run on the captured object here: no operator+ takes a string, the right operand of == answers
			// only through a <=> Leaf does not declare, and an array's search compares with == alone
			const std::string leaf = R"JAI(class Leaf { int v = 0; int operator+(int x) { v += 1; return v + x; } string to_string() { return "L"; } bool operator==(const Leaf& o) { v += 1; return false; } }
class Ordered { int v = 0; bool operator==(const Ordered& o) { return v == o.v; } bool operator<(const Ordered& o) { v += 1; return true; } }
class Box { array<Ordered> items; }
Box BOX; BOX.items.push(Ordered()); Leaf CAP; Ordered PROBE;
array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(0); }
)JAI";
			as_serial(leaf + R"(parallel_for (auto& x : xs) { string s = CAP + "a"; x = s.size(); })" + total(), "a string beside a class's operator+");
			as_serial(leaf + "parallel_for (auto& x : xs) { Leaf l; x = l == CAP ? 1 : 0; }" + total(), "the right operand of ==");
			as_serial(leaf + "parallel_for (auto& x : xs) { array<Leaf> l = [Leaf()]; x = l.contains(CAP) ? 1 : 0; }" + total(), "the probe of an array's search");
			as_serial(leaf + "parallel_for (auto& x : xs) { x = BOX.items.contains(PROBE) ? 1 : 0; }" + total(), "an array's search beside a writing operator<");
		});

		// a method of a captured object that hands a part of it to a call is judged by what the call does with that argument: one taken by
		// value, by const T& or by a T& the callee only reads is a read, whatever the callee writes of its own object or of the element
		test("a_part_a_method_of_a_captured_object_hands_to_a_call_is_written_only_when_the_call_writes_it", [this]() {
			const std::string before = R"JAI(class Color {
	float r = 0.0; float g = 0.0;
	Color() { } Color(float v) : r(v) { } Color(float a, float b) : r(a), g(b) { }
	void add(float v) { r += v; }
	Color plus(const Color& o) { return Color(r + o.r, g + o.g); }
	void eat(float& v) { v += 1.0; r = v; }
	void peek(float& v) { r = v; }
}
class Bright : Color { Bright(float v) : Color(v) { } }
class Plain { float a = 0.0; float b = 0.0; }
class Taker { float t = 0.0; Taker(float& v) { v += 1.0; t = v; } }
class Peeker { float t = 0.0; Peeker(float& v) : t(v) { } }
class Under : Taker { Under(float& v) : Taker(v) { } }
class Strip {
	float light = 0.0; Color c; array<float> xs = [0.0]; string s;
	void put(float v) { light = v; }
	void set(const Color& k) { c = k; }
	void copy(Color k) { k.r += 1.0; c = k; }
	void look(Color& k) { light = k.r; }
	void drain(Color& k) { k.r += 1.0; light = k.r; }
	void grab(float& v) { v += 1.0; light = v; }
	void maybe(float& v) { light = v; }
}
class Loud : Strip { void maybe(float& v) override { v += 1.0; light = v; } }
void fill(Strip& s, float v) { s.light = v; }
void fill(Strip& s, const Color& k) { s.c = k; }
void bump(Strip& s, float& v) { v += 1.0; s.light = v; }
void bump_down(Strip& s, float& v) { bump(s, v); }
Color& same(Color& k) { return k; }
namespace fx { void fill(Strip& s, float v) { s.light = v; } void bump(Strip& s, float& v) { v += 1.0; s.light = v; } }
array<Color> PALETTE = [Color(1.0), Color(2.0)];
class City {
	float glow = 0.5; Color tint = Color(0.25); array<float> xs = [1.0, 2.0]; array<Color> cs = [Color(1.0), Color(3.0)]; string name = "city"; int n = 3;
	Color made() { return Color(glow); }
	void one_down(float& v) { two_down(v); }
	void two_down(float& v) { v += 1.0; }
	void f(Strip& s) { )JAI";
			const std::string after = R"JAI( }
}
City city; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { city.f(s); }
to_json(strips[23]) + to_json(city))JAI";
			static const char* const reads[] = {
				"s.c = Color(glow); s.light = made().r;",
				"s.c = Color(glow, tint.r); s.xs[0] = Color(tint).r;",
				"Color c(glow); Color d{glow}; auto e = make_shared<Color>(glow); s.light = c.r + d.r + e.r;",
				"Plain p = Plain{glow, xs[1]}; s.light = p.b + Bright(glow).r + Peeker(glow).t;",
				"Color c; c.add(glow); c.peek(tint.r); s.c = c;",
				"auto c = Color(1.0); c.add(glow); var d = Color(2.0); d.add(xs[1]); auto e = make_shared<Color>(1.0); e.add(glow); s.light = c.r + d.r + e.r;",
				"s.c = Color(1.0).plus(tint).plus(cs[1]);",
				"s.put(glow); s.c.add(xs[1]);",
				"s.set(tint); s.set(cs[1]);",
				"s.copy(tint); s.look(cs[1]);",
				"s.put(n > 2 ? glow : tint.r);",
				"for (Color& c : cs) { s.set(c); } for (const Color& c : cs) { s.c.add(c.r); }",
				"fill(s, glow); fill(s, tint); ::fill(s, xs[1]);",
				"fx::fill(s, glow);",
				"s.xs.push(glow); s.xs.insert(0, tint.r); s.s.append(name);",
				"s.c = PALETTE[1].plus(tint);",
				"float v = glow; s.grab(v); bump(s, v); one_down(v); s.c.r = v;",
				"s.c = same(s.c).plus(tint); City own; own.one_down(own.glow); s.light = own.glow;",
			};
			for (const char* body : reads) { as_serial(before + body + after, body); }
			static const char* const writes[] = {
				"s.grab(glow);",
				"s.grab(tint.r);",
				"s.grab(xs[1]);",
				"s.grab(n > 2 ? glow : tint.r);",
				"s.drain(tint);",
				"s.drain(cs[1]);",
				"for (Color& c : cs) { s.drain(c); }",
				"s.maybe(glow);",
				"s.c.eat(glow);",
				"Color c; c.eat(glow);",
				"auto c = Color(1.0); c.eat(glow);",
				"var c = Color(1.0); c.eat(glow);",
				"auto c = make_shared<Color>(1.0); c.eat(glow);",
				"Color(1.0).eat(glow);",
				"bump(s, glow);",
				"bump_down(s, glow);",
				"::bump(s, glow);",
				"fx::bump(s, glow);",
				"s.light = Taker(glow).t;",
				"Taker t(glow);",
				"auto t = make_shared<Taker>(glow);",
				"s.light = Under(glow).t;",
				"one_down(glow);",
				"one_down(xs[1]);",
			};
			for (const char* body : writes) {
				refused(before + body + after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 40:41", body);
			}
		});

		// T(T& from) may write what it copies, and a conversion operator the object it converts
		test("a_part_a_captured_objects_method_hands_on_by_value_is_written_when_its_copy_or_its_conversion_writes_it", [this]() {
			const std::string before = R"JAI(class Odd { int n = 1; Odd() { } Odd(Odd& from) { from.n += 1; n = from.n; } }
class Even { int n = 1; Even() { } Even(const Even& from) { n = from.n + 1; } }
class Strip { int light = 0; void odd(Odd o) { light = o.n; } void even(Even e) { light = e.n; } }
void odd(Strip& s, Odd o) { s.light = o.n; }
class City { Odd o; Even e; void f(Strip& s) { )JAI";
			const std::string after = R"JAI( } }
City city; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { city.f(s); }
strips[23].light)JAI";
			for (const char* body : { "s.odd(o);", "odd(s, o);", "s.light = Odd(o).n;", "Odd c = o; s.light = c.n;" }) {
				refused(before + body + after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 7:41", body);
			}
			const std::string converting = R"JAI(class Leaf { int n = 1; operator float() { n += 1; return n * 1.0; } operator int() { return n; } }
class Strip { float light = 0.0; int count = 0; Strip() { } Strip(float v) : light(v) { } void put(float v) { light = v; } void tally(int k) { count = k; } }
void fill(Strip& s, float v) { s.light = v; }
void tally(Strip& s, int k) { s.count = k; }
class City { Leaf leaf; void f(Strip& s) { )JAI";
			for (const char* body : { "s.put(leaf);", "fill(s, leaf);", "s.light = Strip(leaf).light;", "s.light = leaf;", "float v = 0.0; v = leaf; s.light = v;" }) {
				refused(converting + body + after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 7:41", body);
			}
			as_serial(converting + "s.tally(leaf); tally(s, leaf); s.count = leaf; s.light = s.count * 1.0;" + after, "a conversion that only reads");
			as_serial(R"JAI(class Even { int n = 1; Even() { } Even(const Even& from) { n = from.n + 1; } }
class Strip { int light = 0; void even(Even e) { light = e.n; } }
class City { Even e; void f(Strip& s) { s.even(e); Even c = e; s.light += c.n + Even(e).n; } }
City city; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { city.f(s); }
strips[23].light)JAI", "T(const T&)");
		});

		// an operator's other operand and a construction's argument are arguments: a T& parameter that writes a part of a captured value
		// is refused as a call's is, one that only reads it takes it
		test("a_captured_part_an_operator_or_a_constructor_takes_by_reference_is_refused_where_it_writes_it", [this]() {
			const std::string before = R"JAI(class Fine { int n = 1; Fine() { } Fine(Fine& from) { n = from.n; } }
class Tag { int n = 1; string to_string() { n += 1; return "f"; } }
class Quiet { int n = 1; string to_string() { return "q" + ::to_string(n); } }
class Num {
	int v = 1; Num() { } Num(int k) : v(k) { }
	Num operator+(Num& o) { o.v += 1; return Num(v + o.v); }
	Num operator+(const Tag& t) { return Num(v + t.n); }
	Num operator-(Num& o) { return Num(v - o.v); }
	Num operator|(Num& o) { return deep(o); }
	Num deep(Num& o) { o.v += 1; return Num(o.v); }
	bool operator==(Num& o) { o.v += 1; return v == o.v; }
	bool operator<(Num& o) { o.v += 1; return v < o.v; }
	void operator*=(Num& o) { o.v += 1; v *= o.v; }
	void operator/=(Num& o) { v -= o.v; }
	int operator[](Num& o) { o.v += 1; return o.v; }
	void operator=(Fine& f) { f.n += 1; v = f.n; }
}
class Sub : Num { } class W { int k = 0; W() { } W(Fine& f) { f.n += 1; k = f.n; } }
class V { int k = 0; V() { } V(Fine& f) { k = f.n; } }
class Under : W { Under(Fine& f) : W(f) { } }
class Again { int k = 0; Again(Fine& f, int j) { f.n += j; k = f.n; } Again(Fine& f) : this(f, 1) { } }
class Strip { int n = 0; Num c; Num other; W w; V v; string tag = "t"; array<Num> nums = [Num(7)]; }
void take(Strip& s, W w) { s.n = w.k; }
void see(Strip& s, V v) { s.n = v.k; }
)JAI";
			const std::string captured = R"JAI(class Box { Num num; array<Num> nums = [Num()]; Fine fine; }
Num CAP; Fine FINE; array<Fine> FINES = [Fine(), Fine()]; map<string, Num> NAMED = {"a": Num()}; Box BOX; Tag TAG; Quiet QUIET; Sub SUB;
void mix(Strip& s) { s.c = s.c + CAP; }
array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { )JAI";
			const std::string after = R"JAI( }
to_json(strips[23]) + to_json(BOX) + to_json(FINES) + to_json(NAMED) + `${CAP.v} ${FINE.n} ${TAG.n} ${QUIET.n}`)JAI";
			const auto writes = [](const std::string& root, const std::string& parameter, const std::string& callee) {
				return "argument passes enclosing state '" + root + "' to reference parameter '" + parameter + "' of '" + callee +
				       "', which writes it (captured reads are read-only; pass a copy, or take it as const T& where it is only read)";
			};
			struct row { const char* body; const char* root; const char* parameter; const char* callee; };
			static const row refusals[] = {
				{ "s.c = s.c + @CAP;", "CAP", "o", "Num::operator+" },
				{ "s.c = s.c + BOX.@num;", "BOX", "o", "Num::operator+" },
				{ "s.c = s.c + @SUB;", "SUB", "o", "Num::operator+" },
				{ "s.c = s.c + BOX.@nums[0];", "BOX", "o", "Num::operator+" },
				{ "s.c = s.c + @NAMED[\"a\"];", "NAMED", "o", "Num::operator+" },
				{ "s.c = s.c | @CAP;", "CAP", "o", "Num::operator|" },
				{ "s.c += @CAP;", "CAP", "o", "Num::operator+" },
				{ "s.c *= @CAP;", "CAP", "o", "Num::operator*=" },
				{ "s.n = s.c == @CAP ? 1 : 0;", "CAP", "o", "Num::operator==" },
				{ "s.n = s.c != @CAP ? 1 : 0;", "CAP", "o", "Num::operator==" },
				{ "s.n = s.c < @CAP ? 1 : 0;", "CAP", "o", "Num::operator<" },
				{ "s.n = s.c[@CAP];", "CAP", "o", "Num::operator[]" },
				{ "s.n = s.nums.index_of(@CAP);", "CAP", "o", "Num::operator==" },
				{ "s.n = s.nums.contains(BOX.@num) ? 1 : 0;", "BOX", "o", "Num::operator==" },
				{ "s.c = @FINE;", "FINE", "f", "Num::operator=" },
				{ "W w(@FINE); s.n = w.k;", "FINE", "f", "W" },
				{ "s.n = W(@FINES[1]).k;", "FINES", "f", "W" },
				{ "auto w = make_shared<W>(@FINE); s.n = w.k;", "FINE", "f", "W" },
				{ "s.n = Under(BOX.@fine).k;", "BOX", "f", "Under" },
				{ "s.n = Again(@FINE).k;", "FINE", "f", "Again" },
				{ "s.w = @FINE;", "FINE", "f", "W" },
				{ "take(s, @FINE);", "FINE", "f", "W" },
				{ "s.w = cast<W>(@FINE);", "FINE", "f", "W" },
			};
			for (const row& r : refusals) { refused_at_mark(before + captured, r.body, after, writes(r.root, r.parameter, r.callee)); }
			refused(before + captured + "mix(s);" + after, "parallel_for: " + writes("CAP", "o", "Num::operator+") + " at 27:34", "in a function the body calls");
			refused_at_mark(before + captured, "s.tag @+= TAG;", after, "method 'to_string' of 'Tag' writes its object, and captured 'TAG' is read-only (write a local copy, or the element)");
			static const char* const reads[] = {
				"s.c = s.c - CAP; s.c = s.c - BOX.num; s.c = s.c - BOX.nums[0]; s.c = s.c - NAMED[\"a\"]; s.c -= CAP;",
				"s.c /= CAP;",
				"V v(FINE); s.n = v.k + V(BOX.fine).k; s.v = FINE; see(s, FINES[1]); s.v = cast<V>(FINE);",
				"W w = FINE; s.n = w.k;",   // a declaration converts a copy
				"Num mine(3); s.c = s.c + mine; s.n = mine.v;",
				"s.c = s.c + s.other; s.c *= s.other; s.n = s.c == s.other ? 1 : 0;",
				"Num mine; s.c = mine + s.c; Fine own; s.w = own; s.n = own.n;",
				"s.tag += QUIET; s.tag = s.tag + QUIET; s.tag += \"x\" + QUIET;",
				"s.c = s.c + TAG; s.c += TAG;",   // Num's operator takes it: no text is joined
				"Fine f = FINE; s.n = f.n; s.n += Fine(BOX.fine).n;",
				"s.n = CAP.v + BOX.nums.size() + FINES[1].n;",
			};
			for (const char* body : reads) { as_serial(before + captured + body + after, body); }

			// the same uses in a method of a captured object write that object
			const std::string method = before + R"JAI(class City { Num num; array<Num> nums = [Num()]; Fine fine; Tag tag; Quiet quiet; Sub sub; array<Num> subs = [Sub()]; void f(Strip& s) { )JAI";
			const std::string method_after = R"JAI( } }
City city; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { city.f(s); }
to_json(strips[23]) + to_json(city))JAI";
			for (const char* body : { "s.c = s.c + num;", "s.c = s.c + nums[0];", "s.c = s.c + sub;", "s.c = s.c + subs[0];", "s.n = s.nums.index_of(sub);", "s.c = s.c | this.num;", "s.c += num;", "s.c *= num;", "s.n = s.c == num ? 1 : 0;", "s.n = s.c[num];",
			                          "s.n = s.nums.index_of(num);", "s.c = fine;", "s.n = Under(fine).k;", "s.w = fine;", "take(s, fine);", "s.w = cast<W>(fine);", "s.tag += tag;" }) {
				refused(method + body + method_after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 27:41", body);
			}
			for (const char* body : { "s.c = s.c - num; s.c -= nums[0]; s.c /= num;", "s.n = V(fine).k; s.v = fine; see(s, fine);", "s.tag += quiet; s.c = s.c + tag; s.c += tag;",
			                          "Num mine; s.c = s.c + mine; s.c = num - mine;", "Fine f = fine; s.n = f.n; W w = fine; s.n += w.k;" }) {
				as_serial(method + body + method_after, body);
			}
		});

		// T(T& from) may write what it copies: a copy the body makes of a captured part is refused then, and only then
		test("a_copy_of_a_captured_part_is_refused_where_the_copy_constructor_writes_it", [this]() {
			const std::string before = R"JAI(class Odd { int n = 1; Odd() { } Odd(Odd& from) { from.n += 1; n = from.n; } }
class Fine { int n = 1; Fine() { } Fine(Fine& from) { n = from.n; } }
class Holds { Odd odd; int k = 0; }
class Kid : Odd { }
class R { int k = 0; R() { } R(const Odd& o) { k = o.n; } R(int i) { k = i; } R(array<Odd> os) { k = os.size(); } }
class X { int k = 0; X() { } X(Odd o) { k = o.n; } }
class Strip { int n = 0; Odd odd; Holds holds; array<Odd> list = [Odd()]; map<string, Odd> named; R r; X x; void set(const Odd& o) { odd = o; } }
Odd ODD; array<Odd> ODDS = [Odd(), Odd()]; map<string, Odd> MAP = {"a": Odd()}; Holds HOLDS; Kid KID; Fine FINE;
int by_value(Odd o) { return o.n; } int by_const(const Odd& o) { return o.n; } int by_default(Odd o = ODD) { return o.n; } int any(var v) { return 1; }
int copies(const Odd& o) { Odd c = o; return c.n; } int copies_below(const Odd& o) { return copies(o); } int takes_r(R r) { return r.k; } int takes_x(X x) { return x.k; } int count_of(array<Odd> os) { return os.size(); }
array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { )JAI";
			const std::string after = R"JAI( }
to_json(strips[23]) + to_json(ODDS) + to_json(MAP) + to_json(HOLDS) + `${ODD.n} ${KID.n} ${FINE.n}`)JAI";
			const auto writes = [](const std::string& root) {
				return "the copy constructor of 'Odd' writes what it copies, and captured '" + root + "' is read-only (name it by const Odd&, which copies nothing)";
			};
			struct row { const char* body; const char* root; };
			static const row refusals[] = {
				{ "s.n = by_value(@ODD);", "ODD" },
				{ "s.n = by_value(@ODDS[1]);", "ODDS" },
				{ "s.n = by_value(HOLDS.@odd);", "HOLDS" },
				{ "s.n = any(@ODD);", "ODD" },
				{ "Odd c = @ODD; s.n = c.n;", "ODD" },
				{ "auto c = @ODD; s.n = c.n;", "ODD" },
				{ "var c = @ODD; s.n = c.n;", "ODD" },
				{ "Holds h = @HOLDS; s.n = h.k;", "HOLDS" },
				{ "array<Odd> own = @ODDS; s.n = own[0].n;", "ODDS" },
				{ "s.list.push(@ODD);", "ODD" },
				{ "s.list.insert(0, @ODD);", "ODD" },
				{ "s.list.resize(4, @ODD);", "ODD" },
				{ "s.list = @ODDS;", "ODDS" },
				{ "s.list = [@ODD];", "ODD" },
				{ "s.named[\"a\"] = @ODD;", "ODD" },
				{ "map<string, var> m = {\"a\": @ODD}; s.n = m.size();", "ODD" },
				{ "for (Odd o : @ODDS) { s.n += o.n; }", "ODDS" },
				{ "for (auto [k, o] : @MAP) { s.n += o.n; }", "MAP" },
				{ "s.n = cast<Odd>(@ODD).n;", "ODD" },
				{ "X x(@ODD); s.n = x.k;", "ODD" },
				{ "s.x = @ODD;", "ODD" },
				{ "s.n = takes_x(@ODD);", "ODD" },
				{ "s.n = cast<X>(@ODD).k;", "ODD" },
				{ "s.n = by_value(@KID);", "KID" },
				{ "s.n = takes_x(@KID);", "KID" },
				{ "s.n = count_of(@ODDS);", "ODDS" },
				{ "s.n = takes_r(@ODDS);", "ODDS" },
				{ "R r = @ODD; s.n = r.k;", "ODD" },   // a declaration converts a copy
			};
			for (const row& r : refusals) { refused_at_mark(before, r.body, after, writes(r.root)); }
			const auto starts = [this](const std::string& script, const std::string& text, const std::string& what) {
				for (const size_t workers : { size_t{1}, size_t{4} }) {
					for (const which on : of_this_pass()) {
						const std::string got = run_on(on, script, workers);
						check_true(got.rfind("throw:parallel_for: " + text, 0) == 0, what + " at " + std::to_string(workers) + ": " + got);
					}
				}
			};
			for (const char* body : { "s.n = copies(ODD);", "s.n = copies_below(ODD);", "s.n = by_default();", "const Odd& o = ODD; Odd c = o; s.n = c.n;" }) {
				starts(before + body + after, writes("ODD"), body);
			}
			starts(before + "Odd c(ODD); s.n = c.n;" + after, "argument passes enclosing state 'ODD' to reference parameter 'from' of 'Odd', which writes it", "a construction from it");
			starts(before + "auto c = make_shared<Odd>(ODD); s.n = c.n;" + after, "argument passes enclosing state 'ODD' to reference parameter 'from' of 'Odd', which writes it", "a handle to a copy of it");
			static const char* const reads[] = {
				"const Odd& o = ODD; s.n = o.n + by_const(ODDS[1]) + by_const(HOLDS.odd);",
				"for (const Odd& o : ODDS) { s.n += o.n; } for (const auto& [k, o] : MAP) { s.n += o.n; }",
				"s.odd = ODD; s.list[0] = ODDS[1]; s.set(ODD); s.odd = s.n > 1 ? ODD : ODDS[0];",   // an instance takes another field by field
				"s.list.fill(ODD);",
				"s.r = ODD; s.n = takes_r(ODD); s.r = cast<R>(ODD);",   // converted from the object itself
				"s.r = KID; s.n = takes_r(KID) + takes_r(ODDS[1]) + takes_r(HOLDS.odd); s.r = cast<R>(MAP[\"a\"]);",
				"s.n = ODD.n + ODDS[1].n + ODDS.size() + MAP[\"a\"].n + (s.n > 1 ? ODD : ODDS[0]).n;",
				"Odd mine; Odd c = mine; s.n = c.n + mine.n + by_value(mine); s.list.push(mine);",
				"Odd c = s.odd; s.n = c.n; s.list.push(s.odd); for (Odd o : s.list) { s.n += o.n; } s.named[\"b\"] = s.odd;",
				"Fine f = FINE; s.n = f.n; array<Fine> fs = [FINE]; s.n += fs[0].n;",
			};
			for (const char* body : reads) { as_serial(before + body + after, body); }
			// a captured object's method copying what only reads its source, where another class it holds writes it
			const std::string method = R"JAI(class Odd { int n = 1; Odd() { } Odd(Odd& from) { from.n += 1; n = from.n; } }
class Fine { int n = 1; Fine() { } Fine(Fine& from) { n = from.n; } } class Hold { Fine fine; } class Both { Fine fine; Odd odd; }
class Strip { int n = 0; Odd odd; Fine fine; array<Odd> list; void keep(Fine f) { fine = f; } }
class City { Odd odd; array<Odd> odds = [Odd()]; Fine fine; Hold hold; Both both; int level = 3; int up() { return level + 1; } void f(Strip& s) { )JAI";
			const std::string method_after = R"JAI( } }
City city; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { city.f(s); }
to_json(strips[23]) + to_json(city))JAI";
			for (const char* body : { "s.list.push(odd);", "s.list = odds;", "s.list = [odd];", "Odd c = odds[0]; s.n = c.n;", "for (Odd o : odds) { s.n += o.n; }", "s.n = cast<Odd>(odd).n;", "Both b = both; s.n = b.fine.n;" }) {
				refused(method + body + method_after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 6:41", body);
			}
			for (const char* body : { "Fine c = fine; s.n = c.n + up(); s.keep(fine);", "Hold h = hold; s.n = h.fine.n;", "int k = level; s.n = k; s.n += up();", "s.odd = odd; const Odd& o = odds[0]; s.n = o.n;" }) {
				as_serial(method + body + method_after, body);
			}
			// a part a method hands back, by its declared type alone: a converting parameter takes it as it is, one of its type a copy
			const std::string handed = R"JAI(class Odd { int n = 1; Odd() { } Odd(Odd& from) { from.n += 1; n = from.n; } } class Fine { int n = 1; Fine() { } Fine(Fine& from) { n = from.n; } }
class R { int k = 0; R() { } R(const Odd& o) { k = o.n; } } class Mix : Fine { Odd odd; } class Town { Mix mix; int f() { Mix m = mix; return m.odd.n; } }
class City { Odd odd; array<Odd> odds = [Odd()]; Odd& one() { return odd; } var& any() { return odd; } array<Odd>& list() { return odds; } var& any_list() { return odds; } }
int takes_r(R r) { return r.k; } int by_value(Odd o) { return o.n; } int count_of(array<Odd> os) { return os.size(); }
class Strip { int n = 0; } City city; Town town; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { )JAI";
			const std::string handed_after = R"JAI( }
to_json(strips[23]) + to_json(city))JAI";
			as_serial(handed + "s.n = takes_r(city.one()) + takes_r(city.any());" + handed_after, "converted from what a method hands back");
			for (const char* body : { "s.n = by_value(city.one(@));", "s.n = by_value(city.any(@));", "s.n = count_of(city.list(@));", "s.n = count_of(city.any_list(@));" }) {
				refused_at_mark(handed, body, handed_after, writes("city"));
			}
			refused(handed + "s.n = town.f();" + handed_after, "parallel_for: method 'f' of 'Town' writes its object, and captured 'town' is read-only (write a local copy, or the element) at 6:47", "a member a derived class adds");
		});

		// the judgment is kept between loops while the definitions stand: another function in a variable, a class declared again and
		// other objects in the captured value are judged anew
		test("a_captured_objects_method_is_judged_again_when_what_it_calls_changes", [this]() {
			for (const which on : of_this_pass()) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(on == which::interp ? backend_type::interpreter : backend_type::vm);
				e->vm_reference_mode(on == which::vm_reference);
				stdlib::register_all(*e);
				e->parallel_thread_count(4);
				const std::string loop = "string go() { try { parallel_for (Strip& s : strips) { city.f(s); } } catch (x) { return \"refused\"; } return to_string(strips[2].light); }\n";
				e->execute(R"JAI(class Strip { float light = 0.0; void put(float v) { light = v; } }
void fill(Strip& s, float& v) { s.light = v; }
class Part { void f(Strip& s) { } }
class Reader : Part { float glow = 0.5; void f(Strip& s) override { s.put(glow); fill(s, glow); } }
class Writer : Part { float glow = 0.5; void f(Strip& s) override { glow += 1.0; s.put(glow); } }
class City { array<Part> parts = [Reader()]; void f(Strip& s) { for (Part& p : parts) { p.f(s); } } }
City city; array<Strip> strips; strips.resize(3);
)JAI" + loop);
				check_eq(std::string("0.5 0.5"), e->execute("go() + \" \" + go()").to_string(), "a part that reads, twice");
				check_eq(std::string("refused refused"), e->execute("city.parts.push(Writer()); go() + \" \" + go()").to_string(), "a part that writes joined the object");
				check_eq(std::string("0.5"), e->execute("city.parts.pop(); go()").to_string(), "and left it");
				e->execute("void fill(Strip& s, float& v) { v += 1.0; s.light = v; }");
				check_eq(std::string("refused"), e->execute("go()").to_string(), "the function it calls writes its argument now");
			}
		});

		// one declaration the loop reaches, itself or through what it calls, is written again between two loops, first so that it
		// writes the captured object and then as it was: by a later execute, by the program loaded again and by an import one run reaches again
		test("a_kept_judgment_ends_when_a_declaration_the_loop_reaches_is_written_again", [this]() {
			const std::string program = R"JAI(class Tone { float t = 0.0; Tone() {} Tone(Tone& from) : t(from.t) { look(from); } Tone operator+(Tone& o) { Tone sum; sum.t = t + weigh(o); return sum; } }
void look(Tone& o) { float seen = o.t; }
float weigh(Tone& o) { return o.t; }
class Strip { float light = 0.0; Tone tone; void put(float v) { light = v; } }
Tone& pick(Strip& s) { return pick_two(s); }
Tone& pick_two(Strip& s) { return s.tone; }
void leaf(Strip& s, float& v) { s.light = v; }
void fill(Strip& s, float& v) { leaf(s, v); }
namespace Art { void dab(Strip& s, float& v) { s.light = v; } }
class Tool { static void rub(Strip& s, float& v) { s.light = v; } }
class Dot { float d = 0.5; }
class Base { float glow = 0.5; void deep(Strip& s) { s.put(glow); } void step(Strip& s) { deep(s); } float operator+(const Dot& o) { return glow; } }
class Part : Base { Dot dot; void f(Strip& s) { step(s); fill(s, glow); Art::dab(s, glow); Tool::rub(s, glow); Dot k = dot; s.light = this + dot; } }
class Glass : Part { }
class City { array<Part> parts = [Part(), Glass()]; void f(Strip& s) { for (Part& p : parts) { p.f(s); } } }
)JAI";
			const std::string loop = R"JAI(string turn() {
	try { parallel_for (Strip& s : strips) { city.f(s); s.tone = s.tone + cap; Tone mine = cap; pick(s).t = 1.0; } return "ran "; }
	catch (e) { return `${e}`.contains("read-only") || `${e}`.contains("enclosing state 'cap'") ? "refused " : `${e} `; }
}
Tone cap; City city; array<Strip> strips; strips.resize(8);
)JAI";
			struct row { const char* what; std::string was; std::string is; };
			const std::vector<row> rows = {
				{ "a function", "{ leaf(s, v); }", "{ v += 1.0; }" },
				{ "a function two calls down", "void leaf(Strip& s, float& v) { s.light = v; }", "void leaf(Strip& s, float& v) { v += 1.0; }" },
				{ "a namespace's function", "void dab(Strip& s, float& v) { s.light = v; }", "void dab(Strip& s, float& v) { v += 1.0; }" },
				{ "a static method", "void rub(Strip& s, float& v) { s.light = v; }", "void rub(Strip& s, float& v) { v += 1.0; }" },
				{ "a method of the element", "void put(float v) { light = v; }", "void put(float& v) { v += 1.0; }" },
				{ "a method", "void f(Strip& s) { step(s);", "void f(Strip& s) { glow += 1.0;" },
				{ "a base's method", "{ deep(s); }", "{ glow += 1.0; }" },
				{ "a base's method two calls down", "{ s.put(glow); }", "{ glow += 1.0; }" },
				{ "an override declared", "class Glass : Part { }", "class Glass : Part { void f(Strip& s) override { glow += 1.0; } }" },
				{ "an override two calls down declared", "class Glass : Part { }", "class Glass : Part { void deep(Strip& s) override { glow += 1.0; } }" },
				{ "another base", "class Glass : Part { }", "class Mean : Part { void f(Strip& s) override { glow += 1.0; } } class Glass : Mean { }" },
				{ "the captured object's class", "{ p.f(s); }", "{ p.f(s); p.glow = 1.0; }" },
				{ "a copy constructor declared", "class Dot { float d = 0.5; }", "class Dot { float d = 0.5; Dot() {} Dot(Dot& from) : d(from.d) { from.d += 1.0; } }" },
				{ "an operator", "{ return glow; }", "{ glow += 1.0; return glow; }" },
				{ "what an operator gives its operand", "{ return o.t; }", "{ o.t += 1.0; return o.t; }" },
				{ "what a copy constructor gives its source", "{ float seen = o.t; }", "{ o.t += 1.0; }" },
				{ "the object a returned reference names", "{ return s.tone; }", "{ return cap; }" },
				{ "the object a returned reference one call down names", "{ return pick_two(s); }", "{ return cap; }" },
			};
			const auto folder = test_temp_directory() / "kept_judgments";
			std::filesystem::create_directories(folder);
			for (const which on : of_this_pass()) {
				for (const row& r : rows) {
					const size_t at = program.find(r.was);
					check_true(at != std::string::npos && program.find(r.was, at + 1) == std::string::npos, std::string(r.what) + ": one place");
					std::string changed = program;
					changed.replace(at, r.was.size(), r.is);
					const size_t line = program.rfind('\n', at) + 1;
					const auto declaration = [&](const std::string& text) {
						std::string own = text.substr(line, text.find('\n', line) - line);
						if (own.rfind("namespace", 0) == 0) { own.insert(own.find(") {") + 1, " override"); }
						return own;
					};
					const auto make = [&]() {
						auto e = jai::foundry::make_default_engine();
						e->set_backend(on == which::interp ? backend_type::interpreter : backend_type::vm);
						e->vm_reference_mode(on == which::vm_reference);
						stdlib::register_all(*e);
						e->parallel_thread_count(4);
						e->import_recheck_interval(0);
						e->jaibite_cache(false);
						return e;
					};
					const std::string turns = "turn() + turn();", expected = "ran ran refused refused ran ran ";
					{
						auto e = make();
						std::string seen = e->execute(program + loop + turns).to_string();
						seen += e->execute(declaration(changed) + "\n" + turns).to_string();
						seen += e->execute(declaration(program) + "\n" + turns).to_string();
						check_eq(expected, seen, std::string(r.what) + ", by a later execute");
					}
					{
						auto e = make();
						const std::string path = (folder / "whole.jai").generic_string();
						std::string seen = e->execute_file_source(path, program + loop + turns).to_string();
						seen += e->execute_file_source(path, changed + loop + turns).to_string();
						seen += e->execute_file_source(path, program + loop + turns).to_string();
						check_eq(expected, seen, std::string(r.what) + ", by the program loaded again");
					}
					{
						auto e = make();
						int stamp = 0;
						const auto module = folder / "parts.jai";
						const auto write = [&](const std::string& text) {
							{ std::ofstream(module, std::ios::binary | std::ios::trunc) << text; }
							std::filesystem::last_write_time(module, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2 * ++stamp + 4000));
						};
						e->add_include_path(folder.string());
						e->add_function("rewrite", [&](bool a_changed) { write(a_changed ? changed : program); });
						write(program);
						check_eq(expected, e->execute("import \"parts.jai\";\n" + loop + "string seen = turn() + turn();\n"
						                              "for (bool now : [true, false]) { rewrite(now); if (!import(\"parts.jai\")) { seen += \"kept \"; } seen += turn() + turn(); }\nseen").to_string(),
						         std::string(r.what) + ", by an import one run reaches again");
					}
				}
			}
			std::error_code ignored;
			std::filesystem::remove_all(folder, ignored);
		});

		// C::m and N::v are what a namespace of the script declares there, ahead of a class's static and of the host's entry, in a loop judged
		// before the namespace declared it too; the class's own code names its static bare, whatever a namespace of its name declares
		test("a_kept_judgment_ends_when_a_namespace_declares_a_name_the_loop_reaches", [this]() {
			const std::string program = R"JAI(class C {
	static int m(int a) { return a + 1; } static int s = 1; static const int K = 1;
	int own(int a) { return m(a); } int path(int a) { return C::m(a); } int bare() { return s; } int held() { return K; }
}
class D : C { int up(int a) { return m(a); } }
int f(int a) { return C::m(a); } int g() { return C::s; } int k() { return C::K; }
namespace N { class Q { static int m(int a) { return a + 1; } static int s = 1; } }
enum G { x = 1, y = 2 }
)JAI";
			const std::string method = "namespace C { int m(int a) override { return 7; } }", variable = "namespace C { int s = 9; }", constant = "namespace C { int K = 9; }";
			struct row { std::string value; std::string late; const char* was; const char* is; };
			const std::vector<row> rows = {
				{ "C::m(i)", method, "1 2 3 4", "7 7 7 7" },
				{ "f(i)", method, "1 2 3 4", "7 7 7 7" },
				{ "C().path(i)", method, "1 2 3 4", "7 7 7 7" },
				{ "C().own(i)", method, "1 2 3 4", "1 2 3 4" },
				{ "D().up(i)", method, "1 2 3 4", "1 2 3 4" },
				{ "C().own(i) * 10 + C::m(i)", method, "11 22 33 44", "17 27 37 47" },
				{ "D::m(i)", method, "1 2 3 4", "1 2 3 4" },
				{ "D::m(i)", "namespace D { int m(int a) override { return 7; } }", "1 2 3 4", "7 7 7 7" },
				{ "C::s + i", variable, "1 2 3 4", "9 10 11 12" },
				{ "g() + i", variable, "1 2 3 4", "9 10 11 12" },
				{ "C().bare() + i", variable, "1 2 3 4", "1 2 3 4" },
				{ "C::s + C().bare() * 10 + i", variable, "11 12 13 14", "19 20 21 22" },
				{ "cast<int>(C::s) + i", "namespace C { float s = 9.5; }", "1 2 3 4", "9 10 11 12" },
				{ "C::K + i", constant, "1 2 3 4", "9 10 11 12" },
				{ "k() + i", constant, "1 2 3 4", "9 10 11 12" },
				{ "C::K + C().held() * 10 + i", constant, "11 12 13 14", "19 20 21 22" },
				{ "N::Q::m(i) + N::Q::s", "namespace N::Q { int m(int a) override { return 7; } int s = 9; }", "2 3 4 5", "16 16 16 16" },
				{ "cast<int>(G::y) + i", "namespace G { int y = 9; }", "2 3 4 5", "9 10 11 12" },
				{ "cast<int>(math::pi) + i", "namespace math { float pi = 7.0; }", "3 4 5 6", "7 8 9 10" },
				{ "cast<int>(web::url_encode(`a${i}`).size())", "namespace web { string url_encode(string s) override { return \"wxyz\"; } }", "2 2 2 2", "4 4 4 4" },
			};
			const auto loop = [](const std::string& name, const std::string& statement, const std::string& value) {
				return "string " + name + "() { array<int> o; o.resize(64); " + statement + " (int i = 0; i < 64; ++i) { o[i] = " + value + "; } return `${o[0]} ${o[1]} ${o[2]} ${o[3]}`; }\n";
			};
			for (const which on : of_this_pass()) {
				for (const size_t workers : { size_t(1), size_t(4) }) {
					for (const row& r : rows) {
						const std::string label = r.value + ", " + r.late + " (" + std::to_string(workers) + " workers)";
						const auto make = [&]() {
							auto e = jai::foundry::make_default_engine();
							e->set_backend(on == which::interp ? backend_type::interpreter : backend_type::vm);
							e->vm_reference_mode(on == which::vm_reference);
							stdlib::register_all(*e);
							stdlib::register_web(*e);
							e->parallel_thread_count(workers);
							e->execute(program + loop("turn", "parallel_for", r.value) + loop("serial", "for", r.value));
							return e;
						};
						const std::string was = r.was, is = r.is;
						auto kept = make();
						check_eq(was + "|" + was, kept->execute("turn() + \"|\" + turn()").to_string(), label);
						kept->execute(r.late);
						check_eq(is + "|" + is, kept->execute("turn() + \"|\" + turn()").to_string(), label + ", by a later execute");
						auto nested = make();
						nested->add_function("declare", [e = nested.get(), &r]() { e->execute(r.late); });
						check_eq(was + "|" + is, nested->execute("string seen = turn(); declare(); seen + \"|\" + turn()").to_string(), label + ", within one run");
						auto fresh = make();
						fresh->execute(r.late);
						check_eq(is + "|" + is, fresh->execute("turn() + \"|\" + serial()").to_string(), label + ", ahead of the first loop");
					}
				}
			}
		});

		// a reference a method declares to its own field, named bare or through this, is the object's: a captured one's is read, the
		// element's is the body's own to write
		test("a_reference_to_a_field_in_a_method_a_parallel_body_calls_is_the_objects", [this]() {
			const std::string before = R"JAI(class Tower { float tall = 2.0; array<float> steps = [1.0, 2.0]; void grow() { tall += 1.0; } float top() { return tall; } Tower plus(const Tower& o) { Tower t; t.tall = tall + o.tall; return t; } }
class City {
	Tower tallest; array<Tower> towers = [Tower(), Tower()]; map<string, Tower> named = {"a": Tower()}; float glow = 0.5;
	Tower made() { return tallest; }
	Tower& nth(int i) { return towers[i]; }
	float f(float v) { )JAI";
			const std::string after = R"JAI( }
}
City city; array<float> xs; xs.resize(24);
parallel_for (float& x : xs) { x = city.f(x); }
to_json(xs) + to_json(city))JAI";
			static const char* const reads[] = {
				"const Tower& t = towers[1]; return t.tall + v;",
				"const Tower& t = this.towers[1]; const Tower& u = tallest; return t.tall * 10.0 + u.tall;",
				"const auto& t = towers[0]; const float& s = t.steps[1]; return s + t.tall;",
				"const float& g = glow; const array<Tower>& all = towers; return g + all[1].tall;",
				"Tower& t = towers[1]; auto& s = t.steps; return t.top() + s[0];",
				"Tower t = towers[1]; Tower& mine = t; mine.grow(); mine.steps[0] = 5.0; return t.tall + t.steps[0];",
				"const Tower& t = made(); const Tower& u = nth(1); return t.tall + u.tall;",
				"const Tower& t = towers[0].plus(tallest); const float& s = glow * 2.0; const Tower& u = Tower(); return t.tall + s + u.tall;",
				"const Tower& t = v > 0.0 ? towers[0] : tallest; return t.tall;",
			};
			for (const char* body : reads) { as_serial(before + body + after, body); }
			static const char* const writes[] = {
				"Tower& t = towers[1]; t.tall = 3.0; return t.tall;",
				"Tower& t = tallest; t.grow(); return t.tall;",
				"auto& t = towers[0]; t.steps[0] = 1.0; return t.tall;",
				"float& g = glow; g += 1.0; return g;",
				"Tower& t = towers[0]; Tower& u = t; u.tall += 1.0; return u.tall;",
				"Tower& t = v > 9.0 ? towers[0] : tallest; t.tall = 1.0; return t.tall;",
				"array<Tower>& all = towers; all.push(Tower()); return 0.0;",
			};
			for (const char* body : writes) {
				refused(before + body + after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 9:41", body);
			}
			as_serial(R"JAI(class Color { float r = 0.0; void add(float v) { r += v; } }
class Strip {
	array<Color> pixels; float light = 0.0; Strip() { pixels.resize(3); }
	void paint(float v) { Color& c = pixels[1]; c.r = v; c.add(1.0); float& l = light; l += v; auto& all = pixels; all[2] = c; for (int i = 0; i < 2; ++i) { Color& p = pixels[i]; p.add(l); } }
}
array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { s.paint(2.0); s.paint(3.0); }
to_json(strips[0]) + to_json(strips[23]))JAI", "the element's own fields");
		});

		// a const T& reads what a call or an operator hands back, a temporary or a part of anything
		test("a_const_reference_in_a_parallel_body_reads_what_a_call_or_an_operator_gives", [this]() {
			as_serial(R"JAI(class Color { float r = 0.0; Color() { } Color(float v) : r(v) { } Color plus(const Color& o) { return Color(r + o.r); } Color operator*(float k) { return Color(r * k); } }
class Strip { array<Color> pixels; float light = 0.0; Strip() { pixels.resize(3); pixels[1].r = 4.0; } Color& at(int i) { return pixels[i]; } }
array<Color> PALETTE = [Color(1.0), Color(2.0)]; Color red = Color(3.0);
Color& lent(int i) { return PALETTE[i]; }
array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) {
	const Color& a = s.at(1); const Color& b = red.plus(a); const Color& c = lent(1); const Color& d = red * 2.0; const Color& e = Color(5.0); const float& f = lent(0).r; const float& g = 6.0;
	const Color& h = s.pixels.back(); const auto& k = s.at(1).plus(red);
	s.light = a.r + b.r * 10.0 + c.r * 100.0 + d.r * 1000.0 + e.r * 10000.0 + f + g + h.r + k.r;
}
strips[23].light)JAI", "const T& to a call's result");
		});

		// a store or a reference through what a call hands back writes the place the script's T& (or a builtin's element) names: the body's
		// own unless that may be enclosing state
		test("a_store_through_what_a_call_hands_back_is_judged_by_the_place_it_names", [this]() {
			const std::string before = R"JAI(class Color { float r = 0.0; Color() { } Color(float v) : r(v) { } void add(float v) { r += v; } }
array<Color> PALETTE = [Color(1.0), Color(2.0)]; Color red = Color(1.0); float LEVEL = 0.0;
class City { array<Color> cs = [Color(1.0), Color(3.0)]; Color tint; Color& at(int i) { return cs[i]; } Color& main() { return tint; } }
class Strip {
	array<Color> pixels; array<float> fs = [0.0, 0.0]; Color c; static Color SHARED = Color(9.0);
	Strip() { pixels.resize(4); }
	Color& at(int i) { return pixels[i]; }
	float& level(int i) { return fs[i]; }
	Color& main() { return c; }
	Color& deep(int i) { return at(i); }
	Color& bound(int i) { Color& p = pixels[i]; return p; }
	Color& of(array<Color>& o, int i) { return o[i]; }
	Color& lit(int i) { return i > 1 ? pixels[i] : PALETTE[i]; }
	Color& palette(int i) { return PALETTE[i]; }
	Color& shared() { return SHARED; }
	float& global_level() { return LEVEL; }
	void paint(float v) { at(1).r = v; Color& p = at(2); p.r = v; this.at(3) = Color(v); }
}
Color& pick(Strip& s, int i) { return s.pixels[i]; }
Color& same(Color& k) { return k; }
Color& either(bool b, Color& p, Color& q) { return b ? p : q; }
Color& lent() { return PALETTE[0]; }
City city; array<Strip> strips; strips.resize(24);
parallel_for (Strip& s : strips) { )JAI";
			const std::string after = R"JAI( }
to_json(strips[0]) + to_json(strips[23]) + to_json(PALETTE) + to_json(city))JAI";
			static const char* const own[] = {
				"s.at(1) = red;",
				"s.at(1).r = 2.0; s.at(1).r += 1.0; ++s.at(2).r;",
				"Color& c = s.at(1); c.r = 3.0; c.add(1.0); auto& m = s.main(); m = red;",
				"s.level(1) = 2.0; s.level(1) += 1.0; float& l = s.level(0); l = 4.0;",
				"s.deep(2) = red; s.bound(1).r = 4.0;",
				"s.of(s.pixels, 1).r = 2.0; pick(s, 2) = red; same(s.at(1)).r += 5.0; same(s.c).r = 6.0;",
				"either(s.fs[0] > 0.0, s.at(0), s.c).r = 7.0;",
				"s.pixels.back() = red; s.pixels.first().r = 2.0; Color& c = s.pixels.last(); c.r += 1.0;",
				"s.paint(4.0);",
				"Strip mine; mine.at(1) = red; Color& c = mine.at(1); c.r += 1.0; s.c = mine.pixels[1];",
				"for (int i = 0; i < 4; ++i) { Color& p = s.at(i); p.r = i * 1.0; s.at(i).add(0.5); }",
			};
			for (const char* body : own) { as_serial(before + body + after, body); }
			struct row { const char* body; const char* text; };
			static const row enclosing[] = {
				{ "s.palette(1) = red;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "s.palette(1).r = 1.0;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "Color& c = s.palette(1); c.r = 1.0;", "reference declaration would alias enclosing state 'PALETTE' (captured reads are read-only" },
				{ "s.lit(3).r = 1.0;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "s.shared().r = 1.0;", "body writes enclosing state '" },
				{ "s.global_level() += 1.0;", "body writes enclosing state 'LEVEL' at 24:" },
				{ "lent().r = 1.0;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "Color& c = lent(); c = red;", "reference declaration would alias enclosing state 'PALETTE' (captured reads are read-only" },
				{ "s.of(PALETTE, 1).r = 1.0;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "same(PALETTE[1]) = red;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "either(true, s.c, PALETTE[1]).r = 1.0;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "PALETTE.back().r = 1.0;", "body writes enclosing state 'PALETTE' at 24:" },
				{ "city.at(1).r = 1.0;", "body writes enclosing state 'city' at 24:" },
				{ "Color& c = city.main(); c.r = 1.0;", "reference declaration would alias enclosing state 'city' (captured reads are read-only" },
			};
			for (const row& r : enclosing) {
				for (const size_t workers : { size_t{1}, size_t{4} }) {
					for (const which on : of_this_pass()) {
						const std::string got = run_on(on, before + r.body + after, workers);
						check_true(got.rfind(std::string("throw:parallel_for: ") + r.text, 0) == 0, std::string(r.body) + " at " + std::to_string(workers) + ": " + got);
					}
				}
			}
			// the same places named in a method of a captured object are that object's
			const std::string captured = R"JAI(class Color { float r = 0.0; Color() { } Color(float v) : r(v) { } }
Color& same(Color& k) { return k; }
class City { array<Color> cs = [Color(1.0), Color(3.0)]; Color tint; Color& at(int i) { return cs[i]; } Color& main() { return tint; } float f(float v) { )JAI";
			const std::string captured_after = R"JAI( } }
City city; array<float> xs; xs.resize(24);
parallel_for (float& x : xs) { x = city.f(x); }
to_json(xs) + to_json(city))JAI";
			for (const char* body : { "at(1).r = 1.0; return 0.0;", "this.at(1) = Color(2.0); return 0.0;", "Color& c = at(1); c.r = 1.0; return 0.0;", "main() = Color(2.0); return 0.0;",
			                          "same(tint).r = 1.0; return 0.0;", "Color& c = same(cs[1]); c.r = 1.0; return 0.0;", "cs.back().r = 1.0; return 0.0;" }) {
				refused(captured + body + captured_after, "parallel_for: method 'f' of 'City' writes its object, and captured 'city' is read-only (write a local copy, or the element) at 5:41", body);
			}
			as_serial(captured + "Color& c = at(1); Color& m = main(); City own; own.at(1).r = 4.0; Color& o = own.main(); o.r = 2.0; return c.r + m.r + own.cs[1].r + own.tint.r;" + captured_after,
			          "a captured object's part read, an own object's written");
		});

		// an object's call operator is no method a body may call: run on a worker's copy, one that writes its object loses the write
		test("a_fields_call_operator_is_refused_wherever_a_body_reaches_it", [this]() {
			for (const char* operates : { "n += 1; return n;", "return n;", "hits += 1; return n;" }) {
				const bool writes_itself = std::string_view(operates).starts_with("n += 1");   // on a const e that is a load error (Const)
				const std::string classes = "int hits = 0; class V { int n = 3; int operator()() { " + std::string(operates) + " } }\n"
				                            "class Cell { V at; int out = 0; int by_this() { return this.at(); } } Cell held;\n"
				                            "int field(Cell& e) { return e.at(); } int captured_field() { return held.at(); }\n" + (writes_itself ? "" : "int const_field(const Cell& e) { return e.at(); }\n") +
				                            "array<Cell> cells = [Cell(), Cell(), Cell(), Cell()]; string said = \"ran\";\n";
				for (const char* call : { "held.at()", "captured_field()", "c.at()", "field(c)", "c.by_this()", "const_field(held)" }) {
					if (writes_itself && std::string_view(call) == "const_field(held)") { continue; }
					const std::string loop = "for (Cell& c : cells) { c.out = " + std::string(call) + "; }", at = std::string(call) + " of " + operates;
					everywhere(classes + "try { parallel_" + loop + " } catch (e) { said = e; } `${said} ${held.at.n} ${cells[1].at.n} ${cells[1].out} ${hits}`",
					           "method 'at' was not admitted in this parallel body (admitted: single-overload methods of the element's class, of a class whose instance it holds or the "
					           "body made, or of their bases, touching only that object, local, or captured-read state) 3 3 0 0", at);
					const std::string plain = run_on(which::vm, classes + loop + " `${cells[1].out}`", 0);
					check_true(plain.rfind("throw:", 0) != 0 && plain != "0", "the plain loop runs " + at + ": " + plain);
				}
			}
			// its operator[] is judged as every other operator
			const std::string subscript = "class V { int n = 3; int operator[](int k) { @ return n + k; } } class Cell { V at; int out = 0; } Cell held; int captured_field() { return held.at[2]; } class Reader { int any(const auto& v) { return v[2]; } }\n"
			                              "array<Cell> cells = [Cell(), Cell(), Cell(), Cell()]; string said = \"ran\"; try { parallel_for (Cell& c : cells) { c.out = #; } } catch (e) { said = \"refused\"; } `${said} ${held.at.n} ${cells[1].out}`";
			for (const bool writes : { true, false }) {
				for (const char* call : { "captured_field()", "Reader().any(held.at)" }) {
					std::string script = subscript;
					script.replace(script.find('@'), 1, writes ? "n += 1;" : "");
					script.replace(script.find('#'), 1, call);
					everywhere(script, writes ? "refused 3 0" : "ran 3 5", std::string("a field's own subscript, ") + call);
				}
			}
		});

		// the element a by-value loop variable copies: a store through a call reaches the copy alone
		test("a_store_through_a_call_on_a_by_value_element_writes_the_copy", [this]() {
			as_serial(R"JAI(class Color { float r = 0.0; }
class Strip { array<Color> pixels; Strip() { pixels.resize(2); } Color& at(int i) { return pixels[i]; } }
Color& same(Color& k) { return k; }
array<Strip> strips; strips.resize(24);
parallel_for (Strip s : strips) { s.at(1).r = 1.0; Color& c = s.at(0); c.r = 2.0; same(s.pixels[0]).r += 1.0; s.pixels.back().r = 3.0; }
to_json(strips[0]) + to_json(strips[23]))JAI", "a by-value element");
			for (const which on : of_this_pass()) {
				check_eq(std::string("[3.0,3.0]0.0"), run_on(on, R"JAI(class Color { float r = 0.0; }
class Strip { array<Color> pixels; Strip() { pixels.resize(2); } Color& at(int i) { return pixels[i]; } }
array<Strip> strips; strips.resize(2);
float go(Strip s) { s.at(1).r = 1.0; Color& c = s.at(1); c.r += 2.0; return s.pixels[1].r; }
to_json(parallel_transform(strips, go)) + to_string(strips[1].pixels[1].r))JAI", 4), "parallel_transform's own element");
			}
		});

		// A member path of a captured object handed to a T&, bound as the plain loop binds it: by its name, through a parameter, the receiver, two levels and a captured
		// array's element, the same step meeting objects of several classes by turns
		test("a_captured_objects_member_path_binds_as_in_a_plain_loop", [this]() {
			const auto rows = [](const std::string& receiver) {
				std::string text = R"JAI( c.of[0] += p0.dot(#.lamp.at); c.of[1] += turn(#.lamp.at); { const V& l = #.lamp.at; c.of[2] += l.x + l.z; }
	c.of[3] += turn(#.lamps[k & 3].at); c.of[4] += light(#.lamps[k & 3]); c.of[5] += #.lamp.glow(p0); c.of[6] += #.lamp.own(p0);
	{ const Lamp& l = #.lamps[k & 3]; c.of[7] += l.power + l.at.y; } c.of[8] += #.lamp.power; )JAI";
				for (size_t at = text.find('#'); at != std::string::npos; at = text.find('#', at)) { text.replace(at, receiver.empty() ? 2 : 1, receiver); }
				return text;
			};
			const auto whole = [&](const std::string& receiver) { return rows(receiver) + "c.of[9] += whole(" + (receiver.empty() ? "this" : receiver) + ");"; };
			const std::string classes = R"JAI(class V { float x = 0.0; float y = 0.0; float z = 0.0; V() {} V(float a, float b, float c) { x = a; y = b; z = c; } float dot(const V& o) { return x * o.x + y * o.y + z * o.z; } }
class Lamp {
	V at; float power = 0.5;
	Lamp() {}
	Lamp(float a) { at = V(a, a + 1.0, a * 2.0); power = a * 0.25; }
	float glow(const V& p) { return at.dot(p) * power; }
	float own(const V& p) { return turn(at) + p.x; }
}
class Sum { array<float> of; Sum() { of.resize(10); } }
class Scene {
	Lamp lamp; array<Lamp> lamps; float wind = 0.3;
	Scene(float a) { lamp = Lamp(a); wind = a; for (int i = 0; i < 4; ++i) { lamps.push(Lamp(a + i)); } }
	void by_name(Sum& c, const V& p0, int k) {)JAI" + whole("") + "}\n	void by_this(Sum& c, const V& p0, int k) {" + whole("this") + R"JAI(}
}
class Storm : Scene { float gust = 2.0; V eye = V(9.0, 9.0, 9.0); Storm(float a) : Scene(a) { gust = a; } }
class Other { V eye = V(8.0, 8.0, 8.0); array<Lamp> lamps = [Lamp(5.0), Lamp(6.0), Lamp(7.0), Lamp(8.0)]; float wind = 0.1; Lamp lamp = Lamp(4.0); }
class World { int id = 7; Scene scene = Scene(6.0); }
class Post { static Lamp lamp = Lamp(5.0); Lamp own = Lamp(3.0); static float lit() { return turn(lamp.at) + turn(tall.at); } float both() { return turn(lamp.at) + turn(own.at) + turn(tall.at); } }
class Tall : Post { float again() { return turn(lamp.at) + turn(own.at); } }
namespace yard { Lamp lamp = Lamp(11.0); float lit() { return turn(lamp.at) + turn(tall.at); } }
float turn(const V& p) { return p.x + p.z; }
float light(const Lamp& l) { return l.power; }
float whole(const Scene& s) { return s.wind + s.lamp.power; }
void by_parameter(const Scene& s, Sum& c, const V& p0, int k) {)JAI" + whole("s") + "}\nvoid by_any(const auto& s, Sum& c, const V& p0, int k) {" + rows("s") + R"JAI(}
Lamp lamp(100.0); Lamp tall(7.0); Scene scene(1.0); Storm storm(2.0); Other other; World world;
array<Scene> scenes = [Scene(1.0), Storm(2.0), Scene(3.0)]; array<Sum> sums; for (int i = 0; i < 24; ++i) { sums.push(Sum()); }
)JAI";
			const std::vector<std::pair<const char*, std::string>> ways = {
				{ "by its name", whole("scene") },
				{ "a parameter", "if (k % 3 == 0) { by_parameter(storm, c, p0, k); } else { by_parameter(scene, c, p0, k); }" },
				{ "a parameter of any class", "if (k % 3 == 0) { by_any(storm, c, p0, k); } else if (k % 3 == 1) { by_any(scene, c, p0, k); } else { by_any(other, c, p0, k); }" },
				{ "the receiver", "if (k % 3 == 0) { storm.by_name(c, p0, k); storm.by_this(c, p0, k); } else { scene.by_name(c, p0, k); scene.by_this(c, p0, k); }" },
				{ "two levels", whole("world.scene") + " by_parameter(world.scene, c, p0, k); world.scene.by_name(c, p0, k);" },
				{ "an element", whole("scenes[k % 3]") + " const Scene& s = scenes[k % 3]; " + whole("s") + " by_parameter(scenes[k % 3], c, p0, k); scenes[k % 3].by_this(c, p0, k);" },
				{ "a static and a namespace's variable", "Tall post; c.of[k] += turn(lamp.at) + Post::lit() * 10.0 + post.both() * 1000.0 + post.again() * 100000.0 + yard::lit() * 10000000.0;" },
			};
			for (const auto& [way, body] : ways) {
				as_serial(classes + "for (int r = 0; r < 3; ++r) { parallel_for (Sum& c : sums) { V p0(1.0, 2.0, 3.0); for (int k = 0; k < 7; ++k) { " + body + " } } }\nto_json(sums)", way);
			}
		});

		// what a bind found at a step holds for the layout it was found under: classes declared again between two regions, and functions whose code goes
		test("a_member_path_follows_its_classes_and_functions_from_region_to_region", [this]() {
			std::vector<std::string> texts = {
				R"JAI(class V { float x = 0.0; float z = 0.0; V() {} V(float a, float b) { x = a; z = b; } }
class Lamp { V at = V(1.0, 2.0); V tip = V(10.0, 20.0); }
class Scene { Lamp lamp; float sum() { return turn(lamp.at) + turn(this.lamp.tip) + reach(lamp) * 0.25; } }
class Sum { float of = 0.0; }
float turn(const V& p) { return p.x + p.z * 100.0; }
float reach(const Lamp& l) { return turn(l.at); }
float pick(const Scene& s) { return turn(s.lamp.at); }
Scene scene; array<Sum> sums; for (int i = 0; i < 24; ++i) { sums.push(Sum()); }
string run() {
	parallel_for (Sum& c : sums) { c.of = 0.0; for (int k = 0; k < 5; ++k) { const V& l = scene.lamp.tip; c.of += turn(scene.lamp.at) * 0.5 + pick(scene) + scene.sum() + l.x; } }
	return `${sums[0].of} ${sums[23].of}`;
}
)JAI",
				"class Lamp { int id = 3; V tip = V(10.0, 20.0); float power = 1.0; V at = V(1.0, 2.0); } ",
				"class V { int tag = 1; float z = 0.0; string name = \"v\"; float x = 0.0; V() {} V(float a, float b) { x = a; z = b; } } ",
				"class Base { int kept = 1; Lamp lamp; } class Scene : Base { float own = 0.5; float sum() { return turn(lamp.at) + turn(this.lamp.tip) + reach(lamp) * 0.25 + own; } } ",
				"scene.lamp.at.x = 7.0; ",
			};
			for (int round = 0; round < 20; ++round) {
				const std::string one = round % 2 ? "tip" : "at", two = round % 2 ? "at" : "tip";
				texts.push_back("float pick(const Scene& s) { return turn(s.lamp." + one + "); } " + (round % 3 ? std::string() :
				                "class Scene : Base { float own = " + std::to_string(round) + ".5; float sum() { return turn(this.lamp." + two + ") + turn(lamp." + two + ") + reach(lamp) * 0.25 + own; } } "));
			}
			for (int round = 0; round < 20; ++round) {   // what only a method calls, declared again by itself: the statement stands
				texts.push_back(std::string("float reach(const Lamp& l) { return turn(l.") + (round % 2 ? "at" : "tip") + "); } ");
			}
			const auto answers = [&](which w, size_t workers, bool serial) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
				e->vm_reference_mode(w == which::vm_reference);
				stdlib::register_all(*e);
				if (workers) { e->parallel_thread_count(workers); }
				std::string all;
				for (const std::string& text : texts) { all += e->execute((serial ? serial_form(text) : text) + "run()").to_string() + "\n"; }
				return all;
			};
			const std::string expected = answers(which::interp, 0, true);
			for (const which w : of_this_pass()) {
				for (const size_t workers : { size_t(1), size_t(8) }) { check_eq(expected, answers(w, workers, false), named(w) + " at " + std::to_string(workers)); }
			}
		});

		// The chunk loop's own step: its counter and its element, whatever registers the body leaves them, over no element, fewer than
		// the workers and many, by one statement again and again
		test("the_chunk_loop_steps_as_the_plain_loop_does", [this]() {
			const auto wide = [](const std::string& first, int count, const std::string& last) {
				std::string body = "float a0 = " + first + "; ";
				for (int k = 1; k < count; ++k) { body += "float a" + std::to_string(k) + " = a" + std::to_string(k - 1) + " + 0.5; "; }
				return body + last + "a" + std::to_string(count - 1) + "; ";
			};
			const std::vector<std::string> loops = {
				"parallel_for (T& t : ts) { t.x += 1.0; }",
				"parallel_for (T& t : ts) { t.step(0.5); if (t.n % 3 == 0) { continue; } t.s += \"b\"; }",
				"parallel_for (T t : ts) { t.x += 1.0; t.s += \"b\"; }",
				"parallel_for (float x : xs) { float y = x + 1.0; }",
				"parallel_for (int i = 0; i < N; ++i) { out[i] = xs[i] * 2.0; }",
				"parallel_for (int i = N - 1; i >= 0; i -= 2) { out[i] = ts[i].x - i; }",
				"parallel_for (auto i = 0; i < N; ++i) { for (int k = 0; k < i % 4; ++k) { if (k == 2) { break; } out[i] += k; } }",
				"parallel_for (int i = 0; i < N; ++i) { var v = mixed[i]; v = v + 1; out[i] = v * 2.0; }",
				"try { parallel_for (T& t : ts) { if (t.n == 2) { throw \"at 2 \"; } t.s = \"a\"; } } catch (e) { said += e; }",
				"try { parallel_for (int i = 0; i < N; ++i) { if (i > 50) { throw \"at \" + to_string(i) + \" \"; } int j = i; } } catch (e) { said += e; }",
				"parallel_for (T& t : ts) { " + wide("t.x", 140, "t.x = ") + "}",
				"parallel_for (T& t : ts) { " + wide("t.x", 300, "t.x = ") + "}",
				"parallel_for (int i = 0; i < N; ++i) { " + wide("xs[i]", 140, "out[i] = ") + "}",
				"parallel_for (int i = 0; i < N; ++i) { " + wide("xs[i]", 300, "out[i] = ") + "}",
			};
			for (const std::string& loop : loops) {
				as_serial(R"JAI(class T { float x = 0.0; int n = 0; string s = "a"; T() {} T(int k) { x = k * 0.5; n = k; } void step(float d) { x += d; n += 1; } }
array<T> ts; array<float> xs; array<float> out; array<var> mixed; int N = 0; string said;
for (int size : [0, 1, 3, 64]) {
	N = size; ts.clear(); xs.clear(); out.clear(); mixed.clear();
	for (int i = 0; i < N; ++i) { ts.push(T(i)); xs.push(i * 0.25); out.push(0.0); if (i % 7 == 3) { mixed.push(i * 0.5); } else { mixed.push(i); } }
	for (int round = 0; round < 3; ++round) { )JAI" + loop + R"JAI( }
	float sum = 0.0; int n = 0; string s; for (const T& t : ts) { sum += t.x; n += t.n; s += t.s; } for (float o : out) { sum = sum * 1.0001 + o; }
	said += `${size}: ${sum} ${n} ${s.size()}; `;
}
said)JAI", loop.substr(0, 120));
			}
			for (const which w : of_this_pass()) {   // a body that asks nothing is still counted at the loop's back edge
				for (const size_t workers : { size_t(1), size_t(2) }) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
					e->vm_reference_mode(w == which::vm_reference);
					e->execution_budget(0.05);
					e->parallel_thread_count(workers);
					std::string said = "ran to its end";
					try { e->execute("parallel_for (int i = 0; i < 2000000000; ++i) { int j = i; }"); } catch (const std::exception& ex) { said = ex.what(); }
					check_true(said.find("budget") != std::string::npos, named(w) + " at " + std::to_string(workers) + ": " + said);
				}
			}
		});
	}
};

}

using parallel_captured_operator_tests = jai::foundry::tests::parallel_captured_operator_tests;
FOUNDRY_REGISTER(parallel_captured_operator_tests)
