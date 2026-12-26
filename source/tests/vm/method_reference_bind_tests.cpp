// A method whose parameters are by-value slots and T& references binds each reference to the caller's local where it stands, as a
// plain function's frame does (each body holds a switch, which no graft takes, so the calls are calls). Each case holds the interpreter, the vm and the vm-reference backend to one stated result: writes
// through, counts, destructor order, the loop counter a reference names, and the shapes the general bind keeps (a field, a global,
// a default, a var argument).
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class method_reference_bind_tests : public suite {
public:
	method_reference_bind_tests() : suite("Method Reference Bind") {}

	enum class backend { interpreter, vm, vm_reference };

	static std::string run(backend which, const std::vector<std::string>& steps) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (which == backend::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		std::string result;
		for (const auto& step : steps) {
			try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
		}
		return result;
	}

	void same_everywhere(const std::vector<std::string>& steps, const std::string& expected, const std::string& what) {
		const std::string reference = run(backend::interpreter, steps);
		check_eq(expected, reference, what + " (interpreter)");
		check_eq(reference, run(backend::vm, steps), what + " (vm)");
		check_eq(reference, run(backend::vm_reference, steps), what + " (vm-reference)");
	}

	void forge_tests() override {
		test("sibling_and_receiver_calls_write_through_their_references", [this]() {
			same_everywhere({ R"JAI(
class K {
	int total = 0;
	void add(array<int>& out, int v, float w, string s) { switch (v) { default: out.push(v); } total = total + v; }
	void bump(int& n, int by) { switch (by) { default: n = n + by; } }
	void swap_text(string& a, string& b) { string t = a; switch (t.size()) { default: a = b; } b = t; }
	int run() {
		array<int> xs = [];
		int n = 1;
		string p = "p";
		string q = "q";
		for (int i = 0; i < 5; ++i) { add(xs, i, 0.5, "s"); bump(n, i); swap_text(p, q); }
		return xs.size() * 100000 + n * 100 + total * 10 + (p == "q" ? 1 : 0);
	}
}
function outside(shared_ptr<K> k) -> string {
	array<int> xs = [7];
	int n = 0;
	string p = "left";
	string q = "right";
	for (int i = 0; i < 3; ++i) { k.add(xs, i, 1.5, "t"); k.bump(n, 2); k.swap_text(p, q); }
	return to_string(xs.size()) + ":" + to_string(n) + ":" + p + q + ":" + to_string(xs[3]);
}
shared_ptr<K> k = new K();
to_string(k.run()) + "/" + outside(k);)JAI" },
				"501201/4:6:rightleft:2|", "writes through");
		});

		test("a_reference_to_a_loop_counter_a_boxed_local_and_recursion", [this]() {
			same_everywhere({ R"JAI(
class K {
	void skip(int& i) { switch (i) { default: i = i + 1; } }
	void walk(array<int>& acc, int d) { switch (d) { case 0: return; default: acc.push(d); } walk(acc, d - 1); }
	int counted() {
		int seen = 0;
		for (int i = 0; i < 10; ++i) { seen = seen + 1; skip(i); }
		return seen;
	}
	string aliased() {
		int x = 1;
		var& r = x;
		skip(r);
		skip(x);
		array<int> acc = [];
		walk(acc, 4);
		return to_string(x) + ":" + to_string(acc.size()) + ":" + to_string(acc[0]) + to_string(acc[3]);
	}
}
shared_ptr<K> k = new K();
to_string(k.counted()) + "/" + k.aliased();)JAI" },
				"5/3:4:41|", "counter, alias, recursion");
		});

		test("a_handle_reference_moves_no_count_and_releases_where_it_is_assigned", [this]() {
			same_everywhere({ R"JAI(
string LOG = "";
class T { string n = ""; T(string s) { n = s; } ~T() { LOG = LOG + "~" + n; } }
class K {
	int seen(shared_ptr<T>& h, int k) { return h.use_count() * 10 + k; }
	void replace(shared_ptr<T>& h, string name) { LOG = LOG + "["; h = new T(name); LOG = LOG + "]"; }
	string run() {
		shared_ptr<T> a = new T("a");
		shared_ptr<T> also = a;
		string r = to_string(seen(a, 1)) + ",";
		replace(also, "b");
		r = r + to_string(seen(a, 2)) + ",";
		replace(a, "c");
		LOG = LOG + "(end)";
		return r + to_string(a.use_count());
	}
}
shared_ptr<K> k = new K();
k.run() + " " + LOG;)JAI", "LOG;" },
				"21,12,1 [][~a](end)~b~c|[][~a](end)~b~c|", "handle reference");
		});

		test("the_general_bind_keeps_a_field_a_global_a_default_and_a_throw", [this]() {
			same_everywhere({ R"JAI(
int G = 10;
class K {
	int field = 100;
	void bump(int& n, int by) { switch (by) { default: n = n + by; } }
	void opt(int& n, int by = 7) { switch (by) { default: n = n + by; } }
	void fail(int& n, int by) { switch (by) { default: n = n + by; } throw "stop"; }
	string run() {
		int local = 1;
		bump(field, 1);
		bump(G, 2);
		opt(local);
		opt(local, 1);
		try { fail(local, 30); } catch (e) { local = local + 1000; }
		return to_string(field) + ":" + to_string(G) + ":" + to_string(local);
	}
}
shared_ptr<K> k = new K();
k.run() + "/" + k.run();)JAI" },
				"101:12:1039/102:14:1039|", "general shapes");
		});

		test("a_var_argument_binds_as_the_general_bind_binds_it", [this]() {
			same_everywhere({ R"JAI(
class K {
	int count(array<int>& a, int k) { switch (k) { default: return a.size() + k; } }
	int good() { array<int> xs = [1, 2]; return count(xs, 1); }
	int bad() { var ss = ["a"]; return count(ss, 1); }
}
shared_ptr<K> k = new K();
k.good();)JAI", "k.bad();", "k.good();" },
				"3|2|3|", "admission");
		});
	}
};

}

using method_reference_bind_tests = jai::foundry::tests::method_reference_bind_tests;
FOUNDRY_REGISTER(method_reference_bind_tests)
