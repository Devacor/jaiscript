// enum_flags: a flags enum whose members are bits in declaration order (docs/site/guide/11-kitchen-sink.html "Flags enums"): the
// declaration's rules, the empty and full values, display, saves and loads, casts, the walk and a reload that moves or drops a flag
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/jaibite.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class enum_flags_tests : public suite {
public:
	enum_flags_tests() : suite("Enum Flags") {}

	static constexpr const char* k_declarations = R"JAI(enum_flags Direction { north, east, south, west }
enum_flags Layer { ground, air, water, }
enum_flags None {}
enum Dir { up, down }
namespace geo { enum_flags Side { left, right } }
class Unit { Direction moves = cast<Direction>(5); array<Direction> path = [Direction.north, cast<Direction>(6)]; map<Direction, int> cost = {Direction::west: 4}; var any = cast<Direction>(9); }
class Holder { Direction d; var v; Direction both(Direction a) { return d | a; } void add(Direction a) { d |= a; } void fill(int n) { for (int i = 0; i < n; ++i) { d = d | cast<Direction>(1 << i); } } }
)JAI";

	static std::string in_function(const std::string& body) {
		return std::string(k_declarations) + "function drive() -> string {\nstring out = \"\";\n" + body + "\nreturn out;\n}\ndrive();\n";
	}

	static std::string at_top_level(const std::string& body) {
		return std::string(k_declarations) + "string out = \"\";\n" + body + "\nout;\n";
	}

	static std::string run(const std::string& script, bool proofs = true, uint32_t miss_every = 0, size_t workers = 0) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		e->type_proofs(proofs);
		if (miss_every != 0) { e->cells_miss_every(miss_every); }
		if (workers != 0) { e->parallel_thread_count(workers); }
		try { return e->execute(script).to_string(); }
		catch (const static_check_error& err) { return std::string(err.what()); }
		catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
	}

	// What the script prints after the declarations
	static std::string printed(const std::string& script) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		auto text = std::make_shared<std::ostringstream>();
		e->set_output_stream(text);
		try { e->execute(std::string(k_declarations) + script); }
		catch (const static_check_error& err) { return std::string(err.what()); }
		catch (const std::exception& ex) { return text->str() + "raised: " + ex.what(); }
		return text->str();
	}

	// The body's `out` at the top level and in a function, with the checker's proofs and without, and under the block lever
	void gives(const std::string& expected, const std::string& body) {
		check_eq(expected, run(at_top_level(body)), "top level: " + body);
		check_eq(expected, run(in_function(body)), "in a function: " + body);
		check_eq(expected, run(at_top_level(body), false), "top level, no proofs: " + body);
		check_eq(expected, run(in_function(body), false), "in a function, no proofs: " + body);
		if (engine::miss_injection_available()) {
			check_eq(expected, run(in_function(body), true, 1), "in a function, miss 1: " + body);
			check_eq(expected, run(in_function(body), true, 3), "in a function, miss 3: " + body);
		}
	}

	// The text the body's load or run fails with, at the top level and in a function
	void refuses(const std::string& text, const std::string& body) {
		for (const std::string& script : {at_top_level(body), in_function(body)}) {
			const std::string message = run(script);
			check_true(message.find(text) != std::string::npos, body + " -> " + message);
		}
	}

	// A whole script's load error (no declarations around it)
	void load_fails(const std::string& text, const std::string& script) {
		const std::string message = run(script);
		check_true(message.find(text) != std::string::npos, script + " -> " + message);
	}

	// The warnings a second unit's check gives after a first unit ran in the same engine, and the second unit's value
	static std::vector<std::string> warnings_of_redeclaring(const std::string& first, const std::string& second, std::string* value = nullptr) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		e->execute(first);
		try {
			const std::string result = e->execute(second).to_string();
			if (value) { *value = result; }
		} catch (const std::exception& ex) {
			if (value) { *value = std::string("raised: ") + ex.what(); }
		}
		std::vector<std::string> warnings;
		for (const auto& d : e->last_check_diagnostics().diagnostics) {
			if (d.severity == check_diagnostic::level::warning) { warnings.push_back(d.message); }
		}
		return warnings;
	}

	void forge_tests() override {
		test("the_flags_are_bits_in_declaration_order", [this]() {
			gives("1 2 4 8 ", "for (Direction d : Direction) { int n = d; out += to_string(n) + \" \"; }");
			gives("north east south west ", "for (Direction d : Direction) { out += to_string(d) + \" \"; }");
			gives("north=1 east=2 south=4 west=8 ", "for (auto [name, d] : Direction) { int n = d; out += name + \"=\" + to_string(n) + \" \"; }");
			gives("Direction Direction", "auto d = Direction.east; var v = Direction::west; out = reflect::type_of(d) + \" \" + reflect::type_of(v);");
			gives("2 4", "int a = geo::Side.right; int b = Layer.water; out = to_string(a) + \" \" + to_string(b);");
			gives("4 c", "enum_flags Mode { a, b, c } int n = Mode.c; out = to_string(n) + \" \" + to_string(Mode.c);");
			gives("0 None {}", "None n; int x = n; out = to_string(x) + \" \" + reflect::type_of(n) + \" \" + to_string(n);");
			std::string wide = "enum_flags Wide { ";
			for (int i = 0; i < 63; ++i) { wide += (i ? ", f" : "f") + std::to_string(i); }
			wide += " }\nint top = Wide.f62; to_string(top);";
			check_eq(std::string("4611686018427387904"), run(wide), "63 flags");
		});

		test("the_empty_value_is_every_slots_default_and_T_braces", [this]() {
			gives("0 {}", "Direction d; int n = d; out = to_string(n) + \" \" + to_string(d);");
			gives("Direction 0", "auto e = Direction{}; int n = e; out = reflect::type_of(e) + \" \" + to_string(n);");
			gives("0 Direction", "Holder h; int n = h.d; out = to_string(n) + \" \" + reflect::type_of(h.d);");
			gives("{}", "Direction d = cast<Direction>(0); out = to_string(d);");
		});

		test("a_resized_or_sized_enum_array_takes_the_enums_default", [this]() {
			// a plain enum's first value, an enum_flags' empty value: resize growing and shrinking, and array<T>(n), its desugaring
			gives("[up, up, up]", "array<Dir> a; a.resize(3); out = to_string(a);");
			gives("[down, up]", "array<Dir> a = [Dir.down]; a.resize(4); a.resize(2); out = to_string(a);");
			gives("[{}, {}]", "array<Direction> a; a.resize(2); out = to_string(a);");
			gives("[north, {}]", "array<Direction> a = [Direction.north]; a.resize(3); a.resize(2); out = to_string(a);");
			gives("[up, up] [{}, {}, {}] [east, east]", "auto a = array<Dir>(2); auto b = array<Direction>(3); auto c = array<Direction>(2, Direction.east); "
			      "out = to_string(a) + \" \" + to_string(b) + \" \" + to_string(c);");
			gives("[low, low] 5", "enum Pace { low = 5, high } array<Pace> a; a.resize(2); int n = a[1]; out = to_string(a) + \" \" + to_string(n);");
			gives("Dir Direction", "array<Dir> a; a.resize(1); array<Direction> b; b.resize(1); out = reflect::type_of(a[0]) + \" \" + reflect::type_of(b[0]);");
			gives("[{}, east]", "array<Direction> a; a.resize(2); a[1] |= Direction.east; out = to_string(a);");
		});

		test("a_member_value_a_duplicate_and_a_64th_flag_fail_the_load", [this]() {
			load_fails("an enum_flags member takes no value: its bit is its place in the list ('b' is bit 1)", "enum_flags Bad { a, b = 2 }");
			load_fails("an enum_flags member takes no value: its bit is its place in the list ('a' is bit 0)", "enum_flags Bad { a = 1, b }");
			load_fails("enum_flags 'Bad' declares 'a' twice", "enum_flags Bad { a, b, a }");
			load_fails("enum 'Bad' declares 'a' twice", "enum Bad { a, b, a }");
			std::string wide = "enum_flags Wide { ";
			for (int i = 0; i < 64; ++i) { wide += (i ? ", f" : "f") + std::to_string(i); }
			wide += " }";
			load_fails("enum_flags 'Wide' declares a 64th flag ('f63'): an enum_flags holds at most 63 (bits 0 to 62)", wide);
		});

		test("a_flags_value_shows_its_flags_names_joined_by_a_bar", [this]() {
			gives("north|south", "out = to_string(cast<Direction>(5));");
			gives("east", "Direction d = Direction.east; out = to_string(d);");
			gives("north|east|south|west", "out = to_string(cast<Direction>(15));");
			gives("[north|east, {}, west]", "array<Direction> a = [cast<Direction>(3), Direction{}, Direction.west]; out = to_string(a);");
			gives("{north|east: 1}", "map<Direction, int> m; m[cast<Direction>(3)] = 1; out = to_string(m);");
			gives("north|east,{},west", "array<Direction> a = [cast<Direction>(3), Direction{}, Direction.west]; out = a.join(\",\");");
			gives("x east|south", "string s = \"x \"; s += to_string(cast<Direction>(6)); out = s;");
			gives("east|south 6", "Direction d = cast<Direction>(6); out = format(\"{} {:d}\", d, d);");
			gives("  east|south|", "out = format(\"{:>12}|\", cast<Direction>(6));");
			gives("v=east|west", "Direction d = cast<Direction>(10); out = `v=${d}`;");
			gives("Direction east|west", "var v = cast<Direction>(10); out = reflect::type_of(v) + \" \" + to_string(v);");
			check_eq(std::string("north|south {}\n"), printed("print(\"{} {}\", cast<Direction>(5), Direction{});"));
		});

		test("cast_takes_an_int_made_of_the_flags", [this]() {
			gives("{} north|east|south|west", "out = to_string(cast<Direction>(0)) + \" \" + to_string(cast<Direction>(15));");
			gives("east|south", "var v = 6; Direction d = cast<Direction>(v); out = to_string(d);");
			refuses("Cannot cast 16 to 'Direction': not one of its values", "Direction d = cast<Direction>(16);");
			refuses("Cannot cast -1 to 'Direction': not one of its values", "int n = -1; Direction d = cast<Direction>(n);");
			refuses("Cannot cast 8 to 'Layer': not one of its values", "Layer l = cast<Layer>(8);");
		});

		test("a_flags_slot_saves_its_number_and_a_load_takes_a_number_or_names", [this]() {
			gives(R"({"$type":"Unit","$val":{"moves":5,"path":[1,6],"cost":{"$map":[[8,4]]},"any":{"$type":"Direction","$val":9}}})", "out = to_json(Unit());");
			gives("north|south [north, east|south] {west: 4} north|west", "Unit u = from_binary<Unit>(to_binary(Unit())); out = to_string(u.moves) + \" \" + to_string(u.path) + \" \" + to_string(u.cost) + \" \" + to_string(u.any);");
			gives("north|south [north, east|south] {west: 4} north|west", "Unit u = from_json<Unit>(to_json(Unit())); out = to_string(u.moves) + \" \" + to_string(u.path) + \" \" + to_string(u.cost) + \" \" + to_string(u.any);");
			const std::pair<const char*, const char*> loads[] = {
				{"\"north|south\"", "north|south"},
				{"\"south|north\"", "north|south"},
				{"\" east | west \"", "east|west"},
				{"\"{}\"", "{}"},
				{"\"east\"", "east"},
				{"10", "east|west"},
				{"0", "{}"},
			};
			for (const auto& [saved, shown] : loads) {
				gives(shown, std::string("Unit u = from_json<Unit>(`{\"$type\":\"Unit\",\"$val\":{\"moves\":") + saved + "}}`); out = to_string(u.moves);");
				gives(shown, std::string("auto a = from_json<array<Direction>>(`[") + saved + "]`); out = to_string(a[0]);");
			}
			gives("Direction east|west", "var back = from_json(to_json(cast<Direction>(10))); out = reflect::type_of(back) + \" \" + to_string(back);");
			gives("Direction east|west", "var back = from_json(`{\"$type\":\"Direction\",\"$val\":\"west|east\"}`); out = reflect::type_of(back) + \" \" + to_string(back);");
			gives("Direction east|west", "var back = from_binary(to_binary(cast<Direction>(10))); out = reflect::type_of(back) + \" \" + to_string(back);");
			refuses("from_json: 16 is not a value of 'Direction'", "auto a = from_json<array<Direction>>(`[16]`);");
			refuses("from_json: -1 is not a value of 'Direction'", "auto a = from_json<array<Direction>>(`[-1]`);");
			refuses("from_json: 'lava' is not a value of 'Direction'", "auto a = from_json<array<Direction>>(`[\"lava\"]`);");
			refuses("from_json: 'north|lava' is not a value of 'Direction'", "auto a = from_json<array<Direction>>(`[\"north|lava\"]`);");
			refuses("from_json: 'north||east' is not a value of 'Direction'", "auto a = from_json<array<Direction>>(`[\"north||east\"]`);");
			refuses("from_json: '' is not a value of 'Direction'", "auto a = from_json<array<Direction>>(`[\"\"]`);");
		});

		test("a_bite_keeps_the_declarations_kind", [this]() {
			auto e = make_engine();
			jai::stdlib::register_all(e);
			auto bite = e->jaibite("enum_flags Direction { north, east, south } to_string(cast<Direction>(5));");
			const std::vector<uint8_t> bytes = bite.save_bytes();
			auto other = make_engine();
			jai::stdlib::register_all(other);
			auto loaded = other->jaibite_load_bytes(bytes);
			check_eq(std::string("north|south"), other->execute(loaded).to_string());
		});

		test("bitwise_operators_between_values_of_one_flags_type_give_the_type", [this]() {
			gives("north|east Direction", "auto d = Direction.north | Direction.east; out = to_string(d) + \" \" + reflect::type_of(d);");
			gives("east Direction", "Direction d = cast<Direction>(7) & cast<Direction>(10); out = to_string(d) + \" \" + reflect::type_of(d);");
			gives("north|west", "Direction d = cast<Direction>(3) ^ cast<Direction>(10); out = to_string(d);");
			gives("east|south|west Direction", "auto d = ~Direction.north; out = to_string(d) + \" \" + reflect::type_of(d);");
			gives("north|east|south|west {} {}", "out = to_string(~Direction{}) + \" \" + to_string(~~Direction{}) + \" \" + to_string(~None{});");
			gives("15 true", "int n = ~Direction{}; out = to_string(n) + \" \" + to_string((Direction.north | Direction.east) == cast<Direction>(3));");
			gives("north|east", "Direction a = Direction.north; Direction b = Direction.east; Direction c = a | b; out = to_string(c);");
			gives("north|east north|east", "var a = Direction.north; var b = Direction.east; var c = a | b; auto d = a | Direction.east; out = to_string(c) + \" \" + to_string(d);");
			gives("north|south|west", "Direction d = Direction.north; d |= Direction.south; d |= Direction.west; out = to_string(d);");
			gives("south", "Direction d = cast<Direction>(13); d &= cast<Direction>(6); out = to_string(d);");
			gives("north|south", "Direction d = cast<Direction>(3); d ^= cast<Direction>(6); out = to_string(d);");
			gives("Directionnorth|east", "var v = Direction.north; v |= Direction.east; out = reflect::type_of(v) + to_string(v);");
			gives("int3", "var v = Direction.north; v += 2; out = reflect::type_of(v) + to_string(v);");
			gives("int5 int3 int4 int-2", "var a = Direction.north | 4; var b = Direction.east + 1; var c = Direction.east << 1; var d = -Direction.east; "
			      "out = reflect::type_of(a) + to_string(a) + \" \" + reflect::type_of(b) + to_string(b) + \" \" + reflect::type_of(c) + to_string(c) + \" \" + reflect::type_of(d) + to_string(d);");
			gives("int3", "int bits = Direction.north | Direction.east; var v = bits; out = reflect::type_of(v) + to_string(v);");
			gives("true false true", "Direction d = cast<Direction>(3); out = to_string(d == cast<Direction>(3)) + \" \" + to_string(d == Direction.north) + \" \" + to_string(d == 3);");
		});

		test("every_slot_kind_holds_a_combination", [this]() {
			gives("north|east", "Holder h; h.d = Direction.north; h.d |= Direction.east; out = to_string(h.d);");
			gives("east|west [north, east|west]", "array<Direction> a = [Direction.north, Direction.east]; a[1] |= Direction.west; out = to_string(a[1]) + \" \" + to_string(a);");
			gives("north|south", "map<string, Direction> m; m[\"k\"] = Direction.north; m[\"k\"] |= Direction.south; out = to_string(m[\"k\"]);");
			gives("north|east north|east", "Direction d = Direction.north; var& r = d; r |= Direction.east; out = to_string(d) + \" \" + to_string(r);");
			gives("north|east", "Direction d = Direction.north; Direction& r = d; r = r | Direction.east; out = to_string(d);");
			gives("east|south", "auto both = [](Direction a, Direction b) -> Direction { return a | b; }; out = to_string(both(Direction.east, Direction.south));");
			gives("north|east|south|west", "Direction acc; for (Direction d : Direction) { acc |= d; } out = to_string(acc);");
			gives("north|east|south|west", "var acc = Direction{}; for (int i = 0; i < 4; ++i) { acc = acc | cast<Direction>(1 << i); } out = to_string(acc);");
			gives("[north|east, north|east, north|east]", "array<Direction> a; for (int i = 0; i < 3; ++i) { a.push(Direction.east | Direction.north); } out = to_string(a);");
			gives("[east|west, east|west]", "Holder h; h.d = Direction.east; array<Direction> a; for (int i = 0; i < 2; ++i) { a.push(h.d | Direction.west); } out = to_string(a);");
			gives("7 Direction", "int bits = 0; Direction last; for (int i = 0; i < 3; ++i) { last = last | cast<Direction>(1 << i); bits = bits | last; } out = to_string(bits) + \" \" + reflect::type_of(last);");
			gives("south|west 16", "var v = Direction{}; int n = 0; for (int i = 0; i < 4; ++i) { v = ~v & Direction.west; n += v; } v = v | Direction.south | Direction.west; out = to_string(v) + \" \" + to_string(n);");
			gives("north|east", "function join(Direction a, Direction b) -> Direction { return a | b; }\nout = to_string(join(Direction.north, Direction.east));");
			gives("north|east|south|west Direction", "function join(Direction a, Direction b) -> Direction { return a | b; }\nDirection acc; for (int i = 0; i < 4; ++i) { acc = join(acc, cast<Direction>(1 << i)); } out = to_string(acc) + \" \" + reflect::type_of(acc);");
			gives("[north|east, east|south]", "array<Direction> a = [Direction.north, Direction.east]; array<Direction> b = [Direction.east, Direction.south]; array<Direction> c; for (int i = 0; i < 2; ++i) { c.push(a[i] | b[i]); } out = to_string(c);");
			gives("north|east Direction", "var a = Direction.north; var b = Direction.east; var c = a | b; out = to_string(c) + \" \" + reflect::type_of(c);");
			gives("north|east Direction", "Direction a = Direction.north; Direction b = Direction.east; var c = a | b; var d = ~c; d = ~d; out = to_string(d) + \" \" + reflect::type_of(d);");
			gives("Direction", "function pick(Direction d) -> string { return \"Direction\"; } function pick(int n) -> string { return \"int\"; }\nout = pick(Direction.north | Direction.east);");
			gives("caught north|south", "try { throw Direction.north | Direction.south; } catch (Direction e) { out = \"caught \" + to_string(e); }");
		});

		test("a_fresh_result_lands_in_every_slot_kind", [this]() {
			gives("north|east north|eastDirection", "Holder h; Direction a = Direction.north; Direction b = Direction.east; h.d = a | b; h.v = a | b; out = to_string(h.d) + \" \" + to_string(h.v) + reflect::type_of(h.v);");
			gives("north|west north|westDirection", "map<string, Direction> m; Direction a = Direction.north; m[\"k\"] = a | Direction.west; map<string, var> n; n[\"k\"] = a | Direction.west; "
			      "out = to_string(m[\"k\"]) + \" \" + to_string(n[\"k\"]) + reflect::type_of(n[\"k\"]);");
			gives("[east|south][east|south]Direction", "array<Direction> e = [Direction{}]; array<var> g = [0]; Direction a = Direction.south; e[0] = a | Direction.east; g[0] = a ^ Direction.east; "
			      "out = to_string(e) + to_string(g) + reflect::type_of(g[0]);");
			gives("east|westDirection", "auto both = [](Direction a, Direction b) { return a | b; }; var r = both(Direction.east, Direction.west); out = to_string(r) + reflect::type_of(r);");
			gives("north|east|west north|east", "Holder h; h.d = Direction.north; h.add(Direction.east); out = to_string(h.both(Direction.west)) + \" \" + to_string(h.d);");
			gives("north|east|south|west east", "Holder h; for (int i = 0; i < 4; ++i) { h.d = h.d | cast<Direction>(1 << i); h.v = h.d & Direction.east; } out = to_string(h.d) + \" \" + to_string(h.v);");
			gives("north|east|south", "Holder h; h.fill(3); out = to_string(h.d);");
		});

		test("a_switch_over_a_flags_value_matches_a_combination_exactly", [this]() {
			const std::string body = "string pick(Direction d) { switch (d) { case Direction.north | Direction.east: return \"ne\"; case Direction.north: return \"n\"; default: return \"other\"; } }\n"
			                         "out = pick(Direction.north | Direction.east) + \" \" + pick(Direction.north) + \" \" + pick(Direction.north | Direction.south) + \" \" + pick(Direction{});";
			check_eq(std::string("ne n other other"), run(std::string(k_declarations) + "string out = \"\";\n" + body + "\nout;\n"));
		});

		test("bitwise_operators_between_two_enum_types_one_of_them_flags_are_refused", [this]() {
			refuses("cannot apply '|' to 'Direction' and 'Layer': an enum_flags value combines only with its own type; cast<int> both to mix their bits", "auto x = Direction.north | Layer.air;");
			refuses("cannot apply '&' to 'Dir' and 'Direction': an enum_flags value combines only with its own type; cast<int> both to mix their bits", "auto x = Dir.down & Direction.east;");
			refuses("cannot apply '|=' to 'Direction' and 'Layer': an enum_flags value combines only with its own type; cast<int> both to mix their bits", "Direction d; d |= Layer.air;");
			refuses("Cannot apply | to 'Direction' and 'Layer': an enum_flags value combines only with its own type", "var a = Direction.north; var b = Layer.air; var c = a | b;");
			refuses("Cannot apply ^ to 'Dir' and 'Direction': an enum_flags value combines only with its own type", "var a = Dir.down; var b = Direction.east; var c = a ^ b;");
			refuses("Cannot apply & to 'Direction' and 'Layer': an enum_flags value combines only with its own type", "var a = Direction.north; a &= Layer.air;");
			gives("int3", "int a = Direction.north; int b = Layer.air; var c = a | b; out = reflect::type_of(c) + to_string(c);");
			gives("int3", "var c = cast<int>(Direction.north) | cast<int>(Layer.air); out = reflect::type_of(c) + to_string(c);");
		});

		test("an_int_result_does_not_enter_a_flags_slot", [this]() {
			refuses("cannot assign 'int' to 'd' declared 'Direction': cast<Direction>(n) converts an int that is one of its values", "Direction d; d |= 4;");
			refuses("cannot assign 'int' to 'd' declared 'Direction': cast<Direction>(n) converts an int that is one of its values", "Direction d; d += 1;");
			refuses("cannot apply '++' to 'Direction'", "Direction d; d++;");
			refuses("cannot initialize 'd' declared 'Direction' with 'int': cast<Direction>(n) converts an int that is one of its values", "Direction d = Direction.north | 2;");
			refuses("Cannot assign int to 'r' (declared Direction&)", "Direction d = Direction.north; var& r = d; r |= 4;");
		});

		test("a_comparison_beside_a_bitwise_operator_names_its_regrouping", [this]() {
			refuses("cannot apply '|' to 'bool' and 'Direction' (it raises 'Bitwise | requires integer operands'); '==' binds tighter than '|': write northEast == (Direction.north | Direction.east)",
			        "Direction northEast = Direction.north | Direction.east; bool b = northEast == Direction.north | Direction.east;");
			gives("true", "Direction northEast = Direction.north | Direction.east; out = to_string(northEast == (Direction.north | Direction.east));");
			refuses("cannot apply '&' to 'int' and 'bool' (it raises 'Bitwise & requires integer operands'); '!=' binds tighter than '&': write (mask & Direction::east) != 0",
			        "int mask = 3; bool b = mask & Direction::east != 0;");
			refuses("cannot apply '^' to 'bool' and 'int' (it raises 'Bitwise ^ requires integer operands'); '<' binds tighter than '^': write a < (b ^ 3)", "int x = 1; bool b = x + 1 < x * 2 ^ 3;");
			refuses("cannot apply '|' to 'bool' and 'bool' (it raises 'Bitwise | requires integer operands'); convert one operand", "int x = 1; bool b = x == 1 | x == 2;");
		});

		test("contains_and_its_kin_answer_on_a_flags_value", [this]() {
			gives("true false true true", "Direction nw = Direction.north | Direction.west; out = to_string(nw.contains(Direction.north)) + \" \" + to_string(nw.contains(Direction.east)) + \" \" + "
			      "to_string(nw.contains(Direction.north | Direction.west)) + \" \" + to_string(nw.contains(Direction{}));");
			gives("true false", "Direction nw = Direction.north | Direction.west; out = to_string(nw.contains_any(Direction.west, Direction.south)) + \" \" + to_string(nw.contains_any(Direction.east, Direction.south));");
			gives("false true true", "Direction nw = Direction.north | Direction.west; out = to_string(nw.contains_all(Direction.north, Direction.south)) + \" \" + to_string(nw.contains_all(Direction.north, Direction.west)) + \" \" + "
			      "to_string(nw.contains_all(Direction.north | Direction.west));");
			gives("true false", "Direction nw = Direction.north | Direction.west; out = to_string(nw.contains_none(Direction.east, Direction.south)) + \" \" + to_string(nw.contains_none(Direction.east, Direction.west));");
			gives("true false", "Direction none = Direction{}; out = to_string(none.empty()) + \" \" + to_string(Direction.north.empty());");
			gives("true true", "var v = Direction.north | Direction.east; out = to_string(v.contains(Direction.east)) + \" \" + to_string(v.contains_any(Direction.north, Direction.south));");
			gives("true", "Holder h; h.d = Direction.south; array<Direction> a = [h.d]; out = to_string(a[0].contains(Direction.south));");
			gives("2", "int n = 0; for (int i = 0; i < 6; ++i) { Direction d = cast<Direction>(i); if (d.contains(Direction.east)) { n += 1; } } out = to_string(n);");
			gives("2", "int n = 0; array<Direction> all = [Direction.north, Direction.east | Direction.south, Direction{}, Direction.south]; for (Direction d : all) { if (d.contains_any(Direction.south)) { n += 1; } } out = to_string(n);");
			gives("true", "auto has = [](Direction d, Direction f) { return d.contains(f); }; out = to_string(has(Direction.north | Direction.east, Direction.east));");
		});

		test("a_flags_method_refuses_a_wrong_count_or_argument", [this]() {
			refuses("'contains' on 'Direction' takes exactly one argument", "Direction d; bool b = d.contains(Direction.north, Direction.east);");
			refuses("'contains_any' on 'Direction' takes at least one argument", "Direction d; bool b = d.contains_any();");
			refuses("'empty' on 'Direction' takes no arguments", "Direction d; bool b = d.empty(Direction.north);");
			refuses("'contains' takes values of 'Direction', not 'Layer'", "Direction d; bool b = d.contains(Layer.air);");
			refuses("'contains_all' takes values of 'Direction', not 'int'", "Direction d; bool b = d.contains_all(Direction.north, 2);");
			refuses("Direction has no member 'size'", "Direction d; int n = d.size();");
			refuses("'contains' is a method of Direction; call it with d.contains() or wrap the call in a lambda", "Direction d; auto f = d.contains;");
			refuses("int has no member 'contains'", "int n = 3; bool b = n.contains(Direction.north);");
			refuses("'contains' on 'Direction' takes exactly one argument", "var d = Direction.north; var b = d.contains(Direction.north, Direction.east);");
			refuses("'contains_none' on 'Direction' takes at least one argument", "var d = Direction.north; var b = d.contains_none();");
			refuses("'contains' takes values of 'Direction', not 'Layer'", "var d = Direction.north; var l = Layer.air; var b = d.contains(l);");
			refuses("'contains_any' takes values of 'Direction', not 'int'", "var d = Direction.north; var n = 2; var b = d.contains_any(Direction.east, n);");
			refuses("Direction has no member 'size'", "var d = Direction.north; var n = d.size();");
			refuses("'contains' is a method of Direction; call it with d.contains() or wrap the call in a lambda", "var d = Direction.north; var f = d.contains;");
			refuses("int has no member 'contains'", "var n = Dir.down; var b = n.contains(Dir.down);");
		});

		test("a_flags_value_is_no_condition", [this]() {
			refuses("a 'Direction' is not a condition: write !d.empty()", "Direction d; if (d) { out = \"x\"; }");
			refuses("a 'Direction' is not a condition: write d.contains(Direction.north)", "Direction d; if (d & Direction.north) { out = \"x\"; }");
			refuses("a 'Direction' is not a condition: write !d.empty()", "Direction d; bool b = !d;");
			refuses("a 'Direction' is not a condition: write !d.empty()", "Direction d; bool b = d && true;");
			refuses("a 'Direction' is not a condition: write !d.empty()", "Direction d; int n = d ? 1 : 2;");
			refuses("a 'Direction' is not a condition: write !d.empty()", "Direction d; while (d) { break; }");
			refuses("cannot initialize 'b' declared 'bool' with 'Direction': write !x.empty()", "Direction d; bool b = d;");
			refuses("a 'Direction' is not a condition: write !d.empty()", "Direction d; bool b = cast<bool>(d);");
			refuses("a 'Direction' is not a condition: write !x.empty() or x.contains(f)", "var d = Direction.north; if (d) { out = \"x\"; }");
			refuses("a 'Direction' is not a condition: write !x.empty() or x.contains(f)", "var d = Direction.north; var b = !d;");
			refuses("Cannot initialize 'b' (declared bool) with Direction", "var d = Direction.north; bool b = d;");
			refuses("Cannot cast 'Direction' to 'bool'", "var d = Direction.north; bool b = cast<bool>(d);");
			gives("truthy", "Dir d = Dir.down; if (d) { out = \"truthy\"; }");
			gives("yes", "Direction d = Direction.east; if (!d.empty() && d.contains(Direction.east)) { out = \"yes\"; }");
		});

		test("a_range_for_over_a_flags_value_walks_the_flags_it_holds", [this]() {
			gives("east west ", "Direction d = Direction.east | Direction.west; for (Direction f : d) { out += to_string(f) + \" \"; }");
			gives("east=2 west=8 ", "Direction d = Direction.east | Direction.west; for (auto [name, f] : d) { int n = f; out += name + \"=\" + to_string(n) + \" \"; }");
			gives("", "Direction d; for (Direction f : d) { out += \"x\"; }");
			gives("DirectionDirection", "var d = Direction.north | Direction.south; for (auto f : d) { out += reflect::type_of(f); }");
			gives("1 4 ", "Direction d = Direction.north | Direction.south; for (int n : d) { out += to_string(n) + \" \"; }");
			gives("north east south west ", "for (Direction f : ~Direction{}) { out += to_string(f) + \" \"; }");
			refuses("cannot initialize 's' declared 'string' with 'Direction'", "Direction d = Direction.north; for (string s : d) { out += s; }");
		});

		test("generics_and_parallel_bodies_hold_flags_values", [this]() {
			const std::string box = std::string(k_declarations) + "class Box<T> { T held; }\nBox<Direction> b; b.held = Direction.north | Direction.east; b.held |= Direction.west;\n"
			                        "to_string(b.held) + \" \" + reflect::type_of(b.held);";
			check_eq(std::string("north|east|west Direction"), run(box));
			for (const size_t workers : {size_t(1), size_t(3)}) {
				const std::string body = std::string(k_declarations) + "array<Direction> out = [Direction{}, Direction{}, Direction{}, Direction{}];\n"
				                         "parallel_for (int i = 0; i < 4; ++i) { Direction d = cast<Direction>(1 << i); out[i] = d | Direction::north; }\n"
				                         "to_string(out);";
				check_eq(std::string("[north, north|east, north|south, north|west]"), run(body, true, 0, workers), "workers " + std::to_string(workers));
			}
		});

		test("a_later_declaration_that_moves_or_drops_a_flag_warns_and_live_values_keep_their_bits", [this]() {
			const std::string first = "enum_flags Direction { north, east, south, west } Direction kept = cast<Direction>(10); var held = Direction.west;";
			std::string value;
			std::vector<std::string> warnings = warnings_of_redeclaring(first, "enum_flags Direction { north, south, east, west } int n = kept; to_string(kept) + \" \" + to_string(n) + \" \" + reflect::type_of(kept);", &value);
			check_eq((size_t)1, warnings.size(), "a move warns once");
			check_true(!warnings.empty() && warnings[0].find("reload of 'Direction' renumbers south (4 -> 2), east (2 -> 4): live values keep their numbers; a hot_reload_migrate hook can remap them") != std::string::npos, warnings.empty() ? std::string("none") : warnings[0]);
			check_eq(std::string("south|west 10 Direction"), value);
			warnings = warnings_of_redeclaring(first, "enum_flags Direction { north, east, south } int n = held; to_string(held) + \" \" + to_string(n) + \" \" + to_json(held);", &value);
			check_eq((size_t)1, warnings.size(), "a drop warns once");
			check_true(!warnings.empty() && warnings[0].find("reload of 'Direction' drops west (8): live values keep their numbers; a hot_reload_migrate hook can remap them") != std::string::npos, warnings.empty() ? std::string("none") : warnings[0]);
			check_eq(std::string(R"(8 8 {"$type":"Direction","$val":8})"), value);
			warnings = warnings_of_redeclaring(first, "enum_flags Direction { north, east, south } var back = from_json(to_json(held));", &value);
			check_eq(std::string("raised: 8 is not a value of 'Direction'"), value);
			warnings = warnings_of_redeclaring(first, "enum Direction { north, east } to_string(kept);", &value);
			check_true(!warnings.empty() && warnings[0].find("reload of 'Direction' as enum renumbers north (1 -> 0), east (2 -> 1) and drops south (4), west (8): live values keep their numbers; a hot_reload_migrate hook can remap them") != std::string::npos, warnings.empty() ? std::string("none") : warnings[0]);
			warnings = warnings_of_redeclaring("enum Direction { north, east } Direction kept = Direction.east;", "enum_flags Direction { north, east } to_string(kept);", &value);
			check_true(!warnings.empty() && warnings[0].find("reload of 'Direction' as enum_flags renumbers north (0 -> 1), east (1 -> 2): live values keep their numbers; a hot_reload_migrate hook can remap them") != std::string::npos, warnings.empty() ? std::string("none") : warnings[0]);
			check_eq(std::string("north"), value, "the plain value 1 keeps its number, which names north among the flags");
			check_eq((size_t)0, warnings_of_redeclaring(first, "enum_flags Direction { north, east, south, west } 1;").size(), "the same declaration");
			check_eq((size_t)0, warnings_of_redeclaring(first, "enum_flags Direction { north, east, south, west, up } 1;").size(), "an appended flag");
			auto warns = [&](const std::string& a_first, const std::string& a_second, const std::string& a_expected, const std::string& a_what) {
				const std::vector<std::string> said = warnings_of_redeclaring(a_first, a_second);
				check_eq((size_t)1, said.size(), a_what + ": one warning");
				check_eq(a_expected + std::string(": live values keep their numbers; a hot_reload_migrate hook can remap them"), said.empty() ? std::string("none") : said[0].substr(said[0].find("reload of")), a_what);
			};
			warns("enum Dir { a, b }", "enum Dir { b, a } 1;", "reload of 'Dir' renumbers b (1 -> 0), a (0 -> 1)", "a plain enum reordered");
			warns("enum Dir { n, e, s, w }", "enum Dir { n, x, e, s, w } 1;", "reload of 'Dir' renumbers e (1 -> 2), s (2 -> 3), w (3 -> 4)", "a member inserted");
			warns("enum Dir { n, e, s, w }", "enum Dir { n, s, w } 1;", "reload of 'Dir' renumbers s (2 -> 1), w (3 -> 2) and drops e (1)", "a member removed");
			warns("enum Big { a, b, c, d, e }", "enum Big { z, a, b, c, d, e } 1;", "reload of 'Big' renumbers every member", "every member moved");
			warns("enum Big { a, b, c, d, e, f }", "enum Big { a, z, b, c, d, e, f } 1;", "reload of 'Big' renumbers b (1 -> 2), c (2 -> 3), d (3 -> 4), e (4 -> 5) and 1 more", "five of six moved");
			warns("enum Big { a, b, c, d, e }", "enum_flags Big { a, b, c, d, e } 1;", "reload of 'Big' as enum_flags renumbers every member", "every member of the other kind");
			warns("enum Two { a = 1, b = 2 }", "enum_flags Two { a, b } 1;", "reload of 'Two' as enum_flags keeps every member's number", "the other kind, the same numbers");
			check_eq((size_t)0, warnings_of_redeclaring("enum Dir { a, b }", "enum Dir { a, b, c } 1;").size(), "a plain enum with a member appended");
		});
	}
};

}

using enum_flags_tests = jai::foundry::tests::enum_flags_tests;
FOUNDRY_REGISTER(enum_flags_tests)
