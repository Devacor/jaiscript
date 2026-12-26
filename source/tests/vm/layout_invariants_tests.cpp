// What a script observes of an object's fields while its class changes under it: a reload of the class or of a base, a re-classing in
// place, a construction level, a rollback. Each change is reached from every place a frame that holds a receiver can stand (a caller, a
// builtin's callback, a reentrant execute, a run asleep or under another run, a coroutine), and every backend prints the same text.
// The vm unbinds every frame's receiver when a layout moves and counts the frames it unbound (cell_counters::frames_unbound): a
// scenario's count is every frame that held a receiver when the move came, so a holder the move does not reach shows as a count short.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace {
	using ns = std::chrono::nanoseconds;

	struct layout_bound_late {
		int payload = 4;
		int doubled() const { return payload * 2; }
	};

	struct layout_host_base {
		int payload = 0;
		layout_host_base() = default;
		layout_host_base(int a_payload) : payload(a_payload) {}
		int twice() const { return payload * 2; }
		void add(int a_more) { payload += a_more; }
	};

	// An engine whose prints are kept and whose clock the test drives, with the hosts a script reaches a reload through: reload (a
	// reentrant execute), reload_file (execute_file of a module written for it), module_of (the path of such a module, for an import),
	// nested (a reentrant execute's result), spawn (a run started where it is called) and bind_late (a C++ class bound mid-run)
	struct layout_host {
		std::shared_ptr<engine> eng = make_engine();
		std::shared_ptr<std::ostringstream> out = std::make_shared<std::ostringstream>();
		ns now = std::chrono::seconds(10);
		std::vector<script_run> spawned;
		int modules = 0;
		bool late_bound = false;

		layout_host() {
			detail::engine_access::register_loops(*eng, detail::engine_access::loops::never);   // the sites these tests count are the register loop's
			eng->execution_budget(0);
			stdlib::register_all(eng);
			stdlib::register_rollback(*eng);
			eng->set_output_stream(out);
			eng->time().source([this] { return now; }, [this] { return ns(1700000000000000000LL) + now; }, [this](ns a_wait) { now += a_wait; });
			engine* raw = eng.get();
			eng->add_function("reload", [raw](const std::string& a_text) -> std::string {
				try { raw->execute(a_text); return "ok"; } catch (const std::exception& e) { return std::string("rejected: ") + e.what(); }
			});
			eng->add_function("module_of", [this](const std::string& a_text) -> std::string { return module_of(a_text); });
			eng->add_function("reload_file", [this, raw](const std::string& a_text) -> std::string {
				try { raw->execute_file(module_of(a_text)); return "ok"; } catch (const std::exception& e) { return std::string("rejected: ") + e.what(); }
			});
			eng->add_function("nested", [raw](const std::string& a_text) -> std::string { return raw->execute(a_text).to_string(); });
			eng->add_function("spawn", [this, raw](const std::string& a_text) { spawned.push_back(raw->start(a_text)); });
			eng->add_function("bind_late", [this, raw]() {
				if (late_bound) { return; }
				late_bound = true;
				dynamic_binder<layout_bound_late>(*raw, "BoundLate").constructor<>().method("doubled", &layout_bound_late::doubled).build();
			});
		}
		std::string module_of(const std::string& a_text) {
			const std::filesystem::path path = jai::foundry::test_temp_directory() / ("layout_invariants_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" + std::to_string(++modules) + ".jai");
			std::ofstream(path, std::ios::binary | std::ios::trunc) << a_text << "\n";
			return path.generic_string();
		}
		unsigned long long unbound() const { return detail::engine_access::cells_counters(*eng).frames_unbound; }
		unsigned long long forgotten() const { return detail::engine_access::cells_counters(*eng).class_sites_forgotten; }
		std::string take() {
			std::string result = out->str();
			out->str("");
			return result;
		}
		std::string run(const std::string& a_script) {
			eng->execute(a_script);
			return take();
		}
	};

	// K::run and M::relay hold their receivers while a_trigger, a statement of M::relay, reaches reload_now(), and both then use every
	// bare name again. The classes k_holder_arm names drop K's n, x and s, which are the program's variables from there on, and give K
	// gn, gs and gf and M gm, which were the program's until then. Neither method opens a try block or boxes a local: a method that
	// does keeps its frame environment and binds no receiver
	std::string holder_definitions(const std::string& a_trigger, const std::string& a_declarations = {}, const std::string& a_route = "reload") {
		return R"JAI(
			int n = 100; float x = 100.5; string s = "g"; array<int> items = [10, 20, 30];
			int gn = 7; string gs = "G"; int gf(int v) { return v + 1000; }
			int m = 300; int gm = 9;
			string next_classes = "";
			string reload_log = "";
			string reload_by_import(string text) {
				string path = module_of(text);
				try { import(path); return "ok"; } catch (e) { return `rejected: ${e}`; }
			}
			void reload_now() {
				if (next_classes == "") { return; }
				string text = next_classes;
				next_classes = "";
				reload_log += )JAI" + a_route + R"JAI((text) + ";";
			}
			)JAI" + a_declarations + R"JAI(
			class M {
				int m = 1;
				string relay() {
					string out = `M[m=${m} gm=${gm}`;
					m += 1; gm += 1;
					)JAI" + a_trigger + R"JAI(
					m += 1; gm += 1;
					return out + ` -> m=${m} gm=${gm}]`;
				}
			}
			M mid;
			class K {
				int n = 1; float x = 1.5; string s = "f"; array<int> items = [1, 2, 3];
				string run(int at) {
					string out = "";
					for (int i = 0; i < 3; ++i) {
						if (i == at) { out += mid.relay(); }
						n = n + 1; ++n; n += 2; int twice = n * 2;
						x = x * 2.0; x -= 0.5;
						s = s + "a"; s += "b";
						items[1] = items[1] + 1; items[0] += 1; items.push(i);
						gn = gn + 1; gn += 1; ++gn;
						gs += "z";
						out += `[${i}: n=${n}/${twice} x=${x} s=${s}/${s.size()} items=${items[0]},${items[1]},${items.size()} gn=${gn} gs=${gs} gf=${gf(i)}]`;
					}
					return out;
				}
			}
		)JAI";
	}
	const std::string k_holder_warm = "K warm;\nprint(warm.run(1)); print(warm.run(1));\ngn = 7; gs = \"G\"; gm = 9;\n";
	const std::string k_holder_classes = "class K { array<int> items = [1, 2, 3]; int gn = 500; string gs = \"F\"; int gf(int v) { return v + 5000; } string run(int at) { return \"new\"; } }\n"
	                                     "class M { int m = 1; int gm = 40; string relay() { return \"new\"; } }\n";
	const std::string k_holder_arm = "next_classes = \"class K { array<int> items = [1, 2, 3]; int gn = 500; string gs = \\\"F\\\"; int gf(int v) { return v + 5000; } string run(int at) { return \\\"new\\\"; } } "
	                                 "class M { int m = 1; int gm = 40; string relay() { return \\\"new\\\"; } }\";\n";
	const std::string k_holder_go = "K k;\nprint(k.run(1));\n";
	const std::string k_holder_state = "print(reload_log);\nprint(`program n=${n} x=${x} s=${s} items=${items} gn=${gn} gs=${gs} m=${m} gm=${gm}`);\n";

	// the two warm calls' lines: a_first and a_second are what the trigger adds to M's text in each
	std::string warm_printed(const std::string& a_first = {}, const std::string& a_second = {}) {
		return "[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=10 gs=Gz gf=1000]M[m=1 gm=9" + a_first +
		       " -> m=3 gm=11][1: n=9/18 x=4.5 s=fabab/5 items=3,4,5 gn=13 gs=Gzz gf=1001][2: n=13/26 x=8.5 s=fababab/7 items=4,5,6 gn=16 gs=Gzzz gf=1002]\n"
		       "[0: n=17/34 x=16.5 s=fabababab/9 items=5,6,7 gn=19 gs=Gzzzz gf=1000]M[m=3 gm=11" + a_second +
		       " -> m=5 gm=13][1: n=21/42 x=32.5 s=fababababab/11 items=6,7,8 gn=22 gs=Gzzzzz gf=1001][2: n=25/50 x=64.5 s=fabababababab/13 items=7,8,9 gn=25 gs=Gzzzzzz gf=1002]\n";
	}
	// the line of the call the classes change in: both frames go on under the new meaning of each name
	std::string changed_printed(const std::string& a_inside = {}) {
		return "[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=10 gs=Gz gf=1000]M[m=5 gm=9" + a_inside +
		       " -> m=7 gm=41][1: n=104/208 x=200.5 s=gab/3 items=3,4,5 gn=503 gs=Fz gf=5001][2: n=108/216 x=400.5 s=gabab/5 items=4,5,6 gn=506 gs=Fzz gf=5002]\n";
	}
	const std::string k_changed_state = "program n=108 x=400.5 s=gabab items=[10, 20, 30] gn=10 gs=Gz m=300 gm=10\n";
	// the same call where no name changed its meaning
	std::string unchanged_printed(const std::string& a_inside = {}) {
		return "[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=10 gs=Gz gf=1000]M[m=5 gm=9" + a_inside +
		       " -> m=7 gm=11][1: n=9/18 x=4.5 s=fabab/5 items=3,4,5 gn=13 gs=Gzz gf=1001][2: n=13/26 x=8.5 s=fababab/7 items=4,5,6 gn=16 gs=Gzzz gf=1002]\n";
	}
	const std::string k_unchanged_state = "program n=100 x=100.5 s=g items=[10, 20, 30] gn=16 gs=Gzzz m=300 gm=11\n";

	const std::string k_call_chain = "void down(int depth) { if (depth > 0) { down(depth - 1); return; } reload_now(); }\n";

	// a base whose constructor and destructor levels each use their fields around reload_now(), under a derived class
	const std::string k_level_classes = R"JAI(
			int gl = 60;
			string level_log = "";
			class Base {
				int b = 2;
				Base(bool in_constructor) {
					b += 1; gl += 1;
					level_log += `Base(b=${b} gl=${gl} ${who()})`;
					if (in_constructor) { reload_now(); }
					b += 1; gl += 1;
					level_log += `Base+(b=${b} gl=${gl} ${who()})`;
				}
				~Base() {
					b += 1; gl += 1;
					level_log += `~Base(b=${b} gl=${gl} ${who()})`;
					reload_now();
					b += 1; gl += 1;
					level_log += `~Base+(b=${b} gl=${gl} ${who()})`;
				}
				string who() { return `Base:b${b}`; }
			}
			class Made : Base {
				int v = 1;
				Made(bool in_constructor) : Base(in_constructor) { v += 1; level_log += `Made(v=${v} b=${b} ${who()})`; }
				~Made() { v += 1; level_log += `~Made(v=${v} ${who()})`; }
				string who() override { return `Made:v${v}`; }
			}
	)JAI";
	std::string levels_printed(int a_gl) {
		const auto at = [a_gl](int a_step) { return std::to_string(a_gl + a_step); };
		return " Base(b=3 gl=" + at(1) + " Base:b3)Base+(b=4 gl=" + at(2) + " Base:b4)Made(v=2 b=4 Made:v2)~Made(v=3 Made:v3)~Base(b=5 gl=" + at(3) + " Base:b5)~Base+(b=6 gl=" + at(4) + " Base:b6)";
	}

	// a method coroutine K::steps that M::drive resumes: both use their bare names between the yields, and a_pause runs at the top of
	// the coroutine's third step
	std::string coroutine_definitions(const std::string& a_pause = {}) {
		return R"JAI(
			int n = 100; string s = "g"; array<int> items = [10, 20, 30];
			int gn = 7; int gf(int v) { return v + 1000; }
			int m = 300; int gm = 9;
			string next_classes = "";
			string reload_log = "";
			void reload_now() {
				if (next_classes == "") { return; }
				string text = next_classes;
				next_classes = "";
				reload_log += reload(text) + ";";
			}
			class K {
				int n = 1; string s = "f"; array<int> items = [1, 2, 3];
				coroutine string steps() {
					for (int i = 0; i < 4; ++i) {
						if (i == 2) { )JAI" + a_pause + R"JAI( }
						n = n + 1; ++n; n += 2;
						s += "b";
						items[0] += 1; items.push(i);
						gn += 1;
						yield `[${i}: n=${n} s=${s} items=${items[0]},${items.size()} gn=${gn} gf=${gf(i)}]`;
					}
				}
			}
			class M {
				int m = 1;
				string drive(K& k, int at) {
					string out = `M[m=${m} gm=${gm}]`;
					auto c = k.steps();
					for (int i = 0; i < 4; ++i) {
						if (i == at) { reload_now(); }
						m += 1; gm += 1;
						out += c.next();
						out += `M[m=${m} gm=${gm}]`;
					}
					return out;
				}
			}
			M mid;
		)JAI";
	}
	const std::string k_coroutine_warm = "K warm;\nprint(mid.drive(warm, 9)); print(mid.drive(warm, 9));\ngn = 7;\n";
	const std::string k_coroutine_warm_printed =
		"M[m=1 gm=9][0: n=5 s=fb items=2,4 gn=8 gf=1000]M[m=2 gm=10][1: n=9 s=fbb items=3,5 gn=9 gf=1001]M[m=3 gm=11][2: n=13 s=fbbb items=4,6 gn=10 gf=1002]M[m=4 gm=12][3: n=17 s=fbbbb items=5,7 gn=11 gf=1003]M[m=5 gm=13]\n"
		"M[m=5 gm=13][0: n=21 s=fbbbbb items=6,8 gn=12 gf=1000]M[m=6 gm=14][1: n=25 s=fbbbbbb items=7,9 gn=13 gf=1001]M[m=7 gm=15][2: n=29 s=fbbbbbbb items=8,10 gn=14 gf=1002]M[m=8 gm=16][3: n=33 s=fbbbbbbbb items=9,11 gn=15 gf=1003]M[m=9 gm=17]\n";
	const std::string k_coroutine_classes = "class K { array<int> items = [1, 2, 3]; int gn = 500; int gf(int v) { return v + 5000; } coroutine string steps() { yield \"new\"; } }\n"
	                                        "class M { int m = 1; int gm = 40; string drive(K& k, int at) { return \"new\"; } }\n";
}

class layout_invariants_tests : public suite {
public:
	layout_invariants_tests() : suite("Layout Invariants") {}

	// one unit executed on the host's engine prints exactly a_printed
	static void unit(layout_host& a_host, const std::string& a_script, const std::string& a_printed) {
		check_eq(a_printed, a_host.run(a_script));
	}

	// the frames a_host's layout moves unbound since a_before: a_frames on the vm, none on the interpreter, which binds none; the
	// reference mode is asked for its answers alone
	static void unbound(layout_host& a_host, unsigned long long a_before, size_t a_frames) {
		if (a_host.eng->vm_reference_mode()) { return; }
		check_eq(a_host.eng->get_backend_type() == backend_type::vm ? a_frames : size_t{0}, static_cast<size_t>(a_host.unbound() - a_before), "frames a layout move unbound");
	}

	// a unit whose layout moves unbind a_frames frames
	static void unit(layout_host& a_host, size_t a_frames, const std::string& a_script, const std::string& a_printed) {
		const unsigned long long before = a_host.unbound();
		unit(a_host, a_script, a_printed);
		unbound(a_host, before, a_frames);
	}

	// the holder program warmed, then its classes changed through a_trigger: a_first and a_second are what the trigger adds to M's
	// text in the warm calls, a_inside in the call the classes change in, where a_frames frames hold a receiver (K::run's and M::relay's
	// at the least)
	static void holder(const std::string& a_trigger, const std::string& a_declarations = {}, const std::string& a_first = {}, const std::string& a_second = {},
	                   const std::string& a_inside = {}, const std::string& a_route = "reload", size_t a_frames = 2) {
		layout_host h;
		unit(h, holder_definitions(a_trigger, a_declarations, a_route), "");
		unit(h, k_holder_warm, warm_printed(a_first, a_second));
		unit(h, a_frames, k_holder_arm + k_holder_go + k_holder_state, changed_printed(a_inside) + "ok;\n" + k_changed_state);
		unit(h, "K made; print(k.run(1) + mid.relay() + made.run(1));\nprint(`${made.gn} ${made.gs} ${mid.gm}`);\n", "newnewnew\n500 F 41\n");
	}

	// the holder program whose trigger runs a lambda that adds 2 to M's m and gm around reload_now(), and tells them where a_told says so
	static void this_lambda(const std::string& a_trigger, size_t a_frames, bool a_told) {
		const auto told = [a_told](const std::string& a_text) { return a_told ? " L[" + a_text + "]" : std::string{}; };
		layout_host h;
		unit(h, holder_definitions(a_trigger), "");
		unit(h, k_holder_warm,
			"[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=10 gs=Gz gf=1000]M[m=1 gm=9" + told("m=2 gm=10 -> m=4 gm=12") + " -> m=5 gm=13][1: n=9/18 x=4.5 s=fabab/5 items=3,4,5 gn=13 gs=Gzz gf=1001]"
			"[2: n=13/26 x=8.5 s=fababab/7 items=4,5,6 gn=16 gs=Gzzz gf=1002]\n"
			"[0: n=17/34 x=16.5 s=fabababab/9 items=5,6,7 gn=19 gs=Gzzzz gf=1000]M[m=5 gm=13" + told("m=6 gm=14 -> m=8 gm=16") + " -> m=9 gm=17][1: n=21/42 x=32.5 s=fababababab/11 items=6,7,8 gn=22 gs=Gzzzzz gf=1001]"
			"[2: n=25/50 x=64.5 s=fabababababab/13 items=7,8,9 gn=25 gs=Gzzzzzz gf=1002]\n");
		unit(h, a_frames, k_holder_arm + k_holder_go + k_holder_state,
			"[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=10 gs=Gz gf=1000]M[m=9 gm=9" + told("m=10 gm=10 -> m=12 gm=41") + " -> m=13 gm=42][1: n=104/208 x=200.5 s=gab/3 items=3,4,5 gn=503 gs=Fz gf=5001]"
			"[2: n=108/216 x=400.5 s=gabab/5 items=4,5,6 gn=506 gs=Fzz gf=5002]\n"
			"ok;\nprogram n=108 x=400.5 s=gabab items=[10, 20, 30] gn=10 gs=Gz m=300 gm=11\n");
	}

	void forge_tests() override {
		// ---- the seven ways a derived class's fields stop following its base's: every field read and written through this, a
		// reference, a base-typed reference and handle and a method of the base, before the reload and after it ----

		test("b1_a_base_gains_a_field", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class B {
					int a = 1;
					string b_read() { return `a${a}`; }
					void b_write(int k) { a = a + k; }
				}
				class D : B {
					int d = 2;
					string read() { return `a${a} d${d}`; }
					void write(int k) { a += k; d = d + k; }
				}
				string ref_read(D& r) { return `a${r.a} d${r.d}`; }
				void ref_write(D& r, int k) { r.a += k; r.d = r.d + k; }
				string bref_read(B& r) { return `a${r.a}`; }
				void bref_write(B& r, int k) { r.a += k; }
				string base_read(shared_ptr<B> h) { return `a${h.a}`; }
				void base_write(shared_ptr<B> h, int k) { h.a += k; }
				D x;
				shared_ptr<D> hd = make_shared<D>();
				shared_ptr<B> hb = hd;
				string probe() {
					x.write(1); ref_write(x, 10); bref_write(x, 100); x.b_write(1000);
					hd.write(1); base_write(hb, 10); hb.b_write(100);
					return `x[${x.read()}|${ref_read(x)}|${bref_read(x)}|${x.b_read()}] h[${hd.read()}|${base_read(hb)}|${hb.b_read()}]`;
				}
				print(probe()); print(probe()); print(probe());
			)JAI",
				"x[a1112 d13|a1112 d13|a1112|a1112] h[a112 d3|a112|a112]\n"
				"x[a2223 d24|a2223 d24|a2223|a2223] h[a223 d4|a223|a223]\n"
				"x[a3334 d35|a3334 d35|a3334|a3334] h[a334 d5|a334|a334]\n");
			unit(h, R"JAI(
				class B {
					int a = 1;
					int b = 3;
					string b_read() { return `a${a} b${b}`; }
					void b_write(int k) { a = a + k; b = b + k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				string ref_read2(D& r) { return `a${r.a} d${r.d} b${r.b}`; }
				void ref_write2(D& r, int k) { r.a += k; r.d = r.d + k; r.b += k; }
				string bref_read2(B& r) { return `a${r.a} b${r.b}`; }
				void bref_write2(B& r, int k) { r.a += k; r.b += k; }
				string base_read2(shared_ptr<B> h) { return `a${h.a} b${h.b}`; }
				void base_write2(shared_ptr<B> h, int k) { h.a += k; h.b += k; }
				D y;
				string probe2() {
					ref_write2(x, 1); bref_write2(x, 10); x.b_write(100); x.write(1000);
					base_write2(hb, 1); hb.b_write(10); hd.write(100);
					y.write(1); ref_write2(y, 10);
					return `x[${x.read()}|${ref_read2(x)}|${bref_read2(x)}|${x.b_read()}] h[${hd.read()}|${base_read2(hb)}|${hb.b_read()}] y[${y.read()}|${ref_read2(y)}|${y.b_read()}]`;
				}
				print(probe2()); print(probe2());
			)JAI",
				"x[a4445 d46|a4445 d46|a4445|a4445 b1003] h[a445 d6|a445|a445 b103]\n"
				"x[a5556 d57|a5556 d57|a5556|a5556 b2003] h[a556 d7|a556|a556 b203]\n"
				"x[a6667 d1058|a6667 d1058 b2114|a6667 b2114|a6667 b2114] h[a667 d107|a667 b214|a667 b214] y[a12 d13|a12 d13 b13|a12 b13]\n"
				"x[a7778 d2059|a7778 d2059 b2225|a7778 b2225|a7778 b2225] h[a778 d207|a778 b225|a778 b225] y[a23 d24|a23 d24 b23|a23 b23]\n");
			unit(h, R"JAI(
				class D : B {
					int d = 2;
					string read() { return `a${a} d${d} b${b}`; }
					void write(int k) { a += k; d = d + k; b += k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe2()); print(probe()); print(probe2());
			)JAI",
				"x[a8889 d3060 b3336|a8889 d3060 b3336|a8889 b3336|a8889 b3336] h[a889 d307 b336|a889 b336|a889 b336] y[a34 d35 b34|a34 d35 b34|a34 b34]\n"
				"x[a10000 d3071 b4337|a10000 d3071|a10000|a10000 b4337] h[a1000 d308 b437|a1000|a1000 b437]\n"
				"x[a11111 d4072 b5448|a11111 d4072 b5448|a11111 b5448|a11111 b5448] h[a1111 d408 b548|a1111 b548|a1111 b548] y[a45 d46 b45|a45 d46 b45|a45 b45]\n");
		});

		test("b2_a_base_reloaded_in_another_order", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class B {
					int a = 1;
					int b = 2;
					string b_read() { return `a${a} b${b}`; }
					void b_write(int k) { a = a + k; b += 2 * k; }
				}
				class E : B {
					int e = 5;
					string read() { return `a${a} b${b} e${e}`; }
					void write(int k) { a += k; b = b + 2 * k; e += 3 * k; }
				}
				string eref_read(E& r) { return `a${r.a} b${r.b} e${r.e}`; }
				void eref_write(E& r, int k) { r.a += k; r.b += 2 * k; r.e = r.e + 3 * k; }
				string bref_read(B& r) { return `a${r.a} b${r.b}`; }
				void bref_write(B& r, int k) { r.a += k; r.b += 2 * k; }
				string base_read(shared_ptr<B> h) { return `a${h.a} b${h.b}`; }
				void base_write(shared_ptr<B> h, int k) { h.a += k; h.b += 2 * k; }
				E x;
				shared_ptr<E> he = make_shared<E>();
				shared_ptr<B> hb = he;
				string probe() {
					x.write(1); eref_write(x, 10); bref_write(x, 100); x.b_write(1000);
					he.write(1); base_write(hb, 10); hb.b_write(100);
					return `x[${x.read()}|${eref_read(x)}|${bref_read(x)}|${x.b_read()}] h[${he.read()}|${base_read(hb)}|${hb.b_read()}]`;
				}
				print(probe()); print(probe());
			)JAI",
				"x[a1112 b2224 e38|a1112 b2224 e38|a1112 b2224|a1112 b2224] h[a112 b224 e8|a112 b224|a112 b224]\n"
				"x[a2223 b4446 e71|a2223 b4446 e71|a2223 b4446|a2223 b4446] h[a223 b446 e11|a223 b446|a223 b446]\n");
			unit(h, R"JAI(
				class B {
					int b = 2;
					int a = 1;
					string b_read() { return `b${b} a${a}`; }
					void b_write(int k) { b += 2 * k; a = a + k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				class D : B {
					int d = 3;
					string read() { return `a${a} b${b} d${d}`; }
					void write(int k) { a += k; b = b + 2 * k; d += 3 * k; }
				}
				string dref_read(D& r) { return `a${r.a} b${r.b} d${r.d}`; }
				void dref_write(D& r, int k) { r.a += k; r.b += 2 * k; r.d = r.d + 3 * k; }
				D y;
				shared_ptr<D> hy = make_shared<D>();
				shared_ptr<B> hyb = hy;
				string probe2() {
					y.write(1); dref_write(y, 10); bref_write(y, 100); y.b_write(1000);
					hy.write(1); base_write(hyb, 10); hyb.b_write(100);
					return `y[${y.read()}|${dref_read(y)}|${bref_read(y)}|${y.b_read()}] hy[${hy.read()}|${base_read(hyb)}|${hyb.b_read()}] ` + probe();
				}
				print(probe2()); print(probe2());
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
				print(`${names(x)} ${names(y)}`);
			)JAI",
				"x[a3334 b6668 e104|a3334 b6668 e104|a3334 b6668|b6668 a3334] h[a334 b668 e14|a334 b668|b668 a334]\n"
				"x[a4445 b8890 e137|a4445 b8890 e137|a4445 b8890|b8890 a4445] h[a445 b890 e17|a445 b890|b890 a445]\n"
				"y[a1112 b2224 d36|a1112 b2224 d36|a1112 b2224|b2224 a1112] hy[a112 b224 d6|a112 b224|b224 a112] x[a5556 b11112 e170|a5556 b11112 e170|a5556 b11112|b11112 a5556] h[a556 b1112 e20|a556 b1112|b1112 a556]\n"
				"y[a2223 b4446 d69|a2223 b4446 d69|a2223 b4446|b4446 a2223] hy[a223 b446 d9|a223 b446|b446 a223] x[a6667 b13334 e203|a6667 b13334 e203|a6667 b13334|b13334 a6667] h[a667 b1334 e23|a667 b1334|b1334 a667]\n"
				"b,a,e, b,a,d,\n");
		});

		test("b3_a_base_drops_a_field", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class B {
					int a = 1;
					int b = 2;
					int c = 3;
					string b_read() { return `a${a} b${b} c${c}`; }
					void b_write(int k) { a = a + k; b += 2 * k; c += 3 * k; }
				}
				class E : B {
					int e = 5;
					string read() { string s = `a${a}`; try { s += ` b${b}`; } catch (err) { s += ` b!`; } return s + ` c${c} e${e}`; }
					void write(int k) { a += k; try { b = b + 2 * k; } catch (err) {} c += 3 * k; e += 4 * k; }
				}
				string eref_read(E& r) { string s = `a${r.a}`; try { s += ` b${r.b}`; } catch (err) { s += ` b!`; } return s + ` c${r.c} e${r.e}`; }
				void eref_write(E& r, int k) { r.a += k; try { r.b += 2 * k; } catch (err) {} r.c = r.c + 3 * k; r.e += 4 * k; }
				string bref_read(B& r) { string s = `a${r.a}`; try { s += ` b${r.b}`; } catch (err) { s += ` b!`; } return s + ` c${r.c}`; }
				void bref_write(B& r, int k) { r.a += k; try { r.b += 2 * k; } catch (err) {} r.c += 3 * k; }
				string base_read(shared_ptr<B> h) { string s = `a${h.a}`; try { s += ` b${h.b}`; } catch (err) { s += ` b!`; } return s + ` c${h.c}`; }
				void base_write(shared_ptr<B> h, int k) { h.a += k; try { h.b += 2 * k; } catch (err) {} h.c += 3 * k; }
				E x;
				shared_ptr<E> he = make_shared<E>();
				shared_ptr<B> hb = he;
				string probe() {
					x.write(1); eref_write(x, 10); bref_write(x, 100); x.b_write(1000);
					he.write(1); base_write(hb, 10); hb.b_write(100);
					return `x[${x.read()}|${eref_read(x)}|${bref_read(x)}|${x.b_read()}] h[${he.read()}|${base_read(hb)}|${hb.b_read()}]`;
				}
				print(probe()); print(probe());
			)JAI",
				"x[a1112 b2224 c3336 e49|a1112 b2224 c3336 e49|a1112 b2224 c3336|a1112 b2224 c3336] h[a112 b224 c336 e9|a112 b224 c336|a112 b224 c336]\n"
				"x[a2223 b4446 c6669 e93|a2223 b4446 c6669 e93|a2223 b4446 c6669|a2223 b4446 c6669] h[a223 b446 c669 e13|a223 b446 c669|a223 b446 c669]\n");
			unit(h, R"JAI(
				class B {
					int a = 1;
					int c = 3;
					string b_read() { return `a${a} c${c}`; }
					void b_write(int k) { a = a + k; c += 3 * k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				string why = ""; try { auto v = x.b; } catch (err) { why = err; } print(why);
				class D : B {
					int d = 4;
					string read() { return `a${a} c${c} d${d}`; }
					void write(int k) { a += k; c = c + 3 * k; d += 4 * k; }
				}
				string dref_read(D& r) { return `a${r.a} c${r.c} d${r.d}`; }
				void dref_write(D& r, int k) { r.a += k; r.c += 3 * k; r.d = r.d + 4 * k; }
				D y;
				shared_ptr<D> hy = make_shared<D>();
				shared_ptr<B> hyb = hy;
				string probe2() {
					y.write(1); dref_write(y, 10); bref_write(y, 100); y.b_write(1000);
					hy.write(1); base_write(hyb, 10); hyb.b_write(100);
					return `y[${y.read()}|${dref_read(y)}|${bref_read(y)}|${y.b_read()}] hy[${hy.read()}|${base_read(hyb)}|${hyb.b_read()}] ` + probe();
				}
				print(probe2()); print(probe2());
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
				print(`${names(x)} ${names(y)}`);
			)JAI",
				"x[a3334 b! c10002 e137|a3334 b! c10002 e137|a3334 b! c10002|a3334 c10002] h[a334 b! c1002 e17|a334 b! c1002|a334 c1002]\n"
				"x[a4445 b! c13335 e181|a4445 b! c13335 e181|a4445 b! c13335|a4445 c13335] h[a445 b! c1335 e21|a445 b! c1335|a445 c1335]\n"
				"E has no member 'b'\n"
				"y[a1112 c3336 d48|a1112 c3336 d48|a1112 b! c3336|a1112 c3336] hy[a112 c336 d8|a112 b! c336|a112 c336] x[a5556 b! c16668 e225|a5556 b! c16668 e225|a5556 b! c16668|a5556 c16668] h[a556 b! c1668 e25|a556 b! c1668|a556 c1668]\n"
				"y[a2223 c6669 d92|a2223 c6669 d92|a2223 b! c6669|a2223 c6669] hy[a223 c669 d12|a223 b! c669|a223 c669] x[a6667 b! c20001 e269|a6667 b! c20001 e269|a6667 b! c20001|a6667 c20001] h[a667 b! c2001 e29|a667 b! c2001|a667 c2001]\n"
				"a,c,e, a,c,d,\n");
		});

		test("b4_a_rejected_reload_then_an_accepted_one", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class B {
					int a = 1;
					string b_read() { return `a${a}`; }
					void b_write(int k) { a = a + k; }
				}
				class E : B {
					int e = 5;
					string read() { return `a${a} e${e}`; }
					void write(int k) { a += k; e = e + 2 * k; }
				}
				string eref_read(E& r) { return `a${r.a} e${r.e}`; }
				void eref_write(E& r, int k) { r.a += k; r.e += 2 * k; }
				string bref_read(B& r) { return `a${r.a}`; }
				void bref_write(B& r, int k) { r.a += k; }
				string base_read(shared_ptr<B> h) { return `a${h.a}`; }
				void base_write(shared_ptr<B> h, int k) { h.a += k; }
				B live;
				E x;
				shared_ptr<E> he = make_shared<E>();
				shared_ptr<B> hb = he;
				int boom() { throw "boom"; }
				string probe() {
					x.write(1); eref_write(x, 10); bref_write(x, 100); x.b_write(1000);
					he.write(1); base_write(hb, 10); hb.b_write(100);
					live.b_write(1); bref_write(live, 10);
					return `x[${x.read()}|${eref_read(x)}|${bref_read(x)}|${x.b_read()}] h[${he.read()}|${base_read(hb)}|${hb.b_read()}] live[${live.b_read()}|${bref_read(live)}]`;
				}
				print(probe()); print(probe());
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
			)JAI",
				"x[a1112 e27|a1112 e27|a1112|a1112] h[a112 e7|a112|a112] live[a12|a12]\n"
				"x[a2223 e49|a2223 e49|a2223|a2223] h[a223 e9|a223|a223] live[a23|a23]\n");
			std::string rejected = "accepted";
			try {
				h.run(R"JAI(
					class B {
						int a = 1;
						int t = boom();
						int c = 3;
						string b_read() { return `a${a} t${t} c${c}`; }
						void b_write(int k) { a = a + k; t += k; c += k; }
					}
				)JAI");
			} catch (const std::exception& e) { rejected = e.what(); }
			check_eq(std::string("boom"), rejected);
			unit(h, R"JAI(
				print(probe()); print(probe());
				print(`${names(live)} ${names(x)}`);
			)JAI",
				"x[a3334 e71|a3334 e71|a3334|a3334] h[a334 e11|a334|a334] live[a34|a34]\n"
				"x[a4445 e93|a4445 e93|a4445|a4445] h[a445 e13|a445|a445] live[a45|a45]\n"
				"a, a,e,\n");
			unit(h, R"JAI(
				class B {
					int a = 1;
					int c = 3;
					string b_read() { return `a${a} c${c}`; }
					void b_write(int k) { a = a + k; c += 3 * k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				class D : B {
					int d = 4;
					string read() { return `a${a} c${c} d${d}`; }
					void write(int k) { a += k; c = c + 3 * k; d += 4 * k; }
				}
				string dref_read(D& r) { return `a${r.a} c${r.c} d${r.d}`; }
				void dref_write(D& r, int k) { r.a += k; r.c += 3 * k; r.d = r.d + 4 * k; }
				string bref_read2(B& r) { return `a${r.a} c${r.c}`; }
				void bref_write2(B& r, int k) { r.a += k; r.c += 3 * k; }
				string base_read2(shared_ptr<B> h) { return `a${h.a} c${h.c}`; }
				void base_write2(shared_ptr<B> h, int k) { h.a += k; h.c += 3 * k; }
				D y;
				shared_ptr<D> hy = make_shared<D>();
				shared_ptr<B> hyb = hy;
				string probe2() {
					y.write(1); dref_write(y, 10); bref_write2(y, 100); y.b_write(1000);
					hy.write(1); base_write2(hyb, 10); hyb.b_write(100);
					bref_write2(x, 1); base_write2(hb, 1);
					return `y[${y.read()}|${dref_read(y)}|${bref_read2(y)}|${y.b_read()}] hy[${hy.read()}|${base_read2(hyb)}|${hyb.b_read()}] x[${bref_read2(x)}] h[${base_read2(hb)}] ` + probe();
				}
				print(probe2()); print(probe2());
				print(`${names(live)} ${names(x)} ${names(y)}`);
			)JAI",
				"x[a5556 e115|a5556 e115|a5556|a5556 c3003] h[a556 e15|a556|a556 c303] live[a56 c6|a56]\n"
				"x[a6667 e137|a6667 e137|a6667|a6667 c6003] h[a667 e17|a667|a667 c603] live[a67 c9|a67]\n"
				"y[a1112 c3336 d48|a1112 c3336 d48|a1112 c3336|a1112 c3336] hy[a112 c336 d8|a112 c336|a112 c336] x[a6668 c6006] h[a668 c606] x[a7779 e159|a7779 e159|a7779|a7779 c9006] h[a779 e19|a779|a779 c906] live[a78 c12|a78]\n"
				"y[a2223 c6669 d92|a2223 c6669 d92|a2223 c6669|a2223 c6669] hy[a223 c669 d12|a223 c669|a223 c669] x[a7780 c9009] h[a780 c909] x[a8891 e181|a8891 e181|a8891|a8891 c12009] h[a891 e21|a891|a891 c1209] live[a89 c15|a89]\n"
				"a,c, a,c,e, a,c,d,\n");
		});

		test("b5_a_class_takes_another_base", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class A {
					int a = 1;
					string a_read() { return `a${a}`; }
					void a_write(int k) { a = a + k; }
				}
				class B {
					int b = 2;
					string b_read() { return `b${b}`; }
					void b_write(int k) { b = b + 2 * k; }
				}
				class D : A {
					int d = 3;
					string read() { return `a${a} d${d}`; }
					void write(int k) { a += k; d = d + 3 * k; }
				}
				string dref_read(D& r) { return `a${r.a} d${r.d}`; }
				void dref_write(D& r, int k) { r.a += k; r.d += 3 * k; }
				string aref_read(A& r) { return `a${r.a}`; }
				void aref_write(A& r, int k) { r.a += k; }
				string abase_read(shared_ptr<A> h) { return `a${h.a}`; }
				void abase_write(shared_ptr<A> h, int k) { h.a += k; }
				D x;
				shared_ptr<D> hd = make_shared<D>();
				shared_ptr<A> ha = hd;
				string probe() {
					string s = "";
					try { x.write(1); s += "w"; } catch (err) { s += `!${err}`; }
					try { dref_write(x, 10); s += "w"; } catch (err) { s += `!${err}`; }
					try { aref_write(x, 100); s += "w"; } catch (err) { s += `!${err}`; }
					try { x.a_write(1000); s += "w"; } catch (err) { s += `!${err}`; }
					try { hd.write(1); s += "w"; } catch (err) { s += `!${err}`; }
					try { abase_write(ha, 10); s += "w"; } catch (err) { s += `!${err}`; }
					try { ha.a_write(100); s += "w"; } catch (err) { s += `!${err}`; }
					s += " x[";
					try { s += x.read(); } catch (err) { s += `!${err}`; }
					try { s += "|" + dref_read(x); } catch (err) { s += `|!${err}`; }
					try { s += "|" + aref_read(x); } catch (err) { s += `|!${err}`; }
					try { s += "|" + x.a_read(); } catch (err) { s += `|!${err}`; }
					s += "] h[";
					try { s += hd.read(); } catch (err) { s += `!${err}`; }
					try { s += "|" + abase_read(ha); } catch (err) { s += `|!${err}`; }
					try { s += "|" + ha.a_read(); } catch (err) { s += `|!${err}`; }
					return s + "]";
				}
				print(probe()); print(probe());
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
			)JAI",
				"wwwwwww x[a1112 d36|a1112 d36|a1112|a1112] h[a112 d6|a112|a112]\n"
				"wwwwwww x[a2223 d69|a2223 d69|a2223|a2223] h[a223 d9|a223|a223]\n");
			unit(h, R"JAI(
				class D : B {
					int d = 3;
					string read() { return `b${b} d${d}`; }
					void write(int k) { b += 2 * k; d = d + 3 * k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe());
				print(probe());
				string dref_read2(D& r) { return `b${r.b} d${r.d}`; }
				void dref_write2(D& r, int k) { r.b += 2 * k; r.d += 3 * k; }
				string bref_read(B& r) { return `b${r.b}`; }
				void bref_write(B& r, int k) { r.b += 2 * k; }
				string bbase_read(shared_ptr<B> h) { return `b${h.b}`; }
				void bbase_write(shared_ptr<B> h, int k) { h.b += 2 * k; }
				D y;
				shared_ptr<D> hy = make_shared<D>();
				shared_ptr<B> hyb = hy;
				string probe2() {
					x.write(1); dref_write2(x, 10); bref_write(x, 100); x.b_write(1000);
					hd.write(1); hd.b_write(10);
					y.write(1); dref_write2(y, 10); bref_write(y, 100); y.b_write(1000);
					hy.write(1); bbase_write(hyb, 10); hyb.b_write(100);
					return `x[${x.read()}|${dref_read2(x)}|${bref_read(x)}|${x.b_read()}] h[${hd.read()}|${hd.b_read()}] y[${y.read()}|${dref_read2(y)}|${bref_read(y)}|${y.b_read()}] hy[${hy.read()}|${bbase_read(hyb)}|${hyb.b_read()}]`;
				}
				print(probe2()); print(probe2());
				print(`${names(x)} ${names(y)}`);
				string held = ""; try { held = abase_read(ha); } catch (err) { held = `!${err}`; } print(held);
			)JAI",
				"w!D has no member 'a'!Cannot pass D to parameter 'r' of 'aref_write' (declared A&)!D has no member 'a_write'w!D has no member 'a'!D has no member 'a_write' x[b4 d72|!D has no member 'a'|!Cannot pass D to parameter 'r' of 'aref_read' (declared A&)|!D has no member 'a_read'] h[b4 d12|!D has no member 'a'|!D has no member 'a_read']\n"
				"w!D has no member 'a'!Cannot pass D to parameter 'r' of 'aref_write' (declared A&)!D has no member 'a_write'w!D has no member 'a'!D has no member 'a_write' x[b6 d75|!D has no member 'a'|!Cannot pass D to parameter 'r' of 'aref_read' (declared A&)|!D has no member 'a_read'] h[b6 d15|!D has no member 'a'|!D has no member 'a_read']\n"
				"x[b2228 d108|b2228 d108|b2228|b2228] h[b28 d18|b28] y[b2224 d36|b2224 d36|b2224|b2224] hy[b224 d6|b224|b224]\n"
				"x[b4450 d141|b4450 d141|b4450|b4450] h[b50 d21|b50] y[b4446 d69|b4446 d69|b4446|b4446] hy[b446 d9|b446|b446]\n"
				"b,d, b,d,\n"
				"!D has no member 'a'\n");
		});

		test("b6_a_base_gains_a_field_its_derived_class_declares", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class B {
					int a = 1;
					string b_read() { return `a${a}`; }
					void b_write(int k) { a = a + k; }
				}
				class D : B {
					int y = 0;
					int x = 2;
					string read() { return `a${a} y${y} x${x}`; }
					void write(int k) { a += k; y = y + 2 * k; x += 3 * k; }
				}
				string dref_read(D& r) { return `a${r.a} y${r.y} x${r.x}`; }
				void dref_write(D& r, int k) { r.a += k; r.y += 2 * k; r.x = r.x + 3 * k; }
				string bref_read(B& r) { return `a${r.a}`; }
				void bref_write(B& r, int k) { r.a += k; }
				string base_read(shared_ptr<B> h) { return `a${h.a}`; }
				void base_write(shared_ptr<B> h, int k) { h.a += k; }
				D v;
				shared_ptr<D> hd = make_shared<D>();
				shared_ptr<B> hb = hd;
				string probe() {
					v.write(1); dref_write(v, 10); bref_write(v, 100); v.b_write(1000);
					hd.write(1); base_write(hb, 10); hb.b_write(100);
					return `v[${v.read()}|${dref_read(v)}|${bref_read(v)}|${v.b_read()}] h[${hd.read()}|${base_read(hb)}|${hb.b_read()}]`;
				}
				print(probe()); print(probe());
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
			)JAI",
				"v[a1112 y22 x35|a1112 y22 x35|a1112|a1112] h[a112 y2 x5|a112|a112]\n"
				"v[a2223 y44 x68|a2223 y44 x68|a2223|a2223] h[a223 y4 x8|a223|a223]\n");
			unit(h, R"JAI(
				class B {
					int a = 1;
					int x = 9;
					string b_read() { return `a${a} x${x}`; }
					void b_write(int k) { a = a + k; x += 5 * k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				string bref_read2(B& r) { return `a${r.a} x${r.x}`; }
				void bref_write2(B& r, int k) { r.a += k; r.x += 5 * k; }
				string base_read2(shared_ptr<B> h) { return `a${h.a} x${h.x}`; }
				void base_write2(shared_ptr<B> h, int k) { h.a += k; h.x += 5 * k; }
				D w;
				B plain;
				string probe2() {
					bref_write2(v, 1); base_write2(hb, 1); w.write(1); bref_write2(w, 10); w.b_write(100); plain.b_write(1); bref_write2(plain, 10);
					return `v[${v.read()}|${bref_read2(v)}|${v.b_read()}] h[${hd.read()}|${base_read2(hb)}|${hb.b_read()}] w[${w.read()}|${dref_read(w)}|${bref_read2(w)}|${w.b_read()}] plain[${plain.b_read()}|${bref_read2(plain)}]`;
				}
				print(probe2()); print(probe2());
				print(`${names(v)} ${names(w)} ${names(plain)}`);
			)JAI",
				"v[a3334 y66 x5101|a3334 y66 x5101|a3334|a3334 x5101] h[a334 y6 x511|a334|a334 x511]\n"
				"v[a4445 y88 x10134|a4445 y88 x10134|a4445|a4445 x10134] h[a445 y8 x1014|a445|a445 x1014]\n"
				"v[a4446 y88 x10139|a4446 x10139|a4446 x10139] h[a446 y8 x1019|a446 x1019|a446 x1019] w[a112 y2 x555|a112 y2 x555|a112 x555|a112 x555] plain[a12 x64|a12 x64]\n"
				"v[a4447 y88 x10144|a4447 x10144|a4447 x10144] h[a447 y8 x1024|a447 x1024|a447 x1024] w[a223 y4 x1108|a223 y4 x1108|a223 x1108|a223 x1108] plain[a23 x119|a23 x119]\n"
				"a,x,y,x, a,x,y,x, a,x,\n");
		});

		test("b7_two_bases_each_reloaded", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class A {
					int a = 1;
					string a_read() { return `a${a}`; }
					void a_write(int k) { a = a + k; }
				}
				class B {
					int b = 2;
					string b_read() { return `b${b}`; }
					void b_write(int k) { b = b + 2 * k; }
				}
				class D : A, B {
					int d = 3;
					string read() { return `a${a} b${b} d${d}`; }
					void write(int k) { a += k; b = b + 2 * k; d += 3 * k; }
				}
				string dref_read(D& r) { return `a${r.a} b${r.b} d${r.d}`; }
				void dref_write(D& r, int k) { r.a += k; r.b += 2 * k; r.d = r.d + 3 * k; }
				string aref_read(A& r) { return `a${r.a}`; }
				void aref_write(A& r, int k) { r.a += k; }
				string bref_read(B& r) { return `b${r.b}`; }
				void bref_write(B& r, int k) { r.b += 2 * k; }
				string abase_read(shared_ptr<A> h) { return `a${h.a}`; }
				void abase_write(shared_ptr<A> h, int k) { h.a += k; }
				string bbase_read(shared_ptr<B> h) { return `b${h.b}`; }
				void bbase_write(shared_ptr<B> h, int k) { h.b += 2 * k; }
				D x;
				B plain;
				shared_ptr<D> hd = make_shared<D>();
				shared_ptr<A> ha = hd;
				shared_ptr<B> hb = hd;
				string probe() {
					x.write(1); dref_write(x, 10); aref_write(x, 100); bref_write(x, 100); x.a_write(1000); x.b_write(1000);
					hd.write(1); abase_write(ha, 10); bbase_write(hb, 10); ha.a_write(100); hb.b_write(100);
					plain.b_write(1); bref_write(plain, 10);
					return `x[${x.read()}|${dref_read(x)}|${aref_read(x)}|${bref_read(x)}|${x.a_read()}|${x.b_read()}] h[${hd.read()}|${abase_read(ha)}|${bbase_read(hb)}|${ha.a_read()}|${hb.b_read()}] plain[${plain.b_read()}|${bref_read(plain)}]`;
				}
				print(probe()); print(probe());
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
				print(`${names(x)} ${names(plain)}`);
			)JAI",
				"x[a1112 b2224 d36|a1112 b2224 d36|a1112|b2224|a1112|b2224] h[a112 b224 d6|a112|b224|a112|b224] plain[b24|b24]\n"
				"x[a2223 b4446 d69|a2223 b4446 d69|a2223|b4446|a2223|b4446] h[a223 b446 d9|a223|b446|a223|b446] plain[b46|b46]\n"
				"a,b,d, b,\n");
			unit(h, R"JAI(
				class B {
					int b = 2;
					int n = 7;
					string b_read() { return `b${b} n${n}`; }
					void b_write(int k) { b = b + 2 * k; n += 5 * k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
			)JAI",
				"x[a3334 b6668 d102|a3334 b6668 d102|a3334|b6668|a3334|b6668 n5007] h[a334 b668 d12|a334|b668|a334|b668 n507] plain[b68 n12|b68]\n"
				"x[a4445 b8890 d135|a4445 b8890 d135|a4445|b8890|a4445|b8890 n10007] h[a445 b890 d15|a445|b890|a445|b890 n1007] plain[b90 n17|b90]\n");
			unit(h, R"JAI(
				class A {
					int m = 4;
					int a = 1;
					string a_read() { return `m${m} a${a}`; }
					void a_write(int k) { m += 7 * k; a = a + k; }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				string bref_read2(B& r) { return `b${r.b} n${r.n}`; }
				void bref_write2(B& r, int k) { r.b += 2 * k; r.n += 5 * k; }
				string aref_read2(A& r) { return `m${r.m} a${r.a}`; }
				void aref_write2(A& r, int k) { r.m += 7 * k; r.a += k; }
				D y;
				string probe2() {
					bref_write2(x, 1); aref_write2(x, 1); bref_write2(y, 1); aref_write2(y, 10); y.write(100); y.a_write(1000); y.b_write(1000);
					return `x[${x.read()}|${aref_read2(x)}|${bref_read2(x)}] y[${y.read()}|${dref_read(y)}|${aref_read2(y)}|${bref_read2(y)}|${y.a_read()}|${y.b_read()}]`;
				}
				print(probe2()); print(probe2());
				print(`${names(x)} ${names(y)} ${names(plain)}`);
			)JAI",
				"x[a5556 b11112 d168|a5556 b11112 d168|a5556|b11112|m7004 a5556|b11112 n15007] h[a556 b1112 d18|a556|b1112|m704 a556|b1112 n1507] plain[b112 n22|b112]\n"
				"x[a6667 b13334 d201|a6667 b13334 d201|a6667|b13334|m14004 a6667|b13334 n20007] h[a667 b1334 d21|a667|b1334|m1404 a667|b1334 n2007] plain[b134 n27|b134]\n"
				"x[a6668 b13336 d201|m14011 a6668|b13336 n20012] y[a1111 b2204 d303|a1111 b2204 d303|m7074 a1111|b2204 n5012|m7074 a1111|b2204 n5012]\n"
				"x[a6669 b13338 d201|m14018 a6669|b13338 n20017] y[a2221 b4406 d603|a2221 b4406 d603|m14144 a2221|b4406 n10017|m14144 a2221|b4406 n10017]\n"
				"m,a,b,n,d, m,a,b,n,d, b,n,\n");
		});

		// a script class over a C++ base: its own fields through this, a reference and a handle, the base's state through the base's methods
		test("a_script_class_over_a_host_base_gains_a_field", [this]() {
			layout_host h;
			dynamic_binder<layout_host_base>(*h.eng, "HostBase").constructor<int>().method("twice", &layout_host_base::twice).method("add", &layout_host_base::add).build();
			unit(h, R"JAI(
				class W : HostBase {
					int extra = 1;
					W(int v) : super(v) {}
					string read() { return `e${extra} t${twice()}`; }
					void write(int k) { extra = extra + 2 * k; add(k); }
				}
				string ref_read(W& r) { return `e${r.extra} t${r.twice()}`; }
				void ref_write(W& r, int k) { r.extra += 2 * k; r.add(k); }
				W w = W(5);
				shared_ptr<W> hw = make_shared<W>(7);
				string probe() {
					w.write(1); ref_write(w, 10);
					hw.write(1); hw.extra += 20; hw.add(10);
					return `w[${w.read()}|${ref_read(w)}] h[${hw.read()}|e${hw.extra} t${hw.twice()}]`;
				}
				print(probe()); print(probe());
			)JAI",
				"w[e23 t32|e23 t32] h[e23 t36|e23 t36]\n"
				"w[e45 t54|e45 t54] h[e45 t58|e45 t58]\n");
			unit(h, R"JAI(
				class W : HostBase {
					int extra = 1;
					int more = 9;
					W(int v) : super(v) {}
					string read() { return `e${extra} m${more} t${twice()}`; }
					void write(int k) { extra = extra + 2 * k; more += 3 * k; add(k); }
				}
			)JAI", "");
			unit(h, R"JAI(
				print(probe()); print(probe());
				W made = W(1);
				made.write(1);
				print(made.read());
			)JAI",
				"w[e67 m12 t76|e67 t76] h[e67 m12 t80|e67 t80]\n"
				"w[e89 m15 t98|e89 t98] h[e89 m15 t102|e89 t102]\n"
				"e3 m12 t4\n");
		});

		// ---- an object re-classed in place (an assignment, extend) while its own method runs, and the levels of a construction and a
		// destruction: the object answers as another class with no reload ----

		test("an_object_changes_class_while_its_method_runs", [this]() {
			layout_host h;
			unit(h, R"JAI(
				int g = 500;
				class B {
					int a = 1;
					int c = 2;
					string b_read() { return `a${a} c${c}`; }
					void b_write(int k) { a = a + k; c += 2 * k; }
					string go(int how) {
						string s = `before[a${a} c${c} g${g}]`;
						a += 1; c = c + 1; g += 1;
						morph(how);
						s += ` after[a${a} c${c} g${g}]`;
						a += 1; c = c + 1; g += 1;
						return s + ` end[a${a} c${c} g${g}|${b_read()}]`;
					}
				}
				class D : B {
					int d = 5;
					int g = 70;
					string read() { return `a${a} c${c} d${d} g${g}`; }
					void write(int k) { a += k; c = c + 2 * k; d += 3 * k; }
				}
				class F : B {
					int f = 9;
					string read() { return `a${a} c${c} f${f}`; }
				}
				B x;
				B& r = x;
				shared_ptr<B> h = make_shared<B>();
				string names(var o) { string s = ""; for (auto f : reflect::fields(o)) { s += f["name"] + ","; } return s; }
				void morph(int how) {
					if (how == 1) { D d; d.a = 50; d.c = 60; d.d = 61; x = d; }
					if (how == 2) { extend(x, D); }
					if (how == 3) { F f; f.a = 80; f.c = 81; x = f; }
					if (how == 4) { B b; b.a = 90; b.c = 91; x = b; }
				}
				print(x.go(0)); print(x.go(0));
				print(`${names(x)} ${x.b_read()} ${r.a}`);
				print(x.go(1));
				print(`${names(x)} ${x.b_read()} ${r.a} ${r.c} g${g}`);
				print(x.go(0));
				string dref_read(D& q) { return q.read(); }
				string s1 = ""; try { s1 = dref_read(x); } catch (err) { s1 = `!${err}`; } print(s1);
				print(x.go(3));
				print(`${names(x)} ${x.b_read()} ${r.a} ${r.c} g${g}`);
				print(x.go(4));
				print(`${names(x)} ${x.b_read()} ${r.a} ${r.c} g${g}`);
				print(x.go(2));
				print(`${names(x)} ${x.b_read()} ${r.a} ${r.c} g${g}`);
				print(x.go(0));
			)JAI",
				"before[a1 c2 g500] after[a2 c3 g501] end[a3 c4 g502|a3 c4]\n"
				"before[a3 c4 g502] after[a4 c5 g503] end[a5 c6 g504|a5 c6]\n"
				"a,c, a5 c6 5\n"
				"before[a5 c6 g504] after[a50 c60 g70] end[a51 c61 g71|a51 c61]\n"
				"a,c,d,g, a51 c61 51 61 g505\n"
				"before[a51 c61 g71] after[a52 c62 g72] end[a53 c63 g73|a53 c63]\n"
				"a53 c63 d61 g73\n"
				"before[a53 c63 g73] after[a80 c81 g505] end[a81 c82 g506|a81 c82]\n"
				"a,c,f, a81 c82 81 82 g506\n"
				"before[a81 c82 g506] after[a90 c91 g507] end[a91 c92 g508|a91 c92]\n"
				"a,c, a91 c92 91 92 g508\n"
				"before[a91 c92 g508] after[a92 c93 g70] end[a93 c94 g71|a93 c94]\n"
				"a,c,d,g, a93 c94 93 94 g509\n"
				"before[a93 c94 g71] after[a94 c95 g72] end[a95 c96 g73|a95 c96]\n");
		});

		test("construction_and_destruction_levels_read_their_fields", [this]() {
			layout_host h;
			unit(h, R"JAI(
				string log = "";
				class A {
					int a = 1;
					int a2 = 11;
					A() { a += 100; log += `A(${a_read()})`; }
					~A() { a += 1; log += `~A(${a_read()})`; }
					string a_read() { return `a${a} a2${a2}`; }
				}
				class B {
					int b = 2;
					int b2 = 22;
					B() { b += 200; b2 = b2 + 1; log += `B(${b_read()}|${who()})`; }
					~B() { b += 2; log += `~B(${b_read()}|${who()})`; }
					string b_read() { return `b${b} b2${b2}`; }
					string who() { return `B:b${b}`; }
				}
				class D : A, B {
					int d = 3;
					D() : A(), B() { d += 300; log += `D(${read()}|${who()})`; }
					~D() { d += 3; log += `~D(${read()}|${who()})`; }
					string read() { return `a${a} a2${a2} b${b} b2${b2} d${d}`; }
					string who() override { return `D:d${d} b${b}`; }
				}
				class S : B {
					int s = 4;
					S() : B() { s += 400; log += `S(${b_read()} s${s}|${who()})`; }
					~S() { s += 4; log += `~S(${b_read()} s${s}|${who()})`; }
					string who() override { return `S:s${s} b${b}`; }
				}
				void scope() { D x; log += `[${x.read()}|${x.a_read()}|${x.b_read()}]`; S y; log += `[${y.b_read()} s${y.s}]`; }
				scope(); print(log); log = "";
				scope(); print(log); log = "";
				shared_ptr<D> h = make_shared<D>(); log += `{${h.read()}}`; h = null; print(log); log = "";
			)JAI",
				"A(a101 a211)B(b202 b223|B:b202)D(a101 a211 b202 b223 d303|D:d303 b202)[a101 a211 b202 b223 d303|a101 a211|b202 b223]B(b202 b223|B:b202)S(b202 b223 s404|S:s404 b202)[b202 b223 s404]~S(b202 b223 s408|S:s408 b202)~B(b204 b223|B:b204)~D(a101 a211 b202 b223 d306|D:d306 b202)~B(b204 b223|B:b204)~A(a102 a211)\n"
				"A(a101 a211)B(b202 b223|B:b202)D(a101 a211 b202 b223 d303|D:d303 b202)[a101 a211 b202 b223 d303|a101 a211|b202 b223]B(b202 b223|B:b202)S(b202 b223 s404|S:s404 b202)[b202 b223 s404]~S(b202 b223 s408|S:s408 b202)~B(b204 b223|B:b204)~D(a101 a211 b202 b223 d306|D:d306 b202)~B(b204 b223|B:b204)~A(a102 a211)\n"
				"A(a101 a211)B(b202 b223|B:b202)D(a101 a211 b202 b223 d303|D:d303 b202){a101 a211 b202 b223 d303}~D(a101 a211 b202 b223 d306|D:d306 b202)~B(b204 b223|B:b204)~A(a102 a211)\n");
		});

		// a rollback gives the fields their snapshot values under the frame that asked for it
		test("a_rollback_reached_from_a_method", [this]() {
			layout_host h;
			unit(h, R"JAI(
				int g = 5;
				class K {
					int a = 1;
					array<int> items = [1];
					string run(bool roll) {
						string out = `[a=${a} items=${items} g=${g}]`;
						a += 1; items.push(9); g += 1;
						auto snap = snapshot();
						a += 10; items.push(8); g += 10;
						out += `[a=${a} items=${items} g=${g}]`;
						if (roll) { snap.rollback(); } else { snap.discard(); }
						out += `[a=${a} items=${items} g=${g}]`;
						a += 100; items[0] += 1; g += 100;
						return out + `[a=${a} items=${items} g=${g}]`;
					}
				}
				K k;
				print(k.run(false)); print(k.run(false)); print(k.run(true)); print(k.run(true)); print(k.run(false));
			)JAI",
				"[a=1 items=[1] g=5][a=12 items=[1, 9, 8] g=16][a=12 items=[1, 9, 8] g=16][a=112 items=[2, 9, 8] g=116]\n"
				"[a=112 items=[2, 9, 8] g=116][a=123 items=[2, 9, 8, 9, 8] g=127][a=123 items=[2, 9, 8, 9, 8] g=127][a=223 items=[3, 9, 8, 9, 8] g=227]\n"
				"[a=223 items=[3, 9, 8, 9, 8] g=227][a=234 items=[3, 9, 8, 9, 8, 9, 8] g=238][a=224 items=[3, 9, 8, 9, 8, 9] g=228][a=324 items=[4, 9, 8, 9, 8, 9] g=328]\n"
				"[a=324 items=[4, 9, 8, 9, 8, 9] g=328][a=335 items=[4, 9, 8, 9, 8, 9, 9, 8] g=339][a=325 items=[4, 9, 8, 9, 8, 9, 9] g=329][a=425 items=[5, 9, 8, 9, 8, 9, 9] g=429]\n"
				"[a=425 items=[5, 9, 8, 9, 8, 9, 9] g=429][a=436 items=[5, 9, 8, 9, 8, 9, 9, 9, 8] g=440][a=436 items=[5, 9, 8, 9, 8, 9, 9, 9, 8] g=440][a=536 items=[6, 9, 8, 9, 8, 9, 9, 9, 8] g=540]\n");
		});


		// ---- a reload reached while method frames hold their receivers: each frame goes on under the names' new meaning ----

		test("a_reload_reached_through_nested_calls", [this]() {
			holder("down(3);", k_call_chain);
		});

		test("a_reload_by_execute_file_reached_through_nested_calls", [this]() {
			holder("down(3);", k_call_chain, {}, {}, {}, "reload_file");
		});

		test("a_reload_by_import_reached_through_nested_calls", [this]() {
			holder("down(3);", k_call_chain, {}, {}, {}, "reload_by_import");
		});

		test("a_reload_reached_from_a_sort_comparator", [this]() {
			const std::string sorted = " sorted=[1, 2, 3]";
			holder("array<int> order = [3, 1, 2]; order.sort([](int l, int r) { reload_now(); return l < r; }); out += ` sorted=${order}`;", {}, sorted, sorted, sorted);
		});

		test("a_reload_reached_from_a_remove_if_predicate", [this]() {
			const std::string left = " left=[3, 1]";
			holder("array<int> left = [3, 1, 2, 4]; left.remove_if([](int v) { reload_now(); return v % 2 == 0; }); out += ` left=${left}`;", {}, left, left, left);
		});

		test("a_reload_reached_from_a_for_each_callback", [this]() {
			const std::string seen = " seen=2";
			holder("array<int> seen = [3, 1]; seen.for_each([](int v) { reload_now(); }); out += ` seen=${seen.size()}`;", {}, seen, seen, seen);
		});

		test("a_reload_reached_from_a_coroutine_a_method_resumes", [this]() {
			const std::string yielded = " yielded=5";
			holder("auto c = reloader(); out += ` yielded=${c.next()}`;", "coroutine int reloader() { reload_now(); yield 5; }\n", yielded, yielded, yielded);
		});

		// the two constructors' frames hold the object they make
		test("a_reload_reached_from_a_base_constructor_level", [this]() {
			holder("if (true) { Made made = Made(true); } out += ` ${level_log}`; level_log = \"\";", k_level_classes, levels_printed(60), levels_printed(64), levels_printed(68), "reload", 4);
		});

		// ~Made ended before the reload: ~Base's frame, K::run's and M::relay's are the three
		test("a_reload_reached_from_a_base_destructor_level", [this]() {
			holder("if (true) { Made made = Made(false); } out += ` ${level_log}`; level_log = \"\";", k_level_classes, levels_printed(60), levels_printed(64), levels_printed(68), "reload", 3);
		});

		// the lambda uses M's fields through the this it captured; one that copied a local too is compiled against M, and its frame holds
		// the receiver however it is entered
		test("a_reload_reached_from_a_this_lambda_of_the_method", [this]() {
			const std::string body = "m += 1; gm += 1; reload_now(); m += 1; gm += 1; ";
			const std::string told = "{ string t = ` L[m=${m} gm=${gm}`; " + body + "return t + ` -> m=${m} gm=${gm}]`; }; out += inner();";
			this_lambda("auto inner = [this]() " + told, 3, true);
			this_lambda("int copied = 1; auto inner = [this, copied]() " + told, 3, true);
			this_lambda("int copied = 1; array<int> once = [1]; once.for_each([this, copied](int v) { " + body + "});", 3, false);
		});

		// a third method frame stands in a reentrant execute over the first two
		test("a_reload_reached_from_a_method_in_a_nested_execute", [this]() {
			const std::string deep = R"JAI(
				int gl = 60;
				class N {
					int v = 1;
					string inner() {
						string out = `in[v=${v} gl=${gl}`;
						v += 1; gl += 1;
						reload_now();
						v += 1; gl += 1;
						return out + ` -> v=${v} gl=${gl}]`;
					}
				}
				N deep;
			)JAI";
			holder("out += \" \" + nested(\"deep.inner()\");", deep, " in[v=1 gl=60 -> v=3 gl=62]", " in[v=3 gl=62 -> v=5 gl=64]", " in[v=5 gl=64 -> v=7 gl=66]", "reload", 3);
		});

		// a definition that touches neither class and one the engine rejects move the same counters: the frames go on as they were
		test("a_definition_of_another_class_reached_from_method_frames_changes_nothing", [this]() {
			layout_host h;
			unit(h, holder_definitions("down(3);", k_call_chain), "");
			unit(h, k_holder_warm, warm_printed());
			unit(h, 2, "next_classes = \"class Other { int z = 1; }\";\n" + k_holder_go + k_holder_state, unchanged_printed() + "ok;\n" + k_unchanged_state);
		});

		test("a_rejected_reload_reached_from_method_frames_changes_nothing", [this]() {
			layout_host h;
			unit(h, holder_definitions("down(3);", k_call_chain), "");
			unit(h, k_holder_warm, warm_printed());
			unit(h, 2, "int boom() { throw \"boom\"; }\n"
			        "next_classes = \"class K { int n = 1; float x = 1.5; string s = \\\"f\\\"; array<int> items = [1, 2, 3]; int t = boom(); string run(int at) { return \\\"new\\\"; } }\";\n" +
			        k_holder_go + k_holder_state, unchanged_printed() + "rejected: boom;\n" + k_unchanged_state);
			unit(h, 2, k_holder_arm + "K again;\nprint(again.run(1));\n",
			     "[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=19 gs=Gzzzz gf=1000]M[m=7 gm=11 -> m=9 gm=41][1: n=104/208 x=200.5 s=gab/3 items=3,4,5 gn=503 gs=Fz gf=5001][2: n=108/216 x=400.5 s=gabab/5 items=4,5,6 gn=506 gs=Fzz gf=5002]\n");
		});

		test("a_class_bound_from_the_host_reached_from_method_frames_changes_nothing", [this]() {
			layout_host h;
			unit(h, holder_definitions("bind_now();", "bool binding = false;\nvoid bind_now() { if (binding) { binding = false; bind_late(); } }\n"), "");
			unit(h, k_holder_warm, warm_printed());
			unit(h, 2, "binding = true;\n" + k_holder_go + k_holder_state, unchanged_printed() + "\n" + k_unchanged_state);
			unit(h, "BoundLate late; print(late.doubled());\n", "8\n");
		});

		// ---- runs: the frames of a run asleep, and of a run another one stands on, are no part of the running stack ----

		test("a_run_asleep_in_its_methods_goes_on_under_a_reload_from_the_host", [this]() {
			layout_host h;
			unit(h, holder_definitions("pause();", "bool pausing = false;\nvoid pause() { if (pausing) { sleep(1.0); } }\n"), "");
			unit(h, k_holder_warm, warm_printed());
			script_run run = h.eng->start("pausing = true;\n" + k_holder_go);
			check_true(run.state() == script_run::status::suspended, "the run sleeps inside M::relay under K::run");
			check_eq(std::string(), h.take());
			unit(h, 2, k_holder_classes, "");
			h.now += std::chrono::seconds(2);
			run.resume();
			check_true(run.done(), "the run finished");
			check_eq(changed_printed(), h.take());
			unit(h, "print(`program n=${n} x=${x} s=${s} items=${items} gn=${gn} gs=${gs} m=${m} gm=${gm}`);\n", k_changed_state);
		});

		// the reload is reached from the methods of one entry while the same methods of a run sleep on the same receiver
		test("a_run_asleep_in_its_methods_goes_on_under_a_reload_from_another_entrys_methods", [this]() {
			layout_host h;
			unit(h, holder_definitions("pause();", "bool pausing = false;\nvoid pause() { if (pausing) { sleep(1.0); } else { reload_now(); } }\n"), "");
			unit(h, k_holder_warm, warm_printed());
			script_run run = h.eng->start("pausing = true;\n" + k_holder_go);
			check_true(run.state() == script_run::status::suspended, "the run sleeps inside M::relay under K::run");
			unit(h, 4, "pausing = false;\n" + k_holder_arm + "K other;\nprint(other.run(1));\nprint(reload_log);\n",
			     "[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=13 gs=Gzz gf=1000]M[m=6 gm=10 -> m=8 gm=41][1: n=104/208 x=200.5 s=gab/3 items=3,4,5 gn=503 gs=Fz gf=5001][2: n=108/216 x=400.5 s=gabab/5 items=4,5,6 gn=506 gs=Fzz gf=5002]\nok;\n");
			h.now += std::chrono::seconds(2);
			run.resume();
			check_true(run.done(), "the run finished");
			check_eq(std::string("[0: n=5/10 x=2.5 s=fab/3 items=2,3,4 gn=10 gs=Gz gf=1000]M[m=5 gm=9 -> m=9 gm=42][1: n=112/224 x=800.5 s=gababab/7 items=3,4,5 gn=503 gs=Fz gf=5001]"
			                     "[2: n=116/232 x=1600.5 s=gabababab/9 items=4,5,6 gn=506 gs=Fzz gf=5002]\n"), h.take());
		});

		test("a_run_started_inside_method_frames_reloads_their_classes", [this]() {
			const std::string spawner = "void spawn_reload() { if (next_classes == \"\") { return; } string text = next_classes; next_classes = \"\"; spawn(text); reload_log += \"spawned;\"; }\n";
			layout_host h;
			unit(h, holder_definitions("spawn_reload();", spawner), "");
			unit(h, k_holder_warm, warm_printed());
			unit(h, 2, k_holder_arm + k_holder_go + k_holder_state, changed_printed() + "spawned;\n" + k_changed_state);
			check_true(h.spawned.size() == 1 && h.spawned[0].done(), "the inner run ran to its end where it was started");
		});

		test("a_run_started_inside_a_runs_method_frames_reloads_their_classes", [this]() {
			const std::string spawner = "void spawn_reload() { if (next_classes == \"\") { return; } string text = next_classes; next_classes = \"\"; spawn(text); reload_log += \"spawned;\"; }\n";
			layout_host h;
			unit(h, holder_definitions("spawn_reload();", spawner), "");
			unit(h, k_holder_warm, warm_printed());
			const unsigned long long before = h.unbound();
			script_run outer = h.eng->start(k_holder_arm + k_holder_go + k_holder_state);
			check_true(outer.done(), "the outer run finished");
			check_eq(changed_printed() + "spawned;\n" + k_changed_state, h.take());
			unbound(h, before, 2);
		});

		// ---- coroutines: a suspended coroutine's frame is in no run's stack. A coroutine method's frame binds its receiver at each
		// resume, so a layout move unbinds it before its next step ----

		test("a_suspended_method_coroutine_goes_on_under_a_reload", [this]() {
			layout_host h;
			unit(h, coroutine_definitions(), "");
			unit(h, k_coroutine_warm, k_coroutine_warm_printed);
			// M::drive's frame, and K::steps's, suspended
			unit(h, 2, "next_classes = \"class K { array<int> items = [1, 2, 3]; int gn = 500; int gf(int v) { return v + 5000; } coroutine string steps() { yield \\\"new\\\"; } } "
			        "class M { int m = 1; int gm = 40; string drive(K& k, int at) { return \\\"new\\\"; } }\";\n"
			        "K k;\nprint(mid.drive(k, 2));\nprint(reload_log);\nprint(`program n=${n} s=${s} items=${items} gn=${gn} m=${m} gm=${gm}`);\n",
			     "M[m=9 gm=17][0: n=5 s=fb items=2,4 gn=8 gf=1000]M[m=10 gm=18][1: n=9 s=fbb items=3,5 gn=9 gf=1001]M[m=11 gm=19][2: n=104 s=gb items=4,6 gn=501 gf=5002]M[m=12 gm=41]"
			     "[3: n=108 s=gbb items=5,7 gn=502 gf=5003]M[m=13 gm=42]\nok;\nprogram n=108 s=gbb items=[10, 20, 30] gn=9 m=300 gm=19\n");
			unit(h, "K made; auto c = made.steps(); print(c.next() + mid.drive(made, 9));\n", "newnew\n");
		});

		// the coroutine is suspended at a yield and held at program scope while the host reloads its class between two resumes
		test("a_method_coroutine_held_across_a_reload_from_the_host_goes_on", [this]() {
			layout_host h;
			unit(h, coroutine_definitions(), "");
			unit(h, k_coroutine_warm, k_coroutine_warm_printed);
			unit(h, "K k;\nauto held = k.steps();\nprint(held.next()); print(held.next());\n", "[0: n=5 s=fb items=2,4 gn=8 gf=1000]\n[1: n=9 s=fbb items=3,5 gn=9 gf=1001]\n");
			unit(h, 1, k_coroutine_classes, "");   // K::steps's frame, suspended
			unit(h, "print(held.next()); print(held.next());\nprint(`program n=${n} s=${s} gn=${gn}`);\n",
			     "[2: n=104 s=gb items=4,6 gn=501 gf=5002]\n[3: n=108 s=gbb items=5,7 gn=502 gf=5003]\nprogram n=108 s=gbb gn=9\n");
		});

		// the run sleeps inside the coroutine's body, a method resumed by a method
		test("a_run_asleep_in_a_method_coroutine_goes_on_under_a_reload_from_the_host", [this]() {
			layout_host h;
			unit(h, "bool pausing = false;\n" + coroutine_definitions("if (pausing) { sleep(1.0); }"), "");
			unit(h, k_coroutine_warm, k_coroutine_warm_printed);
			script_run run = h.eng->start("pausing = true;\nK k;\nprint(mid.drive(k, 9));\n");
			check_true(run.state() == script_run::status::suspended, "the run sleeps inside K::steps under M::drive");
			unit(h, 2, k_coroutine_classes, "");   // both, in the parked run's stack
			h.now += std::chrono::seconds(2);
			run.resume();
			check_true(run.done(), "the run finished");
			check_eq(std::string("M[m=9 gm=17][0: n=5 s=fb items=2,4 gn=8 gf=1000]M[m=10 gm=18][1: n=9 s=fbb items=3,5 gn=9 gf=1001]M[m=11 gm=19][2: n=104 s=gb items=4,6 gn=501 gf=5002]M[m=12 gm=40]"
			                     "[3: n=108 s=gbb items=5,7 gn=502 gf=5003]M[m=13 gm=41]\n"), h.take());
		});
	}
};

namespace {
	// reload_now() runs the classes next_classes holds through a_route, then holds then_classes: a loop that calls it every round from
	// round `at` on reaches one reload a round
	std::string site_reloader(const std::string& a_route = "reload") {
		return R"JAI(
			string next_classes = "";
			string then_classes = "";
			string reload_log = "";
			string reload_by_import(string text) {
				string path = module_of(text);
				try { import(path); return "ok"; } catch (e) { return `rejected: ${e}`; }
			}
			void reload_now() {
				if (next_classes == "") { return; }
				string text = next_classes;
				next_classes = then_classes;
				then_classes = "";
				reload_log += )JAI" + a_route + R"JAI((text) + ";";
			}
		)JAI";
	}
	std::string quoted(const std::string& a_text) {
		std::string result = "\"";
		for (const char c : a_text) {
			if (c == '"' || c == '\\') { result += '\\'; }
			result += c;
		}
		return result + "\"";
	}
	std::string arm(const std::string& a_classes, const std::string& a_then = {}) {
		return "next_classes = " + quoted(a_classes) + ";\nthen_classes = " + quoted(a_then) + ";\n";
	}

	// calls(k, rounds, at) calls k.m() once a round from one site of a function's body, after a_trigger from round `at` on
	std::string method_site(const std::string& a_trigger = "reload_now();") {
		return R"JAI(
			class K { int x = 1; int m() { return x + 10; } }
			string calls(K& k, int rounds, int at) {
				string out = "";
				for (int i = 0; i < rounds; ++i) {
					if (i >= at) { )JAI" + a_trigger + R"JAI( }
					out += `${k.m()},`;
				}
				return out;
			}
			K k;
		)JAI";
	}
	const std::string k_m_100 = "class K { int x = 1; int m() { return x + 100; } }";
	const std::string k_m_1000 = "class K { int x = 1; int m() { return x + 1000; } }";
	const std::string k_calls_warm = "print(calls(k, 3, 9));\n";
	const std::string k_calls_go = "print(calls(k, 4, 2));\nprint(reload_log);\nprint(calls(k, 2, 9));\n";
	const std::string k_calls_changed = "11,11,101,101,\nok;\n101,101,\n";
	const std::string k_calls_unchanged = "11,11,11,11,\nok;\n11,11,\n";

	// reads(k, rounds, at) reads k.x once a round from one site, and what the read raises
	const std::string k_field_site = R"JAI(
			class K { int x = 1; int y = 2; }
			string reads(K& k, int rounds, int at) {
				string out = "";
				for (int i = 0; i < rounds; ++i) {
					if (i >= at) { reload_now(); }
					try { out += `${k.x},`; } catch (e) { out += `!${e},`; }
				}
				return out;
			}
			K k;
		)JAI";
	const std::string k_x_private = "class K { private: int x = 1; public: int y = 2; }";
	const std::string k_private_text = "!Cannot access private member 'x' of class 'K',";

	// reads(k, rounds, at) reads k.in.x once a round through one path of two links, and what the read raises; k.first.x is 5
	const std::string k_path_site = R"JAI(
			class In { int x = 1; int y = 2; }
			class K { In first; In in; }
			string reads(K& k, int rounds, int at) {
				string out = "";
				for (int i = 0; i < rounds; ++i) {
					if (i >= at) { reload_now(); }
					try { out += `${k.in.x},`; } catch (e) { out += `!${e},`; }
				}
				return out;
			}
			K k;
			k.first.x = 5;
		)JAI";
	const std::string k_path_go = "print(reads(k, 4, 2));\nprint(reload_log);\nprint(reads(k, 3, 9));\n";

	// reads(k, rounds, at) reads k.items[i].x and k.loose[1].x once a round, each through one path, and what the reads raise: the elements of
	// an array of class values and of an untyped array
	const std::string k_element_path_site = R"JAI(
			class In { int x = 1; int y = 2; }
			class K { array<In> items; var loose = []; }
			string reads(K& k, int rounds, int at) {
				string out = "";
				for (int i = 0; i < rounds; ++i) {
					if (i >= at) { reload_now(); }
					int slot = i % 2;
					try { out += `${k.items[slot].x}/${k.loose[1].x},`; } catch (e) { out += `!${e},`; }
				}
				return out;
			}
			K k;
			k.items.push(In()); k.items.push(In()); k.loose.push(In()); k.loose.push(In());
		)JAI";

	// A::run calls its sibling m() once a round on a D, which inherits A's, and on an E, which overrides it; via(o) calls o.m() from one
	// site that meets both classes
	const std::string k_family = R"JAI(
			class A {
				int a = 1;
				int m() { return a + 10; }
				string run(int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						out += `${m()},`;
					}
					return out;
				}
			}
			class B { int b = 2; int m() { return b + 20; } }
			class D : A { int dv = 3; }
			class E : A { int ev = 4; int m() override { return ev + 40; } }
			int via(A& o) { return o.m(); }
			string both(D& first, E& second, int rounds, int at) {
				string out = "";
				for (int i = 0; i < rounds; ++i) {
					if (i >= at) { reload_now(); }
					out += `${via(first)}/${via(second)},`;
				}
				return out;
			}
			D d1; E e1;
		)JAI";
	const std::string k_d_overrides = "class D : A { int dv = 3; int m() override { return dv + 300; } }";
	const std::string k_e_inherits = "class E : A { int ev = 4; }";
}

// What a register body's sites remember of a class (the method a call found for a receiver's class, the slot a field read found) is let
// go when any class changes, wherever the body's chunk is held and wherever the change is reached from: each scenario runs a site until
// it has its answer, changes the class under it and runs the same site again, in the activation the change was reached from and in a
// later one. Every backend prints the same text, and the vm counts the sites that held an answer when a change cleared them
// (cell_counters::class_sites_forgotten): a scenario's count is every such site, so a site that took no answer, or one the change does
// not reach, shows as a count short
class site_invariants_tests : public suite {
public:
	site_invariants_tests() : suite("Site Invariants") {}

	static void unit(layout_host& a_host, const std::string& a_script, const std::string& a_printed) {
		check_eq(a_printed, a_host.run(a_script));
	}

	// the sites a_host's class changes cleared since a_before: a_sites where bodies run in register form and their sites keep answers
	// (the vm under --regvm), none on any other backend
	static void forgotten(layout_host& a_host, unsigned long long a_before, size_t a_sites) {
		const bool keeps = a_host.eng->get_backend_type() == backend_type::vm && detail::engine_access::register_vm(*a_host.eng) && !a_host.eng->vm_reference_mode();
		check_eq(keeps ? a_sites : size_t{0}, static_cast<size_t>(a_host.forgotten() - a_before), "sites a class change cleared");
	}

	// a unit whose class changes clear a_sites sites
	static void unit(layout_host& a_host, size_t a_sites, const std::string& a_script, const std::string& a_printed) {
		const unsigned long long before = a_host.forgotten();
		unit(a_host, a_script, a_printed);
		forgotten(a_host, before, a_sites);
	}

	// a_program's a_warm prints a_before; then a_classes are armed and a_go prints a_after, a_sites sites cleared on the way
	static void scenario(const std::string& a_program, const std::string& a_warm, const std::string& a_before, const std::string& a_classes, const std::string& a_go,
	                     const std::string& a_after, size_t a_sites, const std::string& a_route = "reload") {
		layout_host h;
		unit(h, site_reloader(a_route) + a_program + a_warm, a_before);
		unit(h, a_sites, arm(a_classes) + a_go, a_after);
	}

	// the method site of a function's body, its class changed through a_trigger
	static void reached(const std::string& a_trigger, const std::string& a_declarations = {}, const std::string& a_route = "reload") {
		scenario(a_declarations + method_site(a_trigger), k_calls_warm, "11,11,11,\n", k_m_100, k_calls_go, k_calls_changed, 1, a_route);
	}

	void forge_tests() override {
		// ---- what a site remembers: each kind of site, and each change that makes its answer another ----

		test("a_method_redefined_under_a_call_site", [this]() {
			reached("reload_now();");
		});

		test("a_base_swapped_under_a_call_site", [this]() {
			scenario(k_family + "string calls(D& d, int rounds, int at) { string out = \"\"; for (int i = 0; i < rounds; ++i) { if (i >= at) { reload_now(); } out += `${d.m()},`; } return out; }\n",
			         "print(calls(d1, 3, 9));\n", "11,11,11,\n", "class D : B { int dv = 3; }",
			         "print(calls(d1, 4, 2));\nprint(reload_log);\nprint(calls(d1, 2, 9));\n", "11,11,22,22,\nok;\n22,22,\n", 1);
		});

		test("a_method_made_private_under_a_call_site", [this]() {
			const std::string refused = "!Cannot access private member 'm' of class 'K',";
			scenario(R"JAI(
				class K { int x = 1; int m() { return x + 10; } }
				string calls(K& k, int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						try { out += `${k.m()},`; } catch (e) { out += `!${e},`; }
					}
					return out;
				}
				K k;
			)JAI", k_calls_warm, "11,11,11,\n", "class K { int x = 1; private: int m() { return x + 10; } }", k_calls_go,
			         "11,11," + refused + refused + "\nok;\n" + refused + refused + "\n", 1);
		});

		// one site meets D first and E second: D's answer is the site's own, E's a row of its table
		test("an_override_added_under_the_first_class_of_a_shared_call_site", [this]() {
			scenario(k_family, "print(both(d1, e1, 3, 9));\n", "11/44,11/44,11/44,\n", k_d_overrides,
			         "print(both(d1, e1, 4, 2));\nprint(reload_log);\nprint(both(d1, e1, 2, 9));\n", "11/44,11/44,303/44,303/44,\nok;\n303/44,303/44,\n", 1);
		});

		test("an_override_dropped_under_the_second_class_of_a_shared_call_site", [this]() {
			scenario(k_family, "print(both(d1, e1, 3, 9));\n", "11/44,11/44,11/44,\n", k_e_inherits,
			         "print(both(d1, e1, 4, 2));\nprint(reload_log);\nprint(both(d1, e1, 2, 9));\n", "11/44,11/44,11/11,11/11,\nok;\n11/11,11/11,\n", 1);
		});

		// the frame the change is reached from goes on through the general call (its receiver is let go); the next activation enters
		// through the site again
		test("an_override_added_under_a_sibling_call_site", [this]() {
			scenario(k_family, "print(d1.run(3, 9)); print(e1.run(3, 9));\n", "11,11,11,\n44,44,44,\n", k_d_overrides,
			         "print(d1.run(4, 2));\nprint(reload_log);\nprint(d1.run(2, 9)); print(e1.run(2, 9));\n", "11,11,303,303,\nok;\n303,303,\n44,44,\n", 1);
		});

		test("an_override_dropped_under_the_second_class_of_a_sibling_call_site", [this]() {
			scenario(k_family, "print(d1.run(3, 9)); print(e1.run(3, 9));\n", "11,11,11,\n44,44,44,\n", k_e_inherits,
			         "print(e1.run(4, 2));\nprint(reload_log);\nprint(d1.run(2, 9)); print(e1.run(2, 9));\n", "44,44,11,11,\nok;\n11,11,\n11,11,\n", 1);
		});

		test("a_field_made_private_under_a_read_through_a_reference", [this]() {
			scenario(k_field_site, "print(reads(k, 3, 9));\n", "1,1,1,\n", k_x_private, "print(reads(k, 4, 2));\nprint(reload_log);\nprint(reads(k, 2, 9));\n",
			         "1,1," + k_private_text + k_private_text + "\nok;\n" + k_private_text + k_private_text + "\n", 1);
		});

		test("a_field_dropped_under_a_read_through_a_reference", [this]() {
			const std::string gone = "!K has no member 'x',";
			scenario(k_field_site, "print(reads(k, 3, 9));\n", "1,1,1,\n", "class K { int y = 2; }", "print(reads(k, 4, 2));\nprint(reload_log);\nprint(reads(k, 2, 9));\n",
			         "1,1," + gone + gone + "\nok;\n" + gone + gone + "\n", 1);
		});

		// a path's rows: the last link's field made private, moved to another slot, and the link before it moved to another slot of its own
		// class (a row left warm would read the field that stands there now: In's w, K's first)
		test("a_field_made_private_under_a_path", [this]() {
			const std::string refused = "!Cannot access private member 'x' of class 'In',";
			scenario(k_path_site, "print(reads(k, 3, 9));\n", "1,1,1,\n", "class In { private: int x = 1; public: int y = 2; }", k_path_go,
			         "1,1," + refused + refused + "\nok;\n" + refused + refused + refused + "\n", 2);
		});

		test("a_field_moved_under_a_path", [this]() {
			scenario(k_path_site, "print(reads(k, 3, 9));\n", "1,1,1,\n", "class In { int w = 50; int x = 1; int y = 2; }", k_path_go, "1,1,1,1,\nok;\n1,1,1,\n", 2);
		});

		test("a_link_moved_under_a_path", [this]() {
			scenario(k_path_site, "print(reads(k, 3, 9));\n", "1,1,1,\n", "class K { In in; In first; }", k_path_go, "1,1,1,1,\nok;\n1,1,1,\n", 2);
		});

		// the member row after a subscript's holds the element's class: an array of class values lends the field by it, an untyped array's
		// element is read by it
		test("a_field_moved_under_a_path_through_an_element", [this]() {
			scenario(k_element_path_site, "print(reads(k, 4, 9));\n", "1/1,1/1,1/1,1/1,\n", "class In { int w = 50; int x = 1; int y = 2; }", "print(reads(k, 4, 2));\nprint(reload_log);\nprint(reads(k, 3, 9));\n",
			         "1/1,1/1,1/1,1/1,\nok;\n1/1,1/1,1/1,\n", 4);
		});

		test("a_field_made_private_under_a_read_of_a_local_object", [this]() {
			scenario(R"JAI(
				class K { int x = 1; int y = 2; }
				string reads(int rounds, int at) {
					K made;
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						try { out += `${made.x},`; } catch (e) { out += `!${e},`; }
					}
					return out;
				}
			)JAI", "print(reads(3, 9));\n", "1,1,1,\n", k_x_private, "print(reads(4, 2));\nprint(reload_log);\nprint(reads(2, 9));\n",
			         "1,1," + k_private_text + k_private_text + "\nok;\n" + k_private_text + k_private_text + "\n", 1);
		});

		test("a_field_made_private_under_a_read_of_an_array_s_element", [this]() {
			scenario(R"JAI(
				class K { int x = 1; int y = 2; }
				string reads(array<K>& items, int at) {
					string out = "";
					for (int i = 0; i < items.size(); ++i) {
						if (i >= at) { reload_now(); }
						K& e = items[i];
						try { out += `${e.x},`; } catch (err) { out += `!${err},`; }
					}
					return out;
				}
				array<K> items;
				for (int i = 0; i < 4; ++i) { K fresh; fresh.x = i * 10; items.push(fresh); }
			)JAI", "print(reads(items, 9));\n", "0,10,20,30,\n", k_x_private, "print(reads(items, 2));\nprint(reload_log);\nprint(reads(items, 9));\n",
			         "0,10," + k_private_text + k_private_text + "\nok;\n" + k_private_text + k_private_text + k_private_text + k_private_text + "\n", 1);
		});

		// items[i].x read through the element where the array keeps it (FIELD_GET_IC under its ARR_GET_V): an array that holds its objects by
		// handle, and one that keeps them inline
		test("a_field_made_private_under_a_read_through_an_array_s_element", [this]() {
			for (const char* rest : {"string s = \"k\";", "int y = 2;"}) {
				scenario(std::string("class K { int x = 1; ") + rest + R"JAI( }
					string reads(array<K>& items, int at) {
						string out = "";
						for (int i = 0; i < items.size(); ++i) {
							if (i >= at) { reload_now(); }
							try { out += `${items[i + 0].x},`; } catch (err) { out += `!${err},`; }
						}
						return out;
					}
					array<K> items;
					for (int i = 0; i < 4; ++i) { K fresh; fresh.x = i * 10; items.push(fresh); }
				)JAI", "print(reads(items, 9));\n", "0,10,20,30,\n", std::string("class K { private: int x = 1; public: ") + rest + " }", "print(reads(items, 2));\nprint(reload_log);\nprint(reads(items, 9));\n",
				         "0,10," + k_private_text + k_private_text + "\nok;\n" + k_private_text + k_private_text + k_private_text + k_private_text + "\n", 1);
			}
		});

		// one read site that met K first and J second: K's slot is the site's own, J's a row of its table, and a change of either class
		// clears both
		test("a_field_made_private_under_the_second_class_of_a_shared_read_site", [this]() {
			const std::string refused = "!Cannot access private member 'x' of class 'J',";
			for (const char* changed : {"class J { string s = \"j\"; private: int x = 5; }", "class K { private: int x = 1; public: string s = \"k\"; }"}) {
				const bool second = changed[6] == 'J';
				const std::string after = second ? "1," + refused + "1," + refused : k_private_text + "5," + k_private_text + "5,";
				scenario(R"JAI(
					class K { int x = 1; string s = "k"; }
					class J { string s = "j"; int x = 5; }
					string reads(array<var>& items, int rounds, int at) {
						string out = "";
						for (int i = 0; i < rounds; ++i) {
							if (i >= at) { reload_now(); }
							for (auto& e : items) { try { out += `${e.x},`; } catch (err) { out += `!${err},`; } }
						}
						return out;
					}
					array<var> items = [K(), J(), K(), J()];
				)JAI", "print(reads(items, 2, 9));\n", "1,5,1,5,1,5,1,5,\n", changed, "print(reads(items, 3, 1));\nprint(reload_log);\nprint(reads(items, 1, 9));\n",
				         "1,5,1,5," + after + after + "\nok;\n" + after + "\n", 1);
			}
		});

		test("a_callable_field_made_a_method_under_its_call_site", [this]() {
			scenario(R"JAI(
				class K { int x = 1; function<int(int)> f = [](int v) { return v + 1; }; }
				string calls(K& k, int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						out += `${k.f(i)},`;
					}
					return out;
				}
				K k;
			)JAI", k_calls_warm, "1,2,3,\n", "class K { int x = 1; int f(int v) { return v + 100; } }", k_calls_go, "1,2,102,103,\nok;\n100,101,\n", 1);
		});

		test("a_callable_field_made_private_under_its_call_site", [this]() {
			const std::string refused = "!Cannot access private member 'f' of class 'K',";
			scenario(R"JAI(
				class K { int x = 1; function<int(int)> f = [](int v) { return v + 1; }; }
				string calls(K& k, int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						try { out += `${k.f(i)},`; } catch (e) { out += `!${e},`; }
					}
					return out;
				}
				K k;
			)JAI", k_calls_warm, "1,2,3,\n", "class K { int x = 1; private: function<int(int)> f = [](int v) { return v + 1; }; }", k_calls_go,
			         "1,2," + refused + refused + "\nok;\n" + refused + refused + "\n", 1);
		});

		// the read's general form met a K, whose slot its row keeps; a value of no class answers the same read without the row, and
		// the site takes no answer from a row its read did not make
		test("a_read_of_another_kind_refills_no_site_from_an_earlier_class", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class K { float x = 1.5; int y = 2; }
				string read(var o) { try { return `${o.x}`; } catch (e) { return `!${e}`; } }
				K k;
				math::vec2 v = math::vec2(5.0, 6.0);
				print(`${read(k)} ${read(k)} ${read(v)} ${read(k)}`);
			)JAI", "1.5 1.5 5.0 1.5\n");
			unit(h, 1, "class K { private: float x = 1.5; public: int y = 2; }\nprint(`${read(v)} ${read(k)} ${read(k)}`);\n",
			     "5.0 !Cannot access private member 'x' of class 'K' !Cannot access private member 'x' of class 'K'\n");
		});

		// a bare name of a base method's body is the program's while the receiver's class takes none of its spelling: every entry
		// through a site asks again once a class changed
		test("a_derived_class_gains_a_field_spelled_as_a_base_method_s_global", [this]() {
			const std::string program = R"JAI(
				int gcount = 5;
				class A { int a = 1; int peek() { return gcount + a; } }
				class D : A { int dv = 3; }
				string peeks(D& d, int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						out += `${d.peek()},`;
					}
					return out;
				}
				D d1;
			)JAI";
			const std::string go = "print(peeks(d1, 4, 2));\nprint(reload_log);\nprint(peeks(d1, 2, 9));\n";
			scenario(program, "print(peeks(d1, 3, 9));\n", "6,6,6,\n", "class D : A { int dv = 3; int gcount = 700; }", go, "6,6,701,701,\nok;\n701,701,\n", 1);
			scenario(program, "print(peeks(d1, 3, 9));\n", "6,6,6,\n", "class D : A { int dv = 3; static int gcount = 800; }", go, "6,6,801,801,\nok;\n801,801,\n", 1);
		});

		// the same through a sibling's call: the next activation's site says anew whether the callee's frame takes the receiver's layout
		test("a_derived_class_gains_a_field_spelled_as_a_sibling_method_s_global", [this]() {
			scenario(R"JAI(
				int gcount = 5;
				class A {
					int a = 1;
					int peek() { return gcount + a; }
					string peeks(int rounds, int at) {
						string out = "";
						for (int i = 0; i < rounds; ++i) {
							if (i >= at) { reload_now(); }
							out += `${peek()},`;
						}
						return out;
					}
				}
				class D : A { int dv = 3; }
				D d1;
			)JAI", "print(d1.peeks(3, 9));\n", "6,6,6,\n", "class D : A { int dv = 3; int gcount = 700; }",
			         "print(d1.peeks(4, 2));\nprint(reload_log);\nprint(d1.peeks(2, 9));\n", "6,6,701,701,\nok;\n701,701,\n", 1);
		});

		// ---- changes that leave every answer as it was: the sites ask again and find the same ----

		// the second change finds the read's site holding its answer again: the count is one site for each
		test("a_field_read_answers_from_its_site_again_after_a_change_elsewhere", [this]() {
			layout_host h;
			unit(h, site_reloader() + k_field_site + "print(reads(k, 3, 9));\n", "1,1,1,\n");
			unit(h, 2, arm("class Other { int z = 1; }", "class Another { int z = 2; }") + "print(reads(k, 5, 1));\nprint(reload_log);\n", "1,1,1,1,1,\nok;ok;\n");
		});

		test("another_class_defined_under_warm_sites_changes_nothing", [this]() {
			scenario(method_site(), k_calls_warm, "11,11,11,\n", "class Other { int z = 1; }", k_calls_go, k_calls_unchanged, 1);
		});

		test("a_static_added_under_warm_sites_changes_nothing", [this]() {
			scenario(method_site(), k_calls_warm, "11,11,11,\n", "class K { int x = 1; int m() { return x + 10; } static int made = 0; }", k_calls_go, k_calls_unchanged, 1);
		});

		test("a_rejected_reload_under_warm_sites_changes_nothing", [this]() {
			scenario("int boom() { throw \"boom\"; }\n" + method_site(), k_calls_warm, "11,11,11,\n", "class K { int x = 1; int t = boom(); int m() { return x + 100; } }", k_calls_go,
			         "11,11,11,11,\nrejected: boom;\n11,11,\n", 1);
		});

		test("a_class_bound_from_the_host_under_warm_sites_changes_nothing", [this]() {
			layout_host h;
			unit(h, site_reloader() + "bool binding = false;\nvoid bind_now() { if (binding) { binding = false; bind_late(); } }\n" + method_site("bind_now();") + k_calls_warm, "11,11,11,\n");
			unit(h, 1, "binding = true;\nprint(calls(k, 4, 2));\nprint(calls(k, 2, 9));\n", "11,11,11,11,\n11,11,\n");
			unit(h, "BoundLate late; print(late.doubled());\n", "8\n");
		});

		// ---- where the change is reached from, the site's frame standing under it ----

		test("a_reload_by_execute_file_under_a_call_site", [this]() {
			reached("reload_now();", {}, "reload_file");
		});

		test("a_reload_by_import_under_a_call_site", [this]() {
			reached("reload_now();", {}, "reload_by_import");
		});

		test("a_reload_reached_from_a_sort_comparator_under_a_call_site", [this]() {
			reached("array<int> order = [3, 1, 2]; order.sort([](int l, int r) { reload_now(); return l < r; });");
		});

		test("a_reload_reached_from_a_nested_execute_under_a_call_site", [this]() {
			reached("nested(\"reload_deep()\");", "int reload_deep() { reload_now(); return 1; }\n");
		});

		test("a_reload_reached_from_a_coroutine_under_a_call_site", [this]() {
			reached("auto c = reloader(); c.next();", "coroutine int reloader() { reload_now(); yield 5; }\n");
		});

		test("a_reload_from_a_run_started_under_a_call_site", [this]() {
			layout_host h;
			unit(h, site_reloader() + "void spawn_reload() { if (next_classes == \"\") { return; } string text = next_classes; next_classes = \"\"; spawn(text); reload_log += \"spawned;\"; }\n" +
			        method_site("spawn_reload();") + k_calls_warm, "11,11,11,\n");
			unit(h, 1, arm(k_m_100) + k_calls_go, "11,11,101,101,\nspawned;\n101,101,\n");
			check_true(h.spawned.size() == 1 && h.spawned[0].done(), "the inner run ran to its end where it was started");
		});

		test("a_run_asleep_under_a_call_site_goes_on_under_a_reload_from_the_host", [this]() {
			layout_host h;
			unit(h, "bool pausing = false;\nvoid pause() { if (pausing) { pausing = false; sleep(1.0); } }\n" + method_site("pause();") + k_calls_warm, "11,11,11,\n");
			script_run run = h.eng->start("pausing = true;\nprint(calls(k, 4, 2));\n");
			check_true(run.state() == script_run::status::suspended, "the run sleeps inside calls");
			check_eq(std::string(), h.take());
			unit(h, 1, k_m_100 + "\n", "");
			h.now += std::chrono::seconds(2);
			run.resume();
			check_true(run.done(), "the run finished");
			check_eq(std::string("11,11,101,101,\n"), h.take());
		});

		// ---- where the site's chunk is held ----

		test("a_method_redefined_under_a_lambda_s_call_site", [this]() {
			layout_host h;
			unit(h, site_reloader() + R"JAI(
				class K { int x = 1; int m() { return x + 10; } }
				K k;
				auto in_lambda = [](K& o, int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						out += `${o.m()},`;
					}
					return out;
				};
			)JAI", "");
			unit(h, "print(in_lambda(k, 3, 9));\n", "11,11,11,\n");
			unit(h, 1, arm(k_m_100) + "print(in_lambda(k, 4, 2));\nprint(reload_log);\nprint(in_lambda(k, 2, 9));\n", k_calls_changed);
		});

		test("a_field_made_private_under_a_lambda_s_read", [this]() {
			layout_host h;
			unit(h, site_reloader() + R"JAI(
				class K { int x = 1; int y = 2; }
				K k;
				auto in_lambda = [](K& o, int rounds, int at) {
					string out = "";
					for (int i = 0; i < rounds; ++i) {
						if (i >= at) { reload_now(); }
						try { out += `${o.x},`; } catch (e) { out += `!${e},`; }
					}
					return out;
				};
			)JAI", "");
			unit(h, "print(in_lambda(k, 3, 9));\n", "1,1,1,\n");
			unit(h, 1, arm(k_x_private) + "print(in_lambda(k, 4, 2));\nprint(reload_log);\nprint(in_lambda(k, 2, 9));\n",
			     "1,1," + k_private_text + k_private_text + "\nok;\n" + k_private_text + k_private_text + "\n");
		});

		const std::string built = R"JAI(
				class K { int x = 1; int m() { return x + 10; } }
				K k;
				class Built {
					string out = "";
					Built(K& o, int rounds, int at) {
						for (int i = 0; i < rounds; ++i) {
							if (i >= at) { reload_now(); }
							out += `${o.m()},`;
						}
					}
				}
			)JAI";

		test("a_method_redefined_under_a_constructor_s_call_site", [this, built]() {
			scenario(built, "print(Built(k, 3, 9).out);\n", "11,11,11,\n", k_m_100, "print(Built(k, 4, 2).out);\nprint(reload_log);\nprint(Built(k, 2, 9).out);\n", k_calls_changed, 1);
		});

		// the first reload also constructs a Built, so the constructor compiles again and the body the outer construction still runs
		// is the earlier one, which only its frame keeps; the second reload comes while that body's site holds the first one's answer
		test("a_method_redefined_under_the_call_site_of_a_constructor_body_compiled_again", [this, built]() {
			layout_host h;
			unit(h, site_reloader() + built + "print(Built(k, 3, 9).out);\n", "11,11,11,\n");
			unit(h, 3, arm(k_m_100 + " Built(k, 1, 9);", k_m_1000) + "print(Built(k, 5, 1).out);\nprint(reload_log);\nprint(Built(k, 2, 9).out);\n", "11,101,1001,1001,1001,\nok;ok;\n1001,1001,\n");
		});

		// the body goes on running after its own class took another body for the method
		test("a_method_redefined_under_the_call_site_of_a_method_body_its_class_replaced", [this]() {
			layout_host h;
			unit(h, site_reloader() + R"JAI(
				class K { int x = 1; int m() { return x + 10; } }
				K k;
				class Outer {
					int o = 1;
					string run(K& held, int rounds, int at) {
						string out = "";
						for (int i = 0; i < rounds; ++i) {
							if (i >= at) { reload_now(); }
							out += `${held.m()},`;
						}
						return out;
					}
				}
				Outer outer;
				print(outer.run(k, 3, 9));
			)JAI", "11,11,11,\n");
			unit(h, 2, arm("class Outer { int o = 1; string run(K& held, int rounds, int at) { return \"new\"; } } " + k_m_100, k_m_1000) +
			        "print(outer.run(k, 5, 1));\nprint(reload_log);\nprint(outer.run(k, 2, 9));\n", "11,101,1001,1001,1001,\nok;ok;\nnew\n");
		});

		test("a_method_redefined_under_a_suspended_coroutine_s_call_site", [this]() {
			layout_host h;
			unit(h, R"JAI(
				class K { int x = 1; int m() { return x + 10; } }
				coroutine string steps(shared_ptr<K> o, int rounds) {
					for (int i = 0; i < rounds; ++i) { yield `${o.m()},`; }
				}
				shared_ptr<K> shared = make_shared<K>();
				auto warm = steps(shared, 3);
				print(warm.next() + warm.next() + warm.next());
				auto held = steps(shared, 4);
				print(held.next() + held.next());
			)JAI", "11,11,11,\n11,11,\n");
			unit(h, 1, k_m_100 + "\n", "");
			unit(h, "print(held.next() + held.next());\n", "101,101,\n");
		});
	}
};

}

using layout_invariants_tests = jai::foundry::tests::layout_invariants_tests;
FOUNDRY_REGISTER(layout_invariants_tests)
using site_invariants_tests = jai::foundry::tests::site_invariants_tests;
FOUNDRY_REGISTER(site_invariants_tests)
