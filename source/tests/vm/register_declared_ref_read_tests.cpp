// Field and container reads through declared and undeclared references in register form (reg_op::r_field_get_ic,
// reg_op::r_field_path, reg_op::r_field_path_set, reg_op::r_deref_index_s, reg_op::r_deref_v, reg_op::r_arr_get_*):
// parameters, locals, fields, map entries, inline/boxed/hetero array elements, derived references with shadowing fields,
// shared_ptr<T>&, getters, untyped/class-value fields, mutations (growth, insert, remove, overwrite, destroyed owner),
// class reload, and nested container references (d_ref_hand / j_nested_ref shapes).
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <functional>
#include <string>

namespace jai::foundry::tests {

class register_declared_ref_read_tests : public suite {
public:
	register_declared_ref_read_tests() : suite("Register Declared Reference Reads") {}

	void forge_tests() override {
		// Parameter, local, field, map entry, inline element, boxed element (class with destructor), hetero array<var>
		// element, shared_ptr<T>&, object view, and multi-link FIELD_PATH reads/writes; untyped (var) and class-value fields.
		test("all_reference_shapes_and_untyped_or_class_value_fields", [this]() {
			check_all(R"JAI(
				class Inner { public: int k = 0; Inner() {} Inner(int v) { k = v; } }
				class Item {
				public:
					int x = 0;
					var any = 0;
					Inner inner = Inner(0);
					Item() {}
					Item(int a, var b, int c) { x = a; any = b; inner = Inner(c); }
				}
				int dtors = 0;
				class Boxed {
				public:
					int x = 0;
					var any = 0;
					Inner inner = Inner(0);
					Boxed() {}
					Boxed(int a, var b, int c) { x = a; any = b; inner = Inner(c); }
					~Boxed() { dtors += 1; }
				}
				class Holder { public: Item slot = Item(7, 3, 11); }

				int by_param(Item& e, int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						s += e.x + e.inner.k;
						var v = e.any;
						if (v != "skip") { s += v; }
					}
					return s;
				}
				int by_local(int n) {
					Item it = Item(5, 9, 4);
					Item& e = it;
					int s = 0;
					for (int i = 0; i < n; ++i) {
						Inner c = e.inner;
						s += e.x + c.k + e.any;
					}
					return s;
				}
				int by_inline(array<Item>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Item& e = xs[i];
						Inner c = e.inner;
						s += e.x + c.k + e.any;
					}
					return s;
				}
				int by_boxed(array<Boxed>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Boxed& e = xs[i];
						Inner c = e.inner;
						s += e.x + c.k + e.any;
					}
					return s;
				}
				int by_hetero(array<var>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Item& e = xs[i];
						Inner c = e.inner;
						s += e.x + c.k;
						var v = e.any;
						if (v != "skip") { s += v; }
					}
					return s;
				}
				int by_map(map<int, Item>& ms, int n) {
					int s = 0;
					for (int i = 0; i < n; ++i) {
						Item& e = ms[i];
						s += e.x + e.inner.k + e.any;
					}
					return s;
				}
				int by_field(Holder& h, int n) {
					Item& e = h.slot;
					int s = 0;
					for (int i = 0; i < n; ++i) { s += e.x + e.inner.k + e.any; }
					return s;
				}
				int by_handle(array<shared_ptr<Item>>& hs) {
					int s = 0;
					for (int i = 0; i < hs.size(); ++i) {
						shared_ptr<Item>& p = hs[i];
						Item& v = p;
						s += p.x + v.inner.k + p.any;
					}
					return s;
				}
				int by_path(array<Item>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Item& e = xs[i];
						e.inner.k += 1;
						s += e.inner.k;
					}
					return s;
				}

				string run() {
					array<Item> inl = [Item(1, 2, 3), Item(4, 5, 6), Item(7, 8, 9), Item(10, 11, 12)];
					array<var> het = [Item(2, 3, 4), Item(5, "skip", 6), Item(8, 9, 10)];
					map<int, Item> ms = {};
					for (int i = 0; i < 4; ++i) { ms[i] = Item(i + 1, i + 2, i + 3); }
					array<shared_ptr<Item>> hs = [make_shared<Item>(3, 4, 5), make_shared<Item>(6, 7, 8)];
					Holder h = Holder();
					Item p0 = Item(2, 3, 4);
					int r = 0;
					{
						array<Boxed> box = [Boxed(1, 2, 3), Boxed(4, 5, 6), Boxed(7, 8, 9)];
						for (int k = 0; k < 4; ++k) {
							r += by_param(p0, 3) + by_local(3) + by_inline(inl) + by_boxed(box) + by_hetero(het)
							   + by_map(ms, 4) + by_field(h, 3) + by_handle(hs) + by_path(inl);
						}
					}
					return to_string(r) + ":" + to_string(dtors > 0);
				}
				run();
			)JAI");
		});

		// Derived classes through Base& (inline, boxed, hetero, shared_ptr<Base>&), polymorphic IC rows,
		// a shadowing field at a different slot offset in a derived class, and a derived class getter _get_x().
		test("derived_references_shadowing_fields_and_getters", [this]() {
			check_all(R"JAI(
				int getter_hits = 0;
				class Base {
				public:
					int x = 10;
					Base() {}
					Base(int a) { x = a; }
				}
				class Shadow : Base {
				public:
					int pad = 99;
					int x = 200;
					Shadow() {}
					Shadow(int a) { pad = a * 2; x = a; }
				}
				class Computed : Base {
				public:
					int base_val = 7;
					Computed() {}
					Computed(int a) { base_val = a; }
					int _get_x() { getter_hits += 1; return base_val * 3 + 1; }
				}
				class BoxedDer : Base {
				public:
					int pad = 5;
					int x = 50;
					BoxedDer() {}
					BoxedDer(int a) { x = a; }
					~BoxedDer() {}
				}

				int sum_base_het(array<var>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Base& e = xs[i];
						s += e.x;
					}
					return s;
				}
				int sum_derived_inline(array<Shadow>& ds) {
					int s = 0;
					for (int i = 0; i < ds.size(); ++i) {
						Base& e = ds[i];
						s += e.x;
					}
					return s;
				}
				int sum_derived_boxed(array<BoxedDer>& ds) {
					int s = 0;
					for (int i = 0; i < ds.size(); ++i) {
						Base& e = ds[i];
						s += e.x;
					}
					return s;
				}
				int sum_base_handles(array<shared_ptr<Base>>& hs) {
					int s = 0;
					for (int i = 0; i < hs.size(); ++i) {
						shared_ptr<Base>& p = hs[i];
						s += p.x;
					}
					return s;
				}
				int read_getter_inline(array<Computed>& cs) {
					int s = 0;
					for (int i = 0; i < cs.size(); ++i) {
						Computed& e = cs[i];
						s += e.x;
					}
					return s;
				}

				string run() {
					array<var> het = [Base(1), Shadow(20), Computed(4), Base(2), Shadow(30), Computed(5)];
					array<Shadow> sh = [Shadow(11), Shadow(22), Shadow(33)];
					array<BoxedDer> bd = [BoxedDer(40), BoxedDer(50)];
					array<shared_ptr<Base>> hs = [make_shared<Base>(3), make_shared<Shadow>(40), make_shared<Computed>(6)];
					array<Computed> cs = [Computed(2), Computed(3), Computed(4)];
					int total = 0;
					for (int k = 0; k < 4; ++k) {
						total += sum_base_het(het) + sum_derived_inline(sh) + sum_derived_boxed(bd)
						       + sum_base_handles(hs) + read_getter_inline(cs);
					}
					return to_string(total) + ":" + to_string(getter_hits);
				}
				run();
			)JAI");
		});

		// Mutations between binding `T& e = ...` and reading `e.x`:
		// push growth (reallocation), insert above/at/below, remove, clear, pop, wrong-type overwrite in array<var>,
		// erased map key, destroyed owner object behind field ref and object_view.
		test("mutations_and_error_parity_between_binding_and_read", [this]() {
			check_all(R"JAI(
				class Node {
				public:
					int x = 0;
					Node() {}
					Node(int a) { x = a; }
				}
				class BoxNode {
				public:
					int x = 0;
					BoxNode() {}
					BoxNode(int a) { x = a; }
					~BoxNode() {}
				}
				class Other { public: int x = 777; }
				class Owner { public: Node n = Node(42); }

				int grow_inline() {
					array<Node> xs = [Node(10), Node(20), Node(30)];
					int s = 0;
					for (int i = 0; i < 3; ++i) {
						Node& e = xs[i];
						for (int k = 0; k < 40; ++k) { xs.push(Node(k)); }
						s += e.x;
					}
					return s;
				}
				int grow_boxed() {
					array<BoxNode> xs = [BoxNode(10), BoxNode(20), BoxNode(30)];
					int s = 0;
					for (int i = 0; i < 3; ++i) {
						BoxNode& e = xs[i];
						for (int k = 0; k < 40; ++k) { xs.push(BoxNode(k)); }
						s += e.x;
					}
					return s;
				}
				int grow_hetero() {
					array<var> xs = [Node(10), Node(20), Node(30)];
					int s = 0;
					for (int i = 0; i < 3; ++i) {
						Node& e = xs[i];
						for (int k = 0; k < 40; ++k) { xs.push(Node(k)); }
						s += e.x;
					}
					return s;
				}
				string edits_and_errors() {
					string out = "";
					array<Node> xs = [Node(1), Node(2), Node(3), Node(4)];
					{
						Node& e = xs[1];
						xs.insert(3, Node(99));   // above index: holds
						out += to_string(e.x) + ",";
					}
					{
						Node& e = xs[2];
						xs.insert(1, Node(88));   // below index: moves element
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						Node& e = xs[2];
						xs.remove(2);             // removed
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						Node& e = xs[0];
						xs.clear();
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						array<var> hv = [Node(5), Node(6)];
						Node& e = hv[0];
						hv[0] = 123;
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						array<var> hv = [Node(5), Node(6)];
						Node& e = hv[0];
						hv[0] = Other();
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						map<int, Node> m = {};
						m[1] = Node(11);
						Node& e = m[1];
						m.erase(1);
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						shared_ptr<Owner> sp = make_shared<Owner>();
						Node& e = sp.n;
						sp = null;
						try { out += to_string(e.x) + ","; } catch (err) { out += "[" + err + "],"; }
					}
					{
						shared_ptr<Node> sp = make_shared<Node>(17);
						Node& e = sp;
						sp = null;
						try { out += to_string(e.x); } catch (err) { out += "[" + err + "]"; }
					}
					return out;
				}
				string run() {
					return to_string(grow_inline()) + "/" + to_string(grow_boxed()) + "/" + to_string(grow_hetero()) + "/" + edits_and_errors();
				}
				run();
			)JAI");
		});

		// Hot reload mid-loop shifting field slots and introducing a getter behind a declared element reference.
		test("class_reload_under_declared_element_reference", [this]() {
			const auto setup = [](engine& eng) {
				engine* raw = &eng;
				eng.add_function("reload_shift", [raw]() {
					raw->execute("class Rec { public: int z = 9; int y = 2; int x = 1; Rec() {} Rec(int a) { x = a; } }");
				});
				eng.add_function("reload_getter", [raw]() {
					raw->execute("class Rec { public: int z = 9; int y = 2; int x_val = 1; Rec() {} Rec(int a) { x_val = a; } int _get_x() { return x_val + 100; } }");
				});
			};
			check_all(R"JAI(
				class Rec { public: int x = 1; int y = 2; Rec() {} Rec(int a) { x = a; } }
				int walk_reload(array<Rec>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Rec& e = xs[i];
						if (i == 2) { reload_shift(); }
						s += e.x;
					}
					return s;
				}
				int walk_getter(array<Rec>& xs) {
					int s = 0;
					for (int i = 0; i < xs.size(); ++i) {
						Rec& e = xs[i];
						if (i == 1) { reload_getter(); }
						s += e.x;
					}
					return s;
				}
				string run() {
					array<Rec> xs = [Rec(10), Rec(20), Rec(30), Rec(40), Rec(50)];
					int a = walk_reload(xs);
					array<Rec> ys = [Rec(1), Rec(2), Rec(3)];
					int b = walk_getter(ys);
					return to_string(a) + ":" + to_string(b);
				}
				run();
			)JAI", setup);
		});

		// Declared nested container and scalar/enum element references (d_ref_hand / j_nested_ref shapes),
		// plus untyped container element checking and wrong-type overwrite errors.
		test("declared_container_and_scalar_element_references", [this]() {
			check_all(R"JAI(
				enum Hue { red = 1, green = 2, blue = 3 }
				int nested_declared(array<array<int>>& rows) {
					int s = 0;
					for (int i = 0; i < rows.size(); ++i) {
						array<int>& t = rows[i];
						for (int j = 0; j < t.size(); ++j) {
							s += t[j];
							t[j] += 1;
						}
					}
					return s;
				}
				int nested_indexed(array<array<int>>& remaps, array<int>& level, array<int>& pix) {
					int s = 0;
					for (int k = 0; k < level.size(); ++k) {
						array<int>& table = remaps[level[k]];
						s += table[pix[k]] & 7;
					}
					return s;
				}
				string scalar_and_errors() {
					array<int> ns = [3, 4, 5];
					array<float> fs = [1.5, 2.5];
					array<string> ss = ["hi", "ok"];
					array<Hue> hs = [Hue::red, Hue::blue];
					int ni = 0;
					for (int i = 0; i < ns.size(); ++i) { int& x = ns[i]; ni += x; }
					float nf = 0.0;
					for (int i = 0; i < fs.size(); ++i) { float& f = fs[i]; nf += f; }
					string st = "";
					for (int i = 0; i < ss.size(); ++i) { string& w = ss[i]; st += w; }
					int hc = 0;
					for (int i = 0; i < hs.size(); ++i) { Hue& h = hs[i]; if (h == Hue::blue) { hc += 1; } }

					string errs = "";
					// array<int>& over untyped array held in var must still enforce element types on access
					var untyped = [1, "bad", 3];
					array<int>& typed_view = untyped;
					errs += to_string(typed_view[0]) + ",";
					try { errs += to_string(typed_view[1]) + ","; } catch (e) { errs += "[" + e + "],"; }
					// array<int>& over array<var> element overwritten with int
					array<var> outer = [[10, 20]];
					array<int>& row_ref = outer[0];
					errs += to_string(row_ref[1]) + ",";
					outer[0] = 42;
					try { errs += to_string(row_ref[0]); } catch (e) { errs += "[" + e + "]"; }
					return to_string(ni) + "/" + to_string(nf) + "/" + st + "/" + to_string(hc) + "/" + errs;
				}
				string run() {
					array<array<int>> rows = [[1, 2, 3], [4, 5, 6], [7, 8, 9]];
					array<int> level = [0, 1, 2, 1, 0];
					array<int> pix = [2, 1, 0, 2, 1];
					int a = 0;
					for (int k = 0; k < 4; ++k) { a += nested_declared(rows) + nested_indexed(rows, level, pix); }
					return to_string(a) + ":" + scalar_and_errors();
				}
				run();
			)JAI");
		});
		// Reads and writes in a warm loop, the referent changed under the reference before it, early and late: a value of the declared type or a
		// derived one is taken, any other is refused by the read that meets it.
		test("a_declared_reference_is_judged_at_every_read_and_write", [this]() {
			check_all(R"JAI(
				class P { int x = 1; }
				class D : P { int y = 7; }
				class O { int x = 50; }
				class N { P p = P(); var w = P(); array<int> v = [1, 2]; }
				string one(var& holds, int when, int how) {
					string s = "";
					P& p = holds;
					for (int i = 0; i < 50; ++i) {
						if (i == when) { if (how == 0) { holds = D(); } else if (how == 1) { holds = O(); } else if (how == 2) { holds = 4; } else if (how == 3) { holds = null; } else { holds = make_shared<D>(); } }
						try { p.x += 1; s = `${p.x}`; } catch (e) { return `${s}!${i} ${e}`; }
					}
					return s;
				}
				string rows(array<var>& r, int when, int how) {
					string s = "";
					array<int>& t = r[0];
					for (int i = 0; i < 50; ++i) {
						if (i == when) { if (how == 0) { r[0] = [7, 8]; } else if (how == 1) { r[0] = ["a", "b"]; } else if (how == 2) { r[0] = 4; } else if (how == 3) { r.clear(); } else { r.insert(0, [70, 80]); } }
						try { t[0] += 1; t[1] = i; s = `${t[0]} ${t[1]} ${t.size()}`; } catch (e) { return `${s}!${i} ${e}`; }
					}
					return s;
				}
				string nums(array<var>& r, int when, int how) {
					string s = "";
					int& t = r[0];
					for (int i = 0; i < 50; ++i) {
						if (i == when) { if (how == 0) { r[0] = 9; } else if (how == 1) { r[0] = 2.5; } else if (how == 2) { r[0] = "x"; } else { r.clear(); } }
						try { t += 1; int q = t; s = `${t} ${q + t}`; } catch (e) { return `${s}!${i} ${e}`; }
					}
					return s;
				}
				string fields(N& o, int when, int how) {
					string s = "";
					P& p = o.p;
					P& w = o.w;
					array<int>& v = o.v;
					for (int i = 0; i < 50; ++i) {
						if (i == when) { if (how == 0) { o.w = D(); } else if (how == 1) { o.w = O(); } else if (how == 2) { o = N(); } else { o.v = [5, 6, 7]; } }
						try { p.x += 1; w.x += 2; v[0] += 3; s = `${p.x} ${w.x} ${v[0]} ${v.size()}`; } catch (e) { return `${s}!${i} ${e}`; }
					}
					return s;
				}
				string refused(array<int>& t, P& p, int& n, var v) {
					string s = "";
					try { t[0] = v; } catch (e) { s += `${e};`; }
					try { p.x = v; } catch (e) { s += `${e};`; }
					try { n = v; } catch (e) { s += `${e};`; }
					return s + `${t} ${p.x} ${n}`;
				}
				string run() {
					string s = "";
					for (int how = 0; how < 5; ++how) {
						for (int when : [0, 5, 40]) {
							var h = P();
							array<var> r = [[1, 2], [3, 4]];
							array<var> q = [1, 2];
							N o;
							s += one(h, when, how) + "/" + rows(r, when, how) + "/" + nums(q, when, how) + "/" + fields(o, when, how) + "\n";
						}
					}
					array<int> ai = [1, 2];
					array<D> ds = [D(), D()];
					for (int k = 0; k < 20; ++k) { for (var v : [k, 2.5, "t"]) { s += refused(ai, ds[1], ai[1], v); } }
					return s;
				}
				run();
			)JAI");
		});
	}

private:
	using setup_fn = std::function<void(engine&)>;

	static std::string answer(engine& eng, const std::string& source) {
		try {
			return eng.execute(source).to_string();
		} catch (const std::exception& error) {
			return std::string("raised: ") + error.what();
		}
	}

	std::shared_ptr<engine> on(backend_type backend, bool registers, bool loops, bool reference_mode, const setup_fn& setup) {
		auto eng = make_default_engine();
		eng->set_backend(backend);
		stdlib::register_all(*eng);
		if (reference_mode) { eng->vm_reference_mode(true); }
		if (registers) { jai::detail::engine_access::register_vm(*eng, true); }
		if (loops) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		if (setup) { setup(*eng); }
		return eng;
	}

	void check_all(const std::string& source, const setup_fn& setup = {}) {
		const std::string expected = answer(*on(backend_type::interpreter, false, false, false, setup), source);
		check_eq(expected, answer(*on(backend_type::vm, false, false, false, setup), source), "the vm");
		check_eq(expected, answer(*on(backend_type::vm, false, false, true, setup), source), "vm-reference");
		check_eq(expected, answer(*on(backend_type::vm, true, false, false, setup), source), "register form");
		check_eq(expected, answer(*on(backend_type::vm, true, true, false, setup), source), "loops in registers");
	}
};

} // namespace jai::foundry::tests

using register_declared_ref_read_tests = jai::foundry::tests::register_declared_ref_read_tests;
FOUNDRY_REGISTER(register_declared_ref_read_tests)
