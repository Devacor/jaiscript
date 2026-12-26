// A builtin call on a string, an array, a map or an open receiver whose body the dispatcher runs in line (size, empty, find, contains,
// starts_with, ends_with, substr, at, to_float, pop, a map's has and get) gives what the registry's builtin gives, in a loop the call
// keeps general. Every case holds the interpreter, the vm and the vm-reference backend to one stated text.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class builtin_inline_row_tests : public suite {
public:
	builtin_inline_row_tests() : suite("Builtin Inline Rows") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void forge_tests() override {
		test("every_inline_row", [this]() {
			const std::string script = R"JAI(class Sink { int n = 0; void touch() { n++; } }
function main() -> string {
	Sink s;
	array<int> z;
	string text = "hello, world";
	string num = "2.5";
	string bad = "x2";
	array<int> stack = [1, 2, 3];
	map<string, int> m = {"a": 1};
	var open = "abc";
	string out = "";
	for (int i = 0; i < 2; ++i) {
		s.touch();
		z.push(i);
		z.pop();
		out += to_string(text.find("o")) + to_string(text.find("o", 5)) + to_string(text.contains("world")) + to_string(text.starts_with("hell"));
		out += to_string(text.ends_with("ld")) + text.substr(7) + text.substr(0, 4) + to_string(text.at(-1)) + to_string(text.size()) + to_string(text.empty());
		out += to_string(num.to_float()) + to_string(bad.to_float(9.5)) + to_string(stack.pop()) + to_string(stack.size()) + to_string(m.contains("a")) + to_string(m.get("b", 7));
		out += to_string(open.size()) + to_string(open.contains("b")) + "|";
	}
	return out;
}
main();)JAI";
			const std::string oracle = run(which::interp, script);
			check_eq(std::string("48truetruetrueworldhelld12false2.59.532true73true|48truetruetrueworldhelld12false2.59.521true73true|"), oracle, "expected");
			check_eq(oracle, run(which::vm, script), "vm");
			check_eq(oracle, run(which::vm_reference, script), "vm-reference");
		});
	}
};

}

using builtin_inline_row_tests = jai::foundry::tests::builtin_inline_row_tests;
FOUNDRY_REGISTER(builtin_inline_row_tests)
