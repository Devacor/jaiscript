#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// A builtin's callback whose parameters are references: each call names its own element's object or cell, though the references are the last call's
class register_callback_reference_tests : public suite {
public:
	register_callback_reference_tests() : suite("Register Callback Reference") {}

	void forge_tests() override {
		test("each_call_names_its_own_element_and_one_a_callback_keeps_stays_as_it_was", [this]() {
			const std::string source = R"(
				class B { int cost = 0; string key = ""; B(int c) { cost = c; key = `k${c}`; } int half() { return cost / 2; } }
				class D : B { D(int c) : B(c) { key = "d"; } }
				array<shared_ptr<B>> handles() { array<shared_ptr<B>> r; for (int i = 0; i < 12; ++i) { r.push(i % 3 == 0 ? make_shared<D>((i * 7) % 11) : make_shared<B>((i * 7) % 11)); } return r; }
				array<B> values() { array<B> r; for (int i = 0; i < 12; ++i) { r.push(B((i * 7) % 11)); } return r; }
				string costs(array<shared_ptr<B>> xs) { string s = ""; for (auto x : xs) { s += `${x ? x.cost : -1}${x ? x.key : "-"}:${x.use_count()} `; } return s; }
				string vals(array<B> xs) { string s = ""; for (auto& x : xs) { s += `${x.cost}${x.key} `; } return s; }
				string t(string name, function<string()> f) { try { return `${name}: ${f()}\n`; } catch (var e) { return `${name} raised ${e}\n`; } }
				string out = "";
				out += t("ref", []() { auto xs = handles(); xs.sort([](B& a, B& b) { return a.cost < b.cost; }); return costs(xs); });
				out += t("const", []() { auto xs = handles(); xs.sort([](const B& a, const B& b) { return a.half() < b.half(); }); return costs(xs); });
				out += t("writes", []() { auto xs = handles(); int n = 0; xs.sort([&n](B& a, B& b) { ++n; a.key = `w${n}`; return a.cost < b.cost; }); return costs(xs); });
				out += t("whole", []() { auto xs = handles(); xs.remove_if([](B& a) { if (a.cost == 4) { a = B(40); } return a.cost % 2 == 1; }); return costs(xs); });
				out += t("null", []() { auto xs = handles(); xs[5] = null; xs.sort([](B& a, B& b) { return a.cost < b.cost; }); return costs(xs); });
				out += t("null pred", []() { auto xs = handles(); xs[5] = null; xs.remove_if([](const B& a) { return a.cost < 5; }); return costs(xs); });
				out += t("handle ref", []() { auto xs = handles(); xs.remove_if([](shared_ptr<B>& a) { if (a.cost == 3) { a = make_shared<B>(33); } return a.cost > 8; }); return costs(xs); });
				out += t("auto ref", []() { auto xs = handles(); xs.sort([](auto& a, auto& b) { return a.cost < b.cost; }); return costs(xs); });
				out += t("keeps", []() { auto xs = handles(); array<function<int()>> kept; xs.remove_if([&kept](B& a) { kept.push([&a]() { a.cost += 1; return a.cost; }); return false; }); string s = ""; for (auto& k : kept) { s += `${k()} `; } return s + costs(xs); });
				out += t("keeps gone", []() { auto xs = handles(); array<function<int()>> kept; xs.remove_if([&kept](B& a) { kept.push([&a]() { return a.cost; }); return true; }); string s = ""; for (auto& k : kept) { try { s += `${k()} `; } catch (var e) { s += `${e} `; } } return s; });
				out += t("values const", []() { auto xs = values(); xs.sort([](const B& a, const B& b) { return a.cost < b.cost; }); return vals(xs); });
				out += t("values ref", []() { auto xs = values(); xs.sort([](B& a, B& b) { a.key += "s"; return a.cost < b.cost; }); return vals(xs); });
				out += t("values whole", []() { auto xs = values(); xs.remove_if([](B& a) { if (a.cost == 4) { a = B(40); } return a.cost % 2 == 1; }); return vals(xs); });
				out += t("values keep", []() { auto xs = values(); array<function<int()>> kept; xs.remove_if([&kept](const B& a) { kept.push([&a]() { return a.cost; }); return a.cost % 2 == 0; }); string s = ""; for (auto& k : kept) { s += `${k()} `; } return s + vals(xs); });
				out += t("counts", []() { auto xs = handles(); string s = ""; auto one = xs[0]; xs.remove_if([&s, &one](B& a) { s += `${one.use_count()}`; return false; }); return s; });
				out += t("throws", []() { auto xs = handles(); int n = 0; xs.sort([&n](B& a, B& b) { if (++n == 7) { throw "seven"; } return a.cost < b.cost; }); return costs(xs); });
				out += t("nested", []() { auto xs = handles(); xs.sort([](B& a, B& b) { auto ys = handles(); ys.sort([](B& c, B& d) { return c.cost > d.cost; }); return a.cost + ys[0].cost < b.cost + ys[1].cost; }); return costs(xs); });
				out += t("ints", []() { array<int> xs = [5, 3, 9, 1]; xs.sort([](int& a, int& b) { a += 1; return a < b; }); return `${xs}`; });
				out += t("strings", []() { array<string> xs = ["b", "a", "c"]; array<function<string()>> kept; xs.remove_if([&kept](string& a) { a += "!"; kept.push([&a]() { return a; }); return a == "a!"; }); string s = `${xs}`; for (auto& k : kept) { s += k(); } return s; });
				out += t("vars", []() { array<var> xs = [1, "two", 3.5, make_shared<B>(4)]; string s = ""; xs.remove_if([&s](var& a) { s += to_json(a); return false; }); return s; });
				out += t("var to class", []() { array<var> xs = [make_shared<B>(4), make_shared<B>(2), B(3)]; xs.sort([](B& a, B& b) { return a.cost < b.cost; }); return `${xs[0].cost}${xs[1].cost}${xs[2].cost}`; });
				out += t("dies", []() { array<shared_ptr<B>> xs = handles(); string s = ""; xs.remove_if([&xs, &s](B& a) { if (a.cost == 7) { xs.clear(); } s += `${a.cost} `; return false; }); return s + costs(xs); });
				out;
			)";
			const std::string expected = answer(0, source);
			check_true(expected.find("keeps: 1 8 4 11") != std::string::npos, expected);
			for (int way = 1; way < 3; ++way) { check_eq(expected, answer(way, source), way == 1 ? "general form" : "registers"); }
		});

		test("a_class_reference_over_a_handle_is_bound_at_the_callbacks_door", [this]() {
			auto eng = engine_for(2);
			(void)eng->execute(R"(
				class B { int cost = 0; B(int c) { cost = c; } }
				array<shared_ptr<B>> xs; for (int i = 0; i < 64; ++i) { xs.push(make_shared<B>((i * 37) % 64)); }
			)");
			const auto before = jai::detail::engine_access::cells_counters(*eng).planned_callbacks;
			check_eq((int64_t)0, eng->execute("xs.sort([](const B& a, const B& b) { return a.cost < b.cost; }); xs.remove_if([](B& a) { return a.cost > 0; }); xs[0].cost;").as_int());
			check_true(jai::detail::engine_access::cells_counters(*eng).planned_callbacks - before >= 64 * 3, "each comparison and each predicate took the door");
		});
	}

private:
	static std::shared_ptr<engine> engine_for(int way) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way > 0) { jai::detail::engine_access::register_vm(*eng, way == 2); }
		return eng;
	}
	static std::string answer(int way, const std::string& source) {
		auto eng = engine_for(way);
		try {
			return eng->execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + eng->format_stack_trace();
		}
	}
};

} // namespace jai::foundry::tests

using register_callback_reference_tests = jai::foundry::tests::register_callback_reference_tests;
FOUNDRY_REGISTER(register_callback_reference_tests)
