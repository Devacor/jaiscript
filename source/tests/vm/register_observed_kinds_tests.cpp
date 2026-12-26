#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <string>
#include <thread>

namespace jai::foundry::tests {

// Loops kept in registers over variables of no declared type: the body is watched for an interval, then translated again over the kinds it held
// (vm_backend::observe_loop). Each program on the interpreter, the VM and the register form with its loops as blocks and in registers, watched
// from the first poll or once hot
class register_observed_kinds_tests : public suite {
	using loops = jai::detail::engine_access::loops;

public:
	register_observed_kinds_tests() : suite("Register Observed Kinds") {}

	void forge_tests() override {
		// ints, floats and a bool in vars: the sums, compares and steps over them; each var takes a value of any kind after the loop
		test("numbers_and_bools_hold_their_kinds", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var total = 0; var x = 0.0; var even = false; var steps = 0;
					for (var i = 0; i < n; ++i) {
						x = x * 0.5 + i;
						even = i % 2 == 0;
						if (even) { total += i * 3; } else { total = total - 1; }
						if (x > 10.0 && even) { ++steps; }
						var half = total / 2;
						steps += half & 1;
					}
					string kinds = `${reflect::type_name(total)} ${reflect::type_name(x)} ${reflect::type_name(even)} ${reflect::type_name(n)}`;
					string was = `${total} ${x} ${even} ${steps}`;
					total = "text"; x = [1]; even = null; n = 'c'; steps = 0.5;
					return `${kinds} | ${was} | ${total} ${x} ${even} ${n} ${steps}`;
				}
				run(40) + "\n" + run(7) + "\n" + run(41);
			)"));
		});
		// The error, its line and the value the variable kept
		test("an_overflow_or_a_division_by_zero_is_caught_with_every_variable_as_it_stands", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var big = 9223372036854775780; var small = 3; string log = "";
					for (var i = 0; i < n; ++i) {
						try { big += 1; } catch (e) { log += `${e}@${e.line} ${big} ${i};`; big = big - 5; }
						try { small = small * 1000003; } catch (e) { log += `${e}@${e.line} ${small};`; small = i; }
						try { small = small / (i % 5); } catch (e) { log += `${e}@${e.line} ${small};`; small = 7; }
					}
					string kinds = `${reflect::type_name(big)} ${reflect::type_name(small)}`;
					big = "b"; small = false;
					return `${log} ${kinds} ${big} ${small}`;
				}
				run(50);
			)"));
		});
		test("an_uncaught_overflow_names_its_lines", [this]() {
			check_held(agree(R"(
				function inner(var n) {
					var sum = 9223372036854775000;
					for (var i = 0; i < n; ++i) {
						var step = i * 2;
						sum = sum +
							step;
					}
					return sum;
				}
				function outer(var n) {
					var got = 0;
					while (n < 100) {
						got += inner(n);
						got = 0;
						n = n + 7;
					}
					return got;
				}
				outer(3);
			)"));
		});
		// int / int truncates, and a variable that turns float mid-loop goes on as one
		test("an_int_that_meets_a_float_becomes_one", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var t = 0; var q = 7; var d = 1;
					string log = "";
					for (var i = 0; i < n; ++i) {
						if (i == 20) { log += `${reflect::type_name(t)}${t} `; }
						if (i >= 20) { t += 0.5; } else { t += 1; }
						if (i == 30) { q = 7.0; }
						q = q / 2 + 20 / 3;
						d = i > 35 ? i * 1.5 : i;
						log += `${q},${d};`;
					}
					string kinds = `${reflect::type_name(t)} ${reflect::type_name(q)} ${reflect::type_name(d)}`;
					t = "s"; q = null; d = true;
					return `${log}${kinds} ${t} ${q} ${d}`;
				}
				run(45);
			)"));
		});
		// text, null, a char, a float, an array and an object with a destructor in turn: the form is left, taken again, and given up
		test("a_variable_of_many_kinds_goes_back_to_the_general_form", [this]() {
			const cell_counters counted = agree(R"(
				class Loud { int n = 0; Loud(int a) { n = a; } ~Loud() { log += `~${n}`; } }
				string log = "";
				function run(var n) {
					var x = 0; var count = 0; var out = 0;
					for (var i = 0; i < n; ++i) {
						count = count + 1;
						x = i;
						x = x + 1;
						out += x;
						if (i % 11 == 10) { x = `s${x}`; log += x; }
						if (i % 13 == 12) { x = null; log += `${x == null}`; }
						if (i % 17 == 16) { x = 'c'; log += reflect::type_name(x); }
						if (i % 19 == 18) { x = i * 0.5; log += `${x + 1}`; }
						if (i % 23 == 22) { x = Loud(i); log += `${x.n}`; x = 5; log += "."; }
						if (i % 29 == 28) { x = [i]; log += `${x}`; }
					}
					string kinds = `${reflect::type_name(x)} ${reflect::type_name(count)}`;
					x = Loud(-1); x = "end"; count = "c";
					return `${log} ${out} ${kinds} ${x} ${count}`;
				}
				run(400);
			)");
			check_true(counted.observed_leaves > 0, "a value of another kind left the form");
			check_true(counted.observed_forms <= 3 && counted.observed_leaves <= 24, "the form is given up: " + std::to_string(counted.observed_forms) + " forms, " + std::to_string(counted.observed_leaves) + " leaves");
		});
		// A T& argument, a call argument captured ahead of a write, over variables the form holds by their kinds
		test("a_reference_to_a_held_variable_writes_any_kind", [this]() {
			check_held(agree(R"(
				function set(var& slot, var value) { slot = value; return reflect::type_name(slot); }
				function show(var a, var b, var c) { return `${a}/${b}/${c}`; }
				function run(var n) {
					var x = 0; var y = 0.5; var z = 0; string log = "";
					for (var i = 0; i < n; ++i) {
						x = x + i; y = y + 0.25; z = z + 1;
						if (i == 25) { log += set(x, x + 1); log += ` ${reflect::type_name(x)}${x} `; }
						if (i == 28) { log += set(y, "now text"); log += ` ${reflect::type_name(y)}${y} `; y = 1.5; }
						if (i == 31) { log += show(z, z = "late", z); z = 3; }
						if (i == 33) { log += show(x, set(x, 'q'), x); x = 1; }
					}
					string kinds = `${reflect::type_name(x)} ${reflect::type_name(y)} ${reflect::type_name(z)}`;
					x = "s"; y = [2]; z = null;
					return `${log} ${kinds} ${x} ${y} ${z}`;
				}
				run(40) + "\n" + run(26) + "\n" + run(60);
			)"));
		});
		// A slot of the frame boxed beside the held ones, a stack read, a coroutine's slot boxed over a loop that holds its own: an int set from a held
		// var stays an int
		test("a_frame_that_stays_in_the_form_keeps_its_slots_headers", [this]() {
			check_held(agree(R"(
				void grow(var& x) { auto more = [&x]() { x = x + 1; }; more(); }
				void retype(var& x) { x = "text"; }
				int deep() { debug::stack(); return 1; }
				string run(int n, int how) {
					var a = 1; int b = 0; var box = grow; var other = retype;
					for (int i = 0; i < n; ++i) {
						a = a + 1;
						if (i == n - 1) {
							switch (how) {
								case 0: try { throw 10; } catch (c) { box(c); } break;
								case 1: debug::stack(); break;
								case 2: debug::locals(); break;
								default: deep(); break;
							}
							b = a;
							try { other(b); return `LOST ${b}`; } catch (e) { return `int ${b}`; }
						}
					}
					return "";
				}
				int took = 0;
				coroutine int steps(int n) {
					int p = 1; int a = 1; int q = 1; int b = 1; int r = 1; int c = 1; int s = 1; int d = 1; int t = 1; int e = 1; var box = grow; var other = retype;
					for (int k = 0; k < n; ++k) {
						if (k == n - 2) {
							box(p); box(q); box(r); box(s); box(t);
							for (auto i : [0, 1, 2, 3, 4]) {
								try {
									switch (i) { case 0: other(a); break; case 1: other(b); break; case 2: other(c); break; case 3: other(d); break; default: other(e); break; }
									took += i + 1;
								} catch (error) { }
							}
						}
						yield k;
					}
				}
				string beside(int n) {
					var a = 1; var b = 2; var c = 3; int d = 0;
					auto g = steps(n);
					for (int i = 0; i < n - 1; ++i) { a = a + 1; b = b + a; c = c + 1; d = a; d = b; d = d + g.next(); }
					a = "text";
					return `${a} ${b} ${c} ${d} took ${took}`;
				}
				string all(int n) { return run(n, 0) + "|" + run(n, 1) + "|" + run(n, 2) + "|" + run(n, 3) + "|" + beside(n); }
				all(40) + " " + all(12000);
			)"));
		});
		// An auto parameter takes a value of any kind where its argument stood under a var's stamp, and locks where it did not
		test("whatever_keeps_a_held_variables_value_keeps_a_vars", [this]() {
			check_held(agree(R"(
				function tk(auto q) { try { q = "u"; } catch (e) { return "locked "; } return "var "; }
				function two(auto a, auto b) { return tk(a) + tk(b); }
				function back(var n, var v) { for (var i = 0; i < n; i += 1) { v = v + 1; if (i == n - 2) { return v; } } return n; }
				function last(var n, var v) { for (var i = 0; i < n; i += 1) { v = v + 1; } return v; }
				class Box { var held = 0; };
				function run(var n, var v) {
					string out; var ys = [0, 0.5, true]; array<var> zs; map<string, var> m; Box box;
					for (var i = 0; i < n; i += 1) {
						v = v + 1;
						if (i == n - 2) {
							out += tk(v) + tk(v + 1) + tk(-v) + tk(v++) + tk(++v) + tk(v = 5) + tk(v += 5) + "| ";
							out += tk((i > 0) ? v : i) + tk((i > 0) ? v : 7) + tk((i < 0) ? v : 7) + two(v, i) + two(v, v = 3) + tk([v][0]) + "| ";
							ys[0] = v; ys.push(v); zs.push(v); m["a"] = v; box.held = v;
							out += tk(ys[0]) + tk(ys.back()) + tk(zs[0]) + tk(m["a"]) + tk(box.held) + "| ";
							auto took = v; auto given = (v = 8); auto sum = v + 1; int typed = v; int arm = (i > 0) ? v : i; float wide = (i > 0) ? v : i;
							out += tk(took) + tk(given) + tk(sum) + tk(typed) + tk(arm) + tk(wide) + `${took} ${given} ${sum} ${typed} ${arm} ${wide}`;
						}
					}
					return out + tk(v);
				}
				run(40, 1) + run(40, 1.5) + tk(back(40, 1)) + tk(back(40, 1.5)) + tk(last(40, 1)) + tk(last(41, 0.5)) + run(30, 2);
			)"));
		});
		// An operator's result stands under its kind's own stamp, also where it is its operand; an operator of a class, a field, a key and an element take a var's
		test("operators_and_stores_find_a_vars_value", [this]() {
			check_held(agree(R"(
				function tk(auto q) { try { q = "u"; } catch (e) { return "locked "; } return "var "; }
				class Num {
					string less;
					string operator+(auto q) { return "+" + tk(q); }
					string operator%(auto q) { return "%" + tk(q); }
					bool operator<(auto q) { less = tk(q); return true; }
					string operator[](auto q) { return "[]" + tk(q); }
				};
				class Sum { string s; void operator+=(auto q) { s += tk(q); } };
				class In { var held = 0; };
				class Out { shared_ptr<In> in = make_shared<In>(); };
				function run(var n, var v) {
					string out; var b = true; Num num; var u = num; var sums = [Sum(), 1]; Out o; map<var, int> keys; map<var, int> summed; var loose = {1: 2};
					loose.clear();
					for (var i = 0; i < n; i += 1) {
						v = v + 1; b = i > 2;
						if (i == n - 2) {
							out += "own " + tk(b && b) + tk(!b) + tk(b || i > 3) + tk(cast<int>(v)) + tk(cast<bool>(b)) + tk(math::trunc(v)) + tk(math::max(v, i)) + tk(math::abs(v)) + tk(~i) + tk(+v);
							out += "| kept " + tk(v ?? 2) + tk(v ? v : i) + tk((v > 1 && b) ? v : 2) + (u + v) + (u % v) + (u + 1) + (u + (v + 1)) + u[v];
							if (u < v) { out += u.less; }
							sums[0] += v; o.in.held = v; out += sums[0].s + tk(o.in.held); o.in.held = v + 1; out += tk(o.in.held);
							keys[v] = 1; summed[v + 1] = 1; loose[v] = v; out += "| " + tk(keys.keys()[0]) + tk(summed.keys()[0]) + tk(loose.keys()[0]) + tk(loose[v]);
						}
					}
					return out;
				}
				run(40, 1) + "\n" + run(41, 1) + "\n" + run(42, 1);
			)"));
		});
		test("a_variable_a_closure_or_a_reference_shares_is_not_held", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var x = 0; var plain = 0;
					var& other = x;
					auto kept = [plain]() { return plain; };
					string log = "";
					for (var i = 0; i < n; ++i) {
						other = other + 2; plain += x;
						if (i == 20) { other = "text"; log += `${x}`; other = 0; }
					}
					string kinds = `${reflect::type_name(x)} ${reflect::type_name(plain)}`;
					string was = `${x} ${plain} ${kept()}`;
					x = [1]; plain = null;
					return `${log} ${kinds} ${was} ${x} ${plain}`;
				}
				run(40);
			)"));
			const cell_counters counted = agree(R"(
				function run(var n) {
					var seen = 0; var x = 0;
					auto bump = [&seen]() { seen = seen + 1; return seen; };
					for (var i = 0; i < n; ++i) { bump(); x = x + seen; if (i == 24) { seen = 0.5; } }
					string was = `${reflect::type_name(seen)} ${seen} ${x}`;
					seen = "s"; x = [1];
					return `${was} ${seen} ${x}`;
				}
				run(40);
			)");
			check_eq(0ull, counted.observed_forms, "a body that shares its cells stays general");
		});
		test("a_throw_from_the_loop_finds_every_variable", [this]() {
			check_held(agree(R"(
				function risky(var i) { if (i % 9 == 8) { throw `no ${i}`; } return i * 2; }
				function run(var n) {
					var sum = 0; var f = 0.0; string log = "";
					for (var i = 0; i < n; ++i) {
						try {
							sum += i;
							f = f + 0.5;
							sum += risky(i);
							f = f + 0.25;
						} catch (e) {
							log += `${e} ${sum} ${f} ${reflect::type_name(sum)} ${reflect::type_name(f)};`;
							sum = `${sum}`; f = null;
							log += `${reflect::type_name(sum)} ${reflect::type_name(f)};`;
							sum = 0; f = 0.0;
						}
					}
					sum = "s"; f = 'c';
					return `${log} ${sum} ${f}`;
				}
				run(50);
			)"));
		});
		test("a_body_calls_itself_from_its_loop_over_other_kinds", [this]() {
			agree(R"(
				function walk(var depth, var seed) {
					var sum = seed; var i = 0; var parts = "";
					while (i < 12) {
						i = i + 1;
						sum = sum + i;
						if (i == 9 && depth > 0) {
							parts = parts + walk(depth - 1, depth % 2 == 0 ? 1 : 0.5) + ",";
							parts = parts + walk(depth - 1, 'c') + ";";
						}
					}
					string kind = reflect::type_name(sum);
					return `${kind}${sum}(${parts})`;
				}
				walk(3, 0) + walk(2, 1.5) + walk(1, 'u');
			)");
		});
		test("elements_of_untyped_and_typed_arrays", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var a = []; var typed = [1, 2, 3, 4]; array<float> fs = [0.5, 1.5, 2.5]; var mixed = [1, 2.5, "x", null, 'c', true];
					var sum = 0; var fsum = 0.0; string log = "";
					for (var i = 0; i < n; ++i) { a.push(i); }
					for (var i = 0; i < n; ++i) {
						sum = sum + a[i];
						sum += typed[i % 4] * 2;
						fsum = fsum + fs[i % 3];
						a[i] = sum;
						var got = mixed[i % 6];
						log += `${reflect::type_name(got)}`;
						if (i == 30) { a[n - 1] = "end"; }
						if (i == n - 2) { log += `${a[n - 1]}`; a[n - 1] = 4; }
					}
					string kinds = `${reflect::type_name(sum)} ${reflect::type_name(fsum)} ${sum} ${fsum}`;
					sum = "s"; fsum = "f";
					return `${log} ${kinds} ${a} ${sum} ${fsum}`;
				}
				run(50);
			)"));
		});
		// var x = a[i], and an element read ahead of a call: the source op leaves the element's reference, the form takes the number behind it
		test("a_number_behind_an_elements_reference", [this]() {
			const cell_counters counted = agree(R"(
				function weigh(var a, var b) { return a * 2.0 + b; }
				function run(var& xs, var ints, array<int>& typed, var flags, var table, var n) {
					var sum = 0.0; var whole = 0; var on = 0;
					for (var i = 0; i < n; ++i) {
						var x = xs[i % 4];
						sum = sum + x * 0.5;
						var k = ints[i % 3]; var t = typed[i % 3];
						whole = whole + k - t;
						sum = sum + xs[(i + 1) % 4] * weigh(k, i);
						var flag = flags[i % 2];
						if (flag) { ++on; }
						var m = table["a"];
						whole += m; whole += ints[(i + 1) % 3];
						x /= 2.0; sum = sum - x;
					}
					return `${sum} ${whole} ${on}`;
				}
				var xs = []; for (var i = 0; i < 4; ++i) { xs.push(i * 0.25); }
				array<int> typed = [4, 5, 6];
				run(xs, [1, 2, 3], typed, [true, false], {"a": 7, "b": 8}, 60) + "\n" + run(xs, [3, 2, 1], typed, [false, false], {"a": 1}, 70);
			)");
			check_held(counted);
			check_eq(0ull, counted.observed_leaves, "every value was of the kind it was seen to be: " + listing_);
			agree(R"(
				string log = "";
				function run(var& xs, var n) {
					var sum = 0.0;
					for (var i = 0; i < n; ++i) {
						var x = xs[i % 5];
						if (i > 30 && i % 9 == 0) { log += `${reflect::type_name(x)}${x} `; x = 1; }
						if (reflect::type_name(x) == "string") { x = 2; }
						sum = sum + x * 0.5;
						if (i == 30) { xs[2] = 7; } if (i == 44) { xs[3] = "text"; } if (i == 58) { xs[3] = null; xs[4] = [1]; }
						if (x == null) { log += "null "; }
					}
					return `${sum}`;
				}
				string tried(var& xs) { try { return run(xs, 80); } catch (e) { return `${e}@${e.line} ${xs}`; } }
				var xs = []; for (var i = 0; i < 5; ++i) { xs.push(i * 0.25); }
				array<float> fs = [0.5, 1.5, 2.5, 3.5, 4.5];
				string first = tried(xs);
				first + "\n" + run(fs, 25) + "\n" + tried(xs) + "\n" + log;
			)");
		});
		test("numbers_an_untyped_array_keeps_under_any_stamp", [this]() {
			check_held(agree(R"(
				string log = "";
				var run(var& xs, var& fs, int n) {
					var sum = 0; var fsum = 0.5; var last = 0;
					for (int i = 0; i < n; ++i) {
						var x = xs[i % 8]; var f = fs[i % 4];
						sum = sum + x; fsum = fsum + f;
						xs[i % 8] = x + 1; last = xs[(i + 3) % 8];
						if (i == 90) { xs[2] = 2.5; } if (i == 97) { xs[2] = 4; }
						if (i == 120) { fs[1] = 3; }
					}
					return `${reflect::type_name(sum)} ${sum} ${fsum} ${last}`;
				}
				int total(array<var>& xs, int n) { int s = 0; for (int i = 0; i < n; ++i) { int x = xs[i]; s += x; } return s; }
				string tried(array<var>& xs, int n) { try { return `${total(xs, n)}`; } catch (e) { return `${e}@${e.line}`; } }
				array<var> xs; for (int i = 0; i < 8; ++i) { xs.push(i * 3); }
				array<var> fs = [0.25, 1.5, 2.0, -1.0];
				log += `${run(xs, fs, 80)}\n${run(xs, fs, 160)}\n`;
				array<var> many; for (int i = 0; i < 300; ++i) { many.push(i); }
				log += tried(many, 300) + "\n" + tried(many, 301) + "\n";
				many[200] = 2.0; log += tried(many, 300) + "\n"; many[200] = 2.75; log += tried(many, 300) + "\n"; many[200] = "t"; log += tried(many, 300) + "\n"; many[200] = null; log += tried(many, 300) + "\n";
				log + `${xs} ${fs}`;
			)"));
		});
		// The containers a loop keeps in registers of their own (HELD_INDEX): each form keeps its own, found again as a frame comes into it
		test("containers_kept_beside_held_kinds", [this]() {
			check_held(agree(R"(
				array<float> field = []; for (int i = 0; i < 100; ++i) { field.push(i * 0.5); }
				array<int> G = [1, 2, 3, 4, 5, 6, 7];
				class Flow {
					array<float> now = field; array<float> next = field; array<int> cells = [1, 0, 1, 1];
					function step(array<int>& line, var scale) {
						var s = 0.0; var count = 0;
						for (int y = 1; y < 9; ++y) {
							int row = y * 10;
							for (int x = 1; x < 9; ++x) {
								next[row + x] = (now[row + x - 1] + now[row + x + 1] + now[row - 10 + x] + now[row + 10 + x]) * 0.25;
								var here = next[row + x];
								s = s + here * scale + field[x];
								count = count + cells[x % 4] + line[x % 3] + G[(x + y) % 7];
								now[x] = next[row + x];
							}
						}
						return `${s} ${count}`;
					}
					function until(var limit) {
						var s = 0; var i = 0;
						while (i < 200 && s < limit) { s = s + G[i % 7] * 3 + cells[i % 4]; G[i % 7] = i; i = i + 1; if (i == 90) { G = [9, 8, 7, 6, 5, 4, 3]; cells = [2, 2, 2, 2]; } }
						do { s = s - cells[i % 4]; --i; } while (i > 0 && s > 5);
						return `${s} ${i}`;
					}
					function always(var n) {
						var s = 0; var i = 0;
						while (true) { s = (s * 3 + cells[i % 4] + G[i % 7]) % 1000003; i = i + 1; if (i >= n) { break; } }
						return `${s}`;
					}
				}
				string run() {
					Flow f; array<int> line = [1, 2, 3]; string r = "";
					for (int i = 0; i < 12; ++i) {
						r += f.step(line, i == 7 ? 2 : 0.5) + " " + f.until(i * 300) + " " + f.always(20 + i) + ";";
						if (i == 4) { f.now = [1.0]; while (f.now.size() < 100) { f.now.push(f.now.size() * 0.125); } line = [7, 8, 9]; }
						if (i == 9) { f.cells = [0, 0, 0, 5]; }
					}
					return r + `${f.next[55]} ${G}`;
				}
				run();
			)"));
			const size_t at = listing_.find("== reg step observed (");
			check_true(at != std::string::npos, listing_);
			const std::string form = listing_.substr(at, listing_.find("\n== ", at) - at);
			for (const char* const kept : { "LOOP_ENTER", "HELD_INDEX_S", "ADD_IK_LT" }) { check_true(form.find(kept) != std::string::npos, std::string(kept) + " in " + form); }
			const cell_counters counted = agree(R"(
				array<int> G = [1, 2, 3, 4];
				function run(array<int>& a, array<int>& b, var n) {
					var s = 0; var other = 1;
					for (int i = 0; i < n; ++i) {
						s = (s * 3 + a[i % 4] + G[i % 4]) % 100003;
						other = other + s;
						if (i % 37 == 36) { other = 0.5; }
						if (i % 37 == 5) { other = 2; }
						if (i % 23 == 11) { a = b; } b[i % 4] = i;
						if (i % 41 == 40) { G = [i, 2, i, 4]; }
					}
					return `${s} ${other}`;
				}
				array<int> x = [1, 2, 3, 4]; array<int> y = [9, 8, 7, 6];
				run(x, y, 300) + ` ${x} ${y} ${G}`;
			)");
			check_held(counted);
			check_true(counted.observed_leaves > 0, "the float left the form");
		});
		test("range_loops", [this]() {
			check_held(agree(R"(
				function run(var data, var text) {
					var total = 0; var h = 5381; var last = 0; var f = 0.5;
					for (var v : data) { total = total + v; f = f + v * 0.5; last = v; }
					for (int v : data) { total = total - v; last = v; }
					for (char c : text) { h = (h * 33 + c) & 65535; }
					map<string, int> m; for (var i = 0; i < 30; ++i) { m[`k${i}`] = i; }
					for (auto [k, v] : m) { total += v; if (v == 25) { last = k; } }
					string kinds = `${reflect::type_name(total)} ${reflect::type_name(h)} ${reflect::type_name(last)} ${total} ${h} ${last} ${f}`;
					total = "t"; h = 'h'; last = 0.5;
					return `${kinds} ${total} ${h} ${last}`;
				}
				var ints = []; for (int i = 0; i < 40; ++i) { ints.push(i); }
				run(ints, "the quick brown fox jumps over the lazy dog") + "\n" + run([1, 2, 3], "ab") + "\n" + run(ints, "the quick brown fox jumps over the lazy dog, twice");
			)"));
		});
		// One loop and nothing else polled: over an array the frame goes on in the form, over text and a map the next call enters it
		test("a_range_loop_alone_ends_its_watch", [this]() {
			for (const char* const data : { "[1, 2, 3, 4, 5, 6, 7, 8, 9, 10]", "\"twelve chars\"", "{\"a\": 1, \"b\": 2, \"c\": 3, \"d\": 4, \"e\": 5, \"f\": 6}" }) {
				const cell_counters counted = agree(std::string("function run(var data) { var total = 1; var rounds = 0; for (var v : data) { total = (total * 3 + rounds) % 1009; rounds += 1; } string was = `${total} ${rounds}`; total = \"t\"; return was + total; }\n") +
					"var data = " + data + "; string all = \"\"; for (int i = 0; i < 12; ++i) { all += run(data) + \";\"; }\nall;");
				check_true(counted.observed_forms > 0, std::string("a form over ") + data);
			}
		});
		// Two ticks a round, a call's and the back edge's: a poll in 1024 of them would always fall on the same one
		test("a_poll_that_falls_on_a_call_moves_on", [this]() {
			for (const char* const ahead : { "", "leaf(1); " }) {
				const std::string source = std::string("function leaf(var i) { if (i % 9 == 8) { return [i][0]; } return i * 2; }\nfunction run(var n) { var total = 0; for (var i = 0; i < n; ++i) { total = total + leaf(i); } return total; }\n") + ahead + "run(9000);";
				auto e = engine_of(backend_type::vm, loops::never);
				check_eq(answer(*engine_of(backend_type::interpreter, loops::never, false), source), answer(*e, source));
				check_held(counters(*e));
			}
		});
		test("a_hot_loop_whose_polls_fall_on_a_call", [this]() {
			for (const char* const ahead : { "", "leaf(1); " }) {
				const std::string source = std::string("int leaf(int i) { array<int> a = [i, 1]; if (i % 9 == 8) { return a[1]; } return a[0] * 2; }\n"
					"int run(int n) { int total = 0; for (int i = 0; i < n; ++i) { int x = i; for (int k = 0; k < 1; ++k) { x = x * 3 + k; x = x & 65535; x = x ^ 21; x = x * 7 + 1; } total = (total + leaf(i) + x) & 65535; } return total; }\n") + ahead + "run(60000);";
				auto e = engine_of(backend_type::vm, loops::when_hot);
				check_eq(answer(*engine_of(backend_type::interpreter, loops::never, false), source), answer(*e, source));
			}
		});
		// None of the host's calls lasts a poll interval
		test("a_hosts_short_calls_add_up_to_a_poll", [this]() {
			auto e = engine_of(backend_type::vm, loops::never);
			e->execute("var total = 0; function step(var n) { var sum = 0; for (var i = 0; i < n; ++i) { sum = sum + i; } total = sum; return sum; }");
			for (int i = 0; i < 400; ++i) { check_eq(std::string("780"), answer(*e, "step(40);")); }
			check_held(counters(*e));
		});
		test("parameters_of_other_kinds_enter_the_general_form", [this]() {
			agree(R"(
				function mix(var a, var b, int typed) {
					var out = a;
					for (var i = 0; i < 8; ++i) { out = out + b; a = a + b; }
					string kinds = `${reflect::type_name(a)} ${reflect::type_name(b)}`;
					a = "x"; b = 'y';
					return `${out} ${kinds} ${a}${b}${typed}`;
				}
				string all = "";
				for (int i = 0; i < 10; ++i) { all += mix(i, 2, i) + ";"; }
				for (int i = 0; i < 12; ++i) { all += mix(i + 0.5, 2, i) + ";"; }
				for (int i = 0; i < 12; ++i) { all += mix("s", "t", i) + ";"; }
				for (int i = 0; i < 10; ++i) { all += mix(i, 2, i) + ";"; }
				all;
			)");
		});
		test("breaks_switches_and_nested_loops", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var count = 0; var i = 0; var hits = 0;
					while (true) {
						i = i + 1;
						if (i > n) { break; }
						if (i % 3 == 0) { continue; }
						switch (i % 4) { case 0: hits = hits + 1; break; case 1: hits = hits + 10; default: hits = hits + 100; }
						for (var j = i; j > 0; j = j - 3) { if (j == 7) { break; } count = count + j; }
						do { count = count - 1; } while (count % 5 != 0 && count > 0);
					}
					string kinds = `${reflect::type_name(count)} ${reflect::type_name(hits)} ${reflect::type_name(i)}`;
					string was = `${count} ${hits} ${i} ${!hits} ${-count} ${~i} ${count == hits} ${count ?? 4}`;
					count = "c"; hits = null; i = [i];
					return `${kinds} ${was} ${count} ${hits} ${i}`;
				}
				run(60) + "\n" + run(61);
			)"));
		});
		test("untyped_fields_beside_untyped_locals", [this]() {
			check_held(agree(R"(
				class Body { var x = 0; var v = 1.5; int hits = 0; float f = 0.0; var any = 0; var bump(var by) { x = x + by; return x; } }
				function run(var n) {
					Body b = Body(); var bodies = [Body(), Body(), Body()]; var sum = 0; var fsum = 0.0;
					for (var i = 0; i < n; ++i) {
						b.x = b.x + i; b.v = b.v * 0.5 + i; b.hits += 1; b.f += b.v; b.any = sum;
						sum = sum + b.x; fsum = fsum + b.v;
						bodies[i % 3].x = sum; bodies[i % 3].v += 0.25; sum -= bodies[i % 3].x - i;
						sum += b.bump(i);
						if (i == 30) { b.x = "t"; try { sum = sum + b.bump(1); } catch (e) { sum = 1; } b.x = 4; }
					}
					string kinds = `${reflect::type_name(b.x)} ${reflect::type_name(b.any)} ${reflect::type_name(sum)}`;
					string was = `${b.x} ${b.v} ${b.hits} ${b.f} ${b.any} ${sum} ${fsum}`;
					b.any = "s"; b.x = null; sum = "sum";
					return `${kinds} ${was} ${b.any} ${b.x} ${sum}`;
				}
				run(50);
			)"));
		});
		test("a_comparator_the_library_calls", [this]() {
			agree(R"(
				var a = []; for (int i = 0; i < 40; ++i) { a.push(i * 7 % 41); }
				a.sort([](var p, var q) { var d = 0; for (var i = 0; i < 4; ++i) { d = d + p - q; } return d < 0; });
				var b = []; for (int i = 0; i < 40; ++i) { b.push(i % 5 == 0 ? i * 0.5 : i); }
				b.sort([](var p, var q) { var d = 0; for (var i = 0; i < 4; ++i) { d = d + p - q; } return d < 0; });
				`${a} ${b}`;
			)");
		});
		test("a_worker_runs_the_form_a_serial_call_left", [this]() {
			check_held(agree(R"(
				function work(var n) { var s = 0; var f = 0.5; for (var i = 0; i < n; ++i) { s = s + i % 7; f = f * 0.5 + s; } return s + f; }
				var serial = 0.0; for (int i = 0; i < 6; ++i) { serial += work(20 + i); }
				array<float> outs = [0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0];
				parallel_for (int i = 0; i < 8; ++i) { outs[i] = work(30 + i); }
				`${serial} ${outs}`;
			)"));
		});
		test("calls_whose_results_have_no_type", [this]() {
			check_held(agree(R"(
				function A(var i, var j) { var ij = i + j - 1; return 1.0 / (ij * (ij - 1) * 0.5 + i); }
				function Av(var& x, var& y, var n) {
					for (var i = 1; i <= n; ++i) {
						var a = 0.0;
						for (var j = 1; j <= n; ++j) { a = a + x[j - 1] * A(i, j); }
						y[i - 1] = a;
					}
				}
				function run(var n) {
					var u = []; var t = [];
					for (var i = 0; i < n; ++i) { u.push(1.0); t.push(0.0); }
					for (var r = 0; r < 4; ++r) { Av(u, t, n); Av(t, u, n); }
					var top = 0.0; for (var i = 0; i < n; ++i) { top = top + u[i] * t[i]; }
					return top;
				}
				`${run(12)}`;
			)"));
		});
		test("masks_and_shifts", [this]() {
			check_held(agree(R"(
				function rot(var x, var n) { return ((x >> n) | (x << (32 - n))) & 0xFFFFFFFF; }
				function run(var rounds) {
					var a = 0x6a09e667; var b = 0xbb67ae85; var w = [];
					for (var i = 0; i < 16; ++i) { w.push(i * 0x01010101 & 0xFFFFFFFF); }
					for (var i = 0; i < rounds; ++i) {
						var s0 = rot(a, 2) ^ rot(a, 13) ^ rot(a, 22);
						var maj = (a & b) ^ (a & 0x3c6ef372) ^ (b & 0x3c6ef372);
						var t = (s0 + maj + w[i % 16]) & 0xFFFFFFFF;
						w[i % 16] = t; b = a; a = (t + b) & 0xFFFFFFFF;
					}
					return `${a} ${b} ${w}`;
				}
				run(64);
			)"));
		});
		// The polls of an ordinary run: one back edge in 1024
		test("a_hot_loop_is_watched_at_its_own_polls", [this]() {
			const std::string source = R"(
				function run(var n) {
					var h = 7; var f = 0.0;
					for (var i = 0; i < n; ++i) { h = (h * 31 + i) & 1048575; f = f * 0.5 + h; }
					string was = `${h} ${f} ${reflect::type_name(h)}`;
					h = "text";
					return `${was} ${h}`;
				}
				run(9000) + run(20);
			)";
			agree(source);
			auto e = engine_of(backend_type::vm, loops::never);
			answer(*e, source);
			check_held(counters(*e));
		});
		test("a_host_function_writes_a_held_variable", [this]() {
			check_held(agree(R"(
				function run(var n) {
					var x = 0; var y = 0; string log = "";
					for (var i = 0; i < n; ++i) {
						x = x + i; y = y + 1;
						if (i == 20) { host_triple(x); log += `${reflect::type_name(x)}${x} `; }
						if (i == 24) { host_replace(y); log += `${reflect::type_name(y)}${y} `; y = 0; }
					}
					string kinds = `${reflect::type_name(x)} ${reflect::type_name(y)}`;
					x = "s"; y = 0.5;
					return `${log}${kinds} ${x} ${y}`;
				}
				run(40);
			)"));
		});
		// A function, a class's field and a program variable of another kind, from a loop that runs in the form; the loop's own function last
		test("a_reload_from_the_loop", [this]() {
			agree(R"(
				int helper(int v) { return v + 1; }
				class Box { var n = 2; int typed = 3; }
				var LOOSE = 4;
				Box box = Box();
				function run(var rounds) {
					var sum = 0; var got = 0; string log = "";
					for (var i = 0; i < rounds; ++i) {
						got = helper(i);
						sum = sum + i + LOOSE;
						try { sum = sum + got + box.n + box.typed; } catch (e) { log += `${e};`; }
						if (i == 20) { exec("float helper(int v) { return v + 0.5; }"); }
						if (i == 28) { exec("class Box { var n = 2; float typed = 1.5; }"); }
						if (i == 34) { exec("LOOSE = 0.25;"); }
						if (i == 38) { exec("class Box { var n = 2; string typed = \"t\"; }"); }
						if (i == 41) { exec("function run(var rounds) { var kept = 0; for (var i = 0; i < rounds; ++i) { kept = kept + i * 2; } return `new ${kept}`; }"); }
					}
					string kinds = `${reflect::type_name(sum)} ${reflect::type_name(got)}`;
					string was = `${sum} ${got}`;
					sum = "s"; got = null;
					return `${log}${kinds} ${was} ${sum} ${got}`;
				}
				run(48) + "\n" + run(48);
			)");
		});
		// Leaves inlined over held variables, each replaced by another function while the form runs
		test("a_leaf_replaced_from_the_loop", [this]() {
			check_held(agree(R"(
				int add(int a, int b) { return a + b; }
				class Cell { int n = 1; Cell(int v) { n = v; } }
				int weigh(const Cell& c, int k) { return c.n * k; }
				function run(array<Cell>& cells, var rounds) {
					var s = 0; var k = 0; string log = "";
					for (var i = 0; i < rounds; ++i) {
						k = i % 4;
						s = add(s, k);
						s = s + weigh(cells[k], i);
						if (i % 10 == 9) { log += `${s} `; }
						if (i == 30) { exec("int add(int a, int b) { return a * 2 + b; }"); }
						if (i == 45) { exec("int weigh(const Cell& c, int k) { return c.n - k; }"); }
						s = s & 65535;
					}
					return log;
				}
				array<Cell> cells = [Cell(1), Cell(2), Cell(3), Cell(4)];
				run(cells, 60) + "\n" + run(cells, 60);
			)"));
		});
		test("a_leafs_argument_of_another_kind_after_a_reload", [this]() {
			agree(R"(
				int add(int a, int b) { return a + b; }
				class V { int n = 5; }
				class M { V v = V(); }
				M m = M();
				function sum(M held, int rounds) {
					var s = 0; string log = "";
					for (int i = 0; i < rounds; ++i) { try { s = add(held.v.n, i); } catch (e) { log += `${e};`; } log += `${s} `; }
					return log;
				}
				string all = sum(m, 20);
				exec("int add(int a, int b) { return a * 10 + b; }");
				all += sum(m, 20);
				exec("class V { float n = 2.0; }");
				all += sum(m, 20);
				exec("class V { string n = \"s\"; }");
				all += sum(m, 4);
				all;
			)");
		});
		test("a_spent_budget_ends_the_loop", [this]() {
			for (const loops way : { loops::never, loops::watched }) {
				auto e = engine_of(backend_type::vm, way);
				answer(*e, R"(
					function run(turns) { var x = 0; var f = 0.5; for (var i = 0; i != turns; ++i) { x = x + 1; f = f + x; if (x > 1000) { x = 0; } } return x; }
					run(20000);
				)");
				check_held(counters(*e));   // by a count of turns, ahead of the budget: a busy machine can spend 50 ms before the loop is hot
				e->execution_budget(0.05);
				const std::string said = answer(*e, "run(-1);");
				check_true(said.find("Script execution budget exceeded") == 0, said);
				e->execution_budget(0);
				check_eq(std::string("45"), answer(*e, "function again() { var s = 0; for (var i = 0; i < 10; ++i) { s = s + i; } return s; } again();"));
			}
		});
		test("a_debugger_reads_and_writes_a_held_variable", [this]() {
			for (const loops way : { loops::never, loops::watched }) {
				for (int64_t armed = 3000; armed < 7000; armed += 500) {   // each at another tick of the poll the session starts at: a call, its neighbour, the back edge
					check_eq(std::string("x int y float | text int done"), debugged(way, armed), "loops " + std::to_string(static_cast<int>(way)) + " armed at " + std::to_string(armed));
				}
				check_eq(std::string("x int y float | text int done"), debugged(way, 5000, stop_in::function), "a stopped function's caller, loops " + std::to_string(static_cast<int>(way)));
			}
			// a statement under way in an operator, or below a coroutine it resumed, reads the register: another kind is refused until the frame's next stop
			const std::string held = "Cannot assign {} to 'x' at this stop: the statement its frame is in reads it as int (set it at the frame's next stop) ";
			const auto refused = [&](const std::string& a_kind) { return std::string(held).replace(held.find("{}"), 2, a_kind); };
			for (const stop_in place : { stop_in::operation, stop_in::coroutine }) {
				check_eq("x int y float " + refused("bool") + refused("string") + "x int y float | text int done", debugged(loops::watched, 5000, place),
				         place == stop_in::operation ? "a stopped operator's caller" : "a stopped coroutine's resumer");
			}
		});
		// The values of a map converted to its parameter's type carry that map's own int: an int for the auto that takes one
		test("an_auto_over_a_typed_maps_value_stays_in_registers", [this]() {
			const std::string source = R"(
				int f(array<int> xs, map<string, int> m) {
					int s = 0;
					for (int i = 0; i < 100; ++i) { for (auto [k, v] : m) { s += v; } s += xs[1]; }
					return s;
				}
				f([5, 6], {"a": 1, "b": 2});
			)";
			agree(source);
			auto e = engine_of(backend_type::vm, loops::never);
			check_eq(std::string("900"), answer(*e, source));
			check_eq(0ull, counters(*e).kind_exits, "the loop stays in registers");
		});
		// The walk's step binds the names of a map's entry itself: each half by the kind the form holds its name under, and one of another kind leaves the form
		test("a_map_walk_meets_values_and_keys_of_other_kinds", [this]() {
			const char* const k_maps[] = { "{\"a\": 1, \"b\": 2, \"c\": 7}", "{\"a\": 1.5, \"b\": 2.0, \"c\": 7.25}", "{\"a\": true, \"b\": false, \"c\": true}",
			                               "{\"a\": \"x\", \"b\": \"2\", \"c\": \"\"}", "{\"a\": 3, \"b\": 0.5, \"c\": \"q\"}" };
			for (const std::string names : { "auto [k, v]", "var [k, v]" }) {
				for (size_t trained = 0; trained < 3; ++trained) {
					std::string source = R"(
						class Walker { var held = 0; var sum(const map<string, var>& m) { var s = 0; for (NAMES : m) { held = v; if (v == 2) { s = s + 100; } s = s + v; } return s; } }
						string walk(const map<string, var>& m) {
							var last = 0; int n = 0; string s = ""; array<var> out;
							for (NAMES : m) { if (v == 2) { n += 1; } last = v; s += `${k}${v};`; out.push(v); }
							string kinds = reflect::type_name(last);
							last = [1];
							return `${n} ${kinds} ${last} ${s} ${out}`;
						}
						var kept(const map<string, var>& m) { var last = 0; for (NAMES : m) { if (v != 3) { last = v; } v = "text"; last = `${last}${v}`; } return last; }
						int keys(const map<var, int>& m) { int n = 0; for (NAMES : m) { if (k == 2) { n += 100; } n += v; } return n; }
						Walker w; string s = "";
					)";
					for (size_t at = 0; (at = source.find("NAMES", at)) != std::string::npos;) { source.replace(at, 5, names); }
					for (size_t k = 0; k < std::size(k_maps); ++k) { source += "map<string, var> m" + std::to_string(k) + " = " + k_maps[k] + ";\n"; }
					const std::string first = "m" + std::to_string(trained);
					source += "map<var, int> ints = {1: 1, 2: 2, 3: 3}; map<var, int> halves = {0.5: 1, 2.0: 2, 2.5: 3};\n"
					          "for (int i = 0; i < 200; ++i) { w.sum(" + first + "); walk(" + first + "); kept(" + first + "); keys(" + (trained == 1 ? "halves" : "ints") + "); }\n";
					for (size_t k = 0; k < std::size(k_maps); ++k) {
						const std::string m = "m" + std::to_string(k);
						source += "try { s += `${w.sum(" + m + ")} `; } catch (e) { s += `${e} `; } s += `${w.held} | ${walk(" + m + ")} | ${kept(" + m + ")}\\n`;\n";
					}
					const cell_counters counted = agree(source + "s + `${keys(ints)} ${keys(halves)}`;");
					if (trained < 2) { check_held(counted); }   // the loops do nothing typed with a bool
				}
			}
		});
		test("a_typed_loop_and_a_loop_of_text_stay_as_they_are", [this]() {
			cell_counters counted = agree(R"(
				int run(int n) { int s = 0; float f = 0.0; for (int i = 0; i < n; ++i) { s += i * 2; f = f * 0.5 + s; } return s + cast<int>(f); }
				run(60);
			)");
			check_eq(0ull, counted.observed_forms, "a typed loop has no other form");
			check_true(listing_.find(" observed (") == std::string::npos, listing_);
			counted = agree(R"(
				function run(int n) { var s = ""; for (int i = 0; i < n; ++i) { s = s + "ab"; } return s; }
				run(60);
			)");
			check_eq(0ull, counted.observed_forms, "a loop with no number has no other form");
		});
		// A call of a host's function counts no tick of the clock: a poll that is due stays the back edge's, which is where a loop is found hot
		test("a_loop_that_calls_a_host_function_each_pass_is_found_hot", [this]() {
			for (const char* const call : { "reflect::type_name(3);", "t = to_string(x);", "said = reflect::type_name(i) == \"int\";", "held(3);", "box.f(3);", "box.f(same(i));" }) {
				check_held(agree(std::string(R"(
					class Box { var f = to_string; } int calls = 0; int same(var i) { ++calls; return 3; }
					function run(var n) {
						var x = 0; var y = 0.5; string t = ""; bool said = false; var held = to_string; var box = Box();
						for (var i = 0; i < n; ++i) { x = x + 1; y = y + 0.5; )") + call + R"( }
						return `${x} ${y} ${t} ${said}`;
					}
					run(4000);
				)"));
			}
		});
		// A watch takes the leaves from a body for as long as it lasts, so one that has nothing to learn costs its loop more than it can give
		test("a_loop_whose_every_value_has_a_type_is_never_watched", [this]() {
			const std::string heap = R"(
				class Entry { int f = 0; int cell = 0; Entry() {} Entry(int a, int b) { f = a; cell = b; } }
				class Heap {
					array<Entry> data;
					bool before(const Entry& a, const Entry& b) { if (a.f != b.f) { return a.f < b.f; } return a.cell < b.cell; }
					void push(Entry e) {
						data.push(e);
						int i = data.size() - 1;
						while (i > 0) {
							PARENT parent = (i - 1) / 2;
							if (!before(data[i], data[parent])) { break; }
							Entry tmp = data[i];
							data[i] = data[parent];
							data[parent] = tmp;
							i = parent;
						}
					}
				}
				int fill(int n) { Heap h; for (int k = 0; k < n; ++k) { h.push(Entry(1000 - k, k)); } return h.data[0].f * 1000 + h.data[n - 1].cell; }
				fill(300);
			)";
			const auto with = [&heap](const char* a_type) { std::string result = heap; return result.replace(result.find("PARENT"), 6, a_type); };
			check_first_forms(with("int"), "a push of class values");
			check_first_forms(R"(
				class Node { int v = 0; shared_ptr<Node> next = null; }
				int walk(int n) {
					shared_ptr<Node> head = null;
					for (int k = 0; k < n; ++k) { auto made = make_shared<Node>(); made.v = k; made.next = head; head = made; }
					int sum = 0;
					for (shared_ptr<Node> at = head; at != null; at = at.next) { sum += at.v; }
					return sum;
				}
				walk(3000);
			)", "a walk over handles");
			check_first_forms(R"(
				int count(int n, map<string, int>& seen, string wanted) {
					array<string> words = [];
					for (int k = 0; k < n; ++k) { words.push(k % 3 == 0 ? "a" : "b"); }
					int result = 0;
					for (int k = 0; k < words.size(); ++k) {
						string word = words[k];
						if (word == wanted) { ++result; }
						seen[word] = result;
						if (words[k] < wanted) { result += 2; }
					}
					return result;
				}
				int tell(int n) { map<string, int> seen = {"z": 1}; int found = count(n, seen, "b"); return found * 10 + seen.size(); }
				tell(3000);
			)", "compares of text, and stores into a map");
			check_first_forms(R"(
				int unset(int n) {
					array<bool> flags = array<bool>(n, true);
					int result = 0;
					for (int k = 0; k < n; ++k) { if (k % 5 == 0) { flags[k] = false; } }
					for (int k = 0; k < n; ++k) { if (!flags[k]) { ++result; } }
					return result;
				}
				unset(3000);
			)", "a read of flags");
			const cell_counters counted = agree(with("var"));
			check_true(counted.translations > first_forms(), "a loop with a var in it is watched");
		});
		test("a_long_body_stays_general", [this]() {
			for (const bool longer : { false, true }) {
				std::string source = "function run(var n) { var x = 0; for (var i = 0; i < n; ++i) {\n";
				for (int k = 0; k < (longer ? 700 : 40); ++k) { source += "x = (x + i * " + std::to_string(k) + ") & 65535;\n"; }
				source += "} return x; }\nrun(30);";
				const cell_counters counted = agree(source);
				check_eq(longer ? 0ull : 1ull, counted.observed_forms, longer ? "past the budget" : "within the budget");
			}
		});
		test("a_body_is_translated_again_once_its_general_words_cost_as_much", [this]() {
			for (const bool longer : { false, true }) {
				std::string source = "int run(int n) { array<int> xs = [1, 2, 3]; var ys = xs; int s = 0; for (int i = 0; i < n; ++i) { int x = ys[i % 3];\n";
				for (int k = 0; k < 10; ++k) { source += "s = (s + x * " + std::to_string(k) + ") & 65535;\n"; }
				source += "} return s; }\nrun(" + std::string(longer ? "24000" : "1500") + ");";
				auto e = engine_of(backend_type::vm, loops::never);
				check_eq(answer(*engine_of(backend_type::vm, loops::never, false), source), answer(*e, source));
				check_eq(longer ? 1ull : 0ull, counters(*e).observed_forms, longer ? "a long run" : "a short run");
			}
		});
		// What the translation over the held kinds is for: no general word left in the loop
		test("the_words_of_the_form_are_the_typed_ones", [this]() {
			for (const char* const spelled : { "var", "auto" }) {   // an auto over a value of no type is a var
				check_held(agree(std::string("function run(var n) { var a = 0; var b = 1; while (n > 0) { n = n - 1; ") + spelled + " t = b; b = (a + b) & 65535; a = t; } return b; }\nrun(60);"));
				const size_t at = listing_.find("== reg run observed (");
				check_true(at != std::string::npos, listing_);
				const std::string form = listing_.substr(at, listing_.find("\n== ", at) - at);
				for (const char* const general : { "ADD_VV", "SUB_VV", "SUB_VK", "ADD_VK", "CMP_JMP_VV", "STORE_V", "DECL_V" }) { check_true(form.find(general) == std::string::npos, std::string(general) + " in " + form); }
			}
		});
	}

private:
	std::string listing_;

	static cell_counters counters(engine& a_engine) { return jai::detail::engine_access::cells_counters(a_engine); }

	static std::shared_ptr<engine> engine_of(backend_type a_backend, loops a_loops, bool a_registers = true) {
		auto result = make_default_engine();
		result->set_backend(a_backend);
		if (a_registers) { jai::detail::engine_access::register_vm(*result, true); }   // before the library: the VM reads it as it is made
		jai::detail::engine_access::register_loops(*result, a_loops);
		jai::stdlib::register_all(*result);
		engine* const raw = result.get();
		result->add_function("exec", [raw](const std::string& a_source) { raw->execute(a_source); });
		result->add_function("host_triple", [](int64_t& a_value) { a_value *= 3; });
		result->add_function("host_replace", [raw](script_value& a_value) { a_value = script_value(std::string("replaced"), raw); });
		return result;
	}

	static std::string answer(engine& a_engine, const std::string& a_source) {
		try {
			return a_engine.execute(a_source).to_string();
		} catch (const std::exception& error) {
			return std::string(error.what()) + "\n" + a_engine.format_stack_trace();
		}
	}

	// One answer everywhere; the counters are those of the engine that watches from its first poll
	cell_counters agree(const std::string& a_source) {
		const std::string expected = answer(*engine_of(backend_type::interpreter, loops::never, false), a_source);
		check_eq(expected, answer(*engine_of(backend_type::vm, loops::never, false), a_source), "the vm");
		for (const loops way : { loops::never, loops::at_once, loops::when_hot }) {
			check_eq(expected, answer(*engine_of(backend_type::vm, way), a_source), "register form, loops " + std::to_string(static_cast<int>(way)));
		}
		auto e = engine_of(backend_type::vm, loops::watched);
		listing_.clear();
		e->disassembly_sink([this](const std::string& a_listing, const std::string&) { listing_ += a_listing + "\n"; });
		check_eq(expected, answer(*e, a_source), "register form, watched");
		return counters(*e);
	}

	void check_held(const cell_counters& a_counted) {
		check_true(a_counted.observed_forms > 0, "a body was translated over the kinds it held");
		check_true(a_counted.observed_entries > 0, "a frame went on in that form");
	}

	// the bodies the last listing shows in their general register form
	unsigned long long first_forms() const {
		unsigned long long result = 0;
		for (size_t at = listing_.find("== reg "); at != std::string::npos; at = listing_.find("== reg ", at + 1)) {
			const std::string_view title = std::string_view(listing_).substr(at, listing_.find('\n', at) - at);
			if (title.find(" observed (") == std::string_view::npos && title.find(" refused at ") == std::string_view::npos) { ++result; }
		}
		return result;
	}

	void check_first_forms(const std::string& a_source, const std::string& a_what) {
		const cell_counters counted = agree(a_source);
		check_true(first_forms() > 0, a_what + " is in registers");
		check_eq(first_forms(), counted.translations, a_what + ": each body is translated once");
	}

	enum class stop_in { loop, function, operation, coroutine };

	// A breakpoint armed from inside the loop: the variables' kinds there, a write of another kind, and the program's answer after it
	// in the frame that stops, or in the one that called it; where that one's statement is under way, again once it is over
	std::string debugged(loops a_way, int64_t a_armed, stop_in a_place = stop_in::loop) {
		const bool under_way = a_place == stop_in::operation || a_place == stop_in::coroutine;
		auto e = engine_of(backend_type::vm, a_way);
		e->execution_budget(600.0);
		auto& dbg = e->debugger();
		std::mutex guard;
		std::condition_variable wake;
		bool stopped = false, ended = false;
		dbg.set_on_stopped([&](const jai::debug::stop_info&) {
			const std::lock_guard<std::mutex> held(guard);
			stopped = true;
			wake.notify_all();
		});
		e->add_function("arm", [&dbg, a_armed, a_place](int64_t a_round) {
			if (a_round == a_armed) {
				dbg.set_breakpoints("<script>", {a_place == stop_in::loop ? 6 : 14});
				dbg.set_enabled(true);
			}
		});
		std::string seen = "no stop";
		std::thread session([&]() {
			const auto at_a_stop = [&](size_t a_frame, const std::vector<std::string>& a_writes) -> std::string {
				{
					std::unique_lock<std::mutex> held(guard);
					wake.wait_for(held, std::chrono::seconds(60), [&] { return stopped || ended; });
					if (!stopped) { return "no stop"; }
					stopped = false;
				}
				auto read = std::make_shared<std::promise<std::string>>();
				auto text = read->get_future();
				dbg.post_command([&dbg, &e, read, a_frame, a_writes]() {
					std::string found;
					for (const auto& local : dbg.list_locals(a_frame)) { if (local.name == "x" || local.name == "y") { found += local.name + " " + local.type + " "; } }
					for (const std::string& write : a_writes) {
						try {
							dbg.evaluate(write, a_frame, jai::debug::evaluation_mode::console);
						} catch (const std::exception& error) { found += std::string(error.what()) + " "; }
					}
					try {
						if (a_writes.empty()) { dbg.set_variable("x", e->make_value(std::string("text"))); }
					} catch (const std::exception& error) { found += error.what(); }
					read->set_value(found);
				});
				return text.wait_for(std::chrono::seconds(60)) == std::future_status::ready ? text.get() : "no answer";
			};
			if (under_way) {
				seen = at_a_stop(1, { "x = true", "x = \"text\"" });
				dbg.clear_breakpoints();
				dbg.step_out();
				seen += at_a_stop(0, {});
			} else {
				seen = a_place == stop_in::function ? at_a_stop(1, { "x = \"text\"" }) : at_a_stop(0, {});
				dbg.clear_breakpoints();
			}
			dbg.resume();
		});
		const std::string rounds = a_place == stop_in::loop ? "arm(i);" : a_place == stop_in::function ? "tell(i);" : a_place == stop_in::operation ? "teller + i;" : "telling.next();";
		// a session starts at the poll that follows its arming: a loop here takes it, or the caller's own back edge may, which ends the statement under way
		const std::string polled = "	arm(round); int s = 0; for (int k = 0; k < 8; ++k) { s += k; }\n";
		const std::string told = a_place == stop_in::operation ? "class Teller { int operator+(int round) {\n" + polled + "	return 1;\n} }\n"
		                       : a_place == stop_in::coroutine ? "coroutine int tell() { int round = 0; while (true) {\n" + polled + "	yield ++round;\n} }\n"
		                                                       : "void tell(int round) {\n	arm(round);\n	return;\n}\n";
		const std::string source =
			"function run(var n) {\n"
			"	var x = 0; var y = 0.5; string log = \"\";" + std::string(a_place == stop_in::operation ? " var teller = Teller();" : a_place == stop_in::coroutine ? " auto telling = tell();" : "") + "\n"
			"	for (var i = 0; i < n; ++i) {\n"
			"		x = x + 1; y = y + 0.5;\n"
			"		" + rounds + "\n"
			"		if (reflect::type_name(x) == \"string\") { log += `${x} `; x = 1; }\n"
			"	}\n"
			"	log += reflect::type_name(x);\n"
			"	x = \"done\";\n"
			"	return `${log} ${x}`;\n"
			"}\n" + told +
			"run(9000);";
		const std::string said = answer(*e, source);
		{
			const std::lock_guard<std::mutex> held(guard);
			ended = true;
			wake.notify_all();
		}
		session.join();
		dbg.detach();
		check_held(counters(*e));
		return seen + "| " + said;
	}
};

} // namespace jai::foundry::tests

using register_observed_kinds_tests = jai::foundry::tests::register_observed_kinds_tests;
FOUNDRY_REGISTER(register_observed_kinds_tests)
