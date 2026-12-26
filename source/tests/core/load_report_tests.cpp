#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/jaiscript.hpp>
#include <jaiscript/core/load_report.hpp>
#include <jaiscript/detail/ast_serializer.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

// engine::load_report: which files a load reached, in what order, what the cache did with each and which phases ran. Structure
// and counts only: no test reads a duration's value, except that the durations add up.
class load_report_tests : public suite {
public:
	load_report_tests() : suite("Load Report") {}

	struct folder {
		std::filesystem::path dir;
		explicit folder(const std::string& a_name) : dir(jai::foundry::test_temp_directory() / ("load_report_" + a_name)) {
			std::error_code ec;
			std::filesystem::remove_all(dir, ec);
			std::filesystem::create_directories(dir);
		}
		~folder() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
		std::string path(const std::string& a_name) const { return (dir / a_name).string(); }
		std::string write(const std::string& a_name, const std::string& a_text) const {
			std::ofstream out(dir / a_name, std::ios::binary | std::ios::trunc);
			out << a_text;
			return path(a_name);
		}
	};

	static std::shared_ptr<engine> reporting_engine(const folder& a_folder, backend_type a_backend) {
		auto e = engine::make();
		e->set_backend(a_backend);
		e->import_recheck_interval(0);
		e->set_output_stream(std::make_shared<std::ostringstream>());
		e->add_include_path(a_folder.dir.string());
		e->load_report(true);
		return e;
	}
	static std::shared_ptr<engine> reporting_engine(const folder& a_folder) {
		auto e = make_engine();
		const backend_type backend = e->get_backend_type();
		return reporting_engine(a_folder, backend);
	}

	static std::string file_name(const load_report_row& a_row) { return std::filesystem::path(a_row.file).filename().string(); }
	static std::vector<std::string> file_names(const load_report_summary& a_report) {
		std::vector<std::string> names;
		for (const auto& row : a_report.rows) { names.push_back(file_name(row)); }
		return names;
	}
	static const load_report_row* row_named(const load_report_summary& a_report, const std::string& a_name) {
		for (const auto& row : a_report.rows) { if (file_name(row) == a_name) { return &row; } }
		return nullptr;
	}
	const load_report_row& row_of(const load_report_summary& a_report, const std::string& a_name) {
		const load_report_row* row = row_named(a_report, a_name);
		check_not_null(row, "the report has a row for " + a_name);
		static const load_report_row none;
		return row ? *row : none;
	}
	static uint64_t count_of(const load_report_row& a_row, load_phase a_phase) { return a_row.phase(a_phase).count; }

	void forge_tests() override {
		test("off_by_default_collects_nothing", [this]() {
			folder f("off");
			const std::string root = f.write("root.jai", "int a = 1;\n");
			auto e = make_engine();
			check_false(e->load_report());
			e->add_include_path(f.dir.string());
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			check_true(report.rows.empty());
			check_eq(uint64_t(0), report.wall_nanoseconds);
		});

		test("turning_it_off_drops_the_report", [this]() {
			folder f("drop");
			const std::string root = f.write("root.jai", "int a = 1;\n");
			auto e = reporting_engine(f);
			check_true(e->load_report());
			e->execute_file(root);
			check_eq(size_t(1), e->load_report_snapshot().rows.size());
			e->load_report(false);
			check_false(e->load_report());
			check_true(e->load_report_snapshot().rows.empty());
		});

		test("rows_stand_in_load_order_with_the_phases_that_ran", [this]() {
			folder f("order");
			f.write("leaf.jai", "int leaf_value = 3;\n");
			f.write("first.jai", "import \"leaf.jai\";\nint first_value = leaf_value + 1;\n");
			f.write("second.jai", "int second_value = 5;\n");
			const std::string root = f.write("root.jai", "import \"first.jai\";\nimport \"second.jai\";\nint total = first_value + second_value;\n");
			auto e = reporting_engine(f);
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			check_true(file_names(report) == std::vector<std::string>({"root.jai", "first.jai", "leaf.jai", "second.jai"}), "depth-first from the root");
			for (const auto& row : report.rows) {
				check_gt(row.source_bytes, uint64_t(0));
				check_eq(uint64_t(1), row.source_reads, "each file is opened once: " + row.file);
				check_gt(count_of(row, load_phase::stamp_query), uint64_t(0));
				check_gt(count_of(row, load_phase::lex), uint64_t(0));
				check_gt(count_of(row, load_phase::parse), uint64_t(0));
				check_eq(uint64_t(1), row.checks_run);
				check_eq(uint64_t(1), count_of(row, load_phase::run));
				check_eq(uint64_t(1), count_of(row, load_phase::cache_write));
			}
			check_gt(count_of(report.engine, load_phase::import_bookkeeping), uint64_t(0), "imports leave work no file owns");
		});

		test("a_cold_load_misses_and_writes_and_a_warm_one_hits_and_trusts_the_stamp", [this]() {
			folder f("warm");
			f.write("mod.jai", "int mod_value = 7;\nint twice(int x) { return x * 2; }\n");
			const std::string root = f.write("root.jai", "import \"mod.jai\";\nint r = twice(mod_value);\n");
			{
				auto cold = reporting_engine(f);
				cold->execute_file(root);
				const load_report_summary report = cold->load_report_snapshot();
				for (const std::string name : {"root.jai", "mod.jai"}) {
					const load_report_row& row = row_of(report, name);
					check_true(row.cache == load_cache::miss, name + " misses");
					check_eq(std::string("no file"), row.cache_reason);
					check_eq(std::string("written"), row.cache_write);
					check_gt(row.cache_bytes, uint64_t(0));
					check_eq(uint64_t(0), count_of(row, load_phase::decode));
					check_eq(uint64_t(1), row.checks_run);
					check_eq(uint64_t(0), row.checks_trusted);
				}
			}
			auto warm = reporting_engine(f);
			warm->execute_file(root);
			const load_report_summary report = warm->load_report_snapshot();
			for (const std::string name : {"root.jai", "mod.jai"}) {
				const load_report_row& row = row_of(report, name);
				check_true(row.cache == load_cache::hit, name + " hits");
				check_eq(std::string(), row.cache_reason);
				check_eq(std::string("up to date"), row.cache_write);
				check_gt(row.cache_bytes, uint64_t(0));
				check_eq(uint64_t(1), count_of(row, load_phase::cache_read));
				check_eq(uint64_t(1), count_of(row, load_phase::decode));
				check_eq(uint64_t(0), count_of(row, load_phase::lex));
				check_eq(uint64_t(0), count_of(row, load_phase::parse));
				check_eq(uint64_t(0), count_of(row, load_phase::cache_write));
				check_eq(uint64_t(0), row.checks_run, "the stamp stands in for the check");
				check_eq(uint64_t(1), row.checks_trusted);
			}
		});

		test("a_miss_says_why", [this]() {
			folder f("reasons");
			const std::string root = f.write("root.jai", "int a = 1;\n");
			const auto reason = [&](const std::function<void(engine&)>& a_setup = {}) {
				auto e = reporting_engine(f);
				if (a_setup) { a_setup(*e); }
				e->execute_file(root);
				const load_report_summary report = e->load_report_snapshot();
				const load_report_row& row = row_of(report, "root.jai");
				check_true(row.cache == load_cache::miss);
				return row.cache_reason;
			};
			check_eq(std::string("no file"), reason());
			f.write("root.jai", "int a = 2;\n");
			check_eq(std::string("different source"), reason());
			check_eq(std::string("fingerprint"), reason([](engine& e) { e.add_function("load_report_extra", std::function<int()>([] { return 1; })); }));
			reason();   // the plain engine's cache again

			const std::filesystem::path cache = f.dir / ".cache" / "root.jai.jaibite";
			std::string bytes;
			{
				std::ifstream in(cache, std::ios::binary);
				std::ostringstream text;
				text << in.rdbuf();
				bytes = text.str();
			}
			check_gt(bytes.size(), size_t(36));
			std::string other_version = bytes;
			other_version[4] = static_cast<char>(other_version[4] + 1);
			std::ofstream(cache, std::ios::binary | std::ios::trunc) << other_version;
			check_eq(std::string("format version"), reason());
			std::ofstream(cache, std::ios::binary | std::ios::trunc) << bytes.substr(0, 10);
			check_eq(std::string("corrupt"), reason());
		});

		test("a_cache_another_registration_wrote_is_replaced_so_the_next_load_hits", [this]() {
			folder f("fingerprints");
			f.write("leaf.jai", "int leaf_value = 3;\n");
			f.write("mod.jai", "import \"leaf.jai\";\nint twice(int x) { return x * 2; }\n");
			f.write("part.jai", "int part_value = 4;\n");
			const std::string root = f.write("root.jai", "import \"mod.jai\";\ninclude \"part.jai\";\nint r = twice(leaf_value) + part_value;\n");
			const std::vector<std::string> files {"root.jai", "mod.jai", "leaf.jai", "part.jai"};
			const auto other_host = [](engine& e) { e.add_function("load_report_other_host", std::function<int()>([] { return 1; })); };
			const auto load = [&](const std::function<void(engine&)>& a_setup) {
				auto e = reporting_engine(f);
				if (a_setup) { a_setup(*e); }
				e->execute_file(root);
				check_eq(script_int(10), e->get_variable("r").value().as_int());
				return e->load_report_snapshot();
			};
			load(other_host);
			// a host of another registration finds every cache written under the first one's and replaces it
			const load_report_summary replacing = load({});
			for (const std::string& name : files) {
				const load_report_row& row = row_of(replacing, name);
				check_true(row.cache == load_cache::miss, name + " misses");
				check_eq(std::string("fingerprint"), row.cache_reason, name);
				check_eq(std::string("written"), row.cache_write, name + " is written again");
			}
			const load_report_summary again = load({});
			for (const std::string& name : files) {
				check_true(row_of(again, name).cache == load_cache::hit, name + " hits on the next load");
			}
			// the first host's next load replaces them in turn
			const load_report_summary back = load(other_host);
			for (const std::string& name : files) {
				check_eq(std::string("written"), row_of(back, name).cache_write, name + " is written for the first host again");
			}
			const load_report_summary settled = load(other_host);
			for (const std::string& name : files) {
				check_true(row_of(settled, name).cache == load_cache::hit, name + " hits for the first host");
			}
			// two live engines of the two registrations each write a file once, however often they run it in turn
			auto first = reporting_engine(f);
			other_host(*first);
			auto second = reporting_engine(f);
			for (int round = 0; round < 3; ++round) {
				first->execute_file(root);
				second->execute_file(root);
			}
			for (const auto& e : {first, second}) {
				const load_report_summary report = e->load_report_snapshot();
				for (const std::string& name : files) {
					check_true(count_of(row_of(report, name), load_phase::cache_write) <= 1, name + " is written at most once by each engine");
				}
			}
		});

		// A unit that splices files (a function-body include, a literal template) is cached with each spliced file's path and identity:
		// an engine hits while every spliced file holds those bytes, and an edit, a deletion or a move misses and parses as before
		test("a_unit_with_spliced_files_is_cached_with_the_files_it_spliced", [this]() {
			folder f("spliced");
			f.write("part.inc", "int spliced_local = 4;\n");
			f.write("card.spider", "<b>${n}</b>");
			const std::string root = f.write("root.jai", "int use() {\n\tinclude \"part.inc\";\n\treturn spliced_local;\n}\n"
				"string page(int n) { return template(\"card.spider\", n).to_string(); }\nstring s = page(use());\n");
			const auto load = [&](const std::string& a_root, bool a_cache = true) {
				auto e = reporting_engine(f);
				stdlib::register_all(*e);
				stdlib::register_web(*e);
				e->jaibite_cache(a_cache);
				std::string answer;
				try {
					e->execute_file(a_root);
					answer = e->get_variable("s").value().as_string();
				} catch (const std::exception& ex) {
					answer = std::string("error: ") + ex.what();
				}
				return std::make_pair(answer, e->load_report_snapshot());
			};
			auto [cold_answer, cold] = load(root);
			check_eq(std::string("<b>4</b>"), cold_answer);
			check_true(row_of(cold, "root.jai").cache == load_cache::miss);
			check_eq(std::string("written"), row_of(cold, "root.jai").cache_write);
			check_true(std::filesystem::exists(f.dir / ".cache" / "root.jai.jaibite"), "the cache file is written");

			auto [warm_answer, warm] = load(root);
			check_eq(std::string("<b>4</b>"), warm_answer);
			const load_report_row& hit = row_of(warm, "root.jai");
			check_true(hit.cache == load_cache::hit, "a second engine hits");
			check_eq(uint64_t(0), count_of(hit, load_phase::parse), "and parses nothing");
			check_eq(uint64_t(0), count_of(hit, load_phase::template_compile));
			check_eq(uint64_t(1), row_of(warm, "card.spider").source_reads, "the spliced files are read to check their bytes");
			check_eq(uint64_t(1), row_of(warm, "part.inc").source_reads);

			f.write("card.spider", "<i>${n}</i>");   // the template alone changes
			auto [edited_answer, edited] = load(root);
			check_eq(std::string("<i>4</i>"), edited_answer, "an edited template renders its new text");
			check_true(row_of(edited, "root.jai").cache == load_cache::miss);
			check_eq(std::string("spliced files"), row_of(edited, "root.jai").cache_reason);
			check_eq(std::string("written"), row_of(edited, "root.jai").cache_write);
			auto [again_answer, again] = load(root);
			check_eq(std::string("<i>4</i>"), again_answer);
			check_true(row_of(again, "root.jai").cache == load_cache::hit, "and the next engine hits again");

			const std::string fresh_error = [&] {
				std::filesystem::rename(f.dir / "card.spider", f.dir / "card2.spider");   // renamed: the unit still names card.spider
				return load(root, false).first;
			}();
			check_true(fresh_error.find("template file 'card.spider' not found") != std::string::npos, fresh_error);
			check_eq(fresh_error, load(root).first, "a cached unit whose template was renamed fails as a parse does");
			std::filesystem::remove(f.dir / "card2.spider");
			check_eq(fresh_error, load(root).first, "and one whose template was deleted");

			f.write("card.spider", "<i>${n}</i>");
			load(root);
			folder moved("spliced_moved");
			std::filesystem::copy(f.dir, moved.dir, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
			moved.write("card.spider", "<u>${n}</u>");
			auto [moved_answer, moved_report] = load(moved.path("root.jai"));
			check_eq(std::string("<u>4</u>"), moved_answer, "a copied folder renders its own template");
			check_eq(std::string("spliced files"), row_of(moved_report, "root.jai").cache_reason, "the cache written for the other folder misses");

			const std::filesystem::path cache = f.dir / ".cache" / "root.jai.jaibite";
			std::string bytes;
			{
				std::ifstream in(cache, std::ios::binary);
				std::ostringstream text;
				text << in.rdbuf();
				bytes = text.str();
			}
			bytes[4] = static_cast<char>(bytes[4] - 1);   // the format before spliced files were recorded
			std::ofstream(cache, std::ios::binary | std::ios::trunc) << bytes;
			auto [old_answer, old_report] = load(root);
			check_eq(std::string("<i>4</i>"), old_answer);
			check_eq(std::string("format version"), row_of(old_report, "root.jai").cache_reason, "an older format version misses cleanly");
		});

		test("two_units_splicing_one_template_both_hit_and_both_miss_when_it_changes", [this]() {
			folder f("spliced_twice");
			f.write("card.spider", "[${n}]");
			f.write("mod.jai", "string mod_page(int n) { return template(\"card.spider\", n).to_string(); }\n");
			const std::string root = f.write("root.jai", "import \"mod.jai\";\nstring root_page(int n) { return template(\"card.spider\", n).to_string(); }\n"
				"string s = root_page(1) + mod_page(2);\n");
			const auto load = [&]() {
				auto e = reporting_engine(f);
				stdlib::register_all(*e);
				stdlib::register_web(*e);
				e->execute_file(root);
				return std::make_pair(e->get_variable("s").value().as_string(), e->load_report_snapshot());
			};
			check_eq(std::string("[1][2]"), load().first);
			auto [answer, report] = load();
			check_eq(std::string("[1][2]"), answer);
			for (const std::string name : {"root.jai", "mod.jai"}) { check_true(row_of(report, name).cache == load_cache::hit, name + " hits"); }
			f.write("card.spider", "(${n})");
			auto [edited, edited_report] = load();
			check_eq(std::string("(1)(2)"), edited, "both units render the edited template");
			for (const std::string name : {"root.jai", "mod.jai"}) { check_eq(std::string("spliced files"), row_of(edited_report, name).cache_reason, name); }
		});

		test("a_spliced_unit_misses_where_its_template_would_resolve_or_be_allowed_otherwise", [this]() {
			folder f("spliced_ladder");
			folder views("spliced_ladder_views");
			views.write("card.spider", "<b>${n}</b>");
			const std::string root = f.write("root.jai", "string page(int n) { return template(\"card.spider\", n).to_string(); }\nstring s = page(3);\n");
			const auto load = [&](const std::function<void(engine&)>& a_setup) {
				auto e = reporting_engine(f);
				stdlib::register_all(*e);
				stdlib::register_web(*e);
				e->add_include_path(views.dir.string());
				if (a_setup) { a_setup(*e); }
				std::string answer;
				try {
					e->execute_file(root);
					answer = e->get_variable("s").value().as_string();
				} catch (const std::exception& ex) {
					answer = std::string("error: ") + ex.what();
				}
				return std::make_pair(answer, e->load_report_snapshot());
			};
			check_eq(std::string("<b>3</b>"), load({}).first);
			check_true(row_of(load({}).second, "root.jai").cache == load_cache::hit);
			folder other("spliced_ladder_other");
			other.write("card.spider", "<i>${n}</i>");
			auto [ahead, ahead_report] = load([&](engine& e) { e.add_include_path(other.dir.string()); });
			check_eq(std::string("<b>3</b>"), ahead, "another include path after the first resolves alike");
			check_eq(std::string("spliced files"), row_of(ahead_report, "root.jai").cache_reason, "but the ladder moved: parsed again");
			const auto confined = [&](engine& e) { e.confine_paths({f.dir.string()}); };
			auto [refused, refused_report] = load(confined);
			check_true(refused.rfind("error: ", 0) == 0, "a template outside the confined roots is refused, cached or not: " + refused);
			check_true(row_of(refused_report, "root.jai").cache != load_cache::hit, "the cache does not stand in for the confinement");
		});

		// A hit whose stamp is not this checker's is checked and written again: the file it writes records each spliced file once
		test("a_spliced_unit_written_again_after_a_hit_records_each_spliced_file_once", [this]() {
			folder f("spliced_rewrite");
			f.write("card.spider", "<b>${n}</b>");
			const std::string root = f.write("root.jai", "string page(int n) { return template(\"card.spider\", n).to_string(); }\nstring s = page(3);\n");
			const auto load = [&]() {
				auto e = reporting_engine(f);
				stdlib::register_all(*e);
				stdlib::register_web(*e);
				e->execute_file(root);
				check_eq(std::string("<b>3</b>"), e->get_variable("s").value().as_string());
				return e->load_report_snapshot();
			};
			load();
			const std::filesystem::path cache = f.dir / ".cache" / "root.jai.jaibite";
			std::string written;
			{
				std::ifstream in(cache, std::ios::binary);
				std::ostringstream text;
				text << in.rdbuf();
				written = text.str();
			}
			std::string unstamped = written;
			unstamped[detail::k_jaibite_flags_at] = static_cast<char>(unstamped[detail::k_jaibite_flags_at] & ~char(detail::k_jaibite_flag_checked_clean));
			detail::jaibite_seal(reinterpret_cast<uint8_t*>(unstamped.data()), unstamped.size());
			check_true(unstamped != written, "the fixture's cache was stamped clean");
			std::ofstream(cache, std::ios::binary | std::ios::trunc) << unstamped;
			const load_report_summary restamped = load();
			check_true(row_of(restamped, "root.jai").cache == load_cache::hit, "the unstamped cache still stands for the parse");
			check_eq(std::string("written"), row_of(restamped, "root.jai").cache_write, "and is written again with the stamp");
			check_eq(uint64_t(written.size()), uint64_t(std::filesystem::file_size(cache)), "holding what the first write held");
			const load_report_summary after = load();
			check_true(row_of(after, "root.jai").cache == load_cache::hit);
			check_eq(std::string("up to date"), row_of(after, "root.jai").cache_write);
		});

		test("a_unit_with_a_literal_untrusted_template_keeps_no_cache_and_says_so", [this]() {
			folder f("untrusted_splice");
			f.write("card.spider", "<b>u</b>");
			const std::string root = f.write("root.jai", "map<string, var> m = {\"n\": 5};\nstring s = untrusted_template(\"card.spider\", m).to_string();\n");
			auto e = reporting_engine(f);
			stdlib::register_all(*e);
			stdlib::register_web(*e);
			e->set_untrusted_template_dirs({f.dir.string()});
			e->execute_file(root);
			check_eq(std::string("<b>u</b>"), e->get_variable("s").value().as_string());
			const load_report_summary report = e->load_report_snapshot();
			const load_report_row& row = row_of(report, "root.jai");
			check_true(row.cache == load_cache::not_cacheable);
			check_eq(std::string("untrusted templates"), row.cache_reason);
			check_false(std::filesystem::exists(f.dir / ".cache" / "root.jai.jaibite"), "no cache file");
		});

		// Units that instantiate another file's generics are cached with that file's path and its text's identity: a second engine
		// hits each of them, the callers still share the one instance a parse gives them, and an edit or a deletion of the
		// generic's file misses and parses as before
		test("units_using_another_files_generics_are_cached_with_that_file", [this]() {
			folder f("generics");
			const auto math = [](const std::string& a_above) {
				return "T clamp_range<T>(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? " + a_above + " : v); }\n"
					"class Tally<T> {\n\tstatic int count = 0;\n\tstatic void bump() { count += 1; }\n}\n";
			};
			f.write("math2d.jai", math("hi"));
			f.write("rules.jai", "import \"math2d.jai\";\nint rule_score(int x) { Tally<int>::bump(); return clamp_range<int>(x, 0, 10); }\n");
			f.write("render.jai", "import \"math2d.jai\";\nint render_score(int x) { Tally<int>::bump(); return clamp_range<int>(x, 0, 5); }\n");
			const std::string root = f.write("main.jai", "import \"rules.jai\";\nimport \"render.jai\";\nint r = rule_score(42) + render_score(9);\n"
				"int answer = r * 100 + Tally<int>::count;\n");
			const auto load = [&](bool a_cache = true) {
				auto e = reporting_engine(f);
				e->jaibite_cache(a_cache);
				std::string answer;
				try {
					e->execute_file(root);
					answer = std::to_string(e->get_variable("answer").value().as_int());
				} catch (const std::exception& ex) {
					answer = std::string("error: ") + ex.what();
				}
				return std::make_pair(answer, e->load_report_snapshot());
			};
			const std::vector<std::string> users {"main.jai", "rules.jai", "render.jai"};
			auto [cold_answer, cold] = load();
			check_eq(std::string("1502"), cold_answer, "the two callers bump the one Tally<int> the root reads");
			for (const auto& name : users) {
				check_true(row_of(cold, name).cache == load_cache::miss, name);
				check_eq(std::string("written"), row_of(cold, name).cache_write, name);
				check_gt(count_of(row_of(cold, name), load_phase::generics), uint64_t(0));
			}
			for (int engine_number = 2; engine_number <= 3; ++engine_number) {
				auto [answer, report] = load();
				check_eq(std::string("1502"), answer, "cached callers offer the one instance parsed callers offer");
				for (const auto& name : users) {
					const load_report_row& row = row_of(report, name);
					check_true(row.cache == load_cache::hit, name + " hits in engine " + std::to_string(engine_number));
					check_eq(uint64_t(0), count_of(row, load_phase::parse), name);
					check_eq(uint64_t(1), row.checks_trusted, name + ": its stamp stands in for the check");
					check_eq(std::string("up to date"), row.cache_write, name);
				}
			}

			f.write("math2d.jai", math("lo"));   // the generic's file alone changes
			auto [edited_answer, edited] = load();
			check_eq(std::string("2"), edited_answer, "the instances are made from the edited generic");
			for (const auto& name : users) {
				check_true(row_of(edited, name).cache == load_cache::miss, name);
				check_eq(std::string("another file's generics"), row_of(edited, name).cache_reason, name);
				check_eq(std::string("written"), row_of(edited, name).cache_write, name);
			}
			auto [again_answer, again] = load();
			check_eq(std::string("2"), again_answer);
			for (const auto& name : users) { check_true(row_of(again, name).cache == load_cache::hit, name + " hits again"); }

			std::filesystem::remove(f.dir / "math2d.jai");
			const std::string fresh_error = load(false).first;
			check_true(fresh_error.rfind("error: ", 0) == 0, fresh_error);
			check_eq(fresh_error, load().first, "cached callers whose generic's file was deleted fail as parsed ones do");
		});

		// A cached unit's instance follows the generic its program declares: where another file declares the name, the instance
		// is made from that file's text, as a parse of the unit there makes it
		test("a_cached_units_instance_follows_the_generic_the_program_it_loads_in_declares", [this]() {
			folder f("generics_programs");
			f.write("first.jai", "T pick<T>(T a, T b) { return a; }\n");
			f.write("second.jai", "T pick<T>(T a, T b) { return b; }\n");
			f.write("user.jai", "int chosen() { return pick<int>(1, 2); }\n");
			const std::string with_first = f.write("with_first.jai", "import \"first.jai\";\nimport \"user.jai\";\nint answer = chosen();\n");
			const std::string with_second = f.write("with_second.jai", "import \"second.jai\";\nimport \"user.jai\";\nint answer = chosen();\n");
			const auto load = [&](const std::string& a_root) {
				auto e = reporting_engine(f);
				e->execute_file(a_root);
				return std::make_pair(e->get_variable("answer").value().as_int(), e->load_report_snapshot());
			};
			check_eq(script_int(1), load(with_first).first);
			auto [same_program, same_report] = load(with_first);
			check_eq(script_int(1), same_program);
			check_true(row_of(same_report, "user.jai").cache == load_cache::hit, "the program it was cached in hits");
			auto [moved_program, moved_report] = load(with_second);
			check_eq(script_int(2), moved_program, "another program's generic of the name makes the instance there");
			check_true(row_of(moved_report, "user.jai").cache == load_cache::miss, "the unit is parsed again, and the report says so");
			check_eq(std::string("another file's generics"), row_of(moved_report, "user.jai").cache_reason);
			check_gt(count_of(row_of(moved_report, "user.jai"), load_phase::reparse), uint64_t(0), "its second lex and parse are the report's reparse");
			check_eq(std::string("written"), row_of(moved_report, "user.jai").cache_write);
			auto [other_program, other_report] = load(with_second);
			check_eq(script_int(2), other_program);
			check_true(row_of(other_report, "user.jai").cache == load_cache::hit, "and is cached as made there");
			check_eq(script_int(1), load(with_first).first, "and the first program's again");

			// where the program declares no generic of the name, the cached unit fails as a parse of it does
			const std::string with_none = f.write("with_none.jai", "import \"user.jai\";\nint answer = chosen();\n");
			const auto failure = [&](bool a_cache) {
				auto e = reporting_engine(f);
				e->jaibite_cache(a_cache);
				try {
					e->execute_file(with_none);
				} catch (const std::exception& ex) {
					return std::string(ex.what());
				}
				return std::string("(no error)");
			};
			const std::string parsed_failure = failure(false);
			check_true(parsed_failure != "(no error)", "the fixture's last program declares no pick");
			check_eq(parsed_failure, failure(true));

			// and files a host runs one after another, with no import to gather them, settle as the engine stands
			const std::string direct = f.write("direct.jai", "int direct = pick<int>(1, 2);\n");
			const auto run_after = [&](const std::string& a_generic) {
				auto e = reporting_engine(f);
				e->execute_file(f.path(a_generic));
				e->execute_file(direct);
				return std::make_pair(e->get_variable("direct").value().as_int(), e->load_report_snapshot());
			};
			check_eq(script_int(1), run_after("first.jai").first);
			auto [after_first, after_first_report] = run_after("first.jai");
			check_eq(script_int(1), after_first);
			check_true(row_of(after_first_report, "direct.jai").cache == load_cache::hit, "the engine it was cached in hits");
			check_eq(script_int(2), run_after("second.jai").first, "an engine that holds another generic of the name makes the instance from it");
			check_eq(script_int(2), run_after("second.jai").first);
		});

		// What rests on no file keeps its unit uncached: an instance the unit only makes again (it declares a generic the engine
		// holds instances of), and an instance of a generic text the host supplied
		test("a_unit_whose_instances_rest_on_no_file_keeps_no_cache_and_says_so", [this]() {
			folder f("generics_no_file");
			const std::string root = f.write("root.jai", "int r = same<int>(3);\n");
			auto e = reporting_engine(f);
			e->execute("T same<T>(T value) { return value; }");
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			const load_report_row& row = row_of(report, "root.jai");
			check_true(row.cache == load_cache::not_cacheable);
			check_eq(std::string("another file's generics"), row.cache_reason);
			check_eq(std::string("another file's generics"), row.cache_write);
			check_false(std::filesystem::exists(f.dir / ".cache" / "root.jai.jaibite"), "no cache file");

			const std::string again = f.write("again.jai", "T same<T>(T value) { return value + value; }\n");
			e->execute_file(again);   // declares the generic again: same<int> is made again in this unit
			check_eq(script_int(6), e->execute("same<int>(3);").as_int());
			const load_report_summary remade = e->load_report_snapshot();
			check_true(row_of(remade, "again.jai").cache == load_cache::not_cacheable);
			check_eq(std::string("another file's generics"), row_of(remade, "again.jai").cache_reason);
		});

		test("source_text_and_a_disabled_cache_are_not_cacheable", [this]() {
			folder f("nocache");
			const std::string root = f.write("root.jai", "int a = 1;\n");
			auto text = reporting_engine(f);
			text->execute("int b = 2;");
			const load_report_summary text_report = text->load_report_snapshot();
			check_eq(std::string("<script>"), text_report.rows.at(0).file);
			check_true(text_report.rows.at(0).cache == load_cache::not_cacheable);
			check_eq(std::string("source text"), text_report.rows.at(0).cache_reason);

			auto off = reporting_engine(f);
			off->jaibite_cache(false);
			off->execute_file(root);
			const load_report_summary off_report = off->load_report_snapshot();
			check_true(row_of(off_report, "root.jai").cache == load_cache::not_cacheable);
			check_eq(std::string("cache off"), row_of(off_report, "root.jai").cache_reason);
			check_eq(std::string(), row_of(off_report, "root.jai").cache_write);
		});

		test("running_again_is_a_memory_hit_that_keeps_what_the_first_load_found", [this]() {
			folder f("memory");
			const std::string root = f.write("root.jai", "int a = 1;\n");
			auto e = reporting_engine(f);
			e->execute_file(root);
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			check_eq(size_t(1), report.rows.size());
			check_true(report.rows[0].cache == load_cache::miss);
			check_eq(uint64_t(2), count_of(report.rows[0], load_phase::run));
		});

		test("a_program_of_more_files_than_the_cache_bound_reads_and_parses_each_once", [this]() {
			folder f("many_files");
			constexpr int files = 70;
			std::string text, sum = "0";
			for (int i = 0; i < files; ++i) {
				const std::string n = std::to_string(i);
				f.write("part" + n + ".jai", "int part_value" + n + " = " + n + ";\n");
				text += "import \"part" + n + ".jai\";\n";
				sum += " + part_value" + n;
			}
			const std::string root = f.write("root.jai", text + sum + ";\n");
			for (const bool warm : {false, true}) {
				auto e = reporting_engine(f);
				check_eq(int64_t(files * (files - 1) / 2), e->execute_file(root).as_int());
				const load_report_summary report = e->load_report_snapshot();
				check_eq(size_t(files + 1), report.rows.size());
				for (const auto& row : report.rows) {
					check_eq(uint64_t(1), row.source_reads, row.file);
					check_eq(uint64_t(warm ? 0 : 1), count_of(row, load_phase::parse), row.file);
					check_eq(uint64_t(warm ? 1 : 0), count_of(row, load_phase::decode), row.file);
				}
			}
		});

		test("the_cache_bound_still_drops_source_text_and_a_files_earlier_texts", [this]() {
			folder f("dropped");
			f.write("leaf.jai", "int leaf_value = 1;\n");
			const auto edited = [&](int i) { return f.write("root.jai", "import \"leaf.jai\";" + std::string(static_cast<size_t>(i) + 1, '\n') + "leaf_value + " + std::to_string(i) + ";\n"); };
			auto e = reporting_engine(f);
			const auto parses = [&](const std::string& name) { return count_of(row_of(e->load_report_snapshot(), name), load_phase::parse); };
			for (int i = 0; i < 70; ++i) {
				e->execute("1 + " + std::to_string(i));
				check_eq(int64_t(i + 1), e->execute_file(edited(i)).as_int());
			}
			check_eq(uint64_t(70), parses("<script>"));
			check_eq(uint64_t(70), parses("root.jai"));
			e->execute("1 + 69");
			check_eq(uint64_t(70), parses("<script>"), "a text still held");
			e->execute("1 + 0");
			check_eq(uint64_t(71), parses("<script>"), "a text dropped");
			check_eq(int64_t(1), e->execute_file(edited(0)).as_int());
			check_eq(uint64_t(71), parses("root.jai"), "an earlier text of a file dropped");
			check_eq(uint64_t(1), parses("leaf.jai"), "the program's file held");
		});

		test("the_phases_add_up_to_the_wall_time", [this]() {
			folder f("reconcile");
			f.write("mod.jai", "int twice(int x) { return x * 2; }\n");
			const std::string root = f.write("root.jai", "import \"mod.jai\";\nint r = twice(4);\n");
			auto e = reporting_engine(f);
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			uint64_t sum = report.engine.nanoseconds();
			for (const auto& row : report.rows) { sum += row.nanoseconds(); }
			check_gt(report.wall_nanoseconds, uint64_t(0));
			check_eq(report.wall_nanoseconds, sum);
			check_eq(sum, report.totals.nanoseconds());
			check_eq(report.wall_nanoseconds - report.rows[0].phase(load_phase::run).nanoseconds, report.load_nanoseconds());
		});

		test("functions_are_counted_and_only_called_ones_compile", [this]() {
			folder f("bodies");
			const std::string root = f.write("root.jai",
				"int called() { return 1; }\nint never() { return 2; }\n"
				"class Box { int get() { return 3; } int unused() { return 4; } }\n"
				"namespace tools { int spare() { return 5; } }\n"
				"Box box; int r = called() + box.get();\n");
			auto e = reporting_engine(f);
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			const load_report_row& row = row_of(report, "root.jai");
			check_eq(uint64_t(5), row.functions);
			check_gt(row.function_bytes, uint64_t(0));
			if (e->get_backend_type() == backend_type::vm) {
				check_eq(uint64_t(2), row.functions_compiled);
				check_gt(row.function_bytes_compiled, uint64_t(0));
				check_lt(row.function_bytes_compiled, row.function_bytes);
				check_eq(uint64_t(1), count_of(row, load_phase::vm_compile));
				check_gt(count_of(row, load_phase::body_compile), uint64_t(0));
			} else {
				check_eq(uint64_t(0), row.functions_compiled);
				check_eq(uint64_t(0), count_of(row, load_phase::vm_compile));
				check_eq(uint64_t(0), count_of(row, load_phase::body_compile));
			}
		});

		test("a_literal_template_is_charged_to_its_file", [this]() {
			folder f("template");
			f.write("page.tpl", "<p>{{ name }}</p>\n");
			const std::string root = f.write("root.jai", "string name = \"x\";\nstring page = template(\"page.tpl\", name);\n");
			auto e = reporting_engine(f);
			stdlib::register_all(e);
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			const load_report_row& row = row_of(report, "page.tpl");
			check_gt(count_of(row, load_phase::template_compile), uint64_t(0));
			check_eq(uint64_t(1), row.source_reads);
		});

		test("both_backends_report_the_same_rows_but_for_the_vms_compiles", [this]() {
			const auto load = [&](backend_type a_backend, const std::string& a_name, int a_runs) {
				folder f("backend_" + a_name);
				f.write("part.inc", "int from_part = 1;\n");
				f.write("mod.jai", "int mod_value = 2;\nint helper() { int kept = 1; include \"part.inc\"; return kept + from_part; }\n");
				const std::string root = f.write("root.jai", "import \"mod.jai\";\nint r = helper() + mod_value;\n");
				load_report_summary report;
				for (int i = 0; i < a_runs; ++i) {
					auto e = reporting_engine(f, a_backend);
					e->execute_file(root);
					report = e->load_report_snapshot();
				}
				return report;
			};
			for (int runs = 1; runs <= 2; ++runs) {
				const load_report_summary vm = load(backend_type::vm, "vm" + std::to_string(runs), runs);
				const load_report_summary interp = load(backend_type::interpreter, "interp" + std::to_string(runs), runs);
				check_true(vm.vm);
				check_false(interp.vm);
				check_true(file_names(vm) == file_names(interp));
				check_eq(vm.rows.size(), interp.rows.size());
				for (size_t i = 0; i < vm.rows.size() && i < interp.rows.size(); ++i) {
					const load_report_row& a = vm.rows[i];
					const load_report_row& b = interp.rows[i];
					check_true(a.cache == b.cache, a.file);
					check_eq(a.cache_reason, b.cache_reason);
					check_eq(a.cache_write, b.cache_write);
					check_eq(a.source_bytes, b.source_bytes);
					check_eq(a.source_reads, b.source_reads);
					check_eq(a.checks_run, b.checks_run);
					check_eq(a.checks_trusted, b.checks_trusted);
					check_eq(a.functions, b.functions);
					for (size_t p = 0; p < k_load_phase_count; ++p) {
						const load_phase phase = static_cast<load_phase>(p);
						if (phase == load_phase::vm_compile || phase == load_phase::body_compile || phase == load_phase::normalize) { continue; }
						if (phase == load_phase::other || phase == load_phase::stamp_query) { continue; }   // bookkeeping counts, not phases of the program
						check_eq(a.phases[p].count, b.phases[p].count, a.file + " " + load_phase_name(phase));
					}
					check_eq(uint64_t(0), b.phase(load_phase::vm_compile).count);
					check_eq(uint64_t(0), b.phase(load_phase::body_compile).count);
				}
				check_gt(vm.rows[0].phase(load_phase::vm_compile).count, uint64_t(0));
			}
		});

		test("the_report_changes_nothing_the_program_does", [this]() {
			folder f("same");
			f.write("mod.jai", "print(\"mod ran\");\nint value = 6;\n");
			const std::string root = f.write("root.jai", "import \"mod.jai\";\nprint(value * 7);\nvalue;\n");
			const auto run = [&](bool a_report) {
				auto out = std::make_shared<std::ostringstream>();
				auto e = make_engine();
				e->set_output_stream(out);
				e->add_include_path(f.dir.string());
				e->load_report(a_report);
				const held_value result = e->execute_file(root);
				return out->str() + "=" + std::to_string(result.as_int());
			};
			const std::string plain = run(false);
			check_eq(plain, run(true));
			check_eq(plain, run(true), "and again over the caches");
		});

		test("the_table_and_the_json_name_every_file", [this]() {
			folder f("text");
			f.write("mod.jai", "int value = 6;\n");
			const std::string root = f.write("root.jai", "import \"mod.jai\";\nint r = value;\n");
			auto e = reporting_engine(f);
			e->load_report_setup_time(0.001);
			e->execute_file(root);
			const load_report_summary report = e->load_report_snapshot();
			check_eq(uint64_t(1000000), report.setup_nanoseconds);
			const std::string table = report.format();
			check_true(table.find("root.jai") != std::string::npos && table.find("mod.jai") != std::string::npos, table);
			check_true(table.find("miss: no file") != std::string::npos, table);
			check_true(table.find("engine setup") != std::string::npos, table);

			auto reader = make_engine();
			stdlib::register_all(reader);
			reader->add_global("report_text", script_value(report.json(), reader.get()));
			check_eq(int64_t(2), reader->execute("from_json(report_text)[\"rows\"].size()").as_int());
		});
	}
};

}

using load_report_tests = jai::foundry::tests::load_report_tests;
FOUNDRY_REGISTER(load_report_tests)
