#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace jai::foundry::tests {

// One operation at one index over the same contents answers the same wherever the container is: a local, a parameter, a field, a static, a namespace's, an
// element, an entry, a getter's, a capture. Each place holds its answer against the local's, called three times with its loops looked at early, so a row needs no expected
// text and a defect both backends share still shows.
class container_place_tests : public suite {
public:
	container_place_tests() : suite("Container Places") {}

	void forge_tests() override {
		test("an_array_of_ints_answers_alike_everywhere", [this]() { alike(k_int, false); });
		test("an_array_of_texts_answers_alike_everywhere", [this]() { alike(k_text, false); });
		test("an_array_of_objects_answers_alike_everywhere", [this]() { alike(k_object, false); });
		test("a_map_of_ints_answers_alike_everywhere", [this]() { alike(k_int, true); });
		test("a_map_of_texts_answers_alike_everywhere", [this]() { alike(k_text, true); });
		test("a_map_of_objects_answers_alike_everywhere", [this]() { alike(k_object, true); });
		// An element of what a call returned by value goes with the statement: a T& that would write it is refused at load where the declarations tell so,
		// and each time it is to bind where a var receiver hides the call. Nothing is written
		test("a_reference_into_a_fresh_result_raises", [this]() {
			const std::string given = R"(
				class Hold { array<int> c = [1, 2]; array<int> get() { return c; } array<array<int>> all() { return [c, c]; } }
				class Outer { Hold in; Hold held() { return in; } }
				void exchange(int& a, int& b) { int t = a; a = b; b = t; }
				void fill(array<int>& x) { x[0] = 70; }
				string tried(function<void()> f) { string s = ""; for (int i = 0; i < 6; ++i) { string now = "bound"; try { f(); } catch (e) { now = e; } if (i > 0 && now != s) { return "another: " + now; } s = now; } return s; }
				Hold hold; Outer outer;
			)";
			struct row { const char *use, *at_load, *at_run; };
			for (const row& r : std::vector<row>{
			         {"exchange(w.get()[0], w.get()[1]);", "'exchange' writes through parameter 'a' (line 4); pass a variable", "Cannot pass non-lvalue to reference parameter 'a' of 'exchange'"},
			         {"auto& x = w.get()[0]; x = 9;", "cannot take reference of non-lvalue expression", "Cannot take reference of non-lvalue expression"},
			         {"int& x = w.get()[0]; x = 9;", "cannot take reference of non-lvalue expression", "Cannot take reference of non-lvalue expression"},
			         {"fill(w.get());", "'fill' writes through parameter 'x' (line 5); pass a variable", "Cannot pass non-lvalue to reference parameter 'x' of 'fill'"},
			         {"fill(w.all()[1]);", "'fill' writes through parameter 'x' (line 5); pass a variable", "Cannot pass non-lvalue to reference parameter 'x' of 'fill'"},
			         {"fill(o.held().c);", "'fill' writes through parameter 'x' (line 5); pass a variable", "Cannot pass non-lvalue to reference parameter 'x' of 'fill'"}}) {
				const auto answer = [&](const std::string& receivers) {
					auto e = make_engine();
					detail::engine_access::register_loops(*e, detail::engine_access::loops::watched);
					try {
						return e->execute(given + receivers + " string said = tried([]() { " + r.use + " }); `${said}|${hold.c} ${outer.in.c}`;").as_string();
					} catch (const std::exception& refused) { return std::string("load: ") + refused.what(); }
				};
				const std::string loaded = answer("Hold w = hold; Outer o = outer;"), ran = answer("var& w = hold; var& o = outer;");
				check_true(loaded.starts_with("load: ") && loaded.find(r.at_load) != std::string::npos, std::string(r.use) + " -> " + loaded);
				check_true(ran.starts_with(r.at_run) && ran.ends_with("|[1, 2] [1, 2]"), std::string(r.use) + " -> " + ran);
			}
		});
	}

private:
	struct element { const char *type, *values[5], *value, *added; };
	static constexpr element k_int {"int", {"1", "2", "3", "4", "5"}, "70", "+= 3"};
	static constexpr element k_text {"string", {"\"a\"", "\"a text past sixteen bytes\"", "\"c\"", "\"another text past sixteen\"", "\"e\""}, "\"new\"", "+= \"+\""};
	static constexpr element k_object {"Q", {"Q(1)", "Q(2)", "Q(3)", "Q(4)", "Q(5)"}, "Q(70)", ".a += i"};

	// X the container; $T its element's type, $C its own, $I its contents, $V another value, $O five others, # the row's number
	struct operation { const char *name, *text; bool writes; };
	static constexpr operation k_operations[] = {
		{"T x = E", "for (int i = 0; i < 4; ++i) { $T x = X[i]; out += `${x} `; }", false},
		{"x = E", "$T x = $V; for (int i = 0; i < 4; ++i) { x = X[i]; out += `${x} `; }", false},
		{"o[i] = E", "array<$T> o = $O; for (int i = 0; i < 4; ++i) { o[i] = X[i]; } out += `${o}`;", false},
		{"E = o[i]", "array<$T> o = $O; for (int i = 0; i < 4; ++i) { X[i] = o[i]; }", true},
		{"E = E2", "for (int i = 0; i < 4; ++i) { X[i] = X[i + 1]; }", true},
		{"E += v", "for (int i = 0; i < 4; ++i) { X[i] $A; }", true},
		{"swap by T&", "for (int i = 0; i < 4; ++i) { exchange(X[i], X[i + 1]); }", true},
		{"for auto& x : X, x = v", "for (int i = 0; i < 4; ++i) { for ($E : X) { x = $V; } }", true},
	};

	// where a row stands: the program's scope, a method of Hold, a static one, a method of its derived class, namespace N, namespace N::M
	enum class scope { program, method, static_method, derived, space, inner };
	struct place { const char* name; scope at; std::string text; bool reads_only = false; };   // @X@: the operation over X

	static std::string body(const std::string& before, const std::string& where, const std::string& shown) {
		return "string r#() { string out = \"\"; " + before + " @" + where + "@ return out + show(" + shown + "); }";
	}
	static std::string taken(const std::string& parameter, const std::string& given, const std::string& where, const std::string& shown) {
		return "string q#(" + parameter + ") { string out = \"\"; @" + where + "@ return out; } string r#() { " + given + " string s = q#(a); return s + show(" + shown + "); }";
	}

	static std::vector<place> places() {
		using enum scope;
		const std::string own = "$C c = $I;", two = "array<$C> cs = [$I, $I];", hold = "Hold w;", outer = "Outer w;";
		return {
			{"local", program, body(own, "c", "c")},
			{"by value", program, "string q#($C c) { string out = \"\"; @c@ return out + show(c); } string r#() { $C a = $I; return q#(a); }"},
			{"const&", program, taken("const $C& c", "$C a = $I;", "c", "a"), true},
			{"T&", program, taken("$C& c", "$C a = $I;", "c", "a")},
			{"auto& local", program, body("$C b = $I; auto& c = b;", "c", "b")},
			{"T& local", program, body("$C b = $I; $C& c = b;", "c", "b")},
			{"const& local", program, body("$C b = $I; const $C& c = b;", "c", "b"), true},
			{"auto& of a static", program, body("auto& c = Hold::sc;", "c", "Hold::sc")},
			{"auto& of a field", program, body("Hold w; auto& c = w.c;", "c", "w.c")},
			{"var parameter", program, "string q#(var c) { string out = \"\"; @c@ return out + show(c); } string r#() { var a = $I; return q#(a); }"},
			{"var& parameter", program, taken("var& c", "var a = $I;", "c", "a")},
			{"var local", program, body("var c = $I;", "c", "c")},
			{"var nested", program, body("var u = {\"c\": $I};", "u[\"c\"]", "u[\"c\"]")},
			{"var global", program, body("", "gv", "gv")},
			{"var field", program, body(hold, "w.vc", "w.vc")},
			{"field of a local", program, body(hold, "w.c", "w.c")},
			{"field of a T&", program, taken("Hold& w", "Hold a;", "w.c", "a.c")},
			{"field of a const&", program, taken("const Hold& w", "Hold a;", "w.c", "a.c"), true},
			{"field of a handle", program, body("auto w = make_shared<Hold>();", "w.c", "w.c")},
			{"field of a handle parameter", program, taken("const shared_ptr<Hold>& w", "auto a = make_shared<Hold>();", "w.c", "a.c")},
			{"field of an element", program, body("array<Hold> ws = [Hold(), Hold()];", "ws[1].c", "ws[1].c")},
			{"field of element i", program, body("array<Hold> ws = [Hold(), Hold()];", "ws[1 - i / 9].c", "ws[1].c")},
			{"field of a handle element", program, body("array<shared_ptr<Hold>> ws = [make_shared<Hold>(), make_shared<Hold>()];", "ws[1].c", "ws[1].c")},
			{"field of an entry", program, body("map<string, Hold> ws = {{\"a\", Hold()}};", "ws[\"a\"].c", "ws[\"a\"].c")},
			{"field of a field", program, body(outer, "w.in.c", "w.in.c")},
			{"field of a handle field", program, body(outer, "w.h.c", "w.h.c")},
			{"inherited field", program, body("HoldD w;", "w.c", "w.c")},
			{"field of a global", program, body("", "gw.c", "gw.c")},
			{"field of a global handle", program, body("", "gh.c", "gh.c")},
			{"field of a static", program, body("", "Outer::sh.c", "Outer::sh.c")},
			{"C::", program, body("", "Hold::sc", "Hold::sc")},
			{"D::", program, body("", "HoldD::sc", "Hold::sc")},
			{"N::", program, body("", "N::c", "N::c")},
			{"N::M::", program, body("", "N::M::c", "N::M::c")},
			{"N::S::", program, body("", "N::S::sc", "N::S::sc")},
			{"global", program, body("", "gc", "gc")},
			{"::global", program, body("", "::gc", "::gc")},
			{"element", program, body(two, "cs[1]", "cs[1]")},
			{"element i", program, body(two, "cs[1 - i / 9]", "cs[1]")},
			{"element of a global", program, body("", "gcs[1]", "gcs[1]")},
			{"entry by text", program, body("map<string, $C> cs = {{\"a\", $I}};", "cs[\"a\"]", "cs[\"a\"]")},
			{"entry by int", program, body("map<int, $C> cs = {{1, $I}};", "cs[1]", "cs[1]")},
			{"getter by T&", program, body(hold, "w.ref()", "w.c")},
			{"handle getter by T&", program, body("auto w = make_shared<Hold>();", "w.ref()", "w.c")},
			{"static getter by T&", program, body("", "Hold::sref()", "Hold::sc")},
			{"function by T&", program, body("", "gref()", "gc")},
			{"getter by value", program, body(hold, "w.get()", "w.c"), true},
			{"element of a returned array", program, body(hold, "w.all()[1]", "w.c"), true},
			{"entry of a returned map", program, body(hold, "w.named()[\"a\"]", "w.c"), true},
			{"field of a returned object", program, body(outer, "w.held().c", "w.in.c"), true},
			{"captured by value", program, "string r#() { $C c = $I; auto f = [c]() { string out = \"\"; @c@ return out + show(c); }; return f(); }"},
			{"captured by reference", program, "string r#() { $C c = $I; auto f = [&c]() { string out = \"\"; @c@ return out; }; string s = f(); return s + show(c); }"},
			{"captured T& by reference", program, "string q#($C& c) { auto f = [&c]() { string out = \"\"; @c@ return out; }; return f(); } string r#() { $C a = $I; string s = q#(a); return s + show(a); }"},
			{"field of a captured", program, "string r#() { Hold w; auto f = [&w]() { string out = \"\"; @w.c@ return out; }; string s = f(); return s + show(w.c); }"},
			{"range-for auto&", program, body("array<$C> cs = [$I]; for (auto& c : cs)", "c", "cs[0]")},
			{"range-for value", program, "string r#() { string out = \"\"; array<$C> cs = [$I]; for (auto c : cs) { @c@ out += show(c); } return out; }"},
			{"range-for [k, c]", program, body("map<int, $C> cs = {{1, $I}}; for (auto& [key, c] : cs)", "c", "cs[1]")},
			{"in a try", program, "string r#() { string out = \"\"; $C c = $I; try { @c@ } catch (e) { out += e.message; } return out + show(c); }"},
			{"coroutine local", program, "coroutine string q#() { string out = \"\"; $C c = $I; yield \"\"; @c@ yield out + show(c); } string r#() { string s = \"\"; for (string part : q#()) { s += part; } return s; }"},
			{"coroutine C::", program, "coroutine string q#() { string out = \"\"; yield \"\"; @Hold::sc@ yield out + show(Hold::sc); } string r#() { string s = \"\"; for (string part : q#()) { s += part; } return s; }"},
			{"bare field", method, body("", "c", "c")},
			{"this.field", method, body("", "this.c", "c")},
			{"bare static", method, body("", "sc", "sc")},
			{"C:: in C", method, body("", "Hold::sc", "sc")},
			{"ref() in C", method, body("", "ref()", "c")},
			{"this.ref() in C", method, body("", "this.ref()", "c")},
			{"N:: in C", method, body("", "N::c", "N::c")},
			{"global in C", method, body("", "gc", "gc")},
			{"auto& of this.field", method, body("auto& r = this.c;", "r", "c")},
			{"field by this in a lambda", method, "string r#() { auto f = [this]() { string out = \"\"; @c@ return out; }; string s = f(); return s + show(c); }"},
			{"static method", static_method, "static " + body("", "sc", "sc")},
			{"bare field in D", derived, body("", "c", "c")},
			{"this.field in D", derived, body("", "this.c", "c")},
			{"bare static in D", derived, body("", "sc", "sc")},
			{"bare in N", space, body("", "c", "c")},
			{"M:: in N", space, body("", "M::c", "M::c")},
			{"bare in M", inner, body("", "c", "c")},
			{"outer in M", inner, body("", "b", "b")},
		};
	}

	static void put(std::string& a_text, std::string_view a_mark, std::string_view a_by) {
		for (size_t at = a_text.find(a_mark); at != std::string::npos; at = a_text.find(a_mark, at + a_by.size())) { a_text.replace(at, a_mark.size(), a_by); }
	}

	void alike(const element& a_element, bool a_map) {
		std::string rows[6], calls;
		int number = 0;
		for (const place& where : places()) {
			for (const operation& what : k_operations) {
				if (what.writes && where.reads_only) { continue; }
				std::string row = where.text;
				const size_t from = row.find('@'), to = row.find('@', from + 1);
				std::string done = what.text;
				put(done, "X", row.substr(from + 1, to - from - 1));
				row.replace(from, to - from + 1, "{ " + done + " }");
				const std::string id = std::to_string(number++);
				put(row, "#", id);
				rows[static_cast<size_t>(where.at)] += row + "\n";
				static constexpr const char* const k_called[] = {"r#", "[]() { Hold o; return o.r#(); }", "[]() { return Hold::r#(); }", "[]() { HoldD o; return o.r#(); }", "[]() { return N::r#(); }", "[]() { return N::M::r#(); }"};
				std::string called = k_called[static_cast<size_t>(where.at)];
				put(called, "#", id);
				calls += "held(\"" + std::string(where.name) + "\", " + std::to_string(&what - k_operations) + ", " + called + ");\n";
			}
		}
		std::string source =
			"class Q { int a = 0; string s; Q(int x) { a = x; s = `text number ${x} long`; } string to_string() { return `Q${a} ${s}`; } }\n"
			"string show(const var& c) { string out = \" holds\"; " + std::string(a_map ? "for (auto& [k, x] : c) { out += ` ${k}: ${x}`; }" : "for (int i = 0; i < c.size(); ++i) { out += ` ${c[i]}`; }") + " return out; }\n"
			"void exchange($T& a, $T& b) { $T t = a; a = b; b = t; }\n"
			"$C gc = $I; var gv = $I; array<$C> gcs = [$I, $I]; $C& gref() { return gc; }\n"
			"class Hold { $C c = $I; var vc = $I; static $C sc = $I; $C get() { return c; } $C& ref() { return c; } static $C& sref() { return sc; } array<$C> all() { return [c, c]; } map<string, $C> named() { return {{\"a\", c}}; }\n" +
			rows[1] + rows[2] + "}\nclass HoldD : Hold {\n" + rows[3] + "}\n"
			"class Outer { Hold in; shared_ptr<Hold> h = make_shared<Hold>(); static Hold sh = Hold(); Hold held() { return in; } }\n"
			"Hold gw = Hold(); shared_ptr<Hold> gh = make_shared<Hold>();\n"
			"namespace N { $C c = $I; $C b = $I; class S { static $C sc = $I; }\n" + rows[4] + "namespace M { $C c = $I;\n" + rows[5] + "} }\n" + rows[0] +
			"void reset() { gc = $I; gv = $I; gcs = [$I, $I]; N::c = $I; N::b = $I; N::M::c = $I; N::S::sc = $I; Hold::sc = $I; Outer::sh = Hold(); gw = Hold(); gh = make_shared<Hold>(); }\n"
			"array<string> locals = []; string odd = \"\"; int held_rows = 0;\n"
			"void held(string place, int what, function<string()> f) {\n"
			"	for (int r = 0; r < 3; ++r) {\n"
			"		reset(); string s = \"\"; try { s = f(); } catch (e) { s = \"raised \" + e.message; }\n"
			"		if (locals.size() == what) { locals.push(s); }\n"
			"		if (s != locals[what] || s.starts_with(\"raised \")) { odd += `${place}, operation ${what}, call ${r}: ${s}\\n    the local: ${locals[what]}\\n`; }\n"
			"	}\n"
			"	++held_rows;\n"
			"}\n" + calls + "odd;\n";
		std::string contents, others = "[";
		for (int i = 0; i < 5; ++i) {
			contents += (i ? ", " : "") + (a_map ? "{" + std::to_string(i) + ", " + a_element.values[i] + "}" : std::string(a_element.values[i]));
			others += (i ? ", " : "") + std::string(i % 2 ? a_element.values[i / 2] : a_element.value);
		}
		put(source, "$I", a_map ? "{" + contents + "}" : "[" + contents + "]");
		put(source, "$O", others + "]");
		put(source, "$C", a_map ? "map<int, $T>" : "array<$T>");
		put(source, "$E", a_map ? "auto& [k, x]" : "auto& x");
		put(source, "$T", a_element.type);
		put(source, "$V", a_element.value);
		put(source, "$A", a_element.added);
		auto e = make_engine();
		detail::engine_access::register_loops(*e, detail::engine_access::loops::watched);
		check_eq(std::string(), e->execute(source).as_string(), a_element.type);
		check_eq(static_cast<int64_t>(number), e->execute("held_rows").as_int(), "every row ran");
	}
};

} // namespace jai::foundry::tests

using container_place_tests = jai::foundry::tests::container_place_tests;
FOUNDRY_REGISTER(container_place_tests)
