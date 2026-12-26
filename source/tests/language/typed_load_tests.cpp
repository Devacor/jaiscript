// A typed load (docs/site/guide/06-functions.html "Type arguments", docs/site/embedding/17-host-api.html "Records") over data
// that carries archive records (docs/site/embedding/08-serialization.html): from_json<T> and jai::make_record refuse a saved
// value its field cannot take whether or not the object that holds it is written with a $type
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/stdlib/json.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/type_value.hpp>
#include <jaiscript/serialization/binary_archive.hpp>
#include <jaiscript/serialization/json_archive.hpp>
#include <array>
#include <fstream>
#include <string>
#include <vector>

namespace jai::foundry::tests {

class typed_load_tests : public suite {
public:
	typed_load_tests() : suite("Typed Loads") {}

	static std::string outcome(engine& eng, const std::string& code) {
		try {
			return eng.execute(code).to_string();
		} catch (const std::exception& e) {
			return std::string("ERR: ") + e.what();
		}
	}

	static std::string quoted(const std::string& text) {
		std::string out = "\"";
		for (const char c : text) {
			if (c == '"' || c == '\\') { out += '\\'; }
			out += c;
		}
		return out + "\"";
	}

	static const char* classes() {
		return "class Cell<T> { T held; } class Other { string held = \"o\"; } class Base { int b = 1; } class Derived : Base { int d = 2; }"
		       " class Outer { Cell<int> cell; Base base; array<Cell<int>> items; map<string, Cell<int>> keyed; shared_ptr<Cell<int>> h;"
		       " weak_ptr<Cell<int>> w; var any; function cb; int n = 3; bool flag = false; float f = 1.5; string s = \"d\"; }"
		       " Cell<int> ci; Cell<string> cs; Cell<Cell<int>> cc;";
	}

	static std::string tagged(const std::string& members) { return "{\"$type\":\"Outer\",\"$val\":" + members + "}"; }

	void forge_tests() override {
		test("a_saved_handle_in_a_tagged_parent_is_copied_after_its_hook", [this]() {
			auto writer = make_engine();
			stdlib::register_all(*writer);
			writer->execute(R"jai(
				class Price { int amount; }
				class Order { shared_ptr<Price> first; shared_ptr<Price> second; }
				auto p = new Price(4);
				Order order(p, p);
			)jai");
			const auto json = quoted(writer->execute("to_json(order);").as_string());
			const auto binary = "base64_decode(" + quoted(writer->execute("base64_encode(to_binary(order));").as_string()) + ")";
			for (const auto& load : {"from_json<Order>(" + json + ")", "from_json(" + json + ")",
			                         "from_binary<Order>(" + binary + ")", "from_binary(" + binary + ")"}) {
				auto e = make_engine();
				stdlib::register_all(*e);
				e->execute(R"jai(
					int calls = 0;
					class Price { int amount; void post_load(int v) { ++amount; ++calls; } }
					class Order {
						Price first; Price second; int total;
						void post_load(int v) { total = first.amount + second.amount; }
					}
				)jai");
				check_eq(std::string("5 10 1"), outcome(*e, "auto o = " + load + "; o.first.amount = 9; format(\"{} {} {}\", o.second.amount, o.total, calls);"), load);
			}
		});

		// the copy constructor runs once, after the object's hook, and a hook that runs before it reads the saved object in the field
		test("a_reload_can_remove_or_retype_a_field_waiting_for_a_loaded_copy", [this]() {
			const auto file = test_temp_directory() / "replace_order.jai";
			const std::string reload = "import " + quoted(file.generic_string()) + ";";
			const std::string saved = R"({"$type":"Order","$val":{"price":{"$id":1,"$type":"Price","$val":{"amount":4}}}})";
			const auto load = [&](const std::string& fields, bool in_copy) {
				std::ofstream(file) << "class Order { int stamp = 2; " << fields << " }";
				auto e = make_engine();
				stdlib::register_all(*e);
				e->execute("class Price { int amount; Price() {} Price(const Price& p) { amount = p.amount; " +
				           (in_copy ? reload : "") + " } void post_load(int v) { ++amount; " + (in_copy ? "" : reload) +
				           " } } class Order { Price price; }");
				return outcome(*e, "auto order = from_json<Order>(" + quoted(saved) +
				                   "); reflect::has_field(order, \"price\") ? to_string(reflect::get(order, \"price\")) : \"gone\";");
			};
			for (bool in_copy : {true, false}) {
				check_eq(std::string("17"), load("int price = 17;", in_copy));
				check_eq(std::string("gone"), load("", in_copy));
				check_eq(std::string("Price{amount: 5}"), load("Price price;", in_copy));
			}
		});

		test("a_field_that_became_a_value_shows_the_saved_object_until_it_is_copied", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"jai(
				string trace = "";
				class Price {
					int amount;
					Price() {}
					Price(const Price& p) { trace += "C"; amount = p.amount; }
					void post_load(int v) { trace += "H"; ++amount; }
				}
				class Tag { weak_ptr<Order> owner; int seen = -1; void post_load(int v) { trace += "T"; auto o = owner.lock(); if (o != null) { seen = o.price.amount; } } }
				class Order { shared_ptr<Tag> tag; Price price; int total; void post_load(int v) { trace += "O"; total = price.amount; } }
			)jai");
			const std::string price = R"({"$id":3,"$type":"Price","$val":{"amount":4}})";
			const std::string tag = R"({"$id":2,"$type":"Tag","$val":{"owner":{"$ref":1}}})";
			check_eq(std::string("THCO 4 5 5"), outcome(*e, "trace = \"\"; auto o = from_json(" + quoted("{\"$id\":1,\"$type\":\"Order\",\"$val\":{\"tag\":" + tag + ",\"price\":" + price + "}}") +
			                                                    "); format(\"{} {} {} {}\", trace, o.tag.seen, o.price.amount, o.total);"));
		});

		// a copy or a hook that throws fails the load, and the next load starts clean; every object of a load is destroyed once
		test("a_load_refused_while_a_field_copies_its_object_leaves_nothing_behind", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"jai(
				string trace = "";
				int alive = 0;
				int limit = 100;
				class Price {
					int amount;
					Price() { alive += 1; }
					Price(const Price& p) { trace += "C"; if (p.amount > limit) { throw "too high"; } alive += 1; amount = p.amount; }
					~Price() { alive -= 1; }
					void post_load(int v) { trace += "H"; if (amount == 13) { throw "unlucky"; } ++amount; }
				}
				class Order { Price a; Price b; shared_ptr<Price> c; int total; void post_load(int v) { trace += "P"; total = a.amount + b.amount + c.amount; } }
				string load(int amount, int most) {
					trace = "";
					limit = most;
					string text = `{"$type":"Order","$val":{"a":{"$id":1,"$type":"Price","$val":{"amount":${amount}}},"b":{"$id":1},"c":{"$id":1}}}`;
					try { auto o = from_json<Order>(text); return `${trace} ${o.total} ${alive}`; } catch (e) { return `${trace} ${e}`; }
				}
			)jai");
			check_eq(std::string("HCCP 15 3"), outcome(*e, "load(4, 100);"));
			check_eq(std::string("HC too high"), outcome(*e, "load(4, 4);"));
			check_eq(std::string("H unlucky"), outcome(*e, "load(13, 100);"));
			check_eq(std::string("HCCP 21 3"), outcome(*e, "load(6, 100);"));
			check_eq(std::string("0"), outcome(*e, "to_string(alive);"));
		});

		// arrays and maps of handles that became ones of values: every copy is made after its object's hook, whatever the format
		test("containers_that_became_ones_of_values_copy_their_objects_after_the_hooks", [this]() {
			auto writer = make_engine();
			stdlib::register_all(*writer);
			writer->execute(R"jai(
				class Price { int amount; }
				class Order { array<shared_ptr<Price>> lines; map<string, shared_ptr<Price>> named; array<array<shared_ptr<Price>>> grid; shared_ptr<Price> last; }
				auto p = new Price(4);
				Order order;
				order.lines = [p, p]; order.named = {"a": p}; order.grid = [[p], []]; order.last = p;
			)jai");
			const auto json = quoted(writer->execute("to_json(order);").as_string());
			const auto binary = "base64_decode(" + quoted(writer->execute("base64_encode(to_binary(order));").as_string()) + ")";
			for (const auto& load : {"from_json<Order>(" + json + ")", "from_json(" + json + ")", "from_binary<Order>(" + binary + ")", "from_binary(" + binary + ")"}) {
				auto e = make_engine();
				stdlib::register_all(*e);
				e->execute(R"jai(
					string trace = "";
					class Price {
						int amount;
						Price() {}
						Price(const Price& p) { trace += "C"; amount = p.amount; }
						void post_load(int v) { trace += "H"; ++amount; }
					}
					class Order {
						array<Price> lines; map<string, Price> named; array<array<Price>> grid; shared_ptr<Price> last; int total;
						void post_load(int v) { trace += "P"; total = lines[0].amount + lines[1].amount + named["a"].amount + grid[0][0].amount; }
					}
				)jai");
				check_eq(std::string("HCCCCP 20 5 5 5 90"), outcome(*e, "auto o = " + load + "; o.last.amount = 90; `${trace} ${o.total} ${o.lines[1].amount} ${o.named[\"a\"].amount} ${o.grid[0][0].amount} ${o.last.amount}`;"), load);
			}
		});

		// the text or the number a key was saved as takes its declared kind around the loaded values: no copy is made before their hooks
		test("a_loaded_map_keeps_what_post_load_changes_whatever_its_key_type", [this]() {
			const auto round_trip = [&](const std::string& key, const std::string& a, const std::string& declared, const std::string& made, const std::string& read) {
				auto e = make_engine();
				stdlib::register_all(*e);
				return outcome(*e, R"jai(
					enum Shade { Red = 1, Green = 2 }
					string trace = "";
					class Price {
						int amount;
						Price(int n = 0) { amount = n; }
						Price(const Price& p) { trace += "C"; amount = p.amount + 10; }
						void post_load(int v) { trace += "H"; ++amount; }
					}
					class Order {
						map<)jai" + key + ", " + declared + R"jai(> prices; int total;
						void post_load(int v) { trace += "P"; total = prices[)jai" + a + "]" + read + R"jai(; }
					}
					Order order;
					order.prices[)jai" + a + "] = " + made + R"jai(;
					string shown = "";
					for (const auto& text : [to_json(order)]) { trace = ""; auto o = from_json<Order>(text); shown += `${trace} ${o.total}`; }
					for (const auto& bytes : [to_binary(order)]) { trace = ""; auto o = from_binary<Order>(bytes); shown += `, ${trace} ${o.total}`; }
					shown;)jai");
			};
			for (const auto& [key, a] : std::vector<std::pair<std::string, std::string>>{{"string", "\"a\""}, {"utf8_string", "utf8_string(\"a\")"}, {"char", "'a'"}, {"int", "7"}, {"bool", "true"}, {"Shade", "Shade::Green"}}) {
				const std::string expected = "HP 5, HP 5";
				check_eq(expected, round_trip(key, a, "Price", "Price(4)", ".amount"), key);
				check_eq(expected, round_trip(key, a, "var", "Price(4)", ".amount"), key + " to var");
				check_eq(expected, round_trip(key, a, "shared_ptr<Price>", "make_shared<Price>(4)", ".amount"), key + " to a handle");
				check_eq(expected, round_trip(key, a, "array<Price>", "[Price(4)]", "[0].amount"), key + " to an array");
				check_eq(expected, round_trip(key, a, "array<var>", "[Price(4)]", "[0].amount"), key + " to an array of var");
				check_eq(expected, round_trip(key, a, "map<Shade, Price>", "{Shade::Red: Price(4)}", "[Shade::Red].amount"), key + " to a map");
			}
		});

		// keys take the declared kind by the load's rules, and a value saved as one beside the handles is not copied
		test("a_map_that_became_one_of_values_keeps_its_keys_and_copies_only_what_was_a_handle", [this]() {
			const auto load = [&](const std::string& key, const std::string& a, const std::string& b, const std::string& c) {
				auto e = make_engine();
				stdlib::register_all(*e);
				return outcome(*e, R"jai(
					string trace = "";
					enum Shade { Red = 1, Green = 2, Blue = 3 }
					class Price {
						int amount;
						Price() {}
						Price(const Price& p) { trace += "C"; amount = p.amount + 10; }
						void post_load(int v) { trace += "H"; ++amount; }
					}
					class Order {
						map<)jai" + key + R"jai(, Price> prices; int total;
						void post_load(int v) { trace += "P"; for (const auto& [k, p] : prices) { total += p.amount; } }
					}
					auto o = from_json<Order>()jai" + quoted(R"({"$type":"Order","$val":{"prices":{)" + a + R"(:{"$id":1,"$type":"Price","$val":{"amount":4}},)" + b +
				                                             R"(:{"$type":"Price","$val":{"amount":7}},)" + c + R"(:{"$id":1}}}})") + R"jai();
					`${trace} ${o.total} ${o.prices.size()}`;)jai");
			};
			check_eq(std::string("HHCCP 38 3"), load("string", R"("a")", R"("b")", R"("c")"));
			check_eq(std::string("HHCCP 38 3"), load("utf8_string", R"("a")", R"("b")", R"("c")"));
			check_eq(std::string("HHCCP 38 3"), load("Shade", R"("Red")", R"("Green")", R"("Blue")"));
		});

		// until the copy is made the field is a value to whoever reads it: a hook that copies it changes its own copy
		test("a_hook_that_copies_a_value_field_before_it_has_its_own_object_changes_only_the_copy", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("4 5"), outcome(*e, R"jai(
				class Price { int amount; void post_load(int v) { ++amount; } }
				void spend(Price p) { p.amount = 70; }
				class Peek {
					weak_ptr<Order> owner; int seen;
					void post_load(int v) {
						auto o = owner.lock();
						auto a = o.price; a.amount = 50;
						var b = o.price; b.amount = 60;
						spend(o.price);
						seen = o.price.amount;
					}
				}
				class Order { shared_ptr<Peek> peek; Price price; }
				auto o = from_json<Order>(R"({"$id":9,"$type":"Order","$val":{"peek":{"$id":8,"$type":"Peek","$val":{"owner":{"$ref":9}}},"price":{"$id":1,"$type":"Price","$val":{"amount":4}}}})");
				`${o.peek.seen} ${o.price.amount}`;
			)jai"));
		});

		test("a_price_converted_inside_an_invoice_reads_its_saved_rate_after_its_hook", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("4 4 4"), outcome(*e, R"jai(
				class Rate { int n; void post_load(int v) { ++n; } }
				string saved = to_json(Rate(2));
				class Price {
					int value;
					Price() {}
					Price(int amount) { value = amount + from_json<Rate>(saved).n; }
				}
				class Invoice { Price price; }
				Price direct(1);
				auto a = from_json<Invoice>(R"({"price":1})");
				auto b = from_binary<Invoice>(to_binary({"price":1}));
				format("{} {} {}", direct.value, a.price.value, b.price.value);
			)jai"));
		});

		test("every_script_call_a_load_makes_uses_the_ordinary_rules", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"jai(
				string log = "";
				class Count { int n; void post_load(int v) { ++n; log += "H"; } }
				class Token {
					int n;
					Token() {}
					Token(int x) {
						n = from_json<Count>(R"({"n":2})").n + x;
						log += "C";
					}
				}
				class Source {
					int to_int() {
						auto c = from_json<Count>(R"({"n":2})");
						log += "M";
						return c.n;
					}
				}
				class Old {
					int n;
					~Old() { if (n == 0) { auto c = from_json<Count>(R"({"n":2})"); log += to_string(c.n); } }
				}
				class Box { Old item; }
			)jai");
			check_eq(std::string("4 HC"), outcome(*e, R"jai(log = ""; auto t = from_json<Token>("1"); format("{} {}",t.n,log);)jai"));
			check_eq(std::string("3 HM"), outcome(*e, R"jai(log = ""; int n = from_json<int>(to_json(Source())); format("{} {}",n,log);)jai"));
			check_eq(std::string("H3"), outcome(*e, R"jai(log = ""; Box b = from_json<Box>(R"({"item":{"n":1}})"); log;)jai"));
		});

		// probe() loads a record of its own and tries a store the ordinary rules refuse: whoever calls it, "3 refused"
		test("a_load_inside_any_user_code_a_load_reaches_is_whole", [this]() {
			const std::string probe = R"jai(
				string log = "";
				class Rate { int n; void post_load(int v) { ++n; } }
				string saved = to_json(Rate(2));
				string probe() {
					int n = from_json<Rate>(saved).n;
					array<utf8_string> names;
					var text = "Ann";
					try { names.push(text); return `${n} taken`; } catch (e) {}
					return `${n} refused`;
				}
			)jai";
			const std::vector<std::array<std::string, 3>> cases = {
				{"field initializer", "class T { int n; string p = probe(); T() {} T(int a) { log = p; } }", "from_json<Box>(\"{\\\"item\\\":1}\")"},
				{"base constructor", "class B { B() {} B(int a) { log = probe(); } } class T : B { T() {} T(int a) : super(a) {} }", "from_json<Box>(\"{\\\"item\\\":1}\")"},
				{"operator=", "class T { int n; T& operator=(int a) { log = probe(); return this; } }", "from_json<Box>(\"{\\\"item\\\":1}\")"},
				{"lambda", "class T { T() {} T(int a) { auto f = []() { log = probe(); }; f(); } }", "from_json<Box>(\"{\\\"item\\\":1}\")"},
				{"coroutine", "coroutine int steps() { yield 1; log = probe(); yield 2; } class T { T() {} T(int a) { for (int s : steps()) { a += s; } } }", "from_json<Box>(\"{\\\"item\\\":1}\")"},
				{"operator<", "class T { int k; T() {} T(int a) { k = a; } bool operator<(const T& o) { log = probe(); return k < o.k; } }", "from_json<map<T, int>>(to_json(keys(T(1), T(2))))"},
				{"hash", "class T { int k; T() {} T(int a) { k = a; } int hash() { log = probe(); return k; } bool operator==(const T& o) { return k == o.k; } }", "from_binary<map<T, int>>(to_binary(keys(T(1), T(2))))"},
			};
			for (const auto& [name, classes, load] : cases) {
				auto e = make_engine();
				stdlib::register_all(*e);
				e->execute(probe + classes + " class Box { T item; }");
				if (name == "operator<" || name == "hash") { e->execute("map<T, int> keys(const T& a, const T& b) { map<T, int> m; m[a] = 1; m[b] = 2; return m; }"); }
				check_eq(std::string("3 refused"), outcome(*e, "log = \"\"; { auto loaded = " + load + "; } log;"), name);
			}
		});

		test("a_copy_constructor_during_a_load_runs_its_own_load_to_completion", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"jai(
				int calls = 0;
				class Count {
					int n;
					void post_load(int v) { ++calls; ++n; }
				}
				class Price {
					int value;
					Price() {}
					Price(const Price& other) {
						try { from_json<array<Count>>(R"([{"n":1},{"n":"bad"}])"); } catch(e) {}
						value = from_json<Count>(R"({"n":2})").n;
						array<utf8_string> names;
						var name = "Ann";
						try { names.push(name); value += 100; } catch(e) {}
					}
				}
				auto price = new Price();
			)jai");
			for (const std::string load : {"from_json<Price>(to_json(price))", "from_binary<Price>(to_binary(price))"}) {
				check_eq(std::string("3 1"), outcome(*e, "calls = 0; auto result = " + load + "; format(\"{} {}\", result.value, calls);"), load);
			}
		});

		// A document that saved a handle, loaded into a value: the ordinary copy of an object whose hook has run
		test("a_saved_handle_loads_into_a_value_after_its_hook", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"jai(
				string log = "";
				function see;
				class Price {
					int n;
					function read;
					Price() {}
					Price(int x) { n = x; }
					Price(const Price& other) { log += "C"; n = other.n + 10; read = other.read; see = [this]() { return n; }; }
					void post_load(int v) { log += "H"; n += 1; read = [this]() { return n; }; }
				}
				auto price = new Price(4);
			)jai");
			for (const std::string load : {"from_json<Price>(to_json(price))", "from_binary<Price>(to_binary(price))"}) {
				check_eq(std::string("15 15 HC"), outcome(*e, "log = \"\"; Price result = " + load + "; format(\"{} {} {}\", result.n, result.read(), log);"), load);
				check_eq(std::string("9 9"), outcome(*e, "result.n = 9; format(\"{} {}\", see(), result.read());"), "what the copy constructor kept stands on the loaded object");
			}
		});

		test("values_of_one_saved_handle_are_copies_its_parent_sees_loaded", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"jai(
				int calls = 0;
				class Price { int n; void post_load(int v) { n += 1; ++calls; } }
				class Sale { Price a; Price b; int sum; void post_load(int v) { sum = a.n + b.n; } }
				class Box { Price item; }
				auto price = new Price(4);
				auto box = new Box(Price(4));
			)jai");
			for (const std::string load : {"from_json<Sale>(to_json({\"a\":price, \"b\":price}))", "from_binary<Sale>(to_binary({\"a\":price, \"b\":price}))"}) {
				check_eq(std::string("9 5 10 1"), outcome(*e, "calls = 0; auto sale = " + load + "; sale.a.n = 9; format(\"{} {} {} {}\", sale.a.n, sale.b.n, sale.sum, calls);"), load);
			}
			check_eq(std::string("5 5 5 5 5 4 5"), outcome(*e, R"jai(
				calls = 0;
				auto a = from_json<array<Price>>(to_json([price, price]));
				auto b = from_binary<array<Price>>(to_binary([price, price]));
				auto m = from_json<map<string, Price>>(to_json({"a": price, "b": price}));
				auto grid = from_json<array<array<Price>>>(to_json([[price, price]]));
				Box c = from_json<Box>(to_json(box));
				a[0].n = 9; b[0].n = 9; m["a"].n = 9; grid[0][0].n = 9;
				format("{} {} {} {} {} {} {}", a[1].n, b[1].n, m["b"].n, grid[0][1].n, c.item.n, price.n, calls);
			)jai"));
		});

		test("a_nested_load_finishes_its_own_hooks_before_returning", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("9 9 2"), outcome(*e, R"jai(
				int calls = 0;
				class Child { int n; void post_load(int v) { calls++; n++; } }
				class Parent {
					int value;
					Parent() {
						try { from_json<array<Child>>("[{\"n\":2},{\"n\":\"bad\"}]"); } catch (e) {}
						value = from_json<Child>("{\"n\":8}").n;
					}
				}
				auto a = from_json<Parent>("{}");
				auto b = from_json("{\"$type\":\"Parent\",\"$val\":{}}");
				format("{} {} {}", a.value, b.value, calls);
			)jai"));
		});

		test("a_plain_parent_observes_its_loaded_childs_hook", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("8 6 4"), outcome(*e, R"jai(
				int calls = 0;
				class Child { int value; void post_load(int v) { calls++; value *= 2; } }
				class Parent { Child child; int result; void post_load(int v) { calls++; result = child.value; } }
				auto a = from_json<Parent>("{\"child\":{\"$type\":\"Child\",\"$val\":{\"value\":4}}}");
				auto b = from_json<Parent>("{\"$type\":\"Parent\",\"$val\":{\"child\":{\"value\":3}}}");
				format("{} {} {}", a.result, b.result, calls);
			)jai"));
		});

		test("a_constructor_uses_ordinary_slot_rules_inside_an_archive", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("00 00 00"), outcome(*e, R"jai(
				enum Mode { first, second }
				class Entry {
					array<utf8_string> names;
					Mode mode;
					Entry() {
						var n = 1;
						var label = "Ann";
						try { names.push(label); } catch(e) {}
						try { mode = n; } catch(e) {}
					}
					string state() { return format("{}{:d}", names.size(), mode); }
				}
				auto a = from_json<Entry>("{}");
				auto b = from_json("{\"$type\":\"Entry\",\"$val\":{}}");
				format("{} {} {}", Entry().state(), a.state(), b.state());
			)jai"));
		});

		test("json_preserves_distinct_text_keys", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("2 1 2 2 1 2"), outcome(*e, R"jai(
				map<var,int> m;
				string raw = "a\"b";
				utf8_string text = raw;
				m[raw] = 1;
				m[text] = 2;
				auto a = from_json(to_json(m));
				auto b = from_json<map<var, int>>(to_json(m, 2));
				format("{} {} {} {} {} {}", a.size(), a[raw], a[text], b.size(), b[raw], b[text]);
			)jai"));
			check_eq(std::string("3 4"), outcome(*e, R"jai(
				utf8_string key = "book";
				map<utf8_string,int> items;
				items[key] = 3;
				auto back = from_json<map<utf8_string,int>>(to_json(items));
				auto plain = from_json<map<utf8_string,int>>("{\"book\":4}");
				format("{} {}", back[key], plain[key]);
			)jai"));
			check_eq(std::string("map"), outcome(*e, R"jai(reflect::type_of(from_json("{\"$utf8\":\"user data\"}"));)jai"));
		});

		test("a_loaded_utf8_container_recovers_characters_from_json_strings", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			check_eq(std::string("1 1 1 1 1"), outcome(*e, R"jai(
				class Page { array<utf8_string> labels; map<string,utf8_string> captions; }
				Page p;
				utf8_string word = "\xc3\xa9";
				p.labels.push(word);
				p.captions["title"] = word;
				auto a = from_json(to_json(p));
				auto b = from_json<Page>(to_json(p));
				auto c = from_json<array<utf8_string>>(to_json(p.labels));
				format("{} {} {} {} {}", a.labels[0].size(), a.captions["title"].size(),
					b.labels[0].size(), b.captions["title"].size(), c[0].size());
			)jai"));
		});

		test("a_plain_document_runs_post_load_after_its_children", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"(
				string log = "";
				class Line {
					int price;
					void post_load(int version) { price *= 2; log += to_string(price) + " "; }
				}
				class Cart {
					array<Line> items;
					int total;
					void post_load(int version) {
						for (auto& line : items) { total += line.price; }
						log += "cart";
					}
				}
			)");
			for (const std::string load : {
				R"(from_json<Cart>("{\"items\":[{\"price\":3},{\"price\":5}]}"))",
				R"(from_binary<Cart>(to_binary({"items":[{"price":3},{"price":5}]})))",
				R"(from_json<Cart>(to_json(Cart{[Line(3),Line(5)]})))",
				R"(from_binary<Cart>(to_binary(Cart{[Line(3),Line(5)]})))",
				R"(from_json(to_json(Cart{[Line(3),Line(5)]})))",
				R"(from_binary(to_binary(Cart{[Line(3),Line(5)]})))"
			}) {
				check_eq(std::string("6 10 cart/6/10/16"), outcome(*e, "log = \"\"; auto c = " + load +
					"; log + \"/\" + to_string(c.items[0].price) + \"/\" + to_string(c.items[1].price) + \"/\" + to_string(c.total);"), load);
			}
		});

		test("a_typed_load_runs_hooks_only_on_a_complete_document", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(R"(
				int calls = 0;
				class User {
					int id;
					void post_load(int version) { calls++; if (id < 1) { throw "bad id"; } }
				}
			)");
			check_eq(std::string("0"), outcome(*e, R"(
				try { from_json<array<User>>("[{\"id\":5},{\"id\":\"bad\"}]"); } catch (e) {}
				calls;
			)"));
			check_eq(std::string("bad id"), outcome(*e, R"(
				string result = "accepted";
				try { from_json<User>("{\"id\":-1}"); } catch (e) { result = to_string(e); }
				result;
			)"));
			check_eq(std::string("1"), outcome(*e, "calls;"));
			check_eq(std::string("3"), outcome(*e, R"(
				from_binary<map<string, User>>(to_binary({"a":{"id":1},"b":{"id":2}}));
				calls;
			)"));
		});

		test("a_tagged_record_refuses_the_member_its_untagged_form_refuses", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(classes());
			const std::string wrong = "{\"$type\":\"Cell<string>\",\"$val\":{\"held\":\"x\"}}";
			const std::vector<std::pair<std::string, std::string>> cases = {
				{"{\"cell\":" + wrong + "}", "from_json: field 'cell' of 'Outer' is Cell<int>, not Cell<string>"},
				{"{\"cell\":{\"$type\":\"Other\",\"$val\":{\"held\":\"x\"}}}", "from_json: field 'cell' of 'Outer' is Cell<int>, not Other"},
				{"{\"items\":[" + wrong + "]}", "from_json: field 'items' of 'Outer' is array<Cell<int>>, not array"},
				{"{\"keyed\":{\"k\":" + wrong + "}}", "from_json: field 'keyed' of 'Outer' is map<string,Cell<int>>, not map"},
				{"{\"h\":{\"$id\":1,\"$type\":\"Cell<string>\",\"$val\":{\"held\":\"x\"}}}", "from_json: field 'h' of 'Outer' is shared_ptr<Cell<int>>, not Cell<string>"},
				{"{\"n\":\"x\"}", "from_json: field 'n' of 'Outer' is int, not string"},
				{"{\"s\":[1]}", "from_json: field 's' of 'Outer' is string, not array"},
				{"{\"n\":null}", "from_json: field 'n' of 'Outer' is int and cannot be null"},
				{"{\"f\":null}", "from_json: field 'f' of 'Outer' is float and cannot be null"},
				{"{\"cell\":{\"held\":\"x\"}}", "from_json: field 'held' of 'Cell<int>' is int, not string"},
			};
			for (const auto& [members, refusal] : cases) {
				check_eq("ERR: " + refusal, outcome(*e, "to_json(from_json<Outer>(" + quoted(members) + "));"), "untagged " + members);
				check_eq("ERR: " + refusal, outcome(*e, "to_json(from_json<Outer>(" + quoted(tagged(members)) + "));"), "tagged " + members);
			}
			// the record the test was written for: an instance of a generic under an instance of the same generic
			const std::string nested = "{\"held\":" + wrong + "}";
			const std::string refusal = "ERR: from_json: field 'held' of 'Cell<Cell<int>>' is Cell<int>, not Cell<string>";
			check_eq(refusal, outcome(*e, "to_json(from_json<Cell<Cell<int>>>(" + quoted(nested) + "));"), "untagged");
			check_eq(refusal, outcome(*e, "to_json(from_json<Cell<Cell<int>>>(" + quoted("{\"$type\":\"Cell<Cell<int>>\",\"$val\":" + nested + "}") + "));"), "tagged");
		});

		test("a_tagged_record_anywhere_in_a_typed_load_refuses_a_member_that_does_not_fit", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(classes());
			const std::string unfit = "{\"$type\":\"Cell<int>\",\"$val\":{\"held\":\"x\"}}";
			const std::string refusal = "ERR: from_json: field 'held' of 'Cell<int>' is int, not string";
			check_eq(refusal, outcome(*e, "to_json(from_json<Cell<int>>(" + quoted(unfit) + "));"), "the root");
			check_eq(refusal, outcome(*e, "to_json(from_json<array<Cell<int>>>(" + quoted("[" + unfit + "]") + "));"), "an element of the root");
			check_eq(refusal, outcome(*e, "to_json(from_json<map<string, Cell<int>>>(" + quoted("{\"k\":" + unfit + "}") + "));"), "a value of the root");
			check_eq(refusal, outcome(*e, "to_json(from_json<shared_ptr<Cell<int>>>(" + quoted("{\"$id\":1,\"$type\":\"Cell<int>\",\"$val\":{\"held\":\"x\"}}") + "));"), "a handle");
			check_eq(refusal, outcome(*e, "to_json(from_json<Outer>(" + quoted("{\"any\":" + unfit + "}") + "));"), "a var field of an untagged record");
			check_eq(refusal, outcome(*e, "to_json(from_json<Outer>(" + quoted(tagged("{\"any\":" + unfit + "}")) + "));"), "a var field of a tagged record");
			check_eq(refusal, outcome(*e, "to_json(from_json<var>(" + quoted("{\"deep\":[{\"k\":" + unfit + "}]}") + "));"), "under plain data");
		});

		test("a_tagged_record_takes_the_member_its_untagged_form_takes", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(classes());
			const std::vector<std::string> cases = {
				"{\"cell\":{\"held\":5}}",
				"{\"items\":[{\"held\":5},{\"$type\":\"Cell<int>\",\"$val\":{\"held\":6}}]}",
				"{\"keyed\":{\"k\":{\"held\":5}}}",
				"{\"h\":{\"held\":5}}",
				"{\"cell\":\"{\\\"held\\\":9}\"}",
				"{\"flag\":1,\"f\":2}",
				"{\"base\":{\"$type\":\"Derived\",\"$val\":{\"b\":7,\"d\":8}}}",
				"{\"cb\":null,\"h\":null,\"any\":null}",
				"{\"nobody\":1,\"n\":4}",
			};
			for (const std::string& members : cases) {
				const std::string plain = outcome(*e, "to_json(from_json<Outer>(" + quoted(members) + "));");
				check_true(plain.rfind("ERR: ", 0) != 0, "the untagged form loads: " + members + " -> " + plain);
				check_eq(plain, outcome(*e, "to_json(from_json<Outer>(" + quoted(tagged(members)) + "));"), "tagged " + members);
			}
			// what an archive converts stays converted under a tag: a float truncates into an int field as cast<int> does
			check_eq(std::string("7"), outcome(*e, "from_json<Outer>(" + quoted(tagged("{\"n\":7.9}")) + ").n;"));
		});

		test("an_archive_record_that_names_no_class_is_refused_where_a_class_belongs", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(classes());
			const std::string stray = "{\"$type\":\"Cel<int>\",\"$val\":{\"held\":5}}";
			check_eq(std::string("ERR: from_json: the JSON is Cel<int>, not Cell<int>"), outcome(*e, "to_json(from_json<Cell<int>>(" + quoted(stray) + "));"), "the root");
			check_eq(std::string("ERR: from_json: the JSON is Nope, not Cell<int>"),
			         outcome(*e, "to_json(from_json<Cell<int>>(" + quoted("{\"$type\":\"Nope\",\"$val\":{\"held\":5}}") + "));"), "a name nothing declares");
			check_eq(std::string("ERR: from_json: field 'cell' of 'Outer' is Cell<int>, not Cel<int>"),
			         outcome(*e, "to_json(from_json<Outer>(" + quoted("{\"cell\":" + stray + "}") + "));"), "a field of an untagged record");
			check_eq(std::string("ERR: from_json: field 'cell' of 'Outer' is Cell<int>, not Cel<int>"),
			         outcome(*e, "to_json(from_json<Outer>(" + quoted(tagged("{\"cell\":" + stray + "}")) + "));"), "a field of a tagged record");
			check_eq(std::string("ERR: from_json: field 'h' of 'Outer' is shared_ptr<Cell<int>>, not Cel<int>"),
			         outcome(*e, "to_json(from_json<Outer>(" + quoted(tagged("{\"h\":" + stray + "}")) + "));"), "a handle field");
			check_eq(std::string("ERR: from_json: field 'items' of 'Outer' is array<Cell<int>>, not array"),
			         outcome(*e, "to_json(from_json<Outer>(" + quoted(tagged("{\"items\":[" + stray + "]}")) + "));"), "an element");
			// where no class belongs the record stays the data it is
			check_eq(std::string("Cel<int>"), outcome(*e, "from_json<Outer>(" + quoted(tagged("{\"any\":" + stray + "}")) + ").any[\"$type\"];"), "a var field");
			check_eq(std::string("Cel<int>"), outcome(*e, "from_json<map<string, var>>(" + quoted(stray) + ")[\"$type\"];"), "a map");
		});

		test("an_untyped_load_converts_or_keeps_the_constructed_value_and_records_it", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute(classes());
			e->hot_reload_reporting(true);
			const std::string members = "{\"cell\":{\"$type\":\"Cell<string>\",\"$val\":{\"held\":\"x\"}},\"n\":\"x\",\"f\":2}";
			check_eq(std::string("0|3|2.0"), outcome(*e, "var o = from_json(" + quoted(tagged(members)) + "); to_string(o.cell.held) + \"|\" + to_string(o.n) + \"|\" + to_string(o.f);"));
			std::string rows;
			for (const auto& row : e->hot_reload_reports()) {
				if (row.outcome == field_migration_outcome::reset) { rows += row.class_name + "." + row.field_name + ";"; }
			}
			check_eq(std::string("Outer.cell;Outer.n;"), rows, "the values the load did not keep");
		});

		test("a_load_inside_a_typed_load_follows_its_own_rule", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute("class Inner { int n = 3; } class Config { int level = 1; }"
			           " class Holder { int seen = 0; Inner inner; Holder() { var c = from_json(\"{\\\"$type\\\":\\\"Config\\\",\\\"$val\\\":{\\\"level\\\":\\\"high\\\"}}\"); seen = c.level; } }"
			           " class Strict { int seen = 0; Strict() { try { from_json<Config>(\"{\\\"$type\\\":\\\"Config\\\",\\\"$val\\\":{\\\"level\\\":\\\"high\\\"}}\"); } catch (e) { seen = 1; } } }");
			check_eq(std::string("1|8"), outcome(*e, "auto h = from_json<Holder>(\"{\\\"$type\\\":\\\"Holder\\\",\\\"$val\\\":{\\\"inner\\\":{\\\"n\\\":8}}}\"); to_string(h.seen) + \"|\" + to_string(h.inner.n);"),
			         "an untyped load a constructor runs during a typed load keeps the archive's rule");
			check_eq(std::string("ERR: from_json: field 'n' of 'Inner' is int, not string"),
			         outcome(*e, "to_json(from_json<Holder>(\"{\\\"$type\\\":\\\"Holder\\\",\\\"$val\\\":{\\\"inner\\\":{\\\"$type\\\":\\\"Inner\\\",\\\"$val\\\":{\\\"n\\\":\\\"x\\\"}}}}\"));"),
			         "and the typed load's rule holds again after it");
			check_eq(std::string("1|3"), outcome(*e, "var s = from_json(\"{\\\"$type\\\":\\\"Strict\\\",\\\"$val\\\":{\\\"seen\\\":\\\"x\\\"}}\"); var i = from_json(\"{\\\"$type\\\":\\\"Inner\\\",\\\"$val\\\":{\\\"n\\\":\\\"x\\\"}}\"); to_string(s.seen) + \"|\" + to_string(i.n);"),
			         "a typed load a constructor runs during an untyped load does not make the untyped one strict");
		});

		test("a_record_a_host_builds_refuses_the_same_members", [this]() {
			auto e = make_engine();
			stdlib::register_all(*e);
			engine* raw = e.get();
			e->add_function("row", [raw](const script_type& type, const std::string& column) {
				auto made = make_record(*raw, type, record_field_list{{"cell", script_value(column, raw)}}, "row");
				if (!made) { throw std::runtime_error(raw->format_error(made)); }
				return std::move(made.value());
			}, returns<type_arg>);
			e->execute("class Cell<T> { T held; } class Outer { Cell<Cell<int>> cell; } Cell<int> ci; Cell<string> cs; Cell<Cell<int>> cc;");
			const std::string wrong = "{\"$type\":\"Cell<Cell<int>>\",\"$val\":{\"held\":{\"$type\":\"Cell<string>\",\"$val\":{\"held\":\"x\"}}}}";
			check_eq(std::string("ERR: row: field 'held' of 'Cell<Cell<int>>' is Cell<int>, not Cell<string>"), outcome(*e, "to_json(row<Outer>(" + quoted(wrong) + "));"));
			check_eq(std::string("4"), outcome(*e, "row<Outer>(" + quoted("{\"$type\":\"Cell<Cell<int>>\",\"$val\":{\"held\":{\"held\":4}}}") + ").cell.held.held;"));
			check_eq(std::string("ERR: row: text for 'Cell<Cell<int>>' is not JSON: Expected '\"' in JSON"), outcome(*e, "to_json(row<Outer>(\"{\"));"), "text that is no JSON keeps its own error");
		});

		test("a_binary_archive_under_a_typed_load_refuses_the_same_members", [this]() {
			// what another version of the program saved: each class held a Cell<string> there
			auto writer = make_engine();
			stdlib::register_all(*writer);
			writer->execute("class Cell<T> { T held; } class Field { Cell<string> cell; } class Items { array<Cell<string>> items; } class Keyed { map<string, Cell<string>> keyed; }"
			                " class Handle { shared_ptr<Cell<string>> h; } class Fits { Cell<int> cell; }"
			                " Field field; field.cell.held = \"x\"; Items items; items.items.push(Cell<string>()); Keyed keyed; keyed.keyed[\"k\"] = Cell<string>();"
			                " Handle handle; handle.h = new Cell<string>(); Fits fits; fits.cell.held = 6;");
			auto e = make_engine();
			stdlib::register_all(*e);
			std::string payload;
			e->add_function("payload", [&payload]() { return payload; });
			e->execute("class Cell<T> { T held; } class Field { Cell<int> cell; } class Items { array<Cell<int>> items; } class Keyed { map<string, Cell<int>> keyed; }"
			           " class Handle { shared_ptr<Cell<int>> h; } class Fits { Cell<int> cell; } Cell<string> cs;");
			// from_binary<T> through the script for the typed load, from_binary for the archive's own rule
			const auto load = [&](const char* name, const char* cls, std::string_view who) -> std::string {
				payload = writer->execute(std::string("to_binary(") + name + ");").as_string();
				return outcome(*e, who.empty() ? std::string("from_binary(payload()); \"loaded\";") : "from_binary<" + std::string(cls) + ">(payload()); \"loaded\";");
			};
			check_eq(std::string("ERR: from_binary: field 'cell' of 'Field' is Cell<int>, not Cell<string>"), load("field", "Field", "from_binary"));
			check_eq(std::string("ERR: from_binary: field 'items' of 'Items' is array<Cell<int>>, not array"), load("items", "Items", "from_binary"));
			check_eq(std::string("ERR: from_binary: field 'keyed' of 'Keyed' is map<string,Cell<int>>, not map"), load("keyed", "Keyed", "from_binary"));
			check_eq(std::string("ERR: from_binary: field 'h' of 'Handle' is shared_ptr<Cell<int>>, not Cell<string>"), load("handle", "Handle", "from_binary"));
			check_eq(std::string("loaded"), load("fits", "Fits", "from_binary"), "a record whose members fit");
			check_eq(std::string("loaded"), load("field", "Field", {}), "the archive's own rule keeps the constructed value");
		});

		test("every_route_and_pair_of_classes_loads_whole_or_not_at_all", [this]() {
			// What one version of a program saved, loaded where the field is declared with each class in turn: a field, an array's
			// element, a map's value and a handle, as JSON and as binary, by a typed load and by an untyped one. A typed load
			// answers the saved data whole or refuses it; an untyped load answers it whole or keeps the constructed value. No load
			// answers an object of a class the field does not hold, and none drops a value it could have kept.
			const std::string classes = "class Cell<T> { T held; } class Other { string o = \"o\"; } class Base { int b = 1; } class Derived : Base { int d = 1; }"
			                            " Cell<int> made_i; Cell<string> made_s; Cell<Cell<int>> made_c;";
			const std::vector<std::pair<std::string, std::string>> types = {   // a class and how the saved object differs from a constructed one
				{"Cell<int>", "x.held = 5;"}, {"Cell<string>", "x.held = \"s\";"}, {"Cell<Cell<int>>", "x.held.held = 6;"},
				{"Other", "x.o = \"p\";"}, {"Base", "x.b = 2;"}, {"Derived", "x.b = 2; x.d = 3;"},
			};
			struct route {
				std::string name;
				std::string declared;   // %T: the class
				std::string fill;       // with `x` made
				bool handle;
			};
			const std::vector<route> routes = {
				{"a field", "%T v;", "h.v = x;", false}, {"an element", "array<%T> v;", "h.v.push(x);", false},
				{"a map's value", "map<string, %T> v;", "h.v[\"k\"] = x;", false}, {"a handle", "shared_ptr<%T> v;", "h.v = x;", true},
			};
			const auto with = [](std::string text, const std::string& type) {
				text.replace(text.find("%T"), 2, type);
				return text;
			};
			const auto fits = [](const std::string& saved, const std::string& declared) { return saved == declared || (saved == "Derived" && declared == "Base"); };
			const auto outcome = [](engine& e, const std::string& code) {
				try {
					return e.execute(code).to_string();
				} catch (const std::exception& error) {
					return std::string("ERR: ") + error.what();
				}
			};
			size_t loads = 0;
			for (const route& r : routes) {
				std::vector<std::string> json(types.size()), binary(types.size());
				for (size_t saved = 0; saved < types.size(); ++saved) {
					auto writer = make_engine();
					stdlib::register_all(*writer);
					writer->execute(classes + " class Holder { " + with(r.declared, types[saved].first) + " int mark = 0; } Holder h; h.mark = 7; " +
					                (r.handle ? "auto x = new " + types[saved].first + "(); " : types[saved].first + " x; ") + types[saved].second + " " + r.fill);
					json[saved] = writer->execute("to_json(h);").as_string();
					binary[saved] = writer->execute("to_binary(h);").as_string();
				}
				for (size_t declared = 0; declared < types.size(); ++declared) {
					auto e = make_engine();
					stdlib::register_all(*e);
					std::string payload;
					e->add_function("payload", [&payload]() { return payload; });
					e->execute(classes + " class Holder { " + with(r.declared, types[declared].first) + " int mark = 0; }");
					const std::string kept = e->execute("Holder k; k.mark = 7; to_json(k);").as_string();   // the saved mark over a constructed v
					for (size_t saved = 0; saved < types.size(); ++saved) {
						const std::string what = r.name + " declared " + types[declared].first + ", saved " + types[saved].first;
						const bool whole = fits(types[saved].first, types[declared].first);
						// JSON, typed and untyped
						payload = json[saved];
						const std::string typed_json = outcome(*e, "to_json(from_json<Holder>(payload()));");
						const std::string untyped_json = outcome(*e, "to_json(from_json(payload()));");
						// binary, untyped and typed, through the script
						payload = binary[saved];
						const std::string untyped_binary = outcome(*e, "to_json(from_binary(payload()));");
						const std::string typed_binary = outcome(*e, "to_json(from_binary<Holder>(payload()));");
						loads += 4;
						if (whole) {
							check_eq(json[saved], typed_json, what + ": a typed JSON load answers the save whole");
							check_eq(json[saved], untyped_json, what + ": an untyped JSON load answers the save whole");
							check_eq(json[saved], typed_binary, what + ": a typed binary load answers the save whole");
							check_eq(json[saved], untyped_binary, what + ": an untyped binary load answers the save whole");
						} else {
							check_true(typed_json.rfind("ERR: from_json: field 'v' of 'Holder' is ", 0) == 0, what + ": a typed JSON load refuses it: " + typed_json);
							check_true(typed_binary.rfind("ERR: from_binary: field 'v' of 'Holder' is ", 0) == 0, what + ": a typed binary load refuses it: " + typed_binary);
							check_eq(kept, untyped_json, what + ": an untyped JSON load keeps the constructed value");
							check_eq(kept, untyped_binary, what + ": an untyped binary load keeps the constructed value");
						}
					}
				}
			}
			check_eq(size_t(576), loads, "every pair on every route in both formats by both loads");
		});

		test("a_weak_fields_ref_to_another_class_is_refused_by_a_typed_load_and_kept_out_by_an_untyped_one", [this]() {
			// Where the weak_ptr<T> slot rule meets the load rule: a $ref that names an object of another class. A typed load
			// refuses it whether or not the holder is written with a $type, with the text every member its field cannot take
			// gets; an untyped load keeps the field's constructed value (a weak field is constructed empty,
			// as a $ref to no object loads it), as for any saved value the field cannot take.
			auto e = make_engine();
			stdlib::register_all(*e);
			e->execute("class Kin { int id = 1; } class Heir : Kin { int extra = 5; } class Stranger { int n = 2; }"
			           " class Keeper { shared_ptr<Kin> own; shared_ptr<Stranger> other; shared_ptr<Heir> kid; weak_ptr<Kin> w; }"
			           " string seen(Keeper k) { try { auto reached = k.w.lock();"
			           " return reached == null ? \"empty\" : reflect::type_of(reached) + \" \" + to_string(reached.id); } catch (e) { return \"null\"; } }");
			const auto members = [](int target) {
				return std::string("{\"own\":{\"$id\":1,\"$type\":\"Kin\",\"$val\":{\"id\":1}},\"other\":{\"$id\":2,\"$type\":\"Stranger\",\"$val\":{\"n\":2}},"
				                   "\"kid\":{\"$id\":3,\"$type\":\"Heir\",\"$val\":{\"id\":7,\"extra\":5}},\"w\":{\"$ref\":") + std::to_string(target) + "}}";
			};
			const std::string refusal = "from_json: field 'w' of 'Keeper' is weak_ptr<Kin>, not weak_ptr<Stranger>";
			struct row {
				const char* what;
				int target;
				std::string typed;     // what a typed load answers, tagged or not
				std::string untyped;   // what an untyped load of the tagged form answers
			};
			const std::vector<row> rows = {
				{"its own class", 1, "Kin 1", "Kin 1"},
				{"a derived class", 3, "Heir 7", "Heir 7"},
				{"another class", 2, "ERR: " + refusal, "empty"},
				{"no object", 9, "empty", "empty"},
			};
			for (const auto& r : rows) {
				const std::string plain = members(r.target);
				const std::string tagged = "{\"$type\":\"Keeper\",\"$val\":" + plain + "}";
				check_eq(r.typed, outcome(*e, "seen(from_json<Keeper>(" + quoted(tagged) + "));"), std::string("typed, tagged, a $ref to ") + r.what);
				check_eq(r.typed, outcome(*e, "seen(from_json<Keeper>(" + quoted(plain) + "));"), std::string("typed, untagged, a $ref to ") + r.what);
				check_eq(r.untyped, outcome(*e, "Keeper k = from_json(" + quoted(tagged) + "); seen(k);"), std::string("untyped, a $ref to ") + r.what);
			}
			// What the refusal calls its source: a weak reference is the weak_ptr of the class it reaches, wherever it stands,
			// and a handle is its class, tagged or not
			const std::string stranger = "\"other\":{\"$id\":1,\"$type\":\"Stranger\",\"$val\":{\"n\":2}}";
			const std::vector<std::pair<std::string, std::string>> named = {
				{"{" + stranger + ",\"own\":{\"$ref\":1}}", "from_json: field 'own' of 'Keeper' is shared_ptr<Kin>, not weak_ptr<Stranger>"},
				{"{" + stranger + ",\"own\":{\"$id\":1}}", "from_json: field 'own' of 'Keeper' is shared_ptr<Kin>, not Stranger"},
				{"{\"own\":{\"$id\":1,\"$type\":\"Stranger\",\"$val\":{\"n\":2}}}", "from_json: field 'own' of 'Keeper' is shared_ptr<Kin>, not Stranger"},
				{"{\"w\":{\"$id\":2,\"$type\":\"Stranger\",\"$val\":{\"n\":2}}}", "from_json: field 'w' of 'Keeper' is weak_ptr<Kin>, not Stranger"},
			};
			for (const auto& [plain, says] : named) {
				check_eq("ERR: " + says, outcome(*e, "from_json<Keeper>(" + quoted(plain) + ");"), "untagged: " + plain);
				check_eq("ERR: " + says, outcome(*e, "from_json<Keeper>(" + quoted("{\"$type\":\"Keeper\",\"$val\":" + plain + "}") + ");"), "tagged: " + plain);
			}
			// the rest of a refused document is not kept either: the typed load raises, it does not answer a holder without w
			check_true(outcome(*e, "from_json<Keeper>(" + quoted(members(2)) + ").own.id;").rfind("ERR: ", 0) == 0);
		});

		test("a_load_that_code_run_by_a_typed_load_starts_follows_its_own_rule", [this]() {
			// The typed rule is the typed load's own. Code that load runs (a constructor, a post_load hook) is not its data: an
			// archive a host function reads for that code starts from the archive's rule, where it inherited the typed one and
			// refused, in the typed load's name, a value its own load keeps the constructed value for.
			auto e = make_engine();
			stdlib::register_all(*e);
			const std::string saved = "{\"$type\":\"Config\",\"$val\":{\"level\":\"high\",\"name\":\"kept\"}}";   // level no longer fits its field
			e->add_function("host_config", [raw = e.get(), saved]() -> script_value {
				serialization::json_archive_reader reader(saved, raw);
				return stdlib::load_archive_value(raw, reader.read_value(), true);
			});
			e->execute("class Config { int level = 1; string name = \"made\"; } class Inner { int n = 3; }"
			           " class Built { string seen = \"\"; Inner inner; Built() { var c = host_config(); seen = to_string(c.level) + c.name; } }"
			           " class Hooked { string seen = \"\"; int n = 0; void post_load(int version) { var c = host_config(); seen = to_string(c.level) + c.name; } }");
			check_eq(std::string("1kept"), outcome(*e, "var c = host_config(); to_string(c.level) + c.name;"), "the host's read alone: the archive's rule");
			const std::string built = "{\"inner\":{\"n\":8}}";
			check_eq(std::string("1kept|8"), outcome(*e, "auto b = from_json<Built>(" + quoted(built) + "); b.seen + \"|\" + to_string(b.inner.n);"),
			         "a constructor a typed load of an untagged record runs");
			check_eq(std::string("1kept|8"), outcome(*e, "auto b = from_json<Built>(" + quoted("{\"$type\":\"Built\",\"$val\":" + built + "}") + "); b.seen + \"|\" + to_string(b.inner.n);"),
			         "a constructor a typed load of a tagged record runs");
			check_eq(std::string("1kept|4"), outcome(*e, "auto h = from_json<Hooked>(" + quoted("{\"$type\":\"Hooked\",\"$val\":{\"n\":4}}") + "); h.seen + \"|\" + to_string(h.n);"),
			         "a post_load hook a typed load runs");
			check_eq(std::string("1kept|8"), outcome(*e, "Built made; made.inner.n = 8; auto b = from_binary<Built>(to_binary(made)); b.seen + \"|\" + to_string(b.inner.n);"),
			         "and through a typed binary load");
			// the typed load's rule holds for its own data, before and after the code it runs
			check_eq(std::string("ERR: from_json: field 'n' of 'Inner' is int, not string"),
			         outcome(*e, "from_json<Built>(" + quoted("{\"$type\":\"Built\",\"$val\":{\"inner\":{\"$type\":\"Inner\",\"$val\":{\"n\":\"x\"}}}}") + ");"));
			check_eq(std::string("ERR: from_json: field 'n' of 'Hooked' is int, not string"),
			         outcome(*e, "from_json<Hooked>(" + quoted("{\"$type\":\"Hooked\",\"$val\":{\"n\":\"x\"}}") + ");"));
		});
	}
};

}

using typed_load_tests = jai::foundry::tests::typed_load_tests;
FOUNDRY_REGISTER(typed_load_tests)
