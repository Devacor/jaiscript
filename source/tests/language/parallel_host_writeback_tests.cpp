#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/math/adapter.hpp>
#include <jaiscript/stdlib/atomic.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <utility>
#include <vector>

using namespace jai;
using namespace jai::foundry;

// A C++ T& in a parallel body: what the body made and its own element take the write, as in the plain loop; enclosing state is refused
namespace parallel_writeback_hosts {
	struct spot { float x = 0, y = 0; };
	inline void touch(int64_t& a) { a += 10; }
	inline void touch(std::string& a) { a += "+"; }
	inline void touch(std::vector<int64_t>& a) { a.push_back(int64_t(a.size())); }
	inline void touch(spot& a) { a.x += 10; }
	struct pen {
		int64_t n = 0;
		pen() = default;
		explicit pen(int64_t& a_seed) : n(a_seed) { touch(a_seed); }
		explicit pen(std::string& a_seed) : n(int64_t(a_seed.size())) { touch(a_seed); }
		explicit pen(std::vector<int64_t>& a_seed) : n(int64_t(a_seed.size())) { touch(a_seed); }
		explicit pen(spot& a_seed) : n(int64_t(a_seed.x)) { touch(a_seed); }
		template <class A> void mark(A& a) { touch(a); ++n; }
	};
}
JAI_BIND_VEC2((parallel_writeback_hosts::spot), x, y)

namespace jai::foundry::tests {

class parallel_host_writeback_tests : public suite {
public:
	parallel_host_writeback_tests() : suite("Parallel Host Writeback") {}

	static std::string run_on(backend_type a_backend, const std::string& a_script, size_t a_workers) {
		using namespace parallel_writeback_hosts;
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_backend);
		stdlib::register_all(*e);
		stdlib::register_atomics(*e);
		e->execution_budget(20.0);
		if (a_workers) { e->parallel_thread_count(a_workers); }
		dynamic_binder<pen> bound(*e, "Pen");
		bound.constructor<>().property("n", &pen::n);
		const auto each = [&]<class A>(A*) {
			e->add_function("put", [](A& a) { touch(a); });
			e->add_function("tools::put", [](A& a) { touch(a); });
			e->add_function("*", [](pen& a_self, A& a) { touch(a); return ++a_self.n; });
			bound.template constructor<A&>().method("mark", &pen::mark<A>).method("+=", [](pen& a_self, A& a) -> pen& { a_self.mark(a); return a_self; });
			bound.method("-", [](pen& a_self, A& a) { touch(a); return ++a_self.n; });
		};
		each(static_cast<int64_t*>(nullptr));
		each(static_cast<std::string*>(nullptr));
		each(static_cast<std::vector<int64_t>*>(nullptr));
		each(static_cast<spot*>(nullptr));
		bound.static_method("dip", [](int64_t& a) { touch(a); });
		bound.method("mix", [](pen& a_self, int64_t& a) { touch(a); ++a_self.n; }).method("mix", [](pen& a_self, const std::string& a) { a_self.n += int64_t(a.size()); });
		bound.method("read", [](pen& a_self, const int64_t& a, int64_t b) { a_self.n += a + b; });
		bound.method("%", [](pen& a_self, const int64_t& a) { return a_self.n + a; }).method("^", [](pen& a_self, int64_t a) { return a_self.n + a; });
		bound.method("|", [](pen& a_self, int64_t& a) { touch(a); return ++a_self.n; }).method("|", [](pen& a_self, const std::string& a) { return a_self.n + int64_t(a.size()); });
		bound.build();
		e->add_function("peek", [](const int64_t& a, int64_t b) { return a + b; });
		e->add_function("either", [](int64_t& a) { touch(a); return a; });
		e->add_function("either", [](const std::string& a) { return int64_t(a.size()); });
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string replaced(std::string a_text, const std::string& a_name, const std::string& a_by) {
		for (size_t at = 0; (at = a_text.find(a_name, at)) != std::string::npos; at += a_by.size()) { a_text.replace(at, a_name.size(), a_by); }
		return a_text;
	}

	std::string failed;   // every row that is wrong, not the first alone
	void note(bool a_right, const std::string& a_said) { if (!a_right) { failed += "\n      " + a_said; } }
	void settle() { const std::string all = std::exchange(failed, {}); check(all.empty(), all); }

	void as_the_plain_loop(const std::string& a_program, const std::string& a_what) {
		const std::string expected = run_on(backend_type::interpreter, replaced(a_program, "parallel_for", "for"), 0);
		note(expected.find("throw:") == std::string::npos, a_what + ", the plain loop: " + expected);
		for (const size_t workers : {size_t{1}, size_t{2}, size_t{8}}) {
			for (const backend_type backend : {backend_type::interpreter, backend_type::vm}) {
				const std::string got = run_on(backend, a_program, workers);
				note(got == expected, a_what + (backend == backend_type::vm ? " (vm, " : " (interpreter, ") + std::to_string(workers) + " workers): " + got + ", not " + expected);
			}
		}
	}

	void refused(const std::string& a_program, const std::string& a_text, const std::string& a_what) {
		for (const size_t workers : {size_t{1}, size_t{2}, size_t{8}}) {
			for (const backend_type backend : {backend_type::interpreter, backend_type::vm}) {
				const std::string got = run_on(backend, a_program, workers);
				note(got.find(a_text) != std::string::npos, a_what + (backend == backend_type::vm ? " (vm, " : " (interpreter, ") + std::to_string(workers) + " workers): " + got);
			}
		}
	}

	void forge_tests() override {
		struct use { const char* name; const char* spelled; };
		static const use uses[] = {{"a function", "put(@);"}, {"a namespace's function", "tools::put(@);"}, {"a method", "Pen p = Pen(); p.mark(@);"}, {"a construction", "Pen p = Pen(@);"},
		                           {"new", "auto p = new Pen(@);"}, {"a member operator", "Pen p = Pen(); p += @;"}, {"an operator with a result", "Pen p = Pen(); int r = p - @;"},
		                           {"through a var", "var p = Pen(); p.mark(@); p += @;"}};
		struct kind { const char* type; const char* start; };
		static const kind kinds[] = {{"int", "i"}, {"string", "to_string(i)"}, {"array<int>", "[i, i]"}, {"math::vec2", "math::vec2(i, 0)"}};
		static const std::string loops = "array<int> idx; for (int i = 0; i < 24; ++i) { idx.push(i); } ";

		test("what_the_body_made_takes_the_write", [this]() {
			for (const kind& k : kinds) {
				const std::string t = k.type, i = k.start, out = "array<" + t + "> out; for (int i = 0; i < 24; ++i) { out.push(" + i + "); } ";
				for (const use& u : uses) {
					const std::string what = t + ", " + u.name;
					as_the_plain_loop(loops + out + "parallel_for (int i : idx) { " + t + " k = " + i + "; " + replaced(u.spelled, "@", "k") + " out[i] = k; } to_json(out)", what + ", a local");
					as_the_plain_loop(loops + out + "parallel_for (auto& x : out) { " + replaced(u.spelled, "@", "x") + " } to_json(out)", what + ", its element");
				}
				const std::string box = "class Box { " + t + " v; Box(int i) { v = " + i + "; } void go() { put(v); Pen p = Pen(); p += v; } } ";
				as_the_plain_loop(box + loops + out + "parallel_for (int i : idx) { Box b = Box(i); put(b.v); b.go(); out[i] = b.v; } to_json(out)", t + ", a field of an object of its own");
				as_the_plain_loop(loops + out + "parallel_for (int i : idx) { array<" + t + "> xs = [" + i + "]; put(xs[0]); Pen p = Pen(); p.mark(xs[0]); out[i] = xs[0]; } to_json(out)", t + ", an element of its own array");
				as_the_plain_loop(loops + out + t + " work(int i) { " + t + " k = " + i + "; " + t + "& r = k; put(r); return k; } parallel_for (int i : idx) { out[i] = work(i); } to_json(out)", t + ", in a function the body calls");
			}
			as_the_plain_loop(loops + "parallel_for (auto& x : idx) { Pen::dip(x); int k = x; Pen::dip(k); x += k; } to_json(idx)", "a static");
			settle();
		});

		test("enclosing_state_is_refused", [this]() {
			for (const kind& k : kinds) {
				const std::string t = k.type;
				for (const use& u : uses) {
					refused(loops + "int i = 1; " + t + " g = " + k.start + "; parallel_for (int j : idx) { " + replaced(u.spelled, "@", "g") + " }",
					        "argument passes enclosing state 'g' by reference (captured reads are read-only)", t + ", " + u.name);
				}
			}
			refused(loops + "int g = 1; parallel_for (int j : idx) { Pen p = Pen(); int r = p * g; }", "argument passes enclosing state 'g' by reference (captured reads are read-only)", "a registered operator");
			refused(loops + "int g = 1; parallel_for (int j : idx) { Pen::dip(g); }", "argument passes enclosing state 'g' by reference (captured reads are read-only)", "a static");
			refused(loops + "array<int> xs = [1, 2]; parallel_for (int j : idx) { Pen p = Pen(); p += xs[0]; }", "argument passes enclosing state 'xs' by reference (captured reads are read-only)", "an element");
			settle();
		});

		// a script class over a C++ one: its initializer list hands the T& on
		test("a_base_constructor_writes_what_the_body_made", [this]() {
			for (const kind& k : kinds) {
				const std::string t = k.type, i = k.start, out = "array<" + t + "> out; for (int i = 0; i < 24; ++i) { out.push(" + i + "); } ";
				const std::string over = "class D : Pen { D(" + t + "& k) : Pen(k) { } } class V : Pen { " + t + " kept; V(" + t + " k) : Pen(k) { kept = k; } } class E : D { E(" + t + "& k) : D(k) { } } ";
				as_the_plain_loop(over + loops + out + "parallel_for (int i : idx) { " + t + " k = " + i + "; D d(k); E e(k); V v(k); out[i] = v.kept; } to_json(out)", t + ", a local");
				as_the_plain_loop(over + loops + out + "parallel_for (auto& x : out) { D d(x); auto e = new E(x); } to_json(out)", t + ", its element");
				as_the_plain_loop(over + loops + out + "int i = 3; " + t + " g = " + i + "; parallel_for (int j : idx) { V v(g); out[j] = v.kept; } to_json(out) + to_json(g)", t + ", enclosing state by value");
				refused(over + loops + "int i = 1; " + t + " g = " + i + "; parallel_for (int j : idx) { D d(g); }", "argument passes enclosing state 'g' to reference parameter 'k' of 'D', which writes it", t + ", one level");
				refused(over + loops + "int i = 1; " + t + " g = " + i + "; parallel_for (int j : idx) { auto e = new E(g); }", "argument passes enclosing state 'g' to reference parameter 'k' of 'E', which writes it", t + ", two levels");
				refused("int i = 1; " + t + " g = " + i + "; class G : Pen { G() : Pen(g) { } } " + loops + "parallel_for (int j : idx) { G d; }", "argument passes enclosing state 'g' by reference (captured reads are read-only)", t + ", a global the list names");
			}
			refused("class S : Pen { static int count = 1; S() : Pen(count) { } } " + loops + "parallel_for (int j : idx) { S s; }", "parallel_for: ", "a static the list names");
			as_the_plain_loop("int g = 5; class R : Pen { R(int k) : Pen(k) { } R() : this(g) { } } " + loops + "parallel_for (auto& x : idx) { R r; x += r.n; } to_json(idx) + to_json(g)", "a delegation that reads a global");
			settle();
		});

		// A gap: no worker has the engine's operator table, so a registered operator raises there on what the body owns too
		test("a_registered_operator_raises_in_a_worker", [this]() {
			refused(loops + "parallel_for (int i : idx) { Pen p = Pen(); int k = i; int r = p * k; }", "Invalid operands for * operator", "its operand a local");
			settle();
		});

		test("enclosing_state_that_is_only_read_is_admitted", [this]() {
			const std::string start = loops + "int g = 3; string s = \"abc\"; array<int> out; for (int i = 0; i < 24; ++i) { out.push(0); } ";
			as_the_plain_loop(start + "parallel_for (int i : idx) { out[i] = peek(g, g); } to_json(out)", "a const T& and a by-value parameter");
			as_the_plain_loop(start + "parallel_for (int i : idx) { Pen p = Pen(); p.read(g, g); out[i] = p.n; } to_json(out)", "a method's");
			as_the_plain_loop(start + "parallel_for (int i : idx) { Pen p = Pen(); out[i] = p % g + (p ^ g); } to_json(out)", "an operator's");
			as_the_plain_loop(start + "parallel_for (int i : idx) { out[i] = g + g; out[i] += g; } to_json(out)", "a builtin operator beside a C++ one of its name");
			refused(start + "parallel_for (int i : idx) { var a = i; out[i] = a - g; }", "argument passes enclosing state 'g' by reference (captured reads are read-only)",
			        "a var may hold the object whose operator writes: no class is asked in the worker");
			as_the_plain_loop(start + "parallel_for (int i : idx) { Pen p = Pen(); out[i] = p | s; } to_json(out)", "an operator's overload that reads");
			as_the_plain_loop(start + "parallel_for (int i : idx) { out[i] = either(s); } to_json(out)", "a function's overload that reads");
			as_the_plain_loop(start + "parallel_for (int i : idx) { Pen p = Pen(); p.mix(s); int k = i; p.mix(k); out[i] = p.n + k; } to_json(out)", "a method's overload that reads, beside its other one");
			refused(start + "parallel_for (int i : idx) { Pen p = Pen(); p.mix(s); p.mix(g); }", "argument passes enclosing state 'g' by reference (captured reads are read-only)", "the overload that writes");
			refused(start + "parallel_for (int i : idx) { out[i] = either(g); }", "argument passes enclosing state 'g' by reference (captured reads are read-only)", "a function's overload that writes");
			settle();
		});

		test("a_compare_exchange_loop_ends_in_a_worker", [this]() {
			for (const size_t workers : {size_t{1}, size_t{2}, size_t{8}}) {
				for (const backend_type backend : {backend_type::interpreter, backend_type::vm}) {
					const std::string got = run_on(backend, loops + "parallel_for (auto& x : idx) { atomic<int> sum = x; int seen = -1; while (!sum.compare_exchange(seen, seen + 1)) {} x = sum.load() * 100 + seen; } to_string(idx[0]) + ` ${idx[23]}`", workers);
					note(got == "100 2423", "a failed exchange tells the value there is: " + got);
				}
			}
			for (const char* call : {"sum.compare_exchange(seen, 1);", "sum.fetch_add(1);"}) {
				refused(loops + "atomic<int> sum = 0; parallel_for (int i : idx) { int seen = -1; " + call + " }", "of 'atomic<int>' changes an object this parallel body did not make", call);
			}
			settle();
		});
	}
};

}
using parallel_host_writeback_tests = jai::foundry::tests::parallel_host_writeback_tests;
FOUNDRY_REGISTER(parallel_host_writeback_tests)
