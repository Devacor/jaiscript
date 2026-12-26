// A method call site that meets more receiver classes than its rows hold keeps each further class's row in its overflow rows, which
// never rotate out: a call on a held class enters as a row hit, the full resolution runs once per class and method epoch, and past the
// cap a class pays the resolution while the held rows keep answering. Both kinds of site: obj.m(...) and a bare sibling call inside a
// base method. Every case holds the interpreter, the vm and the vm-reference backend to one stated text, the vm again with a row
// declined every nth time where the build carries the lever, and asks the vm's counters whether an overflow row answered.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

struct overflow_host_probe {
	int64_t pick(int64_t n) { return n * 1000; }
	int64_t tag() { return 7; }
};

class method_site_overflow_tests : public suite {
public:
	method_site_overflow_tests() : suite("Method Site Overflow") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, uint32_t miss_every = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		dynamic_binder<overflow_host_probe>(*e, "OverflowHostProbe").constructor<>().method("pick", &overflow_host_probe::pick).method("tag", &overflow_host_probe::tag).build();
		if (miss_every) { e->cells_miss_every(miss_every); }
		return e;
	}

	static std::string run(which w, const std::vector<std::string>& steps, uint32_t miss_every = 0) {
		auto e = make_for(w, miss_every);
		std::string result;
		for (const auto& step : steps) {
			try { result += e->execute(step).to_string() + "|"; } catch (const std::exception& ex) { result += std::string("throw:") + ex.what() + "|"; }
		}
		return result;
	}

	// the vm's count of calls an overflow row answered
	void all(const std::vector<std::string>& steps, const std::string& expected, const std::string& label) {
		const std::string oracle = run(which::interp, steps);
		check_eq(expected, oracle, label + ": expected");
		check_eq(oracle, run(which::vm, steps, 0), label + ": vm");
		check_eq(oracle, run(which::vm_reference, steps), label + ": vm-reference");
		if (engine::miss_injection_available()) {
			for (uint32_t every : { 1u, 2u, 3u, 5u }) { check_eq(oracle, run(which::vm, steps, every), label + ": a row declined every " + std::to_string(every)); }
		}
	}

	static std::string derived(int j) {
		const std::string n = std::to_string(j);
		return "class K" + n + " : Base { int pick(int n) override { return n + " + std::to_string(j * j) + "; } int tag() override { return " + n + "; } }\n";
	}

	// Base and classes K1..Kn, a pool of one instance of each, and two rounds over the pool: round_method calls obj.pick(i) and obj.tag()
	// (two CALL_METHOD sites), round_sibling calls go(i), whose body calls pick(n) and tag() bare (a sibling site with arguments, one without)
	static std::string classes(int count) {
		std::string result = "class Base { int k = 1; int pick(int n) { return n; } int tag() { return 0; } int go(int n) { return pick(n) * 10 + tag(); } }\n";
		for (int j = 1; j <= count; ++j) { result += derived(j); }
		result += "array<var> pool = [];\n";
		for (int j = 1; j <= count; ++j) { result += "pool.push(make_shared<K" + std::to_string(j) + ">());\n"; }
		result += "function round_method(int reps) -> int { int s = 0; for (int r = 0; r < reps; ++r) { for (int i = 0; i < pool.size(); ++i) { var o = pool[i]; s += o.pick(i) * 3 + o.tag(); } } return s; }\n"
		          "function round_sibling(int reps) -> int { int s = 0; for (int r = 0; r < reps; ++r) { for (int i = 0; i < pool.size(); ++i) { var o = pool[i]; s += o.go(i); } } return s; }\n"
		          "function rounds() -> string { return to_string(round_method(3)) + \",\" + to_string(round_sibling(3)); }\n";
		return result;
	}

	void forge_tests() override {
		test("sites_past_four_classes", [this]() {
			for (const int count : { 5, 8, 12 }) {
				const std::string label = std::to_string(count) + " classes";
				all({ classes(count) + "rounds();", "rounds();" }, expected_rounds(count), label);
			}
		});

		test("past_the_cap_held_rows_keep_answering", [this]() {
			all({ classes(140) + "rounds();", "rounds();" }, expected_rounds(140), "140 classes");
		});

		test("a_method_redefined_on_one_class_between_rounds", [this]() {
			all({ classes(8) + "rounds();",
				"class K3 : Base { int pick(int n) override { return n * 7; } int tag() override { return 33; } }\nrounds();",
				"class K7 : Base { int pick(int n) override { return n * 5; } int tag() override { return 77; } }\nrounds();", "rounds();" },
				"2196,7068|2313,7248|2298,6708|2298,6708|", "redefinition");
		});

		test("a_method_redefined_at_a_site_holding_forty_classes", [this]() {
			// past sixteen held classes the overflow rows are found through their key index, which a re-armed class's dropped row rebuilds
			all({ classes(40) + "rounds();",
				"class K30 : Base { int pick(int n) override { return n * 3; } int tag() override { return 300; } }\nrounds();",
				"class K2 : Base { int pick(int n) override { return n * 2; } int tag() override { return 200; } }\nrounds();", "rounds();" },
				"208740,690060|201972,665610|202539,666114|202539,666114|", "redefinition at forty classes");
		});

		test("a_field_that_shadows_the_method_on_one_class", [this]() {
			// a redefinition gives K6 a field named like the method: the call reads the field on that class only
			all({ classes(8) + "rounds();",
				"class K6 : Base { var tag = []() { return 600; }; int pick(int n) override { return n + 36; } }\npool[5] = make_shared<K6>();\nrounds();", "rounds();" },
				"2196,7068|3978,8850|3978,8850|", "shadowing field");
		});

		test("an_override_appearing_after_the_site_overflowed", [this]() {
			all({ classes(8) + "class K9 : Base { }\npool.push(make_shared<K9>());\nrounds();",
				"class K9 : Base { int tag() override { return 99; } }\nrounds();",
				"class K10 : K2 { int pick(int n) override { return n - 1; } }\npool.push(make_shared<K10>());\nrounds();", "rounds();" },
				"2268,7308|2565,7605|2643,7851|2643,7851|", "a later override");
		});

		test("a_private_method_and_a_host_method_of_the_same_name", [this]() {
			all({ classes(8) + "0;", "class K4 : Base {\nprivate:\n\tint tag() override { return 4; }\npublic:\n\tint pick(int n) override { return n + 16; }\n}\n"
				"pool[3] = make_shared<K4>();\npool.push(OverflowHostProbe());\n"
				"function guarded(int reps) -> string { string out = \"\"; for (int r = 0; r < reps; ++r) { for (int i = 0; i < pool.size(); ++i) { var o = pool[i]; try { out += to_string(o.pick(i) + o.tag()) + \" \"; } catch (e) { out += \"[\" + e + \"] \"; } } } return out; }\n"
				"guarded(2);", "guarded(1);" },
				"0|2 7 14 [Cannot access private member 'tag' of class 'K4'] 34 47 62 79 8007 2 7 14 [Cannot access private member 'tag' of class 'K4'] 34 47 62 79 8007 |2 7 14 [Cannot access private member 'tag' of class 'K4'] 34 47 62 79 8007 |", "private and host methods");
		});

		test("a_class_reloaded_many_times_through_an_overflowed_site", [this]() {
			// an overflowed site sees K5 redefined 80 times and answers each version; after the backend retires unreachable code, no old
			// version's body is held by anything but the chunk cache: no row keeps a dead version's method value (the engine keeps the old
			// declarations, so their bodies stay cached either way)
			for (const which w : { which::vm, which::vm_reference }) {
				auto e = make_for(w);
				e->execute(classes(9) + "rounds();");
				std::vector<std::weak_ptr<void>> old;
				std::string last;
				for (int step = 0; step < 80; ++step) {
					const auto cd = detail::engine_access::get_class_definition(*e, "K5");
					for (const auto& [name, overloads] : cd->script_method_overloads()) {
						const script_value method = cd->get_method(name, false);
						const auto* dispatch = method.is_function() ? method.as_function().target<script_method_dispatch>() : nullptr;
						if (dispatch && dispatch->body_cache) { old.push_back(dispatch->body_cache); }
					}
					const std::string s = std::to_string(step);
					last = e->execute("class K5 : Base { int pick(int n) override { return n + " + s + "; } int tag() override { return " + s + "; } }\nrounds();").to_string();
				}
				for (int i = 0; i < 200; ++i) { e->execute("int unrelated_" + std::to_string(i) + " = " + std::to_string(i) + ";"); }
				size_t alive = 0;
				size_t held = 0;
				for (const auto& body : old) { if (!body.expired()) { ++alive; } if (body.use_count() > 1) { ++held; } }
				const std::string label = w == which::vm ? " (vm)" : " (vm-reference)";
				check_eq(std::string("3732,11607"), last, "the last round" + label);
				check_true(old.size() >= 150, "the old versions' bodies were compiled" + label + ": " + std::to_string(old.size()));
				check_eq((size_t)0, held, "old bodies held beyond the chunk cache after 80 reloads" + label + " (" + std::to_string(alive) + " of " + std::to_string(old.size()) + " cached)");
			}
		});
	}

	static std::string expected_rounds(int count) {
		long long method = 0, sibling = 0;
		for (int r = 0; r < 3; ++r) {
			for (int i = 0; i < count; ++i) {
				const long long j = i + 1;
				method += (i + j * j) * 3 + j;
				sibling += (i + j * j) * 10 + j;
			}
		}
		const std::string one = std::to_string(method) + "," + std::to_string(sibling);
		return one + "|" + one + "|";
	}
};

}

using method_site_overflow_tests = jai::foundry::tests::method_site_overflow_tests;
FOUNDRY_REGISTER(method_site_overflow_tests)
