// C++ enums a host names to scripts with jai::enum_registrar (docs/site/embedding/02-dynamic-binder.html "C++ enums"): a script enum
// whose numbers come from C++, crossing a host function, a bound field and a JAI_PROPERTY as its own type, saved as its number and
// loaded by number or name, refused where a script enum's slot refuses
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/registrar.hpp>
#include <jaiscript/properties.hpp>
#include <jaiscript/properties/property_serialization.hpp>
#include <jaiscript/serialization/convenience.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <sstream>
#include <string>

namespace host_enum_types {

enum class Heading : uint8_t { north, east = 5, south, unlisted = 40 };
enum class Usage : uint32_t { none = 0, sampled = 1, color_target = 2, copy_src = 8, copy_dst = 16 };
enum class Plain { a, b };
enum class Spread : int64_t { low = 1, odd = 24 };
enum class Doubled { a = 1, b = 2 };
enum class Misnamed { a };

struct host_enum_context {};
struct spread_context {};
struct doubled_context {};
struct misnamed_context {};
struct repeated_context {};

struct Probe {
	Heading facing = Heading::north;
};

struct Rover : jai::property_owner<Rover, jai::context<host_enum_context>> {
	JAI_PROPERTY((Heading), heading, Heading::east);
	JAI_PROPERTY((Usage), usage, Usage::sampled);
	static void jai_auto_bind(jai::dynamic_binder<Rover>&, const host_enum_context&) {}
};

}

using namespace host_enum_types;

static jai::enum_registrar<Heading, host_enum_context> headingRegistrar("Heading", {{"north", Heading::north}, {"east", Heading::east}, {"south", Heading::south}});
static jai::enum_registrar<Usage, host_enum_context> usageRegistrar("Usage", jai::enum_flags, {
	{"sampled", Usage::sampled}, {"color_target", Usage::color_target}, {"copy_src", Usage::copy_src}, {"copy_dst", Usage::copy_dst}});
static jai::enum_registrar<Spread, spread_context> spreadRegistrar("Spread", jai::enum_flags, {{"low", Spread::low}, {"odd", Spread::odd}});
static jai::enum_registrar<Doubled, doubled_context> doubledRegistrar("Doubled", jai::enum_flags, {{"a", Doubled::a}, {"b", Doubled::a}});
static jai::enum_registrar<Misnamed, misnamed_context> misnamedRegistrar("Misnamed", {{"no way", Misnamed::a}});
static jai::enum_registrar<Plain, repeated_context> repeatedRegistrar("Repeated", {{"a", Plain::a}, {"a", Plain::b}});

namespace jai::foundry::tests {

class host_enum_tests : public suite {
public:
	host_enum_tests() : suite("Host Enums") {}

	static std::shared_ptr<engine> bound_engine() {
		auto eng = make_engine();
		stdlib::register_all(eng);
		eng->add_function("turn", [](Heading a_heading) { return a_heading == Heading::north ? Heading::east : Heading::south; });
		eng->add_function("unlisted", []() { return Heading::unlisted; });
		eng->add_function("usage_bits", [](Usage a_usage) { return static_cast<int>(a_usage); });
		eng->add_function("usage_of", [](int a_bits) { return static_cast<Usage>(a_bits); });
		eng->add_function("plain_of", [](Plain a_plain) { return a_plain; });
		eng->add_function("probe", []() { return std::make_shared<Probe>(); });
		eng->add_function("facing_of", [](const std::shared_ptr<Probe>& a_probe) { return static_cast<int>(a_probe->facing); });
		dynamic_binder<Probe>(*eng, "Probe").property("facing", &Probe::facing).build();
		bind_registrar(eng, host_enum_context{});
		return eng;
	}

	static std::string run(const std::shared_ptr<engine>& a_engine, const std::string& a_script) {
		auto text = std::make_shared<std::ostringstream>();
		a_engine->set_output_stream(text);
		try {
			a_engine->execute(a_script);
		} catch (const static_check_error& err) {
			return text->str() + "load: " + err.what();
		} catch (const std::exception& ex) {
			return text->str() + "raised: " + ex.what();
		}
		return text->str();
	}

	static std::string bind_failure(const std::function<void(engine&)>& a_bind) {
		auto eng = make_engine();
		try {
			a_bind(*eng);
		} catch (const std::exception& ex) {
			return ex.what();
		}
		return "no error";
	}

	void forge_tests() override {
		test("a_registered_enum_is_a_script_enum_with_the_hosts_numbers", [this]() {
			auto eng = bound_engine();
			check_eq(std::string("east 5 south 6\nnorth\nnorth east south\n"), run(eng, R"JAI(
print("{} {} {} {}", Heading.east, cast<int>(Heading::east), Heading.south, cast<int>(Heading.south));
Heading h;
print("{}", h);
string out = "";
for (Heading each : Heading) { out += (out.empty() ? "" : " ") + to_string(each); }
print(out);
)JAI"));
			check_eq(std::string("raised: Cannot cast 7 to 'Heading': not one of its values"), run(eng, "cast<Heading>(7);"));
		});

		test("a_registered_flags_enum_has_the_flags_operators_methods_and_walk", [this]() {
			auto eng = bound_engine();
			check_eq(std::string("sampled|copy_dst 17 true false\n{} sampled|color_target|copy_src|copy_dst\nsampled copy_dst\n"), run(eng, R"JAI(
Usage u = Usage.sampled | Usage.copy_dst;
print("{} {} {} {}", u, cast<int>(u), u.contains(Usage.sampled), u.contains_any(Usage.copy_src, Usage.color_target));
print("{} {}", Usage{}, ~Usage{});
string out = "";
for (Usage flag : u) { out += (out.empty() ? "" : " ") + to_string(flag); }
print(out);
)JAI"));
			check(run(eng, "Usage.sampled | Heading.north;").find("an enum_flags value combines only with its own type") != std::string::npos);
		});

		test("a_host_function_takes_and_returns_the_enums_values", [this]() {
			auto eng = bound_engine();
			check_eq(std::string("east south\n40\n17\nsampled|copy_dst\n"), run(eng, R"JAI(
print("{} {}", turn(Heading.north), turn(Heading.east));
print("{}", unlisted());
print("{}", usage_bits(Usage.sampled | Usage.copy_dst));
print("{}", usage_of(17));
)JAI"));
			check(run(eng, "turn(2);").find("load: ") == 0, "an int argument is refused at load");
			check_eq(std::string("raised: Cannot convert int to Heading"), run(eng, "var x = 2; turn(x);"));
			check_eq(std::string("raised: Cannot convert Usage to Heading"), run(eng, "var x = Usage.sampled; turn(x);"));
			check_eq(std::string("5 5 true false 7\n"), run(eng, "map<Heading, int> m = {Heading.east: 5}; map<Usage, int> u = {Usage.sampled | Usage.copy_dst: 7}; "
				"print(\"{} {} {} {} {}\", m.get(turn(Heading.north), -1), m.get(Heading.east, -1), m.contains(turn(Heading.north)), m.has(unlisted()), u.get(usage_of(17), -1));"), "a map asked by a returned value");
			check_eq(std::string("1 1\n"), run(eng, "var p = plain_of(1); print(\"{} {}\", p, cast<int>(p) + 0);"), "an enum no registrar names stays an int");
		});

		test("a_bound_field_and_a_jai_property_read_and_write_the_enum", [this]() {
			auto eng = bound_engine();
			check_eq(std::string("north south 6\n"), run(eng, R"JAI(
var p = probe();
string before = to_string(p.facing);
p.facing = Heading.south;
print("{} {} {}", before, p.facing, facing_of(p));
)JAI"));
			check_eq(std::string("raised: Cannot convert int to Heading"), run(eng, "var p = probe(); var x = 1; p.facing = x;"));
			auto rover = std::make_shared<Rover>();
			eng->add_global("rover", rover);
			check_eq(std::string("east sampled\n"), run(eng, "print(\"{} {}\", rover.heading, rover.usage); rover.heading = Heading.north; rover.usage = Usage.copy_src | Usage.copy_dst;"));
			check(rover->heading.get() == Heading::north && rover->usage.get() == static_cast<Usage>(24), "the script's stores reach the C++ properties");
		});

		test("an_archive_saves_the_number_and_loads_a_number_or_a_name", [this]() {
			auto eng = bound_engine();
			Rover rover;
			rover.heading = Heading::south;
			rover.usage = static_cast<Usage>(17);
			const std::string json = to_json(*eng, rover, 0);
			check_eq(std::string("{\"heading\": 6,\"usage\": 17}"), json);
			for (bool binary : {false, true}) {
				const Rover loaded = binary ? from_binary<Rover>(*eng, to_binary(*eng, rover)) : from_json<Rover>(*eng, json);
				check(loaded.heading.get() == Heading::south && loaded.usage.get() == static_cast<Usage>(17), binary ? "binary" : "JSON");
			}
			const Rover named = from_json<Rover>(*eng, "{\"heading\": \"north\", \"usage\": \"copy_src | sampled\"}");
			check(named.heading.get() == Heading::north && named.usage.get() == static_cast<Usage>(9), "names load");
			check(from_json<Rover>(*eng, "{\"usage\": \"{}\"}").usage.get() == Usage::none, "{} is the empty value");
			std::string refused = "no error";
			try {
				from_json<Rover>(*eng, "{\"heading\": \"lava\"}");
			} catch (const serialization_error& err) {
				refused = err.what();
			}
			check_eq(std::string("'lava' is not a value of 'Heading'"), refused);
			check_eq(std::string("{\"$type\":\"Log\",\"$val\":{\"h\":6}}\nnorth\n"), run(eng, R"JAI(
class Log { Heading h = Heading.south; }
print("{}", to_json(Log()));
print("{}", from_json<Log>("{\"h\": \"north\"}").h);
)JAI"), "a script object's field saves the number and loads the name");
		});

		test("the_checker_holds_a_host_enum_to_its_values_and_its_name", [this]() {
			auto eng = bound_engine();
			check(run(eng, "Heading h = 3;").find("load: ") == 0, "an int does not enter its slot");
			check(run(eng, "Heading h = Usage.sampled;").find("cannot initialize 'h' declared 'Heading' with 'Usage'") != std::string::npos, "nor another enum's value, at load");
			check(run(eng, "enum Heading { up, down }").find("cannot declare enum 'Heading': the host declares a C++ enum of that name; give the enum another name") != std::string::npos);
			check(run(eng, "class Heading {}").find("cannot declare class 'Heading': the host declares a C++ enum of that name; give the class another name") != std::string::npos);
			check_eq(std::string("down\n"), run(eng, "namespace geo { enum Heading { up, down } } print(\"{}\", geo::Heading.down);"), "a namespace's enum is another name");
			check(run(eng, "Heading h = Heading.west;").find("no value 'west' in enum 'Heading' (declared by the host)") != std::string::npos, "a value the enum lacks is a load error");
			run(eng, "enum Tide { low, high }");
			check(run(eng, "Tide t = Tide::mid;").find("no value 'mid' in enum 'Tide' (declared by an earlier run)") != std::string::npos, "as for an enum an earlier run declared");
			check(run(eng, "Tide t = Heading.east;").find("cannot initialize 't' declared 'Tide' with 'Heading'") != std::string::npos, "an earlier run's enum slot too");
			for (const char* declaration : {"var Heading = 3;", "int Heading() { return 1; }"}) {
				const std::string kind = declaration[0] == 'v' ? "variable" : "function";
				check(run(eng, declaration).find("cannot declare " + kind + " 'Heading': the host declares a C++ enum of that name; give the " + kind + " another name") != std::string::npos, kind);
			}
			check_eq(std::string("east\n"), run(eng, "print(\"{}\", Heading.east);"), "the table stands");
		});

		test("a_host_enums_table_is_the_enum_in_a_parallel_body_and_a_by_copy_lambda", [this]() {
			auto eng = bound_engine();
			eng->parallel_thread_count(4);
			check_eq(std::string("[south, south, south, south] [6, 6, 6, 6] [east, south, east, south]\n"), run(eng, R"JAI(
array<Heading> hs = [Heading.north, Heading.north, Heading.north, Heading.north];
array<int> ns = [0, 0, 0, 0];
parallel_for (auto& h : hs) { h = Heading.south; }
parallel_for (auto& n : ns) { Heading h = Heading::south; n = cast<int>(h); }
array<Heading> turned = [Heading.north, Heading.east, Heading.north, Heading.east];
parallel_for (auto& h : turned) { if (h == Heading.north) { h = Heading.east; } else { h = Heading.south; } }
print("{} {} {}", hs, ns, turned);
)JAI"));
			check_eq(std::string("sampled|copy_dst [true, true, true, true]\n"), run(eng, R"JAI(
auto by_copy = [=]() { return Usage.sampled | Usage.copy_dst; };
array<bool> held = [false, false, false, false];
parallel_for (auto& b : held) { b = (Usage.sampled | Usage.copy_src).contains(Usage.copy_src); }
print("{} {}", by_copy(), held);
)JAI"));
		});

		test("a_registration_is_checked_where_bind_registrar_declares_it", [this]() {
			check_eq(std::string("enum_registrar 'Spread': 'odd' is 24, not a single bit (bits 0 to 62)"),
			         bind_failure([](engine& a_engine) { bind_registrar(a_engine, spread_context{}); }));
			check_eq(std::string("enum_registrar 'Doubled': 'b' takes the bit of 'a'"), bind_failure([](engine& a_engine) { bind_registrar(a_engine, doubled_context{}); }));
			check_eq(std::string("enum_registrar 'Misnamed': 'no way' is not a name"), bind_failure([](engine& a_engine) { bind_registrar(a_engine, misnamed_context{}); }));
			check_eq(std::string("enum_registrar 'Repeated': 'a' is listed twice"), bind_failure([](engine& a_engine) { bind_registrar(a_engine, repeated_context{}); }));
		});

		test("a_second_bind_and_a_second_engine_each_hold_the_enum", [this]() {
			auto first = bound_engine();
			bind_registrar(first, host_enum_context{});
			auto second = bound_engine();
			check_eq(std::string("south\n"), run(first, "print(\"{}\", turn(Heading.east));"));
			check_eq(std::string("east\n"), run(second, "print(\"{}\", Heading.east);"));
		});
	}
};

} // namespace jai::foundry::tests

using host_enum_tests = jai::foundry::tests::host_enum_tests;
FOUNDRY_REGISTER(host_enum_tests)
