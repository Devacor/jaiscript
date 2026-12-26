// An engine keeps the boxes of the string values it frees and builds the next string value in one of them
// (script_value::acquire_string_box). Each case recycles boxes and holds the strings to what a fresh box gives, and the pool to the
// holder pools' rules: a box a host drops on another thread, strings that outlive their engine, a parallel region's strings. The
// memory cap counts a string's bytes, never its box, so it raises at the same concatenation.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <algorithm>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class string_box_pool_tests : public suite {
public:
	string_box_pool_tests() : suite("String Box Pool") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w, size_t workers = 0) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		return e;
	}

	static std::string text(which w, const std::string& script, size_t workers = 0) {
		auto e = make_for(w, workers);
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& what, size_t workers = 0) {
		const std::string oracle = text(which::interp, script, workers);
		check_eq(expected, oracle, what + ": the interpreter's text");
		check_eq(oracle, text(which::vm, script, workers), what + ": vm");
		check_eq(oracle, text(which::vm_reference, script, workers), what + ": vm-reference");
	}

	static bool pooled(script_value value) {
		script_value held = value.deref();
		return held.is_string() && script_value::string_box_pooled(held.unchecked_get_string_storage());
	}

	static constexpr const char* k_long = "a string longer than the small buffer, so its bytes live on the heap";

	void forge_tests() override {
		test("a_string_the_engine_makes_takes_a_pooled_box", [this]() {
			for (which w : { which::interp, which::vm, which::vm_reference }) {
				auto e = make_for(w);
				const std::string tag = w == which::interp ? "interpreter" : w == which::vm ? "vm" : "vm-reference";
				check_true(pooled(script_value("made by the host", e.get())), tag + ": a host's string made with the engine");
				check_true(pooled(script_value(std::string(k_long), e.get())), tag + ": a host's string moved in");
				check_true(pooled(e->execute("string a = \"left\"; string b = a + \" right \" + to_string(42); b;")), tag + ": a concatenation's result");
				check_true(pooled(e->execute("string c = \"abc\"; string d = c; d += \"!\"; d;")), tag + ": a copy written through");
				check_true(pooled(e->execute("\"a,b,c\".split(\",\")[1];")), tag + ": a split's piece");
				check_true(!pooled(script_value("made with no engine", nullptr)), tag + ": a string made with no engine takes a plain block");
			}
		});

		test("a_reused_box_holds_a_fresh_string", [this]() {
			all(R"JAI(
function churn() -> string {
	int sum = 0;
	array<string> kept = [];
	string acc = "";
	for (int i = 0; i < 3000; ++i) {
		string a = "v" + to_string(i);
		string b = a + " and a tail long enough to leave the small buffer behind " + to_string(i * 7);
		string c = b;
		c += "!";
		if (i % 211 == 0) { kept.push(c); }
		if (i % 500 == 0) { acc = acc + a; }
		sum += a.size() + b.size() + c.size();
	}
	string joined = kept.join("|");
	return to_string(sum) + " " + to_string(kept.size()) + " " + to_string(joined.size()) + " " + acc + " " + kept[14];
}
churn()
)JAI", "413492 15 1017 v0v500v1000v1500v2000v2500 v2954 and a tail long enough to leave the small buffer behind 20678!", "reuse");
		});

		test("a_string_a_host_drops_on_another_thread_stays_off_the_free_list", [this]() {
			for (which w : { which::interp, which::vm }) {
				auto e = make_for(w);
				const std::string tag = w == which::interp ? "interpreter" : "vm";
				std::vector<script_value> handed;
				for (int i = 0; i < 4000; ++i) { handed.push_back(script_value(std::string(k_long) + std::to_string(i), e.get())); }
				std::atomic<bool> go{false};
				std::thread host([&]() { while (!go.load()) {} handed.clear(); });   // releases racing the engine's own mints
				go = true;
				size_t bytes = 0;
				for (int i = 0; i < 20000; ++i) {
					script_value mine(std::to_string(i), e.get());
					bytes += mine.as_string().size();
				}
				host.join();
				check_eq(size_t(88890), bytes, tag + ": the engine's strings read whole while the host released its own");
				check_eq(std::string("v7 and v8"), e->execute("\"v\" + to_string(7) + \" and v\" + to_string(8);").to_string(), tag + ": the engine runs on");
			}
		});

		test("strings_that_outlive_their_engine_free_their_boxes", [this]() {
			for (which w : { which::interp, which::vm }) {
				std::vector<script_value> kept;
				{
					auto e = make_for(w);
					e->execute("for (int i = 0; i < 300; ++i) { string s = \"parked \" + to_string(i); }");   // boxes parked in the pool at teardown
					for (int i = 0; i < 64; ++i) { kept.push_back(e->execute("\"kept \" + to_string(" + std::to_string(i) + ");")); }
				}
				const size_t half = kept.size() / 2;
				std::vector<script_value> elsewhere(kept.begin() + static_cast<std::ptrdiff_t>(half), kept.end());
				kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(half), kept.end());
				std::thread other([&elsewhere]() { elsewhere.clear(); });
				other.join();
				kept.clear();
				check_true(kept.empty() && elsewhere.empty(), std::string(w == which::vm ? "vm" : "interpreter") + ": the last strings freed their boxes after the engine");
			}
		});

		test("a_parallel_regions_strings_take_plain_boxes", [this]() {
			for (size_t workers : { size_t(1), size_t(4) }) {
				all(R"JAI(
function label(int i) -> string { string s = "row " + to_string(i); return s + " of a region, long enough to leave the small buffer"; }
array<int> xs = [];
for (int i = 0; i < 64; ++i) { xs.push(i); }
int total = 0;
string last = "";
for (int round = 0; round < 3; ++round) {
	var made = parallel_transform(xs, label);
	for (auto& s : made) { total += s.size(); }
	last = made[63];
	for (int i = 0; i < 200; ++i) { string t = "between " + to_string(i); total += t.size(); }
}
to_string(total) + " " + last
)JAI", "17184 row 63 of a region, long enough to leave the small buffer", "a region's strings (" + std::to_string(workers) + " workers)", workers);
			}
		});

		test("more_freed_boxes_than_the_pool_keeps_go_back_to_the_heap", [this]() {
			all(R"JAI(
function run() -> string {
	int sum = 0;
	for (int round = 0; round < 3; ++round) {
		{
			array<string> held = [];
			for (int i = 0; i < 3000; ++i) { held.push("held " + to_string(i)); }
			for (auto& h : held) { sum += h.size(); }
		}
		for (int i = 0; i < 1500; ++i) { string s = "after " + to_string(i); sum += s.size(); }
	}
	return to_string(sum);
}
run()
)JAI", "119340", "three thousand freed at once");
		});

		test("a_memory_cap_raises_where_the_concatenations_reach_it", [this]() {
			// a sum's result, a string appended to in place, a copy written through, pushed in a loop: every backend meets the cap with its
			// text, within a factor of two of the others (the interpreter holds an intermediate where the vm builds in place)
			const char* bodies[] = {
				R"JAI(string s = "a piece with a tail past the small buffer " + to_string(i); kept.push(s);)JAI",
				R"JAI(string s = to_string(i); s += " appended, with a tail past the small buffer"; kept.push(s);)JAI",
				R"JAI(string s = "abcdefghijklmnopqrstuvwxyz0123456789"; string t = s; t += "!"; kept.push(t);)JAI",
			};
			for (const char* body : bodies) {
				int64_t made[3] = {};
				int at = 0;
				for (which w : { which::interp, which::vm, which::vm_reference }) {
					auto e = make_for(w);
					e->execute(std::string(R"JAI(array<string> kept = [];
int made = 0;
function fill() -> string { try { for (int i = 0; i < 100000; ++i) { )JAI") + body + R"JAI( made = i + 1; } return "full"; } catch (e) { return "" + e; } }
0;)JAI");
					e->memory_cap(300000);
					std::string out = e->execute("fill();").to_string();
					e->memory_cap(0);
					made[at++] = e->execute("made;").as_int();
					check_eq(std::string("Script memory cap exceeded (300000 bytes) - raise engine::memory_cap or break up the work"), out,
						std::string(w == which::interp ? "interpreter: " : w == which::vm ? "vm: " : "vm-reference: ") + body);
				}
				const int64_t least = std::min({ made[0], made[1], made[2] }), most = std::max({ made[0], made[1], made[2] });
				check_true(least > 0 && most <= 2 * least + least / 32 + 2, std::string("the backends stop within a factor of two: ") + body + " -> " +
					std::to_string(made[0]) + " / " + std::to_string(made[1]) + " / " + std::to_string(made[2]));
			}
		});
	}
};

}

using string_box_pool_tests = jai::foundry::tests::string_box_pool_tests;
FOUNDRY_REGISTER(string_box_pool_tests)
