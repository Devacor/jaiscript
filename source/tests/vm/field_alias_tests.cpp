// A field of the receiver has one home, the instance: a method's loop that names it bare and reaches it again through another name of the
// receiver (a `P&` or `const P&` parameter, a `shared_ptr<P>`, a callee or a sibling method that stores) reads every store either name made,
// in either order, for a plain store, a compound and an increment, whatever the field's declared type. Every case holds the interpreter,
// the vm, the vm without proofs and the vm-reference backend to one result, and the vm again under the miss lever where the build has it.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class field_alias_tests : public suite {
public:
	field_alias_tests() : suite("Field Aliases") {}

	enum class backend { interpreter, vm, vm_no_proofs, vm_reference };

	static std::string run(backend a_which, const std::string& a_script, uint32_t a_miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
		if (a_which == backend::vm_reference) { e->vm_reference_mode(true); }
		if (a_which == backend::vm_no_proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		if (a_miss_every != 0) { e->cells_miss_every(a_miss_every); }
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void same_everywhere(const std::string& a_script, const std::string& a_expected, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script);
		check_eq(a_expected, reference, a_what + " (interpreter)");
		check_eq(reference, run(backend::vm, a_script), a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script), a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script), a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every), a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	// every backend gives the interpreter's result, which is no raise
	void agree_everywhere(const std::string& a_script, const std::string& a_what) {
		const std::string reference = run(backend::interpreter, a_script);
		check(reference.rfind("throw:", 0) != 0, a_what + " runs on the interpreter: " + reference);
		check_eq(reference, run(backend::vm, a_script), a_what + " (vm)");
		check_eq(reference, run(backend::vm_no_proofs, a_script), a_what + " (vm, no proofs)");
		check_eq(reference, run(backend::vm_reference, a_script), a_what + " (vm-reference)");
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u, 7u}) { check_eq(reference, run(backend::vm, a_script, every), a_what + " (vm, a miss every " + std::to_string(every) + ")"); }
		}
	}

	static std::string replaced(std::string a_text, const std::string& a_from, const std::string& a_to) {
		for (size_t at = a_text.find(a_from); at != std::string::npos; at = a_text.find(a_from, at + a_to.size())) { a_text.replace(at, a_from.size(), a_to); }
		return a_text;
	}

	// one way to write the field: a plain store, a compound, an increment; O is the name it goes through
	struct write { const char* what; const char* bare; const char* other; };
	struct field {
		const char* what; const char* declaration; const char* sum; const char* sum_type; const char* read;   // R is the name read
		std::vector<write> writes;
		// the result of ten passes: the other name stores then the bare name reads and stores; the bare name stores then the other reads; a
		// sibling's bare store then the bare read and store. One entry per write
		std::vector<const char*> other_then_bare, bare_then_other, sibling_then_bare;
	};
	// the other name of the receiver: its parameter, the argument that names the receiver, the receiver's declaration, and whether it may store
	struct other { const char* what; const char* parameter; const char* declaration; bool stores; };

	static std::string program(const field& a_field, const other& a_other, const std::string& a_body, const std::string& a_members = "", const std::string& a_functions = "") {
		return std::string("class P {\n\t") + a_field.declaration + "\n\tint unrelated = 0;\n" + a_members +
		       "\t" + a_field.sum_type + " run(" + a_other.parameter + ", int n) {\n\t\t" + a_field.sum + "\n\t\tfor (int i = 0; i < n; ++i) { " + a_body + " }\n\t\treturn s;\n\t}\n}\n" +
		       a_functions + a_other.declaration + "\nauto total = p.run(p, 10);\nto_string(total) + \" \" + to_string(p.x);";
	}

	void forge_tests() override {
		const std::vector<field> fields{
			{"an int field", "int x = 0;", "int s = 0;", "int", "s += R;",
				{{"a plain store", "x = x + 1;", "O.x = O.x + 2;"}, {"a compound", "x += 1;", "O.x += 2;"}, {"an increment", "++x;", "++O.x;"}},
				{"155 30", "155 30", "100 20"}, {"55 10", "55 10", "55 10"}, {"100 20", "100 20", "100 20"}},
			{"a float field", "float x = 0.0;", "float s = 0.0;", "float", "s += R;",
				{{"a plain store", "x = x + 1.5;", "O.x = O.x + 2.25;"}, {"a compound", "x += 1.5;", "O.x += 2.25;"}},
				{"191.25 37.5", "191.25 37.5"}, {"82.5 15.0", "82.5 15.0"}, {"150.0 30.0", "150.0 30.0"}},
			{"a bool field", "bool x = false;", "int s = 0;", "int", "if (R) { s += i; }",
				{{"a plain store", "x = !x;", "O.x = !O.x;"}},
				{"45 false"}, {"20 false"}, {"45 false"}},
			{"a var field", "var x = 0;", "int s = 0;", "int", "s += R;",
				{{"a plain store", "x = x + 1;", "O.x = O.x + 2;"}, {"a compound", "x += 1;", "O.x += 2;"}, {"an increment", "++x;", "++O.x;"}},
				{"155 30", "155 30", "100 20"}, {"55 10", "55 10", "55 10"}, {"100 20", "100 20", "100 20"}},
			{"a string field", "string x = \"\";", "int s = 0;", "int", "s += R.size();",
				{{"a compound", "x += \"a\";", "O.x += \"bc\";"}},
				{"155 bcabcabcabcabcabcabcabcabcabca"}, {"55 aaaaaaaaaa"}, {"100 aaaaaaaaaaaaaaaaaaaa"}},
		};
		const std::vector<other> others{
			{"a P& parameter", "P& other", "P p;", true},
			{"a const P& parameter", "const P& other", "P p;", false},
			{"a shared_ptr<P> parameter", "shared_ptr<P> other", "auto p = make_shared<P>();", true},
		};
		for (const field& f : fields) {
			for (size_t w = 0; w < f.writes.size(); ++w) {
				const write& wr = f.writes[w];
				const std::string bare_read = replaced(f.read, "R", "x");
				for (const other& o : others) {
					const std::string what = std::string(f.what) + ", " + wr.what + ", " + o.what;
					if (o.stores) {
						test(std::string(f.what) + ": " + wr.what + " through " + o.what + " is what the bare name reads next", [this, f, o, wr, w, bare_read, what]() {
							same_everywhere(program(f, o, replaced(wr.other, "O", "other") + " " + bare_read + " " + wr.bare), f.other_then_bare[w], what);
						});
					}
					test(std::string(f.what) + ": " + wr.what + " by the bare name is what " + o.what + " reads next", [this, f, o, wr, w, what]() {
						same_everywhere(program(f, o, std::string(wr.bare) + " " + replaced(f.read, "R", "other.x")), f.bare_then_other[w], what);
					});
				}
				test(std::string(f.what) + ": " + wr.what + " by a callee the receiver is passed to is what the bare name reads next", [this, f, wr, w, bare_read, others]() {
					const std::string poke = std::string("void poke(P& q) { ") + replaced(wr.other, "O", "q") + " }\n";
					same_everywhere(program(f, others[0], "poke(other); " + bare_read + " " + wr.bare, "", poke), f.other_then_bare[w], std::string(f.what) + ", " + wr.what + ", a callee");
				});
				test(std::string(f.what) + ": " + wr.what + " by a sibling method is what the bare name reads next", [this, f, wr, w, bare_read]() {
					const other none{"no other name", "int unused", "P p;", false};
					std::string script = program(f, none, "bump(); " + bare_read + " " + wr.bare, std::string("\tvoid bump() { ") + wr.bare + " }\n");
					script = replaced(script, "p.run(p, 10)", "p.run(0, 10)");
					same_everywhere(script, f.sibling_then_bare[w], std::string(f.what) + ", " + wr.what + ", a sibling method");
				});
			}
		}
		// what a loop's block holds (a global's cell, a captured local, an element alias, a range index, the receiver's fields) against every
		// other way the same storage is read or written inside the loop: a reference, a second alias, a grafted callee, a lambda, a handle,
		// a nested prefix, the loop over every element including the receiver, a whole-object copy, a raise with unsaved fields, a handle
		// pointed at the receiver mid-loop, a push that moves the receiver's buffer, a coroutine, a parallel loop, debug::locals
		struct probe { const char* what; const char* script; };
		static const probe probes[] = {
			{"global__ref_local_read", R"JAI(int g = 0;
int run(int n) { int s = 0; int& r = g; for (int i = 0; i < n; ++i) { g += 1; s += r; } return s; }
auto result_0 = run(10);
auto result_1 = g;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"global__ref_param_read", R"JAI(int g = 0;
int run(const int& r, int n) { int s = 0; for (int i = 0; i < n; ++i) { g += 1; s += r; } return s; }
auto result_0 = run(g, 10);
auto result_1 = g;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"global__graft_ref_param", R"JAI(int g = 0;
void bump(int& v) { v += 2; }
int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(g); s += g; g += 1; } return s; }
auto result_0 = run(10);
auto result_1 = g;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"global__graft_body_store", R"JAI(int g = 0;
void bump() { g += 2; }
int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(); s += g; g += 1; } return s; }
auto result_0 = run(10);
auto result_1 = g;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"global__lambda_ref_capture", R"JAI(int g = 0;
int run(int n) { int s = 0; auto bump = [&]() { g += 2; }; for (int i = 0; i < n; ++i) { bump(); s += g; g += 1; } return s; }
auto result_0 = run(10);
auto result_1 = g;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"local_instance_field__two_refs", R"JAI(class Q { int x = 0; }
int run(Q& a, Q& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { a.x += 2; s += b.x; b.x += 1; } return s; }
Q q; auto result_0 = run(q, q, 10);
auto result_1 = q.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"array_field__other_name_element_store", R"JAI(class P { array<int> a = [0, 0, 0, 0]; int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { other.a[1] = other.a[1] + 2; s += a[1]; a[1] = a[1] + 1; } return s; } }
P p; auto result_0 = p.run(p, 10);
auto result_1 = p.a[1];
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"array_field__other_name_replace", R"JAI(class P { array<int> a = [0, 0, 0, 0]; int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 5) { other.a = [100, 100, 100, 100]; } s += a[1]; a[1] = a[1] + 1; } return s; } }
P p; auto result_0 = p.run(p, 10);
auto result_1 = p.a[1];
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"captured_local__lambda_store_graft", R"JAI(int run(int n) { int s = 0; int c = 0; auto bump = [&]() { c += 2; }; for (int i = 0; i < n; ++i) { bump(); s += c; c += 1; } return s; }
auto result_0 = run(10);
to_string(result_0);)JAI"},
			{"captured_local__ref_local", R"JAI(int run(int n) { int s = 0; int c = 0; auto peek = [&]() { return c; }; int& r = c; for (int i = 0; i < n; ++i) { r += 2; s += c; c += 1; } return s + peek(); }
auto result_0 = run(10);
to_string(result_0);)JAI"},
			{"captured_local__ref_param_graft", R"JAI(void bump(int& v) { v += 2; }
int run(int n) { int s = 0; int c = 0; auto peek = [&]() { return c; }; for (int i = 0; i < n; ++i) { bump(c); s += c; c += 1; } return s + peek(); }
auto result_0 = run(10);
to_string(result_0);)JAI"},
			{"plain_local__ref_local", R"JAI(int run(int n) { int s = 0; int c = 0; int& r = c; for (int i = 0; i < n; ++i) { r += 2; s += c; c += 1; } return s; }
auto result_0 = run(10);
to_string(result_0);)JAI"},
			{"plain_local__ref_param_graft", R"JAI(void bump(int& v) { v += 2; }
int run(int n) { int s = 0; int c = 0; for (int i = 0; i < n; ++i) { bump(c); s += c; c += 1; } return s; }
auto result_0 = run(10);
to_string(result_0);)JAI"},
			{"alias__two_aliases_one_element", R"JAI(class E { int x = 0; }
int run(array<E>& es, int n) { int s = 0; for (int i = 0; i < n; ++i) { E& a = es[1]; E& b = es[1]; a.x += 2; s += b.x; b.x += 1; } return s; }
array<E> es; es.push(E()); es.push(E()); auto result_0 = run(es, 10);
auto result_1 = es[1].x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"alias__alias_and_indexed_member", R"JAI(class E { int x = 0; }
int run(array<E>& es, int n) { int s = 0; for (int i = 0; i < n; ++i) { E& a = es[1]; es[1].x += 2; s += a.x; a.x += 1; } return s; }
array<E> es; es.push(E()); es.push(E()); auto result_0 = run(es, 10);
auto result_1 = es[1].x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"alias__range_var_and_indexed", R"JAI(class E { int x = 0; }
int run(array<E>& es) { int s = 0; for (E& e : es) { es[0].x += 2; s += e.x; e.x += 1; } return s; }
array<E> es; es.push(E()); es.push(E()); es.push(E()); auto result_0 = run(es);
auto result_1 = es[0].x;
auto result_2 = es[1].x;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"alias__int_element_two_ways", R"JAI(int run(array<int>& a, int n) { int s = 0; for (int i = 0; i < n; ++i) { int& r = a[1]; a[1] = a[1] + 2; s += r; r += 1; } return s; }
array<int> a = [0, 0, 0]; auto result_0 = run(a, 10);
auto result_1 = a[1];
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"alias__two_array_names", R"JAI(int run(array<int>& a, array<int>& b, int n) { int s = 0; for (int i = 0; i < n; ++i) { a[1] = a[1] + 2; s += b[1]; b[1] = b[1] + 1; } return s; }
array<int> a = [0, 0, 0]; auto result_0 = run(a, a, 10);
auto result_1 = a[1];
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"alias__shared_element_handles", R"JAI(class E { int x = 0; }
int run(array<shared_ptr<E>>& es, int n) { int s = 0; for (int i = 0; i < n; ++i) { auto& a = es[0]; auto& b = es[1]; a.x += 2; s += b.x; b.x += 1; } return s; }
array<shared_ptr<E>> es; auto e = make_shared<E>(); es.push(e); es.push(e); auto result_0 = run(es, 10);
auto result_1 = e.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"range__push_inside", R"JAI(int run(array<int>& a) { int s = 0; int k = 0; for (int v : a) { s += v; if (k < 3) { a.push(v + 10); } ++k; } return s; }
array<int> a = [1, 2, 3]; auto result_0 = run(a);
auto result_1 = a.size();
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"range__other_name_push", R"JAI(int run(array<int>& a, array<int>& b) { int s = 0; int k = 0; for (int v : a) { s += v; if (k < 3) { b.push(v + 10); } ++k; } return s; }
array<int> a = [1, 2, 3]; auto result_0 = run(a, a);
auto result_1 = a.size();
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"range__value_var_and_element_store", R"JAI(int run(array<int>& a) { int s = 0; int k = 0; for (int v : a) { if (k + 1 < a.size()) { a[k + 1] = a[k + 1] + 5; } s += v; ++k; } return s; }
array<int> a = [1, 2, 3]; auto result_0 = run(a);
auto result_1 = a[0];
auto result_2 = a[1];
auto result_3 = a[2];
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2) + " " + to_string(result_3);)JAI"},
			{"element_store_of_receiver_element", R"JAI(class P { int x = 0; int y = 1;
	int run(array<P>& es, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; es[0] = es[1]; s += x; } return s; } }
array<P> es; es.push(P()); es.push(P()); es[1].x = 50; auto result_0 = es[0].run(es, 10);
auto result_1 = es[0].x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"returned_object", R"JAI(class P { int x = 0; int y = 1;
	P run(P& other, int n) { for (int i = 0; i < n; ++i) { x += 1; if (i == 7) { return other; } } return other; } }
P p; P r = p.run(p, 10); auto result_0 = r.x;
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"memberwise_equal", R"JAI(class P { int x = 0; int y = 1;
	int run(P& other, P& twin, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; if (other == twin) { s += 1; } twin.x += 1; } return s; } }
P p; P t; t.x = 1; auto result_0 = p.run(p, t, 10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"nested_prefix_is_receiver", R"JAI(class P { int x = 0; int y = 1;
	int run(Outer& o, int n) { int s = 0; for (int i = 0; i < n; ++i) { o.inner.x += 2; s += x; x += 1; } return s; } }
class Outer { shared_ptr<P> inner; }
Outer o; o.inner = make_shared<P>(); auto result_0 = o.inner.run(o, 10);
auto result_1 = o.inner.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"every_entity_including_myself", R"JAI(class E { int hp = 100;
	int drain(array<E>& es) { int s = 0; for (E& o : es) { o.hp -= 1; s += hp; } return s; } }
array<E> es; for (int i = 0; i < 6; ++i) { es.push(E()); } auto result_0 = es[2].drain(es);
auto result_1 = es[2].hp;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"every_entity_shared", R"JAI(class E { int hp = 100;
	int drain(array<shared_ptr<E>>& es) { int s = 0; for (auto& o : es) { o.hp -= 1; s += hp; } return s; } }
array<shared_ptr<E>> es; for (int i = 0; i < 6; ++i) { es.push(make_shared<E>()); } auto result_0 = es[2].drain(es);
auto result_1 = es[2].hp;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"indexed_entity_including_myself", R"JAI(class E { int hp = 100;
	int drain(array<E>& es) { int s = 0; for (int i = 0; i < es.size(); ++i) { E& o = es[i]; o.hp -= 1; s += hp; hp += 2; } return s; } }
array<E> es; for (int i = 0; i < 6; ++i) { es.push(E()); } auto result_0 = es[2].drain(es);
auto result_1 = es[2].hp;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"this_in_a_local", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; auto me = this; for (int i = 0; i < n; ++i) { me.x += 2; s += x; x += 1; } return s; } }
shared_ptr<P> p = make_shared<P>(); auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"lambda_ref_capture_called", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; auto bump = [&]() { x += 2; }; for (int i = 0; i < n; ++i) { bump(); s += x; x += 1; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"lambda_this_capture_called", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; auto bump = [this]() { this.x += 2; }; for (int i = 0; i < n; ++i) { bump(); s += x; x += 1; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"raise_with_dirty_fields", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; try { for (int i = 0; i < n; ++i) { x += 3; s += x; if (i == 6) { throw "stop"; } } } catch (e) { s += x * 1000; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"raise_through_caller_handler", R"JAI(class P { int x = 0;
	int work(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 3; s += x; if (i == 6) { throw "stop"; } } return s; } }
P p; int r = 0; try { r = p.work(10); } catch (e) { r = p.x * 1000; } auto result_0 = r;
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"this_dot_and_bare_mixed", R"JAI(class P { int x = 0; float f = 0.5;
	float run(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { this.x += 2; s += x; x += 1; f = this.f + 0.25; s += this.f; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
auto result_2 = p.f;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"var_field_kinds_change", R"JAI(class P { var v = 0;
	int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { v += 1; if (i == 4) { other.v = 2.5; } s += i; } return s; } }
P p; auto result_0 = p.run(p, 10);
auto result_1 = p.v;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"sibling_call_writes_field", R"JAI(class P { int x = 0;
	void bump() { x += 2; }
	int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; bump(); s += x; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"copy_out_inline_local", R"JAI(class P { int x = 0; int y = 1;
	int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; P q = other; s += q.x; } return s; } }
P p; auto result_0 = p.run(p, 10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"copy_in_assign_other", R"JAI(class P { int x = 0; int y = 1;
	int run(P& other, P& src, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; other = src; s += x; } return s; } }
P p; P q; q.x = 100; auto result_0 = p.run(p, q, 10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"copy_in_assign_other_from_self", R"JAI(class P { int x = 0; int y = 1;
	int run(P& dst, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; dst = this; s += dst.x; } return s; } }
P p; P q; auto result_0 = p.run(q, 10);
auto result_1 = p.x;
auto result_2 = q.x;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"by_value_argument_graft", R"JAI(class P { int x = 0; int y = 1;
	int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; s += peek(other); } return s; } }
int peek(P v) { return v.x; }
P p; auto result_0 = p.run(p, 10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"element_load_of_receiver_element", R"JAI(class P { int x = 0; int y = 1;
	int run(array<P>& es, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; es[1] = es[0]; s += es[1].x; } return s; } }
array<P> es; es.push(P()); es.push(P()); auto result_0 = es[0].run(es, 10);
auto result_1 = es[0].x;
auto result_2 = es[1].x;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"weak_lock_handle", R"JAI(class P { int x = 0;
	int run(weak_ptr<P> w, int n) { int s = 0; for (int i = 0; i < n; ++i) { shared_ptr<P> h = w.lock(); h.x += 2; s += x; x += 1; } return s; } }
shared_ptr<P> p = make_shared<P>(); weak_ptr<P> w = p; auto result_0 = p.run(w, 10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"this_passed_to_graft", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { bump(this); s += x; x += 1; } return s; } }
void bump(shared_ptr<P> q) { q.x += 2; }
shared_ptr<P> p = make_shared<P>(); auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"destructor_at_scope_exit", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; if (i % 2 == 0) { Poke k = Poke(); } s += x; } return s; } }
shared_ptr<P> G = make_shared<P>();
class Poke { ~Poke() { G.x += 10; } }
auto result_0 = G.run(10);
auto result_1 = G.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"coroutine_method", R"JAI(class P { int x = 0;
	coroutine int gen(int n) { for (int i = 0; i < n; ++i) { x += 2; yield x; } return 0; } }
P p; int s = 0; auto g = p.gen(5); while (!g.done()) { s += g.next(); p.x += 100; } auto result_0 = s;
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"parallel_from_inside", R"JAI(class P { int x = 0;
	int run(array<int>& a, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; parallel_for (int k = 0; k < a.size(); ++k) { a[k] += x; } s += x + a[0]; } return s; } }
array<int> a = [1, 2, 3, 4]; P p; auto result_0 = p.run(a, 5);
auto result_1 = p.x;
auto result_2 = a[3];
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"callee_writes_through_global_handle", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; poke(); s += x; } return s; } }
shared_ptr<P> G = make_shared<P>();
void poke() { G.x += 2; }
auto result_0 = G.run(10);
auto result_1 = G.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"handle_reassigned_to_receiver", R"JAI(class P { int x = 0;
	int run(shared_ptr<P> me, shared_ptr<P> other, int n) { int s = 0; shared_ptr<P> h = other; for (int i = 0; i < n; ++i) { if (i == 4) { h = me; } h.x += 2; s += x; x += 1; } return s; } }
shared_ptr<P> p = make_shared<P>(); shared_ptr<P> q = make_shared<P>(); auto result_0 = p.run(p, q, 10);
auto result_1 = p.x;
auto result_2 = q.x;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"push_of_receiver_element", R"JAI(class E { int hp = 100;
	int run(array<E>& es, int n) { int s = 0; for (int i = 0; i < n; ++i) { hp += 1; es.push(es[0]); s += hp + es[es.size() - 1].hp; } return s; } }
array<E> es; es.push(E()); auto result_0 = es[0].run(es, 6);
auto result_1 = es[0].hp;
auto result_2 = es.size();
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"direct_element_member", R"JAI(class E { int hp = 100;
	int run(array<E>& es, int k, int n) { int s = 0; for (int i = 0; i < n; ++i) { es[k].hp -= 1; s += hp; hp += 2; es[(k + 1) % es.size()].hp += 1; } return s; } }
array<E> es; for (int i = 0; i < 4; ++i) { es.push(E()); } auto result_0 = es[2].run(es, 2, 6);
auto result_1 = es[2].hp;
auto result_2 = es[3].hp;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"direct_element_member_shared", R"JAI(class E { int hp = 100;
	int run(array<shared_ptr<E>>& es, int k, int n) { int s = 0; for (int i = 0; i < n; ++i) { es[k].hp -= 1; s += hp; hp += 2; es[(k + 1) % es.size()].hp += 1; } return s; } }
array<shared_ptr<E>> es; for (int i = 0; i < 4; ++i) { es.push(make_shared<E>()); } auto result_0 = es[2].run(es, 2, 6);
auto result_1 = es[2].hp;
auto result_2 = es[3].hp;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"debug_locals_inside", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; var l = debug::locals(); s += x; x += 1; } return s; } }
P p; auto result_0 = p.run(6);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"int_ref_param_is_field", R"JAI(class P { int x = 0;
	int run(int& r, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; r += 2; s += x; } return s; } }
P p; auto result_0 = p.run(p.x, 10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"int_ref_local_is_field", R"JAI(class P { int x = 0;
	int run(int n) { int s = 0; int& r = x; for (int i = 0; i < n; ++i) { x += 1; r += 2; s += x + r; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
to_string(result_0) + " " + to_string(result_1);)JAI"},
			{"prefix_reassigned_by_callee", R"JAI(class P { int x = 0;
	int run(Outer& o, int n) { int s = 0; for (int i = 0; i < n; ++i) { if (i == 4) { swap_in(o); } o.inner.x += 2; s += x; x += 1; } return s; } }
class Outer { shared_ptr<P> inner; shared_ptr<P> spare; }
void swap_in(Outer& o) { o.inner = o.spare; }
Outer o; o.inner = make_shared<P>(); o.spare = make_shared<P>(); shared_ptr<P> me = o.spare; auto result_0 = me.run(o, 10);
auto result_1 = me.x;
auto result_2 = o.inner.x;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"field_object_member_of_the_same_name", R"JAI(class V { int x = 5; }
class P { int x = 1; shared_ptr<V> pos = make_shared<V>();
	int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += pos.x * 2; x += 1; pos.x += 1; } return s; } }
P p; auto result_0 = p.run(10);
auto result_1 = p.x;
auto result_2 = p.pos.x;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"this_read_in_expressions", R"JAI(class P { int x = 0; float f = 0.5;
	float run(P& other, int n) { float s = 0.0; for (int i = 0; i < n; ++i) { other.x += 1; s += this.x * 2 + this.f; if (this.x > 4) { other.f += 0.5; } this.x = this.x + i; s += x; } return s; } }
P p; auto result_0 = p.run(p, 10);
auto result_1 = p.x;
auto result_2 = p.f;
to_string(result_0) + " " + to_string(result_1) + " " + to_string(result_2);)JAI"},
			{"coroutine_loops_around_yields", R"JAI(class P { int x = 0;
	coroutine int gen() { x += 1; yield x; x += 1; yield x; x += 1; return x; }
	coroutine int walk(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; s += x; } yield s; for (int i = 0; i < n; ++i) { x += 2; s += x; } yield s; return x; } }
P p; auto g = p.gen(); int a = g.next(); p.x += 100; int b = g.next(); p.x += 100; int c = g.next();
auto w = p.walk(5); int d = w.next(); p.x += 1000; int e = w.next(); p.x += 1000; int f = w.next();
to_string(a) + " " + to_string(b) + " " + to_string(c) + " " + to_string(d) + " " + to_string(e) + " " + to_string(f) + " " + to_string(p.x);)JAI"},
		};
		for (const probe& pr : probes) {
			test(std::string("two ways to one storage: ") + pr.what, [this, pr]() { agree_everywhere(pr.script, pr.what); });
		}
		test("this.name is the bare name's cell in every shape", [this]() {
			const std::string setup = "class P { int x = 0; float f = 0.5; var v = 1; array<int> items = [1, 2, 3, 4];\n"
				"\tfloat run(int n) { float s = 0.0;\n"
				"\t\tfor (int i = 0; i < n; ++i) { this.x += 2; s += x; x += 1; ++this.x; this.x++; f = this.f + 0.25; s += this.f * 2.0 + this.x; this.v += i; s += v;\n"
				"\t\t\tif (this.x > 20) { s += 1.0; } s += this.items[this.x % 4] + items[x % 4]; this.x = this.x + i; }\n"
				"\t\treturn s; } }\nP p;";
			const std::string script = "to_string(p.run(10)) + \" \" + to_string(p.x) + \" \" + to_string(p.f) + \" \" + to_string(p.v);";
			agree_everywhere(setup + "\n" + script, "this.name and the bare name");
		});

		test("a loop over every object meets the receiver itself for one pass", [this]() {
			// the element that is the receiver and the elements after it, and the same loop over other objects alone
			struct shape { const char* what; const char* setup; };
			const shape shapes[] = {
				{"a range over inline elements", "class E { int hp = 100; int drain(array<E>& es) { int s = 0; for (E& o : es) { o.hp -= 1; s += hp; } return s; } }\n"
					"array<E> es; for (int i = 0; i < 8; ++i) { es.push(E()); }\nE outsider;"},
				{"a range over handles", "class E { int hp = 100; int drain(array<shared_ptr<E>>& es) { int s = 0; for (auto& o : es) { o.hp -= 1; s += hp; } return s; } }\n"
					"array<shared_ptr<E>> es; for (int i = 0; i < 8; ++i) { es.push(make_shared<E>()); }\nshared_ptr<E> outsider = make_shared<E>();"},
				{"an alias declared in a counted loop", "class E { int hp = 100; int drain(array<E>& es) { int s = 0; for (int i = 0; i < es.size(); ++i) { E& o = es[i]; o.hp -= 1; s += hp; } return s; } }\n"
					"array<E> es; for (int i = 0; i < 8; ++i) { es.push(E()); }\nE outsider;"},
			};
			for (const shape& sh : shapes) {
				const std::string among = "to_string(es[2].drain(es)) + \" \" + to_string(es[2].hp) + \" \" + to_string(es[7].hp);";
				const std::string apart = "to_string(outsider.drain(es)) + \" \" + to_string(outsider.hp) + \" \" + to_string(es[7].hp);";
				agree_everywhere(std::string(sh.setup) + "\n" + among, std::string(sh.what) + ", the receiver among the elements");
				agree_everywhere(std::string(sh.setup) + "\n" + apart, std::string(sh.what) + ", the receiver apart");
			}
		});

		test("a host function that keeps the object and writes its field is read at the call's landing, directly and through a function the loop calls", [this]() {
			// a function of words reaches nothing a block holds through its arguments, but it may hold an object: a block that holds the
			// receiver's fields reads them again after the call, and after a script function whose own calls reach it
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (which == backend::vm_reference) { e->vm_reference_mode(true); }
				if (which == backend::vm_no_proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				stdlib::register_all(*e);
				engine* raw = e.get();
				class_instance* kept = nullptr;
				e->add_function("host::poke", [raw, &kept](int i) -> int {
					if (i == 3 && kept) { kept->set_field(detail::engine_access::symbolize(*raw, "x"), script_value(static_cast<int64_t>(1000), raw)); }
					return i;
				});
				class_instance* kept_text = nullptr;
				e->add_function("host::rename", [raw, &kept_text](int i) -> int {
					if (i == 3 && kept_text) { kept_text->set_field(detail::engine_access::symbolize(*raw, "name"), script_value(std::string("a much longer name than before"), raw)); }
					return i;
				});
				e->execute("int relay(int i, int d) { if (d == 0) { return host::poke(i); } return relay(i, d - 1) + 1; }\n"
					"class P { int x = 0;\n"
					"\tint run(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; int r = host::poke(i); s += r + x; } return s; }\n"
					"\tint through(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; int r = relay(i, 2); s += r + x; } return s; } }\nvar p = P();\n"
					"class Q { string name = \"ab\"; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { int r = host::rename(i); s += name.size() + r; } return s; } }\nvar q = Q();");
				const auto holder = e->execute("p").get_object_holder()->instance_handle();
				kept = holder.get();
				const auto text_holder = e->execute("q").get_object_holder()->instance_handle();
				kept_text = text_holder.get();
				std::string got;
				try {
					got = e->execute("to_string(p.run(10)) + \" \" + to_string(p.x);").to_string();
					got += " | " + e->execute("to_string(p.through(10)) + \" \" + to_string(p.x);").to_string();
					got += " | " + e->execute("to_string(q.run(10)) + \" \" + q.name;").to_string();
				} catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
				kept = nullptr;
				kept_text = nullptr;
				if (which == backend::interpreter) { expected = got; check_eq(std::string("7072 1006 | 10110 1006 | 261 a much longer name than before"), got, "the host's store is the field's value from the call on"); continue; }
				check_eq(expected, got, "the loop reads the field the host wrote");
			}
		});

		test("a parallel worker runs a method over the receiver's fields while the launching loop holds them", [this]() {
			// the launching method's loop writes a field its block holds, then starts a parallel loop whose workers each run a method on
			// an element, the launching receiver among them: every worker's loop reads the fields as written, under one, two and eight workers
			const std::string script = "class Unit { int scale = 3; int bias = 7; int total = 0;\n"
				"\tint weigh(int v, int n) { int s = 0; for (int k = 0; k < n; ++k) { s += (v * scale + bias + k) & 255; } return s; }\n"
				"\tint run(array<Unit>& units, array<int>& out, int rounds) {\n"
				"\t\tint s = 0;\n"
				"\t\tfor (int r = 0; r < rounds; ++r) {\n"
				"\t\t\tbias += 1;\n"
				"\t\t\tparallel_for (int i = 0; i < out.size(); ++i) { out[i] = units[i % units.size()].weigh(out[i] + i, 40); }\n"
				"\t\t\tfor (int i = 0; i < out.size(); ++i) { s = (s * 31 + out[i] + bias) & 0xFFFFFF; }\n"
				"\t\t\ttotal += s & 7;\n"
				"\t\t}\n"
				"\t\treturn s; } }\n"
				"array<Unit> units; for (int i = 0; i < 4; ++i) { units.push(Unit()); }\n"
				"array<int> out; for (int i = 0; i < 64; ++i) { out.push(i); }\n"
				"to_string(units[0].run(units, out, 6)) + \" \" + to_string(units[0].bias) + \" \" + to_string(units[0].total) + \" \" + to_string(out[63]);";
			auto run_with = [&](backend_type a_backend, size_t a_workers) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(a_backend);
				e->execution_budget(0);
				e->parallel_thread_count(a_workers);
				stdlib::register_all(*e);
				try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
			};
			const std::string reference = run_with(backend_type::interpreter, 1);
			check(reference.rfind("throw:", 0) != 0, "the parallel loop runs on the interpreter: " + reference);
			for (const size_t workers : {size_t{1}, size_t{2}, size_t{8}}) { check_eq(reference, run_with(backend_type::vm, workers), "the vm under " + std::to_string(workers) + " workers"); }
		});

		test("the receiver is known by a field the block holds: a class a reload took the first field from keeps the guard", [this]() {
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (which == backend::vm_reference) { e->vm_reference_mode(true); }
				if (which == backend::vm_no_proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				stdlib::register_all(*e);
				std::string got;
				try {
					e->execute("class P { int a = 1; int x = 0; int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; other.x += 2; s += x + a; } return s; } }\nP first;\nfirst.run(first, 4);");
					e->execute("class P { int x = 0; int run(P& other, int n) { int s = 0; for (int i = 0; i < n; ++i) { x += 1; other.x += 2; s += x; } return s; } }\nP second;");
					got = e->execute("to_string(second.run(second, 10)) + \" \" + to_string(second.x) + \" \" + to_string(first.run(first, 10)) + \" \" + to_string(first.x);").to_string();
				} catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
				if (which == backend::interpreter) { expected = got; check(got.rfind("throw:", 0) != 0, "the reload runs on the interpreter: " + got); continue; }
				check_eq(expected, got, "both names reach the one field after the reload");
			}
		});

		test("a reload inside a callee that gives a field an accessor sends the running loop to the general form", [this]() {
			// the loop reads and writes the receiver's fields where the body's class laid them out; the host call redefines the class with a
			// getter over one of them, so the slot is no longer what the name means: the block leaves at the call's landing and the general
			// form reads the field through its accessor
			std::string expected;
			for (const backend which : {backend::interpreter, backend::vm, backend::vm_no_proofs, backend::vm_reference}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(which == backend::interpreter ? backend_type::interpreter : backend_type::vm);
				if (which == backend::vm_reference) { e->vm_reference_mode(true); }
				if (which == backend::vm_no_proofs) { e->type_proofs(false); }
				e->execution_budget(0);
				stdlib::register_all(*e);
				engine* raw = e.get();
				int reloads = 0;
				e->add_function("reload_now", [raw, &reloads](int i) -> int {
					if (i == 3 && reloads == 0) {
						++reloads;
						raw->execute("class P { int a = 2; int x = 0; int _get_a() { return 100; } int run(int n) { return 0 - n; } }");
					}
					return i;
				});
				e->execute("class P { int a = 2; int x = 0; int run(int n) { int s = 0; for (int i = 0; i < n; ++i) { x += a; int r = reload_now(i); s += r + x; } return s; } }\nP p;");
				std::string got;
				try {
					got = e->execute("to_string(p.run(8)) + \" \" + to_string(p.x) + \" \" + to_string(p.a);").to_string();
					got += " | " + e->execute("to_string(p.run(8)) + \" \" + to_string(p.x) + \" \" + to_string(p.a);").to_string();
				} catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
				if (which == backend::interpreter) { expected = got; check(got.rfind("throw:", 0) != 0, "the reload runs on the interpreter: " + got); continue; }
				check_eq(expected, got, "the running frame goes on through the accessor");
			}
		});
	}
};

}

using field_alias_tests = jai::foundry::tests::field_alias_tests;
FOUNDRY_REGISTER(field_alias_tests)
