// A host that runs a text between two frames. A text that declares nothing (expressions and statements) leaves the definition epoch, so what the
// engine proved about the frame's functions stands: each text here changes something such a proof must never have rested on
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include "../case_table.hpp"
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class frame_text_tests : public suite {
public:
	frame_text_tests() : suite("Frame Text") {}

	enum class which { interp, vm, vm_reference };
	struct backend_form { which form; const char* name; };
	static constexpr backend_form backends[] = { {which::interp, "interpreter"}, {which::vm, "vm"}, {which::vm_reference, "vm-reference"} };

	static std::shared_ptr<engine> made(which w) {
		auto e = make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		e->import_recheck_interval(0);
		stdlib::register_all(*e);
		return e;
	}
	static std::string call(engine& e, held_value& function) {
		const auto r = function.as_function()({});
		return r ? r.value().to_string() : "throw:" + e.format_error(r);
	}

	// by-value parameters, a map loop, a local copy and a parallel loop: a proof or an admission each
	static constexpr const char* program = R"(
		import "rules.jai";
		class Pos { int x = 1; int y = 2; }
		class Shape { int area() { return 1; } }
		class Square : Shape { int area() override { return 7; } }
		class Counting : Shape { int seen = 0; int area() override { seen = seen + 1; return seen; } }
		Pos at = Pos();
		var touch = [](Pos& p) { };
		function<void(Pos&)> typed_touch = [](Pos& p) { };
		var shape = Shape();
		shared_ptr<Shape> held = make_shared<Shape>();
		map<string, int> m = {"a": 1, "b": 2};
		array<int> xs = [1, 2, 3];
		Pos scale = Pos();
		int read(Pos p) { return p.x + p.y; }
		int through(Pos p) { touch(p); return p.x; }
		int through_typed(Pos p) { typed_touch(p); return p.x + p.y; }
		int by_var(var v) { touch(v); return v.x; }
		int looped() { int s = 0; for (auto& [k, v] : m) { s = s + v; } return s; }
		int local() { Pos q = at; touch(at); return q.x * 10 + at.x; }
		int weigh(Pos p) { adjust(); return p.x; }
		string frame() {
			auto h = held;
			parallel_for (auto& x : xs) { x = x + h.area(); }
			int weighed = weigh(scale);
			return `read ${read(at)} through ${through(at)} ${through_typed(at)} ${by_var(at)} looped ${looped()} local ${local()} weigh ${weighed} ${scale.x} area ${shape.area()} at ${at.x} ${at.y} xs ${xs}`;
		}
	)";
	static constexpr const char* first_frame = "read 3 through 1 3 1 looped 3 local 11 weigh 1 1 area 1 at 1 2 xs [2, 3, 4]";
	struct text_case { const char* code; const char* next_frame; };
	static constexpr text_case texts[] = {
		{"1;", "read 3 through 1 3 1 looped 3 local 11 weigh 1 1 area 1 at 1 2 xs [3, 4, 5]"},
		{"touch = [](Pos& p) { p.x = p.x + 5; };", "read 3 through 6 3 6 looped 3 local 16 weigh 1 1 area 1 at 6 2 xs [3, 4, 5]"},
		{"typed_touch = [](Pos& p) { p.x = p.x + 3; p.y = 9; };", "read 3 through 1 13 1 looped 3 local 11 weigh 1 1 area 1 at 1 2 xs [3, 4, 5]"},
		{"touch = 3; touch = [](Pos& p) { p.x = 0; };", "read 3 through 0 3 0 looped 3 local 10 weigh 1 1 area 1 at 0 2 xs [3, 4, 5]"},
		{"held = make_shared<Square>();", "read 3 through 1 3 1 looped 3 local 11 weigh 1 1 area 1 at 1 2 xs [9, 10, 11]"},
		{"shape = Square();", "read 3 through 1 3 1 looped 3 local 11 weigh 1 1 area 7 at 1 2 xs [3, 4, 5]"},
		{"at = Pos(); at.x = at.x + 4;", "read 7 through 5 7 5 looped 3 local 55 weigh 1 1 area 1 at 5 2 xs [3, 4, 5]"},
		{"m[\"c\"] = 40;", "read 3 through 1 3 1 looped 43 local 11 weigh 1 1 area 1 at 1 2 xs [3, 4, 5]"},
		{"xs.push(100);", "read 3 through 1 3 1 looped 3 local 11 weigh 1 1 area 1 at 1 2 xs [3, 4, 5, 101]"},
		{"if (xs.size() == 3) { held = make_shared<Square>(); touch = [](Pos& p) { p.x = p.x + 1; }; shape = Square(); }",
			"read 3 through 2 3 2 looped 3 local 12 weigh 1 1 area 7 at 2 2 xs [9, 10, 11]"},
		{"for (int i = 1; i < 3; i++) { touch = [i](Pos& p) { p.x = p.x + i; }; frame(); }", "read 6 through 6 6 6 looped 3 local 46 weigh 1 1 area 1 at 6 2 xs [5, 6, 7]"},
		{"held = make_shared<Counting>();", "throw:parallel_for: method 'area' of 'Counting' writes its object, and captured 'h' is read-only"},
		{"if (true) { import \"rules.jai\"; }", "read 3 through 1 3 1 looped 3 local 11 weigh 1 10 area 1 at 1 2 xs [3, 4, 5]"},   // adjust writes scale now: weigh's p is the copy it was given
	};

	void forge_tests() override {
		test("a_text_that_declares_nothing_changes_what_the_next_frame_reads", [this]() {
			const script_folder folder("frame_text");
			for (const auto& [form, name] : backends) {
				for (const bool as_bite : {false, true}) {
					check_each(texts, [&](const text_case& c) {
						folder.write("rules.jai", "void adjust() { }\n");
						auto e = made(form);
						e->add_include_path(folder.at.string());
						e->execute(std::string(program));
						held_value frame = e->get_variable("frame");
						const std::string where = std::string(name) + (as_bite ? ", a bite: " : ": ");
						check_eq(std::string(first_frame), call(*e, frame), where + "the first frame");
						folder.write("rules.jai", "void adjust() { scale.x = scale.x + 9; }\n");
						if (as_bite) {
							auto bite = e->jaibite(c.code);
							e->execute(bite);
						} else { e->execute(std::string(c.code)); }
						const std::string got = call(*e, frame), wanted = c.next_frame;
						check_true(wanted.rfind("throw:", 0) == 0 ? got.rfind(wanted, 0) == 0 : got == wanted, where + got);
					});
				}
			}
		});

		test("the_definition_epoch_moves_for_a_text_that_declares", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute("int frames = 0; void frame() { frames = frames + 1; } void tick(int n) { frames = frames + n; }");
			const auto moves = [&](const auto& run) {
				const uint64_t before = detail::engine_access::definition_epoch(*e);
				run();
				return detail::engine_access::definition_epoch(*e) != before;
			};
			const auto text = [&](const std::string& code) { return moves([&] { e->execute(code); }); };
			auto bite = e->jaibite("frame();"), declaring = e->jaibite("int shown = 1; frame();");
			for (const char* code : {"frame();", "frame();", "tick(3);", "frames = 7;", "if (frames > 0) { int n = 2; tick(n); }", "for (int i = 0; i < 2; i++) { frame(); }"}) {
				check_false(text(code), code);
			}
			check_false(moves([&] { e->execute(bite); }), "a bite");
			for (const char* code : {"int hud = 1; frame();", "int hud = 1; frame();", "int hook() { return 1; } frame();", "class Late { int v = 0; }", "enum Mood { calm, angry }", "namespace late { int v = 1; }"}) {
				check_true(text(code), code);
			}
			check_true(moves([&] { e->execute(declaring); }), "a bite that declares");
			check_true(moves([&] { e->execute("tick(n);", {{"n", e->make_value(int64_t{2})}}); }), "a text with names of its own");
		});

		test("a_parallel_frame_keeps_its_admission_over_a_text_that_declares_nothing", [this]() {
			if (vm_reference_run()) { return; }
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"(
				class Body { float x = 0.0; void step(float dt) { x = x + dt; } }
				array<Body> bodies;
				for (int i = 0; i < 64; i++) { bodies.push(Body()); }
				void frame() { parallel_for (auto& b : bodies) { b.step(0.5); } }
			)");
			held_value frame = e->get_variable("frame");
			(void)call(*e, frame);
			const uint64_t before = detail::engine_access::cells_counters(*e).planned_entries;
			for (int i = 0; i < 200; ++i) {
				e->execute("1;");
				(void)call(*e, frame);
			}
			// a body admitted again enters its method by the plan once more, in every frame; one that stands, once in a lane that had not run it yet
			check_true(detail::engine_access::cells_counters(*e).planned_entries - before < 100, "the parallel body is admitted once");
			check_eq(100.5, e->execute("bodies[63].x;").as_float());
		});
	}
};

} // namespace jai::foundry::tests

using frame_text_tests = jai::foundry::tests::frame_text_tests;
FOUNDRY_REGISTER(frame_text_tests)
