#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <optional>
#include <variant>
#include "../case_table.hpp"

namespace jai::foundry::tests {

class override_edge_cases : public suite {
public:
    override_edge_cases() : suite("Override Edge Cases") {}
    
    void forge_tests() override {
        test("a_base_typed_slot_calls_the_most_derived_override", [this]() {
            struct dispatch_case { const char* code; const char* classes; std::variant<int, std::string> expected; };
            const char* const chain = R"(
                class A { auto value() { return "A"; } }
                class B : A { auto value() override { return "B"; } }
                class C : B { auto value() override { return "C"; } }
                class D : C { auto value() override { return "D"; } }
            )";
            const char* const animals = R"(
                class Animal {
                    auto speak() { return "..."; }
                    auto move() { return "moves"; }
                    auto eat() { return "eats"; }
                }
                class Dog : Animal {
                    auto speak() override { return "Woof!"; }
                    auto move() override { return "runs"; }
                }
            )";
            const char* const devices = R"(
                class Device { auto power() { return "Device power"; } }
                class Phone : Device { auto power() override { return "Phone power"; } }
                class Computer : Device { auto power() override { return "Computer power"; } }
            )";
            const char* const skip = R"(
                class A { auto method() { return 1; } }
                class B : A { auto other() { return 2; } }
                class C : B { auto method() override { return 3; } }
            )";
            const char* const numbers = R"(
                class A { auto value() { return 1; } }
                class B : A { auto value() override { return 2; } }
                class C : B { auto value() override { return 3; } }
            )";
            const char* const math = R"(
                class Math { auto calculate(int x) { return x * 2; } }
                class AdvancedMath : Math { auto calculate(int x) override { return x * x; } }
            )";
            const dispatch_case cases[] = {
                {"A a = D(); a.value();", chain, std::string("D")},
                {"B b = D(); b.value();", chain, std::string("D")},
                {"C c = D(); c.value();", chain, std::string("D")},
                {"Animal a = Dog(); a.speak();", animals, std::string("Woof!")},
                {"Animal a = Dog(); a.move();", animals, std::string("runs")},
                {"Animal a = Dog(); a.eat();", animals, std::string("eats")},
                {"Device d = Phone(); d.power();", devices, std::string("Phone power")},
                {"Device d = Computer(); d.power();", devices, std::string("Computer power")},
                {"A a = C(); a.method();", skip, 3},
                {"B b = C(); b.method();", skip, 3},
                {"A a = B(); a.value();", numbers, 2},
                {"A a = C(); a.value();", numbers, 3},
                {"B b = C(); b.value();", numbers, 3},
                {"Math m = AdvancedMath(); m.calculate(5);", math, 25},
            };
            check_each(cases, [](const dispatch_case& c) {
                auto engine = make_engine();
                engine->execute(c.classes);
                auto result = engine->execute(c.code);
                if (const auto* i = std::get_if<int>(&c.expected)) {
                    check_eq(result.as<int>(), *i);
                } else {
                    check_eq(result.as<std::string>(), std::get<std::string>(c.expected));
                }
            });
        });

        test("override_with_different_return_types", [this]() {
            auto engine = make_engine();
            
            // Override should work with compatible return types
            engine->execute(R"(
                class Shape {
                    auto area() { return 0.0; }
                }
                
                class Circle : Shape {
                    float radius = 5.0;
                    auto area() override { return 3.14159 * radius * radius; }
                }
            )");
            
            auto result = engine->execute("Shape s = Circle(); s.area();");
            check_near(result.as<double>(), 78.53975, 0.001);
        });
        
        test("override_method_calling_super", [this]() {
            auto engine = make_engine();
            
            // Override that calls parent implementation
            engine->execute(R"(
                class Logger {
                    auto log(string msg) { return "[LOG] " + msg; }
                }
                
                class TimestampLogger : Logger {
                    auto log(string msg) override { 
                        return "[TIME] " + super::log(msg); 
                    }
                }
            )");
            
            auto result = engine->execute(R"(
                Logger l = TimestampLogger();
                l.log("Hello");
            )");
            
            check_eq(result.as<std::string>(), "[TIME] [LOG] Hello");
        });
        
        test("override_with_private_base_method", [this]() {
            auto engine = make_engine();
            
            // Private methods shouldn't be overrideable (when we add private support)
            // For now, test that methods work as expected
            engine->execute(R"(
                class Base {
                    auto internal() { return 42; }  // Would be private
                    auto public_method() { return internal() * 2; }
                }
                
                class Derived : Base {
                    // When private is supported, this should NOT override the private method
                    // For now, we use 'override' keyword to explicitly shadow the base method
                    auto internal() override { return 99; }
                    auto public_method() override { return internal() * 3; }
                }
            )");
            
            auto result = engine->execute("Base b = Derived(); b.public_method();");
            check_eq(result.as<int>(), 297);  // 99 * 3
        });

        test("shadowing_without_override_fails", [this]() {
            auto engine = make_engine();

            // Attempting to shadow a base class method without 'override' keyword should fail
            check_throws([&]() {
                engine->execute(R"(
                    class Base {
                        auto method() { return 42; }
                    }

                    class Derived : Base {
                        // Missing 'override' keyword - should fail
                        auto method() { return 99; }
                    }
                )");
            });

            // Also test that using 'override' makes it work
            engine->execute(R"(
                class BaseOk {
                    auto method() { return 42; }
                }

                class DerivedOk : BaseOk {
                    auto method() override { return 99; }
                }
            )");

            auto result = engine->execute("BaseOk b = DerivedOk(); b.method();");
            check_eq(result.as<int>(), 99);
        });

        test("constructor_with_override_in_same_class", [this]() {
            auto engine = make_engine();
            jai::stdlib::register_all(*engine);  // Register stdlib including to_string

            // Class with both constructor and override methods
            engine->execute(R"(
                class Vehicle {
                    string type = "generic";
                    auto describe() { return "Vehicle: " + type; }
                }
                
                class Car : Vehicle {
                    int wheels;
                    Car(int w) : super() { 
                        wheels = w; 
                        type = "car";
                    }
                    auto describe() override { 
                        return "Car with " + to_string(wheels) + " wheels"; 
                    }
                }
            )");
            
            auto result = engine->execute(R"(
                Vehicle v = Car(4);
                v.describe();
            )");
            
            check_eq(result.as<std::string>(), "Car with 4 wheels");
        });
        
        test("override_with_field_access", [this]() {
            auto engine = make_engine();
            
            // Override methods that access fields
            engine->execute(R"(
                class Counter {
                    int count = 0;
                    auto increment() { count = count + 1; return count; }
                    auto get_count() { return count; }
                }
                
                class DoubleCounter : Counter {
                    auto increment() override { 
                        count = count + 2; 
                        return count; 
                    }
                }
            )");
            
            auto result = engine->execute(R"(
                Counter c = DoubleCounter();
                c.increment();
                c.increment();
                c.get_count();
            )");
            
            check_eq(result.as<int>(), 4);  // Two increments of 2 each
        });
        
        test("multiple_override_errors_in_one_class", [this]() {
            auto engine = make_engine();
            
            engine->execute(R"(
                class Base {
                    auto foo() { return 1; }
                    auto bar() { return 2; }
                }
            )");
            
            // Try to define a class with multiple override errors
            try {
                engine->execute(R"([[warn_mode]];   // the run time reports the first (the checker lists both at load)
                    class Bad : Base {
                        auto foo() { return 10; }  // Missing override
                        auto baz() override { return 20; }  // No such method in base
                    }
                )");
                throw test_failure("Expected exception for override errors");
            } catch (const runtime_error& e) {
                // Should catch the first error encountered
                check_true(
                    std::string(e.what()).find("redefines 'Base::foo': mark it 'override'") != std::string::npos ||
                    std::string(e.what()).find("no base class method found") != std::string::npos,
                    "Should report override error"
                );
            }
        });
        
        test("override_never_crosses_static_and_instance", [this]() {
            const char* const cases[] = {
                {R"(
                    class Base { auto method() { return 42; } }
                    class Derived : Base { static auto method() override { return 99; } }
                )"},
                {R"(
                    class Base { static auto method() { return 42; } }
                    class Derived : Base { auto method() override { return 99; } }
                )"},
            };
            check_each(cases, [](const char* c) {
                auto engine = make_engine();
                check_throws([&]() { engine->execute(c); });
            });
        });

        // each `override` is looked for in the bases, also where the class has an overload of the name already
        test("a_class_overrides_two_overloads_of_one_name", [this]() {
            const std::string bases = R"(
                class V { int sub(int o) { return o; } int sub() { return 1; } int both() { return sub(3) * 100 + sub(); } }
                class M : V { int kept() { return 7; } }
                class L : M { int sub(int o) override { return o + 5; } int sub() override { return super::sub() + 1; } }
                class N : L { int sub() override { return super::sub() + 10; } int sub(int o) override { return super::sub(o) * 2; } }
                int through(V& v) { return v.sub(3) * 100 + v.sub(); }
            )";
            auto engine = make_engine();
            check_eq(std::string("301 301 802 802 1612 1612"), engine->execute(bases + R"(
                V v = V(); L l = L(); N n = N();
                `${v.both()} ${through(v)} ${l.both()} ${through(l)} ${n.both()} ${through(n)}`;
            )").as_string());
            check_eq(std::string("1013 2020 103320"), engine->execute(R"(
                class V { int sub(int o) { return o + 1000; } int sub() { return 2000; } int both() { return sub(3) * 100 + sub(); } }
                class T : V { int sub(int o) override { return super::sub(o) + 10; } int sub() override { return super::sub() + 20; } }
                T t = T(); `${t.sub(3)} ${t.sub()} ${t.both()}`;
            )").as_string());
            check_eq(std::string("13 21 1321"), engine->execute(R"(
                class V { int sub(int o) { return o; } int sub() { return 1; } int both() { return sub(3) * 100 + sub(); } }
                `${t.sub(3)} ${t.sub()} ${t.both()}`;
            )").as_string(), "a reload of the base under both");
            const std::pair<const char*, const char*> kinds[] = {   // of one count, told by type; a pure pair; three
                {R"(class V { string f(int a) { return "Vi"; } string f(string s) { return "Vs"; } }
                    class L : V { string f(int a) override { return "Li"; } string f(string s) override { return "Ls"; } }
                    L l = L(); V& v = l; `${l.f(1)} ${l.f("a")} ${v.f(1)} ${v.f("a")}`;)", "Li Ls Li Ls"},
                {R"(class V { int f(int a) = 0; int f() = 0; int all() { return f(3) + f(); } }
                    class L : V { int f(int a) override { return a + 100; } int f() override { return 7; } }
                    L l = L(); V& v = l; `${l.f(3)} ${l.f()} ${v.f(3)} ${v.f()} ${l.all()}`;)", "103 7 103 7 110"},
                {R"(class V { int f(int a) { return a; } int f() { return 1; } int f(int a, int b) { return 2; } }
                    class L : V { int f(int a, int b) override { return 12; } int f(int a) override { return a + 10; } int f() override { return 11; } }
                    L l = L(); V& v = l; `${l.f(5)} ${l.f()} ${l.f(1, 1)} ${v.f(5)} ${v.f()} ${v.f(1, 1)}`;)", "15 11 12 15 11 12"},
            };
            for (const auto& [code, expected] : kinds) { check_eq(std::string(expected), make_engine()->execute(code).as_string(), code); }
            const char* const refused[] = {
                "class A { int f() { return 1; } } class B : A { int g(int a) { return a; } int g() override { return 2; } }",
                "class C { int g(int a) { return a; } int g() override { return 2; } }",
                "class V { void f(int& a) { a = 1; } void f() { } } class L : V { void f() override { } void f(int a) override { } }",
            };
            check_each(refused, [](const char* code) {
                auto each = make_engine();
                check_throws([&]() { each->execute(code); });
            });
        });

        // static methods answer only Class::method() and instance methods only obj.method(); an instance method hides a base's
        // static of the same name (C++ name hiding)
        test("same_named_static_and_instance_methods_across_a_base_and_derived_class", [this]() {
            struct same_name_case { const char* code; const char* classes; std::optional<int> expected; };
            const char* const static_static = R"(
                class Base { static auto method() { return 1; } }
                class Derived : Base { static auto method() { return 2; } }
            )";
            const char* const instance_static = R"(
                class Base { auto method() { return 10; } }
                class Derived : Base { static auto method() { return 20; } }
            )";
            const char* const static_instance = R"(
                class Base {
                    Base() {}
                    static auto method() { return 100; }
                }
                class Derived : Base {
                    Derived() : super() {}
                    auto method() { return 200; }
                }
            )";
            const char* const instance_instance = R"(
                class Base { auto method() { return 5; } }
                class Derived : Base { auto method() override { return 50; } }
            )";
            const same_name_case cases[] = {
                {"Base::method();", static_static, 1},
                {"Derived::method();", static_static, 2},
                {"Base b = Base(); b.method();", static_static, std::nullopt},
                {"Derived d = Derived(); d.method();", static_static, std::nullopt},
                {"Base::method();", instance_static, std::nullopt},
                {"Base b = Base(); b.method();", instance_static, 10},
                {"Derived::method();", instance_static, 20},
                {"Derived d = Derived(); d.method();", instance_static, 10},
                {"Base::method();", static_instance, 100},
                {"Base b = Base(); b.method();", static_instance, std::nullopt},
                {"Derived::method();", static_instance, std::nullopt},
                {"Derived d = Derived(); d.method();", static_instance, 200},
                {"Base::method();", instance_instance, std::nullopt},
                {"Base b = Base(); b.method();", instance_instance, 5},
                {"Derived::method();", instance_instance, std::nullopt},
                {"Derived d = Derived(); d.method();", instance_instance, 50},
                {"Base b2 = Derived(); b2.method();", instance_instance, 50},
            };
            check_each(cases, [](const same_name_case& c) {
                auto engine = make_engine();
                engine->execute(c.classes);
                if (c.expected) {
                    check_eq(engine->execute(c.code).as<int>(), *c.expected);
                } else {
                    check_throws([&]() { engine->execute(c.code); });
                }
            });
        });

        test("static_methods_no_virtual_dispatch", [this]() {
            auto engine = make_engine();

            // Static methods are resolved at compile-time via Class::
            engine->execute(R"(
                class Base {
                    static auto getValue() { return 1; }
                    auto getInstance() { return Base::getValue(); }
                }

                class Derived : Base {
                    static auto getValue() { return 2; }
                }
            )");

            // When called through base reference, uses base's static method
            auto result1 = engine->execute("Base b = Derived(); b.getInstance();");
            check_eq(result1.as<int>(), 1);  // Uses Base::getValue(), not Derived::getValue()

            // Direct static calls use the class specified
            auto result2 = engine->execute("Base::getValue();");
            check_eq(result2.as<int>(), 1);

            auto result3 = engine->execute("Derived::getValue();");
            check_eq(result3.as<int>(), 2);
        });

        test("mixed_static_instance_same_name", [this]() {
            auto engine = make_engine();

            // A class can have both static and instance methods with same name
            // They're in different namespaces (Class::method vs obj.method)
            engine->execute(R"(
                class Counter {
                    int value = 0;
                    static int total = 0;

                    Counter(int v) {
                        value = v;
                        total = total + v;
                    }

                    auto getValue() { return value; }
                    static auto getValue() { return total; }
                }
            )");

            // Instance method
            auto result1 = engine->execute("Counter c = Counter(10); c.getValue();");
            check_eq(result1.as<int>(), 10);

            // Static method
            auto result2 = engine->execute("Counter::getValue();");
            check_eq(result2.as<int>(), 10);  // total accumulated

            // Create another instance
            engine->execute("Counter c2 = Counter(5);");

            // Static method sees accumulated total
            auto result3 = engine->execute("Counter::getValue();");
            check_eq(result3.as<int>(), 15);
        });
        // super:: names the parent of the class the method was written in, whatever class the receiver has (C++'s B::m naming A::m)
        test("super_names_the_parent_of_the_class_the_method_was_written_in", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            check_eq(std::string("CBA CBA"), eng->execute(R"(
                class A { string m() { return "A"; } }
                class B : A { string m() override { return "B" + super::m(); } }
                class C : B { string m() override { return "C" + super::m(); } }
                C c;
                shared_ptr<A> p = make_shared<C>();
                c.m() + " " + p.m();
            )").to_string());
        });

        test("super_in_an_inherited_method_reaches_its_own_parent", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            check_eq(std::string("A A"), eng->execute(R"(
                class A { string g() { return "A"; } }
                class B : A { string g() override { return "B"; } string f() { return super::g(); } }
                class C : B { string g() override { return "C"; } }
                C c;
                shared_ptr<B> p = make_shared<C>();
                c.f() + " " + p.f();
            )").to_string());
        });

        test("super_in_a_lambda_or_a_function_written_in_a_method", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            check_eq(std::string("A A"), eng->execute(R"(
                class A { string g() { return "A"; } }
                class B : A {
                    string g() override { return "B"; }
                    string via_lambda() { function f = [this]() { return super::g(); }; return f(); }
                    string via_nested() { function f() { return super::g(); } return f(); }
                }
                class C : B { string g() override { return "C"; } }
                C c;
                c.via_lambda() + " " + c.via_nested();
            )").to_string());
        });

        test("super_in_a_constructor", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            check_eq(std::string("A"), eng->execute(R"(
                class A { string g() { return "A"; } }
                class B : A { string seen = ""; B() { seen = super::g(); } string g() override { return "B"; } }
                class C : B { C() : B() {} string g() override { return "C"; } }
                C c;
                c.seen;
            )").to_string());
        });

        test("super_after_a_reload_that_puts_a_class_between", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(R"(
                class A { string g() { return "A"; } }
                class B : A { string g() override { return "B" + super::g(); } }
                class C : B { string g() override { return "C" + super::g(); } }
                C c;
            )");
            check_eq(std::string("CBA"), eng->execute("c.g();").to_string());
            eng->execute(R"(
                class X : A { string g() override { return "X" + super::g(); } }
                class B : X { string g() override { return "B" + super::g(); } }
            )");
            check_eq(std::string("CBXA"), eng->execute("c.g();").to_string(), "the reloaded B's parent");
        });

        // a super:: call site keeps what it found for the class its code is written in; a reload of that class or of any class above it finds again
        test("super_call_site_takes_a_reloaded_parent_method", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(R"(
                class A { int g(int x) { return x + 1; } }
                class B : A { int g(int x) override { return x + 100; } int f(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += super::g(i); } return s; } }
                class C : B { int g(int x) override { return x + 1000; } }
                C c;
                B b;
            )");
            check_eq(std::string("55 55"), eng->execute(R"(to_string(c.f(10)) + " " + to_string(b.f(10));)").to_string());
            eng->execute(R"(class A { int g(int x) { return x * 2; } })");
            check_eq(std::string("90 90"), eng->execute(R"(to_string(c.f(10)) + " " + to_string(b.f(10));)").to_string(), "the reloaded A::g");
        });

        // one super:: site met by receivers of two classes in turn, an argument that runs code ahead of the call, and a reload of the class above
        test("super_call_site_over_receivers_of_several_classes", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(R"(
                class A { int g(int x) { return x; } }
                class B : A {
                    int g(int x) override { return 10 + super::g(x); }
                    int f(int x) { return super::g(x + 1); }
                    int h(int& n) { return super::g(bump(n)); }
                }
                class C : B { int g(int x) override { return 100 + super::g(x); } }
                int bump(int& n) { n = n + 1; return n; }
                int run() {
                    array<shared_ptr<B>> rs = [make_shared<B>(), make_shared<C>(), make_shared<C>(), make_shared<B>()];
                    int s = 0;
                    int n = 0;
                    for (int i = 0; i < 40; ++i) {
                        shared_ptr<B> r = rs[i % 4];
                        s = s + r.g(i) + r.f(i) + r.h(n);
                    }
                    return s;
                }
            )");
            check_eq((int64_t)4820, eng->execute("run();").as_int());
            eng->execute(R"(class A { int g(int x) { return x * 2; } })");
            check_eq((int64_t)7240, eng->execute("run();").as_int(), "the reloaded A::g");
        });

        test("super_call_site_follows_its_written_class_to_a_new_parent", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(R"(
                class A { int g(int x) { return x + 1; } }
                class B : A { int g(int x) override { return x + 100; } function make() { return [this](int x) { return super::g(x); }; } }
                class C : B { int g(int x) override { return x + 1000; } }
                C c;
                function keep = c.make();
                int sum(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += keep(i); } return s; }
            )");
            check_eq((int64_t)55, eng->execute("sum(10);").as_int());
            eng->execute(R"(
                class X : A { int g(int x) override { return x * 10; } }
                class B : X { int g(int x) override { return x + 100; } function make() { return [this](int x) { return super::g(x); }; } }
            )");
            check_eq((int64_t)450, eng->execute("sum(10);").as_int(), "the kept lambda's B now derives from X");
        });

        test("super_call_site_reaches_a_method_a_middle_class_gains", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            eng->execute(R"(
                class A { int g(int x) { return x + 1; } }
                class B : A { int h() { return 0; } }
                class C : B { int g(int x) override { return x + 1000; } int f(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += super::g(i); } return s; } }
                C c;
            )");
            check_eq((int64_t)55, eng->execute("c.f(10);").as_int());
            eng->execute(R"(class B : A { int h() { return 0; } int g(int x) override { return x + 7; } })");
            check_eq((int64_t)115, eng->execute("c.f(10);").as_int(), "B::g, declared by the reload");
        });

        test("super_call_site_of_an_inherited_method_over_two_receiver_classes", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            check_eq(std::string("A3 A3 A3 A3"), eng->execute(R"(
                class A { string g(int x) { return "A" + to_string(x); } }
                class B : A { string g(int x) override { return "B"; } string f(int x) { return super::g(x); } }
                class C : B { string g(int x) override { return "C"; } }
                array<shared_ptr<B>> all = [make_shared<B>(), make_shared<C>(), make_shared<B>(), make_shared<C>()];
                string out = "";
                for (int i = 0; i < 4; ++i) { out += (i > 0 ? " " : "") + all[i].f(3); }
                out;
            )").to_string());
        });
    }
};

}

FOUNDRY_REGISTER(jai::foundry::tests::override_edge_cases)