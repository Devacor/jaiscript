// A worker mints the container types of what it computes where it runs: the barrier interns every builtin's result type
// (BUILTIN_RESULT_TYPES, generated from the catalog), every auto literal's inferred type and every shape a handle
// construction implies before the fork, so a body need not spell a type for its results. Each worker also calls its own
// copy of what the barrier pins.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/detail/builtin_api_arities.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_builtin_results_tests : public suite {
public:
	parallel_builtin_results_tests() : suite("Parallel Builtin Results") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(w == which::vm_reference);
		stdlib::register_all(*e);
		stdlib::register_web(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		return e;
	}

	static std::string run_on(which w, const std::string& script, size_t workers) {
		auto e = make_for(w, workers);
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string serial_form(std::string text) {
		for (size_t at = text.find("parallel_for"); at != std::string::npos; at = text.find("parallel_for", at)) { text.replace(at, 12, "for"); }
		return text;
	}

	// a script whose parallel_for gives what its serial loop gives (its result, or the error it raises), on every backend at one
	// worker and at eight
	void same_as_serial(const std::string& script, const std::string& what, bool raises = false) {
		const std::string expected = run_on(which::interp, serial_form(script), 0);
		check_eq(raises, expected.rfind("throw:", 0) == 0, what + ": the serial loop " + (raises ? "raises" : "runs") + " (" + expected + ")");
		for (const size_t workers : { size_t{1}, size_t{8} }) {
			const std::string tag = what + " (" + std::to_string(workers) + (workers == 1 ? " worker)" : " workers)");
			check_eq(expected, run_on(which::interp, script, workers), tag + ": interpreter");
			check_eq(expected, run_on(which::vm, script, workers), tag + ": vm");
			check_eq(expected, run_on(which::vm_reference, script, workers), tag + ": vm-reference");
		}
	}

	// a body that calls the builtin and spells no type for its result, against the serial loop
	void runs_in_a_body(const std::string& body, const std::string& what) {
		same_as_serial("class P { int v = 3; }\narray<int> out; out.resize(16);\nparallel_for (int i = 0; i < 16; ++i) { " + body +
		               " }\nto_string(out[0]) + \" \" + to_string(out[15]);", what);
	}

	// the same script on every backend at eight workers
	void gives_on_every_backend(const std::string& script, const std::string& expected, const std::string& what) {
		check_eq(expected, run_on(which::interp, script, 8), what + ": interpreter");
		check_eq(expected, run_on(which::vm, script, 8), what + ": vm");
		check_eq(expected, run_on(which::vm_reference, script, 8), what + ": vm-reference");
	}

	void forge_tests() override {
		test("text_builtins_mint_their_arrays_on_a_lane", [this]() {
			const char* text = "string t = \"a b,c\\nd \" + to_string(i);";
			const char* utf8 = "utf8_string t = (\"\xC3\xA4 b,c\\nd \" + to_string(i)).to_utf8();";
			for (const char* receiver : { text, utf8 }) {
				const std::string kind = receiver == text ? "string " : "utf8_string ";
				runs_in_a_body(std::string(receiver) + " auto r = t.split(); out[i] = r.size() + r[0].size();", kind + "split");
				runs_in_a_body(std::string(receiver) + " auto r = t.explode(); out[i] = r.size();", kind + "explode");
				runs_in_a_body(std::string(receiver) + " auto r = t.utf8_chars(); out[i] = r.size();", kind + "utf8_chars");
				runs_in_a_body(std::string(receiver) + " auto r = t.lines(); out[i] = r.size() + r[1].size();", kind + "lines");
				runs_in_a_body(std::string(receiver) + " auto r = t.partition(\",\"); out[i] = r[2].size();", kind + "partition");
				runs_in_a_body(std::string(receiver) + " out[i] = t.split().size();", kind + "an unbound split result");
			}
		});

		test("library_entries_mint_their_containers_on_a_lane", [this]() {
			runs_in_a_body("var rd = binary::reader(\"ab\" + to_string(i)); auto b = rd.bytes(2); out[i] = b.size() + b[1];", "binary::reader.bytes");
			runs_in_a_body("auto q = web::parse_query(\"a=1&b=\" + to_string(i)); out[i] = q.size() + q[\"b\"].size();", "web::parse_query");
			runs_in_a_body("auto q = web::parse_query_all(\"a=1&a=2&b=\" + to_string(i)); out[i] = q.size();", "web::parse_query_all");
		});

		test("an_auto_literal_mints_its_inferred_type_on_a_lane", [this]() {
			runs_in_a_body("auto f = [1.5, 2.5 + i]; out[i] = f.size();", "array<float>");
			runs_in_a_body("auto c = ['a', 'b']; out[i] = c.size() + i;", "array<char>");
			runs_in_a_body("auto b = [true, i > 3]; out[i] = b.size();", "array<bool>");
			runs_in_a_body("auto m = {1: \"a\", 2: to_string(i)}; out[i] = m.size() + m[2].size();", "map<int, string>");
			runs_in_a_body("auto m = {\"a\": [1.5], \"b\": [2.5 + i]}; out[i] = m.size();", "map<string, array<float>>");
			runs_in_a_body("string t = \"a b\"; auto m = {\"k\": t.split()}; out[i] = m[\"k\"].size();", "a builtin's result in a literal");
		});

		test("an_object_of_a_library_class_no_body_names_is_a_lanes_to_make_and_copy", [this]() {
			// each on an engine that never made one, in a body that names nothing of the host's, which would prime every bound class. What each builtin
			// method gives is asked of the whole catalog by Parallel Captured's test over BUILTIN_ARITIES (a Debug build asserts an unprimed class)
			runs_in_a_body("string t = \"ab\"; var r = t.reader(); var s = r; out[i] = t.size();", "string.reader");
			runs_in_a_body("utf8_string t = \"ab\"; array<var> held; held.push(t.reader()); out[i] = held.size();", "utf8_string.reader");
			runs_in_a_body("map<string, int> m = {\"a\": i, \"b\": 2}; var last = 0; for (var p : m) { last = p; } out[i] = m.size();", "a pair kept past its map's loop");
			runs_in_a_body("map<int, P> m; m[i] = P(); array<var> held; for (var p : m) { held.push(p); } var again = held; out[i] = again.size();", "pairs in an array");
			for (which w : { which::interp, which::vm, which::vm_reference }) {   // the classes change between two regions of one engine
				auto e = make_for(w, 8);
				e->execute("array<var> pairs = [0, 0, 0, 0, 0, 0, 0, 0];");
				for (int run = 0; run < 3; ++run) {
					const std::string kept = "Kept" + std::to_string(run);
					check_eq(std::string("7"), e->execute("class " + kept + " { int v = 7; " + kept + "() {} " + kept + "(const " + kept + "& o) { v = o.v; } }\nparallel_for (var& out : pairs) { map<int, " + kept +
					                                      "> m; m[1] = " + kept + "(); for (var p : m) { out = p; } }\nto_string(pairs[7].second.v);").to_string(), kept);
				}
			}
		});

		test("an_auto_literal_deduces_every_depth_on_a_lane", [this]() {
			// what the barrier interns (the checker's type for a literal whose leaves it types) and what a worker interns under the
			// region's lock (a var leaf, whose type only the run knows) deduce as the serial loop does, every depth and every class base
			const std::string classes = "class Mammal { int legs = 4; }\nclass Cat : Mammal { }\nclass Dog : Mammal { }\nclass Rock { }\n";
			const std::string head = classes + "array<int> out = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15];\narray<var> kept; kept.resize(16);\n";
			const std::string tail = "\nreflect::type_name(kept[3]) + \" \" + to_string(kept[3]) + \" \" + to_string(out);";
			auto deduces = [&](const std::string& body, const std::string& what, bool raises = false) {
				same_as_serial(head + "parallel_for (int i = 0; i < 16; ++i) { " + body + " }" + tail, what, raises);
			};
			deduces("auto t = [[i, 1], [2]]; kept[i] = t; out[i] = t[0][0] + t.size();", "a nested literal over the index");
			deduces("auto m = {\"a\": [i + 0.5], \"b\": []}; kept[i] = m; out[i] = m.size();", "a map of arrays over the index");
			deduces("var v = i; auto t = [[v], [2]]; kept[i] = t; out[i] = t[0][0];", "a var leaf the run types int");
			deduces("var v = i * 0.5; auto t = [[v]]; kept[i] = t; out[i] = t.size();", "a var leaf the run types float");
			deduces("var v = i; auto t = [[v, 1.5]]; kept[i] = t; out[i] = 1;", "a var leaf whose int meets a float: the serial raise", true);
			deduces("auto p = [Cat(), Dog()]; kept[i] = p; out[i] = p[0].legs + p.size();", "class values: their common base");
			deduces("auto h = [[new Cat(), new Dog()], [new Mammal()]]; kept[i] = h; out[i] = h[0].size() + h[1][0].legs;", "class handles: their common base");
			deduces("var c = i > 7 ? Cat() : Dog(); auto p = [[c], [Cat()]]; kept[i] = p; out[i] = p.size();", "a var class leaf");
			deduces("var rock = Rock(); auto p = [Cat(), rock]; kept[i] = p; out[i] = 1;", "two classes with no common base, one through a var: the serial raise", true);
			deduces("var half = 0.5; auto t = [[1, 2], [half]]; kept[i] = t; out[i] = 1;", "nested scalars a var leaf keeps from unifying: the serial raise", true);
			deduces("auto t = [[], [i]]; kept[i] = t; out[i] = t[1][0];", "an empty literal takes its depth's type");
		});

		test("a_transform_lambda_returning_a_literal_on_a_lane", [this]() {
			// a returned literal is no auto declaration: the declared result converts each element, an auto result stays untyped
			const std::string classes = "class Mammal { int legs = 4; }\nclass Cat : Mammal { }\nclass Dog : Mammal { }\narray<int> out = [0, 1, 2, 3];\n";
			gives_on_every_backend(classes + "array<array<array<int>>> v = parallel_transform(out, [](int x) { return [[x + 1], [2]]; });\n"
			                       "reflect::type_name(v) + \" \" + to_string(v);",
			                       "array<array<array<int>>> [[[1], [2]], [[2], [2]], [[3], [2]], [[4], [2]]]", "a declared result");
			gives_on_every_backend(classes + "auto v = parallel_transform(out, [](int x) { return [[x + 1], [2]]; });\n"
			                       "reflect::type_name(v) + \" \" + reflect::type_name(v[0]) + \" \" + to_string(v);",
			                       "array array [[[1], [2]], [[2], [2]], [[3], [2]], [[4], [2]]]", "an auto result");
			gives_on_every_backend(classes + "auto v = parallel_transform(out, [](int x) { return [Cat(), Dog()]; });\n"
			                       "reflect::type_name(v[0]) + \" \" + to_string(v[3].size() + v[3][1].legs);",
			                       "array 6", "a literal of class values");
			gives_on_every_backend(classes + "array<array<Mammal>> v = parallel_transform(out, [](int x) { return [Cat(), Dog()]; });\n"
			                       "reflect::type_name(v) + \" \" + reflect::type_name(v[2][0]) + \" \" + reflect::type_name(v[2][1]);",
			                       "array<array<Mammal>> Cat Dog", "class values into a declared base");
		});

		test("a_handle_construction_mints_its_weak_ptr_on_a_lane", [this]() {
			runs_in_a_body("weak_ptr<P> wp = make_shared<P>(); out[i] = wp.expired() ? 1 : 2;", "a weak_ptr from make_shared");
			runs_in_a_body("shared_ptr<P> sp = make_shared<P>(); weak_ptr<P> wp = sp; out[i] = wp.lock().v + i;", "a weak_ptr from a shared_ptr");
		});

		test("a_namespaced_host_class_constructs_on_every_lane", [this]() {
			// binary::reader and binary::writer are overload sets a namespace holds: each worker calls its own copy of the set,
			// whose overloads' values no other worker counts
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				const std::string tag = w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference";
				auto e = make_for(w, 8);
				e->execute("array<int> out; out.resize(256); int total = 0;");
				for (int run = 0; run < 20; ++run) {
					const std::string got = e->execute(R"JAI(
parallel_for (int i = 0; i < 256; ++i) { var r = binary::reader(); var b = binary::writer(); var s = binary::reader("ab"); out[i] = r.size() + s.size(); }
total = 0; for (int v : out) { total += v; } total;)JAI").to_string();
					check_eq(std::string("512"), got, tag + " run " + std::to_string(run));
				}
			}
		});

		test("every_builtin_result_type_names_known_types", [this]() {
			// a spelling the barrier cannot resolve goes unwarmed: each class a result names is registered with the library
			auto e = make_for(which::vm, 0);
			const auto& classes = detail::engine_access::get_class_registry(*e).cpp_classes_;
			for (const std::string_view spelling : detail::BUILTIN_RESULT_TYPES) {
				std::string name;
				for (const char c : std::string(spelling) + "<") {
					if (c != '<' && c != '>' && c != ',') {
						name += c;
						continue;
					}
					static const char* const leaves[] = { "", "array", "map", "shared_ptr", "weak_ptr", "var", "string", "utf8_string", "uint8", "int", "float", "bool", "char" };
					bool leaf = false;
					for (const char* known : leaves) { leaf = leaf || name == known; }
					check_true(leaf || classes.count(name) != 0, std::string(spelling) + " names " + name);
					name.clear();
				}
			}
		});
	}
};

}

using parallel_builtin_results_tests = jai::foundry::tests::parallel_builtin_results_tests;
FOUNDRY_REGISTER(parallel_builtin_results_tests)
