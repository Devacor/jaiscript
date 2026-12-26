// A run-time handle bind follows the class of the object the handle holds, whatever pointee its source was declared with: an overload is
// chosen by the class each handle argument holds and its shared_ptr<T> parameter takes the handle by that class, as does every parameter
// a call reaches at run time (a function value, a var receiver, a warn region) and every other slot a source the checker could not type
// reaches. The checker still refuses a downcast between declared types at load. Every shape runs the same on the interpreter, the vm and
// the vm-reference backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class held_class_overload_tests : public suite {
public:
	held_class_overload_tests() : suite("Held Class Overloads") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		return e;
	}

	// each step executed in turn on one engine
	static std::string run_steps(which w, const std::vector<std::string>& steps) {
		auto e = make_for(w);
		std::string values;
		for (const std::string& step : steps) {
			try { values += e->execute(step).to_string() + "|"; }
			catch (const std::exception& ex) { values += std::string("throw:") + ex.what() + "|"; }
		}
		return values;
	}
	void all_steps(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		check_eq(expected, run_steps(which::interp, steps), label + ": interpreter");
		check_eq(expected, run_steps(which::vm, steps), label + ": vm");
		check_eq(expected, run_steps(which::vm_reference, steps), label + ": vm-reference");
	}
	void all(const std::string& script, const std::string& expected, const std::string& label) { all_steps({script}, expected + "|", label); }

	void forge_tests() override {
		test("a_base_handle_holding_a_derived_object_runs_the_derived_overload", [this]() {
			// a call's result, an auto local, a var, a global and a field declared shared_ptr<Base> holding a Derived run the Derived
			// overload, whose parameter takes the handle (its members read); a handle holding a Base runs the Base overload; the
			// caller's handles keep their objects and counts; method overloads choose the same way; repeated calls take planned frames
			all(R"(
				class Base { int k = 1; int kind() { return k; } }
				class Derived : Base { int e = 2; Derived() { k = 2; } }
				class Box { shared_ptr<Derived> d = new Derived(); shared_ptr<Base> up(int x) { switch (x) { default: return d; } } shared_ptr<Base> held = new Derived(); }
				string pick(shared_ptr<Base> b) { return "base" + to_string(b.kind()); }
				string pick(shared_ptr<Derived> d) { return "derived" + to_string(d.e); }
				class Visitor { string see(shared_ptr<Base> b) { return "vb"; } string see(shared_ptr<Derived> d) { return "vd"; } }
				Box b;
				shared_ptr<Base> hb = make_shared<Derived>();
				shared_ptr<Base> pure = make_shared<Base>();
				string out = pick(b.up(0)) + " ";
				auto a = b.up(2);
				out += pick(a) + " ";
				var v = b.up(1);
				out += pick(v) + " " + pick(hb) + " " + pick(b.held) + " " + pick(pure) + " ";
				out += to_string(hb.use_count()) + to_string(a.use_count()) + to_string(b.d.use_count()) + " ";
				Visitor vis;
				out += vis.see(hb) + vis.see(pure) + vis.see(b.up(3)) + " ";
				for (int i = 0; i < 4; ++i) { out += pick(b.up(i)) + vis.see(a); }
				out;
			)", "derived2 derived2 derived2 derived2 derived2 base1 133 vdvbvd derived2vdderived2vdderived2vdderived2vd", "base handles holding derived objects");
		});

		test("an_array_of_base_handles_runs_each_element_s_own_overload", [this]() {
			// the developer's case: an array<shared_ptr<Base>> holding mixed classes, each element passed to the overloads in turn,
			// beside elements copied into shared_ptr<Base> locals first; a class with no overload of its own takes its nearest base's
			all(R"(
				class Shape { string name() { return "shape"; } }
				class Circle : Shape { }
				class Square : Shape { }
				class Ring : Circle { }
				string draw(shared_ptr<Shape> s) { return "S"; }
				string draw(shared_ptr<Circle> c) { return "C"; }
				string draw(shared_ptr<Square> q) { return "Q"; }
				array<shared_ptr<Shape>> all = [make_shared<Circle>(), make_shared<Square>(), make_shared<Shape>(), make_shared<Ring>()];
				string out = "";
				for (auto& s : all) { out += draw(s); }
				out += " ";
				for (int i = 0; i < all.size(); ++i) { shared_ptr<Shape> one = all[i]; out += draw(one); }
				out;
			)", "CQSC CQSC", "an array of base handles");
		});

		test("an_object_no_overload_takes_raises_and_an_empty_handle_goes_by_its_declared_class", [this]() {
			// a var holding a Base where only a Derived handle overload could take a handle, and a declared Base handle holding a Base, are
			// taken by none; an empty Base handle is the Base overload's, and null itself fits both; a declared Base handle holding a Derived runs
			// the Derived overload wherever the call reaches the run (another unit's overloads, or a unit no checker refused)
			all_steps({
				R"(class Base { int k = 1; } class Derived : Base { int e = 2; }
				   string only(shared_ptr<Derived> d) { return "derived"; } string only(int x) { return "int"; }
				   var v = make_shared<Base>(); only(v);)",
				R"(string pick(shared_ptr<Base> b) { return "base"; } string pick(shared_ptr<Derived> d) { return "derived"; } shared_ptr<Base> n = null; pick(n);)",
				R"(pick(null);)",
				R"(shared_ptr<Base> declared = make_shared<Derived>(); only(declared);)",
				R"(shared_ptr<Base> plain_base = make_shared<Base>(); only(plain_base);)",
				R"(string one_unit(shared_ptr<Derived> d) { return "derived"; } string one_unit(int x) { return "int"; } shared_ptr<Base> d2 = make_shared<Derived>(); one_unit(d2);)",
			}, "throw:No overload of 'only' takes (Base)|base|throw:Ambiguous call to 'pick' with (null): 'pick(shared_ptr<Base>)' and 'pick(shared_ptr<Derived>)' match equally|derived|"
			   "throw:No overload of 'only' takes (Base)|derived|", "refusals stand");
		});

		test("null_fits_a_handle_and_a_function_parameter_of_an_overload_as_it_fits_a_lone_one", [this]() {
			// null itself, an empty handle of the parameter's class, of a class derived from it, of another; a weak_ptr's; into a function; beside a var
			all_steps({
				R"(class Base { int k = 1; Base() { } Base(shared_ptr<Base> from) { k = from ? from.k + 1 : 7; } Base(int n) { k = n; } string m(shared_ptr<Base> b) { return b ? "m" : "m none"; } string m(int x) { return "m int"; } }
				   class Derived : Base { } class Other { } namespace N { string f(shared_ptr<Base> b) { return b ? "N" : "N none"; } string f(string s) { return s; } }
				   string f(shared_ptr<Base> b) { return b ? "handle" : "none"; } string f(int x) { return "int"; } string f(string s) { return s; }
				   string two(shared_ptr<Base> b) { return "base"; } string two(shared_ptr<Other> o) { return "other"; }
				   string late(shared_ptr<Base> b) { return "handle"; } string late(var v) { return "var"; }
				   string call(function g) { return g ? "function" : "no function"; } string call(int x) { return "int"; }
				   string weak(weak_ptr<Base> w) { return "weak"; } string weak(int x) { return "int"; }
				   string object(const Base& b) { return "object"; } string object(int x) { return "int"; }
				   shared_ptr<Base> b; shared_ptr<Derived> d; shared_ptr<Other> o; var v; var any = o; weak_ptr<Base> w;
				   string all() { string r = ""; for (int i = 0; i < 40; ++i) { r = `${f(null)} ${f(b)} ${f(d)} ${f(v)} ${f(any)} ${N::f(b)} ${N::f(null)} ${two(b)} ${two(d)} ${two(o)} ${late(b)} ${late(null)} ${late(any)} ${call(null)} ${weak(null)} ${weak(b)} ${Base(b).k} ${Base(null).k} ${Base(3).k} ${Base(3).m(null)} ${Base(3).m(b)}`; } return r; }
				   all();)",
				"two(v);", "f(w);", "object(b);", "object(v);", "shared_ptr<Base> live = make_shared<Derived>(); `${f(live)} ${two(live)} ${late(live)}`;",
			}, "none none none none none N none N none base base other handle handle var no function weak weak 7 7 3 m none m none|"
			   "throw:Ambiguous call to 'two' with (null): 'two(shared_ptr<Base>)' and 'two(shared_ptr<Other>)' match equally|throw:No overload of 'f' takes (weak_ptr)|"
			   "throw:No overload of 'object' takes (null)|throw:No overload of 'object' takes (null)|handle base handle|", "null into overloads");
		});

		test("a_reload_that_rebases_a_class_moves_its_objects_to_the_overload_its_new_base_chooses", [this]() {
			// a Leaf under Derived runs the Derived overload through a Base handle; redefined under Base it runs the Base overload, the
			// object made before the reload too; redefined under Derived again, Derived's
			all_steps({
				R"(class Base { int k = 1; } class Derived : Base { int e = 2; } class Leaf : Derived { int z = 9; }
				   string pick(shared_ptr<Base> b) { return "base"; } string pick(shared_ptr<Derived> d) { return "derived"; }
				   shared_ptr<Base> h = make_shared<Leaf>(); pick(h);)",
				R"(class Leaf : Base { int z = 9; } shared_ptr<Base> h2 = make_shared<Leaf>(); pick(h) + pick(h2);)",
				R"(class Leaf : Derived { int z = 9; } shared_ptr<Base> h3 = make_shared<Leaf>(); pick(h3);)",
			}, "derived|basebase|derived|", "reload rebasing a class");
		});

		test("a_single_function_called_through_a_value_takes_a_base_handle_holding_its_class", [this]() {
			// the developer's case: the checker refuses pet(a) at load, but a call it cannot judge (pet through a var) binds by the
			// object a holds, on every call (the planned frame's bind too); an object of the base or a sibling class still raises,
			// naming the class it holds, and the caller's handle keeps its object and count
			all(R"(
				class Animal { string name() { return "animal"; } }
				class Dog : Animal { string name() override { return "dog"; } }
				class Cat : Animal { string name() override { return "cat"; } }
				string pet(shared_ptr<Dog> d) { return "petting " + d->name(); }
				shared_ptr<Animal> a = make_shared<Dog>();
				var f = pet;
				string out = f(a) + "|";
				for (int i = 0; i < 3; ++i) { out += f(a) + ","; }
				try { f(make_shared<Animal>()); } catch (e) { out += e + "|"; }
				shared_ptr<Animal> c = make_shared<Cat>();
				try { f(c); } catch (e) { out += e + "|"; }
				out + to_string(a.use_count()) + reflect::type_of(a);
			)", "petting dog|petting dog,petting dog,petting dog,Cannot pass Animal to parameter 'd' of 'pet' (declared shared_ptr<Dog>)|"
			    "Cannot pass Cat to parameter 'd' of 'pet' (declared shared_ptr<Dog>)|1Dog", "a function value");
		});

		test("a_var_receiver_a_bound_method_a_lambda_and_a_function_slot_bind_by_the_held_class", [this]() {
			// every call the checker cannot judge: a method through a var receiver (a value and a handle), a bound method, a function
			// slot, a lambda, a const reference parameter, functions held in an array; the parameter keeps its declared type inside
			all(R"(
				class Animal { string name() { return "animal"; } }
				class Dog : Animal { int bark = 3; string name() override { return "dog"; } }
				string pet(shared_ptr<Dog> d) { return "pet " + d.name() + to_string(d.bark); }
				string pet_cref(const shared_ptr<Dog>& d) { return "cref " + d.name(); }
				class Groomer { string groom(shared_ptr<Dog> d) { return "groom " + d.name() + reflect::type_of(d); } }
				shared_ptr<Animal> a = make_shared<Dog>();
				string out = "";
				var vg = Groomer();
				out += vg.groom(a) + "|";
				var hg = make_shared<Groomer>();
				out += hg.groom(a) + "|";
				Groomer g;
				var bound = reflect::bind(g, "groom");
				out += bound(a) + "|";
				function slot = pet;
				out += slot(a) + "|";
				var lam = [](shared_ptr<Dog> d) -> string { return "lambda " + d.name(); };
				out += lam(a) + "|";
				var cr = pet_cref;
				out += cr(a) + "|";
				array<var> fns = [pet, lam];
				for (auto& fn : fns) { out += fn(a) + ","; }
				out;
			)", "groom dogDog|groom dogDog|groom dogDog|pet dog3|lambda dog|cref dog|pet dog3,lambda dog,", "calls the checker cannot judge");
		});

		test("a_warn_region_runs_the_calls_the_checker_reports_by_the_held_class", [this]() {
			// in a warn region the checker's reports are warnings and the run binds by the object: a function, a method, a constructor
			// and make_shared's constructor; a T& names the caller's variable, whose declared type a shared_ptr<T>& does not match
			all(R"(
				[[warn_mode]];
				class Animal { string name() { return "animal"; } }
				class Dog : Animal { string name() override { return "dog"; } }
				string pet(shared_ptr<Dog> d) { return "pet " + d.name(); }
				class Groomer { string groom(shared_ptr<Dog> d) { return "groom " + d.name(); } }
				class Kennel { string who = ""; Kennel(shared_ptr<Dog> d) { who = d.name(); } }
				void reseat(shared_ptr<Dog>& r) { r = make_shared<Dog>(); }
				shared_ptr<Animal> a = make_shared<Dog>();
				Groomer g;
				string out = pet(a) + "|" + g.groom(a) + "|" + Kennel(a).who + "|" + make_shared<Kennel>(a).who + "|";
				try { pet(make_shared<Animal>()); } catch (e) { out += e + "|"; }
				try { reseat(a); } catch (e) { out += e; }
				out;
			)", "pet dog|groom dog|dog|dog|Cannot pass Animal to parameter 'd' of 'pet' (declared shared_ptr<Dog>)|"
			    "Cannot pass Animal to parameter 'r' of 'reseat' (declared shared_ptr<Dog>&)", "a warn region");
			// strict, the checker refuses each of those calls and a declaration at load, as it always has
			const std::string strict = R"(
				class Animal { string name() { return "animal"; } }
				class Dog : Animal { string name() override { return "dog"; } }
				string pet(shared_ptr<Dog> d) { return "pet " + d.name(); }
				class Groomer { string groom(shared_ptr<Dog> d) { return "groom " + d.name(); } }
				class Kennel { string who = ""; Kennel(shared_ptr<Dog> d) { who = d.name(); } }
				shared_ptr<Animal> a = make_shared<Dog>();
				Groomer g;
				string out = pet(a) + g.groom(a) + Kennel(a).who;
				shared_ptr<Dog> d = a;
			)";
			for (which w : {which::interp, which::vm, which::vm_reference}) {
				const auto report = make_for(w)->check(strict);
				std::string first = report.diagnostics.empty() ? std::string() : report.diagnostics.front().message;
				for (const auto& d : report.diagnostics) { if (d.severity == check_diagnostic::level::error) { first = d.message; break; } }
				check_eq(std::string("4|argument 1 of 'pet': cannot pass 'shared_ptr<Animal>' to 'd' declared 'shared_ptr<Dog>'"),
				         std::to_string(report.error_count()) + "|" + first, "strict refusals");
			}
		});

		test("every_slot_a_source_the_checker_could_not_type_reaches_takes_the_held_class", [this]() {
			// a handle typed shared_ptr<B> that holds a D, read where the checker cannot type it (a function value's result, a var
			// receiver's field or method), enters a shared_ptr<D> slot at every site and keeps the slot's type there; one holding an E
			// is refused at every site, the text naming E; a weak_ptr<D> slot takes the same handle by the same rule
			all(R"(
				class B { int x = 1; }
				class D : B { int y = 2; }
				class E : B { int z = 3; }
				class H { shared_ptr<D> d = null; shared_ptr<B> b = new D(); shared_ptr<B> get() { return b; } weak_ptr<D> w; }
				namespace ns { shared_ptr<D> d = null; }
				shared_ptr<D> GD = null;
				shared_ptr<B> make_d() { return new D(); }
				shared_ptr<B> make_e() { return new E(); }
				var gd = make_d;
				var ge = make_e;
				var vh = H();
				shared_ptr<D> ret(function f) { return f(); }
				void wk(weak_ptr<D> w) { }
				function t(function f) -> string { string r = "+"; try { f(); } catch (e) { r = "-"; } return r; }
				function sites(function src) -> string {
					string r = t([src]() { shared_ptr<D> d = src(); }) + t([src]() { shared_ptr<D> d = null; d = src(); }) + t([src]() { GD = src(); }) +
					           t([src]() { ns::d = src(); }) + t([src]() { H h = H(); h.d = src(); }) +
					           t([src]() { array<shared_ptr<D>> a = [null]; a[0] = src(); }) + t([src]() { array<shared_ptr<D>> a; a.push(src()); }) +
					           t([src]() { ret(src); });
					r += t([src]() { weak_ptr<D> w = src(); }) + t([src]() { H h = H(); h.w = src(); }) + t([src]() { wk(src()); }) + t([src]() { weak_ptr<D>(src()); });
					return r;
				}
				string out = sites(gd) + " " + sites(ge) + " ";
				out += t([]() { shared_ptr<D> d = vh.b; }) + t([]() { shared_ptr<D> d = vh.get(); }) + t([]() { weak_ptr<D> w = vh.b; }) + " ";
				shared_ptr<D> taken = gd();
				H h = H();
				h.d = gd();
				out += to_string(taken.y + h.d.y) + reflect::type_of(taken) + " ";
				string texts = "";
				try { shared_ptr<D> d = ge(); } catch (e) { texts += e + "|"; }
				try { GD = ge(); } catch (e) { texts += e + "|"; }
				try { h.d = ge(); } catch (e) { texts += e + "|"; }
				try { ret(ge); } catch (e) { texts += e + "|"; }
				try { wk(ge()); } catch (e) { texts += e; }
				out + texts;
			)", "++++++++++++ ------------ +++ 4D "
			    "Cannot initialize shared_ptr<D> with E: type must match or be a subclass|Cannot assign E to 'GD' (declared shared_ptr<D>)|"
			    "Cannot assign E to field 'd' of H (declared shared_ptr<D>)|Cannot return E from 'ret' (declared -> shared_ptr<D>)|"
			    "Cannot pass E to parameter 'w' of 'wk' (declared weak_ptr<D>)", "every slot");
		});

		test("a_site_judges_each_handle_by_its_own_object_however_often_it_runs", [this]() {
			// one store, declaration, parameter and return site sees handles of one declared type holding a D, a B, a D, ...: what a
			// site remembers of an earlier handle (the vm's field store row remembers a stamp its types admit) never admits a later
			// one whose object is no D
			all(R"(
				class B { int x = 1; }
				class D : B { int y = 2; }
				class H { shared_ptr<D> d = null; void put(int i) { d = f(i); } }
				shared_ptr<B> mk(int i) { if (i % 3 == 1) { return new B(); } return new D(); }
				int take(shared_ptr<D> p) { switch (p.y) { default: return p.y; } }
				var f = mk;
				shared_ptr<D> give(int i) { switch (i) { default: return f(i); } }
				function t(function g) -> string { string r = "+"; try { g(); } catch (e) { r = "-"; } return r; }
				string store_local(int i) { H h2; string r = "+"; try { h2.d = f(i); } catch (e) { r = "-"; } return r; }
				string store_ref(H& hh, int i) { string r = "+"; try { hh.d = f(i); } catch (e) { r = "-"; } return r; }
				H h;
				string fields = ""; string locals = ""; string refs = ""; string members = ""; string decls = ""; string params = ""; string rets = "";
				for (int i = 0; i < 9; ++i) {
					fields += t([i]() { h.d = f(i); });
					locals += store_local(i);
					refs += store_ref(h, i);
					members += t([i]() { h.put(i); });
					decls += t([i]() { shared_ptr<D> d = f(i); });
					params += t([i]() { take(f(i)); });
					rets += t([i]() { give(i); });
				}
				fields + " " + locals + " " + refs + " " + members + " " + decls + " " + params + " " + rets;
			)", "+-++-++-+ +-++-++-+ +-++-++-+ +-++-++-+ +-++-++-+ +-++-++-+ +-++-++-+", "a site run again");
		});
	}
};

}

using held_class_overload_tests = jai::foundry::tests::held_class_overload_tests;
FOUNDRY_REGISTER(held_class_overload_tests)
