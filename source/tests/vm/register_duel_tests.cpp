#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/jaiscript_fwd.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>
#include <vector>
#include <utility>

// What ordinary code does at its calls and declarations and a benchmark's kernels do not: each case holds the registers to the interpreter's text
// and counts the calls that went the general way
namespace jai::foundry::tests {
class register_duel_tests : public suite {
public:
	register_duel_tests() : suite("Register Ordinary Code") {}

	void forge_tests() override {
		test("an_enum_given_by_value_binds_in_the_loop_as_an_int_does", [this]() {
			auto spelled = [](const std::string& declared, const std::string& type, const std::string& one, const std::string& two, const std::string& count) {
				std::string text = declared + R"(
					int taken(KIND k) { return k == TWO ? 2 : 1; }
					class C {
						int seen = 0;
						int own(KIND k, int by) { seen += by; return k == ONE ? by : 0; }
						int each(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += own(i % 3 == 0 ? ONE : TWO, i); } return s; }
					}
					int go(int n) {
						C c; int s = c.each(n); KIND held = TWO;
						for (int i = 0; i < n; ++i) { s += taken(ONE) + taken(held); held = i % 2 == 0 ? ONE : TWO; }
						return s + c.seen;
					}
					go(COUNT);
				)";
				for (const auto& [mark, value] : { std::pair<std::string, std::string>{ "KIND", type }, { "ONE", one }, { "TWO", two }, { "COUNT", count } }) {
					for (size_t at; (at = text.find(mark)) != std::string::npos;) { text.replace(at, mark.size(), value); }
				}
				return text;
			};
			for (const std::string declared : { "", "enum Kind { a, b }", "enum_flags Kind { a, b }" }) {
				auto general = [&](const std::string& count) { return declared.empty() ? agree(spelled(declared, "int", "4", "9", count)) : agree(spelled(declared, "Kind", "Kind::a", "Kind::b", count)); };
				check_eq(general("300"), general("600"), "only a site's first calls go the general way: " + declared);
			}
		});

		test("an_enum_parameter_refuses_and_converts_as_the_interpreter_has_it", [this]() {
			agree(R"(
				enum Kind { a, b, c }
				enum Other { x, y }
				enum_flags Mask { read, write, exec }
				string name(Kind k) { k = Kind::c; return `${k} ${reflect::type_name(k)}`; }
				string mask(Mask m) { m = m | Mask::exec; return `${m}`; }
				class Pick { string either(Kind k) { return `kind ${k}`; } string either(int k) { return `int ${k}`; } }
				string kept(Kind k) { function f = [&]() { k = Kind::b; }; f(); return `${k}`; }
				var give(int i) { switch (i) { case 0: return Kind::b; case 1: return 1; case 2: return Other::y; case 3: return Mask::write; case 4: return "b"; case 5: return Mask::read | Mask::write; default: return null; } }
				string run() {
					string r = ""; Pick p;
					for (int round = 0; round < 3; ++round) {
						Kind mine = Kind::a;
						r += name(mine) + `${mine};` + mask(Mask::read) + p.either(Kind::b) + p.either(1) + kept(Kind::a);
						for (int i = 0; i < 7; ++i) {
							var v = give(i);
							try { r += name(v); } catch (e) { r += `refused ${i}: ${e}`; }
							try { r += mask(v); } catch (e) { r += `refused ${i}: ${e}`; }
							try { r += p.either(v); } catch (e) { r += `refused ${i}: ${e}`; }
						}
					}
					return r;
				}
				run();
			)");
		});

		test("a_local_of_an_enum_type_takes_its_enums_value", [this]() {
			agree(R"(
				enum Kind { a, b, c }
				enum Other { x, y }
				enum_flags Mask { read, write, exec }
				Kind next(Kind k) { return k == Kind::a ? Kind::b : Kind::c; }
				var give(int i) { switch (i) { case 0: return Kind::b; case 1: return 1; case 2: return Other::y; case 3: return Mask::write; default: return null; } }
				string run() {
					string r = "";
					array<Kind> all = [Kind::a, Kind::b, Kind::c]; map<string, Kind> named = {"one": Kind::b};
					for (int i = 0; i < 6; ++i) {
						Kind k = Kind::b; Kind n = next(k); Kind e = all[i % 3]; Kind m = named["one"]; Mask f = Mask::read | Mask::exec; Mask g = Mask::write;
						r += `${k} ${n} ${e} ${m} ${f} ${g} ${reflect::type_name(k)} ${reflect::type_name(f)};`;
						k = n; m = Kind::c;
						r += `${k} ${named["one"]};`;
						function set = [&]() { e = Kind::a; }; set();
						try { Kind v = give(i); r += `${v};`; v = give(0); r += `${v};`; } catch (x) { r += `${x};`; }
						try { Mask v = give(i); r += `${v};`; } catch (x) { r += `${x};`; }
						int plain = give(1); r += `${e} ${plain};`;
					}
					return r;
				}
				run();
			)");
		});

		test("an_auto_over_a_handle_or_an_object_is_the_local_its_type_spells", [this]() {
			agree(R"(
				class P { int n = 0; P(int i) { n = i; } }
				class Q : P { Q(int i) : super(i) {} }
				class H { array<shared_ptr<P>> hs; array<P> ps; map<string, shared_ptr<P>> hm; map<string, P> pm; map<int, string> texts; map<string, int> ints; shared_ptr<P> none;
					H() { hs = [new P(1), new Q(2), null]; ps.push(P(3)); ps.push(P(4)); hm["a"] = new P(5); hm["b"] = null; pm["a"] = P(6); texts[1] = "one"; ints["x"] = 9; }
					shared_ptr<P> at(int i) { return hs[i]; }
					shared_ptr<P> of(string k) { return hm[k]; }
					P value(int i) { return ps[i]; }
					P entry(string k) { return pm[k]; }
					string text(int i) { return texts[i]; }
					int number(string k) { return ints[k]; }
				}
				var held(H& h) { return h.hs[1]; }
				string name(shared_ptr<P> p) { return p == null ? "null" : `${p.n}`; }
				string run() {
					string r = ""; H h; const H& c = h;
					for (int i = 0; i < 3; ++i) {
						auto a = h.hs[i]; r += name(a) + reflect::type_name(a);
						auto b = h.at(i); r += name(b); b = new P(20 + i); r += name(h.at(i));
						auto m = h.hm["a"]; m.n += 1; r += name(h.of("a")); auto z = h.hm["b"]; r += name(z); r += name(h.of("b"));
						auto p = h.ps[0]; p.n = 30; auto q = h.value(1); q.n = 31; auto s = h.pm["a"]; s.n = 32; auto t = h.entry("a"); t.n = 33;
						r += `${h.ps[0].n} ${h.ps[1].n} ${h.pm["a"].n} ${p.n} ${q.n} ${s.n} ${t.n};`;
						auto text = h.texts[1]; text += "!"; r += text + h.text(1); auto number = h.ints["x"]; number += 1; r += `${number} ${h.number("x")};`;
						auto same = a; r += same == a ? "same;" : "other;"; const auto fixed = a; r += name(fixed); auto fresh = P(40 + i); fresh.n += 1; r += `${fresh.n};`;
						var v = held(h); auto from = v; r += name(from) + reflect::type_name(from);
						try { from = held(h); r += "kept;"; } catch (e) { r += `${e};`; }
						auto far = c.hs[0]; r += name(far);
						try { auto lost = h.hm["zz"]; r += name(lost); } catch (e) { r += `${e};`; }
						try { r += h.text(7); } catch (e) { r += `${e};`; }
						try { r += name(h.at(9)); } catch (e) { r += `${e};`; }
					}
					return r;
				}
				run();
			)");
		});

		test("an_element_returned_or_declared_ends_with_its_last_owner", [this]() {
			agree(R"(
				string log = "";
				class P { int n = 0; P(int i) { n = i; } ~P() { log += `~${n} `; } }
				class H { array<shared_ptr<P>> hs; map<string, shared_ptr<P>> hm; H() { hs = [new P(1), new P(2)]; hm["a"] = new P(3); }
					shared_ptr<P> at(int i) { return hs[i]; } shared_ptr<P> of(string k) { return hm[k]; } void drop() { hs.clear(); hm.clear(); } }
				array<shared_ptr<P>> made(int i) { return [new P(i), new P(i + 1)]; }
				map<string, shared_ptr<P>> named(int i) { return {"a": new P(i), "b": new P(i + 1)}; }
				shared_ptr<P> first(int i) { return made(i)[0]; }
				shared_ptr<P> second(int i) { return named(i)["b"]; }
				void run() {
					for (int i = 0; i < 2; ++i) {
						H h; auto a = h.at(0); auto b = h.hm["a"]; auto c = h.hs[1]; auto d = h.of("a"); h.drop(); log += `dropped ${a.n} ${b.n} ${c.n} ${d.n};`;
						auto e = made(10)[1]; log += `made ${e.n};`; auto f = named(20)["a"]; log += `named ${f.n};`;
						auto g = first(30); auto k = second(40); log += `${g.n} ${k.n};`;
						a = null; log += "a;"; b = null; log += "b;"; d = null; log += "d;";
					}
				}
				run();
				log;
			)");
		});

		test("an_operator_a_script_adds_still_sees_what_a_returned_element_names", [this]() {
			agree(R"(
				class V { int n = 0; V(int i) { n = i; } string to_string() { return `v${n}`; } }
				class H { array<V> vs; map<int, V> vm; array<var> any; H() { vs = [V(1), V(2)]; vm[1] = V(3); any = [1, "two", V(4), 2.5]; }
					string text(int i) { return vs[i]; } string named(int i) { return vm[i]; } string loose(int i) { return any[i]; } int whole(int i) { return any[i]; } }
				string run() {
					string r = ""; H h;
					for (int i = 0; i < 4; ++i) {
						try { r += h.text(i % 2); } catch (e) { r += `${e};`; }
						try { r += h.named(1); } catch (e) { r += `${e};`; }
						try { r += h.loose(i); } catch (e) { r += `${e};`; }
						try { r += `${h.whole(i)}`; } catch (e) { r += `${e};`; }
					}
					return r;
				}
				run();
			)");
		});

		test("a_returned_element_outlives_the_container_that_ends_with_the_return", [this]() {
			agree(R"(
				string log = "";
				class P { int n = 0; P(int i) { n = i; } ~P() { log += `~${n} `; } }
				class C { int n = 0; C(int i) { n = i; } C(const C& o) { n = o.n + 100; log += `copy${o.n} `; } ~C() { log += `~C${n} `; } }
				shared_ptr<P> local_at(int i) { array<shared_ptr<P>> mine = [new P(1), new P(2)]; return mine[i]; }
				shared_ptr<P> local_of(string k) { map<string, shared_ptr<P>> mine = {"a": new P(3), "b": new P(4)}; return mine[k]; }
				string local_text(int i) { array<string> mine = ["one", "two"]; return mine[i]; }
				string local_named(string k) { map<string, string> mine = {"a": "first", "b": "second"}; return mine[k]; }
				C local_value(int i) { array<C> mine; mine.push(C(5)); mine.push(C(6)); return mine[i]; }
				C local_entry(int k) { map<int, C> mine; mine[1] = C(7); return mine[k]; }
				class H { array<C> cs; map<int, C> cm; H() { cs.push(C(8)); cm[1] = C(9); } C at(int i) { return cs[i]; } C of(int k) { return cm[k]; } }
				shared_ptr<P> held_in(array<shared_ptr<P>> given, int i) { return given[i]; }
				weak_ptr<P> watched(array<shared_ptr<P>>& given, int i) { return given[i]; }
				coroutine shared_ptr<P> each(int n) { array<shared_ptr<P>> mine = [new P(20), new P(21), new P(22)]; for (int i = 0; i < n; ++i) { yield mine[i]; } }
				coroutine string spelled() { array<string> mine = ["x", "y"]; for (int i = 0; i < 2; ++i) { yield mine[i]; } }
				coroutine C copies() { array<C> mine; mine.push(C(30)); for (int i = 0; i < 1; ++i) { yield mine[i]; } }
				void run() {
					H h;
					for (int i = 0; i < 3; ++i) {
						log += `|${local_at(i % 2).n} ${local_of("b").n} ${local_text(i % 2)} ${local_named("a")};`;
						C a = local_value(i % 2); C b = local_entry(1); C c = h.at(0); C d = h.of(1); auto e = h.at(0); e.n = 1; log += `${a.n} ${b.n} ${c.n} ${d.n} ${e.n} ${h.cs[0].n} ${h.cm[1].n};`;
						log += `${held_in([new P(10), new P(11)], 1).n};`;
						array<shared_ptr<P>> kept = [new P(12)]; auto w = watched(kept, 0); log += w.expired() ? "gone;" : "live;"; kept.clear(); log += w.expired() ? "gone;" : "live;";
						for (auto p : each(2 + i % 2)) { log += `y${p.n};`; } for (auto s : spelled()) { log += s; } for (auto v : copies()) { log += `v${v.n};`; }
					}
				}
				run();
				log;
			)");
		});

		test("a_reference_to_a_field_of_the_receiver_is_made_at_its_slot", [this]() {
			agree(R"(
				enum Kind { a, b }
				class Item { int n = 0; Item(int i) { n = i; } }
				class Base { int count = 1; string label = "base"; int& counted() { return count; } string& named() { return label; } }
				class Box : Base {
					array<shared_ptr<Item>> held; map<string, int> feats; Item own = Item(3); shared_ptr<Item> maybe; Kind kind = Kind::a; var loose = 4; float rate = 0.5;
					Box() { held = [new Item(1), new Item(2)]; feats["x"] = 1; }
					array<shared_ptr<Item>>& hand() { return held; } map<string, int>& traits() { return feats; } Item& item() { return own; } shared_ptr<Item>& perhaps() { return maybe; }
					Kind& sort() { return kind; } var& any() { return loose; } auto& speed() { return rate; } array<shared_ptr<Item>>& through() { return hand(); }
					int& inherited() { return count; } int local() { int& c = inherited(); c += 1; return count; }
				}
				int& of(Box& b) { return b.counted(); }
				string run() {
					string r = ""; Box b; auto p = new Box(); Box other;
					for (int i = 0; i < 4; ++i) {
						b.hand().push(new Item(10 + i)); r += `${b.hand().size()} ${b.hand()[i].n} ${b.held.size()};`;
						b.traits()["k"] = i; b.traits()["x"] += 1; r += `${b.feats["x"]} ${b.traits().size()} ${b.traits().get("k", 9)};`;
						b.item().n += 5; b.item() = Item(i); r += `${b.own.n};`;
						r += b.perhaps() == null ? "null;" : `${b.perhaps().n};`; b.perhaps() = new Item(i);
						b.sort() = Kind::b; r += `${b.sort()} ${b.kind};`; b.any() = i % 2 == 0 ? "text" : 5; r += `${b.any()};`; b.speed() += 1; r += `${b.rate};`;
						b.counted() += 2; of(b) += 1; b.named() += "!"; r += `${b.count} ${b.named()} ${b.local()} ${b.inherited()};`;
						int& kept = b.counted(); kept = 100 + i; r += `${b.count};`; other = b; other.counted() = 1; r += `${b.counted()} ${other.count};`;
						p.counted() += 1; r += `${p.count} ${b.through().size()} ${p.through().size()};`; b.through().clear(); r += `${b.hand().empty()};`; b.held = [new Item(1), new Item(2), new Item(3), new Item(4), new Item(5)];
						auto copy = b.hand(); copy.clear(); r += `${b.hand().size()};`; auto& same = b.hand(); same.pop(); r += `${b.held.size()};`;
						try { b.counted() = give(i); r += `${b.count};`; } catch (e) { r += `${e};`; }
					}
					return r;
				}
				var give(int i) { switch (i) { case 0: return "text"; case 1: return 2.5; case 2: return Kind::b; default: return null; } }
				run();
			)");
		});

		test("a_reference_whose_object_is_gone_raises_as_the_interpreter_has_it", [this]() {
			agree(R"(
				class Box { int n = 1; array<int> all; Box() { all = [1, 2]; } int& number() { return n; } array<int>& list() { return all; } }
				class Holder { shared_ptr<Box> box; Holder() { box = new Box(); } int& deep() { return box.number(); } array<int>& far() { return box.list(); } void let_go() { box = null; } }
				Box made() { return Box(); }
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						Holder h; h.deep() += 4; r += `${h.deep()} ${h.far().size()};`;
						int& kept = h.deep(); auto& list = h.far(); h.let_go();
						try { kept += 1; r += `${kept};`; } catch (e) { r += `${e};`; }
						try { list.push(3); r += `${list.size()};`; } catch (e) { r += `${e};`; }
						try { r += `${h.deep()};`; } catch (e) { r += `${e};`; }
						r += `${made().list().size()} ${made().number()};`;
					}
					return r;
				}
				run();
			)");
		});

		test("a_reference_to_a_field_of_a_receiver_that_ends_or_is_reassigned", [this]() {
			agree(R"(
				string log = "";
				class Box { array<int> cards; int n = 0; Box(int i) { n = i; cards = [i, i + 1, i + 2]; } ~Box() { log += `~${n} `; } array<int>& hand() { return cards; } int& number() { return n; } }
				class Seat { shared_ptr<Box> me; Box own = Box(50); Seat() { me = new Box(1); } int swap_in(int i) { me = new Box(10 * i); own = Box(60 + i); return 1; } int shrink() { me.hand().pop(); return 2; } int clear() { me.hand().clear(); return 0; } }
				Box make(int i) { return Box(i); }
				shared_ptr<Box> fresh(int i) { return new Box(i); }
				void run() {
					for (int i = 1; i < 4; ++i) {
						log += `|${make(i).hand().size()} ${make(i).number()} ${fresh(i).number()} ${fresh(i).hand().size()};`;
						try { log += `${make(i).hand()[1]};`; } catch (e) { log += `${e};`; }
						try { log += `${fresh(i).hand()[2]};`; } catch (e) { log += `${e};`; }
						try { int one = make(i).hand()[1]; log += `${one};`; } catch (e) { log += `${e};`; }
						try { make(i).hand()[1] = 4; make(i).number() += 4; make(i).hand().push(i); log += "stored;"; } catch (e) { log += `${e};`; }
						try { int total = 0; for (auto c : make(i).hand()) { total += c; } log += `${total};`; } catch (e) { log += `${e};`; }
						try { auto copied = make(i).hand(); copied.push(9); log += `${copied.size()};`; } catch (e) { log += `${e};`; }
						Seat s;
						try { log += `${s.me.hand()[s.swap_in(i)]};`; } catch (e) { log += `${e};`; }
						try { log += `${s.own.hand()[s.swap_in(i)]};`; } catch (e) { log += `${e};`; }
						try { s.me.hand()[s.swap_in(i)] = 77; log += `${s.me.hand()[1]};`; } catch (e) { log += `${e};`; }
						try { s.me.hand()[1] += s.swap_in(i); log += `${s.me.hand()[1]};`; } catch (e) { log += `${e};`; }
						try { int kept = s.me.hand()[s.swap_in(i)]; log += `${kept};`; } catch (e) { log += `${e};`; }
						try { log += `${s.me.hand()[s.shrink()]};`; } catch (e) { log += `${e};`; }
						try { log += `${s.me.hand()[s.clear()]};`; } catch (e) { log += `${e};`; }
						try { s.me.number() = s.swap_in(i); log += `${s.me.n};`; } catch (e) { log += `${e};`; }
					}
				}
				run();
				log;
			)");
		});

		test("a_reload_moves_or_drops_the_field_a_getter_names", [this]() {
			const std::string use = R"(
				string use(Box& x, int times) {
					string r = "";
					for (int i = 0; i < times; ++i) { x.hand().push(i); x.number() += 2; int& kept = x.number(); kept += 1; r += `${x.hand().size()} ${x.hand()[0]} ${x.number()} ${kept};`; }
					return r;
				}
			)";
			agree_steps({
				R"(class Box { array<int> cards = [7]; int n = 0; array<int>& hand() { return cards; } int& number() { return n; } } Box b;)" + use + "use(b, 3);",
				R"(class Box { string front = "f"; int more = 40; array<int> cards = [8]; int n = 0; array<int>& hand() { return cards; } int& number() { return n; } } use(b, 3);)",
				R"(class Box { int more = 40; array<int> cards = [8]; array<int>& hand() { return cards; } int& number() { return more; } } Box made; use(b, 3) + use(made, 1);)",
				R"(class Base { string pad = "p"; int n = 90; } class Box : Base { array<int> cards = [9]; array<int>& hand() { return cards; } int& number() { return n; } } Box made; use(b, 3) + use(made, 1);)",
				R"(int stand = 5; class Box { array<int> cards = [9]; array<int>& hand() { return cards; } int& number() { return stand; } } use(b, 3) + `${stand}`;)",
				R"(class Box { array<float> cards = [1.5]; int stand = 1; array<float>& hand() { return cards; } int& number() { return stand; } } use(b, 2);)",
				R"(class Box { array<int> cards = [3]; float n = 1.5; array<int>& hand() { return cards; } float& number() { return n; } } b.number() += 0.25; `${b.number()} ${b.hand().size()}`;)",
				"use(b, 2);"});
			agree_steps({
				R"(
					class Box { array<int> cards = [1, 2]; int n = 0; array<int>& hand() { return cards; } int& number() { return n; } int& moved(string text) { if (text != "") { again(text); } return n; } }
					Box b;
					string turn(Box& x, string text) {
						string r = "";
						for (int i = 0; i < 4; ++i) {
							int& kept = x.number(); auto& hand = x.hand();
							if (i == 2) { again(text); }
							try { kept += 1; r += `${kept} ${x.number()};`; } catch (e) { r += `${e};`; }
							try { hand.push(i); r += `${hand.size()} ${x.hand().size()};`; } catch (e) { r += `${e};`; }
							try { r += `${x.moved("")} ${x.moved(i == 1 ? text : "")};`; } catch (e) { r += `${e};`; }
						}
						return r;
					}
				)",
				R"(turn(b, "class Box { string pad = \"p\"; array<int> cards = [1, 2]; float rate = 1.5; int n = 0; array<int>& hand() { return cards; } int& number() { return n; } int& moved(string text) { if (text != \"\") { again(text); } return n; } }");)",
				R"(turn(b, "class Box { int other = 70; array<int> cards = [1, 2]; array<int>& hand() { return cards; } int& number() { return other; } int& moved(string text) { return other; } }");)"});
		});

		test("a_static_an_instance_method_names_is_its_classs_unless_the_receiver_takes_the_name", [this]() {
			agree(R"(
				int cap = 1; int past = 3;
				class Base { protected: static string word = "base"; public: static int shared = 100; }
				class B : Base {
					const int LIMIT = 8; const float RATE = 1.5; static int cap = 8; static array<int> table = [1, 2, 3]; static var loose = 1; static function<int(int)> twice = (int x) => x * 2;
					int _get_cap() { return 99; }
					int limit() { return LIMIT; } float rate() { return RATE * 2; } int m() { return cap; } int g() { return ::cap; } bool under(int n) { return n < LIMIT && n < cap; }
					void add() { cap += 1; ++cap; cap--; shared += 2; past += 1; } void put(int v) { cap = v; loose = v % 2 == 0 ? "even" : v; word += "!"; }
					int sum() { int s = 0; for (int i = 0; i < table.size(); ++i) { s += table[i]; if (i == 1) { table = [5, 6, 7, 8]; } } table[0] += 1; return s; }
					string all() { return `${word} ${shared} ${loose} ${twice(cap)} ${past}`; }
				}
				class D : B { int k = 0; int own() { return cap + LIMIT; } }
				class F : B { int cap = 50; int own() { return cap + LIMIT; } }
				class S : B { static int cap = 70; int own() { return cap + LIMIT; } }
				string turn(B& b, int i) { b.add(); string r = `${b.limit()} ${b.rate()} ${b.m()} ${b.g()} ${b.under(5 + i)} ${b.sum()} ${b.all()};`; b.put(20 + i); return r + `${b.m()} ${B::cap};`; }
				string run() {
					string r = ""; B b; D d; F f; S s;
					for (int i = 0; i < 4; ++i) { r += turn(b, i) + turn(d, i) + turn(f, i) + turn(s, i) + `${d.own()} ${f.own()} ${s.own()} ${f.cap} ${S::cap};`; }
					return r;
				}
				run() + run();
			)");
		});

		test("a_reload_changes_a_static_an_instance_method_names", [this]() {
			const std::string use = R"(string use(Box& x, int times) { string r = ""; for (int i = 0; i < times; ++i) { r += `${x.limit()} ${x.bump()};`; } return r; })";
			agree_steps({
				R"(int LIMIT = 1000; class Box { const int LIMIT = 8; static int count = 0; int limit() { return LIMIT; } int bump() { count += LIMIT; return count; } } Box b;)" + use + "use(b, 3);",
				R"(class Box { const int LIMIT = 9; static int count = 0; int limit() { return LIMIT; } int bump() { count += LIMIT; return count; } } use(b, 3);)",
				R"(class Box { const float LIMIT = 2.5; static float count = 0.0; float limit() { return LIMIT; } float bump() { count += LIMIT; return count; } } use(b, 3);)",
				R"(class Box { int count = 1; int limit() { return LIMIT; } int bump() { count += LIMIT; return count; } } use(b, 3);)",
				R"(class Box { int LIMIT = 5; int count = 1; int limit() { return LIMIT; } int bump() { count += LIMIT; return count; } } Box made; use(b, 3) + use(made, 2);)",
				R"(class Box { const int LIMIT = 6; static int count = 7; int limit() { return LIMIT; } int bump() { count += LIMIT; return count; } } class Deep : Box { int LIMIT = 60; } Deep deep; use(b, 2) + use(deep, 2) + use(b, 2);)",
				R"(class Deep : Box { int other = 60; } use(deep, 2) + use(b, 2);)"});
			agree_steps({
				R"(
					class Box { const int LIMIT = 8; static int count = 0; int limit() { return LIMIT; }
						string turn(string text) { string r = ""; for (int i = 0; i < 4; ++i) { count += LIMIT; if (i == 1) { again(text); } r += `${LIMIT} ${count} ${limit()};`; } return r; } }
					Box b;
				)",
				R"(b.turn("class Box { const int LIMIT = 9; static int count = 5; int limit() { return LIMIT; } string turn(string text) { return `${LIMIT}`; } }");)",
				R"(b.turn("");)"});
		});

		test("a_lambda_that_takes_nothing_is_made_as_one_with_an_empty_capture_list", [this]() {
			agree(R"(
				int bonus = 3; const int LIMIT = 2; int calls = 0;
				int twice(int n) { calls += 1; return n * 2; }
				class Item { int n = 0; Item(int i) { n = i; } bool big() { return n > 2; } }
				class Bag {
					array<shared_ptr<Item>> items; int least = 1; static int cap = 4;
					Bag(int n) { for (int i = 0; i < n; ++i) { items.push(new Item(i)); } }
					bool any_big() { return items.some(x => x.big()); }
					bool any_doubled() { return items.some(x => twice(x.n) > LIMIT * 2); }
					int with_bonus() { int s = 0; items.for_each(x => { s += x.n; }); auto add = (int x) => x + bonus; return add(s); }
					bool over_least() { return items.some(x => x.n > least); }
					bool over_cap() { return items.some(x => x.n > cap); }
					static int plain(int n) { auto f = (int x) => x + bonus; auto g = (int x) => x + cap; return f(n) + g(n); }
					function<int(int)> kept() { return (int x) => x + bonus; }
				}
				class Rich : Bag { int bonus = 100; Rich(int n) : super(n) {} }
				int outside(int n) { auto f = (int x) => twice(x) + bonus; auto g = (int x) => x + 1; return f(n) + g(n); }
				string run() {
					string r = ""; Bag none = Bag(0); Bag some = Bag(5); Rich rich = Rich(4);
					for (int i = 0; i < 4; ++i) {
						r += `${none.any_big()} ${some.any_big()} ${rich.any_big()} ${none.any_doubled()} ${some.any_doubled()} ${rich.any_doubled()};`;
						r += `${some.with_bonus()} ${rich.with_bonus()} ${none.with_bonus()} ${rich.with_bonus()};${some.over_least()} ${rich.over_least()} ${some.over_cap()} ${rich.over_cap()};`;
						r += `${Bag::plain(i)} ${outside(i)} ${calls};`;
						auto a = some.kept(); auto b = rich.kept(); auto c = some.kept(); r += `${a(1)} ${b(1)} ${c(1)} ${a == c} ${a == a};`;
						bonus += 1; rich.bonus += 10; some.least += 1; Bag::cap -= 1; r += `${a(1)} ${b(1)};`;
					}
					return r;
				}
				run() + run();
			)");
		});

		test("a_reload_gives_a_lambdas_name_to_its_class", [this]() {
			const std::string use = R"(string use(Box& x) { string r = ""; for (int i = 0; i < 3; ++i) { r += `${x.make()} ${x.any()};`; } return r; })";
			agree_steps({
				R"(int bonus = 3; class Base { int pad = 0; } class Box : Base { array<int> all = [1, 2]; int make() { auto f = (int x) => x + bonus; return f(1); } bool any() { return all.some(x => x > bonus); } } Box b;)" + use + "use(b);",
				R"(class Base { int pad = 0; int bonus = 50; } Box made; use(b) + use(made);)",
				R"(class Base { int pad = 0; } bonus = 0; Box made; use(b) + use(made);)",
				R"(class Base { static int bonus = 70; } use(b);)"});
		});

		test("a_builtins_first_callback_is_called_as_its_later_ones", [this]() {
			agree(R"(
				class Item { int n = 0; Item(int i) { n = i; } bool big() { return n > 1; } }
				int seen = 0;
				bool note(shared_ptr<Item> x) { seen = seen * 10 + x.n; return x.use_count() > 3; }
				bool grow(shared_ptr<Item>& x) { x = new Item(x.n + 5); return false; }
				string run() {
					array<shared_ptr<Item>> items = [new Item(1), new Item(2), new Item(3)]; string r = "";
					r += `${items.some(note)} ${seen} ${items.find(x => x.big()).n} ${items.find_index((shared_ptr<Item> x) => x.use_count() == 2)};`;
					auto kept = items[0]; r += `${items.some(x => x == kept)} ${items.every(x => x.n > 0)} ${array::filter(items, x => x.big()).size()};`;
					items.for_each(x => { x.n += 1; }); r += `${items[0].n} ${kept.n};`; items.some(grow); r += `${items[0].n} ${items[2].n};`;
					array<array<shared_ptr<Item>>> rows = [items, items]; r += `${rows.some(row => row.some(x => x.n > 3))} ${array::map(rows, row => row.size())};`;
					try { items.some(x => x.none()); } catch (e) { r += `${e};`; }
					r += `${items.remove_if(x => x.n > 2)} ${items.size()}`;
					return r;
				}
				run();
			)");
		});

		test("a_copy_rebinds_the_closures_its_closures_captured", [this]() {
			agree(R"(
				class Node {
					int v = 1; function<int()> f; function<int()> g; function<int()> h; function<int()> k; function<int()> m; coroutine<int> steps;
					coroutine int walk(int n) { for (int i = 0; i < n; ++i) { v += i; yield v; } }
					void arm() {
						f = [this]() { return v; }; auto inner = f; int z = 5; int y = 6; string t = "ab";
						g = [this, inner]() { return inner() * 10 + v; }; h = [inner]() { return inner(); }; k = [this, z, inner]() { return inner() * 10 + z; };
						m = [this, inner, z, y, t, first = g, last = k]() { return inner() * 1000000 + first() * 1000 + last() + z + y + t.size(); }; steps = walk(9);
					}
					int next() { int out = 0; steps.advance(out); return out; }
				}
				string run() {
					Node a; a.arm(); a.next(); a.next(); Node b = a; array<Node> all; all.push(a); all.push(b); b.v = 40; all[0].v = 100;
					string r = "";
					for (int i = 0; i < 3; ++i) {
						r += `${a.next()} ${b.next()} ${all[0].next()} ${all[1].next()};`;
						for (auto& n : all) { r += `${n.f()} ${n.g()} ${n.h()} ${n.k()} ${n.m()},`; }
						r += `${a.g()} ${a.m()} ${b.g()} ${b.h()} ${b.k()} ${b.m()};`;
					}
					return r;
				}
				run();
			)");
		});

		test("a_copy_rebinds_the_closures_bound_to_it_and_leaves_the_others", [this]() {
			agree(R"(
				class Shop { int n = 0; function<int()> tick() { return [this]() { n += 1; return n; }; } }
				class Part { int v = 1; function<int()> read; void arm() { read = [this]() { return v; }; } }
				class Event {
					int time = 0; function<int()> act; function<int()> own; Part part; array<function<int()>> many; map<string, function<int()>> named; array<Part> parts;
					void arm(int k) {
						own = [this, k]() { return time * 100 + k; };
						many.push(own); many.push(act); many.push([this]() { return part.v; });
						named["own"] = own; named["act"] = act; part.arm();
						for (int i = 0; i < k; ++i) { Part p; p.v = i; parts.push(p); parts[i].arm(); }
					}
					string show() {
						string r = `${time}:${act()} ${own()} ${part.read()} `;
						for (auto& f : many) { r += `${f()},`; }
						for (auto& [k, f] : named) { r += `${k}=${f()},`; }
						for (auto& p : parts) { r += `${p.read()};`; }
						return r;
					}
				}
				string run() {
					Shop shop; string r = "";
					for (int k : [0, 1, 3, 20]) {
						Event a; a.time = k + 1; a.act = shop.tick(); a.arm(k);
						array<Event> q; q.push(a); q.insert(0, a); Event b = a; Event c; c = a;
						a.time = 50; a.part.v = 60; b.time = 70; q[0].time = 80; q[1].part.v = 90; c.part.v = 95;
						if (k > 0) { a.parts[0].v = 7; b.parts[k - 1].v = 8; q[1].parts[0].v = 9; }
						r += `${a.show()} | ${b.show()} | ${c.show()} | ${q[0].show()} | ${q[1].show()}\n`;
						r += `${b.own == b.many[0]} ${b.own == a.own} ${b.act == a.act} ${b.named["own"] == b.own}\n`;
					}
					return r;
				}
				run();
			)");
		});

		test("a_level_without_initializers_constructs_as_one_with_them", [this]() {
			agree(R"(
				int made = 0; int tick() { made += 1; return made; }
				class Bare { int a; string s; Bare(int x, string t) : a(x), s(t) {} Bare() {} string show() { return `${a}${s}`; } }
				class Lit { int a = 4; string s = "lit"; array<int> v; Lit() {} Lit(int x) { a = x; } string show() { return `${a}${s}${v.size()}`; } }
				class Run { int a = tick(); int b; Run() {} string show() { return `${a},${b}`; } }
				class OnBare : Bare { OnBare() : super(3, "g") {} }
				class OnBareLit : Bare { int k = 7; string z = "z"; OnBareLit(int x) : super(x, "h"), k(x + 1) {} OnBareLit() {} string show() override { return super::show() + `${k}${z}`; } }
				class OnLit : Lit { int own; OnLit() : super(9) { own = a + 1; } string show() override { return super::show() + `${own}`; } }
				class OnOnLit : OnLit { OnOnLit() {} }
				class OnRun : Run { int c; OnRun() { c = a * 10; } string show() override { return super::show() + `,${c}`; } }
				class Other { int q = 6; Other() {} } class Two : Bare, Other { Two() : super(1, "two") {} string show() override { return super::show() + `${q}`; } }
				class Virt { int seen; Virt() { seen = kind(); } int kind() { return 1; } } class VirtD : Virt { int more; VirtD() { more = kind(); } int kind() override { return 2; } }
				class Bad { int a; ~Bad() { made += 100; } Bad() {} } class BadD : Bad { int b; BadD() { throw "no"; } }
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						r += `${Bare(i, "q").show()} ${Bare().show()} ${Lit().show()} ${Lit(i).show()} ${Run().show()} ${OnBare().show()} ${OnBareLit(i).show()} ${OnBareLit().show()};`;
						r += `${OnLit().show()} ${OnOnLit().show()} ${OnRun().show()} ${Two().show()} ${VirtD().seen}${VirtD().more} ${(new OnBare()).show()};`;
						try { BadD x; } catch (e) { r += `${e} ${made};`; }
					}
					return r;
				}
				run();
			)");
		});

		test("a_reload_gives_a_level_its_first_initializer", [this]() {
			const std::string use = R"(string use() { string r = ""; for (int i = 0; i < 3; ++i) { auto d = new D(i); r += `${d.a}${d.b};`; } return r; })";
			agree_steps({
				"class B { int a; B() {} } class D : B { int b; D(int x) : super() { b = x; } } " + use + " use();",
				"class B { int a = 5; B() {} } use();",
				"class D : B { int b = 8; D(int x) : super() {} } use();",
				"class B { int a; B() {} } class D : B { int b; D(int x) : super() { b = x; } } use();"});
		});

		test("a_callback_over_int_elements_computes_as_over_any_other", [this]() {
			agree(R"(
				var odd = (x) => x % 2 != 0; var by_last = (a, b) => a % 10 == b % 10 ? a < b : a % 10 < b % 10;
				string run() {
					string r = "";
					array<int> n = [31, -7, 12, 40, 5, 22, -13]; array<float> f = [2.5, -0.5, 1.25, 8.0]; array<var> v = [3, 9.5, 4, 1]; array<bool> flags = [true, false, true]; array<int> few = [19, 9, 28];
					r += `${array::sort(n, (a, b) => a % 10 < b % 10)};${array::sort(n, (a, b) => a > b)};${array::filter(n, x => x > 10)};${array::filter(n, x => 10 > x && (x & 1) == 1)};`;
					r += `${array::map(n, x => x % 7)};${array::map(n, x => -x)};${array::map(n, x => ~x)};${array::map(n, (x, i) => (x << i) ^ 3)};${n.reduce((s, x, i) => (s + x * i) % 1009, 1)};`;
					r += `${array::filter(f, x => x > 1)};${array::map(f, x => -x)};${array::map(f, (x, i) => i % 2 == 0 ? x : i)};${f.reduce((s, x) => s + x * 2, 0.0)};${f.some(x => x < 0)};`;
					r += `${array::filter(v, x => x > 3)};${array::map(v, x => -x)};${array::filter(flags, x => x == true)};`;
					r += `${array::filter(n, odd)};${array::filter([1, 2, 3], odd)};${array::sort(n, by_last)};${array::sort(few, by_last)};`;
					return r;
				}
				run() + run();
			)");
		});

		test("a_callback_whose_parameter_takes_another_kind_goes_on_with_it", [this]() {
			agree(R"(
				void bump(var& v) { if (v % 2 == 0) { v = "even"; } else { v = v * 0.5; } }
				void swap_in(var& v, var& w) { var t = v; v = w; w = t; }
				string run() {
					string r = ""; array<int> n = [4, 7, 10, 3];
					r += `${array::filter(n, x => { bump(x); return x == "even"; })};`;
					n.for_each((x, i) => { bump(x); r += `${x}/${x == "even" ? 0 : x > 2 ? 1 : 2},`; });
					n.for_each(x => { if (x % 2 == 0) { x = "s"; } r += `${x}${x == 7}|`; });
					n.for_each(x => { x = x * 0.5; r += `${x > 2 ? x : -x}|`; });
					n.for_each((x, i) => { swap_in(x, i); r += `${x % 3}:${i % 3};`; });
					n.for_each(x => { auto late = () => x % 4; r += `${late()}${x % 4 == late()}`; });
					return r;
				}
				run() + run();
			)");
		});

		test("a_sort_whose_comparator_sorts_computes_its_own_values", [this]() {
			agree(R"(
				int depth = 0;
				int digits(int n) {
					array<int> d = []; while (n > 0) { d.push(n % 10); n /= 10; }
					depth += 1;
					if (depth < 3) { d.sort((a, b) => a % 5 == b % 5 ? digits(a) < digits(b) : a % 5 < b % 5); } else { d.sort((a, b) => a % 7 > b % 7); }
					depth -= 1;
					return d.reduce((s, x) => (s * 10 + x) % 100003, 0);
				}
				string run() {
					array<int> n = [9041, 377, 1250, 86, 40412, 7]; string r = "";
					n.sort((a, b) => digits(a) % 1000 < digits(b) % 1000); r += `${n};`;
					n.sort((a, b) => { array<float> w = [a * 0.5, b * 0.25]; w.sort((p, q) => p > q); return w[0] < 300.5 ? a % 9 < b % 9 : a > b; }); r += `${n}`;
					return r;
				}
				run() + run();
			)");
		});

		test("a_guarded_operand_raises_as_the_general_operator_does", [this]() {
			agree(R"(
				int cut = 0; int most = 9223372036854775807;
				string tried(var f) { try { return `${f()}`; } catch (e) { return `<${e}>`; } }
				int through(int& n, int by) { return n % by; } int shifted(int& n, int& by) { return n << by; } bool over(int& n) { return n > 3; }
				string run() {
					string r = ""; array<int> n = [8, 3]; int zero = 0; int nine = 9;
					r += tried(() => n.map(x => x % zero)); r += tried(() => n.map(x => x % cut)); r += tried(() => n.map(x => 7 % (x - 3)));
					r += tried(() => n.map(x => x << (x * 40))); r += tried(() => array::filter(n, x => x % 2 < most)); r += tried(() => n.map(x => -(x - 11 - most)));
					r += tried(() => through(nine, 4)); r += tried(() => through(nine, 0)); r += tried(() => shifted(nine, nine)); r += tried(() => over(nine));
					for (auto& x : n) { r += `${x % 3}${x & 2}`; x = x % 5; } r += `${n}`;
					return r;
				}
				run() + run();
			)");
		});

		test("a_program_variable_declared_again_as_another_kind_is_read_as_it_is", [this]() {
			agree_steps({
				"int g = 17; string use() { string r = \"\"; for (int i = 1; i < 4; ++i) { r += `${g % (i + 1)};`; } auto f = [&](int k) { return g % k; }; return r + `${f(5)}`; } use() + use();",
				"g = 23; use();",
				"float g = 2.5; string half() { return `${g * 2}`; } half();",
				"try { use(); } catch (e) { `${e}`; }",
				"int g = 8; use();"});
		});

		test("a_builtin_over_nothing_prepares_no_callback_and_one_that_drops_nothing_moves_nothing", [this]() {
			agree(R"(
				int asked = 0;
				class E { int id; E(int i) : id(i) {} ~E() { asked += 100; } bool gone(int cut) { asked += 1; return id < cut; } }
				class Holder {
					array<shared_ptr<E>> held; array<E> values; array<int> n; map<string,int> m;
					int sweep(int cut) { return held.remove_if(e => e.gone(cut)) * 100 + values.remove_if(e => e.id < cut) * 10 + n.remove_if(x => x < cut) + m.remove_if((k, v) => v < cut); }
					string look() {
						auto found = held.find(e => e.id == 3);
						return `${held.some(e => e.id > 1)}${held.every(e => e.id > 1)}${found == null}${n.find_index(x => x == 3)}${array::map(n, x => x * 2)}${n.reduce((s, x) => s + x, 5)}${n.some(x => { throw "asked"; })}`;
					}
				}
				string run() {
					string r = ""; asked = 0; Holder h;
					r += `${h.sweep(5)};${h.look()};`; h.n.for_each(x => { r += "never"; }); h.n.sort((a, b) => a > b);
					for (int i = 1; i < 6; ++i) { h.held.push(new E(i)); h.values.push(E(i)); h.n.push(i); h.m[`k${i}`] = i; }
					auto& kept = h.n[2]; r += `${h.sweep(0)},${asked};`; kept = 33; r += `${h.n}${kept};`;
					auto& moved = h.n[4]; r += `${h.sweep(3)},${asked};`; moved = 55; r += `${h.n}${moved};${h.held.size()}${h.values.size()}${h.m.size()};`;
					try { h.n.remove_if(x => { h.n.push(1); if (h.n.size() > 4) { throw "full"; } return false; }); } catch (e) { r += `${e}${h.n};`; }
					r += `${h.n.remove_if(x => { h.n.clear(); return false; })}${h.n};`;
					return r;
				}
				run() + run();
			)");
		});

		test("a_returned_handle_has_its_functions_declared_type", [this]() {
			agree(R"(
				class P { int n = 0; P(int i) { n = i; } }
				class Q : P { Q(int i) : super(i) {} }
				class H { array<shared_ptr<P>> hs; map<string, shared_ptr<P>> hm; shared_ptr<P> one; H() { hs = [new P(1), new Q(2), null]; hm["q"] = new Q(3); one = new Q(4); }
					shared_ptr<P> at(int i) { return hs[i]; } shared_ptr<P> of(string k) { return hm[k]; } shared_ptr<P> mine() { return one; } shared_ptr<P> made() { return new Q(5); } shared_ptr<P>& ref() { return one; }
					shared_ptr<P> local() { shared_ptr<Q> q = new Q(7); for (int i = 0; i < 2; ++i) { q.n += i; } return q; } }
				shared_ptr<P> taken(shared_ptr<Q> q) { return q; } shared_ptr<P> chosen(H& h, int i) { if (i % 2 == 0) { return h.hs[1]; } return new P(8); }
				string tried(int which) {
					string r = ""; H h; shared_ptr<P> loc = new Q(6); shared_ptr<Q> sub = new Q(9);
					for (int i = 0; i < 4; ++i) {
						try {
							if (which == 0) { auto b = h.at(1); r += reflect::type_name(b); b = new P(1); }
							if (which == 1) { auto b = h.of("q"); r += reflect::type_name(b); b = new P(1); }
							if (which == 2) { auto b = h.mine(); r += reflect::type_name(b); b = new P(1); }
							if (which == 3) { auto b = h.made(); r += reflect::type_name(b); b = new P(1); }
							if (which == 4) { auto b = h.ref(); r += reflect::type_name(b); b = new P(1); }
							if (which == 5) { auto b = h.hs[1]; r += reflect::type_name(b); b = new P(1); }
							if (which == 6) { auto b = h.hm["q"]; r += reflect::type_name(b); b = new P(1); }
							if (which == 7) { auto b = h.one; r += reflect::type_name(b); b = new P(1); }
							if (which == 8) { auto b = loc; r += reflect::type_name(b); b = new P(1); }
							if (which == 9) { auto b = h.local(); r += reflect::type_name(b); b = new P(1); }
							if (which == 10) { auto b = taken(sub); r += reflect::type_name(b); b = new P(1); }
							if (which == 11) { auto b = chosen(h, i); r += reflect::type_name(b); b = new P(1); }
							if (which == 12) { auto b = h.at(2); r += reflect::type_name(b); b = new P(1); }
							if (which == 13) { array<shared_ptr<P>> kept = [h.at(1)]; auto b = kept[0]; r += reflect::type_name(b); b = new P(1); }
							r += "ok;";
						} catch (e) { r += `<${e}>`; }
					}
					return r;
				}
				string run() { string r = ""; for (int w = 0; w < 14; ++w) { r += `${w} ${tried(w)}\n`; } return r; }
				run() + run();
			)");
		});

		test("a_returned_handle_has_its_functions_declared_type", [this]() {
			agree(R"(
				class P { int n = 0; P(int i) { n = i; } }
				class Q : P { Q(int i) : super(i) {} }
				class H { array<shared_ptr<P>> hs; map<string, shared_ptr<P>> hm; shared_ptr<P> one; H() { hs = [new P(1), new Q(2), null]; hm["q"] = new Q(3); one = new Q(4); }
					shared_ptr<P> at(int i) { return hs[i]; } shared_ptr<P> of(string k) { return hm[k]; } shared_ptr<P> mine() { return one; } shared_ptr<P> made() { return new Q(5); } shared_ptr<P>& ref() { return one; }
					shared_ptr<P> local() { shared_ptr<Q> q = new Q(7); for (int i = 0; i < 2; ++i) { q.n += i; } return q; } }
				shared_ptr<P> taken(shared_ptr<Q> q) { return q; } shared_ptr<P> chosen(H& h, int i) { if (i % 2 == 0) { return h.hs[1]; } return new P(8); }
				string tried(int which) {
					string r = ""; H h; shared_ptr<P> loc = new Q(6); shared_ptr<Q> sub = new Q(9);
					for (int i = 0; i < 4; ++i) {
						try {
							if (which == 0) { auto b = h.at(1); r += reflect::type_name(b); b = new P(1); }
							if (which == 1) { auto b = h.of("q"); r += reflect::type_name(b); b = new P(1); }
							if (which == 2) { auto b = h.mine(); r += reflect::type_name(b); b = new P(1); }
							if (which == 3) { auto b = h.made(); r += reflect::type_name(b); b = new P(1); }
							if (which == 4) { auto b = h.ref(); r += reflect::type_name(b); b = new P(1); }
							if (which == 5) { auto b = h.hs[1]; r += reflect::type_name(b); b = new P(1); }
							if (which == 6) { auto b = h.hm["q"]; r += reflect::type_name(b); b = new P(1); }
							if (which == 7) { auto b = h.one; r += reflect::type_name(b); b = new P(1); }
							if (which == 8) { auto b = loc; r += reflect::type_name(b); b = new P(1); }
							if (which == 9) { auto b = h.local(); r += reflect::type_name(b); b = new P(1); }
							if (which == 10) { auto b = taken(sub); r += reflect::type_name(b); b = new P(1); }
							if (which == 11) { auto b = chosen(h, i); r += reflect::type_name(b); b = new P(1); }
							if (which == 12) { auto b = h.at(2); r += reflect::type_name(b); b = new P(1); }
							if (which == 13) { array<shared_ptr<P>> kept = [h.at(1)]; auto b = kept[0]; r += reflect::type_name(b); b = new P(1); }
							r += "ok;";
						} catch (e) { r += `<${e}>`; }
					}
					return r;
				}
				string run() { string r = ""; for (int w = 0; w < 14; ++w) { r += `${w} ${tried(w)}\n`; } return r; }
				run() + run();
			)");
		});

		test("a_handle_through_two_returns_a_coroutines_result_or_a_lambda_has_the_type_the_interpreter_gives_it", [this]() {
			agree(R"(
				class P { int n = 0; P(int i) { n = i; } }
				class Q : P { Q(int i) : super(i) {} }
				class R : Q { R(int i) : super(i) {} }
				class H { array<shared_ptr<P>> hs; array<shared_ptr<Q>> qs; H() { hs = [new P(1), new Q(2), new R(3)]; qs = [new Q(4), new R(5)]; }
					shared_ptr<P> at(int i) { return hs[i]; } shared_ptr<P> again(int i) { return at(i); } shared_ptr<Q> sub(int i) { return qs[i]; } shared_ptr<P> up(int i) { return sub(i); } var any(int i) { return at(i); } auto loose(int i) { return hs[i]; } }
				shared_ptr<P> outer(shared_ptr<H> h, int i) { return h.up(i); } shared_ptr<Q> kept(shared_ptr<H> h, int i) { auto q = h.sub(i); return q; }
				coroutine shared_ptr<P> later(shared_ptr<H> h, int i) { yield h.hs[i]; yield h.at(i); return h.hs[i]; }
				string tried(int which, shared_ptr<H> h, int i) {
					string r = ""; auto bare = [&](int k) { return h.hs[k]; }; auto spelled = [&](int k) -> shared_ptr<P> { return h.hs[k]; }; auto passes = [&](int k) { return h.at(k); }; auto made = []() { return new R(9); };
					try {
						if (which == 0) { auto b = h.again(i); r += reflect::type_name(b); b = new P(1); }
						if (which == 1) { auto b = h.up(i % 2); r += reflect::type_name(b); b = new P(1); }
						if (which == 2) { auto b = outer(h, i % 2); r += reflect::type_name(b); b = new P(1); }
						if (which == 3) { auto b = kept(h, i % 2); r += reflect::type_name(b); b = new Q(1); r += "q"; var p = new P(1); b = p; }
						if (which == 4) { auto b = h.any(i); r += reflect::type_name(b); b = new P(1); }
						if (which == 5) { auto b = h.loose(i); r += reflect::type_name(b); b = new P(1); }
						if (which == 6) { auto b = bare(i); r += reflect::type_name(b); b = new P(1); }
						if (which == 7) { auto b = spelled(i); r += reflect::type_name(b); b = new P(1); }
						if (which == 8) { auto b = passes(i); r += reflect::type_name(b); b = new P(1); }
						if (which == 9) { auto b = made(); r += reflect::type_name(b); b = new P(1); }
						if (which == 10) { auto c = later(h, i); while (!c.done()) { c.next(); } auto b = c.result(); r += reflect::type_name(b); b = new P(1); }
						if (which == 11) { auto c = later(h, i); auto b = c.next(); r += reflect::type_name(b); b = new P(1); }
						if (which == 12) { auto c = later(h, i); c.next(); auto b = c.next(); r += reflect::type_name(b); b = new P(1); }
						r += "ok;";
					} catch (e) { r += `<${e}>`; }
					return r;
				}
				string run() { string r = ""; auto h = make_shared<H>(); for (int w = 0; w < 13; ++w) { r += `${w} `; for (int i = 0; i < 6; ++i) { r += tried(w, h, i % 3); } r += "\n"; } return r; }
				run() + run();
			)");
		});

		test("a_receiver_named_by_a_reference_keeps_nothing_else_alive", [this]() {
			agree(R"(
				string log = ""; 
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string leave(shared_ptr<Pile> from) { from.bits = []; log += "|"; return `${id}`; } string end() { held = null; log += "|"; return `${id}`; } }
				class Pile { array<shared_ptr<Bit>> bits; Pile(int n) { for (int i = 0; i < n; ++i) { bits.push(new Bit(i)); } } ~Pile() { log += "~pile"; } array<shared_ptr<Bit>>& all() { return bits; } string go(int i, shared_ptr<Pile> me) { return bits[i].leave(me); } }
				shared_ptr<Pile> held;
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						auto p = make_shared<Pile>(3); r += p.bits[i].leave(p); r += `${log};`; log = "";
						p = make_shared<Pile>(3); r += p.go(i, p); r += `${log};`; log = "";
						p = make_shared<Pile>(3); r += p.all()[i].leave(p); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.bits[i].end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.all()[i].end(); r += `${log};`; log = "";
					}
					return r;
				}
				run() + run();
			)");
			agree(R"(
				string log = ""; 
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string end() { held = null; log += "|"; return `${id}`; } string cut(shared_ptr<Pile> from) { from.top = null; log += "|"; return `${id}`; } }
				class Pile { shared_ptr<Bit> top; Bit value; Pile(int n) : top(new Bit(n)), value(n + 10) {} ~Pile() { log += "~pile"; } shared_ptr<Bit>& first() { return top; } Bit& flat() { return value; } }
				shared_ptr<Pile> held;
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						log = ""; held = make_shared<Pile>(3); r += held.first().end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.first().cut(held); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.top.end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.flat().end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.value.end(); r += `${log};`; log = "";
					}
					return r;
				}
				run() + run();
			)");
			agree(R"(
				string log = ""; 
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string end() { held = null; log += "|"; return `${id}`; } string cut(shared_ptr<Pile> from) { from.named.clear(); log += "|"; return `${id}`; } }
				class Pile { map<string, shared_ptr<Bit>> named; Pile(int n) { named["a"] = new Bit(1); named["b"] = new Bit(2); } ~Pile() { log += "~pile"; } map<string, shared_ptr<Bit>>& all() { return named; } }
				shared_ptr<Pile> held;
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						log = ""; held = make_shared<Pile>(3); r += held.all()["a"].end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.all()["b"].cut(held); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.named["a"].end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.named["b"].cut(held); r += `${log};`; log = "";
					}
					return r;
				}
				run() + run();
			)");
			agree(R"(
				string log = ""; 
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string end() { held = null; log += "|"; return `${id}`; } string cut(shared_ptr<Pile> from) { from.grid = []; log += "|"; return `${id}`; } string drop(shared_ptr<Pile> from) { from.flat = []; log += "|"; return `${id}`; } }
				class Pile { array<array<shared_ptr<Bit>>> grid; array<Bit> flat; Pile(int n) { grid = [[new Bit(1), new Bit(2)], [new Bit(3), new Bit(4)]]; flat.push(Bit(5)); flat.push(Bit(6)); log = ""; } ~Pile() { log += "~pile"; } array<array<shared_ptr<Bit>>>& all() { return grid; } array<Bit>& values() { return flat; } }
				shared_ptr<Pile> held;
				string run() {
					string r = "";
					for (int i = 0; i < 3; ++i) {
						held = make_shared<Pile>(3); r += held.all()[1][0].end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.all()[0][1].cut(held); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.grid[1][0].end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.grid[0][1].cut(held); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.values()[0].drop(held); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.flat[1].drop(held); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.values()[1].end(); r += `${log};`; log = "";
						held = make_shared<Pile>(3); r += held.flat[0].end(); r += `${log};`; log = "";
					}
					return r;
				}
				run() + run();
			)");
			agree(R"(
				string log = "";
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string leave(shared_ptr<Pile> from, int by) { from.bits = []; log += "|"; return `${id + by}`; } }
				class Pile { array<shared_ptr<Bit>> bits; Pile(int n) { for (int i = 0; i < n; ++i) { bits.push(new Bit(i)); } } ~Pile() { log += "~pile"; } array<shared_ptr<Bit>>& all() { return bits; } int count() { log += "c"; return bits.size(); } }
				shared_ptr<Pile> fresh(int n) { return make_shared<Pile>(n); }
				string run() {
					string r = "";
					for (int i = 0; i < 4; ++i) {
						auto p = fresh(2); r += fresh(1).all()[0].leave(p, p.count()); r += `${log};`; log = "";
						r += fresh(3).all()[i % 3].leave(p, p.count()); r += `${log};`; log = "";
						auto& kept = fresh(2).all()[0]; r += log; log = ""; try { r += `${kept.id}`; } catch (e) { r += `<${e}>`; } r += log; log = "";
						Bit copy = fresh(2).all()[1]; r += `${copy.id}${log};`; log = "";
						auto handle = fresh(2).all()[1]; r += `${handle.id}${log};`; log = "";
						r += `${fresh(2).all()[1].id}${log};`; log = "";
					}
					return r;
				}
				run() + run();
			)");
		});

		test("an_element_of_a_returned_container_reads_as_one_of_a_named_container", [this]() {
			agree(R"(
				string log = "";
				class Card { string title; int cost; Card(string t, int c) : title(t), cost(c) {} ~Card() { log += `~${title}`; } string name() { return title; } int raise(int by) { cost += by; return cost; } }
				class Spark : Card { Spark(int c) : super("spark", c) {} int raise(int by) override { cost += by * 10; return cost; } }
				class Hand {
					array<shared_ptr<Card>> held; array<Card> kept; array<int> marks = [4, 5, 6]; array<float> odds = [0.5, 1.5]; array<var> any = [1, "two", 3.5]; array<array<int>> grid = [[1, 2], [3, 4]];
					map<string, shared_ptr<Card>> named; string label = "label";
					Hand() { held.push(new Card("a", 1)); held.push(new Spark(2)); held.push(new Card("c", 3)); kept.push(Card("k", 7)); kept.push(Card("l", 8)); named["a"] = held[0]; log = ""; }
					~Hand() { log += "~hand"; }
					array<shared_ptr<Card>>& hand() { return held; } array<Card>& cards() { return kept; } array<int>& numbers() { return marks; } array<float>& chances() { return odds; }
					array<var>& things() { return any; } array<array<int>>& cells() { return grid; } map<string, shared_ptr<Card>>& names() { return named; } string& text() { return label; }
					array<int> copied() { return marks; } array<shared_ptr<Card>> copied_hand() { return held; } auto some_hand() { return held; }
					int drop_all() { held.clear(); return held.size(); }
				}
				shared_ptr<Hand> fresh() { return new Hand(); }
				void bump(int& n) { n += 100; } void renew(shared_ptr<Card>& c) { c = new Card("new", 9); } int by_value(Card c) { c.cost += 1; return c.cost; } int look(const Card& c) { return c.cost; }
				string run() {
					string r = ""; auto h = fresh();
					for (int i = 0; i < 6; ++i) {
						int at = i % 3; auto card = h.hand()[at]; r += `${card.name()}${h.hand()[at].raise(1)}${h.hand()[at].name()}${h.cards()[at % 2].raise(2)}${h.numbers()[at]}${h.chances()[at % 2] * 2}${h.things()[at]}${h.cells()[at % 2][i % 2]};`;
						auto& seen = h.hand()[at]; const Card& same = h.cards()[at % 2]; Card copy = h.cards()[at % 2]; copy.cost = 0; int n = h.numbers()[at]; n = 0; auto& live = h.numbers()[at]; live += 1;
						r += `${seen.cost}${same.cost}${copy.cost}${n}${live}${h.copied()[at]}${h.copied_hand()[at].raise(1)}${h.some_hand()[at].name()}${h.text()[at]}${h.names()["a"].raise(1)};`;
						bump(h.numbers()[at]); r += `${h.marks}${by_value(h.cards()[0])}${look(h.cards()[1])}${h.hand()[at].use_count()};`;
						h.numbers()[at] = i; h.numbers()[at] += 2; h.cards()[0].cost += 1; h.hand()[at].cost = h.hand()[at].cost * 2;
					}
					renew(h.hand()[1]); r += `${h.hand()[1].name()}${log};`; log = "";
					r += `${fresh().hand()[0].raise(5)}${log};`; log = ""; r += `${fresh().cards()[1].name()}${log};`; log = "";
					for (int i = 0; i < 3; ++i) { try { r += h.hand()[i + 1].name(); } catch (e) { r += `<${e}>`; } }
					try { r += `${h.names()["none"].name()}`; } catch (e) { r += `<${e}>`; } try { r += `${h.numbers()[-1]}`; } catch (e) { r += `<${e}>`; }
					return r + `${h.marks}${h.cards()[0].cost}`;
				}
				run() + run();
			)");
		});

		test("a_method_called_on_a_returned_containers_element_outlives_the_container", [this]() {
			agree(R"(
				string log = "";
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string leave(shared_ptr<Pile> from) { from.clear(); log += "|"; return `${id}`; } string add(shared_ptr<Pile> to) { for (int i = 0; i < 20; ++i) { to.put(i + 100); } return `${id}`; } }
				class Pile { array<shared_ptr<Bit>> bits; array<Bit> flat; Pile(int n) { for (int i = 0; i < n; ++i) { bits.push(new Bit(i)); flat.push(Bit(i + 10)); } log = ""; } ~Pile() { log += "~pile"; } void clear() { bits.clear(); } void put(int i) { bits.push(new Bit(i)); flat.push(Bit(i + 50)); }
					array<shared_ptr<Bit>>& all() { return bits; } array<Bit>& values() { return flat; } }
				string run() {
					string r = "";
					for (int i = 0; i < 4; ++i) {
						auto p = make_shared<Pile>(3); r += p.all()[i % 3].add(p); r += p.values()[i % 3].add(p); r += p.all()[i].leave(p); r += `${log};`; log = "";
						r += make_shared<Pile>(2).all()[i % 2].leave(p); r += `${log};`; log = "";
					}
					return r;
				}
				run() + run();
			)");
		});

		test("a_returned_containers_element_is_the_receiver_it_is_at_the_call", [this]() {
			agree(R"(
				string log = "";
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string tell(int by) { return `${id}:${by}`; } string both(shared_ptr<Bit> b, int by) { return `${id}${b.id}:${by}`; } }
				class Pile { array<shared_ptr<Bit>> bits; array<Bit> flat; map<string, shared_ptr<Bit>> named; shared_ptr<Bit> top; Pile(int n) : top(new Bit(9)) { for (int i = 0; i < n; ++i) { bits.push(new Bit(i)); flat.push(Bit(i + 10)); } named["a"] = new Bit(20); log = ""; }
					array<shared_ptr<Bit>>& all() { return bits; } array<Bit>& values() { return flat; } map<string, shared_ptr<Bit>>& names() { return named; } shared_ptr<Bit>& first() { return top; }
					int wipe() { bits.clear(); flat.clear(); named.clear(); return 1; } int front() { bits.insert(0, new Bit(50)); flat.insert(0, Bit(60)); return 2; } int swap() { bits[0] = new Bit(70); named["a"] = new Bit(71); top = new Bit(72); return 3; } }
				string one(int which, shared_ptr<Pile> p) {
					switch (which) {
						case 0: return p.all()[0].tell(p.wipe()); case 1: return p.values()[0].tell(p.wipe()); case 2: return p.names()["a"].tell(p.wipe()); case 3: return p.all()[1].tell(p.front());
						case 4: return p.values()[1].tell(p.front()); case 5: return p.all()[0].tell(p.swap()); case 6: return p.names()["a"].tell(p.swap()); case 7: return p.first().tell(p.swap());
						case 8: return p.all()[0].both(p.all()[1], p.front()); case 9: return p.all()[0].both(p.first(), p.swap()); case 10: return p.bits[0].tell(p.wipe()); default: return p.bits[1].tell(p.front());
					}
				}
				string run() {
					string r = "";
					for (int which = 0; which < 12; ++which) {
						for (int i = 0; i < 3; ++i) { auto p = make_shared<Pile>(2); try { r += one(which, p); } catch (e) { r += `<${e}>`; } r += `${log};`; log = ""; }
					}
					return r;
				}
				run() + run();
			)");
		});

		test("an_element_of_a_container_a_function_makes_is_a_value", [this]() {
			agree(R"(
				string log = "";
				class Card { string title; Card(string t) : title(t) {} Card(const Card& o) : title(o.title + "'") { log += "+"; } ~Card() { log += `~${title}`; } string name() { return title; } string mark(int by) { title += `${by}`; return title; } }
				class Hand {
					array<Card> kept; array<shared_ptr<Card>> held; map<string, Card> named; map<string, shared_ptr<Card>> handles; array<int> marks = [4, 5, 6]; map<string, int> counts;
					Hand() { kept.push(Card("k")); kept.push(Card("l")); held.push(new Card("a")); held.push(new Card("b")); named["n"] = Card("n"); handles["h"] = new Card("h"); counts["c"] = 7; log = ""; }
					array<Card> cards() { return kept; } array<shared_ptr<Card>> hand() { return held; } map<string, Card> names() { return named; } map<string, shared_ptr<Card>> links() { return handles; } array<int> numbers() { return marks; } map<string, int> tally() { return counts; }
					array<var> mixed() { return [1, "two", Card("m"), held[0]]; } string text() { return "text"; }
				}
				string took(Card c) { c.title += "!"; return c.title; } string look(const Card& c) { return c.title; }
				string run() {
					string r = "";
					{
						Hand h;
						for (int i = 0; i < 4; ++i) {
							int at = i % 2;
							Card a = h.cards()[at]; r += `${a.title}${log};`; log = ""; auto b = h.cards()[at]; b.title += "?"; r += `${b.title}${log};`; log = "";
							auto c = h.hand()[at]; c.title += "."; r += `${c.title}${log};`; log = ""; shared_ptr<Card> d = h.hand()[at]; r += `${d.use_count()}${log};`; log = "";
							Card e = h.names()["n"]; r += `${e.title}${log};`; log = ""; auto f = h.links()["h"]; f.title += "-"; r += `${f.title}${f.use_count()}${log};`; log = "";
							r += h.cards()[at].name() + h.cards()[at].mark(i) + h.hand()[at].mark(i) + h.names()["n"].mark(i) + h.links()["h"].mark(i); r += `${log};`; log = "";
							r += took(h.cards()[at]) + look(h.cards()[at]) + took(h.names()["n"]) + h.cards()[at].title; r += `${log};`; log = "";
							auto n = h.numbers()[at]; n += 1; var v = h.mixed()[i]; r += `${n}${h.numbers()[at] + h.tally()["c"]}${reflect::type_name(v)}${h.text()[at]}`; r += `${log};`; log = "";
							try { auto g = h.cards()[at + 5]; r += g.title; } catch (e) { r += `<${e}>`; } try { r += h.links()["x"].name(); } catch (e) { r += `<${e}>`; } r += `${log};`; log = "";
						}
					}
					r += log; log = ""; return r;
				}
				run() + run();
			)");
		});

		// `-xs[0]`, `~xs[0]`, `math::abs(xs[0])`: the element is read for its value, and a guard whose operand arrives as a reference to a number reads
		// through it. An enum's value is no plain int, and a class's element is its operator's where it lives
		test("an_operator_over_an_element_or_an_enum_a_map_gives_keeps_its_frame_in_registers", [this]() {
			const std::string declared = R"(
				enum E { A, B, C }
				class Num { int v; Num(int n) : v(n) {} Num operator-() { v += 1; return Num(0 - v); } }
				class P { int v = 3; array<int> xs = [1, 2]; float w = 1.5; array<int>& all() { return xs; } array<int> some() { return [v, 5]; } }
			)";
			const std::string setup = R"(
				array<int> xs = [3, 4]; array<float> fs = [1.5, 2.5]; P p = P(); map<string, int> m = {"a": 1}; array<P> ps = [P(), P()]; map<string, E> se = {"e": E::B}; array<E> es = [E::B, E::C]; array<Num> ns = [Num(1), Num(2)]; var u = [5, 2.5, "t"];
			)";
			const auto parameters = "array<int>& xs, array<float>& fs, P& p, map<string, int>& m, array<P>& ps, map<string, E>& se, array<E>& es, array<Num>& ns, var u";
			for (const std::string body : {
				"return -xs[0];", "return ~xs[1];", "float t = -fs[0]; return t;", "return -p.xs[0];", "return -ps[0].xs[1];", "return math::abs(xs[0]);", "int e = -xs[0]; return e;", "return cast<float>(xs[1]);",
				"return -p.all()[1];", "return -p.some()[0];", "return -m[\"a\"];", "auto& e = xs[0]; return -e;", "int s = 0; for (auto& e : xs) { s += -e; } return s;", "return -xs.back();", "return 1 & xs[0];", "return -(xs[0] % xs[1]);",
				"int v = se.get(\"e\", E::A); return v;", "E v = se.get(\"e\", E::A); return `${v}`;", "return se.get(\"e\", E::A) + 1;", "return se.get(\"e\", E::A) == E::B;", "return se.get(\"e\", E::A) % 2;", "return se.get(\"x\", E::C) > E::A;",
				"int v = es.back(); return v % 2;", "array<int> r = array::map(es, e => e % 2); return r[0] * 10 + r[1];", "array<E> r = array::filter(es, e => e % 2 == 0); return `${r.size()} ${r[0]}`;", "return es.reduce((s, e) => s + e % 2, 0);", "Num n = -ns[0]; return `${n.v} ${ns[0].v}`;" }) {
				const std::string source = declared + "var f(" + parameters + ") { " + body + " }\n" + setup + "string r = \"\"; for (int i = 0; i < 60; ++i) { r = `${f(xs, fs, p, m, ps, se, es, ns, u)}`; } r";
				unsigned long long left = 0;
				const std::string expected = run(source, backend_type::interpreter);
				check_eq(expected, run(source, backend_type::vm, nullptr, &left), body);
				check_true(expected.rfind("raised", 0) != 0, body + ": " + expected);
				check_true(left < 10, body + ": left its registers " + std::to_string(left) + " times");
			}
			agree(R"(
				var any(int k) { switch (k) { case 0: return 3; case 1: return -2.5; case 2: return "text"; case 3: return true; default: return 9; } }
				string one(int k, array<var> vs) { string s = ""; try { s += `${-vs[k]} `; } catch (e) { s += `<${e}>`; } try { s += `${~vs[k]} `; } catch (e) { s += `<${e}>`; } try { s += `${math::abs(vs[k])} `; } catch (e) { s += `<${e}>`; } return s; }
				string outside(array<int> xs, int at) { try { return `${-xs[at]}`; } catch (e) { return `<${e}>`; } }
				string run() { array<var> vs; for (int k = 0; k < 5; ++k) { vs.push(any(k)); } string r = ""; for (int i = 0; i < 40; ++i) { r = i % 5 == 0 ? "" : r; r += one(i % 5, vs) + outside([1, 2], i % 4); } return r; }
				run();
			)");
		});

		// what a call returned is kept to the statement's end where it is a temporary; a T& whose callee is found at run time is none
		test("a_returned_reference_is_no_temporary_its_statement_keeps", [this]() {
			agree(R"(
				string log = "";
				class Bit { int id; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string end() { held = null; log += "|"; return `${id}`; } string tell() { log += "."; return `${id}`; } shared_ptr<Bit> next() { return new Bit(id + 1); } }
				class Pile { shared_ptr<Bit> top; Bit value; array<shared_ptr<Bit>> bits; Pile(int n) : top(new Bit(n)), value(n + 10) { bits.push(new Bit(n + 20)); } ~Pile() { log += "~pile"; }
					shared_ptr<Bit>& first() { return top; } Bit& flat() { return value; } shared_ptr<Bit>& at(int i) { return bits[i]; } shared_ptr<Bit> copy() { return top; } }
				shared_ptr<Pile> held;
				string mark() { log += "!"; return "!"; }
				string one(int which) {
					held = make_shared<Pile>(3); log = "";
					switch (which) {
						case 0: return held.first().end() + mark(); case 1: return held.flat().end() + mark(); case 2: return held.at(0).end() + mark(); case 3: return held.copy().end() + mark();
						case 4: return make_shared<Pile>(4).first().tell() + mark(); case 5: return make_shared<Pile>(4).at(0).tell() + mark(); case 6: return make_shared<Pile>(4).flat().tell() + mark();
						case 7: return held.bits[0].tell() + mark(); case 8: return held.top.tell() + mark(); case 9: return held.first().next().next().tell() + mark(); case 10: return held.at(0).next().tell() + mark();
						default: return Bit(7).tell() + mark();
					}
				}
				string run() { string r = ""; for (int i = 0; i < 48; ++i) { const string got = one(i % 12); if (i >= 36) { r += `${i % 12}:${got}${log};`; } } return r; }
				run();
			)");
		});

		// `return h(f(x));` with h a captured name: its slot names the closure's own cell, and the callee is taken from it before the argument runs
		test("a_captured_function_called_with_a_call_as_its_argument_is_the_one_it_names_at_the_probe", [this]() {
			agree(R"(
				string log = "";
				class Tag { string n; Tag(string a) : n(a) {} ~Tag() { log += `~${n}`; } }
				int less(int x) { return x - 1; }
				function<int(int)> compose(function<int(int)> a, function<int(int)> b) { return [a, b](int x) -> int { return b(a(x)); }; }
				class Sum { int v = 0; int bump(int x) { v += x; return v; }
					int run() { function<int(int)> h = [this](int x) -> int { return bump(x) * 2; }; auto f = [](int x) -> int { return x + 1; }; auto g = [f, h](int x) -> int { return h(f(x)); }; int s = 0; for (int i = 0; i < 40; ++i) { s += g(i); } return s; } }
				string chains() {
					auto add = [](int x) -> int { return x + 1; }; auto twice = [](int x) -> int { return x * 2; }; auto c = compose(compose(add, twice), compose(twice, add));
					int s = 0; for (int i = 0; i < 300; ++i) { s += c(i); }
					Sum t; const int r = t.run(); return `${s} ${r} ${t.v};`;
				}
				string turned() {
					string r = ""; function<int(int)> h = [](int x) -> int { return x * 3; }; auto turn = [&h](int x) -> int { h = less; return x; }; auto g = [&h, turn](int x) -> int { return h(turn(x)); };
					for (int i = 2; i < 6; ++i) { r += `${g(i)},`; r += `${g(i)} `; h = [](int y) -> int { return y * 5; }; }
					return r;
				}
				string dropped() {
					string r = "";
					for (int i = 0; i < 5; ++i) {
						auto d = make_shared<Tag>(`d${i}`); function<int(int)> h = [d](int x) -> int { log += `in ${d.n} `; return x + 7; }; d = nullptr;
						auto drop = [&h](int x) -> int { h = less; log += "dropped "; return x; }; auto g = [&h, drop](int x) -> int { return h(drop(x)); };
						r += `${g(i)} ${log};`; log = "";
					}
					return r;
				}
				string raised() {
					string r = ""; auto f = [](int x) -> int { if (x > 3) { throw `f ${x}`; } return x; }; function<int(int)> h = [](int x) -> int { return x * 3; }; function<int(int)> none;
					auto g = [f, h](int x) -> int { return h(f(x)); }; auto k = [f, &none](int x) -> int { return none(f(x)); };
					for (int i = 0; i < 6; ++i) { try { r += `${g(i)} `; } catch (e) { r += `<${e}>`; } }
					for (int i = 0; i < 6; ++i) { if (i % 3 != 1) { none = [i](int x) -> int { return x * i; }; } else { none = nullptr; } try { r += `${k(i)} `; } catch (e) { r += `<${e}>`; } }
					return r;
				}
				string late() {
					string r = "";
					for (int i = 0; i < 6; ++i) {
						auto d = make_shared<Tag>(`t${i}`); function<int(int)> h = [d](int x) -> int { log += `in ${d.n} `; if (x % 2 == 1) { throw `h ${x}`; } return x; }; d = nullptr;
						auto drop = [&h](int x) -> int { if (x > 1) { h = less; } if (x == 4) { throw "f 4"; } return x; }; auto g = [&h, drop](int x) -> int { return h(drop(x)); };
						try { r += `${g(i)} `; } catch (e) { r += `<${e}> `; } r += `${log};`; log = "";
					}
					return r;
				}
				string kept() {
					string r = ""; int n = 0; function<int(int)> count = [n](int x) -> int { n += x; return n; }; auto id = [](int x) -> int { return x + 0; };
					auto g = [count, id](int x) -> int { return count(id(x)) * 100 + count(id(1)); }; for (int i = 0; i < 6; ++i) { r += `${g(i)} `; }
					var v = [](int x) -> int { return x * 3; }; auto m = [id, v](var x) { return v(id(x)); }; for (int i = 0; i < 6; ++i) { r += `${m(i)} `; }
					return `${r}${count(5)}`;
				}
				string run() { return chains() + turned() + dropped() + raised() + late() + kept(); }
				run() + run();
			)");
		});

		// the first calls of g and of f and h find their callees the general way; none after them does
		test("a_captured_function_called_with_a_call_as_its_argument_keeps_its_site", [this]() {
			const auto general = [](int rounds) {
				unsigned long long result = 0;
				run("int go(int n) { int s = 0; auto f = [](int x) -> int { return x + 1; }; auto h = [](int x) -> int { return x * 3; }; auto g = [f, h](int x) -> int { return h(f(x)); }; for (int i = 0; i < n; ++i) { s += g(i); } return s; } go(" + std::to_string(rounds) + ");", backend_type::vm, &result);
				return result;
			};
			const auto once = general(300), twice = general(600);
			check_true(twice < once + 100, "300 rounds " + std::to_string(once) + ", 600 rounds " + std::to_string(twice));
		});

		// the object a T& leads into is the temporary, and it is kept: what the reference names outlives the call and the rest of the statement
		test("a_temporary_whose_getter_returns_a_reference_lives_to_the_end_of_its_statement", [this]() {
			agree(R"(
				string log = "";
				class Bit { int id; int cost = 0; Bit(int i) : id(i) {} ~Bit() { log += `~${id}`; } string tell() { log += "."; return `${id}`; } string put(int c) { cost = c; log += `p${c}`; return `${id}`; } Bit& self() { return this; } }
				class Pile { int n; shared_ptr<Bit> top; Bit value; array<Bit> flat; array<int> items; array<array<shared_ptr<Bit>>> grid; map<string, shared_ptr<Bit>> named;
					Pile(int k) : n(k), top(new Bit(k)), value(k + 10) { flat.push(Bit(k + 20)); items = [1, 2]; array<shared_ptr<Bit>> row; row.push(new Bit(k + 30)); grid.push(row); named["a"] = new Bit(k + 40); }
					~Pile() { log += `~pile${n}`; } shared_ptr<Bit>& c() { return top; } Bit& v() { return value; } array<int>& list() { return items; } array<Bit>& bits() { return flat; } array<array<shared_ptr<Bit>>>& rows() { return grid; } Bit& at(int i) { return flat[i]; }
					shared_ptr<Bit>& cell(int i) { return grid[i][0]; } map<string, shared_ptr<Bit>>& names() { return named; } Pile& me() { return this; } }
				shared_ptr<Pile> mk() { return make_shared<Pile>(1); } Pile make() { return Pile(2); } array<array<shared_ptr<Bit>>> loose() { array<array<shared_ptr<Bit>>> g; g.push([]); g[0].push(new Bit(7)); g[0].push(new Bit(8)); return g; }
				var any() { return make_shared<Pile>(3); }
				string mark() { log += "!"; return "!"; }
				string one(int which) {
					log = "";
					switch (which) {
						case 0: make().list().push(1); return mark(); case 1: return mk().c().put(7) + mark(); case 2: return mk().v().put(7) + mark(); case 3: return mk().at(0).put(7) + mark(); case 4: return mk().cell(0).put(7) + mark();
						case 5: return mk().rows()[0][0].put(7) + mark(); case 6: return any().names()["a"].put(7) + mark(); case 7: return mk().names()["a"].put(7) + mark(); case 8: return make().bits()[0].put(7) + mark(); case 9: return any().c().put(7) + mark();
						case 10: return any().cell(0).put(7) + mark(); case 11: return make().me().me().v().put(7) + mark(); case 12: return `${mk().list().size()}` + mark(); case 13: return mk().v().self().self().tell() + mark(); case 14: return any().rows()[0][0].put(7) + mark();
						default: return any().me().at(0).self().tell() + mark();
					}
				}
				string run() { string r = ""; for (int i = 0; i < 64; ++i) { const string got = one(i % 16); if (i < 16 || i >= 48) { r += `${i % 16}:${got}${log};`; } } return r; }
				run();
			)");
		});

		// a cast<T&> of an element is its place: neither the read behind it nor the guard ahead of it may leave a number there
		test("a_cast_to_a_reference_of_an_element_stores_into_the_element", [this]() {
			agree(R"(
				class Q { array<int> xs = [1, 2, 3]; array<array<float>> g = [[1.0, 2.0], [3.0, 4.0]]; string own(int z) { cast<int&>(xs[z]) += 5; cast<int&>(this.xs[2]) = 9; return `${xs} ${-xs[z]}`; } }
				class R { Q q; shared_ptr<Q> h = make_shared<Q>(); }
				array<int> all = [1, 2, 3];
				void w(int& x) { x = -x; }
				coroutine steps(int z) { array<int> x = [1, 2, 3]; cast<int&>(x[z]) += 5; yield -x[z]; cast<int&>(x[0]) = 7; yield `${x}`; }
				string one(int which, int z) {
					array<int> a = [1, 2, 3]; array<float> f = [1.5, 2.5]; array<bool> b = [true, false];
					switch (which) {
						case 0: cast<int&>(a[z]) += 5; cast<int&>(a[0]) = 9; ++cast<int&>(a[2]); cast<int&>(a[2])--; return `${a}`;
						case 1: { int& r = cast<int&>(a[z]); r = -r; auto& s = cast<int&>(a[0]); s += 4; w(cast<int&>(a[2])); return `${a}`; }
						case 2: { const int g = -(cast<int&>(a[z]) += 5); const int h = math::abs(cast<int&>(a[0]) -= 9); return `${a} ${g} ${h} ${-cast<int&>(a[2])} ${~cast<int&>(a[z])} ${cast<float>(a[z])} ${-cast<int>(a[z])}`; }
						case 3: cast<float&>(f[z]) *= 2.0; cast<float&>(f[0]) = -f[0]; cast<bool&>(b[z]) = !b[z]; return `${f} ${b}`;
						case 4: { R r; cast<int&>(r.q.xs[z]) += 5; cast<int&>(r.h.xs[0]) = -r.q.xs[z]; ++cast<int&>(r.h.xs[z]); cast<float&>(r.q.g[z][0]) *= 2.0; return `${r.q.xs} ${r.h.xs} ${r.q.g}`; }
						case 5: { Q q; return q.own(z); }
						case 6: all[0] = 1; cast<int&>(all[0]) += 5; ++cast<int&>(all[z]); return `${all}`;
						default: { auto c = steps(z); string s = ""; for (int i = 0; i < 2; ++i) { s += `${c.next()} `; } return s; }
					}
				}
				string run() { string r = ""; for (int i = 0; i < 160; ++i) { const string got = one(i % 8, 1); if (i < 8 || i >= 152) { r += `${got};`; } } return r; }
				run();
			)");
		});
	}

private:
	static std::string run(const std::string& a_source, backend_type a_backend, unsigned long long* a_general = nullptr, unsigned long long* a_left = nullptr) {
		auto e = make_default_engine();
		e->set_backend(a_backend);
		if (a_backend == backend_type::vm) { jai::detail::engine_access::register_vm(*e, true); }
		jai::stdlib::register_all(*e);
		std::string result;
		try { result = e->execute(a_source).to_string(); } catch (const std::exception& error) { result = std::string("raised: ") + error.what(); }
		if (a_general) { *a_general = jai::detail::engine_access::cells_counters(*e).general_named_calls; }
		if (a_left) { *a_left = jai::detail::engine_access::cells_counters(*e).kind_exits; }
		return result;
	}

	// each source's answer in one engine that has them in turn: a class declared again is a reload, which again(text) makes of a running program
	static std::vector<std::string> run_steps(const std::vector<std::string>& a_steps, backend_type a_backend) {
		auto e = make_default_engine();
		e->set_backend(a_backend);
		if (a_backend == backend_type::vm) { jai::detail::engine_access::register_vm(*e, true); }
		jai::stdlib::register_all(*e);
		e->add_function("again", [host = e.get()](const std::string& a_text) { host->execute(a_text); });
		std::vector<std::string> result;
		for (const std::string& step : a_steps) {
			try { result.push_back(e->execute(step).to_string()); } catch (const std::exception& error) { result.push_back(std::string("raised: ") + error.what()); }
		}
		return result;
	}

	void agree_steps(const std::vector<std::string>& a_steps) {
		const std::vector<std::string> expected = run_steps(a_steps, backend_type::interpreter), ran = run_steps(a_steps, backend_type::vm);
		for (size_t i = 0; i < a_steps.size(); ++i) {
			check_eq(expected[i], ran[i], a_steps[i]);
			check_true(expected[i].find("static check failed") == std::string::npos, "the step runs: " + expected[i]);
		}
	}

	// the interpreter's answer in registers; the calls that went the general way
	unsigned long long agree(const std::string& a_source) {
		const std::string expected = run(a_source, backend_type::interpreter);
		check_true(expected.rfind("raised: ", 0) != 0, "the program runs: " + expected);
		unsigned long long general = 0;
		check_eq(expected, run(a_source, backend_type::vm, &general), a_source);
		return general;
	}
};
}
using register_duel_tests = jai::foundry::tests::register_duel_tests;
FOUNDRY_REGISTER(register_duel_tests)
