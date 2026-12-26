#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace host_result_object_hosts {

	struct ledger {
		std::vector<std::string> events;
		void note(std::string a_event) { events.push_back(std::move(a_event)); }
		std::string take() {
			std::string result;
			for (const auto& e : events) { result += (result.empty() ? "" : " ") + e; }
			events.clear();
			return result;
		}
	};

	// deletes its copy constructor and its assignment
	struct solo {
		ledger* log = nullptr;
		int64_t n = 0;
		solo() = default;
		solo(ledger* a_log, int64_t a_n) : log(a_log), n(a_n) { log->note("+" + std::to_string(n)); }
		~solo() { if (log) { log->note("~" + std::to_string(n)); } }
		solo(const solo&) = delete;
		solo& operator=(const solo&) = delete;
		int64_t get() const { return n; }
		void set(int64_t a_n) { n = a_n; }
	};

	struct twin {
		ledger* log = nullptr;
		int64_t n = 0;
		twin() = default;
		twin(ledger* a_log, int64_t a_n) : log(a_log), n(a_n) { log->note("+" + std::to_string(n)); }
		twin(const twin& a_other) : log(a_other.log), n(a_other.n) { if (log) { log->note("copy" + std::to_string(n)); } }
		twin& operator=(const twin& a_other) { log = a_other.log; n = a_other.n; if (log) { log->note("assign" + std::to_string(n)); } return *this; }
		~twin() { if (log) { log->note("~" + std::to_string(n)); } }
		int64_t get() const { return n; }
		void set(int64_t a_n) { n = a_n; }
	};

	struct twin_list {
		ledger* log = nullptr;
		std::vector<twin> twins;
		twin& operator[](int64_t a_i) { return twins[static_cast<size_t>(a_i)]; }
		twin& operator()(int64_t a_i) { return twins[static_cast<size_t>(a_i)]; }
		twin& operator<<(int64_t a_i) { return twins[static_cast<size_t>(a_i)]; }
		twin& last() { return twins.back(); }
		~twin_list() { if (log) { log->note("~list"); } }
	};

	struct const_twin_list : twin_list {
		const twin& operator[](int64_t a_i) const { return twins[static_cast<size_t>(a_i)]; }
	};

	struct shared_twin_list : twin_list {
		std::vector<std::shared_ptr<twin>> shared;
		std::shared_ptr<twin> operator[](int64_t a_i) const { return shared[static_cast<size_t>(a_i)]; }
	};

	// says where it is alive, so a name that outlived its object answers without reading it
	struct guest {
		std::vector<const guest*>* alive;
		int64_t n;
		int64_t* copies;
		guest(std::vector<const guest*>& a_alive, int64_t a_n, int64_t& a_copies) : alive(&a_alive), n(a_n), copies(&a_copies) { alive->push_back(this); }
		guest(const guest& a_other) : alive(a_other.alive), n(a_other.n), copies(a_other.copies) { alive->push_back(this); ++*copies; }
		guest(guest&& a_other) noexcept : alive(a_other.alive), n(a_other.n), copies(a_other.copies) { alive->push_back(this); }
		~guest() { alive->erase(std::find(alive->begin(), alive->end(), this)); }
		int64_t get() const { return n; }
		void set(int64_t a_n) { n = a_n; }
	};
	struct guest_room { guest first; };
	struct moving_guest : guest { using guest::guest; moving_guest(moving_guest&&) = default; };

	struct home {
		ledger* log;
		std::vector<std::shared_ptr<solo>> kept_solos;
		std::vector<std::shared_ptr<twin>> kept_twins;
		std::shared_ptr<solo> solo_member;
		std::shared_ptr<twin> twin_member;
		solo solo_value;
		twin twin_value;
		explicit home(ledger* a_log) : log(a_log), solo_member(std::make_shared<solo>(a_log, 50)), twin_member(std::make_shared<twin>(a_log, 60)),
			solo_value(a_log, 70), twin_value(a_log, 80) {}
	};

}

namespace jai::foundry::tests {

class host_result_object_tests : public suite {
public:
	host_result_object_tests() : suite("Result Objects") {}

	static std::shared_ptr<engine> make_host_engine(host_result_object_hosts::home& a_home, host_result_object_hosts::ledger& a_log) {
		using namespace host_result_object_hosts;
		auto eng = make_engine();
		stdlib::register_all(eng);
		dynamic_binder<solo>(*eng, "Solo").method("get", &solo::get).method("set", &solo::set);
		dynamic_binder<twin>(*eng, "Twin").method("get", &twin::get).method("set", &twin::set);
		dynamic_binder<twin_list>(*eng, "TwinList").constructor<>().property("twins", &twin_list::twins).method("[]", &twin_list::operator[]).method("()", &twin_list::operator())
			.method("<<", &twin_list::operator<<).method("last", &twin_list::last);
		dynamic_binder<const_twin_list>(*eng, "ConstTwinList").method("[]", &const_twin_list::operator[]);
		dynamic_binder<shared_twin_list>(*eng, "SharedTwinList").method("[]", &shared_twin_list::operator[]);
		eng->add_function("mark", [&a_log](std::string a_event) { a_log.note(std::move(a_event)); });
		eng->add_function("make_solo", [&a_log](int64_t a_n) { return std::make_shared<solo>(&a_log, a_n); });
		eng->add_function("make_twin", [&a_log](int64_t a_n) { return std::make_shared<twin>(&a_log, a_n); });
		eng->add_function("make_list", [&a_log](int64_t a_n) { return filled<twin_list>(a_log, a_n); });
		eng->add_function("make_const_list", [&a_log](int64_t a_n) { return filled<const_twin_list>(a_log, a_n); });
		eng->add_function("make_shared_list", [&a_log](int64_t a_n) {
			auto result = filled<shared_twin_list>(a_log, a_n);
			for (const twin& t : result->twins) { result->shared.push_back(std::make_shared<twin>(t)); }
			return result;
		});
		eng->add_function("kept_solo", [&a_home](int64_t a_n) { a_home.kept_solos.push_back(std::make_shared<solo>(a_home.log, a_n)); return a_home.kept_solos.back(); });
		eng->add_function("kept_twin", [&a_home](int64_t a_n) { a_home.kept_twins.push_back(std::make_shared<twin>(a_home.log, a_n)); return a_home.kept_twins.back(); });
		eng->add_function("kept_twin_n", [&a_home](int64_t a_i) { return a_home.kept_twins[static_cast<size_t>(a_i)]->n; });
		eng->add_function("member_solo", [&a_home]() { return a_home.solo_member; });
		eng->add_function("member_twin", [&a_home]() { return a_home.twin_member; });
		eng->add_function("solo_ref", [&a_home]() -> solo& { return a_home.solo_value; });
		eng->add_function("twin_ref", [&a_home]() -> twin& { return a_home.twin_value; });
		return eng;
	}

	// two silent twins, a_n and a_n + 1
	template<typename List>
	static std::shared_ptr<List> filled(host_result_object_hosts::ledger& a_log, int64_t a_n) {
		auto result = std::make_shared<List>();
		result->twins.resize(2);
		result->twins[0].n = a_n;
		result->twins[1].n = a_n + 1;
		result->log = &a_log;
		return result;
	}

	// The program's last value (or what it raised), the events it ran, then the events the engine's teardown ran
	static std::string run(const std::string& a_program) {
		using namespace host_result_object_hosts;
		ledger log;
		std::string result;
		home house(&log);
		log.take();
		auto eng = make_host_engine(house, log);
		try {
			script_value got = eng->execute(a_program);
			result = got.is_int() ? std::to_string(got.as_int()) : got.to_string();
		} catch (const std::exception& e) {
			result = std::string("raised: ") + e.what();
		}
		result += " | " + log.take();
		eng.reset();
		result += " | " + log.take();
		return result;
	}

	// The load's error messages, one per line
	static std::string load_errors(const std::string& a_program) {
		using namespace host_result_object_hosts;
		ledger log;
		home house(&log);
		auto eng = make_host_engine(house, log);
		std::string result;
		for (const auto& d : eng->check(a_program).diagnostics) {
			if (d.severity == check_diagnostic::level::error) { result += d.message + "\n"; }
		}
		return result;
	}

	static std::string solo_still_held() {
		return "raised: Cannot copy C++ object of type 'Solo': the type is not copy-constructible, and the object is still held elsewhere, so a value "
		       "cannot take it. Share it (shared_ptr<Solo>).";
	}
	static std::string solo_not_copyable() {
		return "raised: Cannot copy C++ object of type 'Solo': the type is not copy-constructible. Hold it by reference (auto&/var&) or share it "
		       "(shared_ptr<Solo>).";
	}
	static std::string refused_copy(const std::string& a_name, const std::string& a_class) {
		return "cannot copy '" + a_name + "': '" + a_class + "' has no copy constructor; bind a reference (" + a_class + "&) or share it (shared_ptr<" +
		       a_class + ">)\n";
	}

	void forge_tests() override {
		test("a_refused_host_read_of_a_class_value_names_the_class", [this]() {
			auto e = make_engine();
			auto p = e->execute("class P { int v = 1; } P()");
			auto text = [](auto a_read) { try { a_read(); } catch (const std::exception& x) { return std::string(x.what()); } return std::string("no error"); };
			check_eq(std::string("Cannot convert P to int"), text([&] { (void)p.as_int(); }));
			check_eq(std::string("Cannot convert P to float"), text([&] { (void)p.as_float(); }));
			check_eq(std::string("Cannot convert P to bool"), text([&] { (void)p.as_bool(); }));
			check_eq(std::string("Cannot convert P to char"), text([&] { (void)p.as_char(); }));
			check_eq(std::string("Cannot convert P to string"), text([&] { (void)p.as_string(); }));
		});

		test("a_reference_into_a_host_object_keeps_it", [this]() {
			for (const std::string one : { "h[1]", "h(1)", "h << 1", "h.last()" }) {
				check_eq(std::string("6 | read ~list | "), run("int f() { auto h = make_list(5); Twin& r = " + one + "; h = null; mark(\"read\"); return r.get(); } f()"));
				check_eq(std::string("6 | read ~list | "), run("int f() { auto h = make_list(5); const auto& r = " + one + "; h = null; mark(\"read\"); return r.get(); } f()"));
				check_eq(std::string("6 | read ~list | "), run("int f() { auto h = make_list(5); auto g = [&h](Twin& r) { h = null; mark(\"read\"); return r.get(); }; return g(" + one + "); } f()"));
			}
			check_eq(std::string("6 | read ~list | "), run("int f() { Twin& r = make_list(5)[1]; mark(\"read\"); return r.get(); } f()"));
			check_eq(std::string("6 | read ~list | "), run("int f() { array<var> all = [make_list(5)]; Twin& r = all[0][1]; all.clear(); mark(\"read\"); return r.get(); } f()"));
			const std::string same = "class Pick { Twin& same(Twin& t) { return t; } } int f() { Pick p; auto h = make_list(5); Twin& x = h[1]; Twin& r = p.same(x); h = null; mark(\"read\"); return r.get(); } f()";
			check_eq(std::string("6 | read ~list | "), run(same));
		});

		test("a_vector_property_keeps_the_object_it_is_a_member_of", [this]() {
			check_eq(std::string("8 | read ~list | "), run("int f() { auto h = make_list(5); auto g = h.twins; h = null; mark(\"read\"); return g[1].get() + g.size(); } f()"));
			check_eq(std::string("6 | read ~list | "), run("int f() { auto h = make_list(5); Twin& r = h.twins[1]; h = null; mark(\"read\"); return r.get(); } f()"));
			check_eq(std::string("5 | read ~list | "), run("int f() { auto g = make_list(5).twins; mark(\"read\"); return g[0].get(); } f()"));
			check_eq(std::string("5 | read ~list | "), run("int f(shared_ptr<TwinList> h) { var kept = [h.twins]; h = null; mark(\"read\"); return kept[0][0].get(); } f(make_list(5))"));
			check_eq(std::string("5 | ~list read | "), run("class Pack : TwinList {} int f() { var g; { Pack p; p.twins.push(make_list(5).twins[0]); g = p.twins; } mark(\"read\"); return g[0].get(); } f()"));
			check_eq(std::string("9 | read ~list | "), run("int f() { auto h = make_list(5); auto g = h.twins; h.twins[0].set(9); mark(\"read\"); return g[0].get(); } f()"));
		});

		test("a_host_object_dies_with_the_last_reference_into_it", [this]() {
			for (const std::string one : { "h[1]", "h(1)", "h << 1", "h.last()" }) {
				check_eq(std::string("6 | read ~list after | "), run("int f() { int n = 0; auto h = make_list(5); { Twin& r = " + one + "; h = null; mark(\"read\"); n = r.get(); } mark(\"after\"); return n; } f()"));
				check_eq(std::string("6 | ~list after | "), run("int f() { auto h = make_list(5); int n = (" + one + ").get(); h = null; mark(\"after\"); return n; } f()"));
				check_eq(std::string("6 | ~list after | "), run("int f() { auto h = make_list(5); Twin copy = " + one + "; h = null; mark(\"after\"); return copy.get(); } f()"));
			}
			check_eq(std::string("11 | read ~list after | "), run("int f() { int n = 0; auto h = make_list(5); for (int i = 0; i < 2; ++i) { Twin& r = h[i]; if (i == 1) { h = null; mark(\"read\"); } n += r.get(); } mark(\"after\"); return n; } f()"));
			check_eq(std::string("6 | ~list after | "), run("int f() { int n = make_list(5)[1].get(); mark(\"after\"); return n; } f()"));
		});

		test("a_host_subscript_that_copies_or_shares_its_element_keeps_no_object", [this]() {
			check_eq(std::string("6 | ~list read | "), run("int f() { auto h = make_const_list(5); const Twin& r = h[1]; h = null; mark(\"read\"); return r.get(); } f()"));
			check_eq(std::string("6 | ~list read | "), run("int f() { auto h = make_shared_list(5); shared_ptr<Twin> r = h[1]; h = null; mark(\"read\"); return r.get(); } f()"));
			const std::string squad = "class Squad { shared_ptr<TwinList> list; Squad(shared_ptr<TwinList> l) { list = l; } Twin operator[](int i) { return list[i]; } } ";
			check_eq(std::string("6 | ~list read | "), run(squad + "int f() { auto s = make_shared<Squad>(make_list(5)); const auto& r = s[1]; s = null; mark(\"read\"); return r.get(); } f()"));
		});

		test("add_global_copies_an_object_and_moves_a_temporary", [this]() {
			using namespace host_result_object_hosts;
			std::vector<const guest*> alive;
			int64_t copies = 0;
			guest bound(alive, 10, copies);
			const auto shared = std::make_shared<guest>(alive, 11, copies);
			{
				auto eng = make_engine();
				stdlib::register_all(eng);
				dynamic_binder<guest>(*eng, "Guest").method("get", &guest::get).method("set", &guest::set);
				dynamic_binder<moving_guest>(*eng, "MovingGuest").method("get", &moving_guest::get);
				eng->add_function("known", [&alive](const guest& a_guest) { return std::find(alive.begin(), alive.end(), &a_guest) != alive.end(); });
				eng->add_function("known_moving", [&alive](const moving_guest& a_guest) { return std::find(alive.begin(), alive.end(), &a_guest) != alive.end(); });
				const auto constant = [&](int64_t a_n) -> const guest { return guest(alive, a_n, copies); };

				eng->add_global("temporary", guest(alive, 1, copies));
				eng->add_global("part", guest_room{guest(alive, 2, copies)}.first);
				eng->add_global("moving", moving_guest(alive, 3, copies));
				eng->add_global("made", eng->make_value(guest(alive, 4, copies)));
				const int64_t copies_of_temporaries = copies;
				eng->add_global("constant", constant(5));
				{
					guest gone(alive, 6, copies);
					const guest gone_constant(alive, 7, copies);
					eng->add_global("gone", gone);
					eng->add_global("gone_constant", gone_constant);
					gone.set(60);
				}
				const int64_t copies_in_all = copies;
				eng->add_global("several", std::vector<guest>(2, bound));
				eng->add_global_ref("bound", bound);
				eng->add_global("shared", shared);

				check_eq(std::string("true true true true true true true true"), eng->execute(
					"`${known(temporary)} ${known(part)} ${known_moving(moving)} ${known(made)} ${known(constant)} ${known(gone)} ${known(gone_constant)} ${known(several[1])}`").to_string());
				check_eq(std::string("1 2 3 4 5 6 7 10"), eng->execute(
					"`${temporary.get()} ${part.get()} ${moving.get()} ${made.get()} ${constant.get()} ${gone.get()} ${gone_constant.get()} ${several[1].get()}`").to_string());
				check_eq(int64_t{0}, copies_of_temporaries, "a temporary moves");
				check_eq(int64_t{3}, copies_in_all, "a const temporary and two named objects are copied once each");
				eng->execute("bound.set(100); shared.set(110); several[0].set(5);");
				check_eq(int64_t{100}, bound.get(), "add_global_ref binds");
				check_eq(int64_t{110}, shared->get(), "a shared_ptr shares");
			}
			check_eq(size_t{2}, alive.size(), "the engine ends its own");
		});

		test("a_value_declaration_takes_the_object_a_host_function_returns_alone", [this]() {
			check_eq(std::string("1 | +1 use ~1 after | "), run("int f() { Solo a = make_solo(1); mark(\"use\"); return a.get(); } int r = f(); mark(\"after\"); r"));
			check_eq(std::string("2 | +2 use ~2 | "), run("int f() { Twin a = make_twin(2); mark(\"use\"); return a.get(); } f()"));
			check_eq(std::string("3 | +3 | ~3"), run("Solo top = make_solo(3); top.get()"));
			check_eq(std::string("4 | +4 | ~4"), run("Twin top = make_twin(4); top.get()"));
		});

		test("a_value_declaration_copies_an_object_the_host_still_holds", [this]() {
			check_eq(std::string("2 | +2 copy2 ~22 | "), run("int f() { Twin a = kept_twin(2); a.set(22); return kept_twin_n(0); } f()"));
			check_eq(std::string("60 | copy60 ~61 | "), run("int f() { Twin a = member_twin(); a.set(61); return member_twin().get(); } f()"));
			check_eq(std::string("80 | copy80 ~81 | "), run("int f() { Twin a = twin_ref(); a.set(81); return twin_ref().get(); } f()"));
			check_eq(solo_still_held() + " | +2 | ", run("Solo a = kept_solo(2);"));
			check_eq(solo_still_held() + " |  | ", run("int f() { Solo a = member_solo(); return a.get(); } f()"));
			check_eq(solo_not_copyable() + " |  | ", run("int f() { Solo a = solo_ref(); return a.get(); } f()"));
		});

		test("auto_var_and_shared_ptr_keep_the_handle_a_host_function_returns", [this]() {
			check_eq(std::string("22 | +2 | "), run("int f() { auto a = kept_twin(2); a.set(22); return kept_twin_n(0); } f()"));
			check_eq(std::string("23 | +2 | "), run("int f() { var a = kept_twin(2); a.set(23); return kept_twin_n(0); } f()"));
			check_eq(std::string("24 | +2 | "), run("int f() { shared_ptr<Twin> a = kept_twin(2); a.set(24); return kept_twin_n(0); } f()"));
			check_eq(std::string("6 | +6 use ~6 | "), run("int f() { shared_ptr<Solo> d = make_solo(6); mark(\"use\"); return d.get(); } f()"));
		});

		test("an_assignment_takes_and_copies_as_a_declaration_does", [this]() {
			check_eq(std::string("3 | +3 use ~3 | "), run("int f() { Solo c; c = make_solo(3); mark(\"use\"); return c.get(); } f()"));
			check_eq(std::string("3 | +3 | ~3"), run("Solo c; c = make_solo(3); c.get()"));
			check_eq(std::string("3 | +3 use ~3 | "), run("int f() { Twin c; c = make_twin(3); mark(\"use\"); return c.get(); } f()"));
			check_eq(std::string("3 | +3 copy3 ~33 | "), run("int f() { Twin c; c = kept_twin(3); c.set(33); return kept_twin_n(0); } f()"));
			check_eq(std::string("3 | +3 copy3 | ~33"), run("Twin c; c = kept_twin(3); c.set(33); kept_twin_n(0)"));
			check_eq(std::string("80 | copy80 ~81 | "), run("int f() { Twin c; c = twin_ref(); c.set(81); return twin_ref().get(); } f()"));
			check_eq(std::string("80 | copy80 | ~81"), run("Twin c; c = twin_ref(); c.set(81); twin_ref().get()"));
			check_eq(solo_still_held() + " | +3 | ", run("int f() { Solo c; c = kept_solo(3); return c.get(); } f()"));
			check_eq(solo_still_held() + " | +3 | ", run("Solo c; c = kept_solo(3);"));
			check_eq(solo_not_copyable() + " |  | ", run("Solo c; c = solo_ref();"));
		});

		test("an_assignment_from_a_named_handle_copies_its_object", [this]() {
			check_eq(std::string("3 | +3 copy3 ~3 ~9 | "), run("int f() { Twin c; auto h = make_twin(3); c = h; c.set(9); return h.get(); } f()"));
			check_eq(std::string("3 | +3 copy3 | ~3 ~9"), run("Twin c; auto h = make_twin(3); c = h; c.set(9); h.get()"));
			check_eq(std::string("1 | ~P ~P | "), run(
				"class P { int v = 1; ~P() { mark(\"~P\"); } } int f() { P c; shared_ptr<P> h = make_shared<P>(); c = h; c.v = 9; return h.v; } f()"));
		});

		test("a_value_slot_given_a_handle_holds_a_value_afterwards", [this]() {
			check_eq(std::string("3 | +3 copy3 ~5 ~3 | "), run("int f() { Twin c; c = make_twin(3); auto e = c; e.set(5); return c.get(); } f()"));
			check_eq(std::string("3 | +3 copy3 copy3 | ~5 ~33"), run("Twin c; c = kept_twin(3); auto e = c; e.set(5); c.set(33); 3"));
			check_eq(std::string("3 | +3 copy3 ~5 ~3 | "), run("int f() { Twin c = make_twin(3); var e = c; e.set(5); return c.get(); } f()"));
		});

		test("a_by_value_parameter_takes_a_sole_result_and_copies_a_held_one", [this]() {
			check_eq(std::string("4 | +4 in ~4 after | "), run("int f(Solo p) { mark(\"in\"); return p.get(); } int r = f(make_solo(4)); mark(\"after\"); r"));
			check_eq(std::string("4 | +4 in ~4 after | "), run("int f(Twin p) { mark(\"in\"); return p.get(); } int r = f(make_twin(4)); mark(\"after\"); r"));
			check_eq(std::string("49 | +5 copy5 ~44 | "), run("int f(Twin p) { p.set(44); return p.get(); } f(kept_twin(5)) + kept_twin_n(0)"));
			check_eq(std::string("81 | copy80 ~1 | "), run("int f(Twin p) { p.set(1); return twin_ref().get() + p.get(); } f(twin_ref())"));
			check_eq(solo_still_held() + " | +5 | ", run("int f(Solo p) { return p.get(); } f(kept_solo(5))"));
		});

		test("a_by_value_class_parameter_copies_a_handle_another_holds", [this]() {
			const std::string p = "class P { int v = 1; P() {} P(const P& o) { v = o.v; mark(\"copy\"); } } shared_ptr<P> g = make_shared<P>(); shared_ptr<P> give() { return g; } ";
			check_eq(std::string("1 | copy | "), run(p + "int f(P q) { q.v = 9; return g.v; } f(give())"));
			check_eq(std::string("1 | copy | "), run(p + "int f(P q) { q.v = 9; return g.v; } f(g)"));
			check_eq(std::string("9 |  | "), run(p + "int f(P q) { q.v = 9; return q.v; } f(make_shared<P>())"));
			check_eq(std::string("1 | copy | "), run(p + "int f(P q) { q.v = 9; return g.v; } shared_ptr<P> h = g; f(h)"));
		});

		test("a_coroutine_parameter_takes_and_copies_as_a_call_parameter_does", [this]() {
			check_eq(std::string("4 | +4 use ~4 | "), run("coroutine gen(Twin p) { yield p.get(); } int f() { auto c = gen(make_twin(4)); int r = c.next(); mark(\"use\"); return r; } f()"));
			check_eq(std::string("5 | +5 copy5 use ~44 | "), run("coroutine gen(Twin p) { p.set(44); yield kept_twin_n(0); } int f() { auto c = gen(kept_twin(5)); int r = c.next(); mark(\"use\"); return r; } f()"));
			const std::string p = "class P { int v = 1; P() {} P(const P& o) { v = o.v; mark(\"copy\"); } } shared_ptr<P> g = make_shared<P>(); ";
			check_eq(std::string("9 |  | "), run(p + "coroutine gen(P q) { q.v = 9; yield q.v; } auto c = gen(make_shared<P>()); c.next()"));
			check_eq(std::string("1 | copy | "), run(p + "coroutine gen(P q) { q.v = 9; yield g.v; } auto c = gen(g); c.next()"));
		});

		test("a_class_value_element_copies_a_handle_the_host_holds", [this]() {
			check_eq(std::string("3 | +1 copy1 ~1 +3 copy3 ~1 | ~9"), run("array<Twin> xs = [make_twin(1)]; xs[0] = kept_twin(3); xs[0].set(9); kept_twin_n(0)"));
			check_eq(std::string("3 | +3 copy3 | ~9"), run("array<Twin> xs; xs.push(kept_twin(3)); xs[0].set(9); kept_twin_n(0)"));
		});

		test("a_by_value_return_takes_a_result_and_a_local_and_copies_a_member_or_a_global", [this]() {
			check_eq(std::string("7 | +7 ~7 | "), run("Twin mk() { return make_twin(7); } int f() { Twin a = mk(); return a.get(); } f()"));
			check_eq(std::string("8 | +8 ~8 | "), run("Twin mk() { Twin s = make_twin(8); return s; } int f() { Twin a = mk(); return a.get(); } f()"));
			check_eq(std::string("7 | +7 ~7 | "), run("Solo mk() { return make_solo(7); } int f() { Solo a = mk(); return a.get(); } f()"));
			check_eq(std::string("8 | +8 ~8 | "), run("Solo mk() { Solo s = make_solo(8); return s; } int f() { Solo a = mk(); return a.get(); } f()"));
			check_eq(std::string("9 | +9 copy9 ~1 ~9 | "), run("class Box { Twin s = make_twin(9); Twin take() { return s; } } int f() { Box b; Twin a = b.take(); a.set(1); return b.s.get(); } f()"));
			check_eq(std::string("10 | +10 copy10 ~1 | ~10"), run("Twin g = make_twin(10); Twin give() { return g; } int f() { Twin a = give(); a.set(1); return g.get(); } f()"));
			check_eq(std::string("3 | +3 copy3 ~9 | "), run("Twin give() { return kept_twin(3); } int f() { Twin a = give(); a.set(9); return kept_twin_n(0); } f()"));
			check_eq(std::string("80 | copy80 ~9 | "), run("Twin give() { return twin_ref(); } int f() { Twin a = give(); a.set(9); return twin_ref().get(); } f()"));
		});

		test("a_class_value_field_takes_a_sole_result_and_copies_a_held_one", [this]() {
			check_eq(std::string("9 | +9 use ~9 | "), run("class Box { Twin s = make_twin(9); } int f() { Box b; mark(\"use\"); return b.s.get(); } f()"));
			check_eq(std::string("3 | +3 copy3 ~9 | "), run("class Hold { Twin t; } int f() { Hold h; h.t = kept_twin(3); h.t.set(9); return kept_twin_n(0); } f()"));
			check_eq(std::string("3 | +3 copy3 | ~9"), run("class Hold { Twin t; } Hold h; h.t = kept_twin(3); h.t.set(9); kept_twin_n(0)"));
			check_eq(std::string("4 | +4 use ~4 | "), run("class Hold { Twin t; } int f() { Hold h; h.t = make_twin(4); mark(\"use\"); return h.t.get(); } f()"));
			check_eq(std::string("80 | copy80 ~9 | "), run("class Hold { Twin t; } int f() { Hold h; h.t = twin_ref(); h.t.set(9); return twin_ref().get(); } f()"));
			check_eq(std::string("9 | +9 copy9 ~1 | "), run("class Box { Twin s = kept_twin(9); } int f() { Box b; b.s.set(1); return kept_twin_n(0); } f()"));
			check_eq(std::string("3 | +3 copy3 ~9 | "), run("class Hold { Twin t; void put() { t = kept_twin(3); } } int f() { Hold h; h.put(); h.t.set(9); return kept_twin_n(0); } f()"));
			check_eq(std::string("3 | +3 copy3 ~9 | "), run("class Hold { Twin t; void put() { this.t = kept_twin(3); } } int f() { Hold h; h.put(); h.t.set(9); return kept_twin_n(0); } f()"));
			check_eq(solo_still_held() + " | +3 | ", run("class Hold { Solo t; } int f() { Hold h; h.t = kept_solo(3); return 0; } f()"));
		});

		test("the_checker_refuses_a_copy_of_a_named_object_that_cannot_be_copied", [this]() {
			const std::string declared = "Solo a = make_solo(1); ";
			check_eq(refused_copy("a", "Solo"), load_errors(declared + "Solo b = a;"));
			check_eq(refused_copy("a", "Solo"), load_errors(declared + "auto b = a;"));
			check_eq(refused_copy("a", "Solo"), load_errors(declared + "var b = a;"));
			check_eq(refused_copy("a", "Solo"), load_errors(declared + "void f(Solo p) {} f(a);"));
			check_eq(refused_copy("a", "Solo"), load_errors(declared + "Solo c = make_solo(2); c = a;"));
			check_eq(refused_copy("h", "Solo"), load_errors("shared_ptr<Solo> h = make_solo(1); Solo b = h;"));
			check_eq(refused_copy("s", "Solo"), load_errors("class Box { Solo s = make_solo(9); Solo take() { return s; } }"));
			check_eq(refused_copy("g", "Solo"), load_errors("Solo g = make_solo(10); Solo give() { return g; }"));
			check_eq(std::string("cannot copy 'a': it is an instance of nocopy class 'N'; bind a reference (N&) or share it (shared_ptr<N>)\n"),
				load_errors("nocopy class N { int v = 1; } N a; N b = a;"));
			check_eq(std::string("cannot copy 'a': it is an instance of nocopy class 'D'; bind a reference (D&) or share it (shared_ptr<D>)\n"),
				load_errors("nocopy class N { int v = 1; } class D : N {} D a; auto b = a;"));
			check_eq(std::string("cannot copy 'a': it is an instance of nocopy class 'S'; bind a reference (S&) or share it (shared_ptr<S>)\n"),
				load_errors("class S : Solo {} S a = S(); var b = a;"));
		});

		test("the_checker_accepts_what_takes_binds_or_shares_an_object_that_cannot_be_copied", [this]() {
			check_eq(std::string(), load_errors(R"(
				Solo a = make_solo(1);
				Solo& r = a;
				const Solo& cr = a;
				Solo b = make_solo(2);
				void by_reference(Solo& p) {}
				by_reference(a);
				int by_value(Solo p) { return p.get(); }
				by_value(make_solo(3));
				Solo local() { Solo s = make_solo(4); return s; }
				Solo result() { return make_solo(5); }
				Solo c = local();
				c = result();
				auto h = make_solo(6);
				auto h2 = h;
				shared_ptr<Solo> s = make_solo(7);
				shared_ptr<Solo> s2 = s;
				nocopy class N { int v = 1; }
				N made() { return N(); }
				N n = made();
				N& nr = n;
			)"));
		});
	}
};

}

using host_result_object_tests = jai::foundry::tests::host_result_object_tests;
FOUNDRY_REGISTER(host_result_object_tests)
