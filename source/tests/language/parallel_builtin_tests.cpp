// Library builtins in a parallel body: print writes into its element and the lines appear at the join in iteration order (up to the
// failing element); calendar dates, a nested namespace's host entry, a namespace's constants, the reflect:: reads, debug::stack and
// debug::locals (the body's own frames), a spider::response and file::data run on the workers; the clock reads, the network calls and
// the reflect:: entries that call, construct or write stay serial. Every case holds the interpreter, the vm and its reference mode to
// one text at one, four and eight workers.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class parallel_builtin_tests : public suite {
public:
	parallel_builtin_tests() : suite("Parallel Builtins") {}

	enum class mode { interp, vm, reference };

	// what the script printed, then its value (or the error it ended with)
	static std::string run_on(mode m, size_t workers, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
		if (m == mode::reference) { e->vm_reference_mode(true); }
		stdlib::register_all(*e);
		stdlib::register_spider(*e);
		e->parallel_thread_count(workers);
		auto out = std::make_shared<std::ostringstream>();
		e->set_output_stream(out);
		std::string value;
		try { value = e->execute(script).to_string(); }
		catch (const std::exception& ex) { value = std::string("throw:") + ex.what(); }
		return out->str() + "=> " + value;
	}

	void every_way(const std::string& script, const std::string& expected, const std::string& what) {
		for (mode m : { mode::interp, mode::vm, mode::reference }) {
			for (size_t workers : { size_t(1), size_t(4), size_t(8) }) {
				const char* name = m == mode::interp ? "the interpreter" : m == mode::vm ? "the vm" : "the reference mode";
				check_eq(expected, run_on(m, workers, script), what + ": " + name + ", workers " + std::to_string(workers));
			}
		}
	}

	static std::string lines(int from, int to, const char* prefix) {
		std::string result;
		for (int i = from; i <= to; ++i) { result += prefix + std::to_string(i) + "\n"; }
		return result;
	}

	// a file of the test's own in the process's temp folder, named in a script by its absolute path: no working directory is assumed
	struct fixture_file {
		std::filesystem::path path;
		explicit fixture_file(const std::string& name) : path(test_temp_directory() / name) { std::ofstream(path, std::ios::binary) << "parallel builtins fixture\n"; }
		~fixture_file() { std::error_code error; std::filesystem::remove(path, error); }
		fixture_file(const fixture_file&) = delete;
		fixture_file& operator=(const fixture_file&) = delete;
		// the script with every FIXTURE spelled as the file's path
		std::string named_in(std::string script) const {
			const std::string spelling = path.generic_string();
			for (size_t at = script.find("FIXTURE"); at != std::string::npos; at = script.find("FIXTURE", at + spelling.size())) { script.replace(at, 7, spelling); }
			return script;
		}
	};

	void forge_tests() override {
		test("print_in_a_body_appears_at_the_join_in_iteration_order", [this]() {
			every_way(R"JAI(
array<int> xs;
for (int i = 0; i < 64; ++i) { xs.push(i); }
void shout(int v) { print("f", v); }
print("before");
parallel_for (int x : xs) { print("e", x); }
parallel_for (int x : xs) { shout(x); }
array<int> sq = parallel_transform(xs, [](int v) { print("t{}", v); return v * v; });
print("after");
sq[63];
)JAI", "before\n" + lines(0, 63, "e") + lines(0, 63, "f") + lines(0, 63, "t") + "after\n=> 3969", "plain, through a function, a format literal in a transform");
		});

		test("a_failing_element_keeps_the_lines_before_its_error", [this]() {
			every_way(R"JAI(
array<int> xs;
for (int i = 0; i < 40; ++i) { xs.push(i); }
string r = "";
try {
	parallel_for (int x : xs) {
		print("e", x);
		if (x == 17) { throw "stop at " + to_string(x); }
		print("e", x, " done");
	}
} catch (e) { r = e; }
r;
)JAI", [] {
				std::string expected;
				for (int i = 0; i < 17; ++i) { expected += "e" + std::to_string(i) + "\ne" + std::to_string(i) + " done\n"; }
				return expected + "e17\n=> stop at 17";
			}(), "the serial loop's lines up to the failing element and its lines before the throw");
		});

		test("calendar_dates_and_namespace_entries_run_on_the_workers", [this]() {
			every_way(R"JAI(
array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7];
array<int> years = [0, 0, 0, 0, 0, 0, 0, 0];
array<bool> allowed = [false, false, false, false, false, false, false, false];
array<int> pis = [0, 0, 0, 0, 0, 0, 0, 0];
parallel_for (int i : idx) {
	years[i] = time::utc_date(2020 + i, 1, 2).year;
	allowed[i] = jai::permissions::is_enabled(jai::permissions::network) || true;
	pis[i] = math::itrunc(math::pi * 100.0) + i;
}
to_json(years) + " " + to_json(allowed) + " " + to_json(pis);
)JAI", "=> [2020,2021,2022,2023,2024,2025,2026,2027] [true,true,true,true,true,true,true,true] [314,315,316,317,318,319,320,321]",
			   "calendar dates, a nested namespace's host entry and constant, math::pi");
		});

		test("a_builtin_failing_in_a_body_raises_its_own_text", [this]() {
			// a worker parks the text it builds (an error naming a value) as the calling thread does: the error reads the same in and out
			every_way(R"JAI(
array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7];
string pat = "(ab";
int month = 13;
string serial = "";
string body = "";
try { regex r = regex(pat); } catch (e) { serial += e + "|"; }
try { parallel_for (int i : idx) { regex r = regex(pat); } } catch (e) { body += e + "|"; }
try { auto d = time::utc_date(2020, month, 1); } catch (e) { serial += e + "|"; }
try { parallel_for (int i : idx) { auto d = time::utc_date(2020, month + i, 1); } } catch (e) { body += e + "|"; }
try { string h = crypto::sha256_file("no/such/file_" + to_string(month) + ".txt"); } catch (e) { serial += e + "|"; }
try { parallel_for (int i : idx) { string h = crypto::sha256_file("no/such/file_" + to_string(month) + ".txt"); } } catch (e) { body += e + "|"; }
serial == body ? "same: " + body : "serial " + serial + " body " + body;
)JAI", "=> same: regex: missing ')' to close the group at position 0|time::date: month must be 1 to 12, got 13|Cannot read file 'no/such/file_13.txt': not found|",
			   "a regex, a date and a file that fail");
		});

		test("resolve_path_sha256_file_and_the_app_folders_run_on_the_workers", [this]() {
			const fixture_file fixture("parallel_builtins_resolve_path.txt");
			every_way(fixture.named_in(R"JAI(
array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7];
string here = resolve_path("FIXTURE");
string sum = crypto::sha256_file(here);
array<bool> same = [false, false, false, false, false, false, false, false];
parallel_for (int i : idx) { same[i] = resolve_path("FIXTURE") == here && crypto::sha256_file(here) == sum && app_data_dir("app") == app_data_dir("app"); }
to_json(same);
)JAI"), "=> [true,true,true,true,true,true,true,true]", "resolve_path, crypto::sha256_file, app_data_dir");
			// a host resolver is called from the workers one at a time: every call reaches it
			for (mode m : { mode::interp, mode::vm }) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(m == mode::interp ? backend_type::interpreter : backend_type::vm);
				stdlib::register_all(*e);
				e->parallel_thread_count(8);
				int calls = 0;
				e->app_directory_resolvers([&calls](const std::string& app) { ++calls; return "/data/" + app; },
				                           [&calls](const std::string& app) { ++calls; return "/cache/" + app; });
				const std::string got = e->execute(R"JAI(
array<int> idx;
array<string> where;
for (int i = 0; i < 256; ++i) { idx.push(i); where.push(""); }
parallel_for (int i : idx) { where[i] = i % 2 == 0 ? app_data_dir("a" + to_string(i)) : app_cache_dir("c" + to_string(i)); }
where[0] + " " + where[255];
)JAI").to_string();
				check_eq(std::string("/data/a0 /cache/c255"), got, std::string("the resolvers' answers: ") + (m == mode::vm ? "vm" : "interpreter"));
				check_eq(256, calls, std::string("every worker's call reached a resolver: ") + (m == mode::vm ? "vm" : "interpreter"));
			}
		});

		test("the_reflect_reads_answer_about_any_class_on_the_workers", [this]() {
			// the classes are declared and never touched before the region: every fact a read needs is primed at its barrier
			every_way(R"JAI(
class Base { int id = 0; string tag = "b"; int twice() { return id * 2; } }
class Derived : Base { float w = 1.5; void grow(int by) { id += by; } static int made() { return 7; } private: int hidden = 3; }
class Unused : Derived { array<Base> held; map<string, Derived> named; }
int helper(int a, string b = "x") { return a; }
array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7];
array<string> out = ["", "", "", "", "", "", "", ""];
parallel_for (int i : idx) {
	Derived d;
	d.id = i;
	string s = reflect::type_name(d) + " " + reflect::type_name(idx) + " " + to_string(reflect::is_cpp_bound("Derived")) + to_string(reflect::is_cpp_bound(d));
	s += " " + to_string(reflect::has_field("Derived", "id")) + to_string(reflect::has_field(d, "w")) + to_string(reflect::has_field("Base", "w")) + to_string(reflect::has_field("Unused", "nope" + to_string(i)));
	s += " " + to_string(reflect::has_method(d, "twice")) + to_string(reflect::has_method("Base", "grow"));
	s += " " + reflect::bases("Unused").join(",") + " " + to_string(reflect::is_instance_of(d, "Base")) + to_string(reflect::generation("Derived") >= 0);
	for (auto f : reflect::fields("Unused")) { s += " " + f["name"] + ":" + f["type"] + ":" + f["access"] + ":" + f["from"]; }
	for (auto m : reflect::methods("Unused")) { s += " " + m["name"] + "/" + to_string(m["arity"]) + (m["static"] ? "s" : ""); }
	auto margs = reflect::method_arguments("Derived", "grow");
	s += " " + margs[0][0]["name"] + ":" + margs[0][0]["type"];
	auto fargs = reflect::function_arguments("helper");
	s += " " + fargs[0][1]["name"] + ":" + fargs[0][1]["type"] + ":" + to_string(fargs[0][1]["default"]);
	bool listed = false;
	for (auto c : reflect::classes()) { if (c == "Unused") { listed = true; } }
	bool fn = false;
	for (auto f : reflect::functions()) { if (f == "helper") { fn = true; } }
	bool gl = false;
	for (auto g : reflect::globals()) { if (g == "idx") { gl = true; } }
	s += " " + to_string(listed) + to_string(fn) + to_string(gl);
	s += " " + to_string(reflect::template_output_limit() > 0) + to_string(reflect::untrusted_template_output_limit() > 0) + to_string(reflect::untrusted_template_dirs().size() >= 0);
	out[i] = s;
}
bool same = true;
for (int i = 1; i < 8; ++i) { if (out[i] != out[0]) { same = false; } }
(same ? "same: " : "differ: ") + out[0];
)JAI", "=> same: Derived array<int> falsefalse truetruefalsefalse truefalse Derived truetrue id:int:public:Base tag:string:public:Base w:float:public:Derived hidden:int:private:Derived "
			   "held:array<Base>:public:Unused named:map<string,Derived>:public:Unused grow/1 made/0s twice/0 by:int b:string:true truetruetrue truetruetrue",
			   "type_name, is_cpp_bound, has_field, has_method, bases, is_instance_of, generation, fields, methods, method_arguments, function_arguments, classes, functions, globals, the template limits");
			every_way(R"JAI(
class Box { int v = 1; int read() { return v; } }
array<int> idx = [0, 1];
string r = "";
try { parallel_for (int i : idx) { Box b; auto got = reflect::get(b, "v"); } } catch (e) { r += e; }
try { parallel_for (int i : idx) { auto all = reflect::instances("Box"); } } catch (e) { r += " | " + e; }
r;
)JAI", "=> parallel_for: host function 'reflect::get' is marked jai::serial and cannot be called in a parallel body at 5:63 | "
			   "parallel_for: host function 'reflect::instances' is marked jai::serial and cannot be called in a parallel body at 6:56",
			   "the entries that call, construct, write or walk the live instances");
		});

		test("debug_stack_and_locals_answer_from_the_bodys_own_frames", [this]() {
			// the frames a chunk lists start at the body (a loop's <parallel_for>, a transform's or a reduction's function), whether the
			// chunk loop holds the body grafted or calls it, and a frame's locals leave the chunk loop's own counters out
			every_way(R"JAI(
string where() { string s = ""; for (auto f : debug::stack()) { s += f.substr(0, f.find(" (")) + ">"; } return s; }
string keys(int frame) { return debug::locals(frame).keys().join("+"); }
int square(int v) { int twice = v * 2; print("s ", where(), " ", keys(1)); return v * v; }
int bump(int v) { v += 1; for (int j = 0; j < 2; ++j) { if (j == 1) { print("b ", where(), " ", keys(1)); return v; } } return v; }
array<int> xs;
for (int i = 0; i < 16; ++i) { xs.push(i); }
void run() {
	parallel_for (int x : xs) { int mine = x; print("g ", where(), " ", keys(1), " ", debug::locals()["mine"] == x); }
	parallel_for (int x : xs) { int mine = x; for (int j = 0; j < 2; ++j) { if (j == 1) { print("c ", where(), " ", keys(1)); return; } } }
	parallel_transform(xs, square);
	parallel_transform(xs, bump);
	parallel_transform(xs, [](int v) { int inner = v; print("l ", where(), " ", keys(1)); return v; });
	parallel_reduce(xs, 0, [](int acc, int v) { int step = v; print("r ", where(), " ", keys(1)); return acc + v; }, [](int a, int b) { return a + b; });
	parallel_reduce(xs, 0, [](int acc, int v) { for (int j = 0; j < 2; ++j) { if (j == 1) { print("n ", where(), " ", keys(1)); return acc + v; } } return acc; }, [](int a, int b) { return a + b; });
	string past = "";
	parallel_for (int x : xs) { try { auto m = debug::locals(1); } catch (e) { if (x == 0) { print(e); } } }
	print(where(), " ", keys(1));
}
run();
"done";
)JAI", [] {
				std::string expected;
				for (const char* line : { "g where><parallel_for>> mine+x true\n", "c where><parallel_for>> j+mine+x\n", "s where>square> twice+v\n", "b where>bump> j+v\n",
				                          "l where><lambda>> inner+v\n", "r where><lambda>> acc+step+v\n", "n where><lambda>> acc+j+v\n" }) {
					for (int i = 0; i < 16; ++i) { expected += line; }
				}
				return expected + "'debug::locals' has no frame 1: debug::stack() lists the frames\nwhere>run><script>> past\n=> done";
			}(), "a loop grafted and called, a transform's function grafted and called, a lambda, a reduction's step grafted and called");
		});

		// what a body captures is none of its locals, a string another chunk writes at that moment among them
		test("a_bodys_locals_leave_out_what_it_captures", [this]() {
			every_way(R"JAI(
class Unit { float hp = 1.0; string name = "a name long enough for the heap"; }
array<int> xs; for (int i = 0; i < 256; ++i) { xs.push(i); }
Unit u; math::vec3 v = math::vec3(1.0, 2.0, 3.0); float f = 2.0; string text = "a text long enough for the heap"; map<string, int> m = {"a": 1};
array<string> out = array<string>(256, "");
string keys(int frame) { return debug::locals(frame).keys().join("+"); }
string all(const array<string>& a) { string s = ""; for (const auto& one : a) { if (s.find(one + ">") == -1) { s += one + ">"; } } return s; }
void program() { parallel_for (int i = 0; i < 256; ++i) { float w = v.x + v.y * f + u.hp + m["a"] + text.length(); for (int k = 0; k < 3; ++k) { w += v.x * v.y * v.z; } out[i] = keys(1); } print("program ", all(out)); }
void walked(const array<int>& ys, const math::vec3& at) { array<string> got = array<string>(256, ""); const int n = 3; parallel_for (int y : ys) { float w = at.x * n + xs[y]; got[y] = debug::locals().keys().join("+"); } print("walked ", all(got)); }
class World {
	array<string> said = array<string>(256, ""); array<float> heat = array<float>(256, 0.0); float rate = 2.0; string name = "a world with a name long enough for the heap";
	float get() { return rate; }
	string told() { float w = rate; return keys(1); }
	void writes() { parallel_for (int i = 0; i < 256; ++i) { float w = rate; heat[i] = w; said[i] = keys(1) + name.substr(0, 0); } print("writes ", all(said)); }
	void reads() { array<string> got = array<string>(256, ""); parallel_for (int i = 0; i < 256; ++i) { float w = rate * get(); got[i] = keys(1) + " " + told(); } print("reads ", all(got)); }
}
World world;
for (int round = 0; round < 3; ++round) { program(); walked(xs, v); world.writes(); world.reads(); }
"done";
)JAI", [] {
				const std::string round = "program i+w>\nwalked w+y>\nwrites i+w>\nreads i+w this+w>\n";
				return round + round + round + "=> done";
			}(), "the program's, a function's, a field's and the object's own names");
		});

		test("a_response_and_a_files_data_are_made_on_the_workers", [this]() {
			const fixture_file fixture("parallel_builtins_file_data.txt");
			every_way(fixture.named_in(R"JAI(
array<int> idx = [0, 1, 2, 3, 4, 5, 6, 7];
array<int> statuses = [0, 0, 0, 0, 0, 0, 0, 0];
array<string> heads = ["", "", "", "", "", "", "", ""];
array<string> names = ["", "", "", "", "", "", "", ""];
parallel_for (int i : idx) {
	auto r = spider::response(200 + i, "{\"n\":" + to_string(i) + "}");
	r.header("X-Row", to_string(i));
	r.set_cookie("sid", "c" + to_string(i));
	statuses[i] = r.status + (r.ok() ? 0 : 1000) + r.body.size() - 7;
	heads[i] = r.header("X-Row") + "/" + to_string(r.headers.size()) + "/" + to_string(r.cookies.size());
	auto d = file::data("FIXTURE");
	names[i] = d == null ? "none" : d["filename"] + ":" + to_string(d["is_directory"]) + ":" + to_string(file::data("no-such-file-" + to_string(i)) == null);
}
string archive = "";
try { parallel_for (int i : idx) { auto r = spider::response(200, "{}"); auto parsed = r.json(); } } catch (e) { archive = e; }
to_json(statuses) + " " + heads.join(",") + " " + names[0] + " " + names[7] + " " + archive;
)JAI"), "=> [200,201,202,203,204,205,206,207] 0/1/1,1/1/1,2/1/1,3/1/1,4/1/1,5/1/1,6/1/1,7/1/1 parallel_builtins_file_data.txt:false:true parallel_builtins_file_data.txt:false:true "
			   "C++ method 'json' of 'spider::response' is marked jai::serial and cannot be called in a parallel body",
			   "spider::response with its header and cookie methods (json loads an archive: serial); file::data of a file that is there and one that is not");
		});

		test("the_network_calls_and_the_clock_reads_stay_serial", [this]() {
			every_way(R"JAI(
array<int> idx = [0, 1];
string r = "";
try { parallel_for (int i : idx) { auto got = spider::get("http://localhost:1/"); } } catch (e) { r = e; }
try { parallel_for (int i : idx) { float t = time::engine_elapsed(); } } catch (e) { r += " | " + e; }
r;
)JAI", "=> parallel_for: host function 'spider::get' is marked jai::serial and cannot be called in a parallel body at 4:55 | parallel_for: host function 'time::engine_elapsed' is marked jai::serial and cannot be called in a parallel body at 5:52", "spider::get, time::engine_elapsed");
		});
	}
};

}

using parallel_builtin_tests = jai::foundry::tests::parallel_builtin_tests;
FOUNDRY_REGISTER(parallel_builtin_tests)
