#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// A field reached through a handle (h->v) or a static (C::o.v, ns::o.v) is a place wherever h.v is one
class place_argument_tests : public suite {
public:
	place_argument_tests() : suite("Place Arguments") {}

	void forge_tests() override {
		struct row { const char* name; const char* program; const char* value; };
		static const std::string declares =
			"class V { int v = 1; int w = 2; string s = \"ab\"; array<int> xs = [1, 2]; math::vec2 p = math::vec2(1.0, 2.0); shared_ptr<V> next; var any = 1; int bumped() { bump(this->v); return v; } }\n"
			"class C { static V o = V(); static shared_ptr<V> h = new V(); static int read() { bump(C::o.v); return C::o.v; } }\n"
			"namespace N { V o; shared_ptr<V> h = new V(); }\n"
			"class U { V a; }\n"
			"void bump(int& x) { x += 1; } void half(float& x) { x = x / 2; } void swap_ints(int& a, int& b) { int t = a; a = b; b = t; } void retype(var& x) { x = \"s\"; }\n"
			"int nine(shared_ptr<V> k) { k->v = 9; return 0; } void late(int& x, int y) { x += 1; }\n"
			"shared_ptr<V> h = new V(); shared_ptr<U> u = new U(); shared_ptr<V> made() { return h; } shared_ptr<U> made_u() { return u; } shared_ptr<V> fresh() { return new V(); }\n"
			"int grown(int& x) { x += 1; return x; } class S { static string t = \"abc\"; private: static string p = \"abc\"; public: static string set() { p[0] = 'z'; S::p[2] = 'y'; return p; } } namespace M { string t = \"abc\"; }\n";
		static const row table[] = {
			{ "through a handle", "bump(h->v); h.v", "2" },
			{ "through a static object", "bump(C::o.v); C::o.v", "2" },
			{ "through a static handle", "bump(C::h->v); C::h.v", "2" },
			{ "through a namespace's object", "bump(N::o.v); N::o.v", "2" },
			{ "through a namespace's handle", "bump(N::h->v); N::h.v", "2" },
			{ "a field of a field", "bump(u->a.v); u.a.v", "2" },
			{ "through this", "h->bumped()", "2" },
			{ "inside the class", "C::read()", "2" },
			{ "an element of a field", "bump(h->xs[1]); h.xs[1]", "3" },
			{ "an element at a computed index", "int i = 0; bump(h->xs[i + 1]); bump(C::o.xs[i + 1]); h.xs[1] * 10 + C::o.xs[1]", "33" },
			{ "a field of an element", "array<shared_ptr<V>> a = [h]; int i = 0; bump(a[0]->v); bump(a[i]->v); bump(a[i + 0]->v); h.v", "4" },
			{ "a vector's component", "half(h->p.x); half(C::o.p.y); half(u->a.p.x); h.p.x + C::o.p.y + u.a.p.x", "2.0" },
			{ "two fields at once", "swap_ints(h->v, C::o.w); h.v * 10 + C::o.w", "21" },
			{ "in a loop", "for (int i = 0; i < 500; ++i) { bump(h->v); bump(C::o.v); bump(N::h->v); } h.v + C::o.v + N::h.v", "1503" },
			{ "in a function's loop", "int go(shared_ptr<V> k) { int t = 0; for (int i = 0; i < 500; ++i) { bump(k->v); bump(C::o.v); t += k->v + C::o.v; } return t; } go(h)", "251500" },
			{ "through a parameter that is a function", "void run(function<void(int&)> f) { f(h->v); f(C::o.v); } run(bump); h.v * 10 + C::o.v", "22" },
			{ "through a method, a constructor and a lambda", "class T { T(int& x) { x += 1; } void m(int& x) { x += 1; } } auto l = [](int& x) { x += 1; }; T t(h->v); t.m(h->v); l(h->v); h.v", "4" },
			{ "taken before a later argument runs", "late(h->v, nine(h)); late(C::o.v, 1); h.v * 10 + C::o.v", "102" },
			{ "a conditional", "bool c = false; bump(c ? h->v : C::o.v); (c ? N::o.v : h->v) = 7; h.v * 10 + C::o.v", "72" },
			{ "a reference declaration", "int& r = h->v; int& q = C::o.v; auto& n = N::o.v; r = 5; q = 6; n += 7; h.v * 100 + C::o.v * 10 + N::o.v", "568" },
			{ "a const reference declaration", "const int& r = h->v; const auto& q = C::o.v; h->v = 5; C::o.v = 6; r * 10 + q", "56" },
			{ "a reference return", "int& place(shared_ptr<V> k) { return k->v; } int& kept() { return C::o.v; } place(h) = 5; kept() = 6; h.v * 10 + C::o.v", "56" },
			{ "cast<T&>", "cast<int&>(h->v) = 5; cast<int&>(C::o.v) = 6; h.v * 10 + C::o.v", "56" },
			{ "a character of a field", "h->s[0] = 'z'; C::o.s[1] = 'y'; h.s + C::o.s", "zbay" },
			{ "a character of a static and of a namespace's variable", "S::t[0] = 'z'; M::t[2] = \"yy\"; string was = S::t; S::t[1] = 'x'; was + S::t + M::t + S::set()", "zbczxcabyyzby" },
			{ "a character of a static in a function's loop", "string go() { for (int i = 0; i < 3; ++i) { S::t[i] = 'z'; M::t[2 - i] = 'y'; } return S::t + M::t; } go()", "zzzyyy" },
			{ "through a call's handle", "bump(made()->v); bump(made().v); bump(made_u()->a.v); half(made_u()->a.p.x); retype(made()->any); string(h.v) + string(h.any) + string(u.a.v) + string(u.a.p.x)", "3s20.5" },
			{ "through a call's handle in a function's loop", "int go() { int t = 0; for (int i = 0; i < 500; ++i) { bump(made()->v); t += grown(fresh()->v); } return t; } go() + h.v", "1501" },
			{ "an object only the call's handle holds", "int twice(int x) { return x * 2; } int seen(const int& x) { return x; } grown(fresh()->v) * 1000 + grown((new V())->v) * 100 + twice(fresh()->v) * 10 + seen(fresh()->w)", "2222" },
			{ "a call's handle lives for the call", "int last(int& x) { h = null; x += 1; return x; } int holders(int& x) { return h.use_count(); } holders(made()->v) * 10 + last(made()->v)", "22" },
			{ "a call's handle dies after the call", "string log = \"\"; class D { int v = 1; ~D() { log += \"~\"; } } shared_ptr<D> made_d() { return new D(); } void touch(int& x) { x += 1; log += \"t\"; } touch(made_d()->v); log += \"s\"; log", "t~s" },
			{ "through a call's handle, taken before a later argument runs", "int two(int a, int b) { return a * 10 + b; } int first = two(made()->v, nine(h)); late(made()->v, nine(h)); first * 100 + h.v", "1010" },
			{ "a reference declared through a call's handle", "int& r = made()->v; const int& c = made()->v; auto& a = made_u()->a; r = 5; a.v = 6; r + c + h.v + u.a.v + h.use_count()", "22" },
			{ "a reference returned and cast through a call's handle", "int& place() { return made()->v; } place() = 5; cast<int&>(made()->w) = 6; h.v * 10 + h.w", "56" },
			{ "a component stored", "h->p.x = 5.0; C::o.p.y += 1.0; h.p.x + C::o.p.y", "8.0" },
			{ "a handle's reset", "h->next = new V(); C::o.next = new V(); h->next.reset(); C::o.next.reset(); string(h.next == null) + string(C::o.next == null)", "truetrue" },
			{ "a string's mutator", "h->s.to_upper(); C::o.s.to_upper(); h.s + C::o.s", "ABAB" },
			{ "a var field that changes its kind", "h->any = 1; retype(h->any); C::o.any = 1; retype(C::o.any); string(h->any) + string(C::o.any)", "ss" },
			{ "a function a var holds", "var f = bump; f(h->v); f(C::o.v); h.v * 10 + C::o.v", "22" },
		};
		for (const row& r : table) {
			test(r.name, [this, r]() {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				check_eq(std::string(r.value), e->execute(declares + r.program).to_string(), r.program);
			});
		}
		struct refusal { const char* name; const char* program; const char* text; };
		static const refusal refused[] = {
			{ "a const object through ->", "const V k; bump(k->v);", "'bump' writes through parameter 'x' (line 5); 'k' is const" },
			{ "a const static", "class K { static const V o = V(); } bump(K::o.v);", "'bump' writes through parameter 'x' (line 5); 'K::o' is const" },
			{ "a const namespace member", "namespace M { const V o; } bump(M::o.v);", "'bump' writes through parameter 'x' (line 5); 'M::o' is const" },
			{ "a private static", "class K { private: static V o = V(); } bump(K::o.v);", "Cannot access private member 'o' of class 'K'" },
			{ "a null handle", "shared_ptr<V> k; bump(k->v);", "Cannot access 'v' on null ('k' is null)" },
			{ "a reference to a field of an object only the call's handle holds", "int& r = fresh()->v;", "Cannot take reference of non-lvalue expression" },
			{ "?. names no place", "bump(h?.v);", "Cannot pass non-lvalue to reference parameter 'x' of 'bump'" },
		};
		for (const refusal& r : refused) {
			test(std::string("refused: ") + r.name, [this, r]() {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				std::string said;
				try { e->execute(declares + r.program); } catch (const std::exception& raised) { said = raised.what(); }
				check(said.find(r.text) != std::string::npos, said);
			});
		}
		writes_through_receivers();
		test("a dead object's field", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(*e);
			check_eq(std::string("Reference to a destroyed object"),
			         e->execute(declares + "shared_ptr<V> k = new V(); int& r = k->v; k = null; string said; try { r = 2; } catch (e) { said = string(e); } said").to_string());
		});
	}

private:
	// A string's mutator, a handle's reset() and a store into a character write the member where it stands, however its object was reached
	void writes_through_receivers() {
		static const std::string declares =
			"class P { int w = 0; P(int a) : w(a) {} } class Q { string s2 = \"cd\"; } class R { int got = 0; void reset(int a) { got = a; } }\n"
			"class M { string s = \"ab\"; Q a; var any = \"z\"; shared_ptr<P> h = make_shared<P>(1); utf8_string u = utf8_string(\"ab\"); R r; shared_ptr<R> o = make_shared<R>(); weak_ptr<P> k; M& self() { return this; } }\n"
			"class N { M m; array<M> all = [M(), M()]; M& ref() { return m; } M& operator[](int at) { return all[at]; } } class I { int at = 1; } namespace G { array<M> gs; }\n"
			"class A { M m; M _get_made() { return m; } string _get_name() { return m.s; } } class S { string t = \"ab\"; void _set_t(string x) { t = \"<\" + x + \">\"; } }\n"
			"array<M> ms; array<N> ns; array<shared_ptr<M>> hs; array<var> vs; map<string, M> mm; N n; M m1; I ix; array<int> idx = [1]; string key = \"b\"; int i = 0; array<A> as; array<S> ss;\n"
			"shared_ptr<P> other = make_shared<P>(7); shared_ptr<P> kept = make_shared<P>(4); array<shared_ptr<P>> ps;\n"
			"void fresh() { ms = [M(), M()]; ns = [N(), N()]; hs = [make_shared<M>(), make_shared<M>()]; vs = [M(), M()]; mm = {\"b\": M(), \"b1\": M()}; n = N(); m1 = M(); G::gs = [M(), M()]; as = [A(), A()]; ss = [S(), S()]; ps = [make_shared<P>(1), make_shared<P>(2)]; }\n"
			"int zero() { return 0; } int one() { return 1; } string word() { return \"w\"; } shared_ptr<P> made(int w) { return make_shared<P>(w); }\n"
			"M& this_one(M& m) { return m; } shared_ptr<M> second() { return hs[1]; } M first() { return ms[0]; } shared_ptr<P>& place() { return ps[1]; } shared_ptr<P> popped() { ms.pop(); return other; } string cut() { ms.pop(); return \"w\"; }\n"
			"string seen(M& m) { return m.s + \",\" + m.a.s2 + \",\" + string(m.any) + \",\" + (m.h == null ? \"-\" : string(m.h.w)) + \",\" + string(m.u) + \",\" + string(m.r.got) + string(m.o.got) + (m.k == null || m.k.expired() ? \"\" : \"k\"); }\n";
		struct chain { const char* spelled; const char* storage; };
		static const chain chains[] = {
			{ "ms[1]", "ms[1]" }, { "ms[i + 1]", "ms[1]" }, { "ms[one()]", "ms[1]" }, { "ms[idx[0]]", "ms[1]" }, { "ms[ix.at]", "ms[1]" }, { "mm[key + '1']", "mm[\"b1\"]" },
			{ "n.all[i + 1]", "n.all[1]" }, { "ns[i + 1].m", "ns[1].m" }, { "ns[i + 1].all[i + 1]", "ns[1].all[1]" }, { "n[i + 1]", "n.all[1]" }, { "hs[i + 1]", "hs[1]" }, { "vs[i + 1]", "vs[1]" },
			{ "G::gs[i + 1]", "G::gs[1]" }, { "n.ref()", "n.m" }, { "ms[i + 1].self()", "ms[1]" }, { "this_one(ms[1])", "ms[1]" }, { "second()", "hs[1]" }, { "ms.back()", "ms[1]" }, { "mm.get(\"b1\")", "mm[\"b1\"]" },
			{ "(ms[i + 1])", "ms[1]" }, { "(i == 0 ? ms[1] : ms[0])", "ms[1]" }, { "(i == 0 ? m1 : ms[0])", "m1" }, { "(i == 0 ? n.m : m1)", "n.m" },
		};
		struct write { const char* spelled; const char* leaves; };
		static const write writes[] = {
			{ ".s.append(\"x\")", "abx,cd,z,1,ab,00" }, { ".s.append(word())", "abw,cd,z,1,ab,00" }, { ".s.to_upper()", "AB,cd,z,1,ab,00" }, { ".s.insert(0, \"x\")", "xab,cd,z,1,ab,00" },
			{ ".a.s2.append(\"x\")", "ab,cdx,z,1,ab,00" }, { ".any.append(\"x\")", "ab,cd,zx,1,ab,00" }, { ".u.append(\"x\")", "ab,cd,z,1,abx,00" },
			{ ".s[0] = 'Q'", "Qb,cd,z,1,ab,00" }, { ".s[i] = 'Q'", "Qb,cd,z,1,ab,00" }, { ".s[zero()] = 'Q'", "Qb,cd,z,1,ab,00" }, { ".s[i + 1] += \"zz\"", "abzz,cd,z,1,ab,00" }, { ".a.s2[0] = 'Q'", "ab,Qd,z,1,ab,00" }, { ".any[0] = 'Q'", "ab,cd,Q,1,ab,00" },
			{ ".h.reset()", "ab,cd,z,-,ab,00" }, { ".h.reset(other)", "ab,cd,z,7,ab,00" }, { ".h.reset(made(8))", "ab,cd,z,8,ab,00" }, { ".h.reset(make_shared<P>(8))", "ab,cd,z,8,ab,00" },
			{ ".r.reset(5)", "ab,cd,z,1,ab,50" }, { ".r.reset(one())", "ab,cd,z,1,ab,10" }, { ".o.reset(5)", "ab,cd,z,1,ab,05" }, { ".o.reset(one())", "ab,cd,z,1,ab,01" },
			{ ".k = kept", "ab,cd,z,1,ab,00k" }, { ".k.reset()", "ab,cd,z,1,ab,00" },
		};
		for (const chain& c : chains) {
			test(std::string("a write into a part of ") + c.spelled, [this, c]() {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				e->execute(declares);
				int at = 0;
				for (const write& w : writes) {
					const std::string setup = std::string("fresh(); ") + (std::string(w.spelled) == ".k.reset()" ? std::string(c.storage) + ".k = kept; " : std::string()), body = setup + c.spelled + w.spelled + "; ";
					const std::string read = std::string("seen(") + c.storage + ")", name = "f" + std::to_string(at++);
					check_eq(std::string(w.leaves), e->execute(body + read).to_string(), body);
					check_eq(std::string(w.leaves), e->execute("string " + name + "() { " + body + "return " + read + "; } " + name + "()").to_string(), "in a function: " + body);
				}
			});
		}
		// $: the object whose part a T& takes
		static const write takes[] = {
			{ "add($.s);", "abx,cd,z,1,ab,00" }, { "add($.a.s2);", "ab,cdx,z,1,ab,00" }, { "grow($.a);", "ab,cdx,z,1,ab,00" }, { "inc($.r.got);", "ab,cd,z,1,ab,50" }, { "inc($.h.w);", "ab,cd,z,6,ab,00" },
			{ "repoint($.h);", "ab,cd,z,7,ab,00" }, { "retype($.any);", "ab,cd,x,1,ab,00" }, { "auto f = [](string& t) { t += \"x\"; }; f($.s);", "abx,cd,z,1,ab,00" }, { "if (val($.s) == \"ab?\") { add($.s); }", "abx,cd,z,1,ab,00" },
			{ "string& r = $.s; r += \"x\";", "abx,cd,z,1,ab,00" }, { "string& r = $.a.s2; r += \"x\";", "ab,cdx,z,1,ab,00" }, { "auto& r = $.a; r.s2 += \"x\";", "ab,cdx,z,1,ab,00" }, { "int& r = $.r.got; r += 5;", "ab,cd,z,1,ab,50" }, { "var& r = $.any; r = \"x\";", "ab,cd,x,1,ab,00" },
			{ "cast<string&>($.s) = \"x\";", "x,cd,z,1,ab,00" }, { "cast<int&>($.r.got) = 5;", "ab,cd,z,1,ab,50" }, { "string& part() { return $.s; } part() += \"x\";", "abx,cd,z,1,ab,00" }, { "int& part() { return $.r.got; } part() = 5;", "ab,cd,z,1,ab,50" },
		};
		for (const chain& c : chains) {
			test(std::string("a T& to a part of ") + c.spelled, [this, c]() {
				for (const write& t : takes) {
					std::string body = t.spelled;
					for (size_t at = body.find('$'); at != std::string::npos; at = body.find('$', at)) { body.replace(at, 1, c.spelled); }
					auto e = make_engine();
					jai::stdlib::register_all(*e);
					e->execute(declares + "void add(string& t) { t += \"x\"; } void inc(int& k) { k += 5; } void repoint(shared_ptr<P>& p) { p = other; } void grow(Q& q) { q.s2 += \"x\"; } void retype(var& v) { v = \"x\"; } string val(string t) { t += \"?\"; return t; }");
					const std::string read = std::string("seen(") + c.storage + ")";
					check_eq(std::string(t.leaves), e->execute("fresh(); " + body + " " + read).to_string(), body);
					if (body.find("part()") != std::string::npos) { continue; }
					check_eq(std::string(t.leaves), e->execute("string within() { fresh(); " + body + " return " + read + "; } within()").to_string(), "in a function: " + body);
				}
			});
		}
		struct row { const char* name; const char* program; const char* value; };
		static const row table[] = {
			{ "a call's value is a temporary", "first().s.append(\"x\"); first().h.reset(); seen(ms[0])", "ab,cd,z,1,ab,00" },
			{ "a getter's value is a temporary", "as[i + 1].made.s.append(\"x\"); as[i + 1].name.append(\"x\"); as[i + 1].made.h.reset(); seen(as[1].m)", "ab,cd,z,1,ab,00" },
			{ "a copy keeps its own", "string into(array<M> all, M one) { all[i + 1].s.append(\"x\"); all[i + 1].h.reset(); one.self().s.append(\"y\"); one.self().h.reset(other); return seen(all[1]) + seen(one); } "
			                         "array<M> c = ms; c[i + 1].s.append(\"z\"); c[i + 1].h.reset(); into(ms, ms[0]) + seen(c[1]) + seen(ms[0]) + seen(ms[1])",
			  "abx,cd,z,-,ab,00aby,cd,z,7,ab,00abz,cd,z,-,ab,00ab,cd,z,1,ab,00ab,cd,z,1,ab,00" },
			{ "a setter is no part's", "ss[i + 1].t.append(\"x\"); ss[i + 1].t[0] = 'Q'; ss[1].t", "Qbx" },
			{ "a reset of the place a T& names", "place().reset(made(8)); string was = string(ps[1].w); place().reset(other); was + string(ps[1].w)", "87" },
			{ "a reset of a conditional element", "(i == 0 ? ps[1] : ps[0]).reset(made(8)); string was = string(ps[1].w); (i == 1 ? ps[1] : ps[0]).reset(); was + string(ps[0] == null)", "8true" },
			{ "a string a conditional picks", "string picked() { string a = \"ab\"; string b = \"cd\"; (i == 0 ? a : b).append(\"x\"); (i == 1 ? a : b).append(word()); (i == 0 ? m1.s : ms[i + 1].s).to_upper(); (i == 1 ? m1.s : ms[i + 1].s).append(\"x\"); "
			                                "(i == 1 ? a : i == 2 ? a : b).append(\"!\"); return a + b + m1.s + ms[1].s; } picked()",
			  "abxcdw!ABabx" },
			{ "a handle a conditional picks", "string picked() { shared_ptr<P> a = made(1); shared_ptr<P> b = made(2); (i == 0 ? a : b).reset(other); string was = string(a.w); (i == 0 ? a : b).reset(made(8)); was += string(a.w); "
			                                "(i == 1 ? m1.h : ms[i + 1].h).reset(); (i == 0 ? m1.h : ms[0].h).reset(b); return was + string(b.w) + string(ms[1].h == null) + string(m1.h.w); } picked()",
			  "782true2" },
			{ "a conditional of values", "string a = \"ab\"; (i == 0 ? a : \"cd\").append(\"x\"); (i == 0 ? a : word()).to_upper(); a", "ab" },
			{ "a conditional of a variable and a T& call",
			  "string t = \"b\"; string& tref() { return t; } int m = 2; int& mref() { return m; } array<int> ys; array<int>& yref() { return ys; } class U { string s = \"c\"; string& text() { return s; } } U u; "
			  "void add(string& x) { x += \"r\"; } void up(int& x) { x += 10; } "
			  "string picked() { string s = \"a\"; int n = 1; array<int> xs; for (int k = 0; k < 2; ++k) { (k == 0 ? s : tref()).append(\"x\"); (k == 0 ? tref() : s).append(\"y\"); add(k == 0 ? s : tref()); up(k == 0 ? n : mref()); "
			  "(k == 0 ? xs : yref()).push(k); string& r = k == 0 ? s : tref(); r += \"z\"; (k == 0 ? s : u.text()).append(\"m\"); (k == 1 ? s : k == 0 ? tref() : s).append(\"!\"); } "
			  "return s + \" \" + t + \" \" + u.s + \" \" + to_string(n) + \" \" + to_string(m) + \" \" + to_string(xs) + to_string(ys); } picked()",
			  "axrzmy! by!xrz cm 11 12 [0][1]" },
			{ "a T& to a part of this, or of what a T& result names", "void add(string& t) { t += \"x\"; } class T { string s = \"ab\"; T& self() { return this; } void put(T& o, bool mine) { add((mine ? this : o).s); } } T a; T b; a.put(b, true); a.put(b, false); a.put(b, false); "
			                                                        "add((i == 0 ? a : b.self()).s); add((i == 1 ? a : b.self()).s); string& r = (i == 0 ? a.self() : b).s; r += \"y\"; a.s + b.s",
			  "abxxyabxxx" },
			{ "a T& to a component of a conditional", "math::vec2 u = math::vec2(1.0, 2.0); array<math::vec2> us = [u]; void half(float& x) { x = x / 2; } half((i == 0 ? u : us[0]).x); half((i == 1 ? u : us[0]).y); float& r = (i == 0 ? u : us[0]).y; r = 8.0; "
			                                          "to_string(u) + to_string(us[0])",
			  "(0.5, 8.0)(1.0, 1.0)" },
			{ "a value of a part of a conditional", "int two(int a, int b) { return a * 10 + b; } int raise() { m1.r.got += 1; return m1.r.got; } string t = (i == 0 ? m1 : ms[0]).s; t += \"x\"; two((i == 0 ? m1 : ms[0]).r.got, raise()) + two((i == 0 ? hs[0] : hs[1]).r.got, raise()) * 100", "201" },
			{ "an object the arguments remove", "string said; void take(string& to) { try { ms[i + 1].h.reset(popped()); } catch (e) { to += string(e) + \";\"; } fresh(); try { this_one(ms[1]).h.reset(popped()); } catch (e) { to += string(e) + \";\"; } "
			                                  "fresh(); try { this_one(ms[1]).s.append(cut()); } catch (e) { to += string(e); } } take(said); said",
			  "Reference to a removed array element;Reference to a removed array element;Reference to a removed array element" },
			{ "a character of a getter's value", "string said; try { as[i + 1].name[0] = 'Q'; } catch (e) { said = string(e); } said", "Cannot assign to rvalue expression: store the value in a variable first" },
		};
		for (const row& r : table) {
			test(r.name, [this, r]() {
				auto e = make_engine();
				jai::stdlib::register_all(*e);
				check_eq(std::string(r.value), e->execute(declares + "fresh(); " + r.program).to_string(), r.program);
			});
		}
	}
};

} // namespace jai::foundry::tests

using place_argument_tests = jai::foundry::tests::place_argument_tests;
FOUNDRY_REGISTER(place_argument_tests)
