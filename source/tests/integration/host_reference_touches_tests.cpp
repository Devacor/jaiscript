#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/script_extensible.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace host_reference_touches_hosts {

	struct host_log {
		std::string text;
		void note(const std::string& a_event) { text += (text.empty() ? "" : " ") + a_event; }
	};

	struct team : jai::script_extensible {
		int64_t points = 20;
		int64_t spare = 900;
		double pace = 1.5;
		std::string name = "reds";
		const int64_t fixed = 11;
		int64_t reads = 0;
		int64_t writes = 0;
		team() = default;
		team(const team& a_other) : points(a_other.points), pace(a_other.pace), name(a_other.name + "'s copy") {}
		int64_t health() const { return points; }
		int64_t add(int64_t a_n) { return points += a_n; }
		int64_t checked(int64_t a_n) {
			if (a_n == 2) { throw std::runtime_error("no turn " + std::to_string(a_n)); }
			return a_n;
		}
	};

	struct unit {
		host_log* log;
		team side;
		int64_t asked = 0;
		explicit unit(host_log* a_log) : log(a_log) {}
		~unit() { log->note("~unit"); }
		team& asked_team() { ++asked; return side; }
	};

	// a part that does not begin where the object does
	struct front { int64_t first = 1; virtual ~front() = default; };
	struct back { int64_t second = 2; int64_t twice() const { return second * 2; } };
	struct both : front, back { int64_t third = 3; };
	struct longer : both { int64_t fourth = 4; };

}

namespace jai::foundry::tests {

// A member read, a member written and a method called through the T& a host call returns: the answers of the object itself, on every backend
class host_reference_touches_tests : public suite {
public:
	host_reference_touches_tests() : suite("Host Reference Touches") {}

	using team = host_reference_touches_hosts::team;
	using unit = host_reference_touches_hosts::unit;

	static void bind_team(engine& a_engine, int64_t team::*a_points = &team::points) {
		dynamic_binder<team>(a_engine, "Team").constructor<>().property("points", a_points).property("pace", &team::pace).property("name", &team::name).property("fixed", &team::fixed)
			.property("counted", [](team& t) { ++t.reads; return t.points; }, [](team& t, int64_t v) { ++t.writes; t.points = v; })
			.property("reads", &team::reads).property("writes", &team::writes)
			.method("health", &team::health).method("add", &team::add).method("checked", &team::checked);
		dynamic_binder<unit>(a_engine, "Unit").property("asked", &unit::asked).method("team", &unit::asked_team);
	}

	static std::shared_ptr<engine> make_host_engine(host_reference_touches_hosts::host_log& a_log, int64_t team::*a_points = &team::points) {
		auto e = make_engine();
		stdlib::register_all(*e);
		bind_team(*e, a_points);
		e->add_function("make_unit", [&a_log]() { return std::make_shared<unit>(&a_log); });
		e->add_function("mark", [&a_log](std::string a_event) { a_log.note(a_event); });
		return e;
	}

	static std::string value_of(engine& a_engine, const std::string& a_program) {
		try { return a_engine.execute(a_program).to_string(); }
		catch (const std::exception& x) { return std::string("raised: ") + x.what(); }
	}

	// the program's value (or what it raised), then the events it ran
	static std::string run(const std::string& a_program) {
		host_reference_touches_hosts::host_log log;
		auto e = make_host_engine(log);
		const std::string result = value_of(*e, a_program);
		return result + " | " + log.text;
	}

	// what the load refuses, without its place: file:line:column: error: text (declared at line:column)
	static std::string refusal(const std::string& a_program) {
		const std::string said = run(a_program);
		const size_t from = said.find("error: ");
		return from == std::string::npos ? said : said.substr(from + 7, said.find_first_of("(\n", from) - from - 7);
	}

	void forge_tests() override {
		test("the_object_lives_through_a_touch_that_drops_it", [this]() {
			const auto turns = [](const std::string& a_body) {
				return "int f() { int s = 0; for (int i = 0; i < 3; ++i) { auto u = make_unit(); auto drop = [&u]() { u = null; mark(\"dropped\"); return 1; }; " + a_body + " mark(\"after\"); } return s; } f()";
			};
			const std::string turn = "dropped ~unit after";
			const std::string three = turn + " " + turn + " " + turn;
			check_eq("63 | " + three, run(turns("s += u.team().add(drop());")), "a method whose argument drops the object");
			check_eq("63 | " + three, run(turns("s += u.team().points + drop();")), "a field read before the drop");
			check_eq("63 | " + three, run(turns("{ Team& t = u.team(); s += drop(); s += t.points; }")), "a field read after it");
			check_eq("63 | " + three, run(turns("{ Team& t = u.team(); s += drop(); s += t.health(); }")), "a method called after it");
			check_eq("33 | " + three, run(turns("{ Team& t = u.team(); t.points = drop() + 10; s += t.points; }")), "a field written after it");
			check_eq("66 | " + three, run(turns("{ Team& t = u.team(); t.points += drop(); t.points++; s += t.points; }")), "a compound write");
			check_eq("63 | " + three, run(turns("{ auto touch = [&](Team& t) { int n = drop(); return n + t.points; }; s += touch(u.team()); }")), "a T& argument");
		});

		test("a_reference_reaches_the_objects_own_members", [this]() {
			check_eq(std::string("7 7 2.5 blues 11 27 | ~unit"), run(
				"string f() { auto u = make_unit(); auto& t = u.team(); string s; for (int i = 0; i < 3; ++i) { t.points = 7; t.pace = 2.5; t.name = \"blues\"; auto& same = u.team(); "
				"s = `${same.points} ${u.team().health()} ${same.pace} ${u.team().name} ${t.fixed} ${same.add(20)}`; } return s; } f()"));
			// a store the member's own kind does not take goes by the setter: its conversion, its text
			for (const std::string value : { "2.9", "true", "\"many\"", "null" }) {
				const std::string stores = "string f(Team& t) { string s; for (int i = 0; i < 2; ++i) { try { var v = " + value + "; t.points = v; s += to_string(t.points) + \" \"; } catch (e) { s += e.message + \" \"; } } return s; } ";
				check_eq(run(stores + "Team o; f(o);") + "~unit", run(stores + "f(make_unit().team());"), "t.points = " + value);
			}
			const std::string read_only = "string f(var& t) { string s; for (int i = 0; i < 2; ++i) { try { t.fixed = 3; } catch (e) { s += e.message + to_string(t.fixed) + \" \"; } } return s; } ";
			check_eq(run(read_only + "Team o; f(o);") + "~unit", run(read_only + "f(make_unit().team());"), "a read-only member");
		});

		test("a_part_at_an_offset_is_reached_where_it_stands", [this]() {
			using namespace host_reference_touches_hosts;
			auto e = make_engine();
			stdlib::register_all(*e);
			both one;
			longer two;
			dynamic_binder<front>(*e, "Front").property("first", &front::first);
			dynamic_binder<back>(*e, "Back").property("second", &back::second).method("twice", &back::twice);
			dynamic_binder<both>(*e, "Both").base_class<front>().base_class<back>().property("third", &both::third);
			e->add_function("one", [&one]() -> both& { return one; });
			e->add_function("two", [&two]() -> both& { return two; });
			e->add_function("two_back", [&two]() -> back& { return two; });
			// one site meets two dynamic types and two classes
			check_eq(std::string("22 40 200 | 22 40 200 | 2 20 200"), value_of(*e,
				"void set(Both& b, int by) { b.second = by * 2; b.third = by; } int second(const var& b) { return b.second; } int twice(const var& b) { return b.twice(); }"
				"string s; for (int i = 0; i < 3; ++i) { set(one(), 1); set(two(), 10); two_back().second = second(two()) * 5; s = `${second(one()) + second(two()) / 5} ${twice(one()) * 10} ${twice(two_back())}`; }"
				"string t; for (int i = 0; i < 3; ++i) { t = `${second(one()) + second(two()) / 5} ${twice(one()) * 10} ${twice(two())}`; }"
				"s + \" | \" + t + \" | \" + `${one().second} ${two().second / 5} ${two().twice()}`"));
			check_eq(int64_t{100}, two.second);
			check_eq(int64_t{10}, two.third);
			check_eq(int64_t{1}, two.first);
		});

		test("a_script_class_over_the_object_behind_the_reference", [this]() {
			host_reference_touches_hosts::host_log log;
			auto e = make_host_engine(log);
			std::shared_ptr<team> kept;
			e->add_function("keep", [&kept](std::shared_ptr<team> a_team) { kept = std::move(a_team); });
			e->add_function("kept", [&kept]() -> team& { return *kept; });
			// the same sites meet the script object and the T& to its C++ part, in turn
			check_eq(std::string("20 1020 3; 25 1025 3; 30 1030 3; | 20 20; 25 25; 30 30; | 35"), value_of(*e,
				"class Squad : Team { int bonus = 3; Squad() : super() {} int health() override { return points + 1000; } }"
				"int points_of(const var& x) { return x.points; } int health_of(const var& x) { return x.health(); }"
				"string f() { auto s = make_shared<Squad>(); keep(s); string a; string b; for (int i = 0; i < 3; ++i) {"
				" a += `${points_of(s)} ${health_of(s)} ${s.bonus}; `; b += `${points_of(kept())} ${health_of(kept())}; `; kept().points = s.points + 5; }"
				" return a + \"| \" + b + \"| \" + to_string(s.points); } f()"));
			check_eq(std::string("raised"), value_of(*e, "auto s = make_shared<Squad>(); keep(s); auto& t = kept(); var& v = t; v.bonus;").substr(0, 6), "the T& names the C++ class: no script field");
			kept.reset();
		});

		test("a_const_reference_refuses_what_writes", [this]() {
			for (const std::string touch : { "t.add(1)", "t.points = 1", "t.points += 1", "t.name = \"x\"", "auto& w = t; w.points = 1" }) {
				const std::string through_object = refusal("Team o; const Team& t = o; " + touch + ";");
				check_true(through_object.find("const") != std::string::npos, touch + ": " + through_object);
				check_eq(through_object, refusal("auto u = make_unit(); const Team& t = u.team(); " + touch + ";"), "a const local: " + touch);
				check_eq(through_object, refusal("auto u = make_unit(); void f(const Team& t) { " + touch + "; } f(u.team());"), "a const parameter: " + touch);
			}
			check_eq(std::string("60 | ~unit"), run("int f(const Team& t) { int s = 0; for (int i = 0; i < 3; ++i) { s += t.health(); } return s; } f(make_unit().team())"), "a const method runs");
		});

		test("a_class_bound_again_and_a_second_engine_answer_for_themselves", [this]() {
			host_reference_touches_hosts::host_log log;
			auto e = make_host_engine(log);
			auto other = make_host_engine(log, &team::spare);
			const std::string program = "auto u = make_unit(); int f() { int s = 0; for (int i = 0; i < 3; ++i) { s += u.team().points; u.team().points = 1; } return s; } int g(Team& t) { int s = 0; for (int i = 0; i < 3; ++i) { s += t.health(); } return s; }";
			check_eq(std::string(), value_of(*e, program + " \"\""));
			check_eq(std::string(), value_of(*other, program + " \"\""));
			check_eq(std::string("22 3"), value_of(*e, "`${f()} ${g(u.team())}`"));
			check_eq(std::string("902 60"), value_of(*other, "`${f()} ${g(u.team())}`"));
			check_eq(std::string("3 3"), value_of(*e, "`${f()} ${g(u.team())}`"));
			dynamic_binder<team>(*e, "Team").property("points", &team::spare).method("health", [](const team& t) { return t.points + 100; });
			check_eq(std::string("902 303"), value_of(*e, "`${f()} ${g(u.team())}`"), "bound again under its name");
			check_eq(std::string("3 60"), value_of(*other, "`${f()} ${g(u.team())}`"));
		});

		test("an_accessor_with_an_effect_runs_once_a_touch", [this]() {
			check_eq(std::string("60 3 0 3 | ~unit"), run("string f() { auto u = make_unit(); int s = 0; for (int i = 0; i < 3; ++i) { s += u.team().counted; } int n = u.asked; auto& t = u.team(); return `${s} ${t.reads} ${t.writes} ${n}`; } f()"));
			check_eq(std::string("63 6 6 1 | ~unit"), run("string f() { auto u = make_unit(); auto& t = u.team(); int s = 0; for (int i = 0; i < 3; ++i) { t.counted = 20; s += t.counted; t.counted += 1; } s += 3; return `${s} ${t.reads} ${t.writes} ${u.asked}`; } f()"));
			check_eq(std::string("3 23 | ~unit"), run("string f() { auto u = make_unit(); for (int i = 0; i < 3; ++i) { u.team().add(1); } int n = u.asked; return `${n} ${u.team().points}`; } f()"));
		});

		test("a_method_that_raises", [this]() {
			const std::string turns = "string f(Team& t) { string s; for (int i = 0; i < 4; ++i) { try { s += to_string(t.checked(i)); } catch (e) { s += \"(\" + e.message + \")\"; } } return s; } ";
			check_eq(std::string("01(no turn 2)3 | ~unit"), run(turns + "f(make_unit().team())"));
			check_eq(std::string("01(no turn 2)3 | "), run(turns + "Team o; f(o)"));
			const std::string refused = "string f(Team& t) { string s; for (int i = 0; i < 2; ++i) { try { var v = \"one\"; s += to_string(t.add(v)); } catch (e) { s += \"(\" + e.message + \")\"; } } return s; } ";
			check_eq(run(refused + "Team o; f(o)") + "~unit", run(refused + "f(make_unit().team())"), "an argument it does not take");
		});

		test("one_site_meets_every_form_of_its_class", [this]() {
			// a T&, an object the script made, a shared_ptr, a script class over it and one that has the method itself, in every order at one site
			const std::string forms = "class Own : Team { int more = 5; } class Hides : Team { int extra = 0; int health() override { return 1000 + points; } } "
				"auto u = make_unit(); auto v = make_unit(); Team made; made.points = 1; auto shared = make_shared<Team>(); shared.points = 2; Own own; own.points = 3; Hides hides; hides.points = 4; v.team().points = 5; ";
			const std::string touch = "string touch(var& t) { string s; try { s += `${t.points},${t.pace},${t.name} `; t.points = t.points + 10; t.points += 1; t.pace = 2.5; t.name = \"n\"; s += `${t.health()} ${t.add(2)} ${t.points} `; } catch (e) { s += \"raised \"; } return s; } ";
			const std::vector<std::string> given = { "touch(u.team())", "touch(made)", "touch(shared)", "touch(own)", "touch(hides)", "touch(v.team())" };
			for (size_t first = 0; first < given.size(); ++first) {
				for (size_t second = 0; second < given.size(); ++second) {
					std::string alone, mixed;
					const std::string calls[] = { given[first], given[second], given[first], given[second], given[second], given[first] };
					for (size_t i = 0; i < std::size(calls); ++i) {
						std::string own_site = touch;   // the same body at a site of its own for each form
						const std::string name = "touch" + std::to_string(i % 6 == 0 || i == 2 || i == 5 ? first : 10 + second);
						own_site.replace(own_site.find("touch("), 6, name + "(");
						if (i < 2 && (i == 0 || first != second)) { alone += own_site; }
						mixed += (i ? " + " : "") + calls[i];
					}
					std::string separate = mixed;
					if (first != second) {
						for (const auto& [which, tag] : { std::pair{ first, first }, std::pair{ second, 10 + second } }) {
							const std::string from = given[which], to = "touch" + std::to_string(tag) + from.substr(5);
							for (size_t at = separate.find(from); at != std::string::npos; at = separate.find(from, at + to.size())) { separate.replace(at, from.size(), to); }
						}
						check_eq(run(forms + alone + separate), run(forms + touch + mixed), given[first] + " beside " + given[second]);
					} else {
						const std::string said = run(forms + touch + mixed);
						check(said.find("raised") == std::string::npos, given[first] + " alone: " + said);
					}
				}
			}
		});

		test("a_touch_is_answered_by_its_site", [this]() {
			// the VM's count of members and calls asked for by name: a turn through a T& asks for none, as through the object
			host_reference_touches_hosts::host_log log;
			auto e = engine::make();
			stdlib::register_all(*e);
			bind_team(*e);
			e->add_function("make_unit", [&log]() { return std::make_shared<unit>(&log); });
			e->execute("auto u = make_unit(); auto& t = u.team(); string word = \"w\";");
			const auto asked = [&e](const std::string& body) {
				e->execute("void f(int n) { float s = 0.0; for (int i = 0; i < n; ++i) { " + body + " } }");
				e->execute("f(10);");
				const auto before = jai::detail::engine_access::cells_counters(*e);
				e->execute("f(200);");
				const auto after = jai::detail::engine_access::cells_counters(*e);
				return after.general_members - before.general_members;
			};
			if (asked("s += t.counted;") == 0) { return; }   // an accessor is asked for at every turn: this build keeps no count
			for (const std::string body : { "s += u.team().points;", "s += u.team().health();", "u.team().add(1);", "s += t.points;", "s += t.pace;", "t.points = i;", "t.name = word;", "s += t.health();" }) {
				check_eq(0ull, asked(body), body);
			}
		});
	}
};

} // namespace jai::foundry::tests

using host_reference_touches_tests = jai::foundry::tests::host_reference_touches_tests;
FOUNDRY_REGISTER(host_reference_touches_tests)
