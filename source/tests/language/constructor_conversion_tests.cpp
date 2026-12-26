/**
 * @file constructor_conversion_tests.cpp
 * @brief Comprehensive tests for JaiScript type conversion system
 *
 * These tests cover:
 * - Inbound conversions via single-argument constructors (script and C++)
 * - Outbound conversions via to_X() methods (to_int, to_float, to_string, to_bool, to_char)
 * - Inheritance-based no-copy compatibility for refs and shared_ptr
 * - Conversion priority resolution
 * - Error handling when no conversion exists
 * - Hot-reload behavior
 * - Edge cases (null, self-conversion, chained conversions, etc.)
 *
 * Valid JaiScript syntax for declarations:
 *   var w = Wrapper(42);       // dynamic typed, explicit construction
 *   auto w = Wrapper(42);      // strongly typed, explicit construction
 *   Wrapper w = Wrapper(42);   // typed variable, explicit construction
 *   Wrapper w{42};             // C++ style brace initialization
 *
 * Class field syntax:
 *   int x = 0;                 // type name = default;
 *
 * Implicit conversions happen in:
 *   - Function parameters: def foo(Wrapper w) called as foo(42)
 *   - Assignment to typed variables: Wrapper w; w = 42;
 *   - Return statements: def make(): Wrapper { return 42; }
 */

#include <jaiscript/jaiscript.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/testing/foundry.hpp>
#include <cmath>
#include <variant>
#include <vector>
#include "../case_table.hpp"

namespace jai::foundry::tests {

// ============================================================================
// Test C++ types for conversion testing
// ============================================================================

struct Point2D {
    float x = 0.0f;
    float y = 0.0f;

    Point2D() = default;
    Point2D(float x_, float y_) : x(x_), y(y_) {}
    explicit Point2D(float scalar) : x(scalar), y(scalar) {}
    explicit Point2D(int scalar) : x(static_cast<float>(scalar)), y(static_cast<float>(scalar)) {}

    float magnitude() const { return std::sqrt(x*x + y*y); }
};

struct Point3D {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Point3D() = default;
    Point3D(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    explicit Point3D(const Point2D& p) : x(p.x), y(p.y), z(0.0f) {}

    float magnitude() const { return std::sqrt(x*x + y*y + z*z); }
};

struct Color {
    int r = 0, g = 0, b = 0;

    Color() = default;
    Color(int r_, int g_, int b_) : r(r_), g(g_), b(b_) {}
    explicit Color(int gray) : r(gray), g(gray), b(gray) {}
    explicit Color(const std::string& hex) {
        if (hex.size() >= 6) {
            r = std::stoi(hex.substr(0, 2), nullptr, 16);
            g = std::stoi(hex.substr(2, 2), nullptr, 16);
            b = std::stoi(hex.substr(4, 2), nullptr, 16);
        }
    }

    int to_int() const { return (r << 16) | (g << 8) | b; }
    std::string to_string() const {
        char buf[8];
        snprintf(buf, sizeof(buf), "%02X%02X%02X", r, g, b);
        return std::string(buf);
    }
    bool to_bool() const { return r != 0 || g != 0 || b != 0; }
};

struct BaseEntity {
    int id = 0;
    std::string name;

    BaseEntity() = default;
    BaseEntity(int id_, const std::string& name_) : id(id_), name(name_) {}

    virtual ~BaseEntity() = default;
    virtual std::string type_name() const { return "BaseEntity"; }
};

struct DerivedEntity : BaseEntity {
    float health = 100.0f;

    DerivedEntity() = default;
    DerivedEntity(int id_, const std::string& name_, float health_)
        : BaseEntity(id_, name_), health(health_) {}

    std::string type_name() const override { return "DerivedEntity"; }
};

struct Temperature {
    float celsius = 0.0f;

    Temperature() = default;
    explicit Temperature(float c) : celsius(c) {}
    explicit Temperature(int c) : celsius(static_cast<float>(c)) {}

    float to_fahrenheit() const { return celsius * 9.0f / 5.0f + 32.0f; }
    float to_float() const { return celsius; }
    int to_int() const { return static_cast<int>(celsius); }
    std::string to_string() const { return std::to_string(celsius) + "C"; }
    bool to_bool() const { return celsius != 0.0f; }
};

struct conversion_read_case {
    const char* code;
    const char* read;
    std::variant<script_int, double, std::string> expected;
    void (*bind)(engine&) = nullptr;
};

// Each case runs code on a fresh engine (after bind, if any) and reads one value back: an int, a float within 0.001, or a string.
void check_conversion_reads(const std::vector<conversion_read_case>& a_cases) {
    check_each(a_cases, [](const conversion_read_case& c) {
        auto eng = make_engine();
        if (c.bind) { c.bind(*eng); }
        eng->execute(c.code);
        auto value = eng->execute(c.read);
        if (const auto* i = std::get_if<script_int>(&c.expected)) {
            check_eq(value.as<script_int>(), *i);
        } else if (const auto* f = std::get_if<double>(&c.expected)) {
            check(std::abs(value.as<script_float>() - *f) < 0.001);
        } else {
            check_eq(value.as<std::string>(), std::get<std::string>(c.expected));
        }
    });
}

// ============================================================================
// Test Suite
// ============================================================================

class constructor_conversion_tests : public foundry::suite {
public:
    constructor_conversion_tests() : suite("constructor_conversions") {}

    void forge_tests() override {

        test("explicit_construction_calls_and_brace_initializes", [&]() {
            check_conversion_reads({
                {R"(
                class Wrapper {
                    int value = 0;
                    int mult = 0;

                    Wrapper(int x, int y) {
                        this.value = x;
                        this.mult = y;
                    }
                }

                auto w = Wrapper(42, 2);
                )", "w.value", script_int{42}},
                {R"(
                class Wrapper {
                    int value = 0;

                    Wrapper(int x) {
                        this.value = x;
                    }
                }

                Wrapper w{42};
                )", "w.value", script_int{42}},
            });
        });

        test("a_one_argument_constructor_converts_at_parameters_typed_assignments_and_returns", [&]() {
            check_conversion_reads({
                {R"(
                class Wrapper {
                    int value = 0;

                    Wrapper(int x) {
                        this.value = x;
                    }
                }

                auto process(Wrapper w) -> int {
                    return w.value * 2;
                }

                var result = process(21);
                )", "result", script_int{42}},
                {R"(
                class Label {
                    string text = "";

                    Label(string s) {
                        this.text = s;
                    }
                }

                auto get_length(Label l) -> int {
                    return l.text.length();
                }

                var result = get_length("Hello");
                )", "result", script_int{5}},
                {R"(
                class Percentage {
                    float value = 0.0;

                    Percentage(float f) {
                        this.value = f;
                    }
                }

                auto scale(Percentage p) -> float {
                    return p.value * 100.0;
                }

                var result = scale(0.75);
                )", "result", 75.0},
                {R"(
                class SourceType {
                    int x = 10;
                    int y = 20;
                }

                class TargetType {
                    int sum = 0;

                    TargetType(SourceType src) {
                        this.sum = src.x + src.y;
                    }
                }

                auto get_sum(TargetType t) -> int {
                    return t.sum;
                }

                var src = SourceType();
                var result = get_sum(src);
                )", "result", script_int{30}},
                {R"(
                class Wrapper {
                    int value = 0;

                    Wrapper(int x) {
                        this.value = x;
                    }
                }

                Wrapper w = Wrapper(0);
                w = 42;
                )", "w.value", script_int{42}},
                {R"(
                class Label {
                    string text = "";

                    Label(string s) {
                        this.text = s;
                    }
                }

                Label lbl = Label("");
                lbl = "Hello World";
                )", "lbl.text", std::string("Hello World")},
                {R"(
                class Wrapper {
                    int value = 0;

                    Wrapper(int x) {
                        this.value = x;
                    }
                }

                auto make_wrapper() -> Wrapper {
                    return 42;
                }

                auto w = make_wrapper();
                )", "w.value", script_int{42}},
                {R"(
                class SourceType {
                    int x = 10;
                    int y = 20;
                }

                class TargetType {
                    int sum = 0;

                    TargetType(SourceType src) {
                        this.sum = src.x + src.y;
                    }
                }

                auto convert() -> TargetType {
                    var s = SourceType();
                    return s;
                }

                auto t = convert();
                )", "t.sum", script_int{30}},
            });
        });

        test("a_to_x_method_converts_a_script_object_outbound", [&]() {
            check_conversion_reads({
                {R"(
                class Counter {
                    int count = 42;

                    int to_int() {
                        return this.count;
                    }
                }

                auto double_it(int x) -> int {
                    return x * 2;
                }

                var counter = Counter();
                var result = double_it(counter);
                )", "result", script_int{84}},
                {R"(
                class Measurement {
                    float value = 3.14;

                    float to_float() {
                        return this.value;
                    }
                }

                auto add_one(float f) -> float {
                    return f + 1.0;
                }

                var m = Measurement();
                var result = add_one(m);
                )", "result", 4.14},
                {R"(
                class Person {
                    string name = "Alice";

                    string to_string() {
                        return "Person: " + this.name;
                    }
                }

                auto greet(string s) -> string {
                    return "Hello, " + s;
                }

                var p = Person();
                var result = greet(p);
                )", "result", std::string("Hello, Person: Alice")},
                {R"(
                class Truthy {
                    bool is_truthy = true;

                    bool to_bool() {
                        return this.is_truthy;
                    }
                }

                class Falsy {
                    bool to_bool() {
                        return false;
                    }
                }

                var truthy = Truthy();
                var falsy = Falsy();
                var truthy_result = "not set";
                var falsy_result = "not set";

                if (truthy) {
                    truthy_result = "truthy branch";
                } else {
                    truthy_result = "falsy branch";
                }

                if (falsy) {
                    falsy_result = "truthy branch";
                } else {
                    falsy_result = "falsy branch";
                }
                )", "truthy_result", std::string("truthy branch")},
                {R"(
                class Truthy {
                    bool is_truthy = true;

                    bool to_bool() {
                        return this.is_truthy;
                    }
                }

                class Falsy {
                    bool to_bool() {
                        return false;
                    }
                }

                var truthy = Truthy();
                var falsy = Falsy();
                var truthy_result = "not set";
                var falsy_result = "not set";

                if (truthy) {
                    truthy_result = "truthy branch";
                } else {
                    truthy_result = "falsy branch";
                }

                if (falsy) {
                    falsy_result = "truthy branch";
                } else {
                    falsy_result = "falsy branch";
                }
                )", "falsy_result", std::string("falsy branch")},
                {R"(
                class Version {
                    int major = 1;
                    int minor = 2;
                    int patch = 3;

                    string to_string() {
                        return `${major}.${minor}.${patch}`;
                    }
                }

                var v = Version();
                var result = `Version: ${v}`;
                )", "result", std::string("Version: 1.2.3")},
            });
        });

        test("a_bound_cpp_constructor_converts_at_a_parameter", [&]() {
            check_conversion_reads({
                {R"(
                auto get_celsius(Temperature t) -> float {
                    return t.celsius;
                }
                var result = get_celsius(25);
                )", "result", 25.0, [](engine& a_eng) {
                    dynamic_binder<Temperature>(a_eng, "Temperature")
                        .constructor<>()
                        .constructor<float>()
                        .constructor<int>()
                        .property("celsius", &Temperature::celsius)
                        .build();
                }},
                {R"(
                auto get_z(Point3D p) -> float {
                    return p.z;
                }

                var p2 = Point2D(3.0, 4.0);
                var z_val = get_z(p2);
                )", "z_val", 0.0, [](engine& a_eng) {
                    dynamic_binder<Point2D>(a_eng, "Point2D")
                        .constructor<>()
                        .constructor<float, float>()
                        .property("x", &Point2D::x)
                        .property("y", &Point2D::y)
                        .build();

                    dynamic_binder<Point3D>(a_eng, "Point3D")
                        .constructor<>()
                        .constructor<float, float, float>()
                        .constructor<Point2D>()
                        .property("x", &Point3D::x)
                        .property("y", &Point3D::y)
                        .property("z", &Point3D::z)
                        .build();
                }},
                {R"(
                auto get_red(Color c) -> int {
                    return c.r;
                }
                var red = get_red("FF8000");
                )", "red", script_int{255}, [](engine& a_eng) {
                    dynamic_binder<Color>(a_eng, "Color")
                        .constructor<>()
                        .constructor<int, int, int>()
                        .constructor<int>()
                        .constructor<std::string>()
                        .property("r", &Color::r)
                        .property("g", &Color::g)
                        .property("b", &Color::b)
                        .build();
                }},
            });
        });

        test("inheritance_ref_upcast_no_copy", [&]() {
            auto eng = make_engine();

            dynamic_binder<BaseEntity>(*eng, "BaseEntity")
                .constructor<>()
                .constructor<int, std::string>()
                .property("id", &BaseEntity::id)
                .property("name", &BaseEntity::name)
                .method("type_name", &BaseEntity::type_name)
                .build();

            dynamic_binder<DerivedEntity>(*eng, "DerivedEntity")
                .constructor<>()
                .constructor<int, std::string, float>()
                .base_class<BaseEntity>()
                .property("health", &DerivedEntity::health)
                .method("type_name", &DerivedEntity::type_name)
                .build();

            eng->execute(R"(
                auto get_type(BaseEntity& e) -> string {
                    return e.type_name();
                }

                var derived = DerivedEntity(1, "Hero", 100.0);
                var type_str = get_type(derived);
            )");

            auto type_name = eng->execute("type_str");
            check_eq(type_name.as<std::string>(), "DerivedEntity");
        });

        test("script_inheritance_base_param", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class Animal {
                    string name = "";

                    auto speak() { return "..."; }
                }

                class Dog : Animal {
                    string breed = "";

                    auto speak() override { return "Woof!"; }
                }

                auto get_sound(Animal& a) -> string {
                    return a.speak();
                }

                var dog = Dog();
                dog.name = "Rex";
                var sound = get_sound(dog);
            )");

            auto sound = eng->execute("sound");
            check_eq(sound.as<std::string>(), "Woof!");
        });

        test("null_assignment_no_conversion", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                var constructor_called = false;

                class Tracker {
                    Tracker() {
                        constructor_called = true;
                    }

                    Tracker(var x) {
                        constructor_called = true;
                    }
                }

                constructor_called = false;
                Tracker t = Tracker();
                constructor_called = false;
                var nothing = null;
                var refused = "";
                try { t = nothing; } catch (e) { refused = e; }
            )");

            auto called = eng->execute("constructor_called");
            check_eq(called.as<bool>(), false);
            check_eq(std::string("Cannot assign null to 't' (declared Tracker)"), eng->execute("refused").to_string());
        });

        test("exact_match_priority", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                var conversion_count = 0;

                class MyType {
                    int value = 0;

                    MyType(int x) {
                        conversion_count = conversion_count + 1;
                        this.value = x;
                    }
                }

                auto accept(MyType m) -> int {
                    return m.value;
                }

                var a = MyType(10);
                conversion_count = 0;
                var result = accept(a);
            )");

            auto count = eng->execute("conversion_count");
            check_eq(count.as<script_int>(), 0);
        });

        // a conversion takes one constructor step: an argument no constructor accepts, or that only a chain of them reaches, is refused
        test("an_argument_with_no_single_constructor_step_is_refused", [&]() {
            const std::pair<const char*, const char*> cases[] = {
                {R"(
                class TypeA { int a = 0; }
                class TypeB { int b = 0; }

                auto accept_b(TypeB b) -> int { return b.b; }

                var a = TypeA();
                )", "accept_b(a);"},
                {R"(
                class TypeA { int value = 1; }
                class TypeB {
                    int value = 0;
                    TypeB(TypeA a) { this.value = a.value * 2; }
                }
                class TypeC {
                    int value = 0;
                    TypeC(TypeB b) { this.value = b.value * 3; }
                }

                auto accept_c(TypeC c) -> int { return c.value; }

                var a = TypeA();
                )", "accept_c(a);"},
            };
            check_each(cases, [](const auto& c) {
                auto eng = make_engine();
                eng->execute(c.first);
                check_throws([&]() { eng->execute(c.second); });
            });
        });

        test("hot_reload_adds_conversion", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class Reloadable {
                    int value = 0;
                }

                auto accept(Reloadable r) -> int { return r.value; }
            )");

            bool threw_before = false;
            try {
                eng->execute("accept(42);");
            } catch (...) {
                threw_before = true;
            }
            check(threw_before);

            eng->execute(R"(
                class Reloadable {
                    int value = 0;

                    Reloadable(int x) {
                        this.value = x;
                    }
                }
            )");

            eng->execute("var result = accept(42);");
            auto result = eng->execute("result");
            check_eq(result.as<script_int>(), 42);
        });

        test("multiple_constructors_exact_match", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class Multi {
                    string source = "";

                    Multi(int x) {
                        this.source = "int";
                    }

                    Multi(float x) {
                        this.source = "float";
                    }

                    Multi(string x) {
                        this.source = "string";
                    }
                }

                auto get_source(Multi m) -> string { return m.source; }

                var from_int = get_source(42);
                var from_float = get_source(3.14);
                var from_string = get_source("hello");
            )");

            auto from_int = eng->execute("from_int");
            auto from_float = eng->execute("from_float");
            auto from_string = eng->execute("from_string");

            check_eq(from_int.as<std::string>(), "int");
            check_eq(from_float.as<std::string>(), "float");
            check_eq(from_string.as<std::string>(), "string");
        });

        test("conversion_preserves_value_semantics", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class Source {
                    int value = 0;
                }

                class Target {
                    int copied_value = 0;

                    Target(Source s) {
                        this.copied_value = s.value;
                    }
                }

                auto capture(Target t) -> int { return t.copied_value; }

                var src = Source();
                src.value = 42;
                var captured = capture(src);
                src.value = 100;
            )");

            auto captured = eng->execute("captured");
            check_eq(captured.as<script_int>(), 42);
        });

        test("recursive_type_conversion", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class NodeA {
                    int value = 0;
                    shared_ptr<NodeA> child = null;
                }

                class NodeB {
                    int value = 0;
                    shared_ptr<NodeB> child = null;

                    NodeB(NodeA a) {
                        this.value = a.value * 2;
                        if (a.child != null) {
                            this.child = make_shared<NodeB>(a.child);
                        }
                    }
                }

                auto get_value(NodeB b) -> int { return b.value; }

                var a1 = NodeA();
                a1.value = 1;
                var a2 = NodeA();
                a2.value = 2;
                a1.child = make_shared<NodeA>(a2);

                var b_val = get_value(a1);
            )");

            auto b_value = eng->execute("b_val");
            check_eq(b_value.as<script_int>(), 2);
            check_eq((script_int)4, eng->execute("NodeB(a1).child.value").as<script_int>());
        });

        test("conversion_with_side_effects", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                var side_effect_count = 0;

                class SideEffector {
                    int value = 0;

                    SideEffector(int x) {
                        side_effect_count = side_effect_count + 1;
                        this.value = x;
                    }
                }

                auto accept(SideEffector s) -> int { return s.value; }

                var result = accept(42);
            )");

            auto count = eng->execute("side_effect_count");
            check_eq(count.as<script_int>(), 1);
        });

        test("conversion_exception_handling", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class Validator {
                    int value = 0;

                    Validator(int x) {
                        if (x < 0) {
                            throw "Negative values not allowed";
                        }
                        this.value = x;
                    }
                }

                auto accept(Validator v) -> int { return v.value; }
            )");

            eng->execute("var v1 = accept(42);");
            auto v1_value = eng->execute("v1");
            check_eq(v1_value.as<script_int>(), 42);

            bool threw = false;
            try {
                eng->execute("accept(-1);");
            } catch (...) {
                threw = true;
            }
            check(threw);
        });

        test("bidirectional_conversion", [&]() {
            auto eng = make_engine();

            eng->execute(R"(
                class Celsius {
                    float temp = 0.0;

                    Celsius(float t) {
                        this.temp = t;
                    }
                }

                class Fahrenheit {
                    float temp = 0.0;

                    Fahrenheit(float t) {
                        this.temp = t;
                    }

                    Fahrenheit(Celsius c) {
                        this.temp = c.temp * 9.0 / 5.0 + 32.0;
                    }
                }

                auto get_fahrenheit(Fahrenheit f) -> float {
                    return f.temp;
                }

                var c = Celsius(100.0);
                var f_temp = get_fahrenheit(c);
            )");

            auto f_temp = eng->execute("f_temp");
            check(std::abs(f_temp.as<script_float>() - 212.0) < 0.1);
        });

        // A defaulted-parameter constructor is NOT a converting
        // constructor - a deliberate C++ divergence for more control.
        // The idiom pair replaces C++'s explicit keyword: conversion is opted INTO
        // with a true one-parameter (delegating) overload, and opted OUT OF with a
        // defaulted sentinel parameter.

        test("defaulted_ctor_is_not_a_converting_ctor", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class Money {
                    int amount = 0;
                    int cents = 0;
                    Money(int amount, int cents = 0) { this.amount = amount; this.cents = cents; }
                }
                function pay(Money m) -> int { return m.amount; }
            )");
            // explicit construction through the arity window always works
            check_eq(eng->execute("Money(5).amount").as<int>(), 5);
            check_eq(eng->execute("Money(5, 25).cents").as<int>(), 25);
            // implicit conversion shapes: ERROR (typed param + typed decl)
            check_throws([&]() { eng->execute("pay(5);"); });
            check_throws([&]() { eng->execute("Money m = 5;"); });
        });

        test("delegating_one_param_overload_opts_into_conversion", [&]() {
            auto eng = make_engine();
            eng->execute(R"(
                class Money {
                    int amount = 0;
                    int cents = 0;
                    Money(int amount, int cents = 0) { this.amount = amount; this.cents = cents; }
                    Money(int _amount) : this(_amount, 0) {}
                }
                function pay(Money m) -> int { return m.amount; }
            )");
            check_eq(eng->execute("pay(5)").as<int>(), 5);                    // param converts
            check_eq(eng->execute("Money m = 7; m.amount").as<int>(), 7);     // decl converts
            check_eq(eng->execute("Money(9, 50).cents").as<int>(), 50);       // explicit intact
            // direct Money(5): the true 1-param ctor wins the fewest-defaults tie,
            // delegates this(5, 0) - cents filled explicitly by the delegation
            check_eq(eng->execute("Money(5).cents").as<int>(), 0);
        });

        test("defaulted_sentinel_param_opts_out_of_conversion", [&]() {
            // The opt-OUT direction: an explicitly-1-arg-callable ctor that must NOT
            // convert gains a dummy defaulted param - callable as
            // Money(3.5) via the defaults machinery, invisible to conversion.
            auto eng = make_engine();
            eng->execute(R"(
                class Money {
                    float amount = 0.0;
                    Money(float _amount, int _ignored = 0) { amount = _amount; }
                }
                function pay(Money m) -> float { return m.amount; }
            )");
            auto explicit_ok = eng->execute("Money(3.5).amount");
            check(std::abs(explicit_ok.as<script_float>() - 3.5) < 0.0001);
            check_throws([&]() { eng->execute("pay(3.5);"); });      // no implicit float->Money
            check_throws([&]() { eng->execute("Money m = 3.5;"); });
        });

        test("a_constructor_converts_whatever_its_parameter_takes_at_every_typed_slot", [&]() {
            struct source_kind { const char* name; const char* declarations; const char* parameter; const char* value; };
            const std::string program = R"(string log = "";
class B { PARAM f; int k = 0; B(PARAM x) { f = x; k = 1; } B(int a, int b) { k = 2; } }
class H { B b = B(1, 2); B c = VALUE; }
class M { M() {} M(B b, int z) { log += `${b.k}`; } void m(B b) { log += `${b.k}`; } }
void by(B b) { log += `${b.k}`; }
void byc(const B& b) { log += `${b.k}`; }
B given(var v) { return v; }
B typed(PARAM v) { return v; }
void run() {
    PARAM t = VALUE;
    var v = VALUE;
    B a = VALUE; log += `${a.k}`;
    B b = t; log += `${b.k}`;
    B c = v; log += `${c.k}`;
    const B& r = VALUE; log += `${r.k}`;
    const B& s = t; log += `${s.k}`;
    B d(1, 2); d = VALUE; log += `${d.k}`;
    B e(1, 2); e = v; log += `${e.k}`;
    by(VALUE); by(t); by(v);
    byc(VALUE); byc(t); byc(v);
    B f = given(v); log += `${f.k}`;
    B g = typed(t); log += `${g.k}`;
    H h; log += `${h.c.k}`; h.b = t; log += `${h.b.k}`;
    M m(v, 1); m.m(t);
    B w = cast<B>(v); log += `${w.k}`;
    var l = (B x) => x.k; log += `${l(t)}`;
}
run();
log)";
            for (const source_kind& kind : std::initializer_list<source_kind>{
                {"an int", R"()", "int", R"(3)"},
                {"an array", R"()", "array<int>", R"([1, 2])"},
                {"a map", R"()", "map<string, int>", R"({"a": 1})"},
                {"an enum", R"(enum E { p, q })", "E", R"(E::q)"},
                {"a handle", R"(class Q { int n = 1; })", "shared_ptr<Q>", R"(make_shared<Q>())"},
                {"a weak pointer", R"(class Q { int n = 1; } shared_ptr<Q> kept = make_shared<Q>(); weak_ptr<Q> weak() { weak_ptr<Q> w = kept; return w; })", "weak_ptr<Q>", R"(weak())"},
                {"a math value", R"()", "math::vec2", R"(math::vec2(1.5, 2.0))"},
                {"a utf8 string", R"(utf8_string text() { utf8_string u = "h"; return u; })", "utf8_string", R"(text())"},
                {"a function", R"()", "function<int(int)>", R"((int x) => x + 1)"},
                {"a class", R"(class Q { int n = 1; })", "Q", R"(Q())"},
                {"a var", R"()", "var", R"([1])"},
            }) {
                std::string code = program;
                const auto fill = [&code](std::string_view mark, std::string_view text) {
                    for (size_t at = code.find(mark); at != std::string::npos; at = code.find(mark, at + text.size())) { code.replace(at, mark.size(), text); }
                };
                fill("PARAM", kind.parameter);
                fill("VALUE", kind.value);
                check_eq(std::string(21, '1'), make_engine()->execute(std::string(kind.declarations) + "\n" + code).as<std::string>(), kind.name);
            }
        });

        // B(shared_ptr<Q>) adds 1000: a handle converts through it, a Q& through B(const Q&), over a handle's object as well
        test("a_reference_to_a_handles_object_converts_as_the_object", [&]() {
            const std::string prelude =
                "class Q { int n = 1; Q() { } Q(int k) { n = k; } }\n"
                "class B { int k = 0; B() { } B(shared_ptr<Q> p) { k = p.n + 1000; } B(const Q& q) { k = q.n; } }\n"
                "shared_ptr<Q> h = make_shared<Q>(3); array<shared_ptr<Q>> hs = [h];\n"
                "void tb(const B& b) { print(b.k); } void tbv(B b) { print(b.k); }\n"
                "void via(Q& r) { const B& b = r; print(b.k); tb(r); tbv(r); B c = r; print(c.k); }\n";
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"Q& r = h; const B& b = r; print(b.k); tb(r); tbv(r); B c = r; print(c.k); c = r; print(c.k);", "3\n3\n3\n3\n3"},
                {"void go() { shared_ptr<Q> l = h; Q& r = l; const B& b = r; print(b.k); tb(r); tbv(r); B c = r; print(c.k); } go();", "3\n3\n3\n3"},
                {"via(h); via(hs[0]); via(Q(4));", "3\n3\n3\n3\n3\n3\n3\n3\n4\n4\n4\n4"},
                {"void go() { shared_ptr<Q> l = h; via(l); } go(); go();", "3\n3\n3\n3\n3\n3\n3\n3"},
                {"for (Q& r : hs) { const B& b = r; print(b.k); tb(r); }", "3\n3"},
                {"for (const B& b : hs) { print(b.k); } for (B b : hs) { print(b.k); }", "1003\n1003"},
                {"class D : B { D() { k = 7; } } array<var> as = [make_shared<D>(), h, make_shared<D>()]; void go() { for (const B& b : as) { print(b.k); } } go();", "7\n1003\n7"},
                {"tbv(h); tbv(hs[0]); B c; c = h; print(c.k);", "1003\n1003\n1003"},
                {"const B& b = h; print(b.k); tb(h); const B& e = hs[0]; print(e.k); tb(hs[0]); B c = h; print(c.k);", "1003\n1003\n1003\n1003\n1003"},
                {"void go() { shared_ptr<Q> l = h; const B& b = l; print(b.k); tb(l); tb(l); Q& r = l; tb(r); tb(l); } go();", "1003\n1003\n1003\n3\n1003"},
            }, prelude);
        });

        test("a_declaration_converts_a_handle_as_an_assignment_does", [&]() {
            const std::string prelude =
                "class Q { int n = 1; Q() { } Q(int k) { n = k; } Q(const Q& o) { n = o.n; print(\"copy\"); } } class DQ : Q { } class Z { }\n"
                "class Any { var v; Any() { } Any(var x) { v = x; } } class Cr { int k = 0; Cr(const Q& q) { k = q.n; } } class Vl { int k = 0; Vl(Q q) { k = q.n; } }\n"
                "shared_ptr<Q> h = make_shared<Q>(3); var vh = h; void ta(const Any& a) { print(a.v.n); } void tav(Any a) { print(a.v.n); }\n";
            check_outputs(std::vector<std::pair<std::string, std::string>>{
                {"Any a; a = h; h.n = 4; print(a.v.n); Any b(h); h.n = 5; print(b.v.n); tav(h);", "4\n5\n5"},
                {"Any a = h; h.n = 4; print(a.v.n);", "4"},
                {"void go() { shared_ptr<Q> l = h; Any a = l; l.n = 4; print(a.v.n); } go();", "4"},
                {"Any a = vh; h.n = 4; print(a.v.n);", "4"},
                {"const Any& a = h; h.n = 4; print(a.v.n); ta(h);", "4\n4"},
                {"Any a = make_shared<Q>(5); print(a.v.n); const Any& b = make_shared<Q>(6); print(b.v.n); ta(make_shared<Q>(7));", "5\n6\n7"},
                {"Cr a = h; print(a.k); Vl b = h; print(b.k);", "3\ncopy\n3"},
                {"try { Z z = vh; } catch (e) { print(e); }", "Cannot initialize 'z' (declared Z) with Q"},
                // an object, by its name or through a Q&, is copied, and a T of a handle to a T is a copy of its object
                {"Q q = Q(7); Any a = q; q.n = 8; print(a.v.n);", "copy\ncopy\n7"},
                {"const Q& r = h; Any a = r; h.n = 8; print(a.v.n);", "copy\ncopy\n3"},
                {"shared_ptr<DQ> d = make_shared<DQ>(); Q a = d; print(a.n);", "copy\n1"},
            }, prelude);
        });

        test("a_constructor_converts_only_what_its_parameter_takes_exactly", [&]() {
            const std::string program = R"(
                enum E { p, q } enum F { r, s }
                class B { B(E x) {} } class V { V(math::vec2 x) {} } class M { M(map<string, int> x) {} }
                class A { A(array<int> x) {} } class Out { Out(A x) {} } class X { explicit X(array<int> x) {} }
                class P { array<int> f; P(array<int> x) { x.push(9); f = x; } }
                string pick(array<int> a) { return "array"; } string pick(A b) { return "A"; }
                string some(var a) { return "var"; } string some(A b) { return "A"; }
                string text(string a) { return "string"; } string text(A b) { return "A"; }
                string run() { try { BODY } catch (e) { return `${e}`; } return ""; }
                run()
            )";
            check_each(std::vector<std::pair<std::string, std::string>>{
                {"var v = F::s; B b = v;", "Cannot initialize 'b' (declared B) with F"},
                {"var v = 1; B b = v;", "Cannot initialize 'b' (declared B) with int"},
                {"var v = math::vec3(1.0, 2.0, 3.0); V b = v;", "Cannot initialize 'b' (declared V) with math::vec3"},
                {"var v = [1]; M b = v;", "Cannot initialize 'b' (declared M) with array"},
                {"var v = null; A b = v;", "Cannot initialize 'b' (declared A) with null"},
                {"var v = [1]; Out b = v;", "Cannot initialize 'b' (declared Out) with array"},
                {"var v = [1]; X b = v;", "Cannot convert 'array' implicitly: X(array<int>) is explicit; write X(x)"},
                {"return pick([1]) + some([1]) + text([1]);", "arrayvarA"},
                {"array<int> v = [1]; P k = v; var w = v; P m = w; return `${v} ${w} ${k.f} ${m.f}`;", "[1] [1] [1, 9] [1, 9]"},
            }, [&](const auto& row) {
                std::string code = program;
                code.replace(code.find("BODY"), 4, row.first);
                check_eq(row.second, make_engine()->execute(code).template as<std::string>(), row.first);
            });
        });
    }
};

} // namespace jai::foundry::tests

FOUNDRY_REGISTER(jai::foundry::tests::constructor_conversion_tests)
