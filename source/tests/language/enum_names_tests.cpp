// An enum's values by name: the typed walk over an enum in declaration order, the name a value shows and saves as, the record a var
// slot's value saves as, and the declaration's own rules (docs/site/guide/11-kitchen-sink.html "Enums")
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/type_checker.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class enum_names_tests : public suite {
public:
	enum_names_tests() : suite("Enum Names") {}

	static constexpr const char* k_declarations = R"JAI(enum Dir { north, east, south, west }
enum Mode { low, high, max = high, off = 7, idle = low }
enum None {}
namespace geo {
	enum Axis { z, y, x }
	function walk() -> string { string o = ""; for (Axis a : Axis) { o += to_string(a + 0); } for (auto [name, a] : Axis) { o += name; } return o; }
}
function show(const map<string,int>& m) -> string { string o = ""; for (auto kv : m) { o += kv.first + to_string(kv.second + 0); } return o; }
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

	static constexpr const char* k_saved_classes = R"JAI(class Tile { Dir facing = Dir.south; Mode mode = Mode.max; array<Dir> path = [Dir.north, Dir.west]; map<Dir, int> cost = {Dir::west: 4, Dir::north: 1}; map<string, Dir> named = {"home": Dir.east}; int steps = 3; }
class Loose { var any = Dir.east; array<var> list = [Dir.north, 1, "t"]; map<string, var> bag = {"d": Dir.west}; map<var, int> keyed = {}; }
)JAI";

	// The body's `out` at the top level, after the classes the save tests share
	static std::string saving(const std::string& body) {
		return std::string(k_declarations) + k_saved_classes + "string out = \"\";\n" + body + "\nout;\n";
	}

	// What the script prints
	static std::string printed(const std::string& script, bool proofs = true) {
		auto e = make_engine();
		jai::stdlib::register_all(e);
		e->type_proofs(proofs);
		auto text = std::make_shared<std::ostringstream>();
		e->set_output_stream(text);
		try { e->execute(std::string(k_declarations) + script); }
		catch (const static_check_error& err) { return std::string(err.what()); }
		catch (const std::exception& ex) { return text->str() + "raised: " + ex.what(); }
		return text->str();
	}

	// The body's `out` at the top level and in a function, with the checker's proofs and without
	void gives(const std::string& expected, const std::string& body) {
		check_eq(expected, run(at_top_level(body)), "top level: " + body);
		check_eq(expected, run(in_function(body)), "in a function: " + body);
		check_eq(expected, run(at_top_level(body), false), "top level, no proofs: " + body);
		check_eq(expected, run(in_function(body), false), "in a function, no proofs: " + body);
		if (engine::miss_injection_available()) {   // the lever: a block that misses at every instruction, and at every third
			check_eq(expected, run(in_function(body), true, 1), "in a function, miss 1: " + body);
			check_eq(expected, run(in_function(body), true, 3), "in a function, miss 3: " + body);
		}
	}

	void refuses(const std::string& text, const std::string& body) {
		for (const std::string& script : {at_top_level(body), in_function(body)}) {
			const std::string message = run(script);
			check_true(message.find(text) != std::string::npos, body + " -> " + message);
		}
	}

	void forge_tests() override {
		test("a_range_for_over_an_enums_name_walks_its_values_in_declaration_order", [this]() {
			gives("Dir0 Dir1 Dir2 Dir3 ", "for (Dir d : Dir) { out += reflect::type_of(d) + to_string(d + 0) + \" \"; }");
			gives("Dir0Dir1Dir2Dir3", "for (auto d : Dir) { out += reflect::type_of(d) + to_string(d + 0); }");
			gives("DirstringDirstringDirstringDirstring", "for (var d : Dir) { out += reflect::type_of(d); d = \"s\"; out += reflect::type_of(d); }");
			gives("int0int1int2int3", "for (int n : Dir) { out += reflect::type_of(n) + to_string(n); }");
			gives("0123", "for (const Dir& d : Dir) { out += to_string(d + 0); }");
			gives("0123", "for (const auto& d : Dir) { out += to_string(d + 0); }");
			gives("Dir0Dir1Dir2Dir3", "for (auto& d : Dir) { out += reflect::type_of(d) + to_string(d + 0); }");
			gives("13", "for (Dir d : Dir) { if (d == Dir.north) { continue; } if (d == Dir.south) { continue; } out += to_string(d + 0); }");
			gives("01", "for (Dir d : Dir) { if (d == Dir.south) { break; } out += to_string(d + 0); }");
			gives("6", "int pairs = 0; for (Dir a : Dir) { for (Dir b : Dir) { if (b + 0 > a + 0) { pairs += 1; } } } out = to_string(pairs);");
			gives("east", "Dir found = Dir.north; for (Dir d : Dir) { if (d + 0 == 1) { found = d; } } out = found == Dir.east ? \"east\" : \"other\";");
			gives("3210", "array<Dir> seen; for (Dir d : Dir) { seen.push(d); } for (int i = seen.size() - 1; i >= 0; --i) { out += to_string(seen[i] + 0); }");
			gives("0123", "auto each = [](Dir d) { return to_string(d + 0); }; for (Dir d : Dir) { out += each(d); }");
		});

		test("an_enum_declared_again_keeps_its_type_and_its_live_values_their_numbers", [this]() {
			// a reload's four shapes: the same members, reordered, one removed, renumbered. The enum's type is the same object before and
			// after, a live value keeps its number, and it equals whatever the new declaration gives that number
			struct shape { const char* again; const char* equals; };
			const shape shapes[] = {
				{"enum Dir { north, east, south, west }", "east west"},
				{"enum Dir { west, south, east, north }", "south north"},
				{"enum Dir { north, south, west }", "south "},
				{"enum Dir { north, east = 5, south, west }", " "},
			};
			for (const shape& s : shapes) {
				for (const bool proofs : {true, false}) {
					auto e = make_engine();
					jai::stdlib::register_all(e);
					e->type_proofs(proofs);
					e->execute("enum Dir { north, east, south, west } Dir kept = Dir.east; var held = Dir.west;");
					const type_info* kept_type = e->execute("kept").get_type_info().get();
					const type_info* held_type = e->execute("held").get_type_info().get();
					const type_info* value_type = e->execute("Dir.north").get_type_info().get();
					e->execute(s.again);
					check_true(kept_type == e->execute("kept").get_type_info().get(), std::string("a typed variable's value: ") + s.again);
					check_true(held_type == e->execute("held").get_type_info().get(), std::string("a var's value: ") + s.again);
					check_true(value_type == e->execute("Dir.north").get_type_info().get(), std::string("a value the new declaration makes: ") + s.again);
					check_eq(std::string("Dir Dir 1 3 ") + s.equals,
					         e->execute("string a = \"\"; string b = \"\"; for (auto [name, d] : Dir) { if (kept == d) { a = name; } if (held == d) { b = name; } }\n"
					                    "reflect::type_of(kept) + \" \" + reflect::type_of(held) + \" \" + to_string(kept + 0) + \" \" + to_string(held + 0) + \" \" + a + \" \" + b;").to_string(),
					         s.again);
				}
			}
		});

		test("the_walks_variable_is_the_enums_own_type_to_the_checker", [this]() {
			refuses("cannot bind 'd' (declared Dir&) to an element of const 'Dir'; declare it const Dir& or auto&", "for (Dir& d : Dir) { out += to_string(d + 0); }");
			refuses("cannot initialize 's' declared 'string' with 'Dir'", "for (string s : Dir) { out += s; }");
			refuses("Cannot assign int to 'd' (declared Dir)", "for (auto d : Dir) { d = 5; }");   // an auto variable is judged as it runs, as over an array<int>
			refuses("cannot assign 'int' to 'd' declared 'Dir'", "for (Dir d : Dir) { d = 5; }");
			// a binding's names take the walk's types, a string and the enum, as a loop over a map<string, Dir> gives them
			refuses("cannot initialize 's' declared 'string' with 'Dir'", "for (auto [name, d] : Dir) { string s = d; }");
			refuses("cannot initialize 'n' declared 'int' with 'string'", "for (auto [name, d] : Dir) { int n = name; }");
			// a compound or a step on the walk's variable is refused as its assignment is: at load where the variable is declared the enum
			refuses("cannot assign 'int' to 'd' declared 'Dir'", "for (Dir d : Dir) { d += 1; }");
			refuses("cannot apply '++' to 'Dir'", "for (Dir d : Dir) { d++; }");
			refuses("cannot assign 'int' to 'd' declared 'Dir'", "for (auto [name, d] : Dir) { d += 1; }");
			refuses("Cannot assign int to 'd' (declared Dir)", "for (auto d : Dir) { d += 1; }");
			// a var variable and a var binding hold the enum's value as a var does: arithmetic and another type's value land
			gives("DirintDirintDirintDirint", "for (var d : Dir) { out += reflect::type_of(d); d += 1; out += reflect::type_of(d); }");
			gives("stringDirstring stringDirstring stringDirstring stringDirstring ", "for (var [name, d] : Dir) { out += reflect::type_of(name) + reflect::type_of(d); d = \"s\"; out += reflect::type_of(d) + \" \"; }");
			gives("ok", "for (auto [name, d] : Dir) { Dir kept = d; string text = name; int n = d; } out = \"ok\";");
			gives("ok", "for (auto d : Dir) { Dir kept = d; d = Dir.west; } out = \"ok\";");
		});

		test("a_reference_declared_an_enum_binds_a_slot_that_holds_one", [this]() {
			gives("33", "array<Dir> held = [Dir.east, Dir.south]; for (Dir& d : held) { d = Dir.west; } for (const Dir& d : held) { out += to_string(d + 0); }");
			gives("3Dir", "Dir d = Dir.east; Dir& r = d; r = Dir.west; out = to_string(d + 0) + reflect::type_of(d);");
			gives("3", "array<Dir> held = [Dir.east]; Dir& r = held[0]; r = Dir.west; out = to_string(held[0] + 0);");
			gives("12", "array<var> held = [Dir.east, Dir.south]; for (const Dir& d : held) { out += to_string(d + 0); }");
			gives("raised: Cannot initialize 'd' (declared Dir) with int", "array<var> held = [1]; for (Dir& d : held) { out += \"x\"; }");
			gives("1023", "for (Dir& d : Dir.values()) { out += to_string(d + 0); }");
		});

		test("a_parameter_declared_a_reference_to_an_enum_binds_a_variable_a_field_and_an_element", [this]() {
			const std::string functions = std::string(k_declarations) +
				"class Holder { Dir facing = Dir.east; array<Dir> path = [Dir.east]; }\n"
				"function turn(Dir& d) { d = Dir.south; }\n"
				"function number(const Dir& d) -> int { return d + 0; }\n";
			const std::pair<const char*, const char*> cases[] = {
				{"2Dir", "Dir d = Dir.east; turn(d); out = to_string(d + 0) + reflect::type_of(d);"},
				{"2 2", "Holder h; turn(h.facing); turn(h.path[0]); out = to_string(h.facing + 0) + \" \" + to_string(h.path[0] + 0);"},
				{"3", "Holder h; Dir& r = h.facing; r = Dir.west; out = to_string(h.facing + 0);"},
				{"2Dir", "var v = Dir.east; turn(v); out = to_string(v + 0) + reflect::type_of(v);"},
				{"133", "Dir d = Dir.east; Holder h; h.facing = Dir.west; out = to_string(number(d)) + to_string(number(Dir.west)) + to_string(number(h.facing));"},
			};
			for (const auto& [expected, body] : cases) {
				for (const bool proofs : {true, false}) {
					check_eq(std::string(expected), run(functions + "string out = \"\";\n" + body + "\nout;\n", proofs), std::string("top level: ") + body);
					check_eq(std::string(expected), run(functions + "function drive() -> string {\nstring out = \"\";\n" + body + "\nreturn out;\n}\ndrive();\n", proofs), std::string("in a function: ") + body);
				}
			}
			const std::string refused = run(functions + "int n = 3; turn(n);");
			check_true(refused.find("cannot bind 'int' to 'd' declared 'Dir&'") != std::string::npos, refused);
		});

		test("an_auto_declared_with_one_enums_values_is_a_container_of_that_enum", [this]() {
			gives("array<Dir> Dir Dir", "auto lit = [Dir.west, Dir::east]; out = reflect::type_name(lit) + \" \" + reflect::type_of(lit[0]); for (auto d : lit) { out = out + \" \" + reflect::type_of(d); break; }");
			gives("3 2", "auto lit = [Dir.west]; Dir d = lit[0]; lit.push(Dir.south); lit[0] = lit[1]; out = to_string(d + 0) + \" \" + to_string(lit[0] + 0);");
			gives("array<Dir> Dir", "Dir a = Dir.east; var b = Dir.west; auto lit = [a, b]; out = reflect::type_name(lit) + \" \" + reflect::type_of(lit[1]);");
			gives("array<Dir>", "array<auto> lit = [Dir.west, Dir.east]; out = reflect::type_name(lit);");
			gives("map<Dir,int> map<string,Dir> map<Dir,Mode>", "auto keyed = {Dir::east: 1}; auto valued = {\"a\": Dir.east}; auto both = {Dir::east: Mode.low}; "
			      "out = reflect::type_name(keyed) + \" \" + reflect::type_name(valued) + \" \" + reflect::type_name(both);");
			gives("map<Dir,int>", "map<auto, int> keyed = {Dir::east: 1}; out = reflect::type_name(keyed);");
			// a literal that mixes an enum's value with an int, or two enums, is the array of ints it was
			gives("array<int> int array<int> int", "auto mixed = [Dir.west, 1]; auto two = [Dir.west, Mode.high]; "
			      "out = reflect::type_name(mixed) + \" \" + reflect::type_of(mixed[0]) + \" \" + reflect::type_name(two) + \" \" + reflect::type_of(two[1]);");
			gives("map<int,int> map<string,int>", "auto keyed = {Dir::east: 1, 7: 2}; auto valued = {\"a\": Dir.east, \"b\": Mode.low}; out = reflect::type_name(keyed) + \" \" + reflect::type_name(valued);");
			// a var holds the literal as written: an untyped array of the enum's values
			gives("array Dir", "var lit = [Dir.west, Dir.east]; out = reflect::type_name(lit) + \" \" + reflect::type_of(lit[0]);");
			refuses("cannot push into 'array<Dir>': expected 'Dir', got 'int'", "auto lit = [Dir.west, Dir.east]; lit.push(5);");
			refuses("cannot store into 'array<Dir>': expected 'Dir', got 'int'", "auto lit = [Dir.west, Dir.east]; lit[0] = 5;");
			refuses("Cannot assign 'int' to element of type 'Dir'", "Dir a = Dir.east; auto lit = [a, a]; var n = 5; lit[0] = n;");
		});

		test("an_enums_value_shows_as_its_name", [this]() {
			gives("east south", "Dir d = Dir.east; var v = Dir.south; out = to_string(d) + \" \" + to_string(v);");
			gives("east|south|west", "Dir d = Dir.east; var v = Dir.south; out = `${d}|${v}|${Dir.west}`;");
			gives("east south west", "Dir d = Dir.east; var v = Dir.south; out = format(\"{} {} {}\", d, v, Dir::west);");
			gives("east east", "Dir d = Dir.east; out = string(d) + \" \" + cast<string>(d);");
			gives("[east, south] {\"k\": east} {east: 1, west: 2}", "Dir d = Dir.east; var v = Dir.south; array<var> held = [d, v]; map<string, Dir> named = {\"k\": d}; map<Dir, int> keyed = {Dir::west: 2, Dir::east: 1}; "
			      "out = to_string(held) + \" \" + to_string(named) + \" \" + to_string(keyed);");
			gives("[north, west]", "array<Dir> held = [Dir.north, Dir.west]; out = to_string(held);");
			gives("north,west", "array<Dir> held = [Dir.north, Dir.west]; out = held.join(\",\");");
			gives("is east!", "Dir d = Dir.east; string s = \"is \"; s += `${d}!`; out = s;");
			gives("x=east y=south", "Dir d = Dir.east; var v = Dir.south; string s = \"x=\"; s = s + `${d}`; s += \" y=\"; s += to_string(v); out = s;");
			gives("{\"east\": east, \"north\": north, \"south\": south, \"west\": west}", "out = to_string(Dir);");
			// a name that repeats a number shows as the first declared with it
			gives("high low off", "out = to_string(Mode.max) + \" \" + to_string(Mode.idle) + \" \" + to_string(Mode.off);");
			// the number is an int: an int slot, arithmetic and cast<int> give it
			gives("1 1 1 2 int", "Dir d = Dir.east; int n = d; var v = d; v += 1; out = to_string(n) + \" \" + to_string(d + 0) + \" \" + to_string(cast<int>(d)) + \" \" + to_string(v) + \" \" + reflect::type_of(v);");
			gives("geo::Axis y", "geo::Axis a = geo::Axis::y; out = reflect::type_of(a) + \" \" + to_string(a);");
			check_eq(std::string("east\neast south\nwest!\n[east]\n"), printed("Dir d = Dir.east; var v = Dir.south; print(d); print(\"{} {}\", d, v); print(Dir.west, \"!\"); print([d]);"));
			check_eq(std::string("east\neast south\nwest!\n[east]\n"), printed("Dir d = Dir.east; var v = Dir.south; print(d); print(\"{} {}\", d, v); print(Dir.west, \"!\"); print([d]);", false));
			check_eq(std::string("raised: Key west not found in map"), run(at_top_level("map<Dir, int> keyed = {Dir::east: 1}; out = to_string(keyed[Dir.west]);")));
		});

		test("a_value_shows_its_own_enums_name_beside_another_enum_of_that_name", [this]() {
			// a function's own enum is another type: neither takes the other's names, whichever was declared last
			const std::string script = R"JAI(enum Kind { a, b, c }
function local_text() -> string { enum Kind { x, y } return to_string(Kind.y) + `${Kind.x}`; }
function first() -> var { enum State { idle, run } return State.run; }
function second() -> string { enum State { off, on, standby } return to_string(State.standby); }
Kind held = Kind.b;
var kept = first();
string out = to_string(held) + " " + local_text() + " " + to_string(held) + to_string(Kind.c) + " " + format("{}", Kind.a);
out + " " + to_string(kept) + " " + second() + " " + to_string(kept);)JAI";
			check_eq(std::string("b yx bc a run standby run"), run(script));
			check_eq(std::string("b yx bc a run standby run"), run(script, false));
		});

		test("a_format_spec_pads_the_name_and_a_numeric_part_formats_the_number", [this]() {
			gives("east  |  east|*east**|east", "Dir d = Dir.east; out = format(\"{:6}|{:>6}|{:*^7}|{:2}\", d, d, d, d);");
			gives("1|001|1|+1|1.0|1|1", "Dir d = Dir.east; out = format(\"{:d}|{:03}|{:x}|{:+}|{:.1f}|{:,}|{:b}\", d, d, d, d, d, d, d);");
			gives("south |2| south", "var v = Dir.south; out = `${v:6}|${v:d}|${v:>6}`;");
			gives("[west  ]", "Dir d = Dir.west; string s = \"[\"; s += `${d:6}]`; out = s;");
			gives("west  |3", "Dir d = Dir.west; out = format_value(d, \"6\") + \"|\" + format_value(d, \"d\");");
		});

		test("a_value_whose_number_has_no_name_shows_as_the_number", [this]() {
			for (const bool proofs : {true, false}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->type_proofs(proofs);
				e->execute("enum Dir { north, east, south, west } Dir kept = Dir.west; var held = Dir.south;");
				e->execute("enum Dir { north, east }");   // a reload that drops two members: the live values keep their numbers
				check_eq(std::string("3 2 Dir Dir east"), e->execute("to_string(kept) + \" \" + `${held}` + \" \" + reflect::type_of(kept) + \" \" + reflect::type_of(held) + \" \" + to_string(Dir.east);").to_string());
				check_eq(std::string("     3|3     |003|[3, 2]"), e->execute("format(\"{:6}|{:<6}|{:03}|{}\", kept, kept, kept, [kept, held]);").to_string());
				check_eq(std::string("true true"), e->execute("to_string(kept == 3) + \" \" + to_string(held + 0 == 2);").to_string());
			}
			gives("0 None", "None n; out = to_string(n) + \" \" + reflect::type_of(n);");   // an empty enum's default
		});

		test("an_enum_slot_saves_its_number_and_a_load_takes_the_number_or_a_name", [this]() {
			// a declared slot's save holds the number; a load takes a number the enum declares or any name it declares, an alias too
			check_eq(std::string(R"JSON({"$type":"Tile","$val":{"facing":2,"mode":1,"path":[0,3],"cost":{"$map":[[0,1],[3,4]]},"named":{"home":1},"steps":3}})JSON"),
			         run(saving("Tile t; out = to_json(t);")));
			const std::string shown = "`${t.facing} ${reflect::type_of(t.facing)} ${t.mode} ${reflect::type_of(t.mode)} ${t.path} ${reflect::type_of(t.path)} ${t.cost} ${t.named}`";
			const std::string kept = run(saving("Tile t; out = " + shown + ";"));
			check_eq(std::string(R"TEXT(south Dir high Mode [north, west] array {north: 1, west: 4} {"home": east})TEXT"), kept);
			for (const char* loaded : {"Tile t = from_json<Tile>(to_json(Tile()));", "Tile t = from_json(to_json(Tile()));", "Tile t = from_binary<Tile>(to_binary(Tile()));", "Tile t = from_binary(to_binary(Tile()));"}) {
				check_eq(kept, run(saving(std::string(loaded) + " out = " + shown + ";")), loaded);
			}
			// names where the numbers stood, the alias `max` for 1 among them, and an object keyed by names for the map
			const std::string named = "Tile t = from_json<Tile>(`{\"$type\":\"Tile\",\"$val\":{\"facing\":\"south\",\"mode\":\"max\",\"path\":[\"north\",3],"
			                          "\"cost\":{\"$map\":[[\"north\",1],[3,4]]},\"named\":{\"home\":\"east\"},\"steps\":3}}`);";
			check_eq(kept, run(saving(named + " out = " + shown + ";")));
			check_eq(kept, run(saving("Tile t = from_json<Tile>(`{\"facing\":\"south\",\"mode\":\"high\",\"cost\":{\"west\":4,\"north\":1}}`); out = " + shown + ";")));
			gives("[high, low, off] [high, low, off]", "array<string> names = [\"max\", \"idle\", \"off\"]; out = to_string(from_json<array<Mode>>(to_json(names))) + \" \" + to_string(from_binary<array<Mode>>(to_binary(names)));");
			gives("[1,0,7] [1, 0, 7]", "array<Mode> modes = from_json<array<Mode>>(`[\"max\", 0, \"off\"]`); array<int> plain = from_json<array<int>>(to_json(modes)); out = to_json(modes) + \" \" + to_string(plain);");
		});

		test("a_load_by_name_reads_the_slots_own_enum_beside_another_enum_of_that_name", [this]() {
			const std::string script = R"JAI(enum Kind { a, b, c }
function local_load() -> string {
	enum Kind { x, y }
	array<Kind> ks = from_json<array<Kind>>("[\"y\", 0]");
	string o = to_string(ks) + to_json(ks);
	try { ks = from_json<array<Kind>>("[\"c\"]"); } catch (e) { o += " " + to_string(e); }
	return o;
}
array<Kind> mine = from_json<array<Kind>>("[\"c\", 1]");
local_load() + " | " + to_string(mine) + to_json(mine);)JAI";
			check_eq(std::string("[y, x][1,0] from_json: 'c' is not a value of 'local_load().Kind' | [c, b][2,1]"), run(script));
			check_eq(std::string("[y, x][1,0] from_json: 'c' is not a value of 'local_load().Kind' | [c, b][2,1]"), run(script, false));
		});

		test("a_value_with_no_name_saves_its_number_and_no_load_takes_it", [this]() {
			for (const bool proofs : {true, false}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->type_proofs(proofs);
				e->execute("enum Dir { north, east, south, west } class Tile { Dir facing = Dir.north; array<Dir> path; map<Dir,int> cost; } "
				           "Tile kept; kept.facing = Dir.west; kept.path = [Dir.south, Dir.east]; kept.cost[Dir.south] = 5;");
				e->execute("enum Dir { north, east }");   // a reload drops south and west: the live values keep their numbers
				auto ask = [&](const std::string& script) {
					try { return e->execute(script).to_string(); }
					catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
				};
				check_eq(std::string("3 Dir [2, east] {2: 5}"), ask("`${kept.facing} ${reflect::type_of(kept.facing)} ${kept.path} ${kept.cost}`;"));
				check_eq(std::string(R"JSON({"$type":"Tile","$val":{"facing":3,"path":[2,1],"cost":{"$map":[[2,5]]}}})JSON"), ask("to_json(kept);"));
				// the save holds numbers the enum no longer declares: a load refuses them as it refuses any such number
				check_eq(std::string("raised: from_json: 3 is not a value of 'Dir'"), ask("Tile back = from_json<Tile>(to_json(kept)); back.facing + 0;"));
				check_eq(std::string("raised: from_binary: 3 is not a value of 'Dir'"), ask("Tile back = from_binary<Tile>(to_binary(kept)); back.facing + 0;"));
				check_eq(std::string("raised: from_json: 2 is not a value of 'Dir'"), ask("auto path = from_json<array<Dir>>(to_json(kept.path)); path.size();"));
				check_eq(std::string("raised: Cannot cast 3 to 'Dir': not one of its values"), ask("cast<Dir>(3);"));
			}
		});

		test("a_load_refuses_what_is_no_value_of_the_enum_and_names_it", [this]() {
			const std::pair<const char*, const char*> refusals[] = {
				{"from_json: 7 is not a value of 'Dir'", "auto t = from_json<Tile>(`{\"facing\":7}`);"},
				{"from_json: 'lava' is not a value of 'Dir'", "auto t = from_json<Tile>(`{\"facing\":\"lava\"}`);"},
				{"from_json: 7 is not a value of 'Dir'", "auto a = from_json<array<Dir>>(\"[1, 7]\");"},
				{"from_json: 'lava' is not a value of 'Dir'", "auto a = from_json<array<Dir>>(`[\"east\", \"lava\"]`);"},
				{"from_json: 7 is not a value of 'Dir'", "auto m = from_json<map<Dir,int>>(`{\"$map\":[[7,1]]}`);"},
				{"from_json: 'lava' is not a value of 'Dir'", "auto m = from_json<map<Dir,int>>(`{\"lava\":1}`);"},
				{"from_json: 9 is not a value of 'Mode'", "auto m = from_json<map<string,Mode>>(`{\"a\":9}`);"},
				{"from_json: 7 is not a value of 'Dir'", "auto d = from_json<Dir>(\"7\");"},
				{"from_json: 7 is not a value of 'Dir'", "auto t = from_json<Tile>(`{\"$type\":\"Tile\",\"$val\":{\"facing\":7}}`);"},
				{"from_binary: 7 is not a value of 'Dir'", "array<int> raw = [7]; auto a = from_binary<array<Dir>>(to_binary(raw));"},
			};
			for (const auto& [text, body] : refusals) {
				const std::string message = run(saving(body));
				check_true(message.find(text) != std::string::npos, std::string(body) + " -> " + message);
			}
			// a record's member that fits no value keeps what the class constructs, as any misfit member does
			check_eq(std::string("south 9"), run(saving("Tile t = from_json(`{\"$type\":\"Tile\",\"$val\":{\"facing\":\"lava\",\"steps\":9}}`); out = `${t.facing} ${t.steps}`;")));
			// outside a load a map keyed by an enum takes its own values only, as an array of one does
			const std::string keyed = run(saving("var raw = {7: 1}; map<Dir,int> m = raw; out = to_string(m);"));
			check_true(keyed.find("Cannot store int in map<Dir,int>") != std::string::npos, keyed);
			const std::string plain = run(saving("var raw = {1: 1}; map<Dir,int> m = raw; out = to_string(m);"));
			check_true(plain.find("Cannot store int in map<Dir,int>") != std::string::npos, plain);
		});

		test("an_enums_value_in_a_slot_no_type_declares_saves_as_a_record_and_loads_back_as_the_enum", [this]() {
			// a var field, an untyped element, a map<K,var> value, a map<var,V> key: the record says which enum the number is
			const std::string made = "Loose l; l.keyed[Dir.south] = 2; ";
			check_eq(std::string(R"JSON({"$type":"Loose","$val":{"any":{"$type":"Dir","$val":1},"list":[{"$type":"Dir","$val":0},1,"t"],"bag":{"d":{"$type":"Dir","$val":3}},"keyed":{"$map":[[{"$type":"Dir","$val":2},2]]}}})JSON"),
			         run(saving(made + "out = to_json(l);")));
			const std::string shown = "`${reflect::type_of(l.any)} ${l.any} ${l.list} ${reflect::type_of(l.list[0])} ${reflect::type_of(l.list[1])} ${l.bag} ${l.keyed}`";
			const std::string kept = run(saving(made + "out = " + shown + ";"));
			check_eq(std::string(R"TEXT(Dir east [north, 1, "t"] Dir int {"d": west} {south: 2})TEXT"), kept);
			for (const char* loaded : {"from_json<Loose>(to_json(first))", "from_json(to_json(first))", "from_binary<Loose>(to_binary(first))", "from_binary(to_binary(first))"}) {
				check_eq(kept, run(saving("Loose first; first.keyed[Dir.south] = 2; Loose l = " + std::string(loaded) + "; out = " + shown + ";")), loaded);
			}
			// the value a save is given whole is in no declared slot; a declared slot beside an undeclared one writes the number
			gives(R"JSON({"$type":"Dir","$val":3} [{"$type":"Dir","$val":3},2] [3,2] Dir)JSON",
			      "array<var> loose = [Dir.west, 2]; array<Dir> typed = [Dir.west, Dir.south]; var back = from_binary(to_binary(Dir.west));\n"
			      "out = to_json(Dir.west) + \" \" + to_json(loose) + \" \" + to_json(typed) + \" \" + reflect::type_of(back);");
			// a record's value is the number or a name the enum declares, an alias too
			gives("Dir west Dir east Mode high", "var a = from_json(`{\"$type\":\"Dir\",\"$val\":\"west\"}`); var b = from_json(`{\"$type\":\"Dir\",\"$val\":1}`); var m = from_json(`{\"$type\":\"Mode\",\"$val\":\"max\"}`);\n"
			      "out = reflect::type_of(a) + \" \" + to_string(a) + \" \" + reflect::type_of(b) + \" \" + to_string(b) + \" \" + reflect::type_of(m) + \" \" + to_string(m);");
			for (const auto& [text, body] : std::initializer_list<std::pair<const char*, const char*>>{
				     {"9 is not a value of 'Dir'", "var bad = from_json(`{\"$type\":\"Dir\",\"$val\":9}`);"},
				     {"'3' is not a value of 'Dir'", "var bad = from_json(`{\"$type\":\"Dir\",\"$val\":\"3\"}`);"},
				     {"'lava' is not a value of 'Dir'", "var bad = from_json(`[{\"$type\":\"Dir\",\"$val\":\"lava\"}]`);"}}) {
				const std::string message = run(saving(body));
				check_true(message.find(text) != std::string::npos, std::string(body) + " -> " + message);
			}
		});

		test("a_local_enums_value_in_an_undeclared_slot_saves_under_its_types_name", [this]() {
			const std::string script = R"JAI(enum Kind { a, b, c }
function local_value() -> var { enum Kind { x, y } return Kind.y; }
var v = local_value();
var k = Kind.c;
string saved = to_json([v, k]);
var back = from_json(saved);
saved + " " + reflect::type_of(back[0]) + to_string(back[0]) + " " + reflect::type_of(back[1]) + to_string(back[1]);)JAI";
			const std::string expected = R"JSON([{"$type":"local_value().Kind","$val":1},{"$type":"Kind","$val":2}] local_value().Kindy Kindc)JSON";
			check_eq(expected, run(script));
			check_eq(expected, run(script, false));
			// an engine where that function never ran knows no such type: the record is the data it is, as any record of an unknown type
			check_eq(std::string("map"), run(R"JAI(reflect::type_of(from_json("{\"$type\":\"local_value().Kind\",\"$val\":1}"));)JAI"));
			// a coroutine's frame holds a function's own enum's value through a save and a load; a coroutine that declares an enum itself
			// ahead of its yield is not saved at all (the rule for any declaration in a coroutine's body)
			const std::string frame = R"JAI(function local_value() -> var { enum Kind { x, y } return Kind.y; }
coroutine string steps(var loose) { var kept = loose; yield "first"; yield `${kept} ${reflect::type_of(kept)} ${loose}`; return ""; }
auto h = steps(local_value());
h.next();
auto json = from_json(to_json(h));
auto binary = from_binary(to_binary(h));
json.next() + " | " + binary.next();)JAI";
			check_eq(std::string("y local_value().Kind y | y local_value().Kind y"), run(frame));
			check_eq(std::string("y local_value().Kind y | y local_value().Kind y"), run(frame, false));
			check_eq(std::string("raised: Cannot save coroutine 'steps': its body declares a function, a class, an enum or a namespace ahead of the yield it is paused at"),
			         run(R"JAI(coroutine string steps() { enum Step { one, two } Step at = Step.two; yield "first"; yield to_string(at); return ""; }
auto h = steps();
h.next();
to_json(h);)JAI"));
		});

		test("a_coroutines_saved_local_keeps_its_enum_and_a_value_with_no_name_saves_a_record_no_load_takes", [this]() {
			const std::string resumed = run(saving(
				"coroutine string steps() { Dir at = Dir.south; var loose = Dir.west; yield \"first\"; yield `${at} ${reflect::type_of(at)} ${loose} ${reflect::type_of(loose)}`; return \"\"; }\n"
				"auto h = steps(); h.next(); auto json = from_json(to_json(h)); auto binary = from_binary(to_binary(h)); out = json.next() + \" | \" + binary.next();"));
			check_eq(std::string("south Dir west Dir | south Dir west Dir"), resumed);
			for (const bool proofs : {true, false}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->type_proofs(proofs);
				e->execute("enum Dir { north, east, south, west } class Loose { var any = 0; array<var> list; } Loose kept; kept.any = Dir.west; kept.list = [Dir.south, Dir.east];");
				e->execute("enum Dir { north, east }");   // a reload drops south and west
				auto ask = [&](const std::string& script) {
					try { return e->execute(script).to_string(); }
					catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
				};
				check_eq(std::string(R"JSON({"$type":"Loose","$val":{"any":{"$type":"Dir","$val":3},"list":[{"$type":"Dir","$val":2},{"$type":"Dir","$val":1}]}})JSON"), ask("to_json(kept);"));
				check_eq(std::string("3 Dir [2, east]"), ask("`${kept.any} ${reflect::type_of(kept.any)} ${kept.list}`;"));
				// the records name numbers the enum no longer declares: no load takes them (a record's refusal, as its other refusals,
				// is worded without the entry's name)
				check_eq(std::string("raised: 3 is not a value of 'Dir'"), ask("var back = from_json(to_json(kept)); back.any;"));
				check_eq(std::string("raised: 3 is not a value of 'Dir'"), ask("var back = from_binary(to_binary(kept)); back.any;"));
			}
		});

		test("a_member_declared_twice_fails_the_load_and_a_trailing_comma_is_taken", [this]() {
			const std::pair<const char*, const char*> refusals[] = {
				{"enum 'Dir' declares 'north' twice", "enum Dir { north, east, north }"},
				{"enum 'Dir' declares 'east' twice", "enum Dir { north, east = 4, east = 4 }"},
				{"enum 'geo::Axis' declares 'x' twice", "namespace geo { enum Axis { x, y, x } }"},
				{"enum 'f().Local' declares 'a' twice", "function f() { enum Local { a, a } return 0; }"},
				{"expected enum value name", "enum Dir { , }"},
				{"expected enum value name", "enum Dir { north,, east }"},
			};
			for (const auto& [text, source] : refusals) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				std::string message = "loaded";
				try { e->execute(source); } catch (const std::exception& ex) { message = ex.what(); }
				check_true(message.find(text) != std::string::npos, std::string(source) + " -> " + message);
			}
			// two names for one number are two members; a trailing comma ends the list
			check_eq(std::string("2 1 1 | north east | 4 8 | z"), run(
				"enum Mode { low, high, max = high, }\n"
				"enum Dir {\n\tnorth,\n\teast,\n}\n"
				"enum Bits { four = 4, eight = four * 2, }\n"
				"namespace geo { enum Axis { z, } }\n"
				"string out = to_string(Mode.size() - 1) + \" \" + to_string(Mode.max + 0) + \" \" + to_string(Mode.high + 0) + \" |\";\n"
				"for (auto [name, d] : Dir) { out += \" \" + name; }\n"
				"out += \" | \" + to_string(Bits.four + 0) + \" \" + to_string(Bits.eight + 0) + \" |\";\n"
				"for (auto [name, a] : geo::Axis) { out += \" \" + name; }\n"
				"out;\n"));
		});

		test("a_dot_on_an_enums_table_names_its_value_before_a_map_method_and_a_literal_takes_dotted_keys", [this]() {
			const std::string bag = "enum Bag { size, contains, keys, east }\n";
			const std::pair<const char*, const char*> cases[] = {
				// read with a dot, a member named like a map method is the value; called, it is the method
				{"0 1 2 Bag", "Bag a = Bag.size; Bag b = Bag.contains; var c = Bag.keys; out = `${a + 0} ${b + 0} ${c + 0} ${reflect::type_of(c)}`;"},
				{"4 true 4", "out = `${Bag.size()} ${Bag.contains(\"east\")} ${Bag.keys().size()}`;"},
				{"0 1", "out = `${Bag::size + 0} ${Bag::contains + 0}`;"},
				{"true 1", "Bag b = Bag.contains; out = `${b == Bag.contains} ${Bag.contains + 0}`;"},
				// a map literal's key written with a dot is its value, as one written with ::
				{"{contains: \"c\", east: \"e\"} map<Bag,string>", "auto names = {Bag.east: \"e\", Bag.contains: \"c\"}; out = `${names} ${reflect::type_name(names)}`;"},
				{"{east: 1} e", "map<Bag, int> cost = {Bag.east: 1}; var loose = {Bag.east: \"e\"}; out = `${cost} ${loose[Bag.east]}`;"},
				// reflect::type_name names the enum, as type_of does
				{"Bag Bag Bag Bag int", "Bag b = Bag.east; var v = Bag.east; out = `${reflect::type_name(b)} ${reflect::type_of(b)} ${reflect::type_name(v)} ${reflect::type_name(Bag.size)} ${reflect::type_name(b + 0)}`;"},
			};
			for (const auto& [expected, body] : cases) {
				for (const bool proofs : {true, false}) {
					check_eq(std::string(expected), run(bag + "string out = \"\";\n" + body + "\nout;\n", proofs), std::string("top level: ") + body);
					check_eq(std::string(expected), run(bag + "function drive() -> string {\nstring out = \"\";\n" + body + "\nreturn out;\n}\ndrive();\n", proofs), std::string("in a function: ") + body);
				}
			}
			// a copy of the table is a map: its method is no value
			const std::string copied = run(bag + "var t = Bag; var n = t.size;");
			check_true(copied.find("'size' is a method of map") != std::string::npos, copied);
			// a key that is a member of an object is its value too
			check_eq(std::string("{east: 1}"), run(bag + "class Holder { Bag held = Bag.east; } Holder h; var m = {h.held: 1}; to_string(m);"));
		});

		test("the_walk_inside_a_parallel_body_is_the_walk_outside_it", [this]() {
			// a body reads the program's enum as a captured copy of its table: every form's elements are compared, in the script, with what
			// the serial functions give (same: the serial text, or DIFFERS and the element)
			static constexpr const char* k_serial = R"JAI(
function values_text() -> string { string o = ""; for (Dir d : Dir) { o += reflect::type_of(d) + to_string(d + 0) + ","; } return o; }
function modes_text() -> string { string o = ""; for (Mode m : Mode) { o += reflect::type_of(m) + to_string(m + 0) + ","; } return o; }
function names_text() -> string { string o = ""; for (auto [name, m] : Mode) { o += name + "=" + to_string(m + 0) + reflect::type_of(m) + ","; } return o; }
function nested_text() -> string { string o = ""; for (int i = 0; i < 2; i++) { for (Dir d : Dir) { for (Mode m : Mode) { o += to_string(d * 10 + m) + ","; } } } return o; }
function forms_text() -> string {
	string o = "";
	for (const Dir& d : Dir) { o += reflect::type_of(d); }
	for (var d : Dir) { o += reflect::type_of(d); }
	for (int d : Dir) { o += to_string(d + 1); }
	for (auto d : Dir) { o += reflect::type_of(d); }
	for (const auto& [name, d] : Dir) { o += name; }
	for (None n : None) { o += "x"; }
	for (auto [name, n] : None) { o += "y"; }
	return o;
}
function total_from(int from) -> int { int t = from; for (Dir d : Dir) { t += d + 1; } return t; }
function called_text(string before) -> string { return before + values_text() + names_text() + to_string(total_from(0)); }
function same(const array<string>& got, const string& serial) -> string { for (auto g : got) { if (g != serial) { return "DIFFERS: " + g; } } return serial; }
function texts() -> array<string> { array<string> a; for (int i = 0; i < 48; i++) { a.push(""); } return a; }
)JAI";
			struct parallel_case { const char* form; const char* script; const char* expected; };
			const std::vector<parallel_case> cases = {
				{"parallel_for, one name", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) { string o = ""; for (Dir d : Dir) { o += reflect::type_of(d) + to_string(d + 0) + ","; } s = o; }
same(got, values_text());)JAI", "Dir0,Dir1,Dir2,Dir3,"},
				{"parallel_for, one name over aliases", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) { string o = ""; for (Mode m : Mode) { o += reflect::type_of(m) + to_string(m + 0) + ","; } s = o; }
same(got, modes_text());)JAI", "Mode0,Mode1,Mode7,"},
				{"parallel_for, two names over aliases", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) { string o = ""; for (auto [name, m] : Mode) { o += name + "=" + to_string(m + 0) + reflect::type_of(m) + ","; } s = o; }
same(got, names_text());)JAI", "low=0Mode,high=1Mode,max=1Mode,off=7Mode,idle=0Mode,"},
				{"parallel_for, the index form", R"JAI(array<string> got = texts();
parallel_for (int i = 0; i < 48; i++) { string o = ""; for (Dir d : Dir) { o += reflect::type_of(d) + to_string(d + 0) + ","; } got[i] = o; }
same(got, values_text());)JAI", "Dir0,Dir1,Dir2,Dir3,"},
				{"parallel_for, two ranges", R"JAI(array<string> got = texts();
array<int> seen;
for (int i = 0; i < 48; i++) { seen.push(0); }
parallel_for (auto& s, auto& n : got, seen) { string o = ""; for (auto [name, m] : Mode) { o += name + "=" + to_string(m + 0) + reflect::type_of(m) + ","; n += 1; } s = o; }
same(got, names_text()) + to_string(seen[0]) + to_string(seen[47]);)JAI", "low=0Mode,high=1Mode,max=1Mode,off=7Mode,idle=0Mode,55"},
				{"parallel_transform, a lambda", R"JAI(array<string> got = parallel_transform(texts(), [](string s) { string o = s; for (auto [name, m] : Mode) { o += name + "=" + to_string(m + 0) + reflect::type_of(m) + ","; } return o; });
same(got, names_text());)JAI", "low=0Mode,high=1Mode,max=1Mode,off=7Mode,idle=0Mode,"},
				{"parallel_transform, a function that calls the functions that walk", R"JAI(array<string> got = parallel_transform(texts(), called_text);
same(got, called_text(""));)JAI", "Dir0,Dir1,Dir2,Dir3,low=0Mode,high=1Mode,max=1Mode,off=7Mode,idle=0Mode,10"},
				{"parallel_reduce", R"JAI(array<int> ones;
for (int i = 0; i < 48; i++) { ones.push(1); }
int serial = 0;
for (int one : ones) { serial += one; for (Dir d : Dir) { serial += d; } }
int got = parallel_reduce(ones, 0, [](int sum, int one) { int t = sum + one; for (Dir d : Dir) { t += d; } return t; }, [](int a, int b) { return a + b; });
to_string(got) + (got == serial ? "" : " DIFFERS: " + to_string(serial));)JAI", "336"},
				{"a walk in a walk in a counted loop", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) { string o = ""; for (int i = 0; i < 2; i++) { for (Dir d : Dir) { for (Mode m : Mode) { o += to_string(d * 10 + m) + ","; } } } s = o; }
same(got, nested_text());)JAI", "0,1,7,10,11,17,20,21,27,30,31,37,0,1,7,10,11,17,20,21,27,30,31,37,"},
				{"a function called from the body walks the enum itself", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) { s = called_text(s); }
same(got, called_text(""));)JAI", "Dir0,Dir1,Dir2,Dir3,low=0Mode,high=1Mode,max=1Mode,off=7Mode,idle=0Mode,10"},
				{"every declared form, and an enum with no value", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) {
	string o = "";
	for (const Dir& d : Dir) { o += reflect::type_of(d); }
	for (var d : Dir) { o += reflect::type_of(d); }
	for (int d : Dir) { o += to_string(d + 1); }
	for (auto d : Dir) { o += reflect::type_of(d); }
	for (const auto& [name, d] : Dir) { o += name; }
	for (None n : None) { o += "x"; }
	for (auto [name, n] : None) { o += "y"; }
	s = o;
}
same(got, forms_text());)JAI", "DirDirDirDirDirDirDirDir1234DirDirDirDirnortheastsouthwest"},
				{"the table a function takes as a map walks as that map", R"JAI(array<string> got = texts();
parallel_for (auto& s : got) { s = show(Dir); }
same(got, show(Dir));)JAI", "east1north0south2west3"},
			};
			for (const parallel_case& c : cases) {
				const std::string script = std::string(k_declarations) + k_serial + c.script;
				check_eq(std::string(c.expected), run(script, true, 0, 4), c.form);
				check_eq(std::string(c.expected), run(script, false, 0, 4), std::string(c.form) + ", no proofs");
				check_eq(std::string(c.expected), run(script, true, 0, 1), std::string(c.form) + ", one worker");
				if (engine::miss_injection_available()) { check_eq(std::string(c.expected), run(script, true, 1, 4), std::string(c.form) + ", miss 1"); }
			}
		});

		test("a_parallel_body_reads_an_enums_value_by_its_scope_or_a_dot", [this]() {
			// an enum's values are constants: Dir::west and Dir.west read the same value, a namespace's enum's too, in either spelling
			const std::string cells = std::string(k_declarations) + "array<int> cells = [0, 0, 0, 0];\n";
			check_eq(std::string("[3, 3, 3, 3]"), run(cells + "parallel_for (auto& c : cells) { c = Dir::west + 0; }\nto_string(cells);", true, 0, 4));
			check_eq(std::string("[2, 2, 2, 2]"), run(cells + "parallel_for (auto& c : cells) { for (Dir d : Dir) { if (d == Dir::south) { c = d + 0; } } }\nto_string(cells);", true, 0, 4));
			// a counted loop in the body whose operand is the enum's value counts as the serial loop does, whichever form the loop runs in
			const std::string counted = "int n = 0; for (int i = 0; i < 100; i++) { if (i % 4 == Dir::east) { n += 1; } } ";
			const std::string counting = cells + "function count() -> int { " + counted + "return n; }\nparallel_for (auto& c : cells) { " + counted + "c = n; }\nto_string(cells) + \" \" + to_string(count());";
			check_eq(std::string("[25, 25, 25, 25] 25"), run(counting, true, 0, 4));
			check_eq(std::string("[25, 25, 25, 25] 25"), run(counting, false, 0, 4));
			if (engine::miss_injection_available()) { check_eq(std::string("[25, 25, 25, 25] 25"), run(counting, true, 1, 4)); }
			const std::pair<const char*, const char*> reads[] = {
				{"c = Dir.west + 0;", "[3, 3, 3, 3]"},
				{"for (Dir d : Dir) { if (d == Dir.south) { c = 1; } }", "[1, 1, 1, 1]"},
				{"Dir d = Dir.east; c = d + 0;", "[1, 1, 1, 1]"},
				{"c = cast<int>(Mode.off);", "[7, 7, 7, 7]"},
				{"c = geo::Axis::x + 0;", "[2, 2, 2, 2]"},
				{"c = geo::Axis.y + 0;", "[1, 1, 1, 1]"},
				{"geo::Axis a = geo::Axis.x; c = a + 0;", "[2, 2, 2, 2]"},
			};
			for (const auto& [body, expected] : reads) {
				for (const bool proofs : {true, false}) {
					for (const size_t workers : {size_t(1), size_t(4)}) {
						check_eq(std::string(expected), run(cells + "parallel_for (auto& c : cells) { " + body + " }\nto_string(cells);", proofs, 0, workers),
						         std::string(body) + (proofs ? "" : ", no proofs") + ", workers " + std::to_string(workers));
					}
				}
			}
		});

		test("a_parallel_body_walks_an_enum_another_unit_declares", [this]() {
			// the body's unit learns the name at run time, and nothing in `only.jai` or its importer names array<Only> before the region
			namespace fs = std::filesystem;
			const fs::path dir = jai::foundry::test_temp_directory() / "jai_enum_walk_units";
			fs::create_directories(dir);
			std::ofstream(dir / "far.jai") << R"JAI(enum Far { one, two, three = one, four = 9 }
function far_text() -> string { string o = ""; for (Far f : Far) { o += reflect::type_of(f) + to_string(f + 0) + ","; } for (auto [name, f] : Far) { o += name + ","; } return o; }
)JAI";
			std::ofstream(dir / "only.jai") << "enum Only { a, b, c = 5 }\n";
			std::ofstream(dir / "main.jai") << R"JAI(import "far.jai";
import "only.jai";
array<string> got;
array<int> ones;
for (int i = 0; i < 48; i++) { got.push(""); ones.push(1); }
string out = far_text();
void check(const array<string>& texts, const string& form) { for (auto t : texts) { if (t != far_text()) { out = "DIFFERS in " + form + ": " + t; } } }
parallel_for (auto& s : got) { string o = ""; for (auto f : Far) { o += reflect::type_of(f) + to_string(f + 0) + ","; } for (auto [name, f] : Far) { o += name + ","; } s = o; }
check(got, "auto");
parallel_for (auto& s : got) { string o = ""; for (Far f : Far) { o += reflect::type_of(f) + to_string(f + 0) + ","; } for (const auto& [name, f] : Far) { o += name + ","; } s = o; }
check(got, "Far");
check(parallel_transform(got, [](string s) { return far_text(); }), "a called function");
int folded = parallel_reduce(ones, 0, [](int sum, int one) { int t = sum + one; for (auto f : Far) { t += f; } return t; }, [](int a, int b) { return a + b; });
parallel_for (auto& one : ones) { for (auto o : Only) { one += o; } }
out += to_string(folded) + "," + to_string(ones[0]) + to_string(ones[47]);
)JAI";
			for (const bool proofs : {true, false}) {
				for (const size_t workers : {size_t(4), size_t(1)}) {
					auto e = make_engine();
					jai::stdlib::register_all(e);
					e->type_proofs(proofs);
					e->parallel_thread_count(workers);
					e->add_include_path(dir.string());
					std::string got;
					try {
						e->execute_file((dir / "main.jai").string());
						got = e->execute("out").to_string();
					} catch (const std::exception& ex) { got = std::string("raised: ") + ex.what(); }
					check_eq(std::string("Far0,Far1,Far9,one,two,three,four,528,77"), got, std::string(proofs ? "proofs" : "no proofs") + (workers == 1 ? ", one worker" : ", four workers"));
				}
			}
			std::error_code ec;
			fs::remove_all(dir, ec);
		});

		test("a_value_an_imported_enum_lacks_is_a_load_error", [this]() {
			// the load error this unit's own enum gets, naming the unit that declares it; its values and its table's methods load
			namespace fs = std::filesystem;
			const fs::path dir = jai::foundry::test_temp_directory() / "jai_enum_missing_value";
			fs::create_directories(dir);
			std::ofstream(dir / "far.jai") << "enum Far { one, two }\n";
			const auto load = [&](const std::string& body) {
				std::ofstream(dir / "main.jai") << "import \"far.jai\";\n" << body << "\n";
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->add_include_path(dir.string());
				try {
					e->execute_file((dir / "main.jai").string());
					return std::string("ran");
				} catch (const static_check_error& err) { return std::string(err.what()); }
				catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
			};
			for (const char* body : {"int n = Far.nope + 0;", "Far g = Far::nope;", "function f() -> int { return Far.nope + 0; } f();"}) {
				const std::string got = load(body);
				check_true(got.find("no value 'nope' in enum 'Far' (declared at ") != std::string::npos && got.find("far.jai:1:6)") != std::string::npos, std::string(body) + " -> " + got);
			}
			check_eq(std::string("ran"), load("Far f = Far.two; int n = Far::one + 0; auto k = Far.keys(); int size = Far.size();"));
			std::error_code ec;
			fs::remove_all(dir, ec);
		});

		test("a_local_enum_walks_its_own_values_beside_a_program_enum_of_its_name", [this]() {
			// two types of one written name: each loop walks the enum its scope names, before and after the other's declaration ran
			const std::string script = R"JAI(enum Kind { a, b, c }
function local_walk() -> string { enum Kind { x, y } string o = ""; for (Kind k : Kind) { o += reflect::type_of(k) + to_string(k + 0); } for (auto [name, k] : Kind) { o += name; } return o; }
function program_walk() -> string { string o = ""; for (Kind k : Kind) { o += to_string(k + 0); } for (auto [name, k] : Kind) { o += name; } return o; }
program_walk() + " " + local_walk() + " " + program_walk();)JAI";
			check_eq(std::string("012abc local_walk().Kind0local_walk().Kind1xy 012abc"), run(script));
			check_eq(std::string("012abc local_walk().Kind0local_walk().Kind1xy 012abc"), run(script, false));
		});

		test("a_later_run_reads_an_earlier_runs_enum_global_as_that_enum", [this]() {
			for (const bool proofs : {true, false}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->type_proofs(proofs);
				e->execute("enum Dir { north, east, south, west } Dir kept = Dir.east; int n = 5; var loose = Dir.west;\n"
				           "function into(Dir d) -> int { return d + 0; }\n"
				           "function make() -> var { enum Kind { x, y } return Kind.y; } auto local = make();");
				auto ask = [&](const std::string& script) {
					try { return e->execute(script).to_string(); }
					catch (const static_check_error& err) { return std::string(err.what()); }
					catch (const std::exception& ex) { return std::string("raised: ") + ex.what(); }
				};
				check_eq(std::string("1 1 Dir true"), ask("Dir a = kept; to_string(a + 0) + \" \" + to_string(into(kept)) + \" \" + reflect::type_of(a) + \" \" + to_string(a == Dir.east);"));
				check_eq(std::string("1 [east]"), ask("array<Dir> more; more.push(kept); int plain = kept; to_string(plain) + \" \" + to_string(more);"));
				check_eq(std::string("6 int 3"), ask("int m = n; m += 1; Dir d = loose; to_string(m) + \" \" + reflect::type_of(m) + \" \" + to_string(d + 0);"));
				check_true(ask("Dir b = n;").find("cannot initialize 'b' declared 'Dir' with 'int'") != std::string::npos, "an int global is still an int");
				// a function's own enum cannot be spelled by a later run: its value sits in a var, and is that enum's
				check_eq(std::string("make().Kind 1"), ask("reflect::type_of(local) + \" \" + to_string(local + 0);"));
				check_true(ask("Dir c = local; c + 0;").find("raised: ") == 0, "another enum's value is refused by a Dir slot at the store");
			}
		});

		test("an_int_reference_does_not_bind_an_enums_value", [this]() {
			// an int reference names an int: a const one takes the enum's value converted, as an int slot does; a writable one is
			// refused at the bind, and the variable keeps its enum
			const std::string declarations = std::string(k_declarations) +
				"function seen(const int& n) -> string { return reflect::type_of(n) + to_string(n); }\n"
				"function set(int& n) { n = 9; }\n";
			auto top = [&](const std::string& body) { return declarations + "string out = \"\";\n" + body + "\nout;"; };
			auto in_function = [&](const std::string& body) { return declarations + "function drive() -> string {\nstring out = \"\";\n" + body + "\nreturn out;\n}\ndrive();"; };
			auto both = [&](const std::string& expected, const std::string& body) {
				for (const bool proofs : {true, false}) {
					check_eq(expected, run(top(body), proofs), "top level: " + body);
					check_eq(expected, run(in_function(body), proofs), "in a function: " + body);
				}
			};
			both("int1 Dir", "var v = Dir.east; const int& r = v; out = reflect::type_of(r) + to_string(r) + \" \" + reflect::type_of(v);");
			both("int3 int1 int2", "Dir d = Dir.west; const int& r = d; var v = Dir.east; out = reflect::type_of(r) + to_string(r) + \" \" + seen(v) + \" \" + seen(Dir.south);");
			both("int2int5", "array<var> a = [Dir.south, 5]; for (const int& n : a) { out += reflect::type_of(n) + to_string(n); }");
			both("Cannot initialize 'r' (declared int&) with Dir Dir east", "var v = Dir.east; try { int& r = v; r = 7; } catch (e) { out = to_string(e); } out += \" \" + reflect::type_of(v) + \" \" + to_string(v);");
			both("Cannot pass Dir to parameter 'n' of 'set' (declared int&) Dir", "var v = Dir.east; try { set(v); } catch (e) { out = to_string(e); } out += \" \" + reflect::type_of(v);");
			both("Cannot pass Dir to parameter 'n' of 'set' (declared int&) Dir", "array<var> a = [Dir.south]; try { set(a[0]); } catch (e) { out = to_string(e); } out += \" \" + reflect::type_of(a[0]);");
			both("Cannot initialize 'n' (declared int) with Dir Dir", "array<var> a = [Dir.south]; try { for (int& n : a) { n = 5; } } catch (e) { out = to_string(e); } out += \" \" + reflect::type_of(a[0]);");
			both("Cannot cast 'Dir' to 'int&' Dir", "var v = Dir.east; try { int& r = cast<int&>(v); r = 7; } catch (e) { out = to_string(e); } out += \" \" + reflect::type_of(v);");
			// an int reference still binds an int, and a Dir reference a Dir
			both("9 west", "var n = 1; set(n); var v = Dir.east; Dir& r = v; r = Dir.west; out = to_string(n) + \" \" + to_string(v);");
		});

		test("an_alias_adds_a_name_and_no_value_and_an_empty_enum_walks_nothing", [this]() {
			gives("Mode0,Mode1,Mode7,", "for (Mode m : Mode) { out += reflect::type_of(m) + to_string(m + 0) + \",\"; }");
			gives("low=0Mode,high=1Mode,max=1Mode,off=7Mode,idle=0Mode,", "for (auto [name, m] : Mode) { out += name + \"=\" + to_string(m + 0) + reflect::type_of(m) + \",\"; }");
			gives("north0east1south2west3", "for (auto [name, d] : Dir) { out += name + to_string(d + 0); }");
			gives("north0east1south2west3", "for (const auto& [name, d] : Dir) { out += name + to_string(d + 0); }");
			gives("", "for (None n : None) { out += \"x\"; } for (auto [name, n] : None) { out += \"y\"; } for (auto n : None) { out += \"z\"; }");
		});

		test("a_table_reached_another_way_walks_as_the_map_it_is", [this]() {
			gives("east1north0south2west3", "out = show(Dir);");
			gives("eastnorthsouthwest", "const auto& t = Dir; for (auto kv : t) { out += kv.first; }");
			gives("east1north0south2west3", "const auto& t = Dir; for (auto [k, v] : t) { out += k + to_string(v + 0); }");
			gives("east1north0south2west3", "var c = Dir; for (auto [k, v] : c) { out += k + to_string(v + 0); }");
			gives("eastnorthsouthwest", "map<string,int> c = Dir; for (auto kv : c) { out += kv.first; }");
			// a parameter named as the enum whose table it is given is still a map
			check_eq(std::string("eastnorthsouthwest"), run("enum Dir { north, east, south, west }\n"
			                                                "function keys(const map<string,int>& Dir) -> string { string o = \"\"; for (auto kv : Dir) { o += kv.first; } return o; }\n"
			                                                "keys(Dir);\n"));
		});

		// an int element of a map is an int slot, its key too: an enum's value enters either as the plain int it is, however it is written
		test("a_maps_int_holds_an_enums_value_as_the_plain_int_it_is", [this]() {
			const std::pair<const char*, const char*> cases[] = {
				{"{\"k\": 1} {\"k\":1} int 1", "map<string, int> m; m[\"k\"] = Dir.east; auto x = m[\"k\"]; int& r = m[\"k\"]; out = `${m} ${to_json(m)} ${reflect::type_of(x)} ${r}`;"},
				{"{\"k\": 1} {\"k\": 2}", "var v = Dir.east; map<string, int> m; m[\"k\"] = v; out = to_string(m); v = Dir.south; m[\"k\"] = v; out += \" \" + to_string(m);"},
				{"{\"k\": 1} {\"k\": 2}", "var v = Dir.south; map<string, int> m = {\"k\": Dir.east}; map<string, int> n = {\"k\": v}; out = `${m} ${n}`;"},
				{"{\"k\": 1} {\"k\": 1} {\"k\": east}", "map<string, Dir> d = {\"k\": Dir.east}; var u = {\"k\": Dir.east}; map<string, int> m = d; map<string, int> n = u; out = `${m} ${n} ${d}`;"},
				{"{\"k\": 1} {\"k\": 2}", "map<string, int> m; m = {\"k\": Dir.east}; out = to_string(m); var u = {\"k\": Dir.south}; m = u; out += \" \" + to_string(m);"},
				{"{\"k\": 1} {\"k\": 2}", "auto f = [](map<string, int> m) { return to_string(m); }; auto g = [](var v) -> map<string, int> { return {\"k\": v}; }; out = `${f({\"k\": Dir.east})} ${g(Dir.south)}`;"},
				{"{\"a\": 1, \"b\": 3}", "map<string, int> m = {\"a\": 1}; m.merge({\"a\": Dir.east}); map<string, Dir> d = {\"b\": Dir.west}; m.merge(d); out = to_string(m);"},
				{"{\"k\": 2} {\"k\": 3} {\"k\": 1}", "map<string, int> m = {\"k\": 0}; auto& r = m[\"k\"]; r = Dir.south; out = to_string(m); var v = Dir.west; int& i = m[\"k\"]; i = v; out += \" \" + to_string(m); for (auto& [k, x] : m) { x = Dir.east; } out += \" \" + to_string(m);"},
				{"{\"k\": {\"z\": 1}} {\"k\": {\"y\": 2, \"z\": 1}} [{\"z\": 3}]", "map<string, map<string, int>> m; m[\"k\"] = {\"z\": Dir.east}; out = to_string(m); m[\"k\"][\"y\"] = Dir.south; array<map<string, int>> a; a.push({\"z\": Dir.west}); out += ` ${m} ${a}`;"},
				{"{1: 1} [1] int {1: 2, 3: 0}", "map<int, int> m; m[Dir.east] = Dir.east; auto keys = m.keys(); out = `${m} ${keys} ${reflect::type_of(keys[0])}`; m = {Dir.west: Dir.north, Dir.east: 2}; out += \" \" + to_string(m);"},
				{"{1: \"a\", 2: \"b\"} 2 true a", "var v = Dir.south; map<int, string> m; m[Dir.east] = \"x\"; m[1] = \"a\"; m[v] = \"b\"; out = `${m} ${m.size()} ${m.has(Dir.south)} ${m[Dir.east]}`;"},
				{"{1: 1, 7: 2} {\"a\": 1, \"b\": 0}", "auto keyed = {Dir::east: 1, 7: 2}; auto valued = {\"a\": Dir.east, \"b\": Mode.low}; out = `${keyed} ${valued}`;"},
				// a slot of the enum's own type, or of no type, keeps it
				{"{\"k\": east} {east: 1} {\"k\": east} {east: south}", "map<string, Dir> d; d[\"k\"] = Dir.east; map<Dir, int> e; e[Dir.east] = Dir.east; map<string, var> v; v[\"k\"] = Dir.east; map<var, var> w; w[Dir.east] = Dir.south; out = `${d} ${e} ${v} ${w}`;"},
			};
			for (const auto& [expected, body] : cases) { gives(expected, body); }
			check_eq(std::string("{\"a\": 1} {\"a\": 1, \"b\": 2} {\"a\": 1}"), run(std::string(k_declarations) +
				"class Held { map<string, int> m = {\"a\": Dir.east}; map<string, int> n; Held() {} Held(map<string, int> given) : n(given) {} }\n"
				"Held h; string out = to_string(h.m); h.m[\"b\"] = Dir.south; Held g({\"a\": Dir.east}); out + ` ${h.m} ${g.n}`;"));
		});

		// the table under the enum's own name shows its values; a copy of it is the map<string,int> the name stands for
		test("a_copy_of_an_enums_table_holds_its_numbers", [this]() {
			const std::string table = "{\"east\": 1, \"north\": 0, \"south\": 2, \"west\": 3}";
			const std::string ways[] = {
				"var c = Dir; out = to_string(c);", "auto c = Dir; out = to_string(c);", "map<string, int> c = Dir; out = to_string(c);", "map<string, int> c; c = Dir; out = to_string(c);",
				"auto f = [](map<string, int> c) { return to_string(c); }; out = f(Dir);", "auto f = []() -> map<string, int> { return Dir; }; out = to_string(f());",
				"map<string, int> c; c.merge(Dir); out = to_string(c);", "array<map<string, int>> a = [Dir]; out = to_string(a[0]);",
			};
			for (const std::string& way : ways) { gives(table, way); }
			gives("{\"east\": east, \"north\": north, \"south\": south, \"west\": west} [1, 0, 2, 3] int", "auto c = Dir; out = `${Dir} ${c.values()} ${reflect::type_of(c[\"west\"])}`;");
		});

		test("a_namespaces_enum_and_a_local_enum_walk_by_their_names", [this]() {
			gives("geo::Axis0geo::Axis1geo::Axis2", "for (geo::Axis a : geo::Axis) { out += reflect::type_of(a) + to_string(a + 0); }");
			gives("z0y1x2", "for (auto [name, a] : geo::Axis) { out += name + to_string(a + 0); }");
			gives("012zyx", "out = geo::walk();");
			check_eq(std::string("ba01"), run(std::string(k_declarations) + "function f() -> string { enum Loc { b, a } string o = \"\"; for (auto [name, v] : Loc) { o += name; } "
			                                                                 "for (auto v : Loc) { o += to_string(v + 0); } return o; }\nf();\n"));
		});

		test("an_enum_an_earlier_run_declared_walks_the_same", [this]() {
			for (const bool proofs : {true, false}) {
				auto e = make_engine();
				jai::stdlib::register_all(e);
				e->type_proofs(proofs);
				e->execute("enum Dir { north, east, south, west } namespace geo { enum Axis { z, y, x } }");
				check_eq(std::string("Dir0Dir1Dir2Dir3"), e->execute("string out = \"\"; for (auto d : Dir) { out += reflect::type_of(d) + to_string(d + 0); } out;").to_string());
				check_eq(std::string("0123"), e->execute("string typed = \"\"; for (Dir d : Dir) { typed += to_string(d + 0); } typed;").to_string());
				check_eq(std::string("north0east1south2west3"), e->execute("string named = \"\"; for (auto [name, d] : Dir) { named += name + to_string(d + 0); } named;").to_string());
				check_eq(std::string("z0y1x2"), e->execute("string axes = \"\"; for (auto [name, a] : geo::Axis) { axes += name + to_string(a + 0); } axes;").to_string());
				check_eq(std::string("eastnorthsouthwest"), e->execute("string keys = \"\"; const auto& t = Dir; for (auto kv : t) { keys += kv.first; } keys;").to_string());
			}
		});

		test("the_walk_runs_in_a_method_a_lambda_and_a_coroutine", [this]() {
			const std::string members = std::string(k_declarations) +
				"class Compass {\n"
				"	Dir facing = Dir.south;\n"
				"	function turns() -> string { string o = \"\"; for (Dir d : Dir) { if (d == facing) { o += \"*\"; } o += to_string(d + 0); } return o; }\n"
				"}\n"
				"coroutine int numbers() { for (Dir d : Dir) { yield d + 10; } return 99; }\n"
				"coroutine string names() { for (auto [name, d] : Dir) { yield name; } return \"\"; }\n"
				"function drive() -> string {\n"
				"	string out = Compass().turns() + \" \";\n"
				"	array<function> later;\n"
				"	for (Dir d : Dir) { later.push([d]() { return to_string(d + 0); }); }\n"
				"	for (auto f : later) { out += f(); }\n"
				"	out += \" \";\n"
				"	for (auto n : numbers()) { out += to_string(n); }\n"
				"	out += \" \";\n"
				"	for (auto n : names()) { out += n; }\n"
				"	return out;\n"
				"}\n"
				"drive();\n";
			check_eq(std::string("01*23 0123 10111213 northeastsouthwest"), run(members));
			check_eq(std::string("01*23 0123 10111213 northeastsouthwest"), run(members, false));
		});

		test("a_value_of_an_enum_initializes_one_in_parentheses_braces_and_an_initializer_list", [this]() {
			const std::string made = std::string(k_declarations) + R"(
				class Piece { Dir way; Mode mode = Mode.low; int n; Piece(Dir d, Mode m) : way(d), mode{m}, n(3) {} }
				class Named : Piece { Dir last; Named(Dir d) : Piece(d, Mode.off), last(way) {} }
				string run() {
					Dir a(Dir.south); Dir b{a}; const Dir c(b); var loose = Dir.west; Dir d(loose); geo::Axis x(geo::Axis.y);
					Piece p(Dir.east, Mode.high); Named n(Dir.west);
					a = Dir.north;
					return `${a} ${b} ${c} ${d} ${x} ${p.way} ${p.mode} ${p.n} ${n.way} ${n.mode} ${n.last}`;
				}
				run();
			)";
			check_eq(std::string("north south south west y east high 3 west off west"), run(made));
			check_eq(std::string("north south south west y east high 3 west off west"), run(made, false));
			for (const char* other : {"var v = 1; Dir d(v);", "var v = Mode.off; Dir d(v);", "Dir d(Dir.east, Dir.west);"}) {
				check_eq(std::string("No constructor found for class 'Dir'"), run(std::string(k_declarations) + "string run() { try { " + other + " return `${d}`; } catch (e) { return `${e}`; } } run();"));
			}
		});
	}
};

}

using enum_names_tests = jai::foundry::tests::enum_names_tests;
FOUNDRY_REGISTER(enum_names_tests)
