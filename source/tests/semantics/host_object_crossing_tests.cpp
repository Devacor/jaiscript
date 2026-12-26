// A bound object crossing the boundary is copied only where a name, a slot or a handle holds it: a host call's result, a construction
// and any other temporary move, as C++ moves them. Each crossing's copy and move constructions and assignments, counted
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <memory>
#include <string>
#include <utility>

namespace host_object_crossing {

struct Counted {
	static inline int copies = 0;
	static inline int moves = 0;
	int64_t x = 0;
	Counted() = default;
	explicit Counted(int64_t a_x) : x(a_x) {}
	Counted(const Counted& a_other) : x(a_other.x) { ++copies; }
	Counted(Counted&& a_other) noexcept : x(a_other.x) { ++moves; }
	Counted& operator=(const Counted& a_other) { x = a_other.x; ++copies; return *this; }
	Counted& operator=(Counted&& a_other) noexcept { x = a_other.x; ++moves; return *this; }
};

struct Holder {
	Counted inner;
	Counted copy_inner() const { return inner; }
};

struct Token {
	int64_t id = 0;
	explicit Token(int64_t a_id) : id(a_id) {}
	Token(Token&&) noexcept = default;
	Token& operator=(Token&&) noexcept = default;
	Token(const Token&) = delete;
	Token& operator=(const Token&) = delete;
};

}

namespace jai::foundry::tests {

class host_object_crossing_tests : public suite {
public:
	host_object_crossing_tests() : suite("Host Object Crossings") {}

	std::shared_ptr<engine> bound() {
		using namespace host_object_crossing;
		auto result = make_engine();
		jai::stdlib::register_all(result);
		dynamic_binder<Counted>(*result, "Counted").constructor<>().constructor<int64_t>().property("x", &Counted::x).build();
		dynamic_binder<Holder>(*result, "Holder").constructor<>().property("inner", &Holder::inner).method("copy_inner", &Holder::copy_inner).build();
		dynamic_binder<Token>(*result, "Token").constructor<int64_t>().property("id", &Token::id).build();
		result->add_function("make", [](int64_t a_x) { return Counted(a_x); });
		result->add_function("take", [](Counted a_c) { return a_c.x; });
		result->add_function("take_ref", [](const Counted& a_c) { return a_c.x; });
		result->add_function("mint", [](int64_t a_id) { return Token(a_id); });
		result->add_function("spend", [](Token a_t) { return a_t.id; });
		return result;
	}

	// the copies and moves one statement makes after the prelude
	std::string counts(const std::string& a_prelude, const std::string& a_statement) {
		auto eng = bound();
		eng->execute(a_prelude);
		host_object_crossing::Counted::copies = 0;
		host_object_crossing::Counted::moves = 0;
		eng->execute(a_statement);
		return "c" + std::to_string(host_object_crossing::Counted::copies) + " m" + std::to_string(host_object_crossing::Counted::moves);
	}

	void check_rows(const std::string& a_prelude, std::initializer_list<std::pair<const char*, const char*>> a_rows) {
		std::string expected;
		std::string actual;
		for (const auto& [statement, made] : a_rows) {
			expected += std::string(statement) + " " + made + "\n";
			actual += std::string(statement) + " " + counts(a_prelude, statement) + "\n";
		}
		check_eq(expected, actual, "each statement's copies and moves");
	}

	void forge_tests() override {
		test("a_crossing_copies_only_what_a_name_a_slot_or_a_handle_holds", [this]() {
			check_rows(R"(
				class Box { Counted c = Counted(1); }
				Counted named = Counted(1);
				array<Counted> a = [Counted(1)];
				Holder h;
				Box box;
				int got = 0;
				int local_take() { Counted local = Counted(4); return take(local); }
			)", {
				{"make(2);", "c0 m1"},
				{"Counted d = make(2);", "c0 m1"},
				{"got = take(make(2));", "c0 m2"},
				{"got = take(Counted(3));", "c0 m1"},
				{"got = take(named);", "c1 m0"},
				{"got = take_ref(named);", "c0 m0"},
				{"got = take(a[0]);", "c1 m0"},
				{"got = take(box.c);", "c1 m0"},
				{"got = local_take();", "c1 m0"},
				{"a[0] = make(2);", "c0 m1"},
				{"a[0] = Counted(3);", "c0 m0"},
				{"a.push(make(2));", "c0 m1"},
				{"a.push(Counted(3));", "c0 m0"},
				{"a.push(named);", "c1 m0"},
				{"h.inner = make(2);", "c0 m2"},
				{"h.inner = Counted(3);", "c0 m1"},
				{"h.inner = named;", "c1 m1"},
				{"Counted d = h.copy_inner();", "c1 m1"},
			});
		});

		test("a_script_class_over_a_bound_class_moves_as_a_temporary_and_copies_when_named", [this]() {
			check_rows(R"(
				class Tagged : Counted { int tag = 1; }
				Tagged named = Tagged();
				array<Tagged> tags;
				int got = 0;
			)", {
				{"got = take(Tagged());", "c0 m1"},
				{"got = take(named);", "c1 m0"},
				{"tags.push(Tagged());", "c0 m0"},
				{"tags.push(named);", "c1 m0"},
			});
			check_rows(R"(
				class Tagged : Counted { int tag = 1; }
				class Mourned : Counted { ~Mourned() {} }
				int got = 0;
			)", {
				{"got = take(Tagged());", "c0 m1"},
				{"got = take(Mourned());", "c1 m0"},
			});
		});

		test("a_type_with_no_copy_constructor_is_returned_and_passed_as_a_temporary", [this]() {
			auto eng = bound();
			check_eq((int64_t)7, eng->execute("Token t = mint(7); t.id").as_int(), "a host result of a move-only type is the script's object");
			check_eq((int64_t)8, eng->execute("spend(mint(8))").as_int(), "a host result passes by value");
			check_eq((int64_t)9, eng->execute("spend(Token(9))").as_int(), "a construction passes by value");
			std::string refused;
			try {
				eng->execute("spend(t)");
			} catch (const std::exception& e) {
				refused = e.what();
			}
			check_eq(std::string("Cannot copy C++ object of type 'Token': the type is not copy-constructible. Hold it by reference (auto&/var&) or share it "
			                     "(shared_ptr<Token>)."), refused, "a named object is not copied");
			check_eq((int64_t)7, eng->execute("t.id").as_int(), "the refused argument keeps its object");
		});
	}
};

}

using host_object_crossing_tests = jai::foundry::tests::host_object_crossing_tests;
FOUNDRY_REGISTER(host_object_crossing_tests)
