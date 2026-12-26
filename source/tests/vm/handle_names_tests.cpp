#include "../case_table.hpp"

#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/testing/foundry.hpp>

#include <string>

namespace jai::foundry::tests {

// `N& q = hs[i];` over handles names the object of each in turn; the name is aimed again in place, and ends, dies and is captured as one made anew
class handle_names_tests : public suite {
	static std::string run(const std::string& code, backend_type backend, bool reference) {
		auto e = make_default_engine();
		e->set_backend(backend);
		if (reference) { e->vm_reference_mode(true); }
		return printed_output(*e, code);
	}

public:
	handle_names_tests() : suite("Handle Names") {}

	void forge_tests() override {
		// elements and fields, a derived class, a null and a cleared handle, captures that outlive the array, copies, stores, a slot two names share, coroutines, temporaries
		test("a_name_aimed_again_is_a_name_made_anew", [this]() {
			const std::string code = R"jai(
class N { int v = 1; string tag = "n"; N() {} N(int i) { v = i; } int get() { return v; } ~N() { print(`~${tag}${v}`); } }
class D : N { int w = 5; D(int i) : N(i) { tag = "d"; } override int get() { return v * 10; } }
class H { shared_ptr<N> t = null; shared_ptr<D> d = null; array<shared_ptr<N>> all = []; H(int i) { t = make_shared<N>(i); d = make_shared<D>(i + 1); for (int k = 0; k < 3; ++k) { all.push(make_shared<N>(i * 10 + k)); } }
	int own() { int s = 0; for (int i = 0; i < 4; ++i) { N& a = t; const N& b = t; a.v += 1; s += b.v; N& c = d; s += c.get(); const N& e = all[i % 3]; s += e.v; } return s; } }
int plain(array<shared_ptr<N>>& hs, int n) { int s = 0; for (int i = 0; i < n; ++i) { const N& q = hs[i % hs.size()]; s += q.v; N& w = hs[(i + 1) % hs.size()]; w.v += 1; s += w.get(); } return s; }
int derived(array<shared_ptr<D>>& ds, int n) { int s = 0; for (int i = 0; i < n; ++i) { const N& q = ds[i % ds.size()]; s += q.get(); D& d = ds[i % ds.size()]; s += d.w; auto& a = ds[0]; s += a.w; } return s; }
void gone(array<shared_ptr<N>>& hs) { for (int i = 0; i < 4; ++i) { try { const N& q = hs[i]; print(q.v); if (i == 1) { hs[1] = null; print("set"); print(q.v); } } catch (e) { print(e.message); } } }
void cleared() { array<shared_ptr<N>> hs = [make_shared<N>(1), make_shared<N>(2), make_shared<N>(3)]; try { for (int i = 0; i < 3; ++i) { N& q = hs[i]; print(q.v); if (i == 2) { hs.clear(); print("cleared"); print(q.v); } } } catch (e) { print(e.message); } print("end"); }
void kept() { array<function<int()>> fs = []; { array<shared_ptr<N>> hs = [make_shared<N>(1), make_shared<N>(2), make_shared<N>(3)]; for (int i = 0; i < 3; ++i) { N& q = hs[i]; fs.push([&q]() { return q.v; }); } int s = 0; for (auto& f : fs) { s = s * 10 + f(); } print(s); } for (auto& f : fs) { try { print(f()); } catch (e) { print(e.message); } } }
int fields(array<H>& hs, int n) { int s = 0; for (int i = 0; i < n; ++i) { H& h = hs[i % hs.size()]; N& t = h.t; t.v += 1; const N& u = h.t; s += u.v; const D& d = h.d; s += d.w; N& b = h.d; s += b.get(); const N& e = h.all[i % 3]; s += e.v; if (i == 5) { h.t = make_shared<N>(100); } } return s; }
void copies(array<shared_ptr<N>>& hs) { for (int i = 0; i < 3; ++i) { const N& q = hs[i]; N mine = q; mine.v = 50 + i; mine.tag = "m"; print(q.v, mine.v); shared_ptr<N> h = hs[i]; print(h.v == q.v); } }
void stored(array<shared_ptr<N>>& hs) { for (int i = 0; i < 2; ++i) { N& q = hs[i]; q = N(70 + i); print(hs[i].v); } }
void mixed(array<var>& vs) { for (int i = 0; i < 4; ++i) { try { const N& q = vs[i % vs.size()]; print(q.v); } catch (e) { print(e.message); } } }
void two(array<shared_ptr<N>>& a, array<shared_ptr<D>>& b) { for (int i = 0; i < 6; ++i) { if (i % 2 == 0) { N& q = a[i % 3]; print(q.get()); } else { D& q = b[i % 2]; print(q.get()); } } }
void temp() { for (int i = 0; i < 3; ++i) { const N& q = make_shared<N>(200 + i); print(q.v); } for (int i = 0; i < 3; ++i) { const N& q = [make_shared<N>(300 + i)][0]; print(q.v); } }
coroutine int walk(array<shared_ptr<N>> hs) { for (int i = 0; i < 3; ++i) { N& q = hs[i]; yield q.v; q.v += 1; yield q.v; } }
int unnamed(array<shared_ptr<N>>& hs, map<string, shared_ptr<N>>& ms, int n) { int s = 0; for (int i = 0; i < n; ++i) { const auto& q = hs[i % hs.size()]; s += q.v; auto& w = hs[(i + 1) % hs.size()]; w.v += 1; s += w.get(); const auto& m = ms["a"]; s += m.v; const shared_ptr<N>& p = hs[0]; s += p.v; } return s; }
void main() {
	for (int round = 0; round < 3; ++round) {
		array<shared_ptr<N>> hs = [make_shared<N>(1), make_shared<N>(2), make_shared<D>(3)]; array<shared_ptr<D>> ds = [make_shared<D>(4), make_shared<D>(5)];
		print(plain(hs, 9)); map<string, shared_ptr<N>> named = {"a": hs[0]}; print(unnamed(hs, named, 9)); print(derived(ds, 5)); array<H> os = [H(1), H(2)]; print(fields(os, 9)); H h(7); print(h.own()); copies(hs); two(hs, ds); stored(hs); for (int v : walk(hs)) { print(v); }
		gone(hs); cleared(); kept(); temp(); array<var> vs = [make_shared<N>(8), make_shared<D>(9), 5]; mixed(vs); print("round");
	}
}
main();
)jai";
			const std::string oracle = run(code, backend_type::interpreter, false);
			check_true(oracle.find("ERROR") == std::string::npos && oracle.find("Reference to a destroyed object") != std::string::npos, oracle.substr(0, 3000));
			check_eq(oracle, run(code, backend_type::vm, false));
			check_eq(oracle, run(code, backend_type::vm, true));
		});
	}
};

}

using handle_names_tests = jai::foundry::tests::handle_names_tests;
FOUNDRY_REGISTER(handle_names_tests)
