// A utf8_string is a value as a string is (its node shared on copy, unshared on the first write): a parallel region takes it
// wherever it takes a string, as an element, a field of a flat value class, a capture and inside containers of them.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_utf8_tests : public suite {
public:
	parallel_utf8_tests() : suite("Parallel utf8_string") {}

	enum class which { interp, vm, vm_reference };

	static std::string run_on(which w, const std::string& script, size_t workers) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(w == which::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (workers) { e->parallel_thread_count(workers); }
		try { return e->execute(script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string serial_form(std::string text) {
		for (size_t at = text.find("parallel_for"); at != std::string::npos; at = text.find("parallel_for", at)) { text.replace(at, 12, "for"); }
		return text;
	}

	void everywhere(const std::string& script, const std::string& expected, const std::string& what) {
		for (const size_t workers : { size_t{1}, size_t{8} }) {
			const std::string tag = what + " (" + std::to_string(workers) + (workers == 1 ? " worker)" : " workers)");
			check_eq(expected, run_on(which::interp, script, workers), tag + ": interpreter");
			check_eq(expected, run_on(which::vm, script, workers), tag + ": vm");
			check_eq(expected, run_on(which::vm_reference, script, workers), tag + ": vm-reference");
		}
	}

	void matches_serial(const std::string& script, const std::string& what, const std::string& serial = {}) {
		const std::string expected = run_on(which::interp, serial.empty() ? serial_form(script) : serial, 0);
		check_true(expected.rfind("throw:", 0) != 0, what + ": the serial loop runs (" + expected + ")");
		everywhere(script, expected, what);
	}

	void forge_tests() override {
		test("an_element_is_a_utf8_string", [this]() {
			// every element starts as the one node a literal made: the barrier parts them before the lanes write
			matches_serial(R"JAI(
utf8_string shared = "Zoë";
array<utf8_string> us; for (int i = 0; i < 200; ++i) { us.push(i % 3 == 0 ? shared : ("ë" + to_string(i)).to_utf8()); }
parallel_for (auto& u : us) { u = u + "🙂"; u[0] = "É"; u += to_string(u.size()); }
us[0] + " " + us[1] + " " + us[199] + " " + shared + " " + to_string(us[3].byte_size()))JAI", "a range of utf8_string");
			matches_serial(R"JAI(
array<array<utf8_string>> rows; for (int i = 0; i < 64; ++i) { rows.push([("ä" + to_string(i)).to_utf8(), "ö".to_utf8()]); }
array<map<string, utf8_string>> tags; for (int i = 0; i < 64; ++i) { tags.push({"k": ("ü" + to_string(i)).to_utf8()}); }
parallel_for (auto& r : rows) { auto copy = r; r[1] = copy[0] + copy[1]; r[0] = r[0].substr(1, 1); }
parallel_for (auto& t : tags) { t["k"] = t["k"].substr(1) + t["k"].substr(0, 1); }
rows[5][0] + rows[5][1] + " " + tags[12]["k"] + " " + to_string(tags[12]["k"].size()))JAI", "a utf8_string in an element's containers");
		});

		test("a_field_holds_a_utf8_string", [this]() {
			matches_serial(R"JAI(
class Tag { utf8_string name = "Zoë"; array<utf8_string> parts; int n = 0; }
array<Tag> ts; for (int i = 0; i < 128; ++i) { Tag t; t.parts = ["ä".to_utf8(), ("ö" + to_string(i)).to_utf8()]; ts.push(t); }
parallel_for (auto& t : ts) { t.n = t.name.size() + t.parts[1].size(); t.name = t.name + t.parts[1]; t.name[1] = "Ø"; }
ts[0].name + " " + ts[127].name + " " + to_string(ts[127].n))JAI", "a flat value class with utf8_string fields");
			// a class over utf8_string fields is a captured object, a zipped array and the transform's and reduce's input
			const std::string decls = R"JAI(
class Tag { utf8_string name = "Zoë"; int n = 0; }
array<Tag> ts; array<int> outs; for (int i = 0; i < 128; ++i) { Tag t; t.name = ("ë" + to_string(i)).to_utf8(); ts.push(t); outs.push(0); }
Tag LABEL; LABEL.name = "Ünïcödé".to_utf8();
int width(Tag t) { t.name = t.name + "!"; return t.name.size(); }
int add(int acc, Tag t) { return acc + t.name.size(); }
int plus(int a, int b) { return a + b; }
)JAI";
			matches_serial(decls + R"JAI(
parallel_for (auto& o, auto& t : outs, ts) { o = t.name.size() + LABEL.name.size(); }
to_string(outs[0]) + " " + to_string(outs[127]))JAI", "a zip and a captured object",
			               decls + "for (int k = 0; k < 128; ++k) { outs[k] = ts[k].name.size() + LABEL.name.size(); } to_string(outs[0]) + \" \" + to_string(outs[127]);");
			const std::string widths = run_on(which::interp, decls + "int sum = 0; for (auto& t : ts) { sum += width(t); } sum;", 0);
			everywhere(decls + "int sum = 0; for (int w : parallel_transform(ts, width)) { sum += w; } sum;", widths, "the transform");
			const std::string sizes = run_on(which::interp, decls + "int sum = 0; for (auto& t : ts) { sum = add(sum, t); } sum;", 0);
			everywhere(decls + "parallel_reduce(ts, 0, add, plus);", sizes, "the reduce");
		});

		test("a_body_reads_a_captured_utf8_string", [this]() {
			matches_serial(R"JAI(
utf8_string greeting = "Grüße 🙂";
array<utf8_string> names = ["Zoë".to_utf8(), "Ånne".to_utf8()];
map<string, utf8_string> by_key = {"a": "café".to_utf8()};
array<utf8_string> outs; for (int i = 0; i < 128; ++i) { outs.push("".to_utf8()); }
parallel_for (int i = 0; i < 128; ++i) {
	utf8_string mine = greeting;
	mine += names[i % 2];
	outs[i] = mine.substr(i % 4, 3) + greeting[5] + by_key["a"].substr(3) + to_string(greeting.find("ß"));
}
outs[0] + " " + outs[3] + " " + outs[127] + " " + greeting)JAI", "captured utf8_string values");
		});
	}
};

}

using parallel_utf8_tests = jai::foundry::tests::parallel_utf8_tests;
FOUNDRY_REGISTER(parallel_utf8_tests)
