#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <algorithm>
#include <string>

// Every append spelling builds in place (amortized O(1) per append) and stays a value: a copy taken before an append keeps its text,
// a reference sees it, and each spelling reads, charges, raises and stores exactly as the expression it stands for.
namespace jai::foundry::tests {

class string_builder_tests : public suite {
public:
	string_builder_tests() : suite("String Builder") {}

	// the script's result on both backends, each against the expected text
	void both(const std::string& src, const std::string& expected, const std::string& what) {
		for (bool use_vm : {false, true}) {
			auto e = jai::foundry::make_default_engine();
			e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
			jai::stdlib::register_all(e);
			std::string got;
			try { got = e->execute(src).to_string(); } catch (const std::exception& ex) { got = std::string("threw: ") + ex.what(); }
			check_eq(expected, got, std::string(use_vm ? "vm: " : "interp: ") + what);
		}
	}

	void forge_tests() override {
		test("a_copy_taken_before_an_append_keeps_its_text", [this]() {
			both(R"(
				class Holder { string s = "x"; var v = "x"; utf8_string u = "é"; static string st = "x"; }
				string g = "x";
				string out = "";
				string a = "x"; string ka = a; a += "y"; out += ka + a + "|";
				string b = "x"; string kb = b; b = b + "y" + "z"; out += kb + b + "|";
				string c = "x"; string kc = c; c += 'y'; out += kc + c + "|";
				string d = "x"; string kd = d; d = d + "y"; out += kd + d + "|";
				Holder h; string kh = h.s; h.s += "y"; out += kh + h.s + "|";
				var kv = h.v; h.v += "y"; out += kv + h.v + "|";
				utf8_string ku = h.u; h.u += "y"; out += ku + h.u + "|";
				string kst = Holder::st; Holder::st += "y"; out += kst + Holder::st + "|";
				array<string> arr = ["x"]; string ke = arr[0]; arr[0] += "y"; out += ke + arr[0] + "|";
				array<string> arr2 = arr; arr2[0] += "z"; out += arr[0] + arr2[0] + "|";
				array<var> va = ["x"]; var kva = va[0]; va[0] += "y"; out += kva + va[0] + "|";
				map<string, string> m = {"k": "x"}; string km = m["k"]; m["k"] += "y"; out += km + m["k"] + "|";
				string kg = g; g = g + "y" + "z"; out += kg + g + "|";
				out
			)", "xxy|xxyz|xxy|xxy|xxy|xxy|ééy|xxy|xxy|xyxyz|xxy|xxy|xxyz|", "every spelling copies on write, never through a shared node");
		});

		test("functions_build_in_place_through_every_target", [this]() {
			both(R"(
				class Holder { string s; static string st = ""; }
				class Builder {
					string html;
					void bare(string x) { html += x; }
					void self(string x) { this.html += x; }
					void plus(string x) { html = html + x; }
					void chain(string x) { html = html + "<" + x + ">"; }
				}
				void app(string& out, string x) { out += x; }
				void app_plus(string& out, string x) { out = out + x; }
				string g = "";
				string run() {
					string s = ""; var v = ""; utf8_string u = ""; Holder h; Builder b;
					array<string> a = ["", ""]; array<var> av = [""]; map<string, string> m = {"k": "", "0": "", "1": ""};
					for (int i = 0; i < 50; ++i) {
						s += "a"; s += 'b'; s = s + "c"; s = s + to_string(i % 10) + "-" + to_string(i % 3);
						v += "a"; v = v + "b" + to_string(1);
						u += "é"; u += 'x';
						h.s += "a"; h.s += 'b'; Holder::st += "c";
						b.bare("a"); b.self("b"); b.plus("c"); b.chain("d");
						a[i & 1] += "a"; av[0] += "b"; m["k"] += "c"; m[to_string(i % 2)] += 'd';
						app(s, "!"); app_plus(s, "?"); app(h.s, "!"); app(a[0], "!");
						g = g + "a" + to_string(i % 10);
					}
					return to_string(s.size()) + " " + to_string(v.size()) + " " + to_string(u.size()) + "/" + to_string(u.byte_size()) + " " +
					       to_string(h.s.size()) + " " + to_string(Holder::st.size()) + " " + to_string(b.html.size()) + " " +
					       to_string(a[0].size()) + "," + to_string(a[1].size()) + " " + to_string(av[0].size()) + " " +
					       to_string(m["k"].size()) + "," + to_string(m["0"].size()) + " " + to_string(g.size()) + " " +
					       s.substr(0, 12) + " " + b.html.substr(0, 9) + " " + g.substr(0, 6);
				}
				run()
			)", "400 150 100/150 150 50 300 75,25 50 50,25 100 abc0-0!?abc1 abc<d>abc a0a1a2", "every target appends");
		});

		test("references_see_the_appends_of_their_storage", [this]() {
			both(R"(
				string s = "a";
				string& r = s;
				r += "b";
				r = r + "c" + "d";
				r += 'e';
				string t = s;
				r += "f";
				s + "|" + t + "|" + r
			)", "abcdef|abcde|abcdef", "a reference shares the storage, a copy does not");
		});

		test("self_appends_read_the_text_before_the_append", [this]() {
			both(R"(
				string a = "ab"; a += a;
				string b = "ab"; b = b + b;
				string c = "ab"; c = c + c + c;
				string d = "ab"; d = d + "-" + d;
				class H { string s = "xy"; }
				H h; h.s += h.s;
				array<string> e = ["q"]; e[0] += e[0];
				a + " " + b + " " + c + " " + d + " " + h.s + " " + e[0]
			)", "abab abab ababab ab-ab xyxy qq", "the operand is the value before the append");
		});

		test("a_consumed_self_append_is_the_stored_text", [this]() {
			both(R"(
				class Holder { var v = 0; }
				string id(string v) { return v; }
				string init() { string s = "ab"; string r = (s = s + "!"); return r + "/" + s; }
				string ret() { string s = "ab"; return s = s + "!"; }
				string arg() { string s = "ab"; string got = id(s = s + "!"); return got + "/" + s; }
				string chained() { string s = "ab"; string t = "x"; t = s = s + "!"; return t + "/" + s; }
				string cond() { string s = "ab"; if ((s = s + "!") == "ab!") { return "yes/" + s; } return "no/" + s; }
				string elem() { string s = "ab"; array<string> box = [""]; box[0] = (s = s + "!"); return box[0] + "/" + s; }
				string field() { string s = "ab"; Holder h; h.v = (s = s + "!"); return h.v + "/" + s; }
				string compound() { string s = "ab"; string acc = "<"; acc += (s = s + "!"); return acc + "/" + s; }
				string splice() { string s = "ab"; string got = `<${s = s + "!"}>`; return got + "/" + s; }
				string method() { string s = "ab"; int n = (s = s + "!").size(); return to_string(n) + "/" + s; }
				string logical() { string s = "ab"; bool ok = (s = s + "!") == "ab!" && (s = s + "?") == "ab!?"; return to_string(ok) + "/" + s; }
				string out = "";
				for (int r = 0; r < 2; ++r) {
					out += init() + "|" + ret() + "|" + arg() + "|" + chained() + "|" + cond() + "|" + elem() + "|" + field() + "|" + compound() + "|" +
					       splice() + "|" + method() + "|" + logical() + "|";
				}
				out
			)", "ab!/ab!|ab!|ab!/ab!|ab!/ab!|yes/ab!|ab!/ab!|ab!/ab!|<ab!/ab!|<ab!>/ab!|3/ab!|true/ab!?|"
			    "ab!/ab!|ab!|ab!/ab!|ab!/ab!|yes/ab!|ab!/ab!|ab!/ab!|<ab!/ab!|<ab!>/ab!|3/ab!|true/ab!?|", "every consumer takes the value the store left");
		});

		test("a_consumed_self_append_through_every_operand_and_target", [this]() {
			both(R"(
				string g = "g";
				string operands() { string s = "a"; string x = "?"; string a = (s = s + x); string b = (s = s + s); string c = (s = s + g); return a + "," + b + "," + c + "/" + s; }
				string var_slot() { var s = "ab"; var r = (s = s + "!"); return r + "/" + s; }
				string kept() { string s = "ab"; string r = (s = s + "!"); s = s + "?"; r = r + "#"; return r + "/" + s; }
				string looped() { string s = ""; string last = ""; for (int i = 0; i < 3; ++i) { last = (s = s + "x"); } return last + "/" + s; }
				string until() { string s = ""; int n = 0; while ((s = s + "x").size() < 4) { n += 1; } return s + "/" + to_string(n); }
				string through(string& s) { string r = (s = s + "!"); return r; }
				string returned(string& s) { return s = s + "?"; }
				string references() { string ch = "ab"; string r = through(ch); string q = returned(ch); string& alias = ch; string z = (alias = alias + "#"); return r + "," + q + "," + z + "/" + ch; }
				string captured() { string s = "ab"; auto grow = [&]() { string r = (s = s + "!"); return r; }; string r = grow(); return r + "/" + s; }
				string out = "";
				for (int r = 0; r < 2; ++r) { out += operands() + "|" + var_slot() + "|" + kept() + "|" + looped() + "|" + until() + "|" + references() + "|" + captured() + "|"; }
				{ string t = "cd"; string u = (t = t + "!"); out += u + "/" + t + "|"; }
				out
			)", "a?,a?a?,a?a?g/a?a?g|ab!/ab!|ab!#/ab!?|xxx/xxx|xxxx/3|ab!,ab!?,ab!?#/ab!?#|ab!/ab!|"
			    "a?,a?a?,a?a?g/a?a?g|ab!/ab!|ab!#/ab!?|xxx/xxx|xxxx/3|ab!,ab!?,ab!?#/ab!?#|ab!/ab!|cd!/cd!|", "a slot, a var slot, a reference and a capture alike");
		});

		test("a_chain_reads_its_target_first_and_stores_last", [this]() {
			both(R"(
				string g = "g";
				string clobber() { g = "zz"; return "1"; }
				g = g + "a" + clobber() + "b";
				string s = "xy";
				s = s + "a" + to_string(s.size()) + s;
				string order = "";
				string note(string x) { order += x; return x; }
				string t = "t";
				t = t + note("1") + note("2") + note("3");
				g + " " + s + " " + t + " " + order
			)", "ga1b xya2xy t123 123", "an operand that writes or reads the target sees the value before the store");
		});

		test("a_chain_that_raises_leaves_its_target", [this]() {
			both(R"(
				string boom() { throw "boom"; return ""; }
				string s = "keep";
				string caught = "";
				try { s = s + "a" + boom() + "b"; } catch (e) { caught = e; }
				string local_case() {
					string l = "keep";
					try { [[warn_mode]] l = l + "a" + boom(); } catch (e) { return l; }
					return "no";
				}
				s + " " + caught + " " + local_case()
			)", "keep boom keep", "a raise mid-chain stores nothing");
		});

		test("a_chain_onto_a_local_appends_each_operand_where_the_chain_reads_it", [this]() {
			both(R"(
				string G = "g0";
				array<string> DEC = ["0", "1", "2"];
				class Box { string operator[](int i) { G = "g1"; return "b" + to_string(i); } }
				class T { string n; string operator+(T o) { return n + "&" + o.n; } }
				string self_reads() {
					string r = "ab"; r += r + "-" + r;
					string q = "q"; q += "1" + q + "2";
					string a = "a"; a = a + DEC[1] + a + DEC[2];
					return r + " " + q + " " + a;
				}
				string pieces() {
					string s = "";
					for (int i = 0; i < 3; ++i) { s += G + DEC[i] + "m" + DEC[2 - i]; s = s + "|" + DEC[i]; }
					return s;
				}
				string rebinding_read() { Box bx; string s = ""; s += G + bx[3] + G; G = "g0"; return s; }
				string raises() {
					string s = "keep";
					string err = "";
					try { s += "a" + DEC[1] + DEC[7] + "b"; } catch (e) { err = "caught"; }
					try { s = s + "a" + DEC[7]; } catch (e) { err = err + "+caught"; }
					return s + " " + err;
				}
				string kinds() {
					array<var> parts = ["a", "b", 3, "d"];
					string s = "";
					for (int i = 0; i < 4; ++i) {
						try { s += "<" + parts[i] + ">"; } catch (e) { s += "!"; }
						try { s = s + "(" + parts[i]; } catch (e) { s = s + "?"; }
					}
					return s;
				}
				string operators() {
					T a; a.n = "A";
					T b; b.n = "B";
					string s = "s";
					s += a + b;
					return s;
				}
				self_reads() + " " + pieces() + " " + rebinding_read() + " " + raises() + " " + kinds() + " " + operators()
			)", "abab-ab q1q2 a1a2 g00m2|0g01m1|1g02m0|2 g0b3g1 keep caught+caught <a>(a<b>(b!?<d>(d sA&B",
			   "the target before the statement, each operand at its step, a raise storing nothing, user operators untouched");
		});

		test("a_chain_joins_objects_and_refuses_a_scalar_or_a_container_where_the_concatenation_does", [this]() {
			both(R"(
				class P { string to_string() { return "P"; } }
				P p;
				string s = "x";
				s = s + p + "|" + to_string(1) + to_string(2.5) + to_string(null);
				var n = 1;
				n = n + 2 + 3;
				var m = 1;
				string err = "";
				try { [[warn_mode]] m = m + "a" + 2; } catch (e) { err = e; }
				string q = "q";
				var xs = [1, 2];
				string qerr = "";
				try { q = q + "r" + xs; } catch (e) { qerr = e; }
				q = `${q}${xs}`;
				s + " " + to_string(n) + " " + to_string(m) + " " + q + " " + err + " " + qerr
			)", "xP|12.5null 6 1 q[1, 2] cannot apply '+' to 'int' and 'string': stringify it with to_string(x) or `${x}` "
			    "cannot apply '+' to 'string' and 'array': stringify it with to_string(x) or `${x}`",
			   "an object joins its to_string; a number or a container beside a string raises at its step and stores nothing, and a splice takes the container");
		});

		test("an_object_operand_runs_its_to_string_where_the_chain_does", [this]() {
			both(R"(
				string log = "";
				class P { string tag; string to_string() { log += tag; return tag; } }
				string mark(string x) { log += x; return x; }
				P a; a.tag = "A";
				P b; b.tag = "B";
				string s = "s";
				s = s + mark("1") + a + mark("2") + b + mark("3");
				s + " " + log
			)", "s1A2B3 1A2B3", "user code in the chain keeps its order");
		});

		test("a_chain_reads_each_operand_at_its_step", [this]() {
			both(R"(
				string b = "b0";
				class P { string to_string() { b = "b1"; return "P"; } }
				P p;
				string a = "a";
				int n = 7;
				string t = a + "-" + p + b + to_string(n) + to_string('c') + to_string(2.5) + to_string(true);
				string u = `${a}|${p}|${b}|${n}`;
				string w = "x" + a + `${[1]}` + b;
				t + " " + u + " " + w
			)", "a-Pb17c2.5true a|P|b1|7 xa[1]b1", "an operand after an object's to_string reads the value it left");
		});

		test("lambdas_capture_a_builder_by_reference_or_by_value", [this]() {
			both(R"(
				string s = "a";
				auto by_ref = [&]() { s += "r"; s = s + "R"; };
				auto by_val = [s]() { return s; };
				by_ref(); by_ref();
				s += "!";
				by_val() + " " + s
			)", "a arRrR!", "a [&] capture appends to the variable, a [s] capture keeps its copy");
		});

		test("serialization_reads_a_string_mid_build", [this]() {
			both(R"(
				class Doc { string body; }
				Doc d;
				string snaps = "";
				for (int i = 0; i < 3; ++i) {
					d.body += "x";
					d.body = d.body + to_string(i);
					Doc back = from_json(to_json(d));
					snaps += back.body + ";";
				}
				snaps + " " + to_json(d)
			)", "x0;x0x1;x0x1x2; {\"$type\":\"Doc\",\"$val\":{\"body\":\"x0x1x2\"}}", "a saved builder holds its text so far");
		});

		test("map_keys_stay_put_when_their_source_grows", [this]() {
			both(R"(
				map<string, int> m = {};
				string k = "a";
				m[k] = 1;
				k += "b";
				k = k + "c";
				m[k] = 2;
				string keys = "";
				for (auto kv : m) { keys += kv.first + "=" + to_string(kv.second) + ","; }
				keys
			)", "a=1,abc=2,", "a key is its own copy");
		});

		test("map_entries_append_through_their_bindings", [this]() {
			both(R"(
				map<string, string> m = {"a": "", "b": "x"};
				string keep = m["b"];
				for (int i = 0; i < 3; ++i) {
					for (auto& [k, v] : m) { v += k; v = v + "-" + to_string(i); }
					for (auto& kv : m) { kv.second += "."; }
				}
				var vm = {"q": ""};
				for (auto& [k, v] : vm) { v += "1"; v = v + "2"; }
				m["a"] + " " + m["b"] + " " + keep + " " + vm["q"]
			)", "a-0.a-1.a-2. xb-0.b-1.b-2. x 12", "a reference to an entry writes the entry, a copy keeps its text");
		});

		test("parallel_bodies_append_to_their_own_elements", [this]() {
			both(R"(
				array<string> words = ["a", "b", "c", "d"];
				array<string> keep = words;
				parallel_for (auto& w : words) { w += "!"; w = w + "?"; }
				string out = "";
				for (auto w : words) { out += w; }
				for (auto w : keep) { out += w; }
				out
			)", "a!?b!?c!?d!?abcd", "an element appends in place; the copy keeps its text");
		});

		test("hot_reload_keeps_a_live_builder", [this]() {
			for (bool use_vm : {false, true}) {
				auto e = jai::foundry::make_default_engine();
				e->set_backend(use_vm ? jai::backend_type::vm : jai::backend_type::interpreter);
				jai::stdlib::register_all(e);
				e->execute("class Page { string html; void add(string x) { html += x; } }\nPage p;\nstring g = \"\";\nvoid emit(string x) { g = g + x; }\nfor (int i = 0; i < 3; ++i) { p.add(\"a\"); emit(\"a\"); }");
				e->execute("class Page { string html; string title = \"t\"; void add(string x) { html = html + \"<\" + x + \">\"; } }\nvoid emit(string x) { g = g + \"[\" + x + \"]\"; }");
				auto r = e->execute("for (int i = 0; i < 2; ++i) { p.add(\"b\"); emit(\"b\"); }\np.html + \" \" + p.title + \" \" + g");
				check_eq(std::string("aaa<b><b> t aaa[b][b]"), r.to_string(), std::string(use_vm ? "vm" : "interp") + ": a reload keeps the text built so far");
			}
		});

		// Every spelling of a growing text meets the cap with its text on every backend. The interpreter holds a chain's intermediate (and a
		// utf8_string target's copy) beside the target where the vm appends in place, so the backends stop within a factor of two of each other (and the boxes' share)
		test("the_memory_cap_trips_where_the_concatenation_charges", [this]() {
			const std::string spellings[] = {
				"s += \"xxxxxxxx\";", "s += 'x';", "s = s + \"xxxxxxxx\";", "s = s + \"x\" + to_string(7) + \"y\";", "h.s += \"xxxxxxxx\";",
				"h.s += 'x';", "a[0] += \"xxxxxxxx\";", "m[\"k\"] += \"xxxxxxxx\";", "g = g + \"xx\" + \"yy\";", "Holder::st += \"xxxxxxxx\";",
				"s += w + t[0] + \"yy\";", "s += \"x\" + w;", "s = s + t[0] + w;", "s = s + t[1] + \"y\" + t[0];",
				"u += w + \"x\" + \"yy\";",
			};
			for (const auto& step : spellings) {
				std::string texts[3];
				int64_t counts[3] = {};
				for (int b = 0; b < 3; ++b) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(b ? jai::backend_type::vm : jai::backend_type::interpreter);
					if (b == 2) { e->vm_reference_mode(true); }
					jai::stdlib::register_all(e);
					e->execution_budget(0);
					e->memory_cap(256 * 1024);
					auto r = e->execute("class Holder { string s; static string st = \"\"; }\nstring g = \"\";\nstring last = \"\";\n"
					                    "int run() { string s = \"\"; Holder h; array<string> a = [\"\"]; map<string, string> m = {\"k\": \"\"}; int n = 0;\n"
					                    "string w = \"wwww\"; array<string> t = [\"tttttt\", \"u\"]; utf8_string u = \"\";\n"
					                    "try { while (true) { " + step + " ++n; } } catch (err) { last = err + \"@\" + to_string(s.size()); }\nreturn n; }\nint n = run();\nto_string(n) + \"|\" + last");
					texts[b] = r.to_string();
					counts[b] = std::stoll(texts[b].substr(0, texts[b].find('|')));
					check_true(texts[b].find("|Script memory cap exceeded (262144 bytes) - raise engine::memory_cap or break up the work@") != std::string::npos,
						"the cap's text: " + step + " -> " + texts[b]);
				}
				const int64_t least = std::min({ counts[0], counts[1], counts[2] }), most = std::max({ counts[0], counts[1], counts[2] });
				check_true(least > 0 && most <= 2 * least + least / 32 + 2, "the backends stop within a factor of two: " + step + " -> " + texts[0] + " / " + texts[1] + " / " + texts[2]);
			}
		});

		test("a_chain_whose_head_another_holder_shares_meets_the_cap", [this]() {
			// `head + a + b` pushed in a loop, whoever else holds the head's text (the constant table, a local that lives on, a global): every
			// backend meets the cap with its text, within a factor of two of the others (the interpreter holds each chain's intermediate)
			const std::string head = "piece ", tail = " with a tail past the small buffer", mark = "!";
			const size_t cap = 300000;
			struct shape { const char* what; std::string setup; std::string body; };
			const std::string two = "to_string(i) + \"" + tail + "\"", three = two + " + \"" + mark + "\"";
			const shape shapes[] = {
				{ "a literal head, two steps", "", "string s = \"" + head + "\" + " + two + "; kept.push(s);" },
				{ "a literal head, two steps, as an argument", "", "kept.push(\"" + head + "\" + " + two + ");" },
				{ "a literal head, three steps", "", "string s = \"" + head + "\" + " + three + "; kept.push(s);" },
				{ "a local head that lives on, two steps", "string head = \"" + head + "\";", "string digits = to_string(i); string s = head + digits + \"" + tail + "\"; kept.push(s);" },
				{ "a local head that lives on, three steps", "string head = \"" + head + "\";", "string digits = to_string(i); string s = head + digits + \"" + tail + "\" + \"" + mark + "\"; kept.push(s);" },
				{ "a global head, two steps", "", "string digits = to_string(i); string s = HEAD + digits + \"" + tail + "\"; kept.push(s);" },
			};
			const std::string cap_text = "Script memory cap exceeded (" + std::to_string(cap) + " bytes) - raise engine::memory_cap or break up the work ";
			for (const shape& one : shapes) {
				int64_t made[3] = {};
				for (int b = 0; b < 3; ++b) {
					auto e = jai::foundry::make_default_engine();
					e->set_backend(b == 0 ? jai::backend_type::interpreter : jai::backend_type::vm);
					if (b == 2) { e->vm_reference_mode(true); }
					jai::stdlib::register_all(e);
					e->execution_budget(0);
					e->execute("array<string> kept = [];\nint made = 0;\nstring HEAD = \"" + head + "\";\n"
					           "function fill() -> string { " + one.setup + " try { for (int i = 0; i < 100000; ++i) { " + one.body +
					           " made = i + 1; } return \"full\"; } catch (e) { return \"\" + e; } }\n0;");
					e->memory_cap(cap);
					std::string out = e->execute("fill();").to_string();
					e->memory_cap(0);
					made[b] = e->execute("made;").as_int();
					check_eq(cap_text, out + " ", std::string(b == 0 ? "interpreter: " : b == 1 ? "vm: " : "vm-reference: ") + one.what);
				}
				const int64_t least = std::min({ made[0], made[1], made[2] }), most = std::max({ made[0], made[1], made[2] });
				check_true(least > 0 && most <= 2 * least + least / 32 + 2, std::string("the backends stop within a factor of two: ") + one.what + " -> " +
					std::to_string(made[0]) + " / " + std::to_string(made[1]) + " / " + std::to_string(made[2]));
			}
		});

		test("a_char_joins_as_text_behind_text_and_adds_ahead_of_it", [this]() {
			both(R"(
				class Holder { public: string s = "s"; }
				array<string> a = ["a"]; map<string, string> m = {"k": "m"};
				string turn(string t) { a[0] = t; m["k"] = t; return "!"; }
				string run() {
					char c = 'c'; char d = 'd'; string w = "w"; string s = "s"; var v = "v"; Holder h; string out = "";
					s = s + c + d; s = s + w + c; s = s + c + w + '-'; s += c + w; s += w + c + d; s = s + d; out += s + "|";
					v = v + c + d; v += w + c; v = v + c; out += v + "|";
					h.s = h.s + c + d; h.s = h.s + w + c; out += h.s + "|";
					a[0] = a[0] + c + d; a[0] = a[0] + turn("x") + c; out += a[0] + "|";
					m["k"] = m["k"] + c + w; m["k"] = m["k"] + turn("y") + c; out += m["k"] + "|";
					string before = s; s = s + c + d; out += `${before.size()} ${s.size()}|`;
					string kept = a[0]; a[0] = a[0] + turn("z") + w; out += kept + a[0];
					return out;
				}
				run()
			)", "scdwccw-cwwcdd|vcdwcc|scdwc|acd!c|xcw!c|14 16|yy!w", "a char beside text is its letter, and an element is read ahead of what stands behind it");
		});

		test("no_spelling_holds_a_second_copy_of_the_text", [this]() {
			// a megabyte of text under a cap of one and a half: a step that copied its target would pass it
			const std::pair<const char*, const char*> targets[] = {
				{"string s = \"\";", "s"}, {"auto s = \"\";", "s"}, {"var s = \"\";", "s"}, {"string kept = \"\"; string& s = kept;", "s"}, {"g = \"\";", "g"},
				{"Holder h;", "h.s"}, {"array<string> a = [\"\"];", "a[0]"}, {"map<string, string> m = {\"k\": \"\"};", "m[\"k\"]"},
			};
			for (const auto& [declared, target] : targets) {
				for (const char* chain : {" + w", " + 'c'", " + w + w", " + one()", " + w + one()", " + one() + w", " + d[0] + w + d[1]", " + one() + d[0] + one()", " + `${w}${one()}`", " + w + 'c'", " + 'c' + 'd'", " + 'c' + one()"}) {
					const std::string t = target, append = t + " = " + t + chain + ";";
					const std::string_view declares = declared;
					if (std::string_view(chain) == " + 'c' + 'd'" && (declares.starts_with("var ") || declares.find("string& ") != std::string_view::npos)) { continue; }   // not known to be text at load
					auto e = jai::foundry::make_default_engine();
					e->set_backend(jai::backend_type::vm);
					jai::stdlib::register_all(e);
					e->memory_cap(size_t(3) << 19);
					std::string got;
					try {
						got = e->execute("string g = \"\"; class Holder { public: string s = \"\"; } string one() { return \"1\"; }\n"
							"bool run() { string big = \"0123456789abcdef\"; string w = \"w\"; array<string> d = [\"2\", \"3\"]; for (int i = 0; i < 8; ++i) { big += big; } " + std::string(declared) +
							" for (int i = 0; i < 256; ++i) { " + t + " += big; } int had = " + t + ".size(); for (int i = 0; i < 5; ++i) { " + append + " } return had == 1048576 && " + t + ".size() > had; } run()").to_string();
					} catch (const std::exception& ex) { got = ex.what(); }
					check_eq(std::string("true"), got, std::string(declared) + " " + append);
				}
			}
		});

		test("a_long_build_is_linear", [this]() {
			// 200k appends of every in-place spelling on the vm: a copy per append would move tens of GB and run for minutes (the
			// interpreter, the oracle, copies the `s = s + x` spellings)
			auto e = jai::foundry::make_default_engine();
			e->set_backend(jai::backend_type::vm);
			jai::stdlib::register_all(e);
			auto r = e->execute(R"(
				class Holder { string s; }
				int run() {
					string s = ""; Holder h; array<string> a = [""]; map<string, string> m = {"k": ""};
					array<string> d = ["0", "1"]; string w = "w"; string t = "";
					for (int i = 0; i < 200000; ++i) { s += "x"; s = s + "y"; s = s + "z" + to_string(i % 10); h.s += 'q'; a[0] += "w"; m["k"] += "v"; t += w + d[i & 1] + "m"; t = t + d[0] + w; }
					return s.size() + h.s.size() + a[0].size() + m["k"].size() + t.size();
				}
				run()
			)");
			check_eq(static_cast<script_int>(2400000), r.as<script_int>(), "every spelling stays linear");
		});
	}
};

}

using string_builder_tests = jai::foundry::tests::string_builder_tests;
FOUNDRY_REGISTER(string_builder_tests)
