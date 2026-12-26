#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <map>
#include <string>

namespace jai::foundry::tests {

// A map's erase finds its entry and lets it go: it puts no other entry in order, which would make each erase cost the whole map, and a walk
// that erases keeps its place without ordering the map again
class map_erase_tests : public suite {
public:
	map_erase_tests() : suite("Map Erase") {}

	void forge_tests() override {
		test("an_erase_asks_a_class_keys_order_only_to_find_its_entry", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(*eng);
			const std::string answer = eng->execute(R"(
				int asked = 0;
				class K { int n = 0; K(int i) { n = i; } bool operator<(const K& o) { asked += 1; return n < o.n; } }
				map<K, int> m;
				for (int i = 0; i < 64; ++i) { m[K(i * 37 % 64)] = i; }
				asked = 0; bool there = m.has(K(20)); int found = asked;
				asked = 0; bool gone = m.erase(K(20)); int erased = asked;
				`${there} ${gone} ${m.size()} ${erased <= 2 * found}`;
			)").as_string();
			check_eq(std::string("true true 63 true"), answer);
		});

		test("a_walk_goes_on_and_a_reference_ends_where_an_entry_is_erased", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(*eng);
			const std::string answer = eng->execute(R"(
				string run() {
					string r = "";
					map<int, int> n;
					for (int i = 0; i < 12; ++i) { n[i * 7 % 13] = i; }
					for (auto& [k, v] : n) {
						if (k % 3 == 0) { n.erase(k); if (k == 9) { n.erase(10); n[100] = 1; } } else { r += `${k} `; }
					}
					n.remove_if([](int k, int v) { return k % 2 == 0; });
					r += `| ${n.size()}: `;
					for (auto& [k, v] : n) { r += `${k} `; }
					map<string, int> t;
					t["x"] = 1; t["y"] = 2;
					auto& y = t["y"];
					t.erase("x"); y += 5; r += `| ${t["y"]} ${t.erase("x")}; `;
					t.erase("y");
					try { y += 1; } catch (auto e) { r += `${e}`; }
					return r;
				}
				run();
			)").as_string();
			check_eq(std::string("1 2 4 5 7 8 11 100 | 4: 1 5 7 11 | 7 false; Reference to a removed map entry"), answer);
		});

		// each step erases and inserts keys around the one it stands at, a few or more than the order view keeps, or none
		test("a_walk_that_changes_its_map_steps_as_an_ordered_map_does", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(*eng);
			for (int seed = 1; seed <= 40; ++seed) {
				check_eq(modelled_walk(seed), eng->execute("int seed = " + std::to_string(seed) + ";" + R"(
					int next(int bound) { seed = (seed * 1103 + 377) % 65521; return seed % bound; }
					string run() {
						string r = "";
						map<int, int> m;
						for (int i = 0; i < 60; ++i) { m[next(200)] = i; }
						for (int pass = 0; pass < 3; ++pass) {
							for (auto& [k, v] : m) {
								r += `${k}:${v} `;
								int here = k;
								int what = next(6);
								if (what == 0) { m.erase(here); }
								if (what == 1) { m.erase(here); m.erase(here + 1); m.erase(next(200)); }
								if (what == 2) { int from = next(200); for (int i = 0; i < 12; ++i) { m.erase(from + i); } }
								if (what == 3) { m.erase(next(200)); m[next(200)] = pass; }
								if (what == 4 && next(3) == 0) { m[here + 1 + next(9)] = here; m.erase(here); }
							}
							r += `| ${m.size()} `;
						}
						return r;
					}
					run();
				)").as_string());
			}
		});

		// the view a walk keeps holds the addresses of what was erased: every other change of the map ends it
		test("an_erase_before_another_change_of_the_map_leaves_no_trace_in_its_walk", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(*eng);
			const std::string expected =
				"0:0 10:1 20:2 25:7 30:3 50:5 | 0:0 10:1 15:8 25:7 30:3 50:5 | | \n"
				"0:0 10:1 20:2 30:3 35:1 50:5 | 0:0 5:2 10:1 30:3 35:1 50:5 | | \n"
				"0:0 10:1 20:2 30:3 50:5 | 5:2 35:1 | | \n"
				"0:0 10:1 20:2 30:3 40:9 50:5 | 0:0 10:1 20:9 30:3 40:9 50:5 | | \n"
				"0:0 10:1 20:2 0:0 10:1 30:3 45:1 50:5 | 30:3 50:5 | 0:0 10:1 30:3 50:5 | 0:0 10:1 30:3 45:1 50:5 | \n"
				"0:0 10:1 20:2 21:1 | 19:2 21:1 | | \n"
				"0:0 10:1 20:2 0:0 10:1 30:3 | 30:3 50:5 | 0:0 10:1 30:3 50:5 | | \n"
				"0:0 10:1 20:2 30:3 50:5 | 5:2 35:1 | | \n"
				"0:0 10:1 20:2 31:4 50:5 | 0:0 10:1 31:4 50:5 | | \n"
				"(0 10 20 40 60 65 70 80 90 100 110 ) (20 40 60 65 70 80 85 90 100 110 ) (40 60 65 80 85 90 100 105 110 ) (60 65 80 85 100 105 110 ) (65 65 80 85 100 105 110 ) (80 65 85 100 105 ) (85 65 85 100 105 ) (100 65 85 105 ) (105 65 85 105 ) 65:60 85:80 105:100 | \n"
				"0:0 1:1 2 1 ~4 Reference to a removed map entry3:3 4:14 5:5 | ~4 ~2 \n"
				"Reference to a removed map entry 0:0 10:1 20:99 30:3 40:4 | \n";
			check_eq(expected, eng->execute(R"(
				string died = "";
				class T { int n = 0; T(int i) { n = i; } ~T() { died += `~${n} `; } }
				string walked(map<int, int>& m) { string r = ""; for (auto& [k, v] : m) { r += `${k}:${v} `; } return r + "| "; }
				map<int, int> filled(int n) { map<int, int> m; for (int i = 0; i < n; ++i) { m[i * 10] = i; } return m; }
				string run() {
					string r = "";
					for (int how = 0; how < 9; ++how) {
						auto m = filled(6); map<int, int> other; other[35] = 1; other[5] = 2; map<int, int> taken;
						int steps = 0;
						for (auto& [k, v] : m) {
							r += `${k}:${v} `; ++steps;
							if (k == 20) {
								m.erase(20); m.erase(40);
								if (how == 0) { m[25] = 7; m[15] = 8; }
								if (how == 1) { m.merge(other); }
								if (how == 2) { m = other; }
								if (how == 3) { m[20] = 9; m[40] = 9; }
								if (how == 4) { taken = m; taken[45] = 1; r += walked(taken); }
								if (how == 5) { m.clear(); m[21] = 1; m[19] = 2; }
								if (how == 6) { auto lent = m; lent.erase(50); r += walked(lent); }
								if (how == 7) { auto held = m; m = other; other = held; }
								if (how == 8) { m.remove_if([](int a, int b) { return a == 30; }); m[31] = 4; }
							}
							if (steps > 20) { break; }
						}
						r += `| ${walked(m)}${walked(taken)}\n`;
					}
					auto m = filled(12);
					for (auto& [k, v] : m) {
						r += `(${k} `;
						if (k % 20 == 0) { m.erase(k); m.erase(k + 30); }
						for (auto& [j, w] : m) { r += `${j} `; if (j == k + 10) { m.erase(j); m.erase(k + 50); } if (j == k + 60) { m[j + 5] = j; } }
						r += ") ";
					}
					r += walked(m) + "\n";
					map<int, shared_ptr<T>> held; for (int i = 0; i < 6; ++i) { held[i] = make_shared<T>(i); }
					for (auto& [k, v] : held) {
						if (k == 2) { auto kept = v; held.erase(2); held.erase(4); r += `${kept.n} ${kept.use_count()} ${died}`; kept = null; held[4] = make_shared<T>(14); try { r += `${v.n}`; } catch (auto e) { r += `${e}`; } }
						else { r += `${k}:${v.n} `; }
					}
					r += `| ${died}\n`;
					auto t = filled(5); auto& entry = t[20]; for (auto& [k, v] : t) { if (k == 10) { t.erase(20); t[20] = 99; } } try { entry += 1; } catch (auto e) { r += `${e} `; } r += walked(t) + "\n";
					return r;
				}
				run();
			)").as_string());
		});

		test("a_rollback_after_an_erase_restores_the_walk", [this]() {
			auto eng = make_engine();
			jai::stdlib::register_all(*eng);
			eng->execute(R"(
				map<int, int> m;
				for (int i = 0; i < 8; ++i) { m[i] = i * i; }
				string walked() { string r = ""; for (auto& [k, v] : m) { r += `${k}:${v} `; } return r; }
			)");
			const std::string before = eng->execute("walked()").as_string();
			for (const char* change : {"m.erase(3); m.erase(5);", "for (auto& [k, v] : m) { if (k == 2) { m.erase(2); m.erase(6); } if (k == 7) { m.erase(7); } }", "m.erase(3); m[3] = 1; m.erase(4); m[9] = 9;"}) {
				auto scope = eng->snapshot();
				eng->execute(change);
				check_true(eng->execute("walked()").as_string() != before, change);
				eng->execute("m.erase(0);");
				scope.rollback();
				check_eq(before, eng->execute("walked()").as_string(), change);
			}
		});
	}

private:
	static std::string modelled_walk(int seed) {
		const auto next = [&seed](int bound) { seed = (seed * 1103 + 377) % 65521; return seed % bound; };
		std::string result;
		std::map<int, int> m;
		for (int i = 0; i < 60; ++i) { m[next(200)] = i; }
		for (int pass = 0; pass < 3; ++pass) {
			for (auto it = m.begin(); it != m.end();) {
				const int here = it->first;
				result += std::to_string(here) + ":" + std::to_string(it->second) + " ";
				const int what = next(6);
				if (what == 0) { m.erase(here); }
				if (what == 1) { m.erase(here); m.erase(here + 1); m.erase(next(200)); }
				if (what == 2) { const int from = next(200); for (int i = 0; i < 12; ++i) { m.erase(from + i); } }
				if (what == 3) { m.erase(next(200)); const int key = next(200); m[key] = pass; }
				if (what == 4 && next(3) == 0) { m[here + 1 + next(9)] = here; m.erase(here); }
				it = m.upper_bound(here);
			}
			result += "| " + std::to_string(m.size()) + " ";
		}
		return result;
	}
};

} // namespace jai::foundry::tests

using map_erase_tests = jai::foundry::tests::map_erase_tests;
FOUNDRY_REGISTER(map_erase_tests)
