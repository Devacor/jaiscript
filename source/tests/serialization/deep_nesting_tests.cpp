// Values nest as deep as memory allows: parsing, from_json/from_binary, to_json/to_binary, deep copy, == and <=> walk them
// on work lists, so a host thread's ordinary stack (1 MB here, as a host's main thread) never bounds the depth

#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/serialization/archive.hpp>
#include <jaiscript/serialization/json_archive.hpp>
#include <jaiscript/serialization/binary_archive.hpp>
#include <jaiscript/serialization/convenience.hpp>
#include <jaiscript/core/dynamic_binder.hpp>

#include <exception>
#include <stdexcept>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "foundry/small_stack.hpp"

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

namespace deep_detail {
	constexpr int k_depth = 100000;
	// a class chain this long overflows k_small_stack under any walk spending 64 bytes of native stack a link (a host record's load spends more)
	constexpr int k_class_chain_depth = 20000;
	static_assert(static_cast<size_t>(k_class_chain_depth) * 64 > k_small_stack);

	// a host record's native frames differ by build (Release, Debug, ASan): no build fills the roomy stack before the 1024-record
	// backstop, and the tight one is the stack margin (256 KB on Windows) and one allocation unit, which no chain of records fits
	constexpr size_t k_roomy_stack = size_t(512) << 20;
	constexpr size_t k_tight_stack = 320 * 1024;

	std::string nested_arrays(int depth, const std::string& leaf = "") { return std::string(depth, '[') + leaf + std::string(depth, ']'); }
	std::string nested_maps(int depth, const std::string& leaf = "1") {
		std::string result;
		result.reserve(static_cast<size_t>(depth) * 6 + leaf.size());
		for (int i = 0; i < depth; ++i) { result += "{\"a\":"; }
		result += leaf;
		result.append(static_cast<size_t>(depth), '}');
		return result;
	}
	std::string nested_links(int depth, int last) {
		std::string result;
		for (int i = 0; i < depth; ++i) { result += "{\"$type\":\"Link\",\"$val\":{\"n\":" + std::to_string(i == depth - 1 ? last : i) + ",\"next\":"; }
		result += "null";
		result.append(static_cast<size_t>(depth) * 2, '}');
		return result;
	}

	// A copyable host type whose copy constructor reports its id: the order of the reports is the order a copy visits
	struct copy_hook {
		engine* eng = nullptr;
		script_int id = 0;
		copy_hook() = default;
		explicit copy_hook(engine* a_engine) : eng(a_engine) {}
		copy_hook(const copy_hook& a_other) : eng(a_other.eng), id(a_other.id) { detail::engine_access::get_output_stream(*eng) << id << " "; }
		copy_hook& operator=(const copy_hook&) = default;
	};

	// Ids in the order a copy of the copy test's nest reaches them: each level's first hook, the level below, then its last
	// hook (and, for a script class over the host type, its own C++ object after its fields)
	std::string expected_copy_order(int depth, bool own_object) {
		std::string result;
		for (int i = 0; i <= depth; ++i) { result += std::to_string(i) + " "; }
		for (int i = depth; i >= 0; --i) {
			if (i < depth || own_object) { result += std::to_string(1000 + i) + " "; }
			if (own_object) { result += std::to_string(2000 + i) + " "; }
		}
		return result;
	}

	// A chain of host records: their own serialize recurses through host code, so the archive's guard bounds it
	struct host_link {
		int n = 0;
		std::shared_ptr<host_link> next;
		template<typename Archive>
		void serialize(Archive& ar) {
			ar("n", n);
			ar("next", next);
		}
	};

	std::string host_chain_json(int depth) {
		std::string result = "{\"value0\":";
		for (int i = 0; i < depth; ++i) { result += "{\"$id\":" + std::to_string(i + 1) + ",\"$val\":{\"n\":" + std::to_string(i) + ",\"next\":"; }
		result += "null";
		for (int i = 0; i < depth; ++i) { result += "}}"; }
		result += "}";
		return result;
	}

	// The binary wire form of the same chain, built without the writer (which recurses once per level itself)
	std::vector<uint8_t> host_chain_binary(size_t depth) {
		std::vector<uint8_t> out;
		auto u8 = [&out](uint8_t v) { out.push_back(v); };
		auto u32 = [&out](uint32_t v) { for (int i = 0; i < 4; ++i) { out.push_back(static_cast<uint8_t>(v >> (8 * i))); } };
		auto str = [&](const std::string& s) { u32(static_cast<uint32_t>(s.size())); out.insert(out.end(), s.begin(), s.end()); };
		const uint32_t link_overhead = 39;     // 01, "", version, count, "n", "next", two sizes, the int, 02
		const uint32_t record_overhead = 41;   // 01, "", version, count, "$id", "$val", two sizes, the id, 02
		std::vector<uint32_t> next_size(depth), value_size(depth);
		uint32_t below = 1;   // the deepest next: the null marker
		for (size_t level = depth; level-- > 0;) {
			next_size[level] = below;
			value_size[level] = link_overhead + below;
			below = record_overhead + value_size[level];
		}
		u8(0x01); str(""); u32(1); u32(1); str("value0"); u32(below);
		for (size_t level = 0; level < depth; ++level) {
			u8(0x01); str(""); u32(0); u32(2); str("$id"); str("$val"); u32(4); u32(value_size[level]);
			u32(static_cast<uint32_t>(level + 1));
			u8(0x01); str(""); u32(0); u32(2); str("n"); str("next"); u32(4); u32(next_size[level]);
			u32(static_cast<uint32_t>(level));
		}
		u8(0x00);
		for (size_t level = 0; level < depth; ++level) { u8(0x02); u8(0x02); }
		u8(0x02);
		return out;
	}

	size_t host_chain_length(std::shared_ptr<host_link> head) {
		size_t result = 0;
		while (head) { ++result; head = std::move(head->next); }
		return result;
	}
}

class deep_nesting_tests : public suite {
public:
	deep_nesting_tests() : suite("Deep Nesting") {}

	void forge_tests() override {
		using namespace deep_detail;

		test("deep_arrays_and_maps_round_trip_through_every_archive", [this]() {
			on_small_stack([this]() {
				for (const std::string& text : {nested_arrays(k_depth), nested_maps(k_depth)}) {
					auto eng = make_engine();
					stdlib::register_all(*eng);
					eng->execution_budget(0);
					eng->add_global("text", eng->make_value(text));
					const std::string result = eng->execute(R"(
						var v = from_json(text);
						string out = to_string(to_json(v) == text);
						out += " " + to_string(to_json(from_binary(to_binary(v))) == text);
						out += " " + to_string(to_json(from_binary(base64_decode(base64_encode(to_binary(v))))) == text);
						var copy = v;
						out += " " + to_string(to_json(copy) == text);
						v = null;
						copy = null;
						out;
					)").as<std::string>();
					check_eq(std::string("true true true true"), result, text.substr(0, 12));
				}
			});
		});

		test("deep_script_class_chains_round_trip_and_copy", [this]() {
			on_small_stack([this]() {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				eng->execution_budget(0);
				eng->add_global("depth", eng->make_value(static_cast<script_int>(k_class_chain_depth)));
				const std::string result = eng->execute(R"(
					class Link { int n = 0; var next = null; }
					function length_of(var p) -> int { int count = 0; while (p != null) { count += 1; p = p.next; } return count; }
					var head = new Link();
					var at = head;
					for (int i = 1; i < depth; i++) { var link = new Link(); link.n = i; at.next = link; at = link; }
					at = null;
					string out = to_string(length_of(from_json(to_json(head))));
					out += " " + to_string(length_of(from_binary(to_binary(head))));
					string nested = "";
					for (int i = 0; i < depth; i++) { nested += "{\"$type\":\"Link\",\"$val\":{\"next\":"; }
					nested += "null";
					for (int i = 0; i < depth; i++) { nested += "}}"; }
					var values = from_json(nested);
					var copied = values;
					out += " " + to_string(to_json(copied) == to_json(values));   // a walk by value would copy the rest of the chain per step
					head = null;
					values = null;
					copied = null;
					out;
				)").as<std::string>();
				const std::string d = std::to_string(k_class_chain_depth);
				check_eq(d + " " + d + " true", result);
			});
		});

		test("a_chain_of_coroutines_is_let_go_on_a_small_stack", [this]() {
			on_small_stack([this]() {
				for (const char* holds : { "auto p = prev; yield 1;", "for (int v : hold(prev)) { yield v; }", "array<var> kept = [prev, 1]; yield 1;", "function f = [prev]() { return prev; }; yield 1;" }) {
					auto eng = make_engine();
					stdlib::register_all(*eng);
					eng->execution_budget(0);
					eng->add_global("depth", eng->make_value(static_cast<script_int>(k_class_chain_depth)));
					const std::string ended = eng->execute(std::string(R"(
						int ended = 0;
						class Part { ~Part() { ++ended; } }
						coroutine int hold(var prev) { auto p = prev; yield 1; }
						coroutine int link(var prev) { Part part; )") + holds + R"( }
						var last;
						for (int i = 0; i < depth; ++i) { auto c = link(last); if (i % 4 > 0) { c.next(); } last = c; }
						last = null;
						to_string(ended);
					)").as<std::string>();
					check_eq(std::to_string(k_class_chain_depth / 4 * 3), ended, holds);
				}
			});
		});

		// a body lets go of the next link itself: past what the native stack holds, each link's body runs after the one that let it go
		test("a_destructor_that_lets_go_of_the_next_link_loses_none_on_a_small_stack", [this]() {
			const auto all_die = [this](const std::string& program) {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				eng->execution_budget(0);
				eng->add_global("depth", eng->make_value(static_cast<script_int>(k_class_chain_depth)));
				const std::string count = eng->execute("int made = 0; int dead = 0;\n" + program + "\n`${made} ${dead}`").as<std::string>();
				const std::string made = count.substr(0, count.find(' '));
				check_true(std::stoi(made) > 1, count);
				check_eq(made + " " + made, count, program);
			};
			for (const size_t stack : { k_small_stack, k_small_stack / 2 }) {
				on_small_stack([&]() {
					const std::string chain = "void run() { shared_ptr<N> head; for (int i = 0; i < depth; ++i) { auto n = make_shared<N>(); n.next = head; head = n; ++made; } head = null; } run();";
					all_die("class N { shared_ptr<N> next; ~N() { ++dead; next = null; } } " + chain);
					all_die("class N { shared_ptr<N> next; ~N() { auto own = next; next = null; own = null; ++dead; } } " + chain);
					all_die("class Holder { var held; } class N { var next; ~N() { ++dead; next = null; } } void run() { var head; for (int i = 0; i < depth; ++i) { N n; Holder h; h.held = head; n.next = h; head = make_shared<N>(n); made += 2; } head = null; } run();");
					all_die("class N { array<var> next; ~N() { ++dead; next.clear(); } } void run() { var head; for (int i = 0; i < depth; ++i) { auto n = make_shared<N>(); n.next.push(head); head = n; ++made; } head = null; } run();");
					all_die("class N { var next; ~N() { ++dead; next = null; } } coroutine int hold(var x) { yield 1; } void run() { var head; for (int i = 0; i < depth; ++i) { auto n = make_shared<N>(); n.next = hold(head); head = n; ++made; } head = null; } run();");
					// no chain: the objects of a recursion that ends at the stack's margin
					all_die("class D { int k; D() { ++made; } ~D() { ++dead; } } void deep(int n) { D d; array<int> a = [2, 1]; a.sort([&](int x, int y) { deep(n + 1); return x < y; }); d.k = n; } try { deep(0); } catch (e) {}");
				}, stack);
			}
		});

		// a worker's deaths go to a machine of its own once its native stack is low, in a serial loop's order; the first element's worker is this thread
		test("a_parallel_body_lets_long_chains_go_on_a_small_stack", [this]() {
			on_small_stack([this]() {
				const auto printed = [this](const std::string& loop) {
					auto eng = make_engine();
					stdlib::register_all(*eng);
					eng->execution_budget(0);
					eng->parallel_thread_count(4);
					const auto out = std::make_shared<std::ostringstream>();
					eng->set_output_stream(out);
					eng->add_global("depth", eng->make_value(static_cast<script_int>(k_class_chain_depth)));
					eng->execute(R"(
						class Part { int n; Part(int i) { n = i; } ~Part() { print(n); } }
						class Link { Part part; shared_ptr<Link> next; Link(int i) : part(Part(i)) {} ~Link() { print(`~${part.n}`); } }
						array<int> done = [0, 0, 0, 0];
						)" + loop + R"( (int& e : done) {
							auto head = make_shared<Link>(0);
							for (int i = 1; i < depth; ++i) { auto link = make_shared<Link>(i); link.next = head; head = link; }
							head = null;
							print("done");
							e = 1;
						}
					)");
					return out->str();
				};
				const std::string serial = printed("for");
				check_true(serial.starts_with("~19999\n~19998\n") && serial.ends_with("19998\n19999\ndone\n"), serial.substr(0, 40));
				check_true(serial == printed("parallel_for"), "the same deaths in the same order");
			});
		});

		// a chain through a var field a derived level adds over a base of scalars and a string, and through a field a reload retypes from an
		// int to var, let go on the small stack: the dying instances release their fields through the release machine, off the native stack
		test("deep_chains_through_a_derived_field_and_a_reloaded_field_release_on_a_small_stack", [this]() {
			on_small_stack([this]() {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				eng->execution_budget(0);
				eng->add_global("depth", eng->make_value(static_cast<script_int>(k_class_chain_depth)));
				eng->execute(R"(
					class Base { int n = 0; string s = ""; }
					class Link : Base { var next = null; }
					var head = null;
					for (int i = 0; i < depth; i++) { var link = new Link(); link.n = i; link.next = head; head = link; }
					head = null;
					class Chain { int v = 0; int next = 0; }
					var kept = new Chain();
				)");
				eng->execute("class Chain { int v = 0; var next = null; }");
				check_eq(std::string("7"), eng->execute(R"(
					var top = null;
					for (int i = 0; i < depth; i++) { var c = new Chain(); c.v = i; c.next = top; top = c; }
					top = null;
					kept.v = 7;
					to_string(kept.v);
				)").as<std::string>());
			});
		});

		// a reload that retypes a var field back to int while its instances hold long chains through it (linked both ways, so either registry
		// order meets an instance not yet migrated): migration resets each field, the chains die inside the reload, every destructor runs
		test("a_reload_that_retypes_a_chained_var_field_to_int_releases_the_chain_on_a_small_stack", [this]() {
			on_small_stack([this]() {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				eng->execution_budget(0);
				eng->add_global("depth", eng->make_value(static_cast<script_int>(k_class_chain_depth)));
				eng->execute(R"(
					int DIED = 0;
					class Back { int v = 0; var next = null; ~Back() { DIED += 1; } }
					array<var> nodes = [];
					for (int i = 0; i < depth; i++) { var b = new Back(); b.v = i; nodes.push(b); }
					for (int i = 0; i + 1 < depth; i++) { nodes[i].next = nodes[i + 1]; }
					var forward = nodes[0];
					nodes = [];
					for (int i = 0; i < depth; i++) { var b = new Back(); b.v = i; nodes.push(b); }
					for (int i = 1; i < depth; i++) { nodes[i].next = nodes[i - 1]; }
					var backward = nodes[depth - 1];
					nodes = [];
				)");
				eng->execute("class Back { int v = 0; int next = 0; ~Back() { DIED += 1; } }");
				const std::string d = std::to_string(2 * (k_class_chain_depth - 1));
				check_eq(d, eng->execute("to_string(DIED);").as<std::string>());
				check_eq(std::string("0 0"), eng->execute("to_string(forward.next) + \" \" + to_string(backward.next);").as<std::string>());
			});
		});

		test("deep_values_compare_and_order", [this]() {
			on_small_stack([this]() {
				struct nest { std::string same; std::string other; bool ordered; };
				const nest nests[] = {
					{nested_arrays(k_depth, "1"), nested_arrays(k_depth, "2"), true},
					{nested_maps(k_depth, "1"), nested_maps(k_depth, "2"), true},
					{nested_links(k_depth, 1), nested_links(k_depth, 2), false},
				};
				for (const nest& n : nests) {
					auto eng = make_engine();
					stdlib::register_all(*eng);
					eng->execution_budget(0);
					eng->add_global("same", eng->make_value(n.same));
					eng->add_global("other", eng->make_value(n.other));
					eng->add_global("ordered", eng->make_value(n.ordered));
					const std::string result = eng->execute(R"(
						class Link { int n = 0; var next = null; }
						var a = from_json(same);
						var b = from_json(same);
						var c = from_json(other);
						string out = to_string(a == b) + " " + to_string(a != c) + " " + to_string(a == c);
						if (ordered) { out += " " + to_string(a <=> b) + " " + to_string(a <=> c) + " " + to_string(a < c) + " " + to_string(c >= a); }
						a = null;
						b = null;
						c = null;
						out;
					)").as<std::string>();
					check_eq(std::string(n.ordered ? "true true false 0 -1 true true" : "true true false"), result, n.same.substr(0, 12));
				}
			});
		});

		test("deep_members_keep_their_operators", [this]() {
			// past the native depth each member pair still runs the full ==/<=>: a class's operators, and a throw that leaves
			auto eng = make_engine();
			stdlib::register_all(*eng);
			const std::string result = eng->execute(R"(
				class V { int a = 0; V() {} V(int x) { a = x; } bool operator==(V o) { return a == o.a; } int operator<=>(V o) { if (a < 0) { throw "bad"; } return a - o.a; } }
				function nest(var leaf, int n, bool maps) { var x = leaf; for (int i = 0; i < n; i++) { if (maps) { x = {"a": x, "b": i}; } else { x = [x, i]; } } return x; }
				string out = "";
				for (bool maps : [false, true]) {
					var a = nest(V(1), 100, maps); var b = nest(V(1), 100, maps); var c = nest(V(2), 100, maps);
					out += to_string(a == b) + " " + to_string(a == c) + " " + to_string(a <=> c) + " " + to_string(c > a);
					try { var r = nest(V(-1), 100, maps) < c; out += " ordered|"; } catch (e) { out += " " + e + "|"; }
				}
				out;
			)").as<std::string>();
			check_eq(std::string("true false -1 true bad|true false -1 true bad|"), result);
		});

		test("a_copy_runs_copy_hooks_in_order_at_any_depth", [this]() {
			// a copy visits a value as C++ copies it: members in declaration order, a member's own members before the next
			// member, a script class's C++ object after its fields, past the depth where the copy leaves the native stack too
			const int depth = 3 * static_cast<int>(detail::k_inline_copy_depth) / 2;
			struct shape { const char* build; bool own_object; };
			const shape shapes[] = {
				{"var cur = [hook(depth)]; for (int i = depth - 1; i >= 0; i--) { cur = [hook(i), cur, hook(1000 + i)]; }", false},
				{"var cur = {\"a\": hook(depth)}; for (int i = depth - 1; i >= 0; i--) { cur = {\"a\": hook(i), \"b\": cur, \"c\": hook(1000 + i)}; }", false},
				{"var cur = node(depth, null); for (int i = depth - 1; i >= 0; i--) { cur = node(i, cur); }", true},
			};
			for (const shape& s : shapes) {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				dynamic_binder<copy_hook>(*eng, "Hook").property("id", &copy_hook::id).build();
				auto out = std::make_shared<std::ostringstream>();
				eng->set_output_stream(out);
				eng->add_global("depth", eng->make_value(static_cast<script_int>(depth)));
				eng->execute(R"(
					class Node : Hook { var before = null; var next = null; var after = null; }
					function hook(int id) { var h = Hook(); h.id = id; return h; }
					function node(int i, var next) { var n = Node(); n.id = 2000 + i; n.before = hook(i); n.next = next; n.after = hook(1000 + i); return n; }
				)");
				eng->execute(s.build);
				out->str("");
				eng->execute("var copy = cur;");
				check_eq(expected_copy_order(depth, s.own_object), out->str(), s.build);
			}
		});

		test("a_deep_host_record_chain_meets_the_record_guard_on_load", [this]() {
			// a host type's own load recurses natively once per record: an ordinary chain loads, and a deep one meets the
			// 1024-record backstop on a roomy stack and the stack margin on a tight one, whatever the build's frame size
			auto load = [](engine& eng, int depth, bool binary) {
				std::string error;
				size_t length = 0;
				try {
					length = binary ? host_chain_length(jai::from_binary<std::shared_ptr<host_link>>(eng, host_chain_binary(static_cast<size_t>(depth))))
					                : host_chain_length(jai::from_json<std::shared_ptr<host_link>>(eng, host_chain_json(depth)));
				} catch (const serialization_error& e) {
					error = e.what();
				}
				return error.empty() ? std::to_string(length) : error;
			};
			auto eng = make_engine();
			for (bool binary : {false, true}) {
				const std::string format = binary ? "binary" : "json";
				on_small_stack([&]() { check_eq(std::string("200"), load(*eng, 200, binary), format); }, k_roomy_stack);
				on_small_stack([&]() {
					check_eq(std::string("Maximum record nesting depth (1024) exceeded"), load(*eng, 1500, binary), format);
				}, k_roomy_stack);
#if defined(_WIN32)
				on_small_stack([&]() {
					check_eq(std::string("Record nesting depth exceeds the host thread's stack"), load(*eng, 1000, binary), format);
				}, k_tight_stack);
#endif
			}
		});

		test("a_deep_host_record_chain_meets_the_record_guard_on_save", [this]() {
			auto chain = [](int depth) {
				std::shared_ptr<host_link> head;
				for (int i = depth; i-- > 0;) {
					auto link = std::make_shared<host_link>();
					link->n = i;
					link->next = std::move(head);
					head = std::move(link);
				}
				return head;
			};
			auto save = [](engine& eng, const std::shared_ptr<host_link>& head, bool binary) {
				try {
					if (binary) { jai::to_binary(eng, head); } else { jai::to_json(eng, head); }
				} catch (const serialization_error& e) {
					return std::string(e.what());
				}
				return std::string("saved");
			};
			auto eng = make_engine();
			for (bool binary : {false, true}) {
				const std::string format = binary ? "binary" : "json";
				auto ordinary = chain(200);
				on_small_stack([&]() { check_eq(std::string("saved"), save(*eng, ordinary, binary), format); }, k_roomy_stack);
				host_chain_length(std::move(ordinary));
				auto deep = chain(1500);
				on_small_stack([&]() {
					check_eq(std::string("Maximum record nesting depth (1024) exceeded"), save(*eng, deep, binary), format);
				}, k_roomy_stack);
#if defined(_WIN32)
				on_small_stack([&]() {
					check_eq(std::string("Record nesting depth exceeds the host thread's stack"), save(*eng, deep, binary), format);
				}, k_tight_stack);
#endif
				host_chain_length(std::move(deep));
			}
		});

		// Source nests as deep as the walks over it (the parser, the checker, the compiler, the evaluation) can go on the host
		// thread's stack: each shape loads and runs, or fails with the one nesting error, at every depth, never 0xC00000FD
		test("source_nesting_meets_the_nesting_error_on_a_host_stack", [this]() {
			using shape = std::string (*)(int);
			static const std::pair<const char*, shape> k_shapes[] = {
				{"arrays", [](int n) { return "var x = " + std::string(n, '[') + std::string(n, ']') + "; 1;"; }},
				{"auto_arrays", [](int n) { return "auto x = " + std::string(n, '[') + "1" + std::string(n, ']') + "; 1;"; }},
				{"maps", [](int n) { std::string r = "var x = "; for (int i = 0; i < n; ++i) { r += "{\"a\":"; } return r + "1" + std::string(n, '}') + "; 1;"; }},
				{"lambdas", [](int n) { std::string r = "var f = "; for (int i = 0; i < n; ++i) { r += "[]() { return "; } r += "1"; for (int i = 0; i < n; ++i) { r += "; }"; } return r + "; 1;"; }},
				{"casts", [](int n) { std::string r = "var a = "; for (int i = 0; i < n; ++i) { r += "cast<int>("; } return r + "1" + std::string(n, ')') + "; 1;"; }},
				{"calls", [](int n) { std::string r = "int f(int a) { return a; } "; for (int i = 0; i < n; ++i) { r += "f("; } return r + "1" + std::string(n, ')') + "; 1;"; }},
				{"subscripts", [](int n) { std::string r = "var a = [0]; a["; for (int i = 0; i < n; ++i) { r += "a["; } return r + "0" + std::string(n, ']') + "]; 1;"; }},
				{"subscript_stores", [](int n) { std::string r = "void f() { var a = [0]; a["; for (int i = 0; i < n; ++i) { r += "a["; } return r + "0" + std::string(n, ']') + "] = 1; } f(); 1;"; }},
				{"types", [](int n) { std::string r; for (int i = 0; i < n; ++i) { r += "array<"; } return r + "int" + std::string(n, '>') + " x; 1;"; }},
				{"splices", [](int n) { std::string r = "var x = "; for (int i = 0; i < n; ++i) { r += "`${"; } r += "1"; for (int i = 0; i < n; ++i) { r += "}`"; } return r + "; 1;"; }},
				{"parens", [](int n) { return "var x = " + std::string(n, '(') + "1" + std::string(n, ')') + "; 1;"; }},
				{"assignments", [](int n) { std::string r = "var a = 0; "; for (int i = 0; i < n; ++i) { r += "a = "; } return r + "1; 1;"; }},
				{"ternaries", [](int n) { std::string r = "var x = "; for (int i = 0; i < n; ++i) { r += "true ? 1 : "; } return r + "0; 1;"; }},
				{"and_chain", [](int n) { std::string r = "bool t = true; var x = t"; for (int i = 0; i < n; ++i) { r += " && t"; } return r + "; 1;"; }},
				{"plus_chain", [](int n) { std::string r = "int g(int y) { return y"; for (int i = 0; i < n; ++i) { r += " + y"; } return r + "; } g(1); 1;"; }},
				{"ifs", [](int n) { std::string r; for (int i = 0; i < n; ++i) { r += "if (true) "; } return r + "{} 1;"; }},
				{"else_ifs", [](int n) { std::string r = "int x = 5; if (x == -1) {}"; for (int i = 0; i < n; ++i) { r += " else if (x == " + std::to_string(i) + ") {}"; } return r + " 1;"; }},
				{"blocks", [](int n) { return "void g() " + std::string(n, '{') + std::string(n, '}') + " g(); 1;"; }},
				{"namespaces", [](int n) { std::string r; for (int i = 0; i < n; ++i) { r += "namespace a { "; } return r + "int x = 1;" + std::string(n, '}') + " 1;"; }},
				{"methods", [](int n) { std::string r = "class C { int v = 1; C& me() { return this; } } C c; c"; for (int i = 0; i < n; ++i) { r += ".me()"; } return r + ".v = 2; 1;"; }},
				{"methods_by_value", [](int n) { std::string r = "class C { int v = 1; C me() { return this; } } int g() { C c; return c"; for (int i = 0; i < n; ++i) { r += ".me()"; } return r + ".v; } g();"; }},
				{"methods_of_handles", [](int n) { std::string r = "class C { int v = 1; shared_ptr<C> s; shared_ptr<C> me() { return shared_from_this(); } } int g() { shared_ptr<C> c = make_shared<C>(); c.s = c; int r = c"; for (int i = 0; i < n; ++i) { r += ".s.me()"; } return r + ".v; c.s = null; return r; } g();"; }},
				{"picked_places", [](int n) { std::string r = "class C { int v = 1; } int g(C& a, C& b, bool t) { ("; for (int i = 0; i < n; ++i) { r += "t ? a : "; } return r + "b).v = 3; return a.v; } C a; C b; g(a, b, false);"; }},
				{"fallbacks", [](int n) { std::string r = "var a = null; var b = "; for (int i = 0; i < n; ++i) { r += "a ?? "; } return r + "1; b;"; }},
				{"copy_above_ifs", [](int n) { std::string r = "class In { int q = 1; } class C { In x; } int g(C& c) { In d = c.x; "; for (int i = 0; i < n; ++i) { r += "if (true) { "; } return r + "int k = 0;" + std::string(n, '}') + " return d.q; } C c; g(c);"; }},
				{"vector_ifs", [](int n) { std::string r = "int g() { math::vec2 v = math::vec2(1, 1); "; for (int i = 0; i < n; ++i) { r += "if (true) { "; } return r + "v.x = v.y;" + std::string(n, '}') + " return cast<int>(v.x); } g();"; }},
				{"vector_sums", [](int n) { std::string r = "int g() { math::vec2 v = math::vec2(1, 1); math::vec2 s = v"; for (int i = 0; i < n; ++i) { r += " + v"; } return r + "; return cast<int>(s.x / s.y); } g();"; }},
				{"vector_calls", [](int n) { std::string r = "int g() { math::vec2 v = math::vec2(1, 1); math::vec2 s = "; for (int i = 0; i < n; ++i) { r += "math::min(v, "; } return r + "v" + std::string(n, ')') + "; return cast<int>(s.x); } g();"; }},
				{"vector_calls_first", [](int n) { std::string r = "int g() { math::vec2 v = math::vec2(1, 1); float s = "; for (int i = 0; i < n; ++i) { r += "math::min("; } r += "v"; for (int i = 0; i < n; ++i) { r += ", v)"; } return r + ".x; return cast<int>(s); } g();"; }},
			};
			for (const auto& [name, make] : k_shapes) {
				for (int depth : {8, 30, 60, 100, 250, 600, 1000, 20000}) {
					const std::string source = make(depth);
					std::string outcome;
					on_small_stack([&]() {
						auto eng = make_engine();
						try {
							outcome = std::to_string(eng->execute(source).as_int());
						} catch (const std::exception& e) {
							outcome = e.what();
						}
					});
					const std::string at = std::string(name) + " at " + std::to_string(depth) + ": " + outcome.substr(0, 300);
					const bool nesting = outcome.find("esting too deep for the host thread's stack") != std::string::npos;
					// a call at the bottom of its walk asks for more stack than the walk down to it, so a build of large frames ends in the call's error
#ifdef NDEBUG
					const int calls_end_from = 100;
#else
					const int calls_end_from = 30;
#endif
					const bool call = depth >= calls_end_from && outcome.find("Native stack exhausted") != std::string::npos;
					check_true(outcome == "1" || nesting || call, at);
					if (depth == 8) { check_eq(std::string("1"), outcome, at); }
					if (depth == 20000) { check_true(nesting, at); }
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__)
					if (depth == 100 && std::string_view(name) == "plus_chain") { check_eq(std::string("1"), outcome, at); }   // the optimizer once pulled a whole rule into the walk's own frame
#endif
				}
			}
		});

		// a value whose containers are rebuilt in a nested declared type: refused past the stack, and what was stored from stays as it was
		// what waits for a body was there when the stack got low: an object the bodies make themselves raises where the stack ends, and the program goes on
		test("destructors_that_make_objects_of_their_class_end_in_the_stack_error", [this]() {
			for (const std::string& program : {
				std::string("class X { int n = 0; ~X() { if (n < 100000) { X x; x.n = n + 1; } } } void go() { X x; } go();"),
				std::string("class X { int n = 0; ~X() { int k = n + 1; if (k < 100000) { array<int> a = [2, 1]; a.sort([k](int x, int y) { X made; made.n = k; return x < y; }); } } } void go() { X x; } go();"),
				std::string("class X { int n = 0; ~X() { if (n < 100000) { auto x = make_shared<X>(); x.n = n + 1; x = null; } } } void go() { X x; } go();"),
				std::string("class X { int n = 0; ~X() { if (n < 100000) { Holder h; X x; x.n = n + 1; h.held = make_shared<X>(x); x.n = 100000; } } } class Holder { var held; } void go() { X x; } go();"),
				std::string("int left = 3000; class A { ~A() { if (--left > 0) { B b1; B b2; } } } class B { ~B() { if (--left > 0) { A a; } } } void go() { A a; } go();"),
				std::string("int left = 3000; class X { int v = 1; ~X() { if (--left > 0) { array<X> a; a.push(X()); a.clear(); } } } void go() { X x; } go();"),
				std::string("class X { int n = 0; ~X() { if (n < 100000) { X x; x.n = n + 1; } } } array<int> r = [0, 0, 0, 0]; parallel_for (int i = 0; i < 4; ++i) { X x; r[i] = x.n; }"),
			}) {
				on_small_stack([&]() {
					auto eng = make_engine();
					stdlib::register_all(*eng);
					eng->execution_budget(0);
					size_t raised = 0;
					eng->set_script_error_handler([&](const std::string& text) { raised += text.find("Native stack exhausted") != std::string::npos; });
					check_eq((int64_t)1, eng->execute(program + " 1").as_int(), program);
					check_true(raised != 0, program);
				});
			}
		});

		test("a_value_rebuilt_in_a_nested_container_type_meets_the_nesting_error_on_a_host_stack", [this]() {
			const auto type = [](int n, bool map) { std::string r; for (int i = 0; i < n; ++i) { r += map ? "map<string, " : "array<"; } return r + "int" + std::string(n, '>'); };
			const auto literal = [](int n, bool map) { return map ? nested_maps(n) : nested_arrays(n, "1"); };
			for (const bool map : {false, true}) {
				const std::string wrap = map ? "{\"a\": v}" : "[v]";
				for (const char* store : {"$T x = v;", "Holder h; h.x = v;", "array<$T> x; x.push(v);", "take(v);", "auto x = $L;"}) {
					for (int depth : {8, 500, 1000, 1500}) {
						std::string body = store;
						for (const auto& [name, text] : {std::pair<std::string, std::string>{"$T", type(depth, map)}, {"$L", literal(depth, map)}}) {
							if (const size_t at = body.find(name); at != std::string::npos) { body.replace(at, 2, text); }
						}
						const std::string source = "class Holder { " + type(depth, map) + " x; } void take(" + type(depth, map) + " x) {} void go(var& v) { " + body + " } var v = 1; for (int i = 0; i < " +
							std::to_string(depth) + "; ++i) { v = " + wrap + "; } string before = to_json(v); string raised = \"\"; try { go(v); } catch (e) { raised = `${e}`; } to_json(v) == before ? \"kept\" + raised : \"changed\";";
						std::string outcome;
						on_small_stack([&]() {
							auto eng = make_engine();
							stdlib::register_all(*eng);
							eng->execution_budget(0);
							try { outcome = eng->execute(source).as<std::string>(); } catch (const std::exception& e) { outcome = e.what(); }
						});
						const std::string at = std::string(store) + " at " + std::to_string(depth) + (map ? " maps: " : " arrays: ") + outcome.substr(0, 200);
						check_true(outcome == "kept" || (depth > 8 && outcome.find("esting too deep for the host thread's stack") != std::string::npos), at);
					}
				}
			}
		});

		// a chain of declarations nests no source: the walks over a class's values ask the stack, those through handles need none, and
		// neither a parallel body nor a call on a const runs whose calls lead deeper than its judgment can look
		test("chains_of_classes_and_calls_meet_the_nesting_error_or_run_on_a_host_stack", [this]() {
			const auto chain = [](int n, const std::string& first, const std::function<std::string(int)>& link) {
				std::string result = first;
				for (int i = 1; i < n; ++i) { result += link(i); }
				return result;
			};
			const auto outcome = [this](const std::string& source) {
				std::string result;
				on_small_stack([&]() {
					auto eng = make_engine();
					stdlib::register_all(*eng);
					eng->execution_budget(0);
					try { result = eng->execute(source).as<std::string>(); } catch (const std::exception& e) { result = e.what(); }
					check_eq((int64_t)2, eng->execute("1 + 1").as_int(), result.substr(0, 200));
				});
				return result;
			};
			const std::string nesting = "esting too deep for the host thread's stack";
			const std::string values = outcome(chain(3000, "class A0 { int v = 1; } ", [](int i) { return "class A" + std::to_string(i) + " { array<A" + std::to_string(i - 1) + "> a; } "; }) + "void go() { A2999 a; } go(); \"ran\";");
			check_true(values.find(nesting) != std::string::npos, values.substr(0, 200));
			const std::string loop = "array<int> r = [0, 0, 0]; parallel_for (int i = 0; i < 3; ++i) { ";
			check_eq(std::string("[7, 7, 7]"), outcome(chain(3000, "class A0 { int v = 7; } ", [](int i) { return "class A" + std::to_string(i) + " { int v = 7; shared_ptr<A" + std::to_string(i - 1) + "> a; } "; }) +
				loop + "A2999 a; r[i] = a.v; } `${r}`;"));
			const std::string calls = outcome(chain(2000, "int f0(int k) { return k; } ", [](int i) { return "int f" + std::to_string(i) + "(int k) { return f" + std::to_string(i - 1) + "(k); } "; }) +
				loop + "r[i] = i > 5 ? f1999(i) : i; } `${r}`;");
			check_true(calls.find("parallel_for: n" + nesting) != std::string::npos, calls.substr(0, 200));
			check_eq(std::string("true"), outcome(chain(3000, "class A0 { int v = 7; } ", [](int i) { return "class A" + std::to_string(i) + " { shared_ptr<A" + std::to_string(i - 1) + "> a; } "; }) +
				"var h = make_shared<A2999>(); h = null; `${h == null}`;"));
			const auto methods = [&chain](int n, const std::string& first) {
				return chain(n, "class K { int v = 1; " + first, [](int i) { return "int f" + std::to_string(i) + "() { return f" + std::to_string(i - 1) + "(); } "; }) + "} ";
			};
			const std::string reads = "int f0() { return v; } ", writes = "int f0() { v = 2; return v; } ";
			const std::string getters = chain(3000, "class K { int v = 1; int _get_x0() { return v; } ", [](int i) { return "int _get_x" + std::to_string(i) + "() { return this.x" + std::to_string(i - 1) + "; } "; }) + "} ";
			const std::string shown = " catch (error e) { return `${e.kind == error_kind::limit} ${e}`; } } const K k; ";
			for (const std::string& source : {
				methods(3000, reads) + "const K k; `${k.f2999()}`;",
				getters + "const K k; `${k.x2999}`;",
				methods(3000, writes) + "string go(const var& k) { try { k.f2999(); return `wrote ${k.v}`; }" + shown + "go(k);",
				methods(3000, reads) + "K o; " + loop + "r[i] = i > 5 ? o.f2999() : i; } `${r}`;",
				chain(3000, "class R { int v = 1; } void f0(R& r) { r.v = 2; } ", [](int i) { return "void f" + std::to_string(i) + "(R& r) { f" + std::to_string(i - 1) + "(r); } "; }) +
					"array<R> xs = [R()]; parallel_for (R& e : xs) { if (e.v == 7) { f2999(e); } } `${xs[0].v}`;",
			}) {
				const std::string result = outcome(source);
				check_true(result.find(nesting) != std::string::npos && !result.starts_with("false"), result.substr(0, 200) + " of " + source.substr(source.size() - 80));
			}
		});

		// a judgment the stack cut short is kept nowhere: the same call from a frame with more of it left is judged afresh. The stack holds the
		// chain's judgment on every build's frames, and no depth cap ends the recursion before the stack does. Every body it calls has run
		// once before: a body first compiled where the stack ends keeps the refusal it got there
		test("a_call_refused_deep_in_a_recursion_is_judged_afresh_from_the_top", [this]() {
			std::string methods = "class K { int v = 1; int r0() { return v; } int w0() { v = 2; return v; } ";
			for (int i = 1; i < 60; ++i) {
				for (const std::string f : {"r", "w"}) { methods += "int " + f + std::to_string(i) + "() { return " + f + std::to_string(i - 1) + "(); } "; }
			}
			on_small_stack([&]() {
				auto eng = make_engine();
				stdlib::register_all(*eng);
				eng->execution_budget(0);
				eng->max_call_depth(backend_type::interpreter, 100000);
				const std::string result = eng->execute(methods + R"(}
					string asked(const var& k, bool writes) { try { return `${writes ? k.w59() : k.r59()}`; } catch (var e) { return `${e}`; } }
					class J { int r59() { return 7; } int w59() { return 7; } }
					const J j; asked(j, false); asked(j, true);
					K warm; warm.r59(); warm.w59();
					string deep = "";
					void down(const var& k) {
						try { array<int> a = [2, 1]; a.sort([&](int x, int y) { down(k); return x < y; }); }
						catch (var e) { if (deep == "") { deep = "caught "; deep += asked(k, false) + " " + asked(k, true); } }
					}
					const K c;
					down(c);
					`${deep}|${asked(c, false)}|${asked(c, true)}|${c.v}`;)").as<std::string>();
				check_true(result.starts_with("caught ") && result.find("2") == std::string::npos, result);
				check_true(result.ends_with("|1|Cannot call 'w59' on 'k': 'k' is const and 'w59' writes its receiver (line 1)|1"), result);
			}, 4 * k_small_stack);
		});
	}
};

}

using deep_nesting_tests = jai::foundry::tests::deep_nesting_tests;
FOUNDRY_REGISTER(deep_nesting_tests)
