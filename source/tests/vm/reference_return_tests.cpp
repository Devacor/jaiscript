// A function or method that returns a reference: what the reference names after the call (a field, an element, a map entry, a global,
// a static, what a reference parameter names, a local the reference keeps alive), what a use raises once the referent moved or left,
// and the frame the call runs on. A body whose returned references name no value slot of its frame keeps no frame environment, so
// its calls take the lean frames; one that returns a local or a by-value parameter keeps the environment. Every shape runs the same
// on the interpreter, the vm and the vm-reference backend.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
struct reference_return_dial {
	int64_t level = 3;
	int64_t sets = 0;
};
}

class reference_return_tests : public suite {
public:
	reference_return_tests() : suite("Reference Returns") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		dynamic_binder<reference_return_dial>(*e, "Dial").constructor<>().property("sets", &reference_return_dial::sets)
			.property("level", [](const reference_return_dial& a_dial) -> int64_t { return a_dial.level; }, [](reference_return_dial& a_dial, int64_t a_level) { ++a_dial.sets; a_dial.level = a_level * 2; }).build();
		engine* raw = e.get();
		e->add_function("redeclare", [raw](const std::string& a_source) { raw->execute(a_source); });
		return e;
	}

	static std::string run(which w, const std::string& script, uint32_t miss_every = 0) {
		auto e = make_for(w);
		if (miss_every) { e->cells_miss_every(miss_every); }
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, script), label + ": interpreter");
		check_eq(expected, run(which::vm, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, script), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u }) { check_eq(expected, run(which::vm, script, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	static std::string run_steps(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w);
		if (miss_every) { e->cells_miss_every(miss_every); }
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
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u }) { check_eq(expected, run_steps(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	// a run started and resumed until it sleeps inside a call, the host's redefinitions executed one by one with the run resumed after
	// each, the run finished on the simulated clock, then a script after it
	static std::string run_redefined_mid_call(which w, const std::string& setup, const std::string& run_text, const std::vector<std::string>& redefinitions,
	                                         const std::string& after) {
		using ns = std::chrono::nanoseconds;
		ns now = std::chrono::seconds(10);   // before the engine: its time source reads it until the engine is gone
		auto e = make_for(w);
		e->time().source([&now] { return now; }, [&now] { return ns(1700000000000000000LL) + now; }, [&now](ns d) { now += d; });
		std::string out;
		try {
			e->execute(setup);
			script_run run = e->start(run_text);
			run.resume();
			for (const std::string& redefinition : redefinitions) {
				e->execute(redefinition);
				if (!run.done()) {
					if (run.wake_at() > now) { now = run.wake_at(); }
					run.resume();
				}
			}
			while (!run.done()) {
				if (run.wake_at() > now) { now = run.wake_at(); }
				run.resume();
			}
			out += run.state() == script_run::status::completed ? run.result().value().to_string() : std::string("not completed");
			out += "|" + e->execute(after).to_string();
		} catch (const std::exception& ex) { out += std::string("throw:") + ex.what(); }
		return out;
	}

	// the class every test reads: each method returns a reference to one kind of storage
	static std::string shelf() {
		return R"(
			class Dog { int n = 1; }
			class Cat { int n = 2; }
			int counter = 10;
			namespace cfg { int level = 3; }
			class Shelf {
				static int made = 7;
				int hp = 1;
				array<int> plain = [1, 2, 3, 4];
				map<string, array<int>> lut;
				array<var> pets = [Dog(), Dog()];
				array<Dog> dogs = [Dog(), Dog(), Dog()];
				int& hp_ref() { return hp; }
				int& this_hp() { return this.hp; }
				array<int>& plain_ref(int band) { return plain; }
				int& item(int i) { return plain[i]; }
				int& this_item(int i) { return this.plain[i]; }
				array<int>& entry(string k) { string key = k; if (lut.has(key)) { return lut[key]; } array<int> made_now = [0]; lut[key] = made_now; return lut[key]; }
				Dog& pet_at(int i) { return pets[i]; }
				int& dog_n(int i) { return dogs[i].n; }
				int& glob() { return counter; }
				int& qualified() { return ::counter; }
				int& level() { return cfg::level; }
				int& stat() { return Shelf::made; }
				int& bare_stat() { return made; }
				int& pick(int& a, int& b, bool first) { if (first) { return a; } return b; }
				array<int>& same(array<int>& a) { return a; }
				int& elem_of(array<int>& a, int i) { return a[i]; }
				int& sib(int i) { return item(i); }
				int& sib_this(int i) { return this.item(i); }
				int through_alias(int i) { array<int>& p = plain; return p[i]; }
				int sum_by_sibling(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += item(i % 4); item(i % 4) += 1; } return s; }
				int bump(int i) { item(i) += 1; hp_ref() += 1; return item(i) + this.plain_ref(i).size(); }
				void tally(int v) { hp += v % 3; }
			}
			function pick(int& a, int& b, bool first) -> int& { if (first) { return a; } return b; }
			function same(array<int>& a) -> array<int>& { return a; }
			function elem_of(array<int>& a, int i) -> int& { return a[i]; }
			function glob() -> int& { return counter; }
			function level() -> int& { return cfg::level; }
			function through(array<int>& a, int i) -> int& { return elem_of(a, i); }
			shared_ptr<Shelf> r = make_shared<Shelf>();
		)";
	}

	void forge_tests() override {
		test("a_method_returning_a_reference_to_no_frame_value_enters_from_its_plan", [this]() {
			// a field by its bare name and through this, an element, a map entry, a global, a namespace variable, a static, what a
			// reference parameter names and an element of one: each overload plans once and every call past its first lean push
			// enters from the plan, as a method returning a value does (through_alias: a reference declaration of a name beside them)
			auto e = make_for(which::vm);
			const std::string script = shelf() + R"(
				function drive() -> int {
					int total = 0;
					int a = 1;
					int b = 2;
					array<int> arr = [5, 6, 7, 8];
					for (int i = 0; i < 20; ++i) {
						total += r.hp_ref() + r.this_hp() + r.plain_ref(i).size() + r.item(i % 4) + r.this_item(i % 4) + r.entry("k").size();
						total += r.glob() + r.qualified() + r.level() + r.stat() + r.bare_stat() + r.pick(a, b, i % 2 == 0) + r.same(arr).size() + r.elem_of(arr, i % 4);
						r.item(i % 4) += 1;
						r.elem_of(arr, i % 4) += 1;
						total += r.through_alias(i % 4);
					}
					return total;
				}
				drive();
			)";
			const std::string got = e->execute(script).to_string();
			check_eq(run(which::interp, script), got, "the sum of the calls");
			check_eq(got, run(which::vm, script), "vm");
		});

		test("a_method_returning_a_local_or_a_by_value_parameter_keeps_its_frame_environment", [this]() {
			// a returned local, a by-value parameter and a local alias name a value slot of the frame (or may): the body keeps its
			// frame environment, so no call plans a lean entry; a part of a local reads as a member. Each reference keeps the local alive
			auto e = make_for(which::vm);
			const std::string script = R"(
				class Dog { int n = 1; }
				class Maker {
					array<int> plain = [1, 2, 3];
					int& local() { int x = 5; return x; }
					int& by_value(int x) { return x; }
					int& local_part() { Dog d; d.n = 44; return d.n; }
					int& held_part(shared_ptr<Dog> d) { return d.n; }
					int& alias_local() { int& r = plain[1]; return r; }
				}
				shared_ptr<Maker> m = make_shared<Maker>();
				function drive() -> string {
					string out = "";
					shared_ptr<Dog> d = make_shared<Dog>();
					for (int i = 0; i < 6; ++i) {
						int& a = m.local(); a += i;
						int& b = m.by_value(i); b += 1;
						int& c = m.local_part(); c += i;
						m.held_part(d) += i;
						m.alias_local() += 1;
						out += to_string(a) + " " + to_string(b) + " " + to_string(c) + " " + to_string(d.n) + " " + to_string(m.plain[1]) + ";";
					}
					return out;
				}
				drive();
			)";
			const std::string got = e->execute(script).to_string();
			check_eq(std::string("5 1 44 1 3;6 2 45 2 4;7 3 46 4 5;8 4 47 7 6;9 5 48 11 7;10 6 49 16 8;"), run(which::interp, script), "a local behind its reference: interpreter");
			check_eq(run(which::interp, script), got, "the counted run");
			check_eq(got, run(which::vm, script), "vm");
			check_eq(run(which::interp, script), run(which::vm_reference, script), "vm-reference");
		});

		test("a_function_returning_a_reference_is_entered_from_a_typed_loop", [this]() {
			// a plain function over a reference parameter, called from a counted loop's block: its plain frame is entered at the
			// block's door, its result read as a value at the landing and written through as a statement
			auto e = make_for(which::vm);
			const std::string script = shelf() + R"(
				function drive() -> int {
					array<int> arr = [5, 6, 7, 8];
					int total = 0;
					for (int i = 0; i < 40; ++i) { total += elem_of(arr, i % 4); }
					for (int i = 0; i < 40; ++i) { elem_of(arr, i % 4) += i; total += through(arr, i % 4); }
					return total + arr[0] + arr[3];
				}
				drive();
			)";
			const std::string got = e->execute(script).to_string();
			check_eq(run(which::interp, script), got, "the sum of the calls");
			check_eq(std::string("3893"), got, "the sum of the calls: value");
		});

		test("a_returned_reference_is_written_through_after_the_call", [this]() {
			all(shelf() + R"(
				function drive() -> string {
					string out = "";
					for (int i = 0; i < 4; ++i) {
						r.hp_ref() = 5 + i; r.hp_ref() += 2; out += to_string(r.hp) + " ";
						r.this_hp() *= 2; out += to_string(r.hp) + " ";
						int& h = r.hp_ref(); h = 9 + i; out += to_string(r.hp) + " ";
						array<int>& p = r.plain_ref(0); p.push(i); out += to_string(r.plain.size()) + " ";
						r.plain = [7, 7, 7, 7]; out += to_string(p) + " ";
						int& e = r.item(2); e = 30 + i; r.plain.push(5); e += 1; out += to_string(r.plain) + " ";
						r.this_item(0) = i; out += to_string(r.plain[0]) + " ";
						array<int>& le = r.entry("a"); le.push(i); r.entry("b").push(i * 2); out += to_string(r.lut) + " ";
						r.pet_at(1).n = 11 + i; out += to_string(r.pets[1].n) + " ";
						r.dog_n(1) = 21 + i; out += to_string(r.dogs[1].n) + " ";
						r.glob() += 1; r.qualified() += 10; r.level() = 4 + i; r.stat() += 1; r.bare_stat() += 10;
						out += to_string(counter) + " " + to_string(cfg::level) + " " + to_string(Shelf::made) + ";";
						r.plain = [1, 2, 3, 4];
					}
					return out;
				}
				drive();
			)", "7 14 9 5 [7, 7, 7, 7] [7, 7, 31, 7, 5] 0 {\"a\": [0, 0], \"b\": [0, 0]} 11 21 21 4 18;8 16 10 5 [7, 7, 7, 7] [7, 7, 32, 7, 5] 1 {\"a\": [0, 0, 1], \"b\": [0, 0, 2]} 12 22 32 5 29;9 18 11 5 [7, 7, 7, 7] [7, 7, 33, 7, 5] 2 {\"a\": [0, 0, 1, 2], \"b\": [0, 0, 2, 4]} 13 23 43 6 40;10 20 12 5 [7, 7, 7, 7] [7, 7, 34, 7, 5] 3 {\"a\": [0, 0, 1, 2, 3], \"b\": [0, 0, 2, 4, 6]} 14 24 54 7 51;", "written through");
		});

		test("a_returned_reference_raises_once_its_referent_moved_or_left", [this]() {
			// each use after the change raises the catalogued text; a use before it, and a use of a fresh call after it, reads
			all(shelf() + R"(
				function moved(int k) -> int { r.plain = [1, 2, 3, 4]; int& e = r.item(2); int seen = e; if (k > 0) { r.plain.insert(0, 0); } return seen + e; }
				function removed(int k) -> int { r.plain = [1, 2, 3, 4]; int& e = r.item(3); int seen = e; if (k > 0) { r.plain.pop(); } return seen + e; }
				function grown(int k) -> int { r.plain = [1, 2, 3, 4]; int& e = r.item(3); for (int i = 0; i < 40 * k; ++i) { r.plain.push(i); } e += 1; return e + r.plain[3]; }
				function erased(int k) -> int { r.lut["a"] = [1, 2]; array<int>& le = r.entry("a"); if (k > 0) { r.lut.erase("a"); } le.push(3); return le.size(); }
				function narrowed(int k) -> int { r.pets[0] = Dog(); Dog& d = r.pet_at(0); if (k > 0) { r.pets[0] = Cat(); } return d.n; }
				function wrong_now(int k) -> int { r.pets[0] = Dog(); if (k > 0) { r.pets[0] = Cat(); } return r.pet_at(0).n; }
				function field_moved(int k) -> int { int& dn = r.dog_n(1); if (k > 0) { r.dogs.remove(0); r.dogs.push(Dog()); } return dn; }
				function replaced(int k) -> int { r.plain = [1, 2, 3, 4]; array<int>& p = r.plain_ref(0); if (k > 0) { r.plain = [9, 9]; } return p.size(); }
				function out_of_range(int k) -> int { r.plain = [1, 2, 3, 4]; return r.item(3 + k * 5); }
				function drive() -> string {
					string out = "";
					for (int k = 0; k < 3; ++k) {
						try { out += to_string(moved(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(removed(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(grown(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(erased(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(narrowed(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(wrong_now(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(field_moved(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(replaced(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						try { out += " " + to_string(out_of_range(k)); } catch (e) { out += "[" + to_string(e) + "]"; }
						out += ";";
					}
					return out;
				}
				drive();
			)", "6 8 10 3 1 1 1 4 4;6[Reference to a removed array element] 10[Reference to a removed map entry][Reference to a 'Dog' now names a 'Cat'][Cannot return reference to 'Cat' from a function returning 'Dog&'] 1 2[Array index 8 out of bounds for array of size 4];6[Reference to a removed array element] 10[Reference to a removed map entry][Reference to a 'Dog' now names a 'Cat'][Cannot return reference to 'Cat' from a function returning 'Dog&'] 1 2[Array index 13 out of bounds for array of size 4];", "the referent moved or left");
		});

		test("a_reference_returned_from_a_reference_parameter_names_the_callers_storage", [this]() {
			// a method and a plain function: the parameter itself, an element of it, a call that passes it on; the caller's local,
			// field and element behind it
			all(shelf() + R"(
				class Holder { int v = 3; array<int> xs = [1, 2, 3]; }
				function drive() -> string {
					string out = "";
					Holder h;
					array<int> arr = [1, 2, 3, 4];
					for (int i = 0; i < 4; ++i) {
						int a = 1; int b = 2;
						r.pick(a, b, true) = 10 + i; r.pick(a, b, false) += 20; pick(a, b, i % 2 == 0) *= 3;
						out += to_string(a) + "," + to_string(b) + " ";
						r.same(arr).push(i); same(arr).push(i * 2); out += to_string(arr.size()) + " ";
						r.elem_of(arr, 0) += 100; elem_of(arr, 1) += 7; through(arr, 2) += 1; out += to_string(arr[0] + arr[1] + arr[2]) + " ";
						pick(h.v, arr[3], true) += 1; pick(h.v, arr[3], false) += 2; elem_of(h.xs, 1) = i; r.same(h.xs).push(9);
						out += to_string(h.v) + "," + to_string(arr[3]) + "," + to_string(h.xs) + ";";
					}
					try { int& e = elem_of(arr, 1); arr.insert(0, 0); out += to_string(e); } catch (e) { out += "[" + to_string(e) + "]"; }
					try { out += to_string(elem_of(arr, 99)); } catch (e) { out += "[" + to_string(e) + "]"; }
					return out;
				}
				drive();
			)", "30,22 6 114 4,6,[1, 0, 3, 9];11,66 8 222 5,8,[1, 1, 3, 9, 9];36,22 10 330 6,10,[1, 2, 3, 9, 9, 9];13,66 12 438 7,12,[1, 3, 3, 9, 9, 9, 9];30[Array index 99 out of bounds for array of size 13]", "a reference parameter returned");
		});

		test("a_returned_local_lives_as_long_as_its_reference_and_a_parameter_dies_at_the_return", [this]() {
			// destructor order around a call that returns a reference: a by-value class argument beside the returned reference, a
			// local of the callee, a local the reference keeps alive to the end of the reference's block
			all(R"jai(
				string log = "";
				class Noisy {
					string tag;
					Noisy(string t) { tag = t; log += "+" + tag; }
					Noisy(const Noisy& o) { tag = o.tag + "'"; log += "c" + tag; }
					~Noisy() { log += "-" + tag; }
				}
				class Maker {
					int hp = 1;
					int& beside(Noisy v, int& out) { log += "<" + v.tag + ">"; return out; }
					int& with_local() { Noisy v = Noisy("L"); return hp; }
					Noisy& kept() { Noisy v = Noisy("K"); return v; }
					string& kept_part() { Noisy v = Noisy("P"); return v.tag; }
				}
				shared_ptr<Maker> m = make_shared<Maker>();
				function drive() -> string {
					int out = 0;
					for (int i = 0; i < 3; ++i) {
						m.beside(Noisy("T"), out) = 3 + i; log += "|";
						Noisy keep = Noisy("V"); m.beside(keep, out) += 4; log += "|";
						m.with_local() = 12 + i; log += "|";
						{ Noisy& k = m.kept(); log += "(" + k.tag + ")"; }
						log += "|";
						{ string& p = m.kept_part(); p += "!"; log += "(" + p + ")"; }
						log += ";";
					}
					return to_string(out) + " " + to_string(m.hp);
				}
				drive() + " " + log;
			)jai", "9 14 +T<T>-T|+VcV'<V'>-V'|+L-L|+K(K)-K|+P(P!)-P!;-V+T<T>-T|+VcV'<V'>-V'|+L-L|+K(K)-K|+P(P!)-P!;-V+T<T>-T|+VcV'<V'>-V'|+L-L|+K(K)-K|+P(P!)-P!;-V", "destructor order");
		});

		test("a_returned_element_keeps_the_variable_its_chain_starts_at_whatever_its_key", [this]() {
			// a local, a T& parameter that names one, a handle, a copied argument, an alias, a captured name; an element, a map's entry, a member and a
			// component of an element, either arm of a conditional, past cast<T&>, a getter and an operator[] on the way. ~c and ~s end first: the parameter
			// names a field, and what the last operator[] hands back is its own affair
			const std::string script = R"jai(
				string log = "";
				int same(int i) { return i; }
				class D { int n = 0; D() {} D(int v) { n = v; } }
				class Row {
					string name = ""; array<D> ds = [D(1), D(2)]; array<int> is = [5, 6]; map<int, D> md; array<math::vec2> at = [math::vec2(1.0, 2.0), math::vec2(3.0, 4.0)];
					Row() {} Row(string t) { name = t; md[1] = D(3); } ~Row() { if (name != "") { log += "~" + name; } }
				}
				class Bag {
					string name = ""; array<Row> rows; Bag() {} Bag(string t) { name = t; rows.push(Row()); rows.push(Row()); } ~Bag() { if (name != "") { log += "~" + name; } }
					Row& operator[](int i) { return rows[i]; }
				}
				class Slow { string name = ""; array<D> hidden = [D(1), D(2)]; Slow() {} Slow(string t) { name = t; } ~Slow() { if (name != "") { log += "~" + name; } } array<D>& _get_xs() { return hidden; } }
				D& local(int i) { Row r = Row("a"); return r.ds[KEY]; }
				D& of(Row& r, int i) { return r.ds[KEY]; }
				D& of_local(int i) { Row r = Row("b"); return of(r, i); }
				D& of_whole(array<D>& a, int i) { return a[KEY]; }
				D& of_array(int i) { Row r = Row("c"); return of_whole(r.ds, i); }
				D& handle(int i) { auto r = make_shared<Row>("d"); return r.ds[KEY]; }
				D& held(shared_ptr<Row> r, int i) { return r.ds[KEY]; }
				D& given(Row r, int i) { return r.ds[KEY]; }
				D& named(int i) { Row r = Row("g"); Row& s = r; return s.ds[KEY]; }
				D& entry(int i) { Row r = Row("h"); return r.md[KEY]; }
				int& number(int i) { Row r = Row("i"); return r.is[KEY]; }
				int& member(int i) { Row r = Row("j"); return r.ds[KEY].n; }
				float& part(int i) { Row r = Row("k"); return r.at[KEY].x; }
				D& arm(bool c, int i) { Row r = Row("l"); return c ? r.ds[KEY] : r.ds[0]; }
				D& other_arm(bool c, int i) { Row r = Row("m"); return c ? r.ds[0] : r.ds[KEY]; }
				D& cast_to(int i) { Row r = Row("n"); return cast<D&>(r.ds[KEY]); }
				D& in_lambda(int i) { Row r = Row("o"); auto f = [&r](int i) -> D& { return r.ds[KEY]; }; return f(i); }
				D& nested(int i) { Row outer = Row("p"); if (i > 0) { Row r = Row("q"); return r.ds[KEY]; } return outer.ds[0]; }
				D& getter(int i) { Slow s = Slow("r"); return s.xs[KEY]; }
				Row& operates(int i) { Bag b = Bag("s"); return b[KEY]; }
				D& past_operator(int i) { Bag b = Bag("t"); return b[KEY].ds[KEY]; }
				void use() {
					{ D& d = local(1); log += to_string(d.n); } log += "|";
					{ D& d = of_local(1); log += to_string(d.n); } log += "|";
					{ D& d = of_array(1); log += to_string(d.n); } log += "|";
					{ D& d = handle(1); log += to_string(d.n); } log += "|";
					{ D& d = held(make_shared<Row>("e"), 1); log += to_string(d.n); } log += "|";
					{ D& d = given(Row("f"), 1); log += to_string(d.n); } log += "|";
					{ D& d = named(1); log += to_string(d.n); } log += "|";
					{ D& d = entry(1); log += to_string(d.n); } log += "|";
					{ int& n = number(1); n += 1; log += to_string(n); } log += "|";
					{ int& n = member(1); n += 1; log += to_string(n); } log += "|";
					{ float& x = part(1); x += 1.0; log += to_string(x); } log += "|";
					{ D& d = arm(true, 1); log += to_string(d.n); } log += "|";
					{ D& d = other_arm(false, 1); log += to_string(d.n); } log += "|";
					{ D& d = cast_to(1); log += to_string(d.n); } log += "|";
					{ D& d = in_lambda(1); log += to_string(d.n); } log += "|";
					{ D& d = nested(1); log += to_string(d.n); } log += "|";
					{ D& d = getter(1); log += to_string(d.n); } log += "|";
					{ Row& d = operates(1); log += to_string(d.is[0]); } log += "|";
					{ D& d = past_operator(1); log += to_string(d.n); } log += "|";
					log += to_string(local(1).n) + "|"; D copied = local(1); log += to_string(copied.n) + "|";
				}
				use(); use();
				log;
			)jai";
			const std::string once = "2~a|2~b|~c2|2~d|2~e|2~f|2~g|3~h|7~i|3~j|4.0~k|2~l|2~m|2~n|2~o|~p2~q|2~r|~s5|2~t|~a2|~a2|";
			for (const std::string key : { "i", "i + 0", "same(i)" }) {
				std::string spelled = script;
				for (size_t at = spelled.find("KEY"); at != std::string::npos; at = spelled.find("KEY", at)) { spelled.replace(at, 3, key); }
				all(spelled, once + once, "the key written " + key);
			}
		});

		test("a_local_a_returned_reference_keeps_ends_with_the_read_also_where_the_callee_is_found_at_run_time", [this]() {
			std::string uses, once;
			for (const char* callee : { "element(1)", "field(1)", "given(make_shared<Row>())", "called(1)" }) {
				for (const char* read : { ".get()", ".n" }) {
					uses += std::string("{ int n = ") + callee + read + " + note(\"x\"); note(`${n}|`); } ";
					once += "~ax2|";
				}
			}
			all("string log = \"\"; int note(string s) { log += s; return 0; } class D { int n = 2; int get() { return n; } } class Row { array<D> ds = [D(), D()]; D d; ~Row() { log += \"~a\"; } }"
			    "D& element(int i) { Row r; return r.ds[i]; } D& field(int i) { Row r; return r.d; } D& given(shared_ptr<Row> r) { return r.d; } var called = element; void use() { " + uses + "} use(); use(); log;",
			    once + once, "a part of a local");
		});

		test("a_cast_or_a_conditional_passes_no_setter_by", [this]() {
			// a reference to a property whole is refused and leaves everything as it was, a host's property runs its setter, a field is named, and a part of a property's
			// value is written where it stands
			const std::string script = R"jai(
				class D { public: int n = 4; };
				class In { public: int level = 3; void _set_level(int v) { level = v * 2; } };
				class Sly { public: int level = 3; int plain = 1; In in; D one; D whole; array<int> xs = [1, 2]; void _set_level(int v) { level = v * 2; } void _set_whole(D v) { whole = v; } void _set_xs(array<int> v) { xs = v; } int _get_got() { return plain; } D _get_copied() { return one; } };
				class Kept { public: Dial dial; };
				array<Sly> a; array<shared_ptr<Sly>> hs; array<Dial> ds; array<Kept> ks; int i = 1; int z = 1; bool c = true; string log = "";
				Sly& lent(int k) { return a[k]; } shared_ptr<Sly> held() { return hs[1]; } Sly made() { return Sly(); } function<Sly()> make = made; function<array<array<int>>()> rows = []() -> array<array<int>> { return [[1, 2], [3, 4]]; }; string word = "ab"; void put(int& x) { x = 9; } void put_n(D& x) { x.n = 9; } void push(array<int>& x) { x.push(9); }
				int& back() { return cast<int&>(a[KEY].level); } int& back_deep() { return cast<int&>(a[KEY].in.level); } int& back_got() { return cast<int&>(a[KEY].got); } int& back_arm() { return c ? cast<int&>(a[KEY].level) : a[0].plain; }
				int& back_of_arms() { return cast<int&>(c ? a[KEY].level : a[0].plain); } int& back_twice() { return cast<int&>(cast<int&>(a[KEY].level)); } int& back_plain() { return cast<int&>(a[KEY].plain); } void given(int& x = cast<int&>(a[KEY].level)) { x = 9; }
				string state(Sly s) { return `${s.level} ${s.plain} ${s.in.level} ${s.one.n} ${s.whole.n} ${s.xs}`; }
				void told(function<void()> f) {
					a = [Sly(), Sly()]; hs = [make_shared<Sly>(), make_shared<Sly>()]; z = 1; string said = "ok"; try { f(); } catch (e) { string text = to_string(e); said = text.contains("lvalue") || text.contains("names no storage") ? "" : text; }
					for (string now : [state(a[1]), state(hs[1])]) { if (now != "3 1 3 4 4 [1, 2]") { said += " " + now; } } log += said + (z == 1 ? "" : " z") + ";";
				}
				void refused() {
					told([&]() { int& x = cast<int&>(a[KEY].level); x = 9; }); told([&]() { auto& x = cast<int&>(a[KEY].level); x = 9; }); told([&]() { int& x = cast<int&>(a[KEY].in.level); x = 9; }); told([&]() { int& x = cast<int&>(a[KEY].got); x = 9; });
					told([&]() { D& x = cast<D&>(a[KEY].whole); x.n = 9; }); told([&]() { D& x = cast<D&>(a[KEY].copied); x.n = 9; }); told([&]() { int& x = cast<int&>(hs[KEY].level); x = 9; }); told([&]() { int& x = cast<int&>(cast<int&>(a[KEY].level)); x = 9; });
					told([&]() { int& x = c ? cast<int&>(a[KEY].level) : z; x = 9; }); told([&]() { int& x = cast<int&>(c ? a[KEY].level : z); x = 9; }); told([&]() { int& x = cast<int&>(c ? a[KEY].got : z); x = 9; }); told([&]() { int& x = c ? a[KEY].level : z; x = 9; });
					told([&]() { int& x = c ? (c ? a[KEY].in.level : z) : z; x = 9; }); told([&]() { int& x = cast<int&>(lent(KEY).level); x = 9; }); told([&]() { int& x = cast<int&>(held().level); x = 9; }); told([&]() { D& x = cast<D&>(make().one); x.n = 9; });
					told([&]() { int& x = cast<int&>(make().xs[KEY]); x = 9; }); told([&]() { array<int>& x = cast<array<int>&>(rows()[KEY]); x.push(9); }); told([&]() { int& x = c ? cast<int&>(rows()[0][KEY]) : z; x = 9; }); told([&]() { char& x = cast<char&>(word[KEY]); x = 'z'; });
					log += "|";
					told([&]() { put(cast<int&>(a[KEY].level)); }); told([&]() { put(c ? a[KEY].level : z); }); told([&]() { put(c ? cast<int&>(a[KEY].level) : z); }); told([&]() { put(cast<int&>(c ? a[KEY].in.level : z)); }); told([&]() { put_n(c ? a[KEY].whole : a[0].one); }); told([&]() { push(c ? a[KEY].xs : a[0].xs); }); told([&]() { given(); });
					log += "|";
					told([&]() { back() = 9; }); told([&]() { back_deep() = 9; }); told([&]() { back_got() = 9; }); told([&]() { back_arm() = 9; }); told([&]() { back_of_arms() = 9; }); told([&]() { back_twice() = 9; });
					log += "|";
					told([&]() { cast<int&>(a[KEY].level) = 9; }); told([&]() { cast<int&>(a[KEY].in.level) += 9; }); told([&]() { ++cast<int&>(a[KEY].got); }); told([&]() { (c ? cast<int&>(a[KEY].level) : z) = 9; }); told([&]() { (c ? cast<int&>(a[KEY].got) : z) += 9; });
					log += "|";
				}
				void named() {
					told([&]() { int& x = cast<int&>(a[KEY].plain); x = 9; }); told([&]() { int& x = c ? cast<int&>(a[KEY].plain) : z; x = 9; }); told([&]() { int& x = cast<int&>(c ? a[KEY].plain : z); x = 9; }); told([&]() { put(cast<int&>(a[KEY].plain)); }); told([&]() { put(c ? a[KEY].plain : z); });
					told([&]() { back_plain() = 9; }); told([&]() { Sly& x = cast<Sly&>(made()); x.plain = 9; log += to_string(x.plain); }); told([&]() { D& x = cast<D&>(hs[KEY]?.one); x.n = 9; });
					log += "|";
				}
				int& back_dial() { return cast<int&>(ds[KEY].level); }
				void turned(function<void()> f) { ds = [Dial(), Dial()]; ks = [Kept(), Kept()]; f(); log += `${ds[1].level} ${ds[1].sets} ${ks[1].dial.level} ${ks[1].dial.sets};`; }
				void host_setter() {
					turned([&]() { cast<int&>(ds[KEY].level) = 9; }); turned([&]() { int& x = cast<int&>(ds[KEY].level); x = 9; }); turned([&]() { int& x = c ? cast<int&>(ds[KEY].level) : z; x = 9; }); turned([&]() { int& x = cast<int&>(c ? ds[KEY].level : z); x = 9; });
					turned([&]() { int& x = c ? ds[KEY].level : z; x = 9; }); turned([&]() { put(cast<int&>(ds[KEY].level)); }); turned([&]() { put(c ? ds[KEY].level : z); }); turned([&]() { back_dial() = 9; });
					turned([&]() { cast<int&>(ks[KEY].dial.level) = 9; }); turned([&]() { int& x = cast<int&>(ks[KEY].dial.level); x = 9; }); turned([&]() { put(c ? ks[KEY].dial.level : z); });
					log += "|";
				}
				refused(); refused(); named(); named(); host_setter(); host_setter();
			)jai";
			const std::string parts = R"jai(
				// a part of a property's value is written where it stands, and a value is read
				void parts() {
					told([&]() { cast<D&>(a[i + 0].whole).n = 9; }); told([&]() { (c ? a[i + 0].whole : a[0].one).n = 9; }); told([&]() { (c ? a[i + 0].xs : a[0].xs)[0] = 9; }); told([&]() { (c ? a[i + 0].xs : a[0].xs).push(9); }); told([&]() { cast<array<int>&>(a[i + 0].xs).push(9); });
					told([&]() { int& x = (c ? a[i + 0].whole : a[0].one).n; x = 9; }); told([&]() { int& x = cast<int&>(a[i + 0].whole.n); x = 9; }); told([&]() { log += to_string(cast<int&>(a[i + 0].level) + cast<int&>(a[i + 0].got)); });
					told([&]() { const int& x = cast<int&>(a[i + 0].level); a[1].level = 5; log += to_string(x); }); told([&]() { const int& x = c ? a[i + 0].level : z; a[1].level = 5; log += to_string(x); });
					log += "|";
				}
				parts(); parts();
			)jai";
			const std::string refused = std::string(20, ';') + "|" + std::string(7, ';') + "|" + std::string(6, ';') + "|" + std::string(5, ';') + "|", field = "ok 3 9 3 4 4 [1, 2];";
			const std::string named = field + field + field + field + field + field + "9ok;ok 3 1 3 9 4 [1, 2];|", on_element = "18 1 3 0;", on_member = "3 0 18 1;";
			std::string host;
			for (int i = 0; i < 8; ++i) { host += on_element; }
			host += on_member + on_member + on_member + "|";
			const std::string part = "ok 3 1 3 4 9 [1, 2];", pushed = "ok 3 1 3 4 4 [1, 2, 9];", follows = "10ok 10 1 3 4 4 [1, 2];";
			const std::string written = part + part + "ok 3 1 3 4 4 [9, 2];" + pushed + pushed + part + part + "4ok;" + follows + follows + "|";
			for (const std::string key : { "i", "i + 0" }) {
				std::string spelled = script + (key == "i" ? "" : parts) + "\nlog;";
				for (size_t at = spelled.find("KEY"); at != std::string::npos; at = spelled.find("KEY", at)) { spelled.replace(at, 3, key); }
				all(spelled, refused + refused + named + named + host + host + (key == "i" ? "" : written + written), "the key written " + key);
			}
		});

		test("a_returned_member_names_the_part_whatever_its_chain", [this]() {
			// each row writes through what a T& function returned and reads the part by its own name; a chain past an operator[] or a getter that hands back a T&
			// or a handle is a place whatever its key
			const std::string script = R"jai(
				string log = ""; int rows = 0;
				class D { int n = 0; D() {} D(int v) { n = v; } }
				class Inner { D one = D(3); array<D> ds = [D(1), D(2)]; math::vec2 at = math::vec2(1.5, 2.5); }
				class Row {
					string name = ""; D one = D(4); array<D> ds = [D(1), D(2)]; Inner in = Inner(); math::vec2 at = math::vec2(5.0, 6.0); shared_ptr<D> h = make_shared<D>(7); shared_ptr<D> none;
					map<int, D> md; static D shared = D(8); static math::vec2 sv = math::vec2(3.0, 4.0);
					Row() { md[1] = D(6); } Row(string t) { name = t; md[1] = D(6); } ~Row() { if (name != "") { log += "~" + name; } }
					D& own() { return this.one; } int& own_deep() { return one.n; } int& own_inner() { return this.in.one.n; } float& own_part() { return at.x; } float& own_inner_part() { return in.at.y; }
					int& own_element(int i) { return in.ds[KEY].n; } int& own_handle() { return h.n; } int& own_entry(int i) { return md[KEY].n; } int& own_static() { return shared.n; } float& own_static_part() { return Row::sv.x; }
					int& own_lambda() { auto f = [this]() -> int& { return one.n; }; return f(); } int& own_lambda_ref() { auto f = [&]() -> int& { return in.one.n; }; return f(); }
				}
				class Bag { string name = ""; array<Row> rows = [Row(), Row()]; Bag() {} Bag(string t) { name = t; } ~Bag() { if (name != "") { log += "~" + name; } } Row& operator[](int i) { return rows[i]; } }
				class Copies { array<Row> rows = [Row(), Row()]; Row operator[](int i) { return rows[i]; } }
				class Lends {
					Row row = Row(); shared_ptr<Row> held = make_shared<Row>(); int level = 3; int count = 0;
					Row& _get_lent() { ++count; return row; } shared_ptr<Row> _get_handle() { ++count; return held; } Row _get_copied() { ++count; return row; } void _set_level(int v) { level = v; }
				}
				namespace ns { Row row = Row(); math::vec2 v = math::vec2(9.0, 10.0); int& deep() { return row.one.n; } float& part() { return v.x; } }
				Row g = Row(); shared_ptr<Row> gh = make_shared<Row>(); array<Row> many = [Row(), Row()]; Row& gr = many[1]; math::vec2 gv = math::vec2(11.0, 12.0);
				D& one(Row& r) { return r.one; } int& deep(Row& r) { return r.one.n; } int& inner(Row& r) { return r.in.one.n; } float& part(Row& r) { return r.at.x; } float& inner_part(Row& r) { return r.in.at.y; } float& of_vec(math::vec2& v) { return v.x; }
				int& element(Row& r, int i) { return r.ds[KEY].n; } int& inner_element(Row& r, int i) { return r.in.ds[KEY].n; } int& through(Row& r) { return r.h.n; } int& entry(Row& r, int i) { return r.md[KEY].n; }
				D& of_handle(shared_ptr<Row> r) { return r.one; } int& of_handle_deep(shared_ptr<Row> r) { return r.in.one.n; } int& of_static() { return Row::shared.n; }
				D& program() { return g.one; } int& program_deep() { return ::g.in.one.n; } D& program_handle() { return gh.one; } D& program_reference() { return gr.one; } float& program_part() { return gv.y; } int& of_space() { return ns::row.one.n; } float& of_space_part() { return ns::v.y; }
				D& arm(bool c, Row& r, Row& s) { return c ? r.one : s.one; } float& arm_part(bool c, Row& r) { return c ? r.at.x : r.in.at.x; } D& to_cast(Row& r) { return cast<D&>(r.one); } int& past_cast(Row& r) { return cast<Row&>(r).one.n; }
				D& usual(D& d = g.one) { return d; } int& usual_deep(int& d = g.in.one.n) { return d; } float& usual_part(float& d = gv.x) { return d; }
				D& operated(Bag& b, int i) { return b[KEY].one; } int& operated_deep(Bag& b, int i) { return b[KEY].in.ds[KEY].n; } int& lent(array<Lends>& a, int i) { return a[KEY].lent.one.n; } int& handed(array<Lends>& a, int i) { return a[KEY].handle.one.n; }
				void whole(int& got, int& at, string what) { int was = at; got += 1; if (at != was + 1) { log += what + " "; } ++rows; }
				void real(float& got, float& at, string what) { float was = at; got += 0.5; if (at != was + 0.5) { log += what + " "; } ++rows; }
				void named() {
					whole(g.own().n, g.one.n, "own"); whole(g.own_deep(), g.one.n, "own_deep"); whole(g.own_inner(), g.in.one.n, "own_inner"); real(g.own_part(), g.at.x, "own_part"); real(g.own_inner_part(), g.in.at.y, "own_inner_part");
					whole(g.own_element(1), g.in.ds[1].n, "own_element"); whole(g.own_handle(), g.h.n, "own_handle"); whole(g.own_entry(1), g.md[1].n, "own_entry"); whole(g.own_static(), Row::shared.n, "own_static"); real(g.own_static_part(), Row::sv.x, "own_static_part");
					whole(g.own_lambda(), g.one.n, "own_lambda"); whole(g.own_lambda_ref(), g.in.one.n, "own_lambda_ref");
					of(g, "a variable's "); of(many[0], "an element's "); of(gh, "a handle's "); of(ns::row, "a namespace's "); real(of_vec(gv), gv.x, "of_vec"); real(of_vec(many[0].at), many[0].at.x, "of_vec of a field");
					whole(of_handle(gh).n, gh.one.n, "of_handle"); whole(of_handle_deep(gh), gh.in.one.n, "of_handle_deep"); whole(of_static(), Row::shared.n, "of_static");
					whole(program().n, g.one.n, "program"); whole(program_deep(), g.in.one.n, "program_deep"); whole(program_handle().n, gh.one.n, "program_handle"); whole(program_reference().n, many[1].one.n, "program_reference"); real(program_part(), gv.y, "program_part");
					whole(of_space(), ns::row.one.n, "of_space"); real(of_space_part(), ns::v.y, "of_space_part"); whole(ns::deep(), ns::row.one.n, "ns::deep"); real(ns::part(), ns::v.x, "ns::part");
					whole(arm(true, g, many[0]).n, g.one.n, "arm"); whole(arm(false, g, many[0]).n, many[0].one.n, "other arm"); real(arm_part(true, g), g.at.x, "arm_part"); real(arm_part(false, g), g.in.at.x, "other arm_part");
					whole(usual().n, g.one.n, "usual"); whole(usual_deep(), g.in.one.n, "usual_deep"); real(usual_part(), gv.x, "usual_part");
					Bag b = Bag(); whole(operated(b, 1).n, b.rows[1].one.n, "operated"); whole(operated_deep(b, 1), b.rows[1].in.ds[1].n, "operated_deep");
					array<Lends> a = [Lends(), Lends()]; whole(lent(a, 1), a[1].row.one.n, "lent"); whole(handed(a, 1), a[1].held.one.n, "handed");
				}
				void of(Row& r, string what) {
					whole(one(r).n, r.one.n, what + "one"); whole(deep(r), r.one.n, what + "deep"); whole(inner(r), r.in.one.n, what + "inner"); real(part(r), r.at.x, what + "part"); real(inner_part(r), r.in.at.y, what + "inner_part");
					whole(element(r, 1), r.ds[1].n, what + "element"); whole(inner_element(r, 1), r.in.ds[1].n, what + "inner_element"); whole(through(r), r.h.n, what + "through"); whole(entry(r, 1), r.md[1].n, what + "entry");
					whole(to_cast(r).n, r.one.n, what + "to_cast"); whole(past_cast(r), r.one.n, what + "past_cast");
				}
				named(); named(); log += "|";
				// the variable, the handle's object and the argument it starts at end after it
				D& local() { Row r = Row("a"); return r.one; } int& local_deep() { Row r = Row("b"); return r.in.one.n; } float& local_part() { Row r = Row("c"); return r.at.x; } int& local_element(int i) { Row r = Row("d"); return r.in.ds[KEY].n; }
				D& given(Row r) { return r.one; } int& given_deep(Row r) { return r.one.n; } D& alias() { Row r = Row("g"); Row& s = r; return s.one; } D& passed() { Row r = Row("h"); return one(r); } int& captured() { Row r = Row("i"); auto f = [&r]() -> int& { return r.one.n; }; return f(); }
				D& local_arm(bool c) { Row r = Row("j"); Row s = Row("k"); return c ? r.one : s.one; } D& local_cast() { Row r = Row("l"); return cast<D&>(r.one); } D& local_operated(int i) { Bag b = Bag("m"); return b[KEY].one; } float& of_number(math::vec2 v) { return v.x; }
				void kept() {
					{ D& d = local(); log += to_string(d.n); } { int& d = local_deep(); log += to_string(d); } { float& d = local_part(); log += to_string(d); } { int& d = local_element(1); log += to_string(d); }
					{ D& d = given(Row("e")); log += to_string(d.n); } { int& d = given_deep(Row("f")); log += to_string(d); } { D& d = alias(); log += to_string(d.n); } { D& d = passed(); log += to_string(d.n); } { int& d = captured(); log += to_string(d); }
					{ D& d = local_arm(true); log += to_string(d.n); } { D& d = local_cast(); log += to_string(d.n); } { D& d = local_operated(1); log += to_string(d.n); } { D& d = of_handle(make_shared<Row>("n")); log += to_string(d.n); }
					{ float& d = of_number(math::vec2(7.0, 8.0)); d += 1.0; log += to_string(d); } log += to_string(local().n) + to_string(local_deep()); log += "|";
				}
				kept(); kept();
				// what names no storage, and what is gone
				D& copied(array<Lends>& a, int i) { return a[KEY].copied.one; } int& set_through(array<Lends>& a, int i) { return a[KEY].level; } int& set_arm(array<Lends>& a, int i) { return i == 1 ? a[KEY].level : a[0].level; } D& of_copy(Copies& c, int i) { return c[KEY].one; } D& fresh() { return Row("o").one; } int& beside_value(bool c, Row& r) { return c ? r.one.n : 5; }
				int& of_null(Row& r) { return r.none.n; } var& of_nothing(var r) { return r.nothing; } var& deep_nothing(var r) { return r.one.nothing; }
				void told(function<void()> f) { try { f(); log += "ok;"; } catch (e) { log += to_string(e) + ";"; } }
				void refused() {
					array<Lends> a = [Lends(), Lends()]; Copies c = Copies();
					told([&]() { copied(a, 1).n = 0; }); told([&]() { set_through(a, 1) = 0; }); told([&]() { set_arm(a, 1) = 0; }); told([&]() { of_copy(c, 1).n = 0; }); told([&]() { fresh().n = 0; }); told([&]() { beside_value(true, g) = 0; }); told([&]() { of_null(g) = 0; });
					told([&]() { shared_ptr<Row> r; of_handle(r).n = 0; }); told([&]() { shared_ptr<Row> r; of_handle_deep(r) = 0; }); told([&]() { of_nothing(3) = 0; }); told([&]() { deep_nothing(g) = 0; }); told([&]() { entry(g, 5) = 0; }); told([&]() { element(g, 5) = 0; });
					array<Row> few = [Row(), Row()]; Row& last = few[1]; D& of_last = one(last); int& deep_last = deep(last); float& part_last = part(last); few.pop();
					told([&]() { one(last).n = 0; }); told([&]() { of_last.n = 0; }); told([&]() { deep_last = 0; }); told([&]() { part_last = 0.0; }); log += "|";
				}
				refused(); refused();
				log += to_string(rows);
				log;
			)jai";
			const std::string kept = "4~a3~b5.0~c2~d4~e4~f4~g4~h4~i~k4~j4~l4~m4~n8.0~a~b43|", no_storage = "Function with reference return type must return an lvalue reference;", removed = "Reference to a removed array element;";
			const std::string refused = no_storage + no_storage + no_storage + no_storage + "~o" + no_storage + no_storage + "Cannot access 'n' on null ('none' is null);Cannot access 'one' on null ('r' is null);Cannot access 'in' on null ('r' is null);"
				"int has no member 'nothing';D has no member 'nothing';Key 5 not found in map;Array index 5 out of bounds for array of size 2;" + removed + removed + removed + removed + "|";
			for (const std::string key : { "i", "i + 0" }) {
				std::string spelled = script;
				for (size_t at = spelled.find("KEY"); at != std::string::npos; at = spelled.find("KEY", at)) { spelled.replace(at, 3, key); }
				all(spelled, "|" + kept + kept + refused + refused + "162", "the key written " + key);
			}
		});

		test("every_call_form_reaches_a_reference_returning_method", [this]() {
			// a sibling by its bare name and through this, a method on another object, a block's loop inside a method, a lambda, a
			// try block, a namespace function, a range-for body and the program's top level
			all(shelf() + R"(
				namespace tools { function bump(shared_ptr<Shelf> s, int i) -> int { s.item(i) += 1; return s.item(i); } }
				function drive() -> string {
					string out = "";
					r.plain = [1, 2, 3, 4];
					for (int i = 0; i < 4; ++i) { r.sib(i) += 10; r.sib_this(i) += 100; }
					out += to_string(r.plain) + " " + to_string(r.sum_by_sibling(12)) + " " + to_string(r.plain) + " ";
					auto lam = [](int i) -> int { r.item(i) += 2; return r.item(i); };
					for (int i = 0; i < 4; ++i) { out += to_string(lam(i)) + ","; }
					for (int i = 0; i < 4; ++i) { try { r.item(i) += 3; out += to_string(r.item(i + 1)) + ","; } catch (e) { out += "[" + to_string(e) + "]"; } }
					for (int i = 0; i < 4; ++i) { out += to_string(tools::bump(r, i)) + ","; }
					for (int x : [0, 1, 2, 3]) { r.item(x) -= 1; out += to_string(r.item(x)) + ","; }
					return out;
				}
				string top = "";
				for (int i = 0; i < 4; ++i) { r.item(i) += 1; top += to_string(r.item(i)) + ","; }
				top + " " + drive() + " " + to_string(r.plain);
			)", "2,3,4,5, [111, 112, 113, 114] 1362 [114, 115, 116, 117] 116,117,118,119,117,118,119,[Array index 4 out of bounds for array of size 4]120,121,122,123,119,120,121,122, [119, 120, 121, 122]", "call forms");
		});

		test("a_reference_returning_method_reloaded_between_calls_takes_its_new_body", [this]() {
			// the class redefined between calls: another field behind the same name, a body that keeps its frame environment (a
			// returned local), a by-value return, then the first body again; each call runs the body its class has then
			all_steps({
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { return a[i]; } } shared_ptr<Acc> acc = make_shared<Acc>();
				   function drive() -> string { for (int i = 0; i < 6; ++i) { acc.item(i % 3) += 1; } return to_string(acc.a) + to_string(acc.b); } drive();)",
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { return b[i]; } } drive();)",
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { int x = a[i] + b[i]; return x; } } drive();)",
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int item(int i) { return a[i] * 2; } }
				   function read() -> int { int s = 0; for (int i = 0; i < 6; ++i) { s += acc.item(i % 3); } return s; } read();)",
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { return a[i]; } } drive() + to_string(read());)",
			}, "[3, 4, 5][7, 8, 9]|[3, 4, 5][9, 10, 11]|[3, 4, 5][9, 10, 11]|48|[5, 6, 7][9, 10, 11]36|", "a method reloaded between calls");
		});

		test("a_reference_returning_method_reloaded_inside_a_running_loop_takes_its_new_body_at_the_next_call", [this]() {
			all(R"(
				class Acc {
					array<int> a = [1, 2, 3];
					array<int> b = [7, 8, 9];
					int& item(int i) { a[i] += 1; if (a[i] == 3) { redeclare("class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { b[i] += 5; return b[i]; } }"); } return a[i]; }
				}
				shared_ptr<Acc> acc = make_shared<Acc>();
				function drive() -> string {
					string out = "";
					for (int i = 0; i < 9; ++i) { acc.item(i % 3) += 10; out += to_string(acc.item(i % 3)) + ","; }
					return out + to_string(acc.a) + to_string(acc.b);
				}
				drive();
			)", "13,13,29,27,33,49,47,53,69,[13, 13, 3][47, 53, 69]", "a method reloaded inside a loop");
		});

		test("a_run_sleeping_inside_a_reference_returning_method_across_reloads", [this]() {
			// a run suspended inside the callee while the host redefines the callee's class twice: the suspended call returns the
			// reference its own body names, later calls in the run take the class as it is then
			const std::string setup = R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { sleep(0.1); return a[i]; } } shared_ptr<Acc> acc = make_shared<Acc>();)";
			const std::string run_text = R"(function go() -> int { int s = 0; for (int i = 0; i < 5; ++i) { acc.item(i % 3) += i + 1; s = s * 10 + acc.item(i % 3) % 10; } return s; } go();)";
			const std::vector<std::string> redefinitions = {
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { sleep(0.1); return b[i]; } })",
				R"(class Acc { array<int> a = [1, 2, 3]; array<int> b = [7, 8, 9]; int& item(int i) { int x = a[i]; sleep(0.1); return x; } })",
			};
			const std::string after = R"(to_string(acc.a) + to_string(acc.b);)";
			const std::string oracle = run_redefined_mid_call(which::interp, setup, run_text, redefinitions, after);
			check_eq(std::string("72322|[2, 2, 3][7, 8, 9]"), oracle, "a run across reloads: expected");
			check_eq(oracle, run_redefined_mid_call(which::vm, setup, run_text, redefinitions, after), "vm");
			check_eq(oracle, run_redefined_mid_call(which::vm_reference, setup, run_text, redefinitions, after), "vm-reference");
		});

		test("a_coroutine_calls_a_reference_returning_method_and_holds_its_result_across_a_yield", [this]() {
			all(shelf() + R"(
				coroutine int steps(int n) {
					for (int i = 0; i < n; ++i) {
						int& e = r.item(i % 4);
						e += 10;
						yield e;
						e += 1;
						yield r.sib(i % 4) + elem_of(r.plain, i % 4);
					}
					return -1;
				}
				function drive() -> string {
					string out = "";
					r.plain = [1, 2, 3, 4];
					auto g = steps(6);
					int taken = 0;
					while (!g.done()) { out += to_string(g.next()) + ","; ++taken; if (taken == 5) { r.item(2) = 500; } }
					auto late = steps(1);
					out += to_string(late.next()) + ",";
					r.plain.insert(0, 0);
					try { out += to_string(late.next()) + ","; } catch (e) { out += "[" + to_string(e) + "]"; }
					return out + to_string(r.plain);
				}
				drive();
			)", "11,24,12,26,13,1002,14,30,22,46,23,48,-1,33,0,[0, 34, 24, 501, 15]", "a coroutine");
		});

		test("a_parallel_body_calls_a_reference_returning_method", [this]() {
			// the program plans the entry, a region's workers read through the same methods on their own objects (a worker reads no plan;
			// a parallel body admits no store through a call's result), and the program calls them again
			all(R"(
				class Bin {
					int hp = 1;
					array<int> plain = [1, 2, 3, 4];
					int& item(int i) { return this.plain[i]; }
					int& hp_ref() { return this.hp; }
					array<int>& all() { return this.plain; }
					int read(int i) { return item(i) + hp_ref() + this.all().size(); }
					void tally(int v) { hp += v % 3; }
				}
				function drive() -> string {
					array<shared_ptr<Bin>> bins = [];
					for (int i = 0; i < 8; ++i) { bins.push(make_shared<Bin>()); }
					int before = 0;
					for (int i = 0; i < 8; ++i) { bins[0].item(i % 4) += 1; before += bins[0].item(i % 4) + bins[0].read(i % 4); }
					parallel_for (auto& each : bins) {
						for (int i = 0; i < 50; ++i) { each.tally(each.read(i % 4)); each.tally(each.item(i % 4) + each.hp_ref() + each.all().size()); }
					}
					int total = 0;
					for (auto& each : bins) { total += each.item(0) + each.item(3) + each.hp_ref() + each.read(1); }
					return to_string(before) + " " + to_string(total);
				}
				drive();
			)", "104 1382", "a parallel body");
		});

		test("a_returned_reference_names_a_private_member_from_inside_its_class", [this]() {
			// the chain starts at a private field (a cache behind an accessor): the method's frame keeps no scope of its own and still
			// answers for its class; the same chain from outside stays refused
			all(R"(
				class Cache {
				private:
					map<string, array<int>> lut;
					array<int> plain = [1, 2, 3];
					int hp = 4;
				public:
					array<int>& entry(string k) { string key = k; if (lut.has(key)) { return lut[key]; } array<int> made_now = [0]; lut[key] = made_now; return lut[key]; }
					int& item(int i) { return plain[i]; }
					int& this_item(int i) { return this.plain[i]; }
					int& hp_ref() { return hp; }
					int total() { int s = hp; for (int i = 0; i < plain.size(); ++i) { s += plain[i]; } return s + lut.size(); }
				}
				shared_ptr<Cache> c = make_shared<Cache>();
				function grow(int& x) { x += 10; }
				function drive() -> string {
					string out = "";
					for (int i = 0; i < 6; ++i) {
						c.entry("k" + to_string(i % 2)).push(i); c.item(i % 3) += 1; c.this_item(i % 3) += 1; c.hp_ref() += 1; grow(c.item(0));
						out += to_string(c.entry("k0").size() + c.item(0) + c.hp_ref() + c.total()) + ",";
					}
					var loose = c;
					try { int& p = loose.plain[0]; out += to_string(p); } catch (e) { out += "[" + to_string(e) + "]"; }
					return out;
				}
				drive();
			)", "44,69,94,120,145,169,[Cannot access private member 'plain' of class 'Cache']", "a private member behind a returned reference");
		});

		test("a_reference_returned_stale_into_a_block_raises_as_the_general_call", [this]() {
			// the callee removes what its returned reference names: the caller's typed loop reads the result at its landing
			all(R"(
				array<int> pool = [1, 2, 3, 4, 5, 6, 7, 8];
				function last_then_drop(int k) -> int& { int& e = pool[pool.size() - 1]; if (k == 5) { pool.pop(); } return e; }
				function take(array<int>& a, int k) -> int& { if (k == 3) { a.pop(); } return a[a.size() - 1]; }
				function drive() -> string {
					string out = "";
					int total = 0;
					try { for (int k = 0; k < 8; ++k) { total += last_then_drop(k); } } catch (e) { out += "[" + to_string(e) + "]"; }
					array<int> mine = [1, 2, 3];
					try { for (int k = 0; k < 8; ++k) { total += take(mine, k); take(mine, 0) += 1; } } catch (e) { out += "[" + to_string(e) + "]"; }
					return out + to_string(total) + to_string(mine) + to_string(pool);
				}
				drive();
			)", "[Reference to a removed array element]72[1, 7][1, 2, 3, 4, 5, 6, 7]", "a stale result at a block's landing");
		});

		// `this` is an lvalue (C++ *this), so a conditional that picks it is one: a T& return, a reference declaration and a T& parameter name
		// the object itself, a value taken of it is a copy, and a handle parameter takes the handle the object is reached through
		test("a_conditional_picks_this_as_the_object", [this]() {
			const std::string program = R"JS(
				void put(C& c) { c.r = 7; } void put_open(var& c) { c.r = 7; } void put_part(int& n) { n = 7; } void take(C c) { c.r = 100; } int look(const C& c) { return c.r; } void hold(shared_ptr<C> c) { c.r = 7; }
				class Putter { Putter() {} Putter(C& c) { c.r = 7; } void put(C& c) { c.r = 7; } }
				class C {
					int r = 3; shared_ptr<C> next; C() {} C(int v) { r = v; } C& self() { return this; }
					C& pick(bool b, C& o) { return b ? this : o; } C& pick_last(bool b, C& o) { return b ? o : this; } C& pick_deep(bool b, C& o) { return o.r > 1000 ? o : (b ? this : o); } C& pick_own(bool b, C& o) { return b ? this : (b ? self() : o); }
					C& larger(C& o) { return r > o.r ? this : o; } C& tail() { return next ? next.tail() : this; }
					void returned(bool b, C& o) { pick(b, o).r = 7; } void returned_last(bool b, C& o) { pick_last(!b, o).r = 7; } void returned_deep(bool b, C& o) { pick_deep(b, o).r = 7; } void returned_own(bool b, C& o) { pick_own(b, o).r = 7; }
					void typed(bool b, C& o) { C& t = b ? this : o; t.r = 7; } void open(bool b, C& o) { var& t = b ? this : o; t.r = 7; } void deduced(bool b, C& o) { auto& t = b ? this : o; t.r = 7; }
					void replaced(bool b, C& o) { C& t = b ? this : o; t = C(7); } void cast_to(bool b, C& o) { cast<C&>(b ? this : o).r = 7; }
					void given(bool b, C& o) { put(b ? this : o); } void given_open(bool b, C& o) { put_open(b ? this : o); } void given_lambda(bool b, C& o) { auto f = [](C& c) { c.r = 7; }; f(b ? this : o); }
					void lent(C& c = this) { c.r = 7; } void lent_picked(C& c = r == 3 ? this : next) { c.r = 7; }
					void given_method(bool b, C& o) { Putter p; p.put(b ? this : o); } void given_constructor(bool b, C& o) { Putter p(b ? this : o); } void part(bool b, C& o) { put_part((b ? this : o).r); }
					void set() { r = 7; } void stored(bool b, C& o) { (b ? this : o).r = 7; } void called(bool b, C& o) { (b ? this : o).set(); } void part_named(bool b, C& o) { int& n = (b ? this : o).r; n = 7; }
					string values(bool b, C& o) {
						C t = b ? this : o; t.r = 100; take(b ? this : o); array<C> xs = [b ? this : o]; xs[0].r = 100; xs.push(b ? this : o); xs[1].r = 100;
						const C& k = b ? this : o; return `${look(b ? this : o)} ${k.r}`;
					}
					void handed(bool b, shared_ptr<C> o) { hold(b ? this : o); } void deduced_value(bool b, C& o) { auto u = b ? this : o; u.r = 100; }
				}
			)JS";
			for (const char* way : { "returned", "returned_last", "returned_deep", "returned_own", "typed", "open", "deduced", "replaced", "cast_to", "given", "given_open", "given_lambda", "given_method", "given_constructor", "part", "stored", "called", "part_named" }) {
				const std::string calls = "a." + std::string(way) + "(true, o); string first = `${a.r} ${o.r}`; a.r = 3; a." + way + "(false, o); `${first}, ${a.r} ${o.r}`";
				all(program + "C a; C o(4); " + calls, "7 4, 3 7", way);
				all(program + "auto a = make_shared<C>(); auto o = make_shared<C>(4); " + calls, "7 4, 3 7", std::string(way) + " of a handle's object");
			}
			for (const char* made : { "C a; C o(4); ", "auto a = make_shared<C>(); auto o = make_shared<C>(4); " }) {
				all(program + made + "`${a.values(true, o)}, ${a.values(false, o)}, ${a.r} ${o.r}`", "3 3, 4 4, 3 4", "a value taken of it");
				// `auto u = this` holds the handle the object is reached through, and a copy of a class value
				all(program + made + "a.deduced_value(true, o); a.deduced_value(false, o); `${a.r} ${o.r}`", std::string_view(made).starts_with("auto") ? "100 4" : "3 4", std::string("auto of it, ") + made);
			}
			all(program + "auto a = make_shared<C>(); auto o = make_shared<C>(4); a.handed(true, o); string first = `${a.r} ${o.r}`; a.r = 3; a.handed(false, o); `${first}, ${a.r} ${o.r}`", "7 4, 3 7", "a handle parameter");
			all(program + "C a; a.lent(); C b; b.lent_picked(); `${a.r} ${b.r}`", "7 7", "a default argument");
			all(program + "C a(3); C b(5); C c(4); a.larger(b).larger(c).r = 9; `${a.r} ${b.r} ${c.r}`", "3 9 4", "a chain");
			all(program + "auto a = make_shared<C>(); a.next = make_shared<C>(4); a.next.next = make_shared<C>(5); a.tail().r = 9; `${a.r} ${a.next.r} ${a.next.next.r}`", "3 4 9", "a recursion ends on it");
			// whatever class the method is of: a generic's instance, a nested one, a namespace's, a derived one beside its base, and a lambda's `this`
			const std::string ends = "a.pick(true, b).r = 7; string first = `${a.r} ${b.r}`; a.pick(false, b).r = 8; `${first}, ${a.r} ${b.r}`";
			all("class Box<T> { T r; Box(T v) { r = v; } Box<T>& pick(bool b, Box<T>& o) { return b ? this : o; } } Box<int> a(3); Box<int> b(4); " + ends, "7 4, 7 8", "a generic's instance");
			all("class Q { class Z { int r = 3; Z& pick(bool b, Z& o) { return b ? this : o; } } } Q::Z a; Q::Z b; " + ends, "7 3, 7 8", "a nested class");
			all("namespace N { class Z { int r = 3; Z& pick(bool b, Z& o) { return b ? this : o; } } } N::Z a; N::Z b; " + ends, "7 3, 7 8", "a namespace's class");
			all("class B { int r = 3; } class D : B { B& pick(bool b, B& o) { return b ? this : o; } } D a; B b; " + ends, "7 3, 7 8", "a derived class beside its base");
			all("class C { int r = 3; C& pick(bool b, C& o) { auto f = [this](bool k, C& p) -> C& { return k ? this : p; }; return f(b, o); } } C a; C b; " + ends, "7 3, 7 8", "a lambda's");
			// a conditional with an arm that is a value is no lvalue
			all("class C { int r = 3; C made() { return C(); } C& f(bool b) { return b ? this : made(); } } C a; string said = \"\"; for (bool b : [true, false]) { try { a.f(b).r = 7; } catch (e) { said += to_string(e) + \"|\"; } } `${said}${a.r}`",
			    "Function with reference return type must return an lvalue reference|Function with reference return type must return an lvalue reference|3", "a value beside it");
		});

		// a callee the load does not know (a lambda, a function variable, a constructor, an operator(), a var's method) binds the object a
		// conditional picked as `this` where every side is a place, as the one it knows does
		test("a_conditional_that_picks_this_given_to_any_callee", [this]() {
			const std::string callees = R"JS(
				void put(C& c) { c.r = 7; } namespace N { void put(C& c) { c.r = 7; } } auto lam = [](C& c) { c.r = 7; }; auto part = [](int& n) { n = 7; }; function<void(C&)> held = [](C& c) { c.r = 7; };
				class F { void operator()(C& c) { c.r = 7; } void go(C& c) { c.r = 7; } static void st(C& c) { c.r = 7; } }
				class P { P() {} P(C& c) { c.r = 7; } P(C& c, int by) : this(c) {} int operator+(C& c) { c.r = 7; return 1; } P& operator+=(C& c) { c.r = 7; return this; } int operator[](C& c) { c.r = 7; return 1; } }
				class Q : P { Q(C& c) : super(c) {} } class R { P p; R(C& c) : p(c) {} }
			)JS";
			const std::vector<std::string> uses{ "put(@);", "N::put(@);", "lam(@);", "part((@).r);", "held(@);", "F::st(@);", "F f; f.go(@);", "F f; f(@);", "var f = F(); f.go(@);", "array<F> f = [F()]; f[0](@);", "var f = [lam]; f[0](@);", "P p(@);",
				"P p(@, 1);", "P p = P(@);", "make_shared<P>(@);", "auto p = new P(@);", "Q q(@);", "R q(@);", "P p; p + (@);", "P p; p += (@);", "P p; p[@];", "[](C& c) { c.r = 7; }(@);", "auto g = [&]() { lam(@); }; g();" };
			const auto filled = [](std::string text, const std::string& pick) {
				for (size_t at = text.find('@'); at != std::string::npos; at = text.find('@', at + pick.size())) { text.replace(at, 1, pick); }
				return text;
			};
			for (const char* made : { "C a; C o; ", "auto a = make_shared<C>(); auto o = make_shared<C>(); " }) {
				for (const char* pick : { "b ? this : o", "!b ? o : this", "b ? (b ? this : o) : o", "b ? this : o.self()", "b ? this : (b ? self() : o)" }) {
					std::string methods, calls, expected;
					for (size_t i = 0; i < uses.size(); ++i) {
						const std::string name = "w" + std::to_string(i);
						methods += "void " + name + "(bool b, C& o) { " + filled(uses[i], pick) + " } ";
						calls += "a.r = 3; o.r = 4; a." + name + "(true, o); said += `${a.r}${o.r} `; a.r = 3; a." + name + "(false, o); said += `${a.r}${o.r}|`; ";
						expected += "74 37|";
					}
					all(callees + "class C { int r = 3; C& self() { return this; } " + methods + "} " + made + "string said = \"\"; " + calls + "said", expected, std::string(pick) + ", " + made);
				}
				// a constructor's own list
				all(callees + "class C { int r = 3; P p; C() {} C(bool b, C& o) : p(b ? this : o) { r += 1; } } " + made + "C first(true, o); C second(false, o); `${first.r} ${second.r} ${o.r}`", "8 4 7", std::string("a member of its list, ") + made);
				// a value, a handle or a const T& takes what it takes of `this`, and a T& that reads names the object
				for (const char* pick : { "b ? this : o", "b ? this : o.self()" }) {
					const std::string body = "class C { int r = 3; C& self() { return this; } int m(bool b, C& o) { return f(" + std::string(pick) + ", this); } } ";
					all("auto f = [](C c, C& w) { c.r = 7; return w.r; }; " + body + made + "`${a.m(true, o)} ${a.r}`", "3 3", std::string("a value parameter, ") + pick);
					for (const char* parameter : { "C& c", "const C& c", "auto& c", "var& c" }) {
						all("auto f = [](" + std::string(parameter) + ", C& w) { w.r = 9; return c.r; }; " + body + made + "`${a.m(true, o)} ${a.r}`", "9 9", std::string(parameter) + ", " + pick);
					}
				}
				for (const char* declared : { "const C& k", "const auto& k", "const var& k" }) {
					for (const char* pick : { "this", "b ? this : o", "b ? (b ? this : o) : o", "b ? this : o.self()" }) {
						all("class C { int r = 3; C& self() { return this; } int m(bool b, C& o) { " + std::string(declared) + " = " + pick + "; r = 9; return k.r; } } " + made + "a.m(true, o)", "9", std::string(declared) + " = " + pick + ", " + made);
					}
				}
				// a side that is a value: the conditional is one, whichever side is picked
				for (const char* pick : { "b ? this : C()", "b ? this : o.copy()", "b ? this : null", "b ? (b ? this : o) : null", "b ? (b ? this : o) : C()" }) {
					for (const auto& [use, callee] : std::vector<std::pair<std::string, std::string>>{ { "put(@);", "'put'" }, { "lam(@);", "lambda" }, { "P p(@);", "'P'" } }) {
						all(callees + "class C { int r = 3; C copy() { return this; } string m(bool b, C& o) { try { " + filled(use, pick) + " } catch (e) { return to_string(e); } return \"written\"; } } " + made + "`${a.m(true, o)}, ${a.r}`",
						    "Cannot pass non-lvalue to reference parameter 'c' of " + callee + ", 3", filled(use, pick) + " " + made);
					}
				}
			}
			all("auto f = [](shared_ptr<C> c) { c.r = 7; }; class C { int r = 3; void m(bool b, C& o) { f(b ? this : o.next); } shared_ptr<C> next; } auto a = make_shared<C>(); C o; o.next = make_shared<C>(); a.m(true, o); a.m(false, o); `${a.r} ${o.next.r}`", "7 7", "a handle parameter");
		});

		test("a_conditional_beside_a_call_that_hands_back_a_reference", [this]() {
			const std::string classes = R"JS(
				void put(C& c) { c.r = 7; }
				class C {
					int r = 3; shared_ptr<C> next; C() {} C(int v) { r = v; }
					C& self() { return this; } C& plus(int by) { return this; } C copy() { return this; } static C& pass(C& c) { return c; } C& operator()(int a, int b) { return this; }
				}
				class S { C c = C(4); array<C> cells = [C(4)]; map<string, C> named = {"k": C(4)}; S& me() { return this; } C& operator()(int at) { return cells[at]; } C& at(int i) { return cells[i]; } }
				class Box<T> { T held = T(4); T& get() { return held; } Box<T>& me() { return this; } }
				namespace N { C& pass(C& c) { return c; } class Z { static C& pass(C& c) { return c; } } }
				C late(4);
			)JS";
			struct arm { const char *holder, *parameter, *names, *text, *at; };
			const std::vector<arm> arms{
				{ "C h(4);", "C& o", "", "o.self()", "h.r" }, { "C h(4);", "C& o", "", "o.self().plus(1).self()", "h.r" }, { "C h(4);", "C& o", "C& q = o;", "q.self()", "h.r" },
				{ "C h(4);", "C& o", "auto& q = o;", "q.self()", "h.r" }, { "C h(4);", "C& o", "", "o(1, 2)", "h.r" }, { "C h(4);", "C& o", "", "C::pass(o)", "h.r" },
				{ "C h(4);", "C& o", "", "N::pass(o)", "h.r" }, { "C h(4);", "C& o", "", "N::Z::pass(o)", "h.r" }, { "C h(4);", "C& o", "", "late.self()", "late.r" },
				{ "auto h = make_shared<C>(4);", "shared_ptr<C> o", "", "o.self()", "h.r" }, { "C h; h.next = make_shared<C>(4);", "C& o", "", "o.next.self()", "h.next.r" },
				{ "S h;", "S& o", "", "o.c.self()", "h.c.r" }, { "S h;", "S& o", "", "o.cells[0].self()", "h.cells[0].r" }, { "S h;", "S& o", "", "o.cells.back()", "h.cells[0].r" },
				{ "S h;", "S& o", "", "o.named.get(\"k\")", "h.named[\"k\"].r" }, { "S h;", "S& o", "", "o.named[\"k\"].self()", "h.named[\"k\"].r" }, { "S h;", "S& o", "", "o(0)", "h.cells[0].r" },
				{ "S h;", "S& o", "", "o.me().me()(0)", "h.cells[0].r" }, { "S h;", "S& o", "", "o.me().at(0).self()", "h.cells[0].r" },
				{ "array<C> h = [C(4)];", "array<C>& o", "", "o.front()", "h[0].r" }, { "array<C> h = [C(4)];", "array<C>& o", "auto& q = o;", "q.back()", "h[0].r" }, { "array<C> h = [C(4)];", "array<C>& o", "", "o[0].self()", "h[0].r" },
				{ "map<string, C> h = {\"k\": C(4)};", "map<string, C>& o", "", "o.get(\"k\")", "h[\"k\"].r" }, { "Box<C> h;", "Box<C>& o", "", "o.get()", "h.held.r" }, { "Box<C> h;", "Box<C>& o", "", "o.me().get()", "h.held.r" },
			};
			for (const arm& a : arms) {
				for (const bool last : { true, false }) {
					const std::string pick = last ? "(b ? p : " + std::string(a.text) + ")" : "(!b ? " + std::string(a.text) + " : p)", names = a.names, takes = "(bool b, C& p, " + std::string(a.parameter) + ") { " + names + " ";
					const std::string source = classes + "C& give" + takes + "return " + pick + "; } void returned" + takes + "give(b, p, o).r = 7; } void typed" + takes + "C& t = " + pick + "; t.r = 7; } void open" + takes + "var& t = " + pick +
						"; t.r = 7; } void deduced" + takes + "auto& t = " + pick + "; t.r = 7; } void given" + takes + "put(" + pick + "); } void cast_to" + takes + "cast<C&>(" + pick + ").r = 7; } void part_named" + takes + "int& n = " + pick +
						".r; n = 7; } void stored" + takes + pick + ".r = 7; } void taken" + takes + "C t = " + pick + "; t.r = 100; var u = " + pick + "; u.r = 100; array<C> xs = [" + pick + "]; xs[0].r = 100; }\n";
					const std::string at = a.at;
					std::string calls = "C a; " + std::string(a.holder) + " string said = \"\"; ", expected;
					for (const char* way : { "returned", "typed", "open", "deduced", "given", "cast_to", "part_named", "stored", "taken" }) {
						const std::string call = std::string(way) + "(";
						calls += "a.r = 3; " + at + " = 4; " + call + "true, a, h); said += `${a.r}${" + at + "} `; a.r = 3; " + call + "false, a, h); said += `${a.r}${" + at + "}|`; ";
						expected += std::string(way) == "taken" ? "34 34|" : "74 37|";
					}
					all(source + calls + "said", expected, std::string(a.text) + " of " + a.parameter + (last ? "" : ", the first arm"));
				}
			}
			// its own members beside a parameter, whether or not a derived class overrides them
			const std::string ends = "a.pick(true, b).r = 7; string first = `${a.r} ${b.r}`; a.pick(false, b).r = 8; `${first}, ${a.r} ${b.r}`";
			all("class C { int r = 3; C& self() { return this; } C& pick(bool b, C& o) { return b ? self() : o.self(); } } class D : C { C& self() override { return this; } } D a; D b; " + ends, "7 3, 7 8", "an override that hands one back too");
			all("namespace N { class C { int r = 3; } C& pass(C& c) { return c; } C& pick(bool b, C& p, C& o) { return b ? p : pass(o); } } N::C a; N::C b; N::pick(true, a, b).r = 7; string first = `${a.r} ${b.r}`; N::pick(false, a, b).r = 8; `${first}, ${a.r} ${b.r}`",
			    "7 3, 7 8", "a namespace's function by its bare name");
			all("class C { int r = 3; C& self() { return this; } } C& pick(bool b, C& p) { return b ? p : last.self(); } C a; C last; pick(true, a).r = 7; string first = `${a.r} ${last.r}`; pick(false, a).r = 8; `${first}, ${a.r} ${last.r}`", "7 3, 7 8", "a program variable declared below");
			// what the program or a namespace declares, above the function or below it
			struct place { std::string space, above, text, at, below; };
			for (const place& p : std::vector<place>{
				{ "", "", "hs[0].self()", "hs[0].r", "array<C> hs = [C()];" }, { "", "", "hs.back()", "hs[0].r", "array<C> hs = [C()];" }, { "", "", "h.self()", "h.r", "shared_ptr<C> h = make_shared<C>();" }, { "", "", "N::x.self()", "N::x.r", "namespace N { C x; }" },
				{ "N", "C x;", "x", "N::x.r", "" }, { "N", "", "x", "N::x.r", "C x;" }, { "N", "C x;", "x.self()", "N::x.r", "" }, { "N", "", "x.self()", "N::x.r", "C x;" }, { "N", "C x;", "N::x.self()", "N::x.r", "" },
				{ "N", "C x; C& give() { return x; }", "give()", "N::x.r", "" }, { "N", "", "give().self()", "N::x.r", "C x; C& give() { return x; }" }, { "N", "C x; auto give = []() -> C& { return x; };", "give()", "N::x.r", "" },
				{ "N", "array<C> xs = [C()];", "xs[0]", "N::xs[0].r", "" }, { "N", "array<C> xs = [C()];", "xs.back()", "N::xs[0].r", "" }, { "M::N", "C x; C& give() { return x; }", "give()", "M::N::x.r", "" },
			}) {
				const std::string text = p.above + " C& pick(bool b, C& p) { return b ? p : " + p.text + "; } int& part(bool b, C& p) { return (b ? p : " + p.text + ").r; } " + p.below, at = p.at, space = p.space.empty() ? "" : p.space + "::";
				all("class C { int r = 3; C& self() { return this; } } " + (space.empty() ? text : "namespace " + p.space + " { " + text + " }") + " C a; " + space + "pick(true, a).r = 7; string first = `${a.r} ${" + at + "}`; " + space + "pick(false, a).r = 8; " +
				    space + "part(true, a) += 1; " + space + "part(false, a) += 2; `${first}, ${a.r} ${" + at + "}`", "7 3, 8 10", p.text + " in '" + p.space + "'" + (p.below.empty() ? "" : ", declared below"));
			}
			// one that hands back a value is no lvalue, whichever arm is picked
			const std::string both = "string said = \"\"; C a; for (bool b : [true, false]) { try { f(b, a, h).r = 7; } catch (e) { said += to_string(e) + \"|\"; } } `${said}${a.r}`";
			const std::string refused = "Function with reference return type must return an lvalue reference";
			for (const auto& [text, holder] : std::vector<std::pair<std::string, std::string>>{ { "C& f(bool b, C& p, C& o) { return b ? p : o.copy(); }", "C h;" }, { "C& f(bool b, C& p, C& o) { return b ? p : o.self().copy(); }", "C h;" },
			         { "class V { C operator()(int a) { return C(); } } C& f(bool b, C& p, V& o) { return b ? p : o(1); }", "V h;" }, { "namespace M { C made(C& c) { return c; } } C& f(bool b, C& p, C& o) { return b ? p : M::made(o); }", "C h;" },
			         { "namespace M { C made(C& c) { return c; } C& pick(bool b, C& p, C& o) { return b ? p : made(o); } } C& f(bool b, C& p, C& o) { return M::pick(b, p, o); }", "C h;" }, { "C& f(bool b, C& p, C& o) { return b ? p : below.copy(); } C below;", "C h;" } }) {
				all(classes + text + " " + holder + " " + both, refused + "|" + refused + "|3", text);
			}
			// the declared class says what it hands back: an override that hands back a value raises where it runs
			for (const auto& [holder, said] : std::vector<std::pair<std::string, std::string>>{ { "B h; ", "7" }, { "E h; ", refused + "|7" } }) {
				all(classes + "class B { C at; C& part() { return at; } } class E : B { C part() override { return at; } } C& f(bool b, C& p, B& o) { return b ? p : o.part(); } " + holder + both, said, "an override that hands back a value, " + holder);
			}
			// a const the arm starts from is refused at load as before
			for (const char* use : { "C& t = b ? p : o.self(); t.r = 7;", "put(b ? p : o.self());", "cast<C&>(b ? p : o.self()).r = 7;", "(b ? p : o.self()).r = 7;", "put(b ? p : o(1, 2));", "put(b ? p : o.self().self());", "put(b ? p : N::pass(o));" }) {
				for (const which w : { which::interp, which::vm }) {
					const std::string said = run(w, classes + "void f(bool b, C& p, const C& o) { " + use + " } C a; C h(4); f(true, a, h); f(false, a, h); `${a.r} ${h.r}`");
					check(said.starts_with("throw:") && said.find("const") != std::string::npos, std::string(use) + " of a const: " + said);
				}
			}
		});

		test("a_conditional_beside_a_call_of_what_an_earlier_execute_declared", [this]() {
			const std::string classes = R"JS(
				class C {
					int r = 3; shared_ptr<C> next; C() {} C(int v) { r = v; }
					C& self() { return this; } C copy() { return this; } static C& pass(C& c) { return c; } C& operator()(int a) { return this; }
				}
				class S { C c = C(4); array<C> cells = [C(4)]; C& at(int i) { return cells[i]; } C& operator[](int i) { return cells[i]; } S& me() { return this; } }
				class D : C { D() : super(4) {} C& self() override { return this; } }
				class Box<T> { T held = T(4); T& get() { return held; } }
				namespace N { C& pass(C& c) { return c; } S& through(S& s) { return s; } }
				C& give(C& c) { return c; } S& through(S& s) { return s; } void put(C& c) { c.r = 7; }
				Box<C> made; C late(4);
			)JS";
			struct arm { const char *holder, *parameter, *text, *at; };
			for (const arm& a : std::vector<arm>{
				{ "C h(4);", "C& o", "o.self()", "h.r" }, { "auto h = make_shared<C>(4);", "shared_ptr<C> o", "o.self()", "h.r" }, { "C h; h.next = make_shared<C>(4);", "C& o", "o.next.self()", "h.next.r" },
				{ "C h(4);", "C& o", "o.self().self()", "h.r" }, { "C h(4);", "C& o", "o(1)", "h.r" }, { "C h(4);", "C& o", "C::pass(o)", "h.r" }, { "C h(4);", "C& o", "N::pass(o)", "h.r" }, { "C h(4);", "C& o", "give(o)", "h.r" },
				{ "C h(4);", "C& o", "give(o).self()", "h.r" }, { "C h(4);", "C& o", "late.self()", "late.r" }, { "D h;", "D& o", "o.self()", "h.r" }, { "D h;", "C& o", "o.self()", "h.r" },
				{ "S h;", "S& o", "o.c.self()", "h.c.r" }, { "S h;", "S& o", "o.at(0)", "h.cells[0].r" }, { "S h;", "S& o", "o.at(0).self()", "h.cells[0].r" }, { "S h;", "S& o", "o.me().at(0)", "h.cells[0].r" },
				{ "S h;", "S& o", "o.cells.back()", "h.cells[0].r" }, { "S h;", "S& o", "o.cells[0].self()", "h.cells[0].r" }, { "S h;", "S& o", "o[0].self()", "h.cells[0].r" }, { "S h;", "S& o", "through(o).at(0)", "h.cells[0].r" },
				{ "S h;", "S& o", "N::through(o).at(0)", "h.cells[0].r" }, { "array<C> h = [C(4)];", "array<C>& o", "o.back()", "h[0].r" }, { "Box<C> h;", "Box<C>& o", "o.get()", "h.held.r" },
			}) {
				const std::string takes = "(bool b, C& p, " + std::string(a.parameter) + ") { ", pick = "(b ? p : " + std::string(a.text) + ")", at = a.at;
				const std::string uses = "C& give_back" + takes + "return " + pick + "; } void returned" + takes + "give_back(b, p, o).r = 7; } void typed" + takes + "C& t = " + pick + "; t.r = 7; } void given" + takes + "put(" + pick +
					"); } void cast_to" + takes + "cast<C&>(" + pick + ").r = 7; } void taken" + takes + "C t = " + pick + "; t.r = 100; } 0";
				std::string calls = "C a; " + std::string(a.holder) + " string said = \"\"; ", expected;
				for (const char* way : { "returned", "typed", "given", "cast_to", "taken" }) {
					const std::string call = std::string(way) + "(";
					calls += "a.r = 3; " + at + " = 4; " + call + "true, a, h); said += `${a.r}${" + at + "} `; a.r = 3; " + call + "false, a, h); said += `${a.r}${" + at + "}|`; ";
					expected += std::string(way) == "taken" ? "34 34|" : "74 37|";
				}
				all_steps({ classes + "0", uses, calls + "said" }, "0|0|" + expected + "|", std::string(a.text) + " of " + a.parameter);
			}
			// this unit's class over a base of the earlier one: its bare method, an inherited field, a base's method
			const std::string ends = "string first = `${a.r} ${d.r}`; d.pick(false, a).r = 8; `${first}, ${a.r} ${d.r}`";
			all_steps({ classes + "0", "class E : C { C& pick(bool b, C& p) { return b ? p : self(); } } C a; E d; d.pick(true, a).r = 7; " + ends }, "0|7 3, 7 8|", "an inherited method by its bare name");
			all_steps({ classes + "0", "class E : S { C& pick(bool b, C& p) { return b ? p : c.self(); } } C a; E d; d.pick(true, a).r = 7; string first = `${a.r} ${d.c.r}`; d.pick(false, a).r = 8; `${first}, ${a.r} ${d.c.r}`" }, "0|7 4, 7 8|", "an inherited field's method");
			all_steps({ classes + "0", "class E : C { } C& pick(bool b, C& p, E& o) { return b ? p : o.self(); } C a; E d; pick(true, a, d).r = 7; string first = `${a.r} ${d.r}`; pick(false, a, d).r = 8; `${first}, ${a.r} ${d.r}`" }, "0|7 3, 7 8|", "a base's method");
			const std::string refused = "Function with reference return type must return an lvalue reference";
			all_steps({ classes + "0", "C& f(bool b, C& p, C& o) { return b ? p : o.copy(); } 0", "string said = \"\"; C a; C h; for (bool b : [true, false]) { try { f(b, a, h).r = 7; } catch (e) { said += to_string(e) + \"|\"; } } said" }, "0|0|" + refused + "|" + refused + "||", "one that hands back a value");
		});

		// this.n returned costs and names what n does: another class of receiver, a property over the field, a temporary and a popped element go as before
		test("a_t_ref_function_returns_a_field_of_this_as_its_bare_name", [this]() {
			all(R"JS(
				string log = ""; string said_all = "";
				class D { public: int n = 4; D() {} D(int v) { n = v; } ~D() { if (n > 900) { log += "~" + to_string(n) + " "; } } };
				class E { public: int n = 4; };
				class In { public: D one = D(1); };
				class Row { public: int pad = 0; int n = 1; D one = D(2); In in; string s = "s"; var any = 3; shared_ptr<D> held = make_shared<D>(6); array<int> xs = [1, 2]; math::vec2 at = math::vec2(1.0, 2.0); int m = 8; E plain;
					E& plain_this() { return this.plain; }
					int& n_this() { return this.n; } int& n_bare() { return n; } D& one_this() { return this.one; } D& one_bare() { return one; } string& s_this() { return this.s; } var& any_this() { return this.any; } shared_ptr<D>& held_this() { return this.held; } D& pointed() { return this.held; } array<int>& xs_this() { return this.xs; } math::vec2& at_this() { return this.at; }
					int& pick(int k) { if (k == 0) { return this.n; } if (k == 1) { return this.one.n; } return k == 2 ? n : this.in.one.n; }
					int& deep() { return this.in.one.n; } int& two() { return this.one.n; } int& arm(bool c) { return c ? this.n : this.m; } int& cast_n() { return cast<int&>(this.n); } int& given(int& x = this.n) { return x; } int read() { return this.n_this() + this.n_bare(); } int& passed_on() { return this.n_this(); } auto lent() { return [&]() -> int& { return this.n; }; } }
				class Plain : Row { public: int more = 0; }
				class Got : Row { public: int away = 50; int _get_n() { log += "get "; return away; } }
				class Lent : Row { public: int away = 60; D far = D(61); In in_far; int& _get_n() { log += "n "; return away; } D& _get_one() { log += "one "; return far; } In& _get_in() { log += "in "; return in_far; } }
				class Shut : Row { public: int away = 70; int _get_n() { return away; } void _set_n(int v) { log += "set "; away = v; } }
				class Spare { public: int pad = 0; int n = 1; E plain; int& n_this() { return this.n; } E& plain_this() { return this.plain; } }
				string state(Row& r) { return `${r.n_bare()} ${r.one_bare().n} ${r.s} ${r.any} ${r.held_this().n} ${r.xs} ${r.at} ${r.m}`; }
				void told(string what, function<void()> f) { log = ""; string said = "ok"; try { f(); } catch (e) { said = to_string(e); } said_all += `${what}: ${said} ${log}|`; }
				void rows() {
					told("writes", []() { Row r; r.n_this() = 9; r.one_this().n = 10; r.s_this() += "!"; r.any_this() = "var"; r.pointed().n = 11; r.xs_this().push(3); r.at_this().x = 7.0; r.deep() = 12; r.two() += 1; log += state(r) + " " + to_string(r.in.one.n); });
					told("arms", []() { Row r; r.arm(true) = 20; r.arm(false) = 21; r.cast_n() += 1; r.given() += 1; r.passed_on() += 1; auto f = r.lent(); f() += 1; log += state(r) + " " + to_string(r.read()); });
					told("whole", []() { Row r; r.one_this() = D(30); r.held_this() = make_shared<D>(31); log += state(r); r.held_this() = null; r.held_this() = make_shared<D>(32); log += " " + to_string(r.held.n); });
					array<shared_ptr<Row>> all = [make_shared<Row>(), make_shared<Plain>(), make_shared<Got>(), make_shared<Lent>(), make_shared<Shut>()];
					for (int pass = 0; pass < 3; ++pass) { for (auto& r : all) {
						told("n", [&]() { r.n_this() += 1; log += to_string(r.n_this()); }); told("bare", [&]() { r.n_bare() += 1; log += to_string(r.n_bare()); }); told("one", [&]() { r.one_this().n += 1; log += to_string(r.one_this().n) + " " + to_string(r.one_bare().n); }); told("deep", [&]() { r.deep() += 1; log += to_string(r.deep()) + " " + to_string(r.two()); }); told("read", [&]() { log += to_string(r.read()); });
					} }
					told("popped", []() { array<Row> a = [Row(), Row()]; int& x = a[1].n_this(); a.pop(); x = 9; }); told("popped into", []() { array<Row> a = [Row(), Row()]; int& x = a[1].n_this(); int& y = a[1].deep(); Row out = a.pop(); x = 9; y = 8; log += to_string(out.n) + " " + to_string(out.in.one.n); });
					told("temporary", []() { int x = Row().n_this(); D& d = Row().one_this(); d.n = 901; log += to_string(x) + " " + to_string(d.n) + " "; }); told("handle gone", []() { shared_ptr<Row> h = make_shared<Row>(); int& x = h.n_this(); h = null; x = 9; });
					told("loop", []() { Row r; Plain p; int s = 0; for (int i = 0; i < 300; ++i) { s += r.n_this() + r.one_this().n + p.n_this(); r.n_this() = i % 7; p.one_this().n = i; s += p.one_this().n; } log += to_string(s); });
					told("ways", []() { Row r; Got g; int s = 0; for (int i = 0; i < 200; ++i) { r.pick(i % 4) = i; s += r.pick((i + 1) % 4) + r.pick(i % 4); int& x = r.pick((i + 2) % 4); x += 1; g.pick(1 + i % 3) += 1; } log += to_string(s) + " " + state(r) + " " + to_string(r.in.one.n) + " " + state(g); g.pick(0) = 1; });
					told("mixed loop", [&]() { int s = 0; for (int i = 0; i < 40; ++i) { auto& r = all[i % 2]; s += r.n_this() + r.one_this().n; r.n_this() = i; } log += to_string(s); }); told("mixed getters", [&]() { int s = 0; for (int i = 0; i < 4; ++i) { auto& r = all[i % 2 == 0 ? 0 : 3]; s += r.n_this() + r.one_this().n; r.n_this() = i; } log += to_string(s); });
					told("parallel", []() { array<int> out; for (int i = 0; i < 64; ++i) { out.push(0); } parallel_for (int i = 0; i < 64; ++i) { Spare r; r.n_this() = i; r.plain_this().n = 2; r.plain_this().n += 1; out[i] = r.n_this() + r.plain_this().n; } int s = 0; for (int v : out) { s += v; } log += to_string(s); });
				}
				rows(); string first = said_all; said_all = ""; rows();
				`${said_all == first} ${first}`
			)JS", R"JS(true writes: ok 9 11 s! var 11 [1, 2, 3] (7.0, 2.0) 8 12|arms: ok 24 2 s 3 6 [1, 2] (1.0, 2.0) 21 48|whole: ok 1 30 s 3 31 [1, 2] (1.0, 2.0) 8 32|n: ok 2|bare: ok 3|one: ok 3 3|deep: ok 2 3|read: ok 6|n: ok 2|bare: ok 3|one: ok 3 3|deep: ok 2 3|read: ok 6|n: Function with reference return type must return an lvalue reference get |bare: ok 2|one: ok 3 3|deep: ok 2 3|read: Function with reference return type must return an lvalue reference get |n: ok n n 61|bare: ok 2|one: ok one one 62 2|deep: ok in in one 2 62|read: ok n 63|n: Function with reference return type must return an lvalue reference |bare: ok 2|one: ok 3 3|deep: ok 2 3|read: Function with reference return type must return an lvalue reference |n: ok 4|bare: ok 5|one: ok 4 4|deep: ok 3 4|read: ok 10|n: ok 4|bare: ok 5|one: ok 4 4|deep: ok 3 4|read: ok 10|n: Function with reference return type must return an lvalue reference get |bare: ok 3|one: ok 4 4|deep: ok 3 4|read: Function with reference return type must return an lvalue reference get |n: ok n n 62|bare: ok 3|one: ok one one 63 2|deep: ok in in one 3 63|read: ok n 65|n: Function with reference return type must return an lvalue reference |bare: ok 3|one: ok 4 4|deep: ok 3 4|read: Function with reference return type must return an lvalue reference |n: ok 6|bare: ok 7|one: ok 5 5|deep: ok 4 5|read: ok 14|n: ok 6|bare: ok 7|one: ok 5 5|deep: ok 4 5|read: ok 14|n: Function with reference return type must return an lvalue reference get |bare: ok 4|one: ok 5 5|deep: ok 4 5|read: Function with reference return type must return an lvalue reference get |n: ok n n 63|bare: ok 4|one: ok one one 64 2|deep: ok in in one 4 64|read: ok n 67|n: Function with reference return type must return an lvalue reference |bare: ok 4|one: ok 5 5|deep: ok 4 5|read: Function with reference return type must return an lvalue reference |popped: Reference to a destroyed object |popped into: ok 9 8|temporary: Reference to a destroyed object |handle gone: Reference to a destroyed object |loop: ok 46643|ways: Function with reference return type must return an lvalue reference 39606 199 198 s 3 6 [1, 2] (1.0, 2.0) 8 199 68 69 s 3 6 [1, 2] (1.0, 2.0) 8get |mixed loop: ok 917|mixed getters: ok n one n n one n 240|parallel: ok 2208|)JS", "this.field returned");
		});

		// reset, use_count and the others a handle answers itself reach the handle a T& hands back, in a call's copied words as in its frame
		test("a_returned_handle_is_reset_and_counted_where_it_is_kept", [this]() {
			all(R"JS(
				class Thing { public: int n = 0; Thing(int v) { n = v; } };
				class Box { public: shared_ptr<Thing> one = make_shared<Thing>(9); array<shared_ptr<Thing>> all = [make_shared<Thing>(1)];
					shared_ptr<Thing>& own() { return one; } shared_ptr<Thing>& at(int i) { return all[i]; }
					bool drops() { one = make_shared<Thing>(5); own().reset(); return one == nullptr; } };
				bool loses(Box& b) { b.one = make_shared<Thing>(7); b.own().reset(); return b.one == nullptr; }
				Box b; int kept = 0; int counted = 0; int read = 0;
				for (int i = 0; i < 200; ++i) {
					if (!loses(b)) { ++kept; } if (!b.drops()) { ++kept; }
					b.one = make_shared<Thing>(i); shared_ptr<Thing> other = b.own();
					counted += b.own().use_count(); if (b.own().unique()) { ++kept; } read += b.own().n;
					b.all[0] = other; counted += b.at(0).use_count(); b.at(0).reset(); if (b.all[0] != nullptr) { ++kept; }
				}
				`${kept} ${counted} ${read}`
			)JS", "0 1000 19900", "a handle's own methods");
		});
	}
};

}

using reference_return_tests = jai::foundry::tests::reference_return_tests;
FOUNDRY_REGISTER(reference_return_tests)
