// `T& f = name;` and `T& f = a.b.c;` bind as a call binds a T& argument: a place in the declaration's own slot (vm_backend::name_in_place), a holder
// only for what a place cannot stand for. Each row holds every form to the interpreter's text; the texts are those of the holders
#include "../case_table.hpp"

#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

struct named_reference_host {
	float level = 1.0f;
};

struct named_reference_meter {
	engine* eng = nullptr;
	float held = 5.0f;
	float level() const { (void)eng->execute("asked(\"read\");"); return held; }
	void set_level(float a_level) { (void)eng->execute("asked(\"write\");"); held = a_level; }
};

class named_reference_tests : public suite {
public:
	named_reference_tests() : suite("Named References"), units("named_references") {
		units.write("named_reference_unit.jai", "array<int> GA = [1, 2, 3]; int GN = 5;");
		units.write("named_reference_moved.jai", "class Own { int first = 1; V v; float t = 2.5; Box b; shared_ptr<Box> h; string added = \"a\"; int n = 8; string go() { return \"new\"; } }");
		units.write("named_reference_removed.jai", "class Own { int first = 1; float t = 2.5; shared_ptr<Box> h; string go() { return \"gone\"; } }");
		units.write("named_reference_path.jai", "class Box { int first = 1; array<float> xs; V v; } class V { string id; int more = 1; float x = 1.0; }");
		units.write("named_reference_retyped.jai", "class Own { V v; float n = 3.0; float t = 1.5; Box b; shared_ptr<Box> h; string go() { return \"retyped\"; } }");
	}

	static constexpr const char* world = R"JAI(
		string note = "";
		class V { float x = 1.0; string id = "v"; V() {} V(float a) { x = a; } ~V() { note += `~${x} `; } float twice() { return x * 2.0; } void put(float a) { x = a; } }
		class W : V { int more = 5; W(float a) : V(a) {} }
		class Box { V v; array<float> xs = [1.0, 2.0]; int n = 0; string t = "t"; map<string, int> m = {"a": 1}; var d = 1; shared_ptr<V> h = make_shared<V>(9.0); Box() {} Box(float a) : v(a) {} }
		string tried(function<string()> f) { try { return f(); } catch (e) { return `[${e.message}]`; } }
	)JAI";

	struct form {
		std::string name;
		backend_type backend = backend_type::vm;
		bool reference_mode = false;
		bool proofs = true;
		uint32_t exit_every = 0;
		uint32_t miss_every = 0;
	};

	static std::vector<form> forms() {
		std::vector<form> result{{"interpreter", backend_type::interpreter}, {"vm"}, {"vm-reference", backend_type::vm, true}, {"vm without proofs", backend_type::vm, false, false}};
		for (const uint32_t every : {1u, 3u, 7u}) { result.push_back({"an exit every " + std::to_string(every), backend_type::vm, false, true, every}); }
		if (engine::miss_injection_available()) {
			for (const uint32_t every : {1u, 2u, 3u}) { result.push_back({"a miss every " + std::to_string(every), backend_type::vm, false, true, 0, every}); }
		}
		return result;
	}

	std::shared_ptr<engine> made(const form& f) const {
		auto e = make_default_engine();
		e->set_backend(f.backend);
		if (f.reference_mode) { e->vm_reference_mode(true); }
		e->type_proofs(f.proofs);
		if (f.miss_every) { e->cells_miss_every(f.miss_every); }
		detail::engine_access::leaf_exit_every(*e, f.exit_every);
		stdlib::register_all(*e);
		e->add_include_path(units.at.string());
		return e;
	}

	void agrees(const std::string& body, const std::string& result, const std::string& expected) const {
		for (const form& f : forms()) {
			const auto e = made(f);
			check_eq(expected, printed_output(*e, world + body + "\nprint(" + result + ");"), f.name);
		}
	}

	void forge_tests() override {
		// each kind of field, in a loop that names it again at every pass
		test("a_methods_own_field_is_named_and_written", [this]() {
			agrees(R"JAI(
				class Own : Box { Own() : Box(3.0) {} Box inner;
					string go() { string s = ""; for (int i = 0; i < 3; ++i) { V& a = v; a.x += 1.0; array<float>& b = xs; b.push(i); b[0] += 0.5; int& c = n; c += 2; string& e = t; e += "!"; map<string, int>& g = m; g["k"] = i; var& k = d; k = i % 2 == 0 ? 7 : 8; shared_ptr<V>& l = h; V& o = h; o.x += 1.0; const V& p = v; auto& q = inner; q.n += 1;
						s += `${a.x} ${v.x} ${xs[0]} ${b.size()} ${n} ${c} ${t} ${m["k"]} ${d} ${l.x} ${h.x} ${p.twice()} ${inner.n}; `; l = make_shared<V>(20.0 + i); s += `${h.x} `; } return s; }
					string whole() { V& a = v; v = V(50.0); string s = `${a.x} `; a = inner.v; s += `${v.x} `; a.x = 4.0; return s + `${v.x} ${inner.v.x}`; }
					V& handed() { V& a = v; return a; } float two() { const V& a = v; const V& b = inner.v; return a.x * 10.0 + b.x; } }
				Own o; string r = o.go() + "| " + o.whole() + ` | ${o.two()} `; V& back = o.handed(); back.x = 77.0; 
)JAI", R"JAI(r + `${o.v.x} | ${note}`)JAI",
			       R"JAI(4.0 4.0 1.5 3 2 2 t! 0 7 10.0 10.0 8.0 1; 20.0 5.0 5.0 2.0 4 4 4 t!! 1 8 21.0 21.0 10.0 2; 21.0 6.0 6.0 2.5 5 6 6 t!!! 2 7 22.0 22.0 12.0 3; 22.0 | 50.0 1.0 4.0 1.0 | 41.0 77.0 | ~10.0 ~21.0 ~22.0 ~50.0 )JAI");
		});

		// each kind of local and by-value parameter, declared again at every pass
		test("a_local_is_named_and_written", [this]() {
			agrees(R"JAI(
				string go(V q, float z, array<int> ys) { string s = ""; V& w = q; w.x += 1.0; float& y = z; y *= 2.0; array<int>& u = ys; u.push(9); s += `${q.x} ${z} ${ys.size()} | `;
					for (int i = 0; i < 3; ++i) { V p(i); int n = i; string t = "a"; array<int> xs = [i]; map<string, int> m = {"a": i}; var d = i; auto e = 1.5; shared_ptr<V> h = make_shared<V>(30.0 + i);
						V& a = p; a.x += 1.0; int& b = n; b += 5; string& c = t; c += "b"; array<int>& f = xs; f.push(4); map<string, int>& g = m; g["b"] = 2; var& k = d; k = `s${i}`; auto& l = e; l += 1.0; shared_ptr<V>& o = h; V& r = h; r.x += 1.0; o.x += 1.0; const V& v = p; V& again = a; again.put(a.x * 2.0);
						s += `${p.x} ${n} ${t} ${xs.size()} ${m.size()} ${d} ${e} ${h.x} ${v.twice()} `; a = V(8.0); s += `${p.x}; `; } return s; }
				V start(2.0); string r = go(start, 1.5, [1]); 
)JAI", R"JAI(r + "| " + note)JAI",
			       R"JAI(3.0 3.0 2 | 2.0 5 ab 2 2 s0 2.5 32.0 4.0 8.0; 4.0 6 ab 2 2 s1 2.5 33.0 8.0 8.0; 6.0 7 ab 2 2 s2 2.5 34.0 12.0 8.0; | ~8.0 ~32.0 ~8.0 ~8.0 ~33.0 ~8.0 ~8.0 ~34.0 ~8.0 ~3.0 )JAI");
		});

		// p returned beside a reference to it, a reference returned, a reference returned by value
		test("a_local_named_and_returned_ends_as_it_did", [this]() {
			agrees(R"JAI(
				V moved() { V p(7.0); V& f = p; f.x += 1.0; return p; } V copied() { V p(17.0); V& f = p; f.x += 1.0; return f; } V& handed(V& q) { V& f = q; f.x += 1.0; return f; }
				string go() { V a = moved(); note += "| "; V b = copied(); note += "| "; V& c = handed(a); c.x += 1.0; return `${a.x} ${b.x} ${c.x} `; } string r = go(); 
)JAI", R"JAI(r + note)JAI",
			       R"JAI(10.0 18.0 10.0 ~8.0 | ~18.0 | ~18.0 ~10.0 )JAI");
		});

		// captured by value and by reference, the name and the variable it names, past the end of the frame
		test("a_lambda_keeps_what_the_name_stood_for", [this]() {
			agrees(R"JAI(
				array<function<float()>> kept; class Own { V v; void keep() { V& f = v; f.x = 5.0; kept.push([f]() { f.x += 1.0; return f.x; }); kept.push([&]() { f.x += 1.0; return f.x; }); } }
				void keep_local() { V p(7.0); float n = 1.0; V& f = p; float& g = n; g += 1.0; kept.push([f]() { f.x += 1.0; return f.x; }); kept.push([&]() { p.x += 1.0; g += 1.0; return f.x + g; }); f.x = 40.0; kept.push([&]() { return p.x * 1000.0 + n; }); }
				string go() { Own o; o.keep(); keep_local(); string s = ""; for (int i = 0; i < 2; ++i) { for (auto f : kept) { s += tried([&]() { return `${f()} `; }); } } return s + `${o.v.x} `; } string r = go(); 
)JAI", R"JAI(r + tried([]() { return `${kept[0]()} `; }) + note)JAI",
			       R"JAI(6.0 6.0 8.0 44.0 41003.0 7.0 7.0 9.0 46.0 42004.0 7.0 8.0 ~7.0 )JAI");
		});

		// from a parameter, a handle, an own field, a variable of the program, a loop's handles, an entry's handle, three steps deep
		test("a_path_is_named_where_it_leads", [this]() {
			agrees(R"JAI(
				class Deep { Box a; shared_ptr<Box> b = make_shared<Box>(6.0); } Deep G; shared_ptr<Deep> H = make_shared<Deep>(); array<shared_ptr<Box>> A = [make_shared<Box>(10.0), make_shared<Box>(20.0), make_shared<Box>(30.0)]; map<string, shared_ptr<Box>> M = {"a": make_shared<Box>(40.0)}; array<Box> B = [Box(1.0), Box(2.0)];
				class Own { Deep d; shared_ptr<Deep> e = make_shared<Deep>(); string go() { string s = ""; for (int i = 0; i < 2; ++i) { V& a = d.a.v; a.x += 1.0; float& b = e.b.v.x; b += 1.0; array<float>& c = d.b.xs; c.push(1.0); const V& f = this.d.a.v; V& g = d.a.h; g.x += 1.0; s += `${d.a.v.x} ${e.b.v.x} ${d.b.xs.size()} ${f.x} ${d.a.h.x}; `; } return s; } }
				string go(Deep& q, shared_ptr<Deep> h) { string s = ""; for (int i = 0; i < 3; ++i) { V& a = q.a.v; a.x += 1.0; int& b = h.b.n; b += 1; var& c = G.a.d; c = `d${i}`; string& e = H.b.t; e += "."; map<string, int>& f = q.b.m; f[`k${i}`] = i; s += `${G.a.v.x} ${h.b.n} ${G.a.d} ${H.b.t} ${q.b.m.size()}; `; }
					for (auto& x : A) { V& v = x.v; v.x += 0.5; s += `${v.x} `; } for (int i = 0; i < 3; ++i) { auto& x = A[i]; V& v = x.v; v.x += 0.5; auto y = A[2 - i]; int& n = y.n; n += i; s += `${x.v.x} ${x.n} `; } auto& z = M["a"]; V& w = z.v; w.x += 1.0; for (auto& x : B) { V& v = x.v; v.x += 1.0; } return s + `${M["a"].v.x} ${B[0].v.x} ${B[1].v.x}`; }
				Own o; string r = go(G, H) + " | " + o.go(); 
)JAI", R"JAI(r + "| " + note)JAI",
			       R"JAI(2.0 1 d0 t. 2; 3.0 2 d1 t.. 3; 4.0 3 d2 t... 4; 10.5 20.5 30.5 11.0 0 21.0 1 31.0 0 41.0 2.0 3.0 | 2.0 7.0 3 2.0 10.0; 3.0 8.0 4 3.0 11.0; | )JAI");
		});

		// the handle it went through given another object or none: raised where nothing else keeps the object, at every use
		test("a_path_keeps_no_object_alive", [this]() {
			agrees(R"JAI(
				shared_ptr<Box> H = make_shared<Box>(1.0);
				string go(int how) { string s = ""; for (int i = 0; i < 3; ++i) { shared_ptr<Box> h = make_shared<Box>(2.0 + i); V& f = h.v; int& n = h.n; float& x = h.v.x; f.x += 0.5; n = 7; s += `${h.v.x} ${h.n} ${x} `; if (i == 0) { continue; }
					if (how == 0) { h = make_shared<Box>(90.0); note += "again "; } if (how == 1) { h = null; note += "null "; } shared_ptr<Box> k; if (how == 2) { k = h; h = null; }
					s += tried([&]() { return `${f.x} `; }); s += tried([&]() { return `${n} `; }); s += tried([&]() { x = 3.0; return `${x} `; }); } return s; }
				string direct() { shared_ptr<Box> h = make_shared<Box>(3.0); V& f = h.v; h = null; return `${f.x}`; } string stored() { shared_ptr<Box> h = make_shared<Box>(3.0); int& n = h.n; h = null; n = 4; return "stored"; } string global_handle() { V& f = H.v; H = make_shared<Box>(8.0); return `${f.x}`; }
				string object() { shared_ptr<V> h = make_shared<V>(5.0); V& f = h; f.x += 1.0; string s = `${h.x} `; h = null; return s + `${f.x}`; } string of_null() { shared_ptr<V> h; V& f = h; return `${f.x}`; }
				string r = ""; for (int how = 0; how < 3; ++how) { r += go(how) + "| "; } r += tried([]() { return direct(); }) + tried([]() { return stored(); }) + tried([]() { return global_handle(); }) + tried([]() { return object(); }) + tried([]() { return of_null(); }); 
)JAI", R"JAI(r + note)JAI",
			       R"JAI(2.5 7 2.5 3.5 7 3.5 [Reference to a destroyed object][Reference to a destroyed object][Reference to a destroyed object]4.5 7 4.5 [Reference to a destroyed object][Reference to a destroyed object][Reference to a destroyed object]| 2.5 7 2.5 3.5 7 3.5 [Reference to a destroyed object][Reference to a destroyed object][Reference to a destroyed object]4.5 7 4.5 [Reference to a destroyed object][Reference to a destroyed object][Reference to a destroyed object]| 2.5 7 2.5 3.5 7 3.5 3.5 7 3.0 4.5 7 4.5 4.5 7 3.0 | [Reference to a destroyed object][Reference to a destroyed object][Reference to a destroyed object][Reference to a destroyed object][Reference target is null]~9.0 ~2.5 ~9.0 ~3.5 again ~9.0 ~90.0 ~9.0 ~4.5 again ~9.0 ~90.0 ~9.0 ~2.5 ~9.0 ~3.5 null ~9.0 ~4.5 null ~9.0 ~2.5 ~9.0 ~3.0 ~9.0 ~3.0 ~9.0 ~3.0 ~9.0 ~3.0 ~9.0 ~1.0 ~6.0 )JAI");
		});

		// each kind, in a function, while another function and the name itself write it
		test("a_variable_of_the_program_is_named", [this]() {
			agrees(R"JAI(
				array<float> GA = [1.0]; float GF = 1.0; V GV(5.0); var GD = 3; map<string, int> GM; shared_ptr<V> GH = make_shared<V>(6.0); string GT = "g"; namespace ns { int hidden = 4; }
				void other() { GA.push(5.0); GF += 10.0; GV.x += 10.0; GH = make_shared<V>(60.0); }
				string go() { string s = ""; for (int i = 0; i < 3; ++i) { array<float>& a = GA; a.push(i); float& b = GF; b += 0.5; V& c = GV; c.x += 1.0; var& d = GD; d = i % 2 == 0 ? 1 : 2; map<string, int>& e = GM; e[`${i}`] = i; string& t = GT; t += "."; int& n = ns::hidden; n += 1; shared_ptr<V>& h = GH; V& u = GH; u.x += 1.0; other(); const array<float>& ca = GA; auto& cb = GV;
					s += `${a.size()} ${GA.size()} ${GF} ${b} ${GV.x} ${GD} ${GM.size()} ${GT} ${ns::hidden} ${h.x} ${ca[0]} ${cb.x}; `; } return s; } string r = go() + go(); 
)JAI", R"JAI(r + note)JAI",
			       R"JAI(3 3 11.5 11.5 16.0 1 1 g. 5 60.0 1.0 16.0; 5 5 22.0 22.0 27.0 2 2 g.. 6 60.0 1.0 27.0; 7 7 32.5 32.5 38.0 1 3 g... 7 60.0 1.0 38.0; 9 9 43.0 43.0 49.0 1 3 g.... 8 60.0 1.0 49.0; 11 11 53.5 53.5 60.0 2 3 g..... 9 60.0 1.0 60.0; 13 13 64.0 64.0 71.0 1 3 g...... 10 60.0 1.0 71.0; ~7.0 ~61.0 ~61.0 ~61.0 ~61.0 ~61.0 )JAI");
		});

		// a name of the program, a var, a conversion, a static, a class beside its base, a name of a name
		test("what_takes_a_holder_answers_the_same", [this]() {
			agrees(R"JAI(
				class S { static int count = 1; static V held = V(3.0); } int P = 1; int& PR = P; PR += 1; V PV(2.0); V& PVR = PV; PVR.x += 1.0; { int q = 5; int& r = q; r += 1; note += `${q} `; }
				string go(var a, int n) { var& b = a; b = "text"; auto& c = a; c = 5; var& c2 = c; c2 = 1.5; const float& f = n; n += 1; float g = f; const int& same = n; n += 1; W w(4.0); V& v = w; v.x += 1.0; const V& cv = w; int& k = S::count; k += 1; V& sv = S::held; sv.x += 1.0; static int seen = 0; int& st = seen; st += 1;
					return `${a} ${f} ${g} ${same} ${w.x} ${v.x} ${cv.x} ${w.more} ${S::count} ${S::held.x} ${seen}; `; }
				string wrong() { var d = "x"; string s = ""; s += tried([&]() { int& n = d; return `${n}`; }); return s; } 
)JAI", R"JAI(go(1, 3) + go(2.5, 4) + `${P} ${PV.x} ` + wrong() + note)JAI",
			       R"JAI(1.5 3.0 3.0 5 5.0 5.0 5.0 5 2 4.0 1; 1.5 4.0 4.0 6 5.0 5.0 5.0 5 3 5.0 2; 2 3.0 [Cannot initialize 'n' (declared int&) with string]6 ~5.0 ~5.0 )JAI");
		});

		// the variable by value and by reference beside its name, and both names at once
		test("two_names_of_one_thing_meet_in_a_call", [this]() {
			agrees(R"JAI(
				float by_value(V a, V& b) { b.x += 1.0; return a.x * 100.0 + b.x; } float both(V& a, V& b) { a.x += 1.0; b.x += 1.0; return a.x * 100.0 + b.x; } float sizes(array<int> a, array<int>& b) { b.push(1); return a.size() * 100.0 + b.size(); }
				class Own { V v; array<int> xs = [1]; string go() { V& f = v; array<int>& a = xs; string s = `${by_value(v, f)} ${by_value(f, v)} ${both(v, f)} ${both(f, f)} ${sizes(xs, a)} ${sizes(a, xs)} `; v = f; f = v; a = xs; return s + `${v.x} ${xs.size()}`; } }
				string go() { V p(1.0); V& f = p; array<int> xs = [1]; array<int>& a = xs; string s = `${by_value(p, f)} ${by_value(f, p)} ${both(p, f)} ${both(f, f)} ${sizes(xs, a)} ${sizes(a, xs)} `; p = f; f = p; a = xs; V q = f; q.x = 0.0; return s + `${p.x} ${xs.size()}`; } Own o; string r = go() + " | " + o.go(); 
)JAI", R"JAI(r + " | " + note)JAI",
			       R"JAI(102.0 203.0 505.0 707.0 102.0 203.0 7.0 3 | 102.0 203.0 505.0 707.0 102.0 203.0 7.0 3 | ~1.0 ~2.0 ~0.0 ~7.0 ~1.0 ~2.0 )JAI");
		});

		// a local, a field and a path named below a recursion that moves the stack, and one that raises
		test("a_name_stands_while_the_stack_grows", [this]() {
			agrees(R"JAI(
				int down(int n, V& v) { V local(n); V& f = local; int k = n; int& m = k; if (n == 0) { return 0; } int r = down(n - 1, f); m += 1; f.x += 1.0; v.x += 1.0; return r + k + (local.x == n + 1.0 ? 1 : 1000000); }
				int raises(int n, V& v) { V local(n); V& f = local; if (n == 0) { throw "bottom"; } return raises(n - 1, f) + 1; }
				string go() { note = ""; V p(0.0); float z = 1.0; Box b(2.0); V& f = p; float& g = z; V& h = b.v; string s = `${down(60, f)} `; g += 1.0; h.x += 1.0; note = ""; try { raises(3, f); } catch (e) { s += `${e} `; } return s + `${p.x} ${f.x} ${z} ${b.v.x} `; } string r = go(); 
)JAI", R"JAI(r + note)JAI",
			       R"JAI(59001891 bottom 1.0 1.0 2.0 3.0 ~0.0 ~1.0 ~2.0 ~3.0 ~9.0 ~3.0 ~1.0 )JAI");
		});

		// a parameter, a local, an own field and a path held over yields while the program changes them
		test("a_generator_parks_with_its_names", [this]() {
			agrees(R"JAI(
				Box GB(4.0); class Own { V v; coroutine float walk(int n) { V& f = v; int& k = n; float t = 0.0; for (int i = 0; i < 3; ++i) { V p(i); V& a = p; V& b = GB.v; f.x += 1.0; k += 1; yield f.x + b.x * 100.0; a.x += 1.0; t += p.x + b.x + n; } return t; } }
				string go() { Own o; auto h = o.walk(5); auto h2 = o.walk(7); string s = ""; while (!h.done()) { s += `${h.next()} `; GB.v.x += 1.0; o.v.x += 10.0; array<int> room; room.resize(300); if (!h2.done()) { s += `${h2.next()} `; } } return s + `${o.v.x} `; } string r = go(); 
)JAI", R"JAI(r + note)JAI",
			       R"JAI(402.0 513.0 514.0 625.0 626.0 737.0 45.0 54.0 47.0 ~1.0 ~1.0 ~2.0 ~2.0 ~3.0 ~3.0 ~47.0 )JAI");
		});

		// names declared ahead of the region and in it, over an own field, a local, a path and a variable of the program
		test("a_parallel_body_names_what_it_reads_and_its_own", [this]() {
			agrees(R"JAI(
				class P { float x = 1.0; array<int> ys = [1, 2]; P() {} P(float a) { x = a; } } class Part { P v; int n = 0; Part() {} Part(float a) : v(a) {} int part(int i) { const array<int>& f = v.ys; P& w = v; w.x += 1.0; int& m = n; m += i; const P& u = this.v; return cast<int>(f[i & 1] + u.x) + m; } }
				array<int> GA = [1, 2, 3, 4]; P GP(6.0); class Own { array<int> xs = [1, 2, 3, 4, 5, 6, 7, 8]; Part b; array<Part> many = [Part(1.0), Part(2.0), Part(3.0), Part(4.0), Part(5.0), Part(6.0), Part(7.0), Part(8.0)];
					string go() { const array<int>& f = xs; const P& v = b.v; array<int> out; out.resize(8);
						parallel_for (int i = 0; i < 8; ++i) { const array<int>& g = xs; const array<int>& p = GA; const P& gp = GP; int local = i; int& l = local; l += 1; P made(i); P& m = made; m.x += 1.0; const P& there = b.v; const P& deep = many[i].v; Part mine(i); P& own = mine.v; own.x += 0.5; int& count = mine.n; count = 3; out[i] = f[i] + g[i] + p[i & 3] + local + cast<int>(v.x + made.x + gp.x + there.x * 100.0 + deep.x * 1000.0 + mine.v.x * 2.0) + mine.n; }
						parallel_for (auto& one : many) { P& deep = one.v; deep.x += 0.5; int& n = one.n; n = one.part(3); const P& there = b.v; n += cast<int>(there.x); }
						string s = ""; for (int x : out) { s += `${x} `; } for (auto& one : many) { s += `${one.n} ${one.v.x} `; } return s; } }
				Own o;
)JAI", R"JAI(o.go() + o.go())JAI",
			       R"JAI(1116 2123 3130 4137 5140 6147 7154 8161 8 2.5 9 3.5 10 4.5 11 5.5 12 6.5 13 7.5 14 8.5 15 9.5 2616 3623 4630 5637 6640 7647 8654 9661 18 4.0 20 5.0 22 6.0 24 7.0 26 8.0 28 9.0 30 10.0 32 11.0 )JAI");
		});

		// the function's own scope takes the declaration: the name stays with the variable it was bound to
		test("an_include_in_the_function_declares_beside_the_name", [this]() {
			agrees(R"JAI(
				array<int> GA = [1]; int GN = 1; string go() { array<int>& a = GA; int& n = GN; a.push(7); n = 9; include("named_reference_unit.jai"); a.push(8); n += 1; return `${a.size()} ${GA.size()} ${n} ${GN} `; } string r = go(); r += go(); 
)JAI", R"JAI(r + `${GA.size()} ${GN}`)JAI",
			       R"JAI(3 3 10 5 5 3 10 5 5 10)JAI");
		});

		// a name of a parameter and of a local is written with the frame, any other is refused as it was
		test("a_saved_generator_keeps_a_name_of_its_own_local", [this]() {
			agrees(R"JAI(
				coroutine float local_value(int n) { V p(n); V& f = p; int& m = n; yield f.x; f.x += 1.0; m += 1; yield p.x + n * 100; } class Own { V v; coroutine float field(int n) { V& f = v; f.x += n; yield f.x; } } coroutine float path(Box b) { V& f = b.v; yield f.x; f.x += 1.0; yield b.v.x; } coroutine float global() { array<float>& a = GB.xs; yield a[0]; yield a[1]; } Box GB;
				string saved(var h, string name) { return tried([&]() { string s = `${name}: ${h.next()} `; var text = to_json(h); var loaded = from_json(text); s += `${text == to_json(loaded)} `; s += `${loaded.next()} `; s += `${h.next()} `; return s; }) + "|"; } Own o;
)JAI", R"JAI(saved(local_value(2), "local") + saved(o.field(3), "field") + saved(path(Box()), "path") + saved(global(), "global"))JAI",
			       R"JAI(local: 2.0 true 303.0 303.0 |[Cannot save coroutine 'Own::field': its local 'f' is a reference the save cannot name]|[Cannot save coroutine 'path': its local 'f' is a reference the save cannot name]|[Cannot save coroutine 'global': its local 'a' is a reference the save cannot name]|)JAI");
		});

		// bound once, past the frame that bound it
		test("a_static_reference_keeps_what_it_named", [this]() {
			agrees(R"JAI(
				V GV; Box GB; shared_ptr<Box> GH = make_shared<Box>();
				class Own { V v; float n = 1.0; string go() { static V& f = v; static float& k = n; static V& g = GV; static V& p = GB.v; static V& q = GH.v; f.x += 1.0; k += 1.0; g.x += 1.0; p.x += 1.0; q.x += 1.0; return `${f.x} ${v.x} ${k} ${n} ${g.x} ${p.x} ${q.x} `; } }
				string keep(float x) { static float& r = x; r += 1.0; return `${r} ${x} `; } Own a; Own b; string r = a.go() + a.go() + "| " + b.go() + b.go() + "| " + a.go();
)JAI", R"JAI(r + "| " + keep(1.0) + keep(5.0) + keep(7.0))JAI",
			       R"JAI(2.0 2.0 2.0 2.0 2.0 2.0 2.0 3.0 3.0 3.0 3.0 3.0 3.0 3.0 | 4.0 1.0 4.0 1.0 4.0 4.0 4.0 5.0 1.0 5.0 1.0 5.0 5.0 5.0 | 6.0 6.0 6.0 6.0 6.0 6.0 6.0 | 2.0 2.0 3.0 5.0 4.0 7.0 )JAI");
		});

		// the source is a value, a handle, another kind or a captured variable from pass to pass: the name answers so, and what each pass held dies in it
		test("a_pass_whose_name_binds_otherwise_ends_as_it_did", [this]() {
			agrees(R"JAI(
				var GD = 1; class Own { var d = V(1.0); V v; Box b;
					void turn(var& t, int i) { if (i == 1) { t = make_shared<V>(20.0); } else if (i == 2) { t = "text"; } else if (i == 3) { t = V(40.0); } else if (i == 4) { t = W(50.0); } else if (i == 5) { t = null; } else { t = V(60.0 + i); } note += `:${i} `; }
					string field() { string s = ""; for (int i = 0; i < 7; ++i) { s += tried([&]() { return ""; }); try { turn(d, i); V& f = d; f.x += 1.0; s += `${f.x} `; if (i == 3) { continue; } } catch (e) { s += `[${e.message}] `; } note += "; "; } return s; }
					string path(Box& q) { string s = ""; for (int i = 0; i < 7; ++i) { try { turn(q.d, i); V& f = q.d; f.x += 1.0; V& g = f; g.x += 0.5; s += `${f.x} `; if (i == 3) { continue; } } catch (e) { s += `[${e.message}] `; } note += "; "; } return s; }
					string handle() { string s = ""; shared_ptr<V> h = make_shared<V>(70.0); for (int i = 0; i < 4; ++i) { try { V& f = h; f.x += 1.0; s += `${f.x} `; h = i == 1 ? null : make_shared<V>(71.0 + i); s += tried([&]() { return `${f.x} `; }); } catch (e) { s += `[${e.message}] `; } note += "; "; } return s; } }
				string local(int stop) { string s = ""; var d = V(1.0); Own o; for (int i = 0; i < 7; ++i) { try { o.turn(d, i); V& f = d; f.x += 1.0; s += `${f.x} `; if (i == stop) { break; } } catch (e) { s += `[${e.message}] `; } note += "; "; } return s; }
				string program() { string s = ""; Own o; for (int i = 0; i < 7; ++i) { try { o.turn(GD, i); V& f = GD; f.x += 1.0; s += `${f.x} `; } catch (e) { s += `[${e.message}] `; } note += "; "; } return s; }
				string captured() { string s = ""; V p(80.0); float n = 1.0; array<function<void()>> later; for (int i = 0; i < 4; ++i) { V& f = p; float& g = n; f.x += 1.0; g += 1.0; if (i == 1) { later.push([&]() { p.x += 5.0; n += 5.0; }); } for (auto& l : later) { l(); } s += `${f.x} ${p.x} ${g} ${n} `; note += "; "; } return s; }
				string made(int stop) { string s = ""; V p(1.0); Own o; for (int i = 0; i < 5; ++i) { if (i % 2 == 0) { const V& t = V(90.0 + i); s += `${t.x} `; if (i == stop) { continue; } } else { V& f = p; f.x += 1.0; const V& g = o.v; s += `${f.x} ${g.x} `; } note += "- "; const V& u = V(95.0 + i); V& w = o.b.v; w.x += u.x; note += "; "; } return s + `${o.b.v.x} `; }
				Own o; Box b; string r = o.field(); note += "| "; r += "| " + o.path(b); note += "| "; r += "| " + o.handle(); note += "| "; r += "| " + local(9) + local(3); note += "| "; r += "| " + program(); note += "| "; r += "| " + captured(); note += "| "; r += "| " + made(9) + made(2); 
)JAI", R"JAI(r + "| " + note)JAI",
			       R"JAI(61.0 21.0 [Cannot initialize 'f' (declared V&) with string] 41.0 51.0 [Reference target is null] 67.0 | 61.5 21.5 [Cannot initialize 'f' (declared V&) with string] 41.5 51.5 [Reference target is null] 67.5 | 71.0 [Reference to a destroyed object]72.0 [Reference to a destroyed object][Reference target is null] [Reference target is null] | 61.0 21.0 [Cannot initialize 'f' (declared V&) with string] 41.0 51.0 [Reference target is null] 67.0 61.0 21.0 [Cannot initialize 'f' (declared V&) with string] 41.0 | 61.0 21.0 [Cannot initialize 'f' (declared V&) with string] 41.0 51.0 [Reference target is null] 67.0 | 81.0 81.0 2.0 2.0 87.0 87.0 8.0 8.0 93.0 93.0 14.0 14.0 99.0 99.0 20.0 20.0 | 90.0 2.0 1.0 92.0 3.0 1.0 94.0 486.0 90.0 2.0 1.0 92.0 3.0 1.0 94.0 389.0 | ~1.0 ~60.0 :0 ; ~61.0 :1 ; ~21.0 :2 ; ~40.0 :3 ~41.0 ~50.0 :4 ; ~51.0 :5 ; ~66.0 :6 ; | ~60.0 :0 ; ~61.5 :1 ; ~21.5 :2 ; ~40.0 :3 ~41.5 ~50.0 :4 ; ~51.5 :5 ; ~66.0 :6 ; | ~71.0 ; ~72.0 ; ; ; | ~1.0 ~60.0 :0 ; ~61.0 :1 ; ~21.0 :2 ; ~40.0 :3 ; ~41.0 ~50.0 :4 ; ~51.0 :5 ; ~66.0 :6 ; ~9.0 ~1.0 ~1.0 ~1.0 ~67.0 ~1.0 ~60.0 :0 ; ~61.0 :1 ; ~21.0 :2 ; ~40.0 :3 ~9.0 ~1.0 ~1.0 ~1.0 ~41.0 | ~60.0 :0 ; ~61.0 :1 ; ~21.0 :2 ; ~40.0 :3 ; ~41.0 ~50.0 :4 ; ~51.0 :5 ; ~66.0 :6 ; ~9.0 ~1.0 ~1.0 ~1.0 | ; ; ; ; ~99.0 | ~90.0 - ; ~95.0 - ; ~96.0 ~92.0 - ; ~97.0 - ; ~98.0 ~94.0 - ; ~99.0 ~9.0 ~486.0 ~1.0 ~1.0 ~3.0 ~90.0 - ; ~95.0 - ; ~96.0 ~92.0 - ; ~98.0 ~94.0 - ; ~99.0 ~9.0 ~389.0 ~1.0 ~1.0 ~3.0 )JAI");
		});

		// the name holds an element's place: a push, an insert or an erase between two uses moves the element or ends it
		test("a_path_from_a_name_stands_while_its_array_changes", [this]() {
			agrees(R"JAI(
				class Stats { int hp = 1; V v; array<int> xs = [1]; } class Row { Stats stats; int id = 0; Row(int a) { id = a; } }
				string go(int how) { string s = ""; array<Row> rows = [Row(1), Row(2), Row(3)]; for (int i = 0; i < 3 && i < rows.size(); ++i) { Row& a = rows[i]; int& h = a.stats.hp; V& v = a.stats.v; Stats& t = a.stats; float& x = t.v.x; array<int>& xs = t.xs; h += 1;
					if (how == 0) { for (int k = 0; k < 20; ++k) { rows.push(Row(10 + k)); } } if (how == 1) { rows.insert(0, Row(50 + i)); } if (how == 2 && i == 1) { rows.erase(1); } if (how == 3 && i == 1) { rows.clear(); for (int k = 0; k < 3; ++k) { rows.push(Row(70 + k)); } } if (how == 4) { rows[i] = Row(90 + i); }
					s += tried([&]() { h += 1; return `${h} `; }); s += tried([&]() { v.x += 1.0; return `${v.x} `; }); s += tried([&]() { t.hp += 1; return `${t.hp} `; }); s += tried([&]() { x += 1.0; xs.push(i); return `${x} ${xs.size()} `; }); s += tried([&]() { return `${a.id} ${a.stats.hp}; `; }); }
					for (auto& one : rows) { if (one.id < 10 || one.id >= 50) { s += `${one.id}:${one.stats.hp}:${one.stats.v.x} `; } } return s; }
				string handles() { string s = ""; array<shared_ptr<Row>> rows = [make_shared<Row>(1), make_shared<Row>(2)]; for (int i = 0; i < 2; ++i) { auto& a = rows[i]; int& h = a.stats.hp; Stats& t = a.stats; h += 1; for (int k = 0; k < 20; ++k) { rows.push(make_shared<Row>(k)); } h += 1; t.v.x += 1.0; s += `${h} ${rows[i].stats.hp} ${rows[i].stats.v.x}; `; } return s; }
				string plain(int how) { string s = ""; array<Row> rows = [Row(1), Row(2)]; for (int i = 0; i < 2; ++i) { Row& a = rows[i]; int& h = a.stats.hp; Stats& t = a.stats; h += 1; if (how == 0) { rows.push(Row(3)); } else { rows.insert(0, Row(4)); } h += 1; t.hp += 1; s += `${h} ${a.id} ${rows[i].stats.hp} ${rows.size()}; `; } return s; }
				string entries() { string s = ""; map<string, Row> m = {"a": Row(1)}; for (int i = 0; i < 3; ++i) { Row& a = m["a"]; int& h = a.stats.hp; h += 1; for (int k = 0; k < 20; ++k) { m[`${i}${k}`] = Row(k); } h += 1; s += `${h} ${m["a"].stats.hp}; `; } return s; }
				string r = ""; for (int how = 0; how < 5; ++how) { r += go(how) + "| "; } note = ""; 
)JAI", R"JAI(r + handles() + "| " + plain(0) + plain(1) + "| " + entries())JAI",
			       R"JAI(3 2.0 4 3.0 2 1 4; 3 2.0 4 3.0 2 2 4; 3 2.0 4 3.0 2 3 4; 1:4:3.0 2:4:3.0 3:4:3.0 | 3 2.0 4 3.0 2 1 4; 6 4.0 7 5.0 3 1 7; 9 6.0 10 7.0 4 1 10; 52:1:1.0 51:1:1.0 50:1:1.0 1:10:7.0 2:1:1.0 3:1:1.0 | 3 2.0 4 3.0 2 1 4; [Reference to a removed array element][Reference to a removed array element][Reference to a removed array element][Reference to a removed array element][Reference to a removed array element]1:4:3.0 3:1:1.0 | 3 2.0 4 3.0 2 1 4; [Reference to a removed array element][Reference to a removed array element][Reference to a removed array element][Reference to a removed array element][Reference to a removed array element]3 2.0 4 3.0 2 72 4; 70:1:1.0 71:1:1.0 72:4:3.0 | 2 2.0 3 3.0 2 90 3; 2 2.0 3 3.0 2 91 3; 2 2.0 3 3.0 2 92 3; 90:3:3.0 91:3:3.0 92:3:3.0 | 3 3 2.0; 3 3 2.0; | 4 1 4 3; 4 2 4 4; 4 1 1 3; 7 1 1 4; | 3 3; 5 5; 7 7; )JAI");
		});

		// a const that a var holds: the write through its name, its path's, a name's of either, and a const receiver's field raises, one through a handle runs
		test("a_const_behind_a_name_stays_read_only", [this]() {
			agrees(R"JAI(
				class Tower { Box part; int hp = 10; var loose = Box(); shared_ptr<Box> held = make_shared<Box>(); void grow() { auto& r = part.n; r += 1; } void lift() { auto& r = held.n; r += 1; } }
				const var GC = Tower();
				class Own { const var c = Tower(); string go() { string s = ""; for (int i = 0; i < 2; ++i) { auto& r = c; auto& p = c.part; auto& q = r; auto& u = q.part; auto& h = c.held; auto& l = c.loose; auto& n = c.hp; auto& deep = u.v;
					try { r.hp = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { p.n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { q.hp = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { u.n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } 
					try { deep.x = 5.0; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { l.n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { h.n = 6; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { c.grow(); s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { r.lift(); s += "wrote "; } catch (e) { s += `[${e.message}] `; } }
					return s + `${c.hp} ${c.part.n} ${c.part.v.x} ${c.loose.n} ${c.held.n}`; } }
				string locals(const var c, var m) { string s = ""; const var d = Tower(); for (int i = 0; i < 2; ++i) { auto& r = c; auto& p = d.part; auto& q = r; auto& u = q.part; auto& h = d.held; auto& w = m; auto& x = w.part; w.hp = 7; x.n = 8;
					try { r.hp = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { p.n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { q.hp = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { u.n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { h.n = 6; s += "wrote "; } catch (e) { s += `[${e.message}] `; } }
					return s + `${c.hp} ${c.part.n} ${d.part.n} ${d.held.n} ${m.hp} ${m.part.n}`; }
				string program() { string s = ""; for (int i = 0; i < 2; ++i) { auto& r = GC; auto& p = GC.part; auto& q = r; auto& u = q.part; auto& h = GC.held;
					try { r.hp = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { p.n = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { q.hp = 5; s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { u.xs.push(1.0); s += "wrote "; } catch (e) { s += `[${e.message}] `; } try { h.n = 6; s += "wrote "; } catch (e) { s += `[${e.message}] `; } }
					return s + `${GC.hp} ${GC.part.n} ${GC.part.xs.size()} ${GC.held.n}`; }
				Own o; 
)JAI", R"JAI(o.go() + "| " + locals(Tower(), Tower()) + "| " + program())JAI",
			       R"JAI([Cannot assign to 'r.hp': it is read-only ('r' is const)] [Cannot assign to 'p.n': it is read-only ('p' is const)] [Cannot assign to 'q.hp': it is read-only ('q' is const)] [Cannot assign to 'u.n': it is read-only ('u' is const)] [Cannot assign to 'deep.x': it is read-only ('deep' is const)] [Cannot assign to 'n': it is read-only] [Cannot assign to 'l.n': it is read-only ('l' is const)] wrote [Cannot call 'grow' on 'c': 'c' is const and 'grow' writes its receiver (line 8)] wrote [Cannot assign to 'r.hp': it is read-only ('r' is const)] [Cannot assign to 'p.n': it is read-only ('p' is const)] [Cannot assign to 'q.hp': it is read-only ('q' is const)] [Cannot assign to 'u.n': it is read-only ('u' is const)] [Cannot assign to 'deep.x': it is read-only ('deep' is const)] [Cannot assign to 'n': it is read-only] [Cannot assign to 'l.n': it is read-only ('l' is const)] wrote [Cannot call 'grow' on 'c': 'c' is const and 'grow' writes its receiver (line 8)] wrote 10 0 1.0 0 7| [Cannot assign to 'r.hp': it is read-only ('r' is const)] [Cannot assign to 'p.n': it is read-only ('p' is const)] [Cannot assign to 'q.hp': it is read-only ('q' is const)] [Cannot assign to 'u.n': it is read-only ('u' is const)] wrote [Cannot assign to 'r.hp': it is read-only ('r' is const)] [Cannot assign to 'p.n': it is read-only ('p' is const)] [Cannot assign to 'q.hp': it is read-only ('q' is const)] [Cannot assign to 'u.n': it is read-only ('u' is const)] wrote 10 0 0 6 7 8| [Cannot assign to 'r.hp': it is read-only ('r' is const)] [Cannot assign to 'p.n': it is read-only ('p' is const)] [Cannot assign to 'q.hp': it is read-only ('q' is const)] [Cannot call 'push' on 'u.xs': 'u' is const and 'push' changes it] wrote [Cannot assign to 'r.hp': it is read-only ('r' is const)] [Cannot assign to 'p.n': it is read-only ('p' is const)] [Cannot assign to 'q.hp': it is read-only ('q' is const)] [Cannot call 'push' on 'u.xs': 'u' is const and 'push' changes it] wrote 10 0 2 6)JAI");
		});

		// a reference that is the last owner of its object ends with its frame, and the destructor that runs then returns through the same places
		test("a_reference_that_owns_its_object_last_ends_with_its_frame", [this]() {
			agrees(R"JAI(
				string ended = "";
				class Part { int n = 1; Part() {} Part(int v) { n = v; } ~Part() { var x = n; var y = 0.5; var z = x + y; ended += `${z} `; } }
				class Whole { Part part; var loose = Part(7); shared_ptr<Part> held = make_shared<Part>(5); }
				class Leaf { int n; Leaf(int v) { n = v; } }
				array<Leaf> outer = [Leaf(1), Leaf(2), Leaf(3)];
				string inner(const var c) { string s = ""; for (int i = 0; i < 2; ++i) { auto& r = c; auto& p = c.part; auto& q = r; auto& u = q.part; try { p.n = 5; } catch (e) { s += "x"; } try { u.n = 5; } catch (e) { s += "y"; } } return s; }
				string work() { Leaf& keep = outer[1]; outer.push(Leaf(9)); string s = inner(Whole()); keep.n += 100; return s + ` ${keep.n}`; }
)JAI", R"JAI(work() + " " + work() + " " + to_string(outer[1].n) + " " + ended)JAI", "xyxy 102 xyxy 202 202 5.5 7.5 1.5 5.5 7.5 1.5 ");
		});

		// the class loaded again while its fields are named
		test("a_reload_between_two_uses_moved", [this]() {
			agrees(R"JAI(
				string use(V& f, int& k, float& g, float& deep) { string s = ""; s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); return s; }
				class Own { V v; int n = 3; float t = 1.5; Box b; shared_ptr<Box> h = make_shared<Box>(4.0);
					string go() { string s = ""; for (int i = 0; i < 3; ++i) { V& f = v; int& k = n; float& g = t; float& deep = h.v.x; V& u = b.v; f.x += 1.0; k += 1; u.x += 1.0; s += `${f.x} ${k} ${g} ${deep} ${u.x}; `; if (i == 1) { import "named_reference_moved.jai"; }
						s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); s += tried([&]() { u.x += 1.0; return `${u.x} `; }); s += tried([&]() { return use(f, k, g, deep); }); s += "| "; } return s; } }
				Own o; string r = o.go();
)JAI", R"JAI(r)JAI",
			       R"JAI(2.0 4 1.5 4.0 2.0; 1.5 2.5 2.0 3.0 5 5.0 3.0 2.5 3.5 3.0 4.0 6 6.0 | 5.0 7 3.5 6.0 4.0; 3.5 4.5 5.0 6.0 8 7.0 5.0 4.5 5.5 6.0 7.0 9 8.0 | 8.0 10 5.5 8.0 6.0; 5.5 6.5 8.0 9.0 11 9.0 7.0 6.5 7.5 9.0 10.0 12 10.0 | )JAI");
		});

		// the class loaded again while its fields are named
		test("a_reload_between_two_uses_removed", [this]() {
			agrees(R"JAI(
				string use(V& f, int& k, float& g, float& deep) { string s = ""; s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); return s; }
				class Own { V v; int n = 3; float t = 1.5; Box b; shared_ptr<Box> h = make_shared<Box>(4.0);
					string go() { string s = ""; for (int i = 0; i < 2; ++i) { V& f = v; int& k = n; float& g = t; float& deep = h.v.x; V& u = b.v; f.x += 1.0; k += 1; u.x += 1.0; s += `${f.x} ${k} ${g} ${deep} ${u.x}; `; if (i == 1) { import "named_reference_removed.jai"; }
						s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); s += tried([&]() { u.x += 1.0; return `${u.x} `; }); s += tried([&]() { return use(f, k, g, deep); }); s += "| "; } return s; } }
				Own o; string r = o.go();
)JAI", R"JAI(r)JAI",
			       R"JAI(2.0 4 1.5 4.0 2.0; 1.5 2.5 2.0 3.0 5 5.0 3.0 2.5 3.5 3.0 4.0 6 6.0 | 5.0 7 3.5 6.0 4.0; 3.5 4.5 [Reference to a removed field][Reference to a removed field]7.0 [Reference to a destroyed object][Reference to a removed field]| )JAI");
		});

		// the class loaded again while its fields are named
		test("a_reload_between_two_uses_path", [this]() {
			agrees(R"JAI(
				string use(V& f, int& k, float& g, float& deep) { string s = ""; s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); return s; }
				class Own { V v; int n = 3; float t = 1.5; Box b; shared_ptr<Box> h = make_shared<Box>(4.0);
					string go() { string s = ""; for (int i = 0; i < 3; ++i) { V& f = v; int& k = n; float& g = t; float& deep = h.v.x; V& u = b.v; f.x += 1.0; k += 1; u.x += 1.0; s += `${f.x} ${k} ${g} ${deep} ${u.x}; `; if (i == 1) { import "named_reference_path.jai"; }
						s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); s += tried([&]() { u.x += 1.0; return `${u.x} `; }); s += tried([&]() { return use(f, k, g, deep); }); s += "| "; } return s; } }
				Own o; string r = o.go();
)JAI", R"JAI(r)JAI",
			       R"JAI(2.0 4 1.5 4.0 2.0; 1.5 2.5 2.0 3.0 5 5.0 3.0 2.5 3.5 3.0 4.0 6 6.0 | 5.0 7 3.5 6.0 4.0; 3.5 4.5 5.0 6.0 8 7.0 5.0 4.5 5.5 6.0 7.0 9 8.0 | 8.0 10 5.5 8.0 6.0; 5.5 6.5 8.0 9.0 11 9.0 7.0 6.5 7.5 9.0 10.0 12 10.0 | )JAI");
		});

		// the class loaded again while its fields are named
		test("a_reload_between_two_uses_retyped", [this]() {
			agrees(R"JAI(
				string use(V& f, int& k, float& g, float& deep) { string s = ""; s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); return s; }
				class Own { V v; int n = 3; float t = 1.5; Box b; shared_ptr<Box> h = make_shared<Box>(4.0);
					string go() { string s = ""; for (int i = 0; i < 2; ++i) { V& f = v; int& k = n; float& g = t; float& deep = h.v.x; V& u = b.v; f.x += 1.0; k += 1; u.x += 1.0; s += `${f.x} ${k} ${g} ${deep} ${u.x}; `; if (i == 1) { import "named_reference_retyped.jai"; }
						s += tried([&]() { s += `${g} `; g += 1.0; return `${g} `; }); s += tried([&]() { s += `${f.x} `; f.x += 1.0; return `${f.x} `; }); s += tried([&]() { k += 1; return `${k} `; }); s += tried([&]() { deep += 1.0; return `${deep} `; }); s += tried([&]() { u.x += 1.0; return `${u.x} `; }); s += tried([&]() { return use(f, k, g, deep); }); s += "| "; } return s; } }
				Own o; string r = o.go();
)JAI", R"JAI(r)JAI",
			       R"JAI(2.0 4 1.5 4.0 2.0; 1.5 2.5 2.0 3.0 5 5.0 3.0 2.5 3.5 3.0 4.0 6 6.0 | 5.0 7 3.5 6.0 4.0; 3.5 4.5 5.0 6.0 [Cannot assign float to field 'n' of Own (declared int)]7.0 5.0 [Cannot pass float to parameter 'k' of 'use' (declared int&)]| )JAI");
		});

		// a host's property has no slot in the object: named, read and written through its functions
		test("a_hosts_property_answers_the_same", [this]() {
			for (const form& f : forms()) {
				const auto e = made(f);
				dynamic_binder<named_reference_host>(*e, "Host").constructor<>().property("level", &named_reference_host::level).build();
				check_eq(std::string("2.0 2.0 | 3.0 3.0 | 4.0 4.0 | "), printed_output(*e, R"JAI(
					class Holder { Host host; }
					string go(Holder& h) { string s = ""; for (int i = 0; i < 3; ++i) { float& f = h.host.level; f += 1.0; s += `${f} ${h.host.level} | `; } return s; }
					Holder h;
					print(go(h));
				)JAI"), f.name);
			}
		});

		// the property's functions run script code that moves the stack, behind a pass that named a field in the same slot
		test("a_path_leads_to_a_field_and_to_a_hosts_property_by_turns", [this]() {
			std::string first;
			for (const form& f : forms()) {
				named_reference_meter meter;   // declared first: the engine's objects refer to its engine
				const auto e = made(f);
				meter.eng = e.get();
				dynamic_binder<named_reference_meter>(*e, "Meter").property("level", &named_reference_meter::level, &named_reference_meter::set_level).build();
				e->add_global_ref("METER", meter);
				const std::string out = printed_output(*e, R"JAI(
					string note = "";
					class Dial { float level = 10.0; ~Dial() { note += "~ "; } }
					class Holder { var d = 1; }
					int down(int n) { array<int> room = [n]; return n == 0 ? 0 : down(n - 1) + room.size(); }
					void asked(string what) { note += `${what} ${down(40)} `; }
					string go(Holder& h) { string s = ""; for (int i = 0; i < 6; ++i) { if (i % 2 == 0) { h.d = Dial(); } else { h.d = METER; }
						note += `:${i} `; float& f = h.d.level; note += "named "; f += 1.0; float& g = f; g += 1.0; float seen = f; s += `${seen} `; if (i == 2) { continue; } note += "; "; } return s; }
					Holder h;
					print(go(h) + "| " + note);
				)JAI");
				if (first.empty()) { first = out; }
				check_eq(first, out, f.name);
			}
			check_eq(std::string("12.0 7.0 12.0 7.0 12.0 7.0 "), first.substr(0, first.find('|')));
		});

		test("a_debugger_reads_and_writes_the_names", [this]() {
			for (const form& f : forms()) {
				if (f.exit_every || f.miss_every) { continue; }
				const auto e = made(f);
				auto& debugger = e->debugger();
				std::string seen;
				debugger.set_on_stopped([&](const debug::stop_info&) {
					for (const auto& local : debugger.list_locals(0)) {
						if (local.name == "a" || local.name == "b" || local.name == "c") { seen += local.name + "=" + local.value + " "; }
					}
					debugger.set_variable("a", e->make_value(10));
					debugger.set_variable("b", e->make_value(20));
					debugger.set_variable("c", e->make_value(30));
					debugger.resume();
				});
				e->add_function("arm", [&debugger, raw = e.get()]() {
					debugger.set_breakpoints("<script>", {7});
					debugger.set_enabled(true);
					raw->execute("0;");
				});
				const std::string result = printed_output(*e,
					"class Box { int n = 1; }\n"
					"class Own { int k = 2; Box box;\n"
					"  string go(int n) {\n"
					"    int& a = n; int& b = k; int& c = box.n;\n"
					"    arm();\n"
					"    a += 1;\n"
					"    b += 1;\n"
					"    c += 1;\n"
					"    return `${n} ${k} ${box.n}`; } }\n"
					"Own o; print(o.go(5));");
				debugger.set_enabled(false);
				check_eq(std::string("a=6 b=2 c=1 | 10 21 31"), seen + "| " + result, f.name);
			}
		});
	}

private:
	script_folder units;
};

} // namespace jai::foundry::tests

using named_reference_tests = jai::foundry::tests::named_reference_tests;
FOUNDRY_REGISTER(named_reference_tests)
