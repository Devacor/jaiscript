// A reference names storage, and the storage's declared type decides what a store through it takes and what a declared reference binds:
// "stores through it obey the declared type of the storage it names" (the guide's Reference declarations). Every case is one text on the
// interpreter, the vm and the vm's reference mode, proofs on and off.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class reference_storage_type_tests : public suite {
public:
	reference_storage_type_tests() : suite("Reference Storage Types") {}

	static std::string run_on(int mode, const std::string& script, bool proofs) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(mode == 0 ? backend_type::interpreter : backend_type::vm);
		if (mode == 2) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		if (!proofs) { e->type_proofs(false); }
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		static constexpr const char* k_modes[] = { "interpreter", "vm", "vm-reference" };
		for (bool proofs : { true, false }) {
			for (int mode = 0; mode < 3; ++mode) {
				check_eq(expected, run_on(mode, script, proofs), what + ": " + k_modes[mode] + (proofs ? "" : " (proofs off)"));
			}
		}
	}

	// `store` run in a try: its error text, or "ok"
	static constexpr const char* k_prelude = R"JAI(
class Shelf { public: array<array<int>> rows = [[1, 2]]; map<string, array<int>> named = {"a": [1, 2]}; }
array<float> floats = [9.5];
map<string, float> mfloats = {"a": 1.5};
var held = floats;
var mheld = mfloats;
string out = "";
function t(string tag, function f) { try { f(); out += tag + ": ok\n"; } catch (e) { out += tag + ": " + e + "\n"; } }
function put(var& slot, var v) { slot = v; }
)JAI";

	static constexpr const char* k_family = R"JAI(
class Base { int v = 5; string who() { return "base"; } }
class Derived : Base { int w = 7; string who() override { return "derived"; } }
class Grand : Derived { string who() override { return "grand"; } }
class Other { int z = 1; }
string out = "";
function t(string tag, function f) { try { f(); out += tag + ": ok\n"; } catch (e) { out += tag + ": " + e + "\n"; } }
)JAI";

	void forge_tests() override {
		test("a_store_through_a_reference_to_a_nested_container_element_runs_the_element_type", [this]() {
			// an element of an array<array<int>> is an array<int>: a store through a reference to it refuses what rows[0] = v refuses, with its
			// text; a reference declared array<int>& refuses by its own declared type first, as a declared reference to a variable does
			everywhere(std::string(k_prelude) + R"JAI(
array<array<int>> rows = [[1, 2], [3, 4]];
t("direct", () => { rows[0] = held; });
t("var&", () => { var& s = rows[0]; s = held; });
t("auto&", () => { auto& s = rows[0]; s = held; });
t("array<int>&", () => { array<int>& s = rows[0]; s = held; });
t("range-for auto&", () => { for (auto& r : rows) { r = held; } });
t("var& parameter", () => { put(rows[1], held); });
t("mixed direct", () => { var mx = [1, "a"]; rows[0] = mx; });
t("mixed var&", () => { var mx = [1, "a"]; var& s = rows[0]; s = mx; });
out + to_string(rows)
)JAI", "direct: Cannot store float in array<int>\nvar&: Cannot store float in array<int>\nauto&: Cannot store float in array<int>\n"
       "array<int>&: Cannot assign array to 's' (declared array<int>&)\nrange-for auto&: Cannot store float in array<int>\nvar& parameter: Cannot store float in array<int>\n"
       "mixed direct: Cannot store string in array<int>\nmixed var&: Cannot store string in array<int>\n[[1, 2], [3, 4]]", "an array's nested array");
		});

		test("a_store_through_a_reference_to_a_typed_map_value_or_a_field_table_runs_its_type", [this]() {
			everywhere(std::string(k_prelude) + R"JAI(
map<int, array<int>> byId = {1: [1, 2]};
array<map<string, int>> maps = [{"a": 1}];
map<string, map<string, int>> mm = {"k": {"a": 1}};
array<array<array<int>>> deep = [[[1]]];
Shelf shelf;
t("map direct", () => { byId[1] = held; });
t("map var&", () => { var& s = byId[1]; s = held; });
t("map range-for", () => { for (auto& kv : byId) { kv.second = held; } });
t("maps direct", () => { maps[0] = mheld; });
t("maps var&", () => { var& s = maps[0]; s = mheld; });
t("mm direct", () => { mm["k"] = mheld; });
t("mm var&", () => { var& s = mm["k"]; s = mheld; });
t("field direct", () => { shelf.rows[0] = held; });
t("field var&", () => { var& s = shelf.rows[0]; s = held; });
t("field map direct", () => { shelf.named["a"] = held; });
t("field map var&", () => { var& s = shelf.named["a"]; s = held; });
t("deep direct", () => { deep[0][0] = held; });
t("deep var&", () => { var& s = deep[0][0]; s = held; });
t("deep outer direct", () => { var two = [held]; deep[0] = two; });
t("deep outer var&", () => { var two = [held]; var& s = deep[0]; s = two; });
out + to_string(byId) + to_string(maps) + to_string(mm) + to_string(shelf.rows) + to_string(shelf.named) + to_string(deep)
)JAI", "map direct: Cannot store float in array<int>\nmap var&: Cannot store float in array<int>\nmap range-for: Cannot store float in array<int>\n"
       "maps direct: Cannot store float in map<string,int>\nmaps var&: Cannot store float in map<string,int>\n"
       "mm direct: Cannot store float in map<string,int>\nmm var&: Cannot store float in map<string,int>\n"
       "field direct: Cannot store float in array<int>\nfield var&: Cannot store float in array<int>\n"
       "field map direct: Cannot store float in array<int>\nfield map var&: Cannot store float in array<int>\n"
       "deep direct: Cannot store float in array<int>\ndeep var&: Cannot store float in array<int>\n"
       "deep outer direct: Cannot store float in array<int>\ndeep outer var&: Cannot store float in array<int>\n"
       "{1: [1, 2]}[{\"a\": 1}]{\"k\": {\"a\": 1}}[[1, 2]]{\"a\": [1, 2]}[[[1]]]", "a map's value, a field's table, a deeper element");
		});

		test("a_store_through_a_reference_converts_and_copies_as_the_direct_store_does", [this]() {
			// what the element's type takes is stored as that type, and the store is a copy of its source
			everywhere(std::string(k_prelude) + R"JAI(
array<array<float>> frows = [[1.5], [2.5]];
array<array<int>> rows = [[1, 2]];
var ints = [7, 8];
var other = [5, 6];
frows[0] = ints;
var& s = frows[1];
s = ints;
var& r = rows[0];
r = other;
other[0] = 99;
r.push(3);
t("int direct", () => { var five = 5; rows[0] = five; });
t("int var&", () => { var five = 5; var& q = rows[0]; q = five; });
to_string(frows) + " " + to_string(rows) + " " + to_string(other) + "\n" + out
)JAI", "[[7.0, 8.0], [7.0, 8.0]] [[5, 6, 3]] [99, 6]\nint direct: Cannot assign 'int' to element of type 'array<int>'\nint var&: Cannot assign 'int' to element of type 'array<int>'\n", "conversion and copy");
		});

		test("a_declared_reference_then_binds_what_the_table_declares", [this]() {
			// with the store refused, an element of an array<array<int>> is an array<int> for every later binding
			everywhere(std::string(k_prelude) + R"JAI(
array<array<int>> rows = [[1, 2]];
var& slot = rows[0];
try { slot = held; } catch (e) { out += e + "\n"; }
array<int>& r = rows[0];
const array<int>& c = rows[0];
r.push(3);
out + to_string(c)
)JAI", "Cannot store float in array<int>\n[1, 2, 3]", "the later binding");
		});

		test("a_handle_reference_binds_the_slot_its_table_declares", [this]() {
			// an element of an array<shared_ptr<Base>> is a shared_ptr<Base> slot whatever handle it holds, as a shared_ptr<Base> variable is
			everywhere(std::string(k_family) + R"JAI(
array<shared_ptr<Base>> hs = [new Base(), new Derived(), new Grand(), null];
shared_ptr<Base> one = new Derived();
shared_ptr<Base>& q = one;
out += q.who() + " variable\n";
for (int i = 0; i < 4; ++i) {
	t("ref " + to_string(i), () => { shared_ptr<Base>& r = hs[i]; out += (r == null ? "null" : r.who()) + " "; });
	t("cref " + to_string(i), () => { const shared_ptr<Base>& r = hs[i]; out += (r == null ? "null" : r.who()) + " "; });
}
out
)JAI", "derived variable\nbase ref 0: ok\nbase cref 0: ok\nderived ref 1: ok\nderived cref 1: ok\ngrand ref 2: ok\ngrand cref 2: ok\nnull ref 3: ok\nnull cref 3: ok\n", "a typed array's elements");
		});

		test("a_handle_reference_binds_a_typed_map_value_a_field_table_and_a_nested_element", [this]() {
			everywhere(std::string(k_family) + R"JAI(
class Shelf { public: array<shared_ptr<Base>> pets = []; map<string, shared_ptr<Base>> named = {}; shared_ptr<Base> pet = new Grand(); }
array<shared_ptr<Base>> hs = [new Base(), new Derived(), new Grand(), null];
map<string, shared_ptr<Base>> hm = {"b": new Base(), "d": new Derived()};
array<array<shared_ptr<Base>>> nested = [[new Derived()]];
array<weak_ptr<Base>> ws = [];
shared_ptr<Derived> keep = new Derived();
ws.push(keep);
Shelf shelf;
shelf.pets.push(new Derived());
shelf.named["d"] = new Derived();
function who_of(shared_ptr<Base>& p) -> string { return p.who(); }
function first() -> shared_ptr<Base>& { return hs[1]; }
t("map value", () => { shared_ptr<Base>& r = hm["d"]; out += r.who() + " "; });
t("field table", () => { shared_ptr<Base>& r = shelf.pets[0]; out += r.who() + " "; });
t("field map", () => { shared_ptr<Base>& r = shelf.named["d"]; out += r.who() + " "; });
t("field", () => { shared_ptr<Base>& r = shelf.pet; out += r.who() + " "; });
t("nested", () => { shared_ptr<Base>& r = nested[0][0]; out += r.who() + " "; });
t("weak", () => { weak_ptr<Base>& r = ws[0]; out += r.lock().who() + " "; });
t("parameter", () => { out += who_of(hs[1]) + " " + who_of(hm["d"]) + " "; });
t("range-for", () => { for (shared_ptr<Base>& p : hs) { out += (p == null ? "null" : p.who()) + " "; } });
t("return", () => { shared_ptr<Base>& r = first(); out += r.who() + " "; });
out
)JAI", "derived map value: ok\nderived field table: ok\nderived field map: ok\ngrand field: ok\nderived nested: ok\nderived weak: ok\n"
       "derived derived parameter: ok\nbase derived grand null range-for: ok\nderived return: ok\n", "the other handle slots");
		});

		test("a_const_handle_reference_names_the_element", [this]() {
			// no temporary copy of the handle: the reference sees the element's replacement and raises once the element is gone
			everywhere(std::string(k_family) + R"JAI(
array<shared_ptr<Base>> hs = [new Base(), new Derived()];
t("before", () => { const shared_ptr<Base>& c = hs[1]; out += c.who() + " " + to_string(same_object(c, hs[1])) + " "; });
t("replaced", () => { const shared_ptr<Base>& c = hs[1]; hs[1] = new Base(); out += c.who() + " " + to_string(same_object(c, hs[1])) + " "; });
hs[1] = new Derived();
t("removed", () => { const shared_ptr<Base>& c = hs[1]; hs.pop(); out += c.who(); });
hs.push(new Derived());
t("removed, not const", () => { shared_ptr<Base>& c = hs[1]; hs.pop(); out += c.who(); });
out
)JAI", "derived true before: ok\nbase true replaced: ok\nremoved: Reference to a removed array element\nremoved, not const: Reference to a removed array element\n", "a const reference's liveness");
		});

		test("a_store_through_a_handle_reference_is_the_store_to_the_element", [this]() {
			// what hs[i] = v takes is stored and what it refuses is refused: through auto& with the element store's text, through the declared
			// reference with its own (the reference's name and declared type, as a store through any declared reference reads)
			everywhere(std::string(k_family) + R"JAI(
array<shared_ptr<Base>> hs = [new Base(), new Derived(), new Grand()];
t("family direct", () => { hs[0] = new Grand(); out += hs[0].who() + " "; });
t("family through", () => { shared_ptr<Base>& r = hs[2]; r = new Derived(); out += hs[2].who() + " "; });
t("other direct", () => { var o = new Other(); hs[1] = o; });
t("other through", () => { var o = new Other(); shared_ptr<Base>& r = hs[1]; r = o; });
t("other through auto", () => { var o = new Other(); auto& r = hs[1]; r = o; });
t("int direct", () => { var o = 3; hs[1] = o; });
t("int through", () => { var o = 3; shared_ptr<Base>& r = hs[1]; r = o; });
t("int through auto", () => { var o = 3; auto& r = hs[1]; r = o; });
t("null through", () => { shared_ptr<Base>& r = hs[0]; r = null; out += to_string(hs[0] == null) + " "; });
out + hs[1].who()
)JAI", "grand family direct: ok\nderived family through: ok\nother direct: Cannot assign 'shared_ptr<Other>' to element of type 'shared_ptr<Base>'\n"
       "other through: Cannot assign Other to 'r' (declared shared_ptr<Base>&)\nother through auto: Cannot assign 'shared_ptr<Other>' to element of type 'shared_ptr<Base>'\nint direct: Cannot assign 'int' to element of type 'shared_ptr<Base>'\n"
       "int through: Cannot assign int to 'r' (declared shared_ptr<Base>&)\nint through auto: Cannot assign 'int' to element of type 'shared_ptr<Base>'\ntrue null through: ok\nderived", "stores through the reference");
		});

		test("a_char_a_text_a_vector_and_a_weak_element_take_through_a_reference_what_they_take_directly", [this]() {
			const std::string rows = R"JAI(
class Node { int k = 7; }
string out = "";
function t(string tag, function f) { try { f(); out += tag + ": ok\n"; } catch (e) { out += tag + ": " + e + "\n"; } }
array<char> cs = ['a', 'b', 'c']; array<string> ss = ["a", "b"]; array<math::vec2> ps = [math::vec2(1, 2), math::vec2(3, 4)]; map<string, char> mc = {"a": 'a'}; map<string, math::vec3> mp = {"a": math::vec3(1, 2, 3)};
shared_ptr<Node> kept = make_shared<Node>(); array<weak_ptr<Node>> ws = [kept, kept]; map<string, weak_ptr<Node>> mw = {"a": kept};
void put(var& slot, var v) { slot = v; }
t("a text into a char", () => { var v = "z"; STORE(cs[0]) });
t("a longer text into a char", () => { var v = "word"; STORE(cs[1]) });
t("a char into a text", () => { var v = 'z'; STORE(ss[0]) });
t("an ivec2 into a vec2", () => { var v = math::ivec2(5, 6); STORE(ps[0]) });
t("a text into a map's char", () => { var v = "z"; STORE(mc["a"]) });
t("an ivec3 into a map's vec3", () => { var v = math::ivec3(4, 5, 6); STORE(mp["a"]) });
t("a handle into a weak_ptr", () => { var v = kept; STORE(ws[0]) });
t("a handle into a map's weak_ptr", () => { var v = kept; STORE(mw["a"]) });
t("in a range-for", () => { var v = "y"; int i = 0; for (EACH& c : cs) { if (++i == 3) { c = v; } } });
out + `${cs} ${ss} ${ps} ${mc} ${mp} ${kept.use_count()} ${ws[0].expired()} ${mw["a"].expired()}`
)JAI";
			const std::string expected = "a text into a char: ok\na longer text into a char: Cannot convert 'string' to 'char': a char takes a string of exactly one character\na char into a text: ok\nan ivec2 into a vec2: ok\n"
			                             "a text into a map's char: ok\nan ivec3 into a map's vec3: ok\na handle into a weak_ptr: ok\na handle into a map's weak_ptr: ok\nin a range-for: ok\n"
			                             "['z', 'b', 'y'] [\"z\", \"b\"] [(5.0, 6.0), (3.0, 4.0)] {\"a\": 'z'} {\"a\": (4.0, 5.0, 6.0)} 1 false false";
			auto spelled = [&rows](const std::string& before, const std::string& after, const std::string& each) {
				std::string text = rows;
				for (size_t at; (at = text.find("STORE(")) != std::string::npos;) {
					text.replace(text.find("]) }", at) + 1, 1, after);
					text.replace(at, 6, before);
				}
				return text.replace(text.find("EACH"), 4, each);
			};
			everywhere(spelled("", " = v;", "auto"), expected, "the element's own store");
			everywhere(spelled("auto& r = ", "; r = v;", "auto"), expected, "through auto&");
			everywhere(spelled("var& r = ", "; r = v;", "var"), expected, "through var&");
			everywhere(spelled("put(", ", v);", "auto"), expected, "through a var& parameter");
		});

		test("the_object_keeps_its_class_under_a_base_handle_reference", [this]() {
			everywhere(std::string(k_family) + R"JAI(
array<shared_ptr<Base>> hs = [new Base(), new Derived()];
shared_ptr<Base>& r = hs[1];
auto& a = hs[1];
to_string(reflect::type_of(r) == reflect::type_of(a)) + " " + to_string(dynamic_cast<Derived>(r) != null) + " " + to_string(dynamic_cast<Grand>(r) == null) + " " + r.who() + " " + to_string(same_object(r, a)) + " " + to_string(r).substr(0, 7)
)JAI", "true true true derived true Derived", "the object's own class");
		});

		test("an_untyped_arrays_element_has_no_declared_type_so_the_handle_decides", [this]() {
			// a var array declares nothing for its elements: the reference binds a handle of exactly its type and refuses another, and a
			// const reference to another takes a copy of the handle
			everywhere(std::string(k_family) + R"JAI(
var loose = [new Derived(), new Base()];
t("same type", () => { shared_ptr<Base>& r = loose[1]; out += r.who() + " "; });
t("a subclass", () => { shared_ptr<Base>& r = loose[0]; out += r.who() + " "; });
t("a subclass, const", () => { const shared_ptr<Base>& r = loose[0]; loose[0] = new Base(); out += r.who() + " "; });
out
)JAI", "base same type: ok\na subclass: Cannot initialize 'r' (declared shared_ptr<Base>&) with Derived\nderived a subclass, const: ok\n", "an untyped array");
		});
	}
};

} // namespace jai::foundry::tests

using reference_storage_type_tests = jai::foundry::tests::reference_storage_type_tests;
FOUNDRY_REGISTER(reference_storage_type_tests)
