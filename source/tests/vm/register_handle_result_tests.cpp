#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <string>

namespace jai::foundry::tests {

// A map's get and an array's back, front, first and last hand a stored handle itself to a variable or a by-value return, and name its slot to anything
// else: a T&, a T& return, a store, a member. What stands in the container, the counts and the deaths are the interpreter's either way
class register_handle_result_tests : public suite {
public:
	register_handle_result_tests() : suite("Register Handle Result") {}

	void forge_tests() override {
		test("a_variable_takes_the_handle_and_a_reference_names_its_slot", [this]() {
			const std::string source = R"(
				string out = "";
				class A { int v = 0; A(int n) { v = n; } ~A() { out += `~${v} `; } }
				class D : A { int w = 5; D(int n) : A(n) {} }
				class P { int n = 0; P(int i) { n = i; } }
				class H {
					map<string, shared_ptr<A>> m; array<shared_ptr<A>> xs; map<string, var> any; map<string, P> values; map<string, array<int>> lists; map<int, shared_ptr<A>> numbered;
					shared_ptr<A> find(string k) { return m.get(k); }
					shared_ptr<A> found(string k) { auto a = m.get(k); if (a == null) { throw "missing " + k; } return a; }
					shared_ptr<A> other(string k, shared_ptr<A> d) { return m.get(k, d); }
					shared_ptr<A> last() { return xs.back(); }
					shared_ptr<A>& last_slot() { return xs.back(); }
					auto either(bool b) { return b ? xs.front() : m.get("one"); }
					var held(string k) { return any.get(k); }
					P value(string k) { return values.get(k); }
					array<int> list(string k) { return lists.get(k); }
					A copied(string k) { return m.get(k); }
				}
				string run() {
					H h; string r = "";
					h.m["one"] = make_shared<A>(1); h.m["two"] = make_shared<D>(2); h.xs.push(h.m["one"]); h.xs.push(make_shared<A>(3)); h.numbered[7] = h.xs[1];
					h.any["handle"] = h.m["one"]; h.any["number"] = 4; h.any["text"] = "t"; h.values["p"] = P(6); h.lists["l"] = [1, 2];
					for (int i = 0; i < 4; ++i) {
						auto a = h.m.get("one"); shared_ptr<A> b = h.m.get("two"); auto none = h.m.get("no"); auto c = h.xs.back(); auto d = h.xs.front(); auto e = h.xs.first(); auto f = h.xs.last(); auto g = h.numbered.get(7, a); auto s = h.numbered.get(8, a);
						a.v += 10; c.v += 100; r += `${h.m["one"].v} ${b.v} ${none == null} ${h.xs[1].v} ${d == a} ${e == a} ${f == c} ${g == c} ${s == a} ${a.use_count()} ${c.use_count()}; `;
						a = make_shared<A>(50 + i); b = a; c = a; r += `${h.m["one"].v} ${h.m["two"].v} ${h.xs[1].v} ${a.use_count()}; `;
						auto got = h.find("two"); auto more = h.found("one"); auto dflt = h.other("no", got); auto tail = h.last(); auto e1 = h.either(true); auto e2 = h.either(false);
						r += `${got.v} ${more.v} ${dflt == got} ${tail == h.xs[1]} ${e1 == more} ${e2 == more} ${got.use_count()} ${h.find("no") == null}; `;
						try { auto bad = h.found("no"); } catch (string t) { r += `${t}; `; }
						weak_ptr<A> w = h.m.get("one"); r += `${w.lock() == more} ${more.use_count()}; `;
						auto p = h.values.get("p"); p.n += 1; P q = h.value("p"); q.n += 1; auto l = h.lists.get("l"); l.push(9); array<int> l2 = h.list("l"); l2.push(8); r += `${p.n} ${q.n} ${h.values["p"].n} ${l.size()} ${l2.size()} ${h.lists["l"].size()}; `;
						auto x = h.any.get("handle"); var y = h.any.get("handle"); var z = h.held("number"); var t = h.held("text"); var u = h.held("handle"); y = 3; u = "u"; r += `${x == more} ${y} ${z} ${t} ${u}; `;
						A copy = h.copied("one"); copy.v = -1; r += `${more.v}; `;
						var free = h.m.get("two"); auto loose = h.m.get("two"); free.v += 1; r += `${loose.v} ${free == loose} ${loose.use_count()}`; free = 3; loose = null; r += ` ${free} ${loose == null} ${h.m["two"].v}; `;
					}
					auto& slot = h.m.get("one"); slot = make_shared<A>(70); shared_ptr<A>& end = h.xs.back(); end = make_shared<A>(80); r += `${h.m["one"].v} ${h.xs[1].v} ${h.xs[0].v}; `;
					h.last_slot() = make_shared<A>(90); r += `${h.xs[1].v}; `;
					h.m.get("two").v = 21; h.xs.front().v = 22; r += `${h.m["two"].v} ${h.xs[0].v}; `;
					for (int i = 0; i < 3; ++i) { auto kept = [make_shared<A>(200 + i), make_shared<A>(300 + i)].back(); out += "| "; r += `${kept.v} ${kept.use_count()}; `; }
					auto gone = h.m.get("two"); h.m.clear(); r += `${gone.v} ${gone.use_count()}; `;
					return r;
				}
				out = run() + out;
				out;
			)";
			const std::string expected = answer(0, source);
			check_true(expected.find("70 80 41; 90; 21 22;") != std::string::npos, expected);
			for (int way = 1; way < 3; ++way) { check_eq(expected, answer(way, source), way == 1 ? "stack form" : "registers"); }
		});
	}

private:
	static std::string answer(int way, const std::string& source) {
		auto eng = make_default_engine();
		jai::stdlib::register_all(*eng);
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way > 0) { jai::detail::engine_access::register_vm(*eng, way == 2); }
		try {
			return eng->execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + eng->format_stack_trace();
		}
	}
};

} // namespace jai::foundry::tests

using register_handle_result_tests = jai::foundry::tests::register_handle_result_tests;
FOUNDRY_REGISTER(register_handle_result_tests)
