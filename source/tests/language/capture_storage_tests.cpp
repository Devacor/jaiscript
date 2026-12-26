#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/vm/vm_compiler.hpp>
#include <map>
#include <sstream>
#include "../case_table.hpp"
#include <filesystem>
#include <fstream>

namespace jai::foundry::tests {

// What a lambda's captures leave in the storage of the names it reads: a program variable stays the program's, read when the
// lambda runs; a captured local keeps its meaning wherever the VM keeps its value
class capture_storage_tests : public suite {
public:
	capture_storage_tests() : suite("Capture Storage") {}

	// the declarations of a parsed program by name: the top level, its namespaces, a top-level block's and a for's, and a function's body
	static void collect_declarations(const statement* s, std::vector<const variable_decl*>& out, std::vector<const destructuring_decl*>& destructures) {
		if (!s) { return; }
		switch (s->get_type()) {
		case node_type::statement_decl: collect_declarations(static_cast<const statement_decl*>(s)->statement.get(), out, destructures); return;
		case node_type::variable_decl: out.push_back(static_cast<const variable_decl*>(s)); return;
		case node_type::destructuring_decl: destructures.push_back(static_cast<const destructuring_decl*>(s)); return;
		case node_type::namespace_decl: for (const auto& d : static_cast<const namespace_decl*>(s)->declarations) { collect_declarations(d.get(), out, destructures); } return;
		case node_type::block_stmt: for (const auto& d : static_cast<const block_stmt*>(s)->declarations) { collect_declarations(d.get(), out, destructures); } return;
		case node_type::for_stmt: collect_declarations(static_cast<const for_stmt*>(s)->initializer.get(), out, destructures); collect_declarations(static_cast<const for_stmt*>(s)->body.get(), out, destructures); return;
		case node_type::function_decl: collect_declarations(static_cast<const function_decl*>(s)->body.get(), out, destructures); return;
		default: return;
		}
	}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };
	struct outcome { std::string text; };

	static outcome run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		outcome result;
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		try { result.text = e->execute(a_script).to_string(); } catch (const std::exception& ex) { result.text = std::string("throw:") + ex.what(); }
		result.text = out->str() + result.text;
		return result;
	}

	// every backend prints and returns the interpreter's text, which is `a_expected`; the vm runs the loop as a block when a_block says so,
	// and the miss lever's misses change nothing
	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script).text;
		check_eq(a_expected, reference, a_what + " (interpreter)");
		const outcome vm = run(backend::vm, a_script);
		check_eq(reference, vm.text, a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script).text, a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script).text, a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every).text, a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	void forge_tests() override {
		// a local a lambda or a reference shares keeps its loops: the block reads it through its cell at the entry and after every call, and the
		// closure sees what the loop wrote and the loop what the closure wrote
		test("a_shared_local_reads_through_its_cell_in_a_block", [this]() {
			struct row { const char* what; const char* code; const char* expected; bool block; };
			const row rows[] = {
				{"[&] made ahead of the loop", "int f() { int total = 0; int bias = 3; auto report = [&](int v) { return v + bias; }; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return report(total); } f();", "15003", true},
				{"[&bias]", "int f() { int total = 0; int bias = 3; auto report = [&bias](int v) { return v + bias; }; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return report(total); } f();", "15003", true},
				{"an arrow after the loop", "int f() { int total = 0; int bias = 3; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } auto later = v => v + bias; return later(total); } f();", "15003", true},
				{"function(...)", "int f() { int total = 0; int bias = 3; var g = function(int v) { return v + bias; }; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return g(total); } f();", "15003", true},
				{"a reference declaration's source", "int f() { int total = 0; int bias = 3; int& r = bias; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return total + r; } f();", "15003", true},
				{"the reference declaration itself", "int f() { int total = 0; int bias = 3; int& r = bias; for (int i = 0; i < 2000; ++i) { total += (i * r) & 15; } return total + r; } f();", "15003", true},
				{"a float, a bound and a step", "float f() { float scale = 0.5; int n = 300; int step = 3; auto k = [&]() { return scale + n + step; }; float s = 0.0; for (int i = 0; i < n; i += step) { s += i * scale; } return s + k(); } f();", "7728.5", true},
				{"a reference parameter bound to a shared local", "int run(int& bias) { int total = 0; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return total; }\n"
				 "int f() { int bias = 3; auto g = [&]() { return bias; }; return run(bias) + g(); } f();", "15003", true},
				{"a reference parameter bound to a plain local", "int run(int& bias) { int total = 0; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return total; }\n"
				 "int f() { int bias = 3; return run(bias) + bias; } f();", "15003", true},
				{"a closure the loop calls writes the local", "int f() { int bias = 1; auto bump = [&]() { bias += 2; }; int total = 0; for (int i = 0; i < 100; ++i) { total += bias; if (i % 10 == 0) { bump(); } } return total * 1000 + bias; } f();", "1180021", true},
				{"a loop inside the closure reads its shared capture", "int f() { int bias = 3; auto sum = [&](int n) { int t = 0; for (int i = 0; i < n; ++i) { t += (i * bias) & 15; } return t; }; int a = sum(2000); bias = 5; return a * 100000 + sum(2000); } f();", "1500015000", true},
				{"a loop inside the closure reads its copied capture", "int f() { int bias = 3; auto sum = [=](int n) { int t = 0; for (int i = 0; i < n; ++i) { t += (i * bias) & 15; } return t; }; bias = 5; return sum(2000); } f();", "15000", true},
				{"a var a closure retypes", "string f() { var x = 1; auto make_text = [&]() { x = \"t\"; }; string r = \"\"; for (int i = 0; i < 4; ++i) { r += to_string(x); if (i == 1) { make_text(); } } return r; } f();", "11tt", false},
				{"a reference parameter bound to an element", "int run(int& bias) { int total = 0; for (int i = 0; i < 2000; ++i) { total += (i * bias) & 15; } return total; }\n"
				 "int f() { array<int> a = [3]; auto g = [&]() { return a[0]; }; return run(a[0]) + g(); } f();", "15003", false},
			};
			for (const row& r : rows) { same_everywhere(r.code, r.expected, r.what); }
		});

		// a loop that writes a local behind its cell writes the cell: the closure a call runs sees the value the loop wrote, the loop the value
		// the closure wrote; two cells over one storage, one of them written, keep that block general and no other
		test("a_block_writes_a_shared_local_through_its_cell", [this]() {
			struct row { const char* what; const char* code; const char* expected; bool block; };
			const row rows[] = {
				{"a compound", "int f() { int count = 0; auto get = [&]() { return count; }; for (int i = 0; i < 1000; ++i) { count += i & 3; } return count + get(); } f();", "3000", true},
				{"increments and a store", "int f() { int n = 0; int last = 0; auto get = [&]() { return n * 1000 + last; }; for (int i = 0; i < 300; ++i) { ++n; n++; last = i * 2; } return get(); } f();", "600598", true},
				{"a float", "float f() { float acc = 0.5; auto get = [&]() { return acc; }; for (int i = 0; i < 100; ++i) { acc += 0.25; } return get(); } f();", "25.5", true},
				{"moves of an element and of a unary", "int f() { int x = 0; int y = 0; array<int> a = [1, 2, 3, 4]; auto get = [&]() { return x * 10000 + y; }; int s = 0; for (int i = 0; i < 400; ++i) { x = a[i & 3]; y = -i; s += x; } return s + get(); } f();", "40601", true},
				{"a closure a call runs reads the value the loop wrote", "int f() { int count = 0; int seen = 0; auto peek = [&]() { seen += count; }; for (int i = 0; i < 100; ++i) { count += 1; if (i % 10 == 9) { peek(); } } return seen * 1000 + count; } f();", "550100", true},
				{"a closure a call runs writes the value the loop reads next", "int f() { int count = 0; auto reset = [&]() { count = 1000; }; int s = 0; for (int i = 0; i < 100; ++i) { count += 1; if (i == 49) { reset(); } s += count; } return s; } f();", "53500", true},
				{"a loop inside the closure writes its capture", "int f() { int total = 0; auto add = [&](int n) { for (int i = 0; i < n; ++i) { total += i & 7; } }; add(100); add(100); return total; } f();", "684", true},
				{"a reference declaration over the local the loop writes", "int f() { int x = 0; int& r = x; auto keep = [&]() { return x; }; int s = 0; for (int i = 0; i < 100; ++i) { x += 1; s += r; } return s + keep(); } f();", "5150", false},
				{"a reference parameter over a global the loop writes", "int G = 0; int run(int& p) { int s = 0; for (int i = 0; i < 100; ++i) { G += 1; s += p; } return s; } int f() { return run(G); } f();", "5050", false},
				{"one argument for two reference parameters", "int run(int& a, int& b) { int s = 0; for (int i = 0; i < 100; ++i) { a += 1; s += b; } return s; } int f() { int x = 0; auto k = [&]() { return x; }; return run(x, x) + k(); } f();", "5150", false},
				{"an aliased loop beside a loop that keeps its block", "int f() { int x = 0; int& r = x; auto keep = [&]() { return x; }; int s = 0; for (int i = 0; i < 100; ++i) { x += 1; s += r; }\n"
				 "int t = 0; for (int i = 0; i < 1000; ++i) { t += (i * x) & 15; } return s * 100000 + t + keep(); } f();", "505006100", true},
			};
			for (const row& r : rows) { same_everywhere(r.code, r.expected, r.what); }
		});

		// the parser's escape marking boxes what a by-reference capture shares: a function's or a top-level block's local, never a program
		// variable, which every lambda reads by name when it runs
		test("a_by_reference_lambda_marks_no_program_variable", [this]() {
			auto e = make_engine();
			auto* symbolizer = detail::engine_access::get_symbolizer(*e);
			auto templates = detail::engine_access::get_registered_template_types(*e);
			const std::string source =
				"int g = 1; namespace ns { int h = 2; } auto [p, q] = [3, 4];\n"
				"void f() { int local = 5; auto a = [&]() { return g + ns::h + p + local; }; auto b = [&g]() { return g; }; auto c = () => q; var d = function() { return g; }; }\n"
				"for (int i = 0; i < 2; ++i) { auto e = [&]() { return i; }; }\n"
				"{ int k = 0; auto m = [&]() { return k; }; }";
			jai::lexer lex(source, symbolizer);
			auto tokens = lex.tokenize();
			jai::parser parsed(tokens, symbolizer, e.get(), templates);
			auto program = parsed.parse();
			check(program.has_value(), "the program parses");
			if (!program.has_value()) { return; }
			std::vector<const variable_decl*> decls;
			std::vector<const destructuring_decl*> destructures;
			for (const auto& d : program.value()) { collect_declarations(d.get(), decls, destructures); }
			auto marked = [&](const char* name) {
				for (const variable_decl* d : decls) { if (d->name == name) { return d->ref_escaping; } }
				check(false, std::string("found ") + name);
				return false;
			};
			check(!marked("g"), "a program variable read by [&], [&g] and function(...) stays unmarked");
			check(!marked("h"), "a namespace variable stays unmarked");
			check(destructures.size() == 1 && std::none_of(destructures[0]->ref_escaping.begin(), destructures[0]->ref_escaping.end(), [](bool b) { return b; }),
				"a program-scope structured binding stays unmarked");
			check(marked("local"), "a function's local a [&] lambda shares is marked");
			check(marked("i"), "a top-level loop's variable a [&] lambda shares is marked");
			check(marked("k"), "a top-level block's local a [&] lambda shares is marked");
		});

		// every by-reference spelling, made in a function and at program scope, reads and writes the program variable itself
		test("a_lambda_reads_a_program_variable_when_it_runs", [this]() {
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"int g = 1; namespace ns { int h = 10; }\n"
				 "array<var> make() { return [[&]() { return g + ns::h; }, [&g]() { return g + ns::h; }, () => g + ns::h, function() { return g + ns::h; }]; }\n"
				 "array<var> fs = make();\n"
				 "fs.push([&]() { return g + ns::h; }); fs.push([&g]() { return g + ns::h; }); fs.push(() => g + ns::h); fs.push(function() { return g + ns::h; });\n"
				 "string r = \"\"; for (auto f : fs) { r += to_string(f()) + \" \"; }\n"
				 "g = 2; ns::h = 20; for (auto f : fs) { r += to_string(f()) + \" \"; } print(r);",
				 "11 11 11 11 11 11 11 11 22 22 22 22 22 22 22 22 "},
				{"int g = 0; void bump() { auto a = [&]() { g += 1; }; auto b = [&g]() { g += 10; }; auto c = () => g += 100; var d = function() { g += 1000; }; a(); b(); c(); d(); }\n"
				 "bump(); bump(); int sum = 0; for (int i = 0; i < 4; ++i) { sum += g; } print(g, \" \", sum);",
				 "2222 8888"},
				{"int g = 3; int loop() { auto later = v => v + g; int total = 0; for (int i = 0; i < 1000; ++i) { total += (i * g) & 15; } return later(total); }\n"
				 "print(loop()); g = 5; print(loop());",
				 "7495\n7505"},
			};
			check_outputs(cases, {}, true);
		});

		test("a_host_global_a_lambda_reads_is_the_hosts_binding_when_it_runs", [this]() {
			auto e = make_engine();
			e->add_global("ctx", script_value(script_int(1), e.get()));
			e->execute("array<var> make() { return [[&]() { return ctx; }, [&ctx]() { return ctx; }, () => ctx, function() { return ctx; }]; }\n"
			           "var hooks = make(); hooks.push([&]() { return ctx; }); hooks.push(() => ctx);");
			const char* read = "int r = 0; for (auto h : hooks) { r = r * 10 + h(); } r;";
			check_eq((int64_t)111111, e->execute(read).as_int());
			e->add_global("ctx", script_value(script_int(5), e.get()));
			check_eq((int64_t)555555, e->execute(read).as_int());
		});

		test("a_unit_run_again_or_another_unit_leaves_each_lambda_its_units_variable", [this]() {
			auto e = make_engine();
			const std::string unit = "int g = 1; array<var> make() { return [[&]() { return g; }, [&g]() { return g; }, () => g, function() { return g; }]; }\n"
			                         "var hooks = make(); hooks.push([&]() { return g; }); hooks.push(() => g);";
			const char* read_hooks = "int r = 0; for (auto h : hooks) { r = r * 10 + h(); } r;";
			const char* read_kept = "int r = 0; for (auto h : kept) { r = r * 10 + h(); } r;";
			e->execute(unit);
			e->execute("g = 3;");
			check_eq((int64_t)333333, e->execute(read_hooks).as_int());
			e->execute("var kept = hooks;");
			e->execute(unit);
			check_eq((int64_t)111111, e->execute(read_kept).as_int());
			check_eq((int64_t)111111, e->execute(read_hooks).as_int());
			e->execute("int g = 100;");
			check_eq((int64_t)111111, e->execute(read_kept).as_int());
		});

		test("a_reloaded_file_updates_the_variable_its_earlier_lambdas_read", [this]() {
			auto e = make_engine();
			const std::filesystem::path file = std::filesystem::temp_directory_path() /
				("jai_capture_storage_reload_" + std::to_string(reinterpret_cast<uintptr_t>(e.get())) + ".jai");
			auto write = [&](const std::string& text) { std::ofstream out(file, std::ios::binary | std::ios::trunc); out << text; };
			write("int g = 1; array<var> make() { return [[&]() { return g; }, [&g]() { return g; }, () => g, function() { return g; }]; }\n"
			      "var hooks = make(); hooks.push([&]() { return g; }); hooks.push(() => g);");
			e->execute_file(file.string());
			const char* read = "int r = 0; for (auto h : hooks) { r = r * 10 + h(); } r;";
			check_eq((int64_t)111111, e->execute(read).as_int());
			write("int g = 2; array<var> make() { return [() => g * 2]; }");
			e->execute_file(file.string());
			check_eq((int64_t)222222, e->execute(read).as_int());
			check_eq((int64_t)4, e->execute("make()[0]()").as_int());
			std::error_code ignored;
			std::filesystem::remove(file, ignored);
		});

		// [&], [=], an arrow and function(...) whose names are all the program's (or their own) capture nothing: each reads, compares,
		// prints and reflects as the [] lambda of the same body does, in a function, a method, a namespace function and a top-level block
		test("a_default_capture_that_takes_nothing_is_a_capture_free_lambda", [this]() {
			const std::string prelude =
				"int G = 4; namespace ns { int H = 30; int nf() { auto f = [&](int x) { return x + H + G; }; return f(1); } }\n"
				"string seen(var a, var b) { var c = a; return reflect::type_of(a) + \" \" + reflect::type_name(a) + \" \" + to_string(a) + \" \" + to_string(a == b) + \" \" +\n"
				"    to_string(a == c) + \" \" + to_string(reflect::fields(a).size()) + \" \" + to_string(reflect::has_method(a, \"use_count\")); }\n";
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"var mk(int k) { if (k == 0) { return [&](int x) { return x + G; }; } if (k == 1) { return [=](int x) { return x + G; }; }\n"
				 "    if (k == 2) { return x => x + G; } if (k == 3) { return function(int x) { return x + G; }; } return [](int x) { return x + G; }; }\n"
				 "for (int k = 0; k < 5; ++k) { auto a = mk(k); auto b = mk(k); print(seen(a, b), \" \", a(1), \" \", b(2)); }",
				 "function function <function> false true 0 false 5 6\n"
				 "function function <function> false true 0 false 5 6\n"
				 "function function <function> false true 0 false 5 6\n"
				 "function function <function> false true 0 false 5 6\n"
				 "function function <function> false true 0 false 5 6"},
				{"void run() { int own = 7; auto f = [&](int x) { int inner = x; return debug::locals(); }; print(f(1)); auto g = [&]() { return G; }; G = 9; print(g()); }\n"
				 "run();",
				 "{\"inner\": 1, \"x\": 1}\n9"},
				{"class C { int n = 2; int twice(int v) { auto f = [&](int x) { return x * 2 + G; }; return f(v); } } print(C().twice(5), \" \", ns::nf());",
				 "14 35"},
				{"{ auto f = [&](int x) { return x + G; }; G = 100; print(f(1)); } auto t = [&]() { return ns::H; }; ns::H = 31; print(t());",
				 "101\n31"},
				{"var f = [&](int x) { return x + G; }; try { f(\"one\"); } catch (e) { print(e); } try { f(1, 2); } catch (e) { print(e); }",
				 "Cannot pass string to parameter 'x' of lambda (declared int)\nlambda expects 1 argument, got 2"},
			};
			check_outputs(cases, prelude, true);
		});

		// the vm mints such a lambda once per node, without a capture environment, as it mints a [] lambda
		test("a_default_capture_that_takes_nothing_mints_no_environment", [this]() {
			auto e = make_default_engine();
			jai::stdlib::register_all(*e);
			e->execute("int G = 4; var mk(int k) { if (k == 0) { return [&](int x) { return x + G; }; } if (k == 1) { return [=](int x) { return x + G; }; }\n"
			           "    if (k == 2) { return x => x + G; } return function(int x) { return x + G; }; }");
			for (int k = 0; k < 4; ++k) {
				const script_value a = e->execute("mk(" + std::to_string(k) + ")");
				const script_value b = e->execute("mk(" + std::to_string(k) + ")");
				const auto* ta = a.as_function().target<jai::script_callable_thunk>();
				const auto* tb = b.as_function().target<jai::script_callable_thunk>();
				check(ta && tb && ta->payload.fn && !ta->payload.fn->closure_env && ta->payload.fn == tb->payload.fn,
					"spelling " + std::to_string(k) + ": one capture-free function per node");
			}
		});

		// such a site hands its last function out again only while no one else has it: two living closures are never one function
		test("a_capture_free_lambda_made_again_is_another_function_while_the_last_one_lives", [this]() {
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"function<int(int)> site() { return [](int x) { return x + 1; }; }\n"
				 "string pass() { auto a = site(); auto b = site(); string s = `${a == b} ${a == a} ${a(1)} ${b(2)}`; { auto c = site(); s += ` ${c == a} ${c == b} ${c(3)}`; } return s; }\n"
				 "print(pass()); print(pass());",
				 "false true 2 3 false false 4\nfalse true 2 3 false false 4"},
				{"map<function<int(int)>, int> m; void fill(int n) { for (int i = 0; i < n; ++i) { m[[](int x) { return x * 2; }] = i; } }\n"
				 "void drop(int n) { for (int i = 0; i < n; ++i) { auto f = [](int x) { return x; }; m[f] = i; m.erase(f); } }\n"
				 "drop(3); print(m.size()); fill(3); print(m.size()); m.clear(); fill(2); print(m.size());",
				 "0\n3\n2"},
				{"int down(int n, function<int(int)> g) { if (n == 0) { return g(0); } int at = down(n - 1, [](int x) { return x + 10; }); return at + g(n); }\n"
				 "print(down(5, [](int x) { return x; }), \" \", down(5, [](int x) { return x; }));",
				 "65 65"},
				{"int nested(int n) { array<int> ns = [1, 2, 3]; return n == 0 ? 0 : (ns.some(x => x == 3 && nested_again(x - 3) == 0) ? nested(n - 1) + 1 : 0); }\n"
				 "int nested_again(int n) { return nested(n); } print(nested(4), \" \", nested(2));",
				 "4 2"},
				// a closure ends where the site lands, and the object only it held runs the site again as it dies
				{"array<function<int(int)>> kept; int sum = 0; class Last { int n; Last(int a) { n = a; } ~Last() { pass(n); } }\n"
				 "function<int(int)> held(int n) { auto o = make_shared<Last>(n); return [o](int x) { return x + o.n; }; }\n"
				 "int apply(function<int(int)> f, int v) { return f(v); }\n"
				 "void pass(int n) { for (int i = 0; i < 2; ++i) { if (n > 0) { sum += apply(held(n - 1), 1); } kept.push([](int x) { return x + 1; }); sum += kept[kept.size() - 1](1); } }\n"
				 "pass(2); bool twins = false; for (int i = 0; i < kept.size(); ++i) { for (int j = 0; j < i; ++j) { twins = twins || kept[i] == kept[j]; } } print(kept.size(), \" \", twins, \" \", sum);",
				 "14 false 36"},
			};
			check_outputs(cases, {}, true);
			for (int engines = 0; engines < 2; ++engines) {   // the function a site keeps dies with its engine's program, one the host holds after it
				script_value outlives(std::monostate{}, nullptr);
				auto gone = make_engine();
				gone->execute("function<int(int)> site() { return [](int x) { return x + 1; }; } int s = 0; for (int i = 0; i < 4; ++i) { s += site()(i); }");
				check_eq((int64_t)10, gone->execute("s;").as_int());
				outlives = gone->execute("site();");
				check_eq((int64_t)3, gone->execute("site()(2);").as_int());
				gone.reset();
				check_true(outlives.is_function());
			}
			auto e = make_engine();
			const std::string head = "function<int(int)> site() { return [](int x) { return x + ";
			e->execute(head + "1; }; }\nint twice() { return site()(1) * 10 + site()(2); }\nint before = twice() + twice(); auto kept = site();");
			e->execute(head + "5; }; }");
			check_eq((int64_t)46672, e->execute("(before * 100 + twice()) * 10 + kept(1);").as_int());
		});

		// a body that makes a lambda keeps its lazy frame unless it shares a local (the frame's exit checks the shared cells): copies come from
		// slots, an instance from the method frame's receiver, every other name from the scope the frame stands in
		test("a_lambda_reading_no_frame_environment_leaves_its_body_lazy", [this]() {
			auto e = make_default_engine();
			auto* symbolizer = detail::engine_access::get_symbolizer(*e);
			auto templates = detail::engine_access::get_registered_template_types(*e);
			const std::string source =
				"int G = 1;\n"
				"class C { int n = 2;\n"
				"  auto plain() { return []() { return G; }; }\n"
				"  auto listed(int k) { return [k]() { return k + G; }; }\n"
				"  auto defaulted() { return [=]() { return n; }; }\n"
				"  auto self() { return [this]() { return n; }; }\n"
				"  auto weak() { return [weak_this]() { return weak_this.expired(); }; }\n"
				"}\n"
				"auto copies(int k) { return [=]() { return k + G; }; }\n"
				"auto arrows(int k) { auto t = 3; return x => x + G; }\n"
				"auto inits(int k) { return [j = k]() { return j; }; }\n";
			jai::lexer lex(source, symbolizer);
			auto tokens = lex.tokenize();
			jai::parser parsed(tokens, symbolizer, e.get(), templates);
			auto program = parsed.parse();
			check(program.has_value(), "the program parses");
			if (!program.has_value()) { return; }
			std::map<std::string, bool> needs;
			auto compile = [&](const function_decl& fn) {
				jai::vm::vm_compiler compiler(symbolizer);
				compiler.register_source(true);
				needs[std::string(fn.name)] = compiler.compile_callable(fn.name, fn.parameters, fn.body, fn.local_count)->needs_frame_env;
			};
			for (const auto& d : program.value()) {
				if (d->get_type() == node_type::function_decl) { compile(*std::static_pointer_cast<function_decl>(d)); }
				if (d->get_type() == node_type::class_decl) {
					for (const auto& m : std::static_pointer_cast<class_decl>(d)->members) {
						if (m.declaration && m.declaration->get_type() == node_type::function_decl) { compile(*std::static_pointer_cast<function_decl>(m.declaration)); }
					}
				}
			}
			check(!needs["plain"], "a [] lambda in a method");
			check(!needs["listed"], "a listed copy in a method");
			check(!needs["defaulted"], "a default capture in a method takes the receiver");
			check(!needs["self"], "[this]");
			check(!needs["weak"], "[weak_this]");
			check(!needs["copies"], "a default copy outside every class");
			check(!needs["arrows"], "an arrow function reading the program's names");
			check(!needs["inits"], "an init-capture");
		});

		// a use in a lambda is the lambda's own variable where one of the name is in scope there, and the enclosing one's before, after and
		// in that variable's initializer
		test("a_lambdas_own_variable_leaves_the_captured_one_of_its_name", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"void f() { int n = 1; auto g = [n]() { { int n = 2; print(n); } return n; }; print(g()); } f();", "2\n1"},
				{"void f() { int n = 1; auto g = [=]() { { int n = 2; print(n); } return n; }; print(g()); } f();", "2\n1"},
				{"void f() { int n = 1; auto g = [&]() { { int n = 2; print(n); } n += 10; return n; }; print(g()); print(n); } f();", "2\n11\n11"},
				{"void f() { int n = 1; auto g = [&n]() { { int n = 2; print(n); } n += 10; return n; }; print(g()); print(n); } f();", "2\n11\n11"},
				{"void f() { int n = 1; auto g = [m = n]() { { int m = 2; print(m); } return m; }; print(g()); } f();", "2\n1"},
				{"void f() { int a = 0; int n = 1; auto g = [=]() { { int n = 2; print(n); } return n; }; print(g(), a); } f();", "2\n10"},
				{"void f(int n) { auto g = [=]() { { int n = 2; print(n); } return n; }; print(g()); } f(1);", "2\n1"},
				{"void f() { int n = 1; auto g = () => { { int n = 2; print(n); } return n; }; print(g()); } f();", "2\n1"},
				{"void f() { int n = 1; print([&]() { { int n = 2; print(n); } return n; }()); } f();", "2\n1"},
				{"int run(function<int()> h) { return h(); } void f() { int n = 1; print(run([&]() { { int n = 2; print(n); } return n; })); } f();", "2\n1"},
				{"void f() { int i = 7; auto g = [=]() { for (int i = 0; i < 2; ++i) {} return i; }; print(g()); } f();", "7"},
				{"void f() { int i = 7; auto g = [=]() { for (int i : [1, 2]) {} return i; }; print(g()); } f();", "7"},
				{"void f() { int e = 1; auto g = [=]() { try { throw 5; } catch (e) { print(e); } return e; }; print(g()); } f();", "5\n1"},
				{"void f() { int x = 1; auto g = [=]() { { auto [x, y] = [5, 6]; print(x + y); } return x; }; print(g()); } f();", "11\n1"},
				{"coroutine void t() { int n = 1; auto g = [=]() { { int n = 2; } return n; }; yield g(); } for (auto v : t()) { print(v); }", "1"},
				{"void f() { int n = 1; auto g = [&]() { int s = 0; for (int n = 0; n < 4; ++n) { s += n; } return n; }; print(g()); } f();", "1"},
				{"void f() { int n = 1; auto g = [&]() { { int n = 5; } n = 9; }; g(); print(n); } f();", "9"},
				{"void f() { int n = 1; auto g = [&]() { int r = n; { int n = 5; } return r; }; print(g()); } f();", "1"},
				{"void f() { int n = 1; auto g = [&]() { { int n() { return 5; } print(n()); } return n; }; print(g()); } f();", "5\n1"},
				{"{ int n = 1; auto g = [&]() { { int n() { return 5; } print(n()); } return n; }; print(g()); }", "5\n1"},
				{"void f() { int n = 1; auto g = [&]() { int n = 2; { int n() { return 5; } print(n()); } return n; }; print(g(), n); } f();", "5\n21"},
				{"{ int n = 1; auto g = [n]() { { int n = 2; print(n); } return n; }; print(g()); }", "2\n1"},
				{"{ int n = 1; auto g = [=]() { { int n = 2; print(n); } return n; }; print(g()); }", "2\n1"},
				{"{ int n = 1; auto g = [&]() { { int n = 2; print(n); } n += 10; return n; }; print(g()); print(n); }", "2\n11\n11"},
				{"{ int n = 1; auto g = [m = n]() { { int m = 2; print(m); } return m; }; print(g()); }", "2\n1"},
			}, {}, true);
			check_outputs(std::vector<std::pair<std::string, std::string>>{   // the variable's own initializer reads the one around it
				{"void f() { int n = 1; auto g = [=]() { int r = 0; { int n = n + 1; r = n; } return r; }; print(g()); } f();", "2"},
				{"{ int n = 1; auto g = [=]() { int r = 0; { int n = n + 1; r = n; } return r; }; print(g()); }", "2"},
				{"void f() { int n = 1; auto g = [&]() { int m = n; { auto& n = n; n = 7; } return m; }; print(g(), n); } f();", "17"},
				{"{ int n = 1; auto g = [&]() { { auto& n = n; n = 7; } }; g(); print(n); }", "7"},
			}, "[[warn_mode]]; ", true);
			check_outputs(std::vector<std::pair<std::string, std::string>>{   // a field, and a constructor's parameter in its initializer list
				{"class C { int k = 3; int m() { auto g = [=]() { { int k = 9; } return k; }; return g(); } } print(C().m());", "3"},
				{"class C { static int k = 3; static int m() { auto g = [=]() { { int k = 9; } return k; }; return g(); } } print(C::m());", "3"},
				{"class C { function<int()> k; C(int n) : k([=]() { { int n = 4; } return n; }) {} } print(C(3).k());", "3"},
				{"int n = 1; auto g = []() { { int n = 2; print(n); } return n; }; print(g());", "2\n1"},
			}, {}, true);
		});

		test("a_lambda_in_a_lambda_takes_the_variable_in_scope_where_it_stands", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"void f() { int n = 1; auto g = [=]() { auto h = [=]() { { int n = 5; } return n; }; return h(); }; print(g()); } f();", "1"},
				{"void f() { int n = 1; auto g = [=]() { { int n = 5; print(n); } auto h = [=]() { return n; }; return h(); }; print(g()); } f();", "5\n1"},
				{"void f() { int n = 1; auto g = [=]() { { int n = 5; print(n); } auto h = [n]() { return n; }; return h(); }; print(g()); } f();", "5\n1"},
				{"void f() { int n = 1; auto g = [=]() { { int n = 5; print(n); } auto h = [m = n]() { return m; }; return h(); }; print(g()); } f();", "5\n1"},
				{"void f() { int n = 1; auto g = [n]() { { int n = 5; auto h = [&]() { n += 1; return n; }; print(h()); } auto h = [&]() { return n; }; return h(); }; print(g()); } f();", "6\n1"},
				{"void f() { int n = 1; auto g = [&]() { { int n = 5; auto h = [&]() { return n; }; print(h()); } auto h = [&]() { n += 1; return n; }; return h(); }; print(g(), n); } f();", "5\n22"},
				{"{ int n = 1; auto g = [=]() { { int n = 5; auto h = [=]() { return n; }; print(h()); } auto h = [=]() { return n; }; return h(); }; print(g()); }", "5\n1"},
				{"void f() { int n = 1; auto g = [&]() { auto h = [&]() { auto k = [&]() { { int n = 9; } n += 2; return n; }; return k(); }; return h(); }; print(g(), n); } f();", "33"},
				{"void f() { int n = 1; { int n = 2; auto g = [=]() { return n; }; print(g()); } auto g = [=]() { return n; }; print(g()); } f();", "2\n1"},
			}, {}, true);
		});

		test("a_write_after_a_lambda_holds_the_variable_by_reference_reaches_the_lambda", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"void t() { int k = 7; f = [&k]() { return k; }; k = 20; } t(); print(f());", "20"},
				{"void t() { int k = 7; f = [&]() { return k; }; k += 13; } t(); print(f());", "20"},
				{"void t() { int k = 7; f = () => k; ++k; } t(); print(f());", "8"},
				{"void t(int k) { f = [&]() { return k; }; k = 20; } t(1); print(f());", "20"},
				{"{ int k = 7; f = [&k]() { return k; }; k = 20; } print(f());", "20"},
				{"void t() { array<int> k = [7]; f = [&k]() { return k.size(); }; k.push(3); } t(); print(f());", "2"},
				{"{ K k; f = [&k]() { return k.n; }; k.n = 3; } print(f());", "3"},
				{"void t() { int k = 7; f = [&]() { return [&]() { return k; }(); }; k = 20; } t(); print(f());", "20"},
				{"array<var> fs = []; void t() { int k = 1; fs.push([&k]() { return k; }); k += 10; } t(); print(fs[0]());", "11"},
				{"class H { var cb; } H h; void t() { int k = 1; h.cb = () => k; k = 5; } t(); print(h.cb());", "5"},
				{"void t() { for (int i = 0; i < 3; ++i) { int k = i; f = [&]() { return k; }; k += 20; } } t(); print(f());", "22"},
				{"void t() { int k = 7; f = [&k]() { k += 1; return k; }; k = 20; } t(); print(f(), f());", "2122"},
			}, "class K { int n = 0; } function<int()> f = null;\n");
		});

		test("a_parallel_body_in_a_lambda_reads_the_enclosing_functions_variable", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"void f() { int n = 4; array<int> r = [0, 0]; auto g = [=](array<int>& out) { parallel_for (auto& x : out) { x = n; } }; g(r); print(r[0] + r[1]); } f();", "8"},
				{"void f() { int n = 4; array<int> r = [0, 0]; auto g = [&]() { { int n = 9; } parallel_for (auto& x : r) { x = n; } }; g(); print(r[0] + r[1]); } f();", "8"},
				{"void f() { int n = 4; array<int> r = [0, 0]; auto g = [&]() { int k = 2; parallel_for (auto& x : r) { { int n = 9; x = n; } x += n * k; } }; g(); print(r[0] + r[1]); } f();", "34"},
				{"void f() { int n = 4; array<int> r = [0, 0]; auto g = [&r]() { parallel_for (auto& x : r) { x = n; } }; g(); } f();",
				 "ERROR lambda capture list does not capture enclosing local 'n'; name it or use [=] or [&]"},
			}, {}, true);
		});

		// a default runs in the call it is left out of: a default capture admits the names it reads as it does the body's
		test("a_default_capture_admits_what_a_default_argument_reads", [this]() {
			check_outputs(std::vector<std::pair<std::string, std::string>>{
				{"class C { int k = 6; int m() { auto g = [=](int a, int b = k) { return a * 10 + b; }; return g(1); } } print(C().m());", "16"},
				{"class C { int k = 6; int m() { auto g = [&](int a, int b = k) { return a * 10 + b; }; k = 7; return g(1); } } print(C().m());", "17"},
				{"class C { static int k = 6; static int m() { auto g = [=](int a, int b = k) { return a * 10 + b; }; return g(1); } } print(C::m());", "16"},
				{"class C { static int k = 6; static int m() { auto g = [](int a, int b = k) { return a * 10 + b; }; return g(1); } } print(C::m());", "16"},
				{"int k = 6; void f() { auto g = [=](int a, int b = k) { return a * 10 + b; }; k = 8; print(g(1)); } f();", "18"},
			}, {}, true);
		});

		test("a_lazy_frame_makes_its_lambdas_as_an_environment_frame_did", [this]() {
			const std::string prelude =
				"int G = 10;\n"
				"class T { int v = 0; T(int a) { v = a; } T(const T& o) { v = o.v; print(\"copy \", v); } ~T() { print(\"dtor \", v); } }\n";
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"class C { int n = 3; int f(int k) { auto g = [](int x) { return x * 2 + G; }; return g(k) + n; } }\n"
				 "C c = C(); int s = 0; for (int i = 0; i < 4; ++i) { s += c.f(i); } print(s);",
				 "64"},
				{"var mk(int d) { if (d == 0) { return [=]() { return d + G; }; } var inner = mk(d - 1); return [=]() { return inner() + d; }; }\n"
				 "var f = mk(5); G = 20; print(f(), \" \", mk(2)());",
				 "35 23"},
				{"namespace ns { int H = 4; int f(int k) { auto g = [=](int x) { return x + k + H; }; H = 5; return g(1); } } print(ns::f(2));",
				 "8"},
				{"{ int base = 5; auto f = [=](int x) { auto g = [=](int y) { return y + base; }; return g(x); }; print(f(1)); print(f(2)); }",
				 "6\n7"},
				{"coroutine int gen(int n) { for (int i = 0; i < n; ++i) { auto f = [=]() { return i * 10 + G; }; yield f(); } }\n"
				 "string r = \"\"; for (auto v : gen(3)) { r += to_string(v) + \" \"; } print(r);",
				 "10 20 30 "},
				{"int f() { T t = T(1); auto g = [=]() { return t.v; }; return g(); } print(f()); print(\"after\");",
				 "copy 1\ndtor 1\ndtor 1\n1\nafter"},
				{"var keep; void f(int k) { T t = T(k); keep = [t]() { return t.v; }; } f(4); print(\"made\"); print(keep()); keep = null; print(\"dropped\");",
				 "copy 4\ndtor 4\nmade\n4\ndtor 4\ndropped"},
			};
			check_outputs(cases, prelude, true);
		});

		// a lambda made in a method on a lazy frame takes the receiver the frame holds: it reaches the instance's fields, private ones
		// included, its methods and its bases' members as an environment frame's lambda does, and keeps or drops the instance alike
		test("a_lambda_made_in_a_lazy_method_takes_the_receiver", [this]() {
			const std::string prelude =
				"int G = 100;\n"
				"class Base { int b = 1; int twice(int x) { return x * 2; } }\n"
				"class Task : Base { private: int secret = 7; public: int n = 0; string name = \"t\";\n"
				"  Task(string s) { name = s; }\n"
				"  ~Task() { print(\"gone \", name); }\n"
				"  int bump() { n += 1; return n; }\n"
				"  var all() { return [&](int k) { n += k; return n + secret + b + G + twice(k); }; }\n"
				"  var eq() { return [=]() { return n * 10 + secret; }; }\n"
				"  var self() { return [this]() { return bump() + secret; }; }\n"
				"  var weak() { return [weak_this]() { return weak_this.expired() ? -1 : weak_this.lock().n; }; }\n"
				"  var inits(int k) { return [k = k * 3, this]() { return k + n; }; }\n"
				"  var arrow() { return x => x + n + secret; }\n"
				"  var nested() { return [&]() { auto inner = [&](int y) { return y + n + b; }; return inner(5); }; }\n"
				"  int loop() { auto step = [&]() { return n += 2; }; int s = 0; while (n < 20) { s += step(); } return s; }\n"
				"  static var maker() { return [](int x) { return x + G; }; }\n"
				"}\n";
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"{ Task t = Task(\"a\"); var f = t.all(); print(f(1), \" \", f(2), \" \", t.n); }", "111 115 3\ngone a"},
				{"{ Task t = Task(\"a\"); var e = t.eq(); t.n = 5; print(e(), \" \", t.self()(), \" \", t.n); }", "57 13 6\ngone a"},
				{"var w; { auto t = new Task(\"b\"); t.n = 4; w = t.weak(); print(w()); } print(w());", "4\ngone b\n-1"},
				{"var s; { auto t = new Task(\"c\"); s = t.self(); } print(\"held\"); print(s()); s = null; print(\"dropped\");", "held\n8\ngone c\ndropped"},
				{"{ Task t = Task(\"d\"); t.n = 2; print(t.inits(4)(), \" \", t.arrow()(1), \" \", t.nested()(), \" \", t.loop(), \" \", Task::maker()(1)); }", "14 10 8 108 101\ngone d"},
			};
			check_outputs(cases, prelude, true);
			const std::vector<std::pair<std::string, std::string>> more = {
				{"class P { private: int p = 1; protected: int q = 2; public: int r = 3; var get_p() { return [&]() { return p; }; } }\n"
				 "class D : P { var f() { return [&]() { return q + r; }; } var g() { return [&]() { return p; }; } }\n"
				 "D d = D(); print(d.f()(), \" \", d.get_p()(), \" \", d.g()());", "5 1 1"},
				{"class C3 { int v = 0; var cb; C3() { cb = [this]() { return v + 1; }; } } auto c = new C3(); c.v = 4; print(c.cb());", "5"},
				{"class S { static int k = 3; static var mk() { return [&](int x) { return x + k; }; } } print(S::mk()(1));", "4"},
				{"class Q { int n = 2; coroutine int gen() { for (int i = 0; i < 3; ++i) { auto f = [&]() { return n * 10 + i; }; yield f(); } } }\n"
				 "Q q = Q(); string r = \"\"; for (auto v : q.gen()) { r += to_string(v) + \" \"; } print(r);", "20 21 22 "},
				{"class V { int x = 1; V operator+(V o) { auto k = [=]() { return x + o.x; }; V r = V(); r.x = k(); return r; } } V a = V(); V b = V(); b.x = 5; print((a + b).x);", "6"},
				{"class W { int n = 0; var keep; void arm() { keep = [&]() { n += 1; return n; }; } } W w = W(); w.arm(); w.keep(); w.keep(); print(w.n, \" \", w.keep());", "2 3"},
			};
			check_outputs(more, {}, true);
		});
	}
};

}

using capture_storage_tests = jai::foundry::tests::capture_storage_tests;
FOUNDRY_REGISTER(capture_storage_tests)
