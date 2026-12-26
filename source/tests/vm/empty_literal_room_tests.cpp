// An empty array literal holds no buffer until its first element, which reserves script_array::k_first_room through the one growth
// rule every push takes (script_array::append_to): the builtin push, the append rows and the fused push; a full buffer takes twice
// its room, and a push of the buffer's own element reads it before the buffer moves. A non-empty literal keeps the
// room it always had. Every script holds the interpreter, the vm and the vm-reference backend to one text; the vm's arrays are asked
// for their capacity.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class empty_literal_room_tests : public suite {
public:
	empty_literal_room_tests() : suite("Empty Literal Room") {}

	enum class which { interp, vm, vm_reference };

	static std::shared_ptr<engine> make_for(which w) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		return e;
	}

	static std::string text(which w, const std::string& script) {
		auto e = make_for(w);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	// the capacity of the array each call returns, as the vm built it (a returned local moves out with its node)
	static std::string capacity_of(const std::string& script, const std::string& call) {
		auto e = make_for(which::vm);
		try {
			e->execute(script);
			return std::to_string(e->execute(call).deref().unchecked_array_node()->capacity());
		} catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void forge_tests() override {
		test("an_empty_literal_allocates_at_its_first_element", [this]() {
			// untyped and typed empty literals left empty, then pushed once by the builtin, the append rows and the fused push; a
			// one-element literal keeps its room
			static const std::string script = R"JAI(class C { int v = 1; }
var u() { var a = []; return a; }
array<int> t() { array<int> a = []; return a; }
array<shared_ptr<C>> h() { array<shared_ptr<C>> a = []; return a; }
var pu(int i) { var a = []; a.push(i); return a; }
array<int> pt(int i) { array<int> a = []; a.push(i); return a; }
array<shared_ptr<C>> ph() { shared_ptr<C> c = make_shared<C>(); array<shared_ptr<C>> a = []; a.push(c); return a; }
array<string> ps() { array<string> a = []; a.push("s"); return a; }
array<int> one(int i) { array<int> a = [i]; return a; }
string all() { return to_string(u()) + to_string(t()) + to_string(h()) + to_string(pu(3)) + to_string(pt(4)) + to_string(ph().size()) + to_string(ps()) + to_string(one(5)); }
)JAI";
			const char* calls[] = { "u();", "t();", "h();", "pu(3);", "pt(4);", "ph();", "ps();", "one(5);" };
			std::string got;
			for (const char* call : calls) { got += capacity_of(script, call) + " "; }
			check_eq(std::string("0 0 0 8 8 8 8 8 "), got, "empty literals hold nothing; a first push takes the first room");
			const std::string oracle = text(which::interp, script + "all();");
			check_eq(std::string("[][][][3][4]1[\"s\"][5]"), oracle, "the interpreter's text");
			check_eq(oracle, text(which::vm, script + "all();"), "vm");
			check_eq(oracle, text(which::vm_reference, script + "all();"), "vm-reference");
		});

		test("a_full_buffer_doubles", [this]() {
			// the builtin push in a plain loop and the block's push row, over an int, a string, a handle and an untyped buffer; a literal
			// longer than the first room doubles from its own size
			static const std::string script = R"JAI(class C { int v = 1; }
array<int> gi(int n) { array<int> a = []; for (int i = 0; i < n; ++i) { a.push(i); } return a; }
array<string> gs(int n) { array<string> a = []; for (int i = 0; i < n; ++i) { a.push("s"); } return a; }
array<shared_ptr<C>> gh(int n) { shared_ptr<C> c = make_shared<C>(); array<shared_ptr<C>> a = []; for (int i = 0; i < n; ++i) { a.push(c); } return a; }
var gu(int n) { var a = []; for (int i = 0; i < n; ++i) { a.push(i); } return a; }
array<int> lit() { array<int> a = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9]; a.push(10); return a; }
string all() { return to_string(gi(40).size()) + to_string(gs(40).size()) + to_string(gh(40).size()) + to_string(gu(40).size()) + to_string(lit()); }
)JAI";
			const char* calls[] = { "gi(8);", "gi(9);", "gi(17);", "gi(33);", "gs(9);", "gs(33);", "gh(9);", "gh(33);", "gu(9);", "gu(33);", "lit();" };
			std::string got;
			for (const char* call : calls) { got += capacity_of(script, call) + " "; }
			check_eq(std::string("8 16 32 64 16 64 16 64 16 64 20 "), got, "a full buffer takes twice its room");
			const std::string oracle = text(which::interp, script + "all();");
			check_eq(std::string("40404040[0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10]"), oracle, "the interpreter's text");
			check_eq(oracle, text(which::vm, script + "all();"), "vm");
			check_eq(oracle, text(which::vm_reference, script + "all();"), "vm-reference");
		});

		test("a_push_of_the_buffers_own_element_reads_it_before_the_buffer_moves", [this]() {
			// every push here names an element of the array it grows, across three doublings: the element is read where it still is
			static const std::string script = R"JAI(class C { int v = 7; }
string own_strings() {
	array<string> a = ["a string longer than the small buffer, so its bytes live on the heap"];
	for (int i = 0; i < 70; ++i) { a.push(a[0]); }
	int n = 0;
	for (auto& s : a) { if (s == a[0]) { n += 1; } }
	return to_string(a.size()) + ":" + to_string(n) + ":" + to_string(a[70].size());
}
string own_ints() { array<int> a = [41]; for (int i = 0; i < 70; ++i) { a.push(a[i] + 1); } return to_string(a[70]); }
string own_handles() {
	array<shared_ptr<C>> a = [make_shared<C>()];
	for (int i = 0; i < 70; ++i) { a.push(a[0]); }
	int n = 0;
	for (auto& h : a) { n += h.v; }
	return to_string(n);
}
string own_untyped() { var a = ["an untyped element, also longer than the small buffer holds"]; for (int i = 0; i < 70; ++i) { a.push(a[i]); } return to_string(a[70].size()); }
string all() { return own_strings() + " " + own_ints() + " " + own_handles() + " " + own_untyped(); }
all();
)JAI";
			const std::string oracle = text(which::interp, script);
			check_eq(std::string("71:71:68 111 497 59"), oracle, "the interpreter's text");
			check_eq(oracle, text(which::vm, script), "vm");
			check_eq(oracle, text(which::vm_reference, script), "vm-reference");
		});
	}
};

}

using empty_literal_room_tests = jai::foundry::tests::empty_literal_room_tests;
FOUNDRY_REGISTER(empty_literal_room_tests)
