// Two shared_ptr handles to one object are equal before any class operator is asked; two objects are the class's operator== (or
// operator!=, or <=>) where it declares one, else distinct. The compare-jump rows answer the pair where the general kernel would, so
// each case holds the interpreter, the vm and the vm-reference backend to one result, with the text stated.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class handle_identity_tests : public suite {
public:
	handle_identity_tests() : suite("Handle Identity Compare") {}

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
		test("locals_and_parameters_compare_by_the_held_object", [this]() {
			same_everywhere({ R"JAI(
class P { int v = 0; }
class Q : P { int w = 0; }
function probe(shared_ptr<P> x, shared_ptr<P> y) -> string {
	string r = "";
	if (x == y) { r = r + "E"; } else { r = r + "e"; }
	if (x != y) { r = r + "N"; } else { r = r + "n"; }
	int k = 0;
	while (x != y && k < 2) { k = k + 1; }
	return r + to_string(k);
}
function mixed() -> string {
	shared_ptr<Q> q = new Q();
	shared_ptr<P> p = q;
	shared_ptr<P> o = new P();
	string r = "";
	if (p == q) { r = r + "1"; }
	if (q != p) { r = r + "2"; }
	if (o != q) { r = r + "3"; }
	if (o == p) { r = r + "4"; }
	bool same = p == q;
	bool differ = o != q;
	return r + to_string(same) + to_string(differ);
}
shared_ptr<P> a = new P();
shared_ptr<P> b = a;
shared_ptr<P> c = new P();
shared_ptr<Q> q = new Q();
0;)JAI", "probe(a, b) + probe(a, c) + probe(q, q) + probe(c, c) + \":\" + mixed();" },
				"0|En0eN2En0En0:13truetrue|", "slots");
		});

		test("fields_and_member_reads_compare_by_the_held_object", [this]() {
			same_everywhere({ R"JAI(
class Node {
	shared_ptr<Node> next = null;
	shared_ptr<Node> other = null;
	int v = 0;
	int same_next(shared_ptr<Node> x) { if (next == x) { return 1; } return 0; }
	int differs() { if (next != other) { return 1; } return 0; }
	int walk(shared_ptr<Node> stop) {
		int steps = 0;
		shared_ptr<Node> cur = next;
		while (cur != stop) { cur = cur.next; steps = steps + 1; }
		return steps;
	}
}
function through(shared_ptr<Node> a, shared_ptr<Node> b) -> int {
	int s = 0;
	if (a.next == b.next) { s = s + 1; }
	if (a.next != b.other) { s = s + 10; }
	if (a.other == b) { s = s + 100; }
	return s;
}
shared_ptr<Node> n = new Node();
shared_ptr<Node> m = new Node();
shared_ptr<Node> k = new Node();
n.next = m; n.other = m; m.next = k; m.other = n; k.next = n;
0;)JAI", "to_string(n.same_next(m)) + to_string(n.same_next(k)) + to_string(n.differs()) + to_string(m.differs()) + \":\" + to_string(n.walk(n)) + \":\" + to_string(through(n, m)) + \":\" + to_string(through(k, n));",
				"n.next = null; k.next = null; m.next = null; m.other = null; n.other = null; 0;" },
				"0|1001:2:110:10|0|", "fields");
		});

		test("a_declared_operator_keeps_its_say", [this]() {
			same_everywhere({ R"JAI(
string LOG = "";
class W { int v = 0; bool operator!=(const shared_ptr<W>& o) { LOG = LOG + "ne"; return false; } }
class V { int v = 0; bool operator==(const shared_ptr<V>& o) { LOG = LOG + "eq"; return true; } }
function ws(shared_ptr<W> x, shared_ptr<W> y) -> string {
	string r = "";
	if (x != y) { r = r + "N"; } else { r = r + "n"; }
	if (x == y) { r = r + "E"; } else { r = r + "e"; }
	return r;
}
function vs(shared_ptr<V> x, shared_ptr<V> y) -> string {
	string r = "";
	if (x != y) { r = r + "N"; } else { r = r + "n"; }
	if (x == y) { r = r + "E"; } else { r = r + "e"; }
	return r;
}
shared_ptr<W> w1 = new W();
shared_ptr<W> w2 = new W();
shared_ptr<V> v1 = new V();
shared_ptr<V> v2 = new V();
0;)JAI", "ws(w1, w2) + ws(w1, w1) + \":\" + LOG;", "LOG = \"\"; vs(v1, v2) + vs(v1, v1) + \":\" + LOG;" },
				"0|nenE:ne|nEnE:eqeq|", "operators");
		});

		test("an_operator_declared_later_is_asked_from_then_on", [this]() {
			same_everywhere({ R"JAI(
class Base { int v = 1; }
class Leaf : Base { int w = 2; }
shared_ptr<Leaf> L = new Leaf();
shared_ptr<Base> B = new Base();
function count(int rounds) -> int {
	int s = 0;
	for (int i = 0; i < rounds; i++) { if (L != B) { s += 1; } if (L == L) { s += 10; } if (B != L) { s += 100; } }
	return s;
}
count(3);)JAI",
				"class Leaf : Base { int w = 2; bool operator!=(const shared_ptr<Base>& o) { return false; } }\ncount(3);" },
				"333|330|", "redefinition");
		});

		test("temporaries_die_where_the_general_compare_released_them", [this]() {
			same_everywhere({ R"JAI(
string LOG = "";
class T { string n = ""; T(string s) { n = s; } ~T() { LOG = LOG + "~" + n; } }
function mk(string s) -> shared_ptr<T> { return new T(s); }
function g() -> string {
	if (mk("a") != mk("b")) { LOG = LOG + "[in]"; }
	LOG = LOG + "[mid]";
	shared_ptr<T> keep = mk("k");
	if (keep == mk("c")) { LOG = LOG + "[no]"; }
	while (mk("d") == keep) { LOG = LOG + "[never]"; }
	LOG = LOG + "[end]";
	return LOG;
}
g();)JAI", "LOG;" },
				"~b~a[in][mid]~c~d[end]|~b~a[in][mid]~c~d[end]~k|", "temporaries");
		});

		test("a_compare_moves_no_count", [this]() {
			same_everywhere({ R"JAI(
class P { int v = 0; }
class Holder { shared_ptr<P> p = null; }
shared_ptr<P> a = new P();
shared_ptr<P> b = a;
shared_ptr<P> c = new P();
shared_ptr<Holder> h = new Holder();
h.p = a;
function spin(shared_ptr<P> x, shared_ptr<P> y, shared_ptr<Holder> hh) -> int {
	int s = 0;
	for (int i = 0; i < 40; ++i) {
		if (x == y) { s = s + 1; }
		if (x != hh.p) { s = s + 100; }
		if (hh.p == y) { s = s + 10000; }
	}
	return s;
}
0;)JAI", "int before = a.use_count() + c.use_count(); int s = spin(a, c, h) + spin(a, b, h); to_string(s) + \":\" + to_string(a.use_count() + c.use_count() - before);" },
				"0|400040:0|", "counts");
		});

		test("other_operand_kinds_keep_the_general_answer", [this]() {
			same_everywhere({ R"JAI(
class P { int v = 0; }
function kinds() -> string {
	shared_ptr<P> a = new P();
	shared_ptr<P> none = null;
	var held = a;
	var other = new P();
	weak_ptr<P> w = a;
	string r = "";
	if (a == none) { r = r + "1"; }
	if (none != a) { r = r + "2"; }
	if (held == a) { r = r + "3"; }
	if (other != a) { r = r + "4"; }
	if (w.lock() == a) { r = r + "5"; }
	if (none == none) { r = r + "6"; }
	return r;
}
kinds();)JAI" },
				"23456|", "kinds");
		});
	}
};

}

using handle_identity_tests = jai::foundry::tests::handle_identity_tests;
FOUNDRY_REGISTER(handle_identity_tests)
