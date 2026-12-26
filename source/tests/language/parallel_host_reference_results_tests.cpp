// A C++ function or method bound as returning T& or const T& of a bound class hands the script a holder over an object the host
// keeps: in a parallel body it is not the body's own, so its const methods, const operators and property reads run and give the
// serial loop's result, and a non-const method, operator or property store is refused with the text a shared_ptr result raises. A
// copy of it, and a class-typed member of an object the body owns, are the body's own. Every backend, at one, two and eight workers.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <memory>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
struct reference_tally {
	int64_t v = 0;
	void bump() { ++v; }
	int64_t value() const { return v; }
};
struct reference_meter : reference_tally {
	void reset() { v = 0; }
};
struct reference_dial {
	int64_t turns = 0;
	void turn() { ++turns; }
	int64_t at() const { return turns; }
};
struct reference_gauge {
	int64_t level = 1;
	void raise(int64_t a_by) { level += a_by; }
	int64_t at() const { return level; }
};
struct reference_rack {
	reference_gauge gauge;
	reference_gauge& held() { return gauge; }
};
struct reference_shelf {
	reference_tally inner;
	reference_tally& item() { return inner; }
	const reference_tally& peek() const { return inner; }
};
struct reference_label {
	std::string text = "t";
	std::string kept = "l";
	std::shared_ptr<reference_tally> tally = std::make_shared<reference_tally>();
	std::string tag() const { return kept; }
	void retag(const std::string& a_tag) { kept = "<" + a_tag + ">"; }
};
struct reference_box { reference_label label; };
struct reference_lamp {
	bool lit = false;
	double ratio = 0.5;
	vec3 pos{ 1, 2, 3 };
	vec3 aim() const { return pos; }
	void aim_at(vec3 a_at) { pos = a_at; }
};
}

class parallel_host_reference_results_tests : public suite {
public:
	parallel_host_reference_results_tests() : suite("Parallel Host Reference Results") {}

	enum class which { interp, vm, vm_reference };

	static const char* backend_tag(which a_which) { return a_which == which::interp ? "/interpreter" : a_which == which::vm ? "/vm" : "/vm-reference"; }

	static std::string run_on(which a_which, const std::string& a_script, size_t a_workers, const std::shared_ptr<reference_tally>& a_shared) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(a_which == which::interp ? backend_type::interpreter : backend_type::vm);
		e->vm_reference_mode(a_which == which::vm_reference);
		stdlib::register_all(*e);
		e->execution_budget(0);
		if (a_workers) { e->parallel_thread_count(a_workers); }
		dynamic_binder<reference_tally>(*e, "Tally").constructor<>()
			.method("bump", &reference_tally::bump).method("value", &reference_tally::value).property("v", &reference_tally::v)
			.method("==", [](const reference_tally& a_self, int64_t a_other) { return a_self.v == a_other; })
			.method("+=", [](reference_tally& a_self, int64_t a_by) -> reference_tally& { a_self.v += a_by; return a_self; }).build();
		dynamic_binder<reference_meter>(*e, "Meter").constructor<>().base_class<reference_tally>().method("reset", &reference_meter::reset, jai::serial).build();
		dynamic_binder<reference_dial>(*e, "Dial").constructor<>().method("turn", &reference_dial::turn).method("at", &reference_dial::at).build();
		dynamic_binder<reference_shelf>(*e, "Shelf").constructor<>()
			.method("item", &reference_shelf::item).method("peek", &reference_shelf::peek).property("inner", &reference_shelf::inner).build();
		dynamic_binder<reference_gauge>(*e, "Gauge").constructor<>().method("raise", &reference_gauge::raise).method("at", &reference_gauge::at)
			.method("=", [](reference_gauge& a_self, const reference_gauge& a_other) -> reference_gauge& { return a_self = a_other; }).build();
		dynamic_binder<reference_rack>(*e, "Rack").constructor<>().method("held", &reference_rack::held).property("gauge", &reference_rack::gauge).build();
		dynamic_binder<reference_label>(*e, "Label").constructor<>().property("text", &reference_label::text)
			.property("tag", &reference_label::tag, &reference_label::retag).property("tally", &reference_label::tally).property("shown", &reference_label::tag, nullptr).build();
		dynamic_binder<reference_box>(*e, "Box").constructor<>().property("label", &reference_box::label).build();
		dynamic_binder<reference_lamp>(*e, "Lamp").constructor<>().property("lit", &reference_lamp::lit).property("ratio", &reference_lamp::ratio)
			.property("pos", &reference_lamp::pos).property("aim", &reference_lamp::aim, &reference_lamp::aim_at).build();
		e->add_function("host_shout", [](std::string& a_text) { a_text += "!"; });
		e->add_function("host_raise", [](int64_t& a_count) { a_count += 100; });
		e->add_function("host_drop", [](std::shared_ptr<reference_tally>& a_handle) { a_handle.reset(); });
		e->add_function("label_ref", [label = std::make_shared<reference_label>()]() -> reference_label& { return *label; });
		e->add_function("shared_label", [label = std::make_shared<reference_label>()]() { return label; });
		e->add_function("tally_ref", [a_shared]() -> reference_tally& { return *a_shared; });
		e->add_function("tally_cref", [a_shared]() -> const reference_tally& { return *a_shared; });
		e->add_function("shared_tally", [a_shared]() { return a_shared; });
		e->add_function("shared_meter", [meter = std::make_shared<reference_meter>()]() { return meter; });
		try { return e->execute(a_script).to_string(); } catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	static std::string serial_form(std::string a_program) {
		for (size_t at = a_program.find("parallel_for"); at != std::string::npos; at = a_program.find("parallel_for", at)) { a_program.replace(at, 12, "for"); }
		return a_program;
	}

	// The serial loop's result on every backend at one, two and eight workers, the host's object untouched
	static void everywhere_as_serial(const std::string& a_name, const std::string& a_program, std::string& a_diag) {
		const std::string expected = run_on(which::interp, serial_form(a_program), 0, std::make_shared<reference_tally>(reference_tally{ 3 }));
		for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				const auto shared = std::make_shared<reference_tally>(reference_tally{ 3 });
				const std::string got = run_on(w, a_program, workers, shared);
				if (got != expected || shared->v != 3) {
					a_diag += a_name + "@" + std::to_string(workers) + backend_tag(w) + "=" + got.substr(0, 100) + " (serial " + expected + ", host " +
					          std::to_string(shared->v) + "); ";
				}
			}
		}
	}

	// The refusal on every backend at one, two and eight workers, the host's object untouched
	static void everywhere_refused(const std::string& a_name, const std::string& a_program, const std::string& a_text, std::string& a_diag) {
		for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
			for (const which w : { which::interp, which::vm, which::vm_reference }) {
				const auto shared = std::make_shared<reference_tally>(reference_tally{ 3 });
				const std::string got = run_on(w, a_program, workers, shared);
				if (got.find(a_text) == std::string::npos || shared->v != 3) {
					a_diag += a_name + "@" + std::to_string(workers) + backend_tag(w) + "=" + got.substr(0, 100) + " (host " + std::to_string(shared->v) + "); ";
				}
			}
		}
	}

	void forge_tests() override {
		const std::string xs = "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i % 5); }\n";
		const std::string total = "\nint total = 0; for (auto x : xs) { total += x; } total";
		const std::string ss = "array<Shelf> ss; for (int i = 0; i < 64; ++i) { ss.push(Shelf()); }\n";
		const std::string inner_total = "\nint total = 0; for (auto& s : ss) { total += s.inner.value(); } total";

		test("a_reference_a_host_call_returns_runs_its_const_members_in_a_body", [this, xs, total]() {
			struct form { const char* name; const char* body; };
			static const form forms[] = {
				{ "a function's T& result", "x = tally_ref().value() + x;" },
				{ "a function's const T& result", "x = tally_cref().value() + x;" },
				{ "a property read", "x = tally_ref().v + tally_cref().v + x;" },
				{ "a const C++ operator", "if (tally_ref() == 3) { x = x + 1; }" },
				{ "a method's T& and const T& results on an object the body made", "Shelf s; x = s.item().value() + s.peek().value() + s.item().v + x;" },
			};
			std::string diag;
			for (const form& f : forms) { everywhere_as_serial(f.name, xs + "parallel_for (auto& x : xs) { " + f.body + " }" + total, diag); }
			everywhere_as_serial("a const reference parameter", xs + "int peek(const Tally& t) { return t.value() + t.v; }\nparallel_for (auto& x : xs) { x = peek(tally_ref()) + x; }" + total, diag);
			check_eq(std::string(), diag, "diag");
		});

		test("a_reference_a_host_call_returns_refuses_a_non_const_member_in_a_body", [this, ss]() {
			const std::string xs = "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }\n";
			const std::string changes = "C++ method 'bump' of 'Tally' changes an object this parallel body did not make (only its const methods may run on it)";
			const std::string adds = "C++ method '+=' of 'Tally' changes an object this parallel body did not make (only its const methods may run on it)";
			const std::string stored = "C++ property 'v' of 'Tally' is stored on an object this parallel body did not make (only an object it made takes stores)";
			struct form { const char* name; std::string program; const std::string* text; };
			const form forms[] = {
				{ "a function's T& result", xs + "parallel_for (auto& x : xs) { x = tally_ref().value(); tally_ref().bump(); }", &changes },
				{ "a function's shared_ptr result", xs + "parallel_for (auto& x : xs) { x = shared_tally().value(); shared_tally().bump(); }", &changes },
				{ "a reference parameter's non-const method", xs + "void poke(Tally& t) { t.bump(); }\nparallel_for (auto& x : xs) { poke(tally_ref()); }", &changes },
				{ "a property store", xs + "void poke(Tally& t) { t.v = 5; }\nparallel_for (auto& x : xs) { poke(tally_ref()); }", &stored },
				{ "a compound property store", xs + "void poke(Tally& t) { t.v += 1; }\nparallel_for (auto& x : xs) { poke(tally_ref()); }", &stored },
				{ "a property increment", xs + "void poke(Tally& t) { t.v++; }\nparallel_for (auto& x : xs) { poke(tally_ref()); }", &stored },
				{ "a non-const C++ operator", xs + "void poke(Tally& t) { t += 1; }\nparallel_for (auto& x : xs) { poke(tally_ref()); }", &adds },
				{ "a method's T& result on an object the body made", xs + "parallel_for (auto& x : xs) { Shelf s; s.item().bump(); x = s.item().value(); }", &changes },
				{ "a method's T& result on the body's element", ss + "parallel_for (auto& s : ss) { s.item().bump(); }", &changes },
			};
			std::string diag;
			for (const form& f : forms) { everywhere_refused(f.name, f.program, *f.text, diag); }
			check_eq(std::string(), diag, "diag");
		});

		test("a_copy_and_a_member_of_an_object_the_body_owns_are_the_bodys_own", [this, xs, total, ss, inner_total]() {
			std::string diag;
			everywhere_as_serial("a copy of a T& result", xs + "parallel_for (auto& x : xs) { auto t = tally_ref(); t.bump(); t += 2; x = t.value() + x; }" + total, diag);
			everywhere_as_serial("a copy of a const T& result", xs + "parallel_for (auto& x : xs) { auto t = tally_cref(); t.bump(); t.v = t.v + x; x = t.value(); }" + total, diag);
			everywhere_as_serial("a const T& result, which converts as a copy", xs + "parallel_for (auto& x : xs) { tally_cref().bump(); x = tally_cref().value() + x; }" + total, diag);
			everywhere_as_serial("a member of the body's element", ss + "parallel_for (auto& s : ss) { s.inner.bump(); s.inner.v = s.inner.v + 1; s.inner += 3; }" + inner_total, diag);
			everywhere_as_serial("a member of an object the body made",
			                     xs + "parallel_for (auto& x : xs) { Shelf s; s.inner.bump(); s.inner.v = s.inner.v + 2; x = s.inner.value() + x; }" + total, diag);
			everywhere_as_serial("a member reference of the body's element",
			                     ss + "parallel_for (auto& s : ss) { auto& in = s.inner; in.bump(); in.bump(); }" + inner_total, diag);
			check_eq(std::string(), diag, "diag");
		});

		// A text method and a handle's reset() write a C++ property through its setter, as `=` does: on the body's own objects as the serial loop,
		// refused on any other
		const std::string labels = "string nine() { return \"9\"; }\nclass Mark : Label { void add() { this.text.append(\"9\"); } }\nclass Case { Label in; array<Label> many = [Label()]; }\n"
		                           "class Kept { static Label one = Label(); }\nLabel held;\narray<Label> ls; for (int i = 0; i < 64; ++i) { ls.push(Label()); }\n";
		test("a_text_method_or_a_reset_writes_a_property_of_an_object_the_body_owns", [this, labels]() {
			struct form { const char* name; const char* body; };
			static const form forms[] = {
				{ "the element's", R"JAI(l.text.append("9"); l.text.to_upper(); l.text.insert(0, "a"); l.text.replace("T", "b");)JAI" },
				{ "behind accessors", R"JAI(l.tag.append("9"); l.tag.append(nine()); if (l.tag.size() > 9) { l.tag.erase(0, 4); })JAI" },
				{ "an argument that runs code", R"JAI(l.text.append(nine()); l.text.append(nine() + l.text); l.text = l.text.substr(0, 9);)JAI" },
				{ "an object the body made", R"JAI(Label own; own.text.append("9"); own.text.append("8"); own.tag.append("7"); l.text = own.text + own.tag;)JAI" },
				{ "a script class over the C++ one", R"JAI(Mark own; own.add(); own.text.append("8"); l.text = own.text;)JAI" },
				{ "in a field, an array and a handle",
				  R"JAI(Case c; c.in.text.append("9"); c.many[0].text.append("8"); auto h = make_shared<Label>(); h.text.append("7"); l.text = c.in.text + c.many[0].text + h.text;)JAI" },
				{ "a member of a C++ member", R"JAI(Box b; b.label.text.append("9"); b.label.tag.append("8"); l.text = b.label.text + b.label.tag;)JAI" },
				{ "either arm of a conditional", R"JAI(Label a; Label b; (l.text.size() == 1 ? a.text : b.text).append("9"); l.text = a.text + b.text;)JAI" },
				{ "a handle's reset", R"JAI(if (l.tally != null) { l.tally.reset(); } Label own; own.tally.reset(); l.text = `${own.tally == null}`;)JAI" },
				{ "a property without a setter", R"JAI(try { l.shown.append("9"); } catch (e) { l.text = to_string(e); })JAI" },
				{ "an inner loop's element", R"JAI(array<Label> own = [Label(), Label()]; for (auto& o : own) { o.text.append("9"); } l.text = own[0].text + own[1].text;)JAI" },
				{ "copies", R"JAI(string t = l.text; t.append("9"); Label own = l; own.text.append("8"); l.tag = t + own.text;)JAI" },
			};
			std::string diag;
			for (const form& f : forms) {
				everywhere_as_serial(f.name, labels + "for (int round = 0; round < 3; ++round) { parallel_for (auto& l : ls) { " + f.body + " } }\n"
				                     "string all = held.text; for (auto& l : ls) { all += l.text + l.tag + `${l.tally == null}`; } all", diag);
			}
			check_eq(std::string(), diag, "diag");
		});

		test("a_text_method_or_a_reset_on_a_property_of_another_object_is_refused", [this, labels]() {
			struct form { const char* body; const char* member; };
			static const form forms[] = {
				{ R"JAI(label_ref().text.append("9");)JAI", "text" },
				{ R"JAI(shared_label().text.append("9");)JAI", "text" },
				{ R"JAI(auto p = shared_label(); p.text.append(nine());)JAI", "text" },
				{ R"JAI(auto p = shared_label(); p.tag.append("9");)JAI", "tag" },
				{ R"JAI(auto p = shared_label(); p.tally.reset();)JAI", "tally" },
				{ R"JAI(held.text.append("9");)JAI", "text" },
				{ R"JAI(Kept::one.text.append("9");)JAI", "text" },
				{ R"JAI(auto p = shared_label(); Label own; (l.text == "t" ? p.text : own.text).append("9");)JAI", "text" },
			};
			std::string diag;
			for (const form& f : forms) {
				everywhere_refused(f.body, labels + "parallel_for (auto& l : ls) { " + f.body + " }", std::string("C++ property '") + f.member +
				                   "' of 'Label' is stored on an object this parallel body did not make (only an object it made takes stores)", diag);
			}
			check_eq(std::string(), diag, "diag");
		});

		// In a method of a script class over a C++ class a property's bare name is its place, as this.name is: '@' stands for either. The program's
		// `text` and `tally` are never meant
		const std::string bare_program = R"JAI(string text = "G"; shared_ptr<Tally> tally = make_shared<Tally>();
shared_ptr<Tally> seven() { shared_ptr<Tally> t = make_shared<Tally>(); t.v = 7; return t; }
void drop(shared_ptr<Tally>& h) { h.reset(); }
void grow(string& s) { s = s + "g"; s.append("h"); }
class Mark : Label {
	string own = "o"; bool tall = true; string heard = ""; shared_ptr<Tally> other = make_shared<Tally>();
	string nine() { return "9"; }
	string renamed() { this.text = "new"; return "8"; }
	shared_ptr<Tally> remade() { this.tally = null; return seven(); }
	string told() { return `${this.text}|${this.tag}|${this.tally == null ? -1 : this.tally.v}|${own}|${other == null}|${heard}`; }
	void go() { BODY }
}
array<Label> ls = [Label(), Label(), Label()];
parallel_for (auto& l : ls) { Mark m; m.go(); l.text = m.told(); }
ls[0].text == ls[1].text && ls[1].text == ls[2].text && text == "G" && tally != null ? ls[0].text : "differs")JAI";
		test("a_bare_property_name_takes_a_text_method_and_a_reset_as_this_name_does", [this, bare_program]() {
			struct form { const char* body; const char* expected; bool lambda = false; };
			static const form forms[] = {
				{ R"JAI(@text.append("9"); @text.append("bc "); @text.trim();)JAI", "t9bc|l|0|o|false|" },
				{ R"JAI(@text = " Abc "; @text.to_upper(); @text.to_lower(); @text.trim_left(); @text.trim_right();)JAI", "abc|l|0|o|false|" },
				{ R"JAI(@text.pad_left(4, '.'); @text.pad_right(6, '-'); @text.pad_center(9, '*'); @text.remove_prefix(1); @text.remove_suffix(1);)JAI", "...t--*|l|0|o|false|" },
				{ R"JAI(@text = "abcabc"; @text.replace("b", "x"); @text.replace_first("a", "y"); @text.replace_last("c", "z"); @text.insert(1, "w"); @text.erase(3, 1); @text.reverse(); @text.repeat(2);)JAI",
				  "zxaxwyzxaxwy|l|0|o|false|" },
				{ R"JAI(@tag.append("9"); @tag.to_upper();)JAI", "t|<<L9>>|0|o|false|" },
				{ R"JAI(@tally.reset();)JAI", "t|l|-1|o|false|" },
				{ R"JAI(@tally.reset(null);)JAI", "t|l|-1|o|false|" },
				{ R"JAI(@tally.reset(seven());)JAI", "t|l|7|o|false|" },
				{ R"JAI(auto& h = @tally; h.reset();)JAI", "t|l|-1|o|false|" },
				{ R"JAI(auto& h = @tally; h.reset(seven());)JAI", "t|l|7|o|false|" },
				{ R"JAI(drop(@tally);)JAI", "t|l|-1|o|false|" },
				{ R"JAI(try { @shown.append("9"); } catch (e) { heard = to_string(e); })JAI", "t|l|0|o|false|Cannot assign to 'shown': it is read-only" },
				{ R"JAI(string text = "x"; text.append("9"); heard = text;)JAI", "t|l|0|o|false|x9" },
				{ R"JAI(shared_ptr<Tally> tally = seven(); tally.reset(); heard = `${tally == null}`;)JAI", "t|l|0|o|false|true" },
				{ R"JAI(auto f = [this]() { @text.append("9"); @tag.append("8"); @tally.reset(); }; f();)JAI", "t9|<l8>|-1|o|false|", true },
				{ R"JAI(auto f = [=]() { @text.append("9"); @tally.reset(); }; f();)JAI", "t9|l|-1|o|false|", true },
				{ R"JAI(array<int> z = [1, 2]; z.for_each([this](int v) { @text.append(`${v}`); });)JAI", "t12|l|0|o|false|", true },
				{ R"JAI((tall ? @text : @tag).append("9"); (tall ? @tag : own).append("8");)JAI", "t9|<l8>|0|o|false|" },
				{ R"JAI((tall ? @tally : other).reset();)JAI", "t|l|-1|o|false|" },
				{ R"JAI(@text.append(nine()); @text.append(renamed()); @tag.append(nine());)JAI", "new8|<l9>|0|o|false|" },
				{ R"JAI(@text.append(@text); @text.append(@tag);)JAI", "ttl|l|0|o|false|" },
				{ R"JAI(@tally.reset(remade());)JAI", "t|l|7|o|false|" },
				{ R"JAI(for (int i = 0; i < 3; ++i) { @text.append(`${i}`); })JAI", "t012|l|0|o|false|" },
				{ R"JAI(own.append("9"); other.reset();)JAI", "t|l|0|o9|true|" },
				{ R"JAI(grow(@text); auto& t = @text; t.append("9");)JAI", "tgh9|l|0|o|false|" },
				{ R"JAI(heard = `${@text.size()} ${@text.find("t")} ${@tag.size()} ${@tally.v}`;)JAI", "t|l|0|o|false|1 0 1 0" },
			};
			std::string diag;
			for (const form& f : forms) {
				for (const std::string spelled : { "", "this." }) {
					std::string body = f.body;
					for (size_t at = body.find('@'); at != std::string::npos; at = body.find('@', at)) { body.replace(at, 1, spelled); }
					std::string program = bare_program;
					program.replace(program.find("BODY"), 4, body);
					for (const size_t workers : { size_t{0}, size_t{1}, size_t{8} }) {   // 0: the plain loop
						if (workers && f.lambda) { continue; }   // a parallel body writes no lambda
						for (const which w : { which::interp, which::vm, which::vm_reference }) {
							const std::string got = run_on(w, workers ? program : serial_form(program), workers, std::make_shared<reference_tally>());
							if (got != f.expected) { diag += body + "@" + std::to_string(workers) + backend_tag(w) + "=" + got.substr(0, 160) + " (wants " + f.expected + ");\n"; }
						}
					}
				}
			}
			check_eq(std::string(), diag, "diag");
		});

		// A `T&` to a property of an object the body owns is the property's place, for as long as the body holds it
		const std::string places = labels + R"JAI(void grow(string& s) { s = s + "g"; s.append("h"); }
void onward(string& s) { string& again = s; grow(again); s[0] = 'q'; }
void bump(int& v) { v += 5; ++v; v = v * 2; }
void flip(bool& b) { b = !b; }
void half(float& f) { f /= 2; f -= 1; }
void drop(shared_ptr<Tally>& h) { h.reset(); }
void renew(shared_ptr<Tally>& h) { shared_ptr<Tally> made = make_shared<Tally>(); made.v = 9; h = made; }
int look(const string& s) { return s.size(); }
string& same(string& s) { return s; }
void other() { Label two; two.text = "zz"; two.text.append("y"); grow(two.text); }
class Bare : Label {
	bool tall = true;
	void every() {
		text.append("9"); tag.append(nine()); (tall ? text : tag).append("8"); grow(text); grow(tall ? tag : text);
		auto& t = text; other(); t += "7"; drop(tally); host_shout(tag);
	}
	string& place() { return text; }
}
)JAI";
		test("a_reference_to_a_property_of_an_object_the_body_owns_is_its_place", [this, places]() {
			struct form { const char* name; const char* body; };
			static const form forms[] = {
				{ "a T& parameter", R"JAI(Label own; grow(own.text); onward(own.tag); Tally n; bump(n.v); l.text = `${own.text} ${own.tag} ${n.v}`;)JAI" },
				{ "a handle's", R"JAI(Label own; Label two; drop(own.tally); renew(two.tally); l.text = `${own.tally == null} ${two.tally.v}`;)JAI" },
				{ "a null handle's", R"JAI(Label own; own.tally = null; renew(own.tally); Label two; two.tally = null; auto& h = two.tally; h = own.tally; h = null; renew(h); l.text = `${own.tally.v} ${two.tally.v}`;)JAI" },
				{ "a C++ function's", R"JAI(Label own; host_shout(own.text); host_shout(own.tag); Tally n; host_raise(n.v); host_drop(own.tally); l.text = `${own.text} ${own.tag} ${n.v} ${own.tally == null}`;)JAI" },
				{ "a flag's, a float's and a vector's",
				  R"JAI(Lamp own; flip(own.lit); half(own.ratio); auto& p = own.pos; p.x = 7; p += math::vec3(1, 1, 1); auto& a = own.aim; a.y = 9; l.text = `${own.lit} ${own.ratio} ${own.pos}`;)JAI" },
				{ "held across calls", R"JAI(Label own; auto& t = own.text; other(); t += "x"; other(); t.append("y"); int size = t.size(); t[0] = 'q'; l.text = `${own.text} ${t} ${size}`;)JAI" },
				{ "a store beside it", R"JAI(Label own; auto& t = own.text; own.text = "w"; t += "v"; string& u = own.text; u.append("u"); l.text = own.text + t;)JAI" },
				{ "a number and a handle held", R"JAI(Tally n; int& v = n.v; other(); v += 4; v++; Label own; auto& h = own.tally; h.reset(); l.text = `${n.v} ${own.tally == null}`;)JAI" },
				{ "a conditional's arm",
				  R"JAI(Label own; bool tall = l.text.size() == 1; grow(tall ? own.text : own.tag); (tall ? own.tag : own.text).append("8"); (tall ? own.text : own.tag) += "7"; l.text = own.text + own.tag;)JAI" },
				{ "a const T& sees a later store", R"JAI(Label own; const string& t = own.text; own.text = "abc"; l.text = `${look(own.text)}${look(t)}${t}`;)JAI" },
				{ "returned", R"JAI(Label own; same(own.text).append("r"); same(own.tag) = "s"; Bare b; b.place().append("p"); l.text = own.text + own.tag + b.text;)JAI" },
				{ "a bare name's", R"JAI(Bare own; own.every(); l.text = `${own.text} ${own.tag} ${own.tally == null}`;)JAI" },
				{ "in a field, an array, a handle and a C++ member",
				  R"JAI(Case c; grow(c.in.text); grow(c.many[0].text); auto h = make_shared<Label>(); grow(h.text); Box b; grow(b.label.text); auto& t = b.label.tag; t.append("9"); l.text = c.in.text + c.many[0].text + h.text + b.label.text + b.label.tag;)JAI" },
				{ "the element's", R"JAI(grow(l.text); if (l.tag.size() < 9) { auto& t = l.tag; t.append("8"); })JAI" },
				{ "without a setter", R"JAI(Label own; try { grow(own.shown); } catch (e) { l.text = to_string(e); } auto& t = own.shown; try { t += "x"; } catch (e) { l.tag = to_string(e); } l.tag = l.tag + `${t.size()} ${t.find("l")} ${look(own.shown)}`;)JAI" },
				{ "it keeps its object", R"JAI(auto h = make_shared<Label>(); auto& t = h.text; h = null; t += "x"; l.text = t;)JAI" },
				{ "a read of another object's", R"JAI(auto p = shared_label(); auto& t = p.text; const string& c = held.tag; l.text = t + `${look(p.text)}${look(held.text)}` + c;)JAI" },
			};
			std::string diag;
			for (const form& f : forms) {
				everywhere_as_serial(f.name, places + "for (int round = 0; round < 3; ++round) { parallel_for (auto& l : ls) { " + f.body + " } }\n"
				                     "string all = held.text; for (auto& l : ls) { all += l.text + l.tag + `${l.tally == null}`; } all", diag);
			}
			check_eq(std::string(), diag, "diag");
		});

		test("a_write_through_a_reference_to_a_property_of_another_object_is_refused", [this, places]() {
			const auto foreign = [](const std::string& a_member, const std::string& a_class) {
				return "C++ property '" + a_member + "' of '" + a_class + "' is stored on an object this parallel body did not make (only an object it made takes stores)";
			};
			const std::pair<const char*, std::string> forms[] = {
				{ R"JAI(grow(label_ref().text);)JAI", foreign("text", "Label") },
				{ R"JAI(auto p = shared_label(); grow(p.text);)JAI", foreign("text", "Label") },
				{ R"JAI(auto p = shared_label(); auto& t = p.text; t = "x";)JAI", foreign("text", "Label") },
				{ R"JAI(auto p = shared_label(); auto& t = p.tag; t.append("x");)JAI", foreign("tag", "Label") },
				{ R"JAI(auto p = shared_label(); bump(p.tally.v);)JAI", foreign("v", "Tally") },
				{ R"JAI(Label own; own.tally = shared_label().tally; bump(own.tally.v);)JAI", foreign("v", "Tally") },
				{ R"JAI(auto p = shared_label(); drop(p.tally);)JAI", foreign("tally", "Label") },
				{ R"JAI(auto p = shared_label(); host_shout(p.text);)JAI", foreign("text", "Label") },
				{ R"JAI(grow(held.text);)JAI", "argument passes enclosing state 'held' to reference parameter 's' of 'grow', which writes it" },
				{ R"JAI(auto& t = held.text; t = "x";)JAI", "reference declaration would alias enclosing state 'held'" },
				{ R"JAI(grow(Kept::one.text);)JAI", "argument passes enclosing state 'Kept::one' to reference parameter 's' of 'grow', which writes it" },
				{ R"JAI(auto& t = Kept::one.text; t = "x";)JAI", "reference declaration reaches captured state 'Kept::one'" },
			};
			std::string diag;
			for (const auto& [body, text] : forms) { everywhere_refused(body, places + "parallel_for (auto& l : ls) { " + body + " }", text, diag); }
			check_eq(std::string(), diag, "diag");
		});

		// A script class over a C++ class: its C++ members run by b.name, this.name and the property's bare name, on every worker through
		// the worker's own copy of the binding. The rounds are what a count two threads share cannot take
		test("a_script_class_over_a_host_class_reaches_the_hosts_members_in_a_body", [this, xs, total]() {
			const std::string classes = "class Own : Meter { int k = 0; int got = v + 1; Own(int a) { k = a; v = a; got += v; } int read() { return v; } int twice() { return v * 2 + this.v; }\n"
			                            "\tvoid put(int a) { v = a; } void add(int a) { v += a; ++v; v--; this.v += 1; } int hit() { this.bump(); return this.value(); } string text() { return `${v}`; }\n"
			                            "\tint upto() { int s = 0; for (int i = 0; i < v; ++i) { s += v > 2 ? v : 1; } return s; } int hidden() { int v = 7; v += 1; return v; }\n"
			                            "\tOwn operator+(int a) { return Own(v + a); } }\nclass Sub : Own { Sub(int a) : super(a) {} int deep() { v = v + 1; return v + read(); } }\n"
			                            "class Crate : Shelf { int seen(int a) { inner.v = a; inner.bump(); return inner.value() + inner.v; } }\n";
			struct form { const char* name; const char* body; };
			static const form forms[] = {
				{ "a read and a store from outside", "Own b = Own(x); b.v = b.v + 9; x = b.v + b.k + b.got;" },
				{ "a method's bare read", "Own b = Own(x); x = b.read() + b.twice();" },
				{ "a method's bare store", "Own b = Own(x); b.put(9); x = b.read();" },
				{ "a compound and a step", "Own b = Own(x); b.add(3); b.v += 2; ++b.v; x = b.read();" },
				{ "a non-const method", "Own b = Own(x); b.bump(); x = b.hit() + b.value();" },
				{ "a splice, a loop and a local of the name", "Own b = Own(x); x = b.text().size() + b.upto() + b.hidden();" },
				{ "an operator's body", "Own b = Own(x); Own c = b + 4; x = c.read();" },
				{ "a class below it", "Sub b = Sub(x); x = b.deep() + b.v;" },
				{ "a property that is an object", "Crate c; x = c.seen(x);" },
			};
			std::string diag;
			for (const form& f : forms) {
				everywhere_as_serial(f.name, classes + xs + "for (int round = 0; round < 2; ++round) { parallel_for (auto& x : xs) { for (int i = 0; i < 20; ++i) { " + f.body + " x = x % 5; } } }" + total, diag);
			}
			everywhere_as_serial("the loop's own elements", "class Knob : Dial { int k = 0; Knob(int a) { k = a; } int read() { return this.at() + k; } int twist() { this.turn(); return this.at(); } }\n"
			                     "array<Knob> es; for (int i = 0; i < 64; ++i) { es.push(Knob(i % 5)); }\n"
			                     "for (int round = 0; round < 2; ++round) { parallel_for (auto& e : es) { for (int i = 0; i < 20; ++i) { e.turn(); e.k = (e.read() + e.twist() + e.at()) % 7; } } }\n"
			                     "int total = 0; for (auto& e : es) { total += e.k + e.at(); } total", diag);
			check_eq(std::string(), diag, "diag");
		});

		// An assignment through a reference to the host's object, and a call whose receiver is read again behind its arguments: the binding's
		// own functions are the class's, whose counts no worker moves
		test("a_store_through_a_host_reference_and_a_receiver_behind_its_arguments_run_in_a_body", [this, xs, total]() {
			const std::string classes = "int up(int a) { return a + 1; }\nGauge level(int a) { Gauge g; g.raise(a); return g; }\n"
			                            "class Crate : Rack { int k = 0; int fill(int a) { gauge.raise(up(a)); this.gauge.raise(up(a) + up(k)); return gauge.at(); } }\n";
			const std::string racks = classes + "array<Rack> rs; for (int i = 0; i < 64; ++i) { rs.push(Rack()); }\n";
			const std::string levels = "\nint total = 0; for (auto& r : rs) { total += r.gauge.at(); } total";
			const std::string rounds = "for (int round = 0; round < 2; ++round) { parallel_for ";
			std::string diag;
			everywhere_as_serial("a store through a reference to a member of the element",
			                     racks + rounds + "(auto& r : rs) { for (int i = 0; i < 20; ++i) { auto& g = r.gauge; g = level(i); g.raise(1); } } }" + levels, diag);
			everywhere_as_serial("a store through a reference to a member of an object the body made",
			                     classes + xs + rounds + "(auto& x : xs) { for (int i = 0; i < 20; ++i) { Rack r; auto& g = r.gauge; g = level(x); x = r.gauge.at() % 5; } } }" + total, diag);
			everywhere_as_serial("a member of a script class's object, called with a call among the arguments",
			                     classes + xs + rounds + "(auto& x : xs) { for (int i = 0; i < 20; ++i) { Crate c; c.gauge.raise(up(x)); x = (c.gauge.at() + c.fill(x)) % 5; } } }" + total, diag);
			check_eq(std::string(), diag, "diag");
		});

		test("a_host_member_is_held_to_its_mark_and_its_object_whatever_class_reaches_it", [this]() {
			const std::string xs = "array<int> xs; for (int i = 0; i < 64; ++i) { xs.push(i); }\n";
			const std::string own = "class Own : Meter { void wipe() { this.reset(); } }\n";
			const std::string poke = "void poke(Tally& t, int n) { t.v = n; }\nvoid bump(Tally& t) { t.bump(); }\n";
			struct form { const char* name; std::string program; const char* text; };
			const form forms[] = {
				{ "a serial method", own + xs + "parallel_for (auto& x : xs) { Own b; b.reset(); }", "C++ method 'reset' of 'Own' is marked jai::serial and cannot be called in a parallel body" },
				{ "a serial method by this", own + xs + "parallel_for (auto& x : xs) { Own b; b.wipe(); }", "C++ method 'reset' of 'Own' is marked jai::serial and cannot be called in a parallel body" },
				{ "a class below the one that binds it", xs + "parallel_for (auto& x : xs) { x = shared_meter().value(); shared_meter().bump(); }",
				  "C++ method 'bump' of 'Meter' changes an object this parallel body did not make (only its const methods may run on it)" },
				{ "its property", xs + "parallel_for (auto& x : xs) { x = shared_meter().v; auto m = shared_meter(); m.v = 3; }",
				  "C++ property 'v' of 'Meter' is stored on an object this parallel body did not make (only an object it made takes stores)" },
				{ "an element over a class that binds a property", "class Kept : Meter { int k = 0; }\narray<Kept> es; es.push(Kept()); es.push(Kept());\nparallel_for (auto& e : es) { e.k = 1; }",
				  "element 0 (Kept) cannot be proven exclusive: field 'v' holds var" },
				{ "a store whose site first saw the body's own objects", poke + xs + "parallel_for (auto& x : xs) { Tally a; for (int i = 0; i < 4; ++i) { poke(a, i); } poke(tally_ref(), 9); }",
				  "C++ property 'v' of 'Tally' is stored on an object this parallel body did not make (only an object it made takes stores)" },
				{ "a call whose site first saw the body's own objects", poke + xs + "parallel_for (auto& x : xs) { Tally a; for (int i = 0; i < 4; ++i) { bump(a); } bump(tally_ref()); }",
				  "C++ method 'bump' of 'Tally' changes an object this parallel body did not make (only its const methods may run on it)" },
			};
			std::string diag;
			for (const form& f : forms) { everywhere_refused(f.name, f.program, f.text, diag); }
			check_eq(std::string(), diag, "diag");
		});

		test("a_member_an_earlier_region_owned_is_not_owned_by_the_next", [this]() {
			struct form { const char* name; const char* program; const char* text; };
			static const form forms[] = {
				{ "kept in an index-written array and read captured",
				  "array<var> out; for (int i = 0; i < 64; ++i) { out.push(0); }\n"
				  "parallel_for (int i = 0; i < 64; ++i) { Shelf s; s.inner.bump(); out[i] = s.inner; }\n"
				  "string seen = \"\";\n"
				  "try { parallel_for (int i = 0; i < 64; ++i) { int k = out[i].value(); out[i].bump(); } } catch (e) { seen = e; }\n"
				  "int total = 0; for (auto t : out) { total += t.value(); }\n"
				  "seen + \" | \" + to_string(total)",
				  "parallel_for: captured name 'out' is not value-semantic (a bound host object) | 64" },
				{ "kept in the element and iterated again",
				  "array<var> vs; for (int i = 0; i < 64; ++i) { vs.push(0); }\n"
				  "parallel_for (auto& v : vs) { Shelf s; s.inner.bump(); v = s.inner; }\n"
				  "string seen = \"\";\n"
				  "try { parallel_for (auto& v : vs) { v.bump(); } } catch (e) { seen = e; }\n"
				  "int total = 0; for (auto t : vs) { total += t.value(); }\n"
				  "seen + \" | \" + to_string(total)",
				  "parallel_for: element 0 (Tally) cannot be proven exclusive (only value-semantic shapes are: primitives, strings, math vectors, "
				  "value containers, flat value-class instances and distinct handles to them) | 64" },
			};
			std::string diag;
			for (const form& f : forms) {
				for (const size_t workers : { size_t{1}, size_t{2}, size_t{8} }) {
					for (const which w : { which::interp, which::vm, which::vm_reference }) {
						const std::string got = run_on(w, f.program, workers, std::make_shared<reference_tally>());
						if (got != f.text) { diag += std::string(f.name) + "@" + std::to_string(workers) + backend_tag(w) + "=" + got.substr(0, 160) + "; "; }
					}
				}
			}
			check_eq(std::string(), diag, "diag");
		});
	}
};

}

using parallel_host_reference_results_tests = jai::foundry::tests::parallel_host_reference_results_tests;
FOUNDRY_REGISTER(parallel_host_reference_results_tests)
