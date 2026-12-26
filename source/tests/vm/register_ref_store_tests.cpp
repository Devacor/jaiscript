#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>

#include <string>
#include <vector>

namespace jai::foundry::tests {

// What a slot names by reference (a T& parameter, an alias, a captured variable) updated in register form: r = v, r op= v and the steps
class register_ref_store_tests : public suite {
public:
	register_ref_store_tests() : suite("Register Reference Store") {}

	void forge_tests() override {
		test("an_update_through_a_reference_is_a_register_instruction", [this]() {
			const std::string source = R"(
				void every(int& r, int v) { r += v; r -= 1; r *= 3; r /= 2; r %= 1000; r &= 255; r |= 1; r ^= 7; r <<= 2; r >>= 1; }
				int valued(int& r, int v) { int a = (r = v); int b = (r += 2); return a * 100 + b; }
				void text(string& r, string s) { r += s; r += 'c'; }
				int alias(int k) { auto& q = k; q += 2; q *= 3; return k; }
				function<int(int)> counter(int start) { int total = start; return [&total](int x) -> int { total += x; return total; }; }
				string run() {
					int k = 11; every(k, 6);
					string s = "a"; text(s, "b");
					auto f = counter(3); f(4);
					return `${k} ${valued(k, 5)} ${k} ${s} ${alias(4)} ${f(1)}`;
				}
				run();
			)";
			agree(source, "60 507 7 abc 18 8");
			for (const char* name : {"every", "valued", "text", "alias", "<lambda>"}) {   // a captured variable is no reference declaration: a local's own word
				const std::string body = listing(source, name);
				check_true(body.find(std::string(name) == "<lambda>" ? "SLOT_COMPOUND" : "REF_STORE") != std::string::npos, std::string(name) + ": " + body);
				check_true(body.find("stack COMPOUND_STORE") == std::string::npos && body.find("stack STORE") == std::string::npos, std::string(name) + ": " + body);
			}
		});

		test("every_operator_over_every_place", [this]() {
			agree(R"(
				class P { int n = 40; float f = 2.5; var v = 7; }
				void ints(int& r) { r += 5; r -= 2; r *= 3; r /= 2; r %= 50; r &= 62; r |= 5; r ^= 3; r <<= 3; r >>= 1; ++r; r--; r++; --r; }
				void floats(float& r) { r += 5; r -= 0.5; r *= 3; r /= 2; r %= 7.25; ++r; r--; }
				void any(var& r) { r += 5; r -= 2; r *= 3; r /= 2; ++r; r--; }
				string run() {
					int n = 9; float f = 1.25; var a = 3; var b = 4.5; P p;
					array<int> xs = [10, 20, 30]; array<float> fs = [1.5, 2.5]; array<var> vs = [1, 2.5, "t"];
					map<string, int> m = {"a": 1, "b": 2}; map<string, var> mv = {"x": 1, "y": 2.5};
					for (int i = 0; i < 3; ++i) {
						ints(n); ints(p.n); ints(xs[1]); ints(m["b"]);
						floats(f); floats(p.f); floats(fs[1]);
						any(a); any(b); any(p.v); any(vs[0]); any(vs[1]); any(mv["x"]); any(mv["y"]);
						for (auto& e : xs) { e += 1; ++e; e *= 2; }
						for (auto& e : fs) { e /= 2; e--; }
						for (auto& [k, v] : m) { v += 3; v++; }
					}
					return `${n} ${f} ${a} ${b} ${p.n} ${p.f} ${p.v} ${xs} ${fs} ${vs} ${m} ${mv}`;
				}
				run();
			)");
		});

		test("the_result_of_an_update_is_a_value", [this]() {
			agree(R"(
				int next(int& seed) { return seed = (seed * 1103 + 12345) & 0xFFFFF; }
				int take(int& at) { return at++; }
				int give(int& at) { return --at; }
				float half(float& f) { return f /= 2; }
				var any(var& v, var by) { return v += by; }
				string join(string& s, string t) { return s += t; }
				string put(string& s, string t) { return s = t; }
				bool flip(bool& b) { return b = !b; }
				string run() {
					int seed = 7; int at = 5; float f = 9.0; var v = 1; var w = 1.5; string s = "a"; bool b = true;
					string out = "";
					for (int i = 0; i < 3; ++i) {
						out += `${next(seed)} ${take(at)} ${at} ${give(at)} ${half(f)} ${any(v, i)} ${any(w, 1)} ${any(v, 0.5)} ${flip(b)} `;
						string t = join(s, "b"); s += "!"; out += `${t} ${s} `;
						string u = put(s, t); s += "?"; out += `${u} ${t} ${s};`;
						v = i;
						int x = 0; int y = 0; int& r = x; y = r = i + 3; y += r += 2; out += `${x} ${y} `;
						int left = 10; int& l = left; int turns = 0; while ((l -= 3) > 0) { turns += 1; } for (; (l += 2) < 9;) { ++turns; } while (l-- > 0) { turns++; }
						int up = 0; auto more = [&up]() { return up += 2; }; while ((up += 1) < 20) { more(); turns = turns + 1; } out += `${left} ${up} ${turns} `;
					}
					return out;
				}
				run();
			)");
		});

		test("a_store_converts_into_what_the_reference_names", [this]() {
			agree(R"(
				enum Color { Red, Green, Blue }
				string take(auto f) { try { f(); return "ok"; } catch (e) { return `[${e} ${e.line}]`; } }
				void add(int& r, var v) { r += v; }
				void put(int& r, var v) { r = v; }
				void addf(float& r, var v) { r += v; }
				void putf(float& r, var v) { r = v; }
				void adds(string& r, var v) { r += v; }
				void addv(var& r, var v) { r += v; }
				void putv(var& r, var v) { r = v; }
				void paint(Color& r, Color v) { r = v; }
				string run() {
					string out = "";
					int n = 1; float f = 1.0; string s = "s"; var v = 1; Color c = Color::Red; char ch = 'a';
					for (int i = 0; i < 2; ++i) {
						out += take([&]() { add(n, 1.5); }); out += take([&]() { add(n, 2.0); }); out += take([&]() { add(n, "x"); }); out += take([&]() { add(n, true); });
						out += take([&]() { add(n, 'a'); }); out += take([&]() { put(n, 2.5); }); out += take([&]() { put(n, "x"); }); out += take([&]() { put(n, null); });
						out += take([&]() { addf(f, 1); }); out += take([&]() { putf(f, 3); }); out += take([&]() { putf(f, "x"); });
						out += take([&]() { adds(s, 1); }); out += take([&]() { adds(s, 'c'); }); out += take([&]() { adds(s, "t"); });
						out += take([&]() { addv(v, 1.5); }); out += take([&]() { putv(v, "text"); }); out += take([&]() { addv(v, "more"); }); out += take([&]() { addv(v, 1); }); out += `${v}`;
						out += take([&]() { putv(v, 3); }); out += take([&]() { putv(v, Color::Blue); }); out += `${v}`; out += take([&]() { addv(v, 1); }); out += `${v}`; putv(v, 1);
						out += take([&]() { paint(c, Color::Green); }); out += `${c}`; c = i == 0 ? Color::Red : Color::Blue;
						var w = 1; var x = Color::Red; out += take([&]() { put(w, 2.5); }); out += take([&]() { add(w, 2.5); }); out += take([&]() { put(w, 7); }); out += take([&]() { putf(w, 7); }); out += `${w}`;
						out += take([&]() { put(x, Color::Green); }); out += `${x}`; out += take([&]() { add(x, 1); }); out += `${x}`; x = Color::Red; out += take([&]() { putv(x, Color::Blue); }); out += `${x}`;
						out += `${n} ${f} ${s} ${v};`;
					}
					return out;
				}
				run();
			)");
		});

		test("a_fault_is_raised_at_the_update_and_changes_nothing", [this]() {
			agree(R"(
				string take(auto f) { try { f(); return "ok"; } catch (e) { return `[${e} ${e.line}]`; } }
				void add(int& r, int v) { r += v; }
				void sub(int& r, int v) { r -= v; }
				void mul(int& r, int v) { r *= v; }
				void div(int& r, int v) { r /= v; }
				void mod(int& r, int v) { r %= v; }
				void shl(int& r, int v) { r <<= v; }
				void up(int& r) { ++r; }
				void down(int& r) { r--; }
				string run() {
					string out = "";
					int top = 9223372036854775807; int low = -9223372036854775807 - 1; int n = 6; array<int> xs = [9223372036854775807, 6];
					for (int i = 0; i < 2; ++i) {
						out += take([&]() { add(top, 1); }); out += take([&]() { sub(low, 1); }); out += take([&]() { mul(top, 2); }); out += take([&]() { div(n, 0); }); out += take([&]() { mod(n, 0); });
						out += take([&]() { div(low, -1); }); out += take([&]() { shl(n, 64); }); out += take([&]() { shl(n, -1); }); out += take([&]() { up(top); }); out += take([&]() { down(low); });
						out += take([&]() { add(xs[0], 1); }); out += take([&]() { up(xs[0]); }); out += take([&]() { div(xs[1], 0); });
						out += `${top} ${low} ${n} ${xs};`;
					}
					return out;
				}
				run();
			)");
		});

		test("an_element_that_moved_or_left_is_followed_or_raises", [this]() {
			agree(R"(
				string take(auto f) { try { f(); return "ok"; } catch (e) { return `[${e} ${e.line}]`; } }
				int grown(array<int>& xs) { for (int i = 0; i < 100; ++i) { xs.push(i); } return 1; }
				void late(int& r, array<int>& xs) { r += grown(xs); r = grown(xs) + r; ++r; }
				void drop(int& r, array<int>& xs) { xs.clear(); r += 1; }
				void drop_step(int& r, array<int>& xs) { xs.clear(); ++r; }
				void drop_store(int& r, array<int>& xs) { xs.clear(); r = 1; }
				void drop_key(int& r, map<string, int>& m) { m.remove("a"); r += 1; }
				void drop_text(string& r, array<string>& ss) { ss.clear(); r += "x"; }
				string run() {
					string out = "";
					for (int i = 0; i < 2; ++i) {
						array<int> xs = [1, 2, 3]; late(xs[1], xs); out += `${xs[1]} ${xs.size()} `;
						int& r = xs[2]; xs.insert(0, 50); r += 5; ++r; out += `${xs[2]} ${xs[3]} `; xs.remove(0); r = 77; out += `${xs[2]} `;
						array<int> a = [1, 2]; out += take([&]() { drop(a[1], a); }); a = [1, 2]; out += take([&]() { drop_step(a[1], a); }); a = [1, 2]; out += take([&]() { drop_store(a[1], a); });
						map<string, int> m = {"a": 1, "b": 2}; out += take([&]() { drop_key(m["a"], m); }); out += `${m}`;
						array<string> ss = ["p", "q"]; out += take([&]() { drop_text(ss[0], ss); });
						array<var> vs = [1, 2]; var& q = vs[1]; vs.push(3); q += 4; q = q + 1; ++q; vs.pop(); vs.pop(); out += take([&]() { q += 1; });
						out += `${a} ${ss} ${vs};`;
					}
					return out;
				}
				run();
			)");
		});

		test("a_reference_passed_on_names_the_same_variable", [this]() {
			agree(R"(
				class P { int n = 1; string s = "p"; void grow() { int& r = n; r += 2; ++r; string& t = s; t += "g"; } }
				void inner(int& r) { r += 1; r *= 2; ++r; }
				void outer(int& r) { inner(r); r -= 1; int& q = r; q += 10; inner(q); auto f = [&]() { r += 3; q++; }; f(); r = r + 1; }
				void texts(string& r) { string& q = r; q += "1"; r += "2"; string keep = r; q += "3"; r += keep; r += r; }
				string run() {
					string out = "";
					int k = 4; array<int> xs = [1, 2]; P p; map<string, int> m = {"k": 3}; string s = "s"; array<string> ss = ["e"];
					for (int i = 0; i < 3; ++i) {
						outer(k); outer(xs[1]); outer(p.n); outer(m["k"]); p.grow();
						s = "s"; texts(s); texts(ss[0]); ss[0] = ss[0].substr(0, 3); p.s = "p"; texts(p.s);
						out += `${k} ${xs} ${p.n} ${p.s} ${m} ${s} ${ss};`;
					}
					return out;
				}
				run();
			)");
		});

		test("a_local_takes_every_operator_in_a_register_instruction", [this]() {
			const std::string source = R"(
				int ints(int a, int b) { int n = a; n /= b; n %= 1000; n &= 255; n |= 1; n ^= 7; n <<= 2; n >>= 1; while ((n %= 97) > 5) { n /= 2; } return n; }
				float floats(float a, float b) { float f = a; f %= b; f /= 2; f %= 3; return f; }
				var any(var a, var b) { var v = a; v /= b; v %= 1000; v <<= 2; v |= 1; int used = (v ^= 3); return v + used; }
				var real(var a, var b) { var v = a; v /= b; v %= 3; return v; }
				int shared(int a, int b) { int n = a; auto up = [&n](int by) -> int { n %= 1000; n <<= by; return n; }; n /= b; n ^= up(2); return n + up(1); }
				string run() { string out = ""; for (int i = 1; i < 4; ++i) { out += `${ints(1234, i)} ${floats(9.5, i)} ${any(1234, i)} ${real(9.5, 0.5 * i)} ${shared(1234, i)};`; } return out; }
				run();
			)";
			agree(source);
			for (const char* name : {"ints", "floats", "any", "real", "shared", "<lambda>"}) {
				const std::string body = listing(source, name);
				check_true(body.find("REF_STORE") != std::string::npos && body.find("stack COMPOUND_STORE") == std::string::npos, std::string(name) + ": " + body);
			}
		});

		test("a_local_divided_by_zero_or_shifted_out_of_range_raises_and_keeps_its_value", [this]() {
			agree(R"(
				string div(int n, int by) { try { n /= by; } catch (e) { return `[${e} ${e.line} ${n}]`; } return `${n} `; }
				string mod(int n, int by) {
					try {
						n %= by;
					} catch (e) { return `[${e} ${e.line} ${n}]`; }
					return `${n} `;
				}
				string shl(int n, int by) { try { n <<= by; } catch (e) { return `[${e} ${e.line} ${n}]`; } return `${n} `; }
				string shr(int n, int by) { try { n >>= by; } catch (e) { return `[${e} ${e.line} ${n}]`; } return `${n} `; }
				string vary(var v, var by) {
					string out = "";
					try { v /= by; } catch (e) { out += `[${e} ${v}]`; }
					try { v %= by; } catch (e) { out += `[${e} ${v}]`; }
					try { v <<= by - 1; } catch (e) { out += `[${e} ${v}]`; }
					try { int used = (v >>= by + 64); out += `${used}`; } catch (e) { out += `[${e} ${v}]`; }
					return out + `${v} `;
				}
				string shared(int by) {
					int n = 9; string out = "";
					auto all = [&n](int k) { n /= k; n %= k; n <<= k; n >>= k; };
					try { all(by); } catch (e) { out += `[${e} ${n}]`; }
					try { n %= by; } catch (e) { out += `[${e} ${n}]`; }
					try { n <<= by - 1; } catch (e) { out += `[${e} ${n}]`; }
					try { n /= by; } catch (e) { out += `[${e} ${n}]`; }
					return out + `${n} `;
				}
				string run() {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						for (int by : [3, 0, 64, -1, 63]) { out += div(100, by) + mod(100, by) + shl(100, by) + shr(100, by) + shared(by) + vary(100, by) + vary(7.5, by) + vary("t", by); }
						out += div(-9223372036854775807 - 1, -1) + mod(-9223372036854775807 - 1, -1) + ";";
					}
					return out;
				}
				run();
			)");
		});

		test("a_class_value_behind_a_reference_runs_its_operators", [this]() {
			agree(R"(
				string trace = "";
				class V {
					int x = 0;
					V(int a) { x = a; }
					V(const V& o) { x = o.x; trace += "c"; }
					V& operator+=(const V& o) { x += o.x; trace += "+"; return this; }
					V& operator=(const V& o) { x = o.x; trace += "="; return this; }
					~V() { trace += "~"; }
				}
				class W { int x = 0; W(int a) { x = a; } W operator+(const W& o) { return W(x + o.x); } }
				void add(V& r, const V& v) { r += v; }
				void put(V& r, const V& v) { r = v; }
				void addw(W& r, W v) { r += v; }
				string run() {
					V a = V(1); V b = V(2); array<V> vs = [V(5), V(6)]; W w = W(3); W z = W(4);
					trace = "";
					for (int i = 0; i < 2; ++i) { add(a, b); put(b, a); add(vs[0], a); put(vs[1], vs[0]); trace += ";"; }
					addw(w, z); addw(w, z);
					string out = `${a.x} ${b.x} ${vs[0].x} ${vs[1].x} ${w.x} ${trace}`;
					return out;
				}
				run();
			)");
		});

		test("a_reference_to_const_takes_no_update", [this]() {
			for (const char* body : {"r += 1;", "r = 2;", "++r;", "r--;", "int x = (r = 2);"}) {
				agree(std::string("void f(const int& r) { [[warn_mode]]; ") + body + " } string run() { int n = 1; try { f(n); } catch (e) { return `${e}`; } return `${n}`; } run();");
				agree(std::string("string run() { [[warn_mode]]; const int n = 1; try { auto g = [&n]() { auto& r = n; ") + body + " }; g(); } catch (e) { return `${e}`; } return `${n}`; } run();");
			}
		});

		test("closures_share_a_variable_and_a_by_value_capture_keeps_its_own", [this]() {
			agree(R"(
				string run() {
					string out = "";
					int n = 1; float f = 0.5; string s = "s"; var v = 1;
					auto up = [&n, &s](int by) { n += by; ++n; s += "u"; return n; };
					auto down = [&n, &v]() { n -= 1; v += 0.5; n--; return n; };
					auto own = [=](int by) -> int { n += by; ++n; f *= 2; s += "o"; v = v + 1; return n + s.size(); };
					auto copy = own;
					for (int i = 0; i < 4; ++i) {
						out += `${up(i)} ${down()} ${own(i)} ${own(1)} ${copy(2)} `;
						n += 100; n = n - 99; ++n; s += "r"; f += 1; v += 1;
						out += `${n} ${f} ${s} ${v};`;
					}
					return out;
				}
				run();
			)");
			agree(R"(
				array<function<int()>> made(int k) {
					array<function<int()>> fs; int shared = 0;
					for (int i = 0; i < 3; ++i) { int own = i * 10; fs.push([&own, &shared, k]() -> int { own += 1; shared += own; k += 1; return shared * 100 + k; }); shared += own; }
					shared += 1000;
					return fs;
				}
				string run() {
					string out = "";
					auto fs = made(2); auto gs = made(7);
					for (int r = 0; r < 3; ++r) { for (auto& f : fs) { out += `${f()} `; } for (auto& g : gs) { out += `${g()} `; } }
					return out;
				}
				run();
			)");
		});

		test("a_coroutine_resumed_after_its_captured_variable_changed", [this]() {
			agree(R"(
				int n = 1; string s = "";
				coroutine int walk(int by) { int own = 0; while (n < 100) { n += by; ++n; own += n; auto add = [&own](int k) { own += k; }; add(1); yield own; n = n + 1; own += 1; } }
				string run() {
					string out = "";
					auto c = walk(3);
					for (int i = 0; i < 4; ++i) { if (!c.done()) { out += `${c.next()} `; } n *= 2; out += `${n} `; }
					return out + `${n} ${s}`;
				}
				run();
			)");
		});

		test("a_container_or_a_handle_through_a_reference", [this]() {
			agree(R"(
				class N { int v = 0; N(int a) { v = a; } ~N() { gone += v; } }
				int gone = 0;
				void put(shared_ptr<N>& r, shared_ptr<N> v) { r = v; }
				int put_used(array<int>& r, array<int> v) { array<int> got = (r = v); got.push(9); r.push(1); return got.size() * 10 + r.size(); }
				void putv(var& r, var v) { r = v; }
				string run() {
					string out = "";
					shared_ptr<N> h = new N(1); array<shared_ptr<N>> hs = [new N(10), null];
					for (int i = 0; i < 2; ++i) {
						put(h, new N(100)); put(hs[0], h); put(hs[1], hs[0]); put(h, null); out += `${gone} ${hs[1].v} `;
						array<int> xs = [1]; array<int> ys = [4, 5]; out += `${put_used(xs, ys)} ${xs} ${ys} `;
						var v = 1; putv(v, ys); v.push(3); putv(v, "t"); putv(v, h); putv(v, 2); putv(v, 2.5); putv(v, true); out += `${v} ${ys};`;
					}
					return out;
				}
				run();
			)");
		});

		test("a_reference_updated_in_parallel_lanes", [this]() {
			agree(R"(
				void add(int& r, int v) { r += v; ++r; r = r + 1; }
				void text(string& r, string s) { r += s; }
				int one(int i) { int own = i; add(own, 2); string s = "a"; text(s, "bc"); array<int> xs = [1, 2]; add(xs[1], i); int& q = own; q *= 3; q = q - 1; return own + s.size() * 100 + xs[1] * 1000; }
				string run() {
					array<int> out; out.resize(64);
					for (int i = 0; i < 64; ++i) { out[i] = i; } parallel_for (auto& x : out) { x = one(x); x += 1; ++x; }
					int sum = 0; for (int x : out) { sum += x; }
					return `${sum} ${out[7]}`;
				}
				run();
			)");
		});

		test("a_reloaded_body_updates_the_variable_it_is_given", [this]() {
			for (int way = 0; way < k_ways; ++way) {
				auto eng = engine_for(way);
				eng->execute("class P { int a = 1; int n = 5; } P p; void add(int& r) { r += 1; } int run() { add(p.n); int k = 1; add(k); return p.n * 10 + k; }");
				check_eq(int64_t(62), eng->execute("run();").as_int());
				eng->execute("class P { int n = 5; int a = 1; int b = 2; } void add(int& r) { r += 2; r *= 2; }");
				check_eq(int64_t(166), eng->execute("run();").as_int());
			}
		});
	}

private:
	static constexpr int k_ways = 5;
	static const char* way_name(int way) {
		static constexpr const char* k_names[k_ways] = {"interpreter", "vm", "vm-reference in registers", "registers", "loops in registers"};
		return k_names[way];
	}
	static std::shared_ptr<engine> engine_for(int way) {
		auto eng = make_default_engine();
		eng->set_backend(way == 0 ? backend_type::interpreter : backend_type::vm);
		if (way == 2) { eng->vm_reference_mode(true); }
		if (way >= 2) { jai::detail::engine_access::register_vm(*eng, true); }
		if (way == 4) { jai::detail::engine_access::register_loops(*eng, jai::detail::engine_access::loops::never); }
		return eng;
	}
	static std::string answer(engine& eng, const std::string& source) {
		try {
			return eng.execute(source).as_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + eng.format_stack_trace();
		}
	}

	// the program's answer (a value, or its error and trace) is the interpreter's on every way the VM runs it
	void agree(const std::string& source, const std::string& expected = "") {
		const std::string oracle = answer(*engine_for(0), source);
		check_true(oracle.find("parse failed") == std::string::npos && oracle.find("static check failed") == std::string::npos, oracle);
		if (!expected.empty()) { check_eq(expected, oracle); }
		for (int way = 1; way < k_ways; ++way) { check_eq(oracle, answer(*engine_for(way), source), way_name(way)); }
	}

	static std::string listing(const std::string& source, const std::string& function) {
		auto eng = engine_for(4);
		std::string found;
		eng->disassembly_sink([&](const std::string& text, const std::string&) {
			if (const size_t at = text.find("== reg " + function + " ("); at != std::string::npos) { found = text.substr(at); }
		});
		(void)answer(*eng, source);
		return found;
	}
};

} // namespace jai::foundry::tests

using register_ref_store_tests = jai::foundry::tests::register_ref_store_tests;
FOUNDRY_REGISTER(register_ref_store_tests)
