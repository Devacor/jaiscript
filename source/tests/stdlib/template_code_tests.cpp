#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/testing/temporary_directory.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <filesystem>
#include <fstream>
#include <string>

namespace jai::foundry::tests {

class template_code_tests : public suite {
public:
	template_code_tests() : suite("Template Code Lines") {}

	void forge_tests() override {
		struct folder {
			std::filesystem::path dir;
			explicit folder(const std::string& a_name) : dir(jai::foundry::test_temp_directory() / ("template_code_" + a_name)) {
				std::error_code ec;
				std::filesystem::remove_all(dir, ec);
				std::filesystem::create_directories(dir);
			}
			~folder() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
			std::string write(const std::string& a_file, const std::string& a_text) const {
				std::ofstream out(dir / a_file, std::ios::binary | std::ios::trunc);
				out << a_text;
				return (dir / a_file).string();
			}
		};
		auto engine_for = []() {
			auto eng = make_engine();
			stdlib::register_all(*eng);
			stdlib::register_web(*eng);
			return eng;
		};
		auto run = [](std::shared_ptr<engine>& a_engine, const folder& a_folder, const std::string& a_script) {
			return a_engine->execute_file(a_folder.write("main.jai", a_script)).as_string();
		};
		auto failure = [](std::shared_ptr<engine>& a_engine, const folder& a_folder, const std::string& a_script) {
			try {
				a_engine->execute_file(a_folder.write("main.jai", a_script));
			} catch (const std::exception& e) {
				return std::string(e.what());
			}
			return std::string("<no error>");
		};

		test("a_list_page_loops_over_text_and_has_an_empty_case", [=, this]() {
			folder f("list");
			f.write("list.spider",
				"<h1>${title}</h1>\n"
				"$ if (items.empty()) {\n"
				"<p class=\"empty\">Nothing here yet.</p>\n"
				"$ } else {\n"
				"<ul>\n"
				"$   for (const auto& item : items) {\n"
				"  <li>${item.name} &middot; ${item.price:.2f}</li>\n"
				"$   }\n"
				"</ul>\n"
				"$ }\n");
			auto eng = engine_for();
			const std::string script =
				"class Item { string name; float price; Item(string n, float p) { name = n; price = p; } }\n"
				"string page(string title, array<Item> items) { return template(\"list.spider\", title, items).to_string(); }\n";
			check_eq(std::string("<h1>Menu</h1>\n<ul>\n  <li>Tea &lt;green&gt; &middot; 3.50</li>\n  <li>Cake &amp; cream &middot; 4.25</li>\n</ul>\n"),
				run(eng, f, script + "page(\"Menu\", [Item(\"Tea <green>\", 3.5), Item(\"Cake & cream\", 4.25)]);"));
			check_eq(std::string("<h1>Specials</h1>\n<p class=\"empty\">Nothing here yet.</p>\n"),
				run(eng, f, script + "array<Item> none = []; page(\"Specials\", none);"));
		});

		test("an_enum_is_read_by_the_code_that_declares_it_or_is_passed_it", [=, this]() {
			folder f("enum");
			f.write("own.spider", "${{\nenum K { a = 3 }\nint z = K::a;\nauto f = [&]() { return K::a + 0; };\n$}}\n<b>${z} ${K::a} ${K.a:d} ${f()}</b>\n");
			f.write("sees.spider", "${{\nK x = K::a;\n$}}\n<b>${x:d} ${K::a:d}</b>\n");
			for (const std::string program : { "", "enum K { a = 1 } " }) {
				auto eng = engine_for();
				check_eq(std::string("<b>3 a 3 3</b>\n<b>3 a 3 3</b>\n"), run(eng, f, program + "string page() { enum K { a = 9 } return template(\"own.spider\").to_string(); } template(\"own.spider\").to_string() + page();"));
			}
			auto eng = engine_for();
			check_eq(std::string("<b>1 1</b>\n<b>1 1</b>\n<b>9 9</b>\n"), run(eng, f, "enum K { a = 1 } string page() { enum K { a = 9 } return template(\"sees.spider\").to_string() + template(\"sees.spider\", K).to_string(); } template(\"sees.spider\").to_string() + page();"));
		});

		test("past_the_block_that_declares_it_a_name_is_the_programs_again", [=, this]() {
			folder f("ended");
			f.write("ended.spider", "${{\nint s = 0;\nif (true) { int h() { return 3; } enum K { a = 3 } s = h() + K::a; }\ns = s * 10 + h() + K::a;\n$}}\n<b>${s}</b>\n");
			auto eng = engine_for();
			check_eq(std::string("<b>62</b>\n"), run(eng, f, "int h() { return 1; } enum K { a = 1 } string page() { int h() { return 9; } enum K { a = 9 } return template(\"ended.spider\").to_string(); } page();"));
		});

		test("a_form_splices_escaped_values_and_conditional_attributes", [=, this]() {
			folder f("form");
			f.write("form.spider",
				"<form method=\"post\"${web::attr(\"action\", action)}>\n"
				"$ if (!error.empty()) {\n"
				"  <p class=\"error\">${error}</p>\n"
				"$ }\n"
				"  <input name=\"name\"${web::attr(\"value\", name)}${web::attr(\"required\", true)}>\n"
				"  <label><input type=\"checkbox\" name=\"subscribe\"${web::attr(\"checked\", subscribed)}> Subscribe</label>\n"
				"  <button${web::attr(\"class\", [\"btn\", subscribed ? \"btn-on\" : \"\"])}>Save</button>\n"
				"</form>\n");
			auto eng = engine_for();
			check_eq(std::string(
				"<form method=\"post\" action=\"/profile?id=7&amp;x=1\">\n"
				"  <input name=\"name\" value=\"Bo &quot;B&quot; &lt;b&gt;\" required>\n"
				"  <label><input type=\"checkbox\" name=\"subscribe\" checked> Subscribe</label>\n"
				"  <button class=\"btn btn-on\">Save</button>\n"
				"</form>\n"),
				run(eng, f, "string action = \"/profile?id=7&x=1\"; string name = \"Bo \\\"B\\\" <b>\"; bool subscribed = true; string error = \"\";\n"
					"template(\"form.spider\", action, name, subscribed, error).to_string();"));
			check_eq(std::string(
				"<form method=\"post\" action=\"/profile\">\n"
				"  <p class=\"error\">That email &lt;looks&gt; wrong</p>\n"
				"  <input name=\"name\" value=\"\" required>\n"
				"  <label><input type=\"checkbox\" name=\"subscribe\"> Subscribe</label>\n"
				"  <button class=\"btn\">Save</button>\n"
				"</form>\n"),
				run(eng, f, "string action = \"/profile\"; string name = \"\"; bool subscribed = false; string error = \"That email <looks> wrong\";\n"
					"template(\"form.spider\", action, name, subscribed, error).to_string();"));
		});

		test("a_layout_composes_template_functions_with_defaults_and_overloads", [=, this]() {
			folder f("layout");
			f.write("page.spider",
				"$ web::html footer(int year, string owner = \"Example\") {\n"
				"<footer>&copy; ${year} ${owner}</footer>\n"
				"$ }\n"
				"$ web::html header(string title) {\n"
				"<header>${title}</header>\n"
				"$ }\n"
				"$ web::html header(string title, string section) {\n"
				"<header>${section} / ${title}</header>\n"
				"$ }\n"
				"$ web::html meta(string title) {\n"
				"<meta name=\"description\" content=\"${title}\">\n"
				"$ }\n"
				"$ web::html news_body(string title, array<string> news) {\n"
				"<h1>${title}</h1>\n"
				"$   for (const auto& n : news) {\n"
				"<p>${n}</p>\n"
				"$   }\n"
				"$ }\n"
				"$ web::html layout(string title, web::html head, web::html body) {\n"
				"<html><head><title>${title}</title>${head}</head><body>\n"
				"${header(title)}${header(title, \"News\")}<main>${body}</main>\n"
				"${footer(2026)}${footer(2027, \"Ada & Co\")}</body></html>\n"
				"$ }\n"
				"${layout(title, meta(title), news_body(title, news))}");
			auto eng = engine_for();
			check_eq(std::string(
				"<html><head><title>News</title><meta name=\"description\" content=\"News\">\n</head><body>\n"
				"<header>News</header>\n<header>News / News</header>\n<main><h1>News</h1>\n<p>Ships &lt;today&gt;</p>\n<p>Fish &amp; chips</p>\n</main>\n"
				"<footer>&copy; 2026 Example</footer>\n<footer>&copy; 2027 Ada &amp; Co</footer>\n</body></html>\n"),
				run(eng, f, "string title = \"News\"; array<string> news = [\"Ships <today>\", \"Fish & chips\"]; template(\"page.spider\", title, news).to_string();"));
		});

		test("a_dollar_first_on_its_line_is_code_after_any_indentation", [=, this]() {
			folder f("markers");
			auto eng = engine_for();
			f.write("shown.spider",
				"<ul>\n"
				"    $ if (show) {\n"
				"    <li>shown</li>\n"
				"    $ }\n"
				"</ul>\n");
			check_eq(std::string("<ul>\n</ul>\n"), run(eng, f, "bool show = false; template(\"shown.spider\", show).to_string();"), "an indented code line hides its text and writes nothing");
			check_eq(std::string("<ul>\n    <li>shown</li>\n</ul>\n"), run(eng, f, "bool show = true; template(\"shown.spider\", show).to_string();"));
			f.write("tight.spider", "$if (n > 1) {\nmany\n\t$} else {\none\n  $}\n$int m = n;\n  $\n$\n$ m += 1;\n${m}");
			check_eq(std::string("many\n4"), run(eng, f, "int n = 3; template(\"tight.spider\", n).to_string();"), "the space after the $ is optional, and a $ alone is an empty code line");
			check_eq(std::string("one\n2"), run(eng, f, "int n = 1; template(\"tight.spider\", n).to_string();"));
			f.write("crlf.spider", "a\r\n  $ if (n > 1) {\r\n  big\r\n  $ }\r\n\\$\r\nz");
			check_eq(std::string("a\n  big\n$\nz"), run(eng, f, "int n = 3; template(\"crlf.spider\", n).to_string();"));
			f.write("first.spider", "$ int x = n + 1;\n${x}\n$ x += 1;\n${x}");
			check_eq(std::string("4\n5"), run(eng, f, "int n = 3; template(\"first.spider\", n).to_string();"));
			f.write("marked.spider", "\xEF\xBB\xBF  $ int x = n;\n${x}");
			check_eq(std::string("3"), run(eng, f, "int n = 3; template(\"marked.spider\", n).to_string();"), "a byte order mark is no part of the first line");
		});

		test("any_other_dollar_is_text_and_an_escape_writes_one_first_on_its_line", [=, this]() {
			folder f("dollars");
			auto eng = engine_for();
			const std::string text =
				"${n}\n"
				"  ${n} indented\n"
				"price $ 5 and $} too, $x and \\$x\n"
				"\\$5 off\n"
				"  \\$ written\n"
				"\t\\$} written\n"
				"\\$\n"
				"\\${n} and \\${n}\n"
				"\\$${n}\n";
			const std::string written = "3\n  3 indented\nprice $ 5 and $} too, $x and \\$x\n$5 off\n  $ written\n\t$} written\n$\n${n} and ${n}\n$3\n";
			f.write("plain.spider", text + "\\$");
			check_eq(written + "$", run(eng, f, "int n = 3; template(\"plain.spider\", n).to_string();"), "in a template without code lines");
			f.write("code.spider", text + "  $ int twice = n * 2;\n${twice}\n\\$");
			check_eq(written + "6\n$", run(eng, f, "int n = 3; template(\"code.spider\", n).to_string();"), "and in one with them");
			f.write("splices.spider", "${ {\"a\": 1}[\"a\"] }|${{\"b\": 2}[\"b\"]}\n  ${{\"b\": 2}[\"b\"]}\n${n}");
			check_eq(std::string("1|2\n  2\n3"), run(eng, f, "int n = 3; template(\"splices.spider\", n).to_string();"), "a splice that opens with a map literal stays a splice");
			f.write("price.spider", "<p>\n  $5 off\n</p>");
			const std::string price = failure(eng, f, "template(\"price.spider\");");
			check(price.find("price.spider:2:") != std::string::npos, "text that starts with a bare $ fails the load at its line: " + price);
		});

		test("a_block_may_be_indented_with_the_text_around_it", [=, this]() {
			folder f("indented_block");
			auto eng = engine_for();
			f.write("block.spider",
				"<div>\n"
				"  ${{  \n"
				"    int sum = n; // $}}\n"
				"    string note = `first\n"
				"  $}}\n"
				"last`;\n"
				"    /* a comment\n"
				"  $}}\n"
				"    */\n"
				"\t$}} \n"
				"  <b>${sum} ${note.size()}</b>\n"
				"</div>");
			check_eq(std::string("<div>\n  <b>3 16</b>\n</div>"), run(eng, f, "int n = 3; template(\"block.spider\", n).to_string();"), "an indented $}} inside a string or a comment is the code's own");
			f.write("stray.spider", "<p>\n  $}}\n</p>");
			check(failure(eng, f, "template(\"stray.spider\");").find("stray.spider:2:3: error: a $}} line closes no ${{ block") != std::string::npos, "the error stands at the marker");
			f.write("nested.spider", "  ${{\n  int a = 1;\n  ${{\n  $}}\n  $}}\n");
			check(failure(eng, f, "template(\"nested.spider\");").find("nested.spider:3:3: error: a ${{ line inside the ${{ block opened at line 1") != std::string::npos);
		});

		test("an_untrusted_template_reads_the_same_lines_as_code", [=, this]() {
			auto eng = engine_for();
			eng->add_global("text", std::string("<ul>\n  $if (args[\"show\"]) {\n  <li>${args[\"n\"]}</li>\n  $}\n  ${{\n  var twice = args[\"n\"] * 2;\n  $}}\n</ul>\n\\$${twice}"));
			auto render = [&](const std::string& a_show) {
				return eng->execute("map<string, var> data = {\"show\": " + a_show + ", \"n\": 4}; string e = \"\"; try { e = untrusted_template_text(text, data).to_string(); } catch (err) { e = err; } e;").as_string();
			};
			check_eq(std::string("<ul>\n</ul>\n$8"), render("false"));
			check_eq(std::string("<ul>\n  <li>4</li>\n</ul>\n$8"), render("true"));
			eng->add_global("price", std::string("<p>\n  $5 off\n</p>"));
			const std::string refused = eng->execute("map<string, var> none = {}; string e = \"<no error>\"; try { untrusted_template_text(price, none); } catch (err) { e = err; } e;").as_string();
			check(refused.find(":2:6: error") != std::string::npos, "a bare $ first on a line is code there too: " + refused);
		});

		test("a_code_block_is_lines_of_jaiscript_between_its_marker_lines", [=, this]() {
			folder f("block");
			auto eng = engine_for();
			const std::string items = "class Item { string name; int qty; Item(string n, int q) { name = n; qty = q; } }\n"
				"array<Item> items = [Item(\"a\", 2), Item(\"b\", 3), Item(\"c\", 0)];\n";
			f.write("summary.spider",
				"${{\n"
				"int total = 0;\n"
				"array<string> names = [];\n"
				"for (const auto& item : items) {\n"
				"    total += item.qty;\n"
				"    if (item.qty > 0) { names.push(item.name); }\n"
				"}\n"
				"string summary = `${names.size()} items, ${total} units`;\n"
				"$}}\n"
				"<p>${summary}</p>\n");
			check_eq(std::string("<p>2 items, 5 units</p>\n"), run(eng, f, items + "template(\"summary.spider\", items).to_string();"));
			f.write("closer.spider",
				"${{\n"
				"int twice(int x) { return x * 2; }\n"
				"string note = `first\n"
				"$}}\n"
				"last`;\n"
				"/* a comment\n"
				"$}}\n"
				"*/\n"
				"int sum = 0; // $}}\n"
				"for (int i = 0; i < 3; i++) { sum += twice(i); }\n"
				"$}}  \n"
				"${sum} ${note.size()}");
			check_eq(std::string("6 14"), run(eng, f, "template(\"closer.spider\").to_string();"), "a $}} inside a string or a comment is the code's own");
			f.write("rows.spider",
				"${{\n"
				"web::html row(string s) {\n"
				"$}}\n"
				"<li>${s}</li>\n"
				"$ }\n"
				"<ul>${row(\"a\")}${row(\"b\")}</ul>");
			check_eq(std::string("<ul><li>a</li>\n<li>b</li>\n</ul>"), run(eng, f, "template(\"rows.spider\").to_string();"), "a block's function takes text outside the block");
			f.write("where.spider", "<p>\n${{\nint x = ;\n$}}\n</p>");
			const std::string where = failure(eng, f, "template(\"where.spider\");");
			check(where.find("where.spider:3:9: error:") != std::string::npos, "a block's error names its own line and column: " + where);
			f.write("nested.spider", "${{\nint a = 1;\n${{\n$}}\n$}}\n");
			check(failure(eng, f, "template(\"nested.spider\");").find("nested.spider:3:1: error: a ${{ line inside the ${{ block opened at line 1: end that block with a $}} line first") != std::string::npos,
				"a ${{ inside a block is refused");
			f.write("stray.spider", "<p>\n$}}\n</p>");
			check(failure(eng, f, "template(\"stray.spider\");").find("stray.spider:2:1: error: a $}} line closes no ${{ block") != std::string::npos, "a $}} with no block is refused");
			f.write("open.spider", "<p>\n${{\nint a = 1;\n");
			check(failure(eng, f, "template(\"open.spider\");").find("the ${{ block opened at line 2 is not closed: end it with a $}} line") != std::string::npos, "an unclosed block is refused");
		});

		test("an_untrusted_code_block_follows_the_untrusted_rules", [=, this]() {
			auto eng = engine_for();
			check_eq(std::string("<p>2: tea, cake</p>"), eng->execute(
				"map<string, var> data = {\"items\": [\"tea\", \"cake\"]};\n"
				"string text = \"${{\\nvar count = args[\\\"items\\\"].size();\\nauto joined = string::join(args[\\\"items\\\"], \\\", \\\");\\n$}}\\n<p>${count}: ${joined}</p>\";\n"
				"string e = \"\"; try { e = untrusted_template_text(text, data).to_string(); } catch (err) { e = err; } e;").as_string());
			const std::string assigns = eng->execute(
				"map<string, var> data = {\"n\": 1}; string text = \"${{\\nvar x = 1;\\nx = 2;\\n$}}\\n\"; string e = \"<no error>\";\n"
				"try { untrusted_template_text(text, data); } catch (err) { e = err; } e;").as_string();
			check(assigns.find("does not assign") != std::string::npos, "a block's assignment is refused: " + assigns);
			const std::string refused = eng->execute(
				"map<string, var> data = {\"n\": 1}; string text = \"${{\\nwhile (true) { }\\n$}}\\n\"; string e = \"<no error>\";\n"
				"try { untrusted_template_text(text, data); } catch (err) { e = err; } e;").as_string();
			check(refused.find("'while' is not allowed") != std::string::npos, "a block's while is refused: " + refused);
		});

		test("a_code_template_call_is_typed_web_html_at_load", [=, this]() {
			folder f("typed");
			auto eng = engine_for();
			f.write("code.spider", "$ int y = x;\n<b>${y}</b>");
			const std::string as_int = failure(eng, f, "int x = 1; int n = template(\"code.spider\", x);");
			check(as_int.find("Cannot initialize 'n' (declared int) with web::html") != std::string::npos, "an int from a template fails as one from a web::html function does: " + as_int);
			const std::string typo = failure(eng, f, "int x = 1; template(\"code.spider\", x).typo();");
			check(typo.find("static check failed") != std::string::npos && typo.find("typo") != std::string::npos, "a web::html member typo fails the load: " + typo);
			check_eq(std::string("<b>1</b>"), run(eng, f, "int x = 1; auto h = template(\"code.spider\", x); h.to_string();"));
		});

		test("a_template_string_in_a_code_line_keeps_its_parentheses", [=, this]() {
			folder f("pending");
			auto eng = engine_for();
			f.write("badge.spider", "$ web::html badge(string label = `${prefix}!`) {\n<span>${label}</span>\n$ }\n${badge()}${badge(\"x\")}");
			check_eq(std::string("<span>p!</span>\n<span>x</span>\n"), run(eng, f, "string prefix = \"p\"; template(\"badge.spider\").to_string();"));
		});

		test("an_unclosed_comment_on_a_code_line_names_its_own_place", [=, this]() {
			folder f("comment");
			auto eng = engine_for();
			f.write("c.spider", "<p>\n$ int x = 1; /* open\n</p>");
			const std::string open = failure(eng, f, "template(\"c.spider\");");
			check(open.find("c.spider:2:14: error: a template's code line ends with its line: close the comment on it") != std::string::npos, "the comment's own place: " + open);
		});

		test("web_attr_reads_a_url_scheme_as_a_browser_does", [=, this]() {
			auto eng = engine_for();
			check_eq(std::string(" href=\"javascript\" action=\"vbscript\" src=\"data:image/png;base64,AAAA\" src=\"data: image/gif ;base64,AAAA\" srcset=\"a.png 1x, b.png 2x\""), eng->execute(
				"(web::attr(\"href\", \"javascript\").to_string() + web::attr(\"action\", \"vbscript\").to_string() + web::attr(\"src\", \"data:image/png;base64,AAAA\").to_string() + "
				"web::attr(\"src\", \"data: image/gif ;base64,AAAA\").to_string() + "
				"web::attr(\"srcset\", \"a.png 1x, b.png 2x\").to_string());").as_string(), "a relative path named like a scheme and an image data URL pass");
			auto refused = [&](const std::string& a_name, const std::string& a_value, const std::string& a_text) {
				const std::string e = eng->execute("string e = \"<no error>\"; try { web::attr(\"" + a_name + "\", \"" + a_value + "\"); } catch (err) { e = err; } e;").as_string();
				check(e.find(a_text) != std::string::npos, a_name + "=" + a_value + ": " + e);
			};
			refused("href", " JaVa\\tScRiPt:alert(1)", "javascript: URL");
			refused("href", "data:text/html,<script>x</script>", "data: URL");
			refused("src", "data:image/svg+xml,<svg></svg>", "data: URL");
			refused("src", "data: image/svg+xml,<svg></svg>", "data: URL");
			refused("src", "data:image/svg+xml ,<svg></svg>", "data: URL");
			refused("src", "data:image/s\\tvg+xml,<svg></svg>", "data: URL");
			refused("action", "data:image/png;base64,AAAA", "data: URL");
			refused("srcset", "a.png 1x, javascript:alert(1) 2x", "javascript: URL");
		});

		test("web_attr_and_web_classes_work_in_untrusted_templates", [=, this]() {
			auto eng = engine_for();
			check_eq(std::string("<a href=\"/p?a=1&amp;b=2\" class=\"one two\">x</a>"), eng->execute(
				"map<string, var> data = {\"u\": \"/p?a=1&b=2\", \"c\": [\"one\", \"two\"]};\n"
				"untrusted_template_text(\"<a${web::attr(\\\"href\\\", args[\\\"u\\\"])} class=\\\"${web::classes(args[\\\"c\\\"])}\\\">x</a>\", data).to_string();").as_string());
			const std::string refused = eng->execute("map<string, var> data = {\"u\": \"javascript:x\"}; string e = \"<no error>\";\n"
				"try { untrusted_template_text(\"<a${web::attr(\\\"href\\\", args[\\\"u\\\"])}>\", data); } catch (err) { e = err; } e;").as_string();
			check(refused.find("javascript: URL") != std::string::npos, "the same refusals hold: " + refused);
		});

		test("an_untrusted_web_attr_answers_to_the_untrusted_output_limit", [=, this]() {
			auto eng = engine_for();
			const std::string render = "map<string, var> data = {\"v\": string::repeat(\"v\", 50)};\n"
				"string e = \"\"; try { e = untrusted_template_text(\"<a${web::attr(\\\"title\\\", args[\\\"v\\\"])}>\", data).to_string(); } catch (err) { e = err; } e;";
			const std::string over = "an untrusted template's output passed its 30-byte limit: the host raises it with engine::untrusted_template_output_limit";
			eng->template_output_limit(10);
			eng->untrusted_template_output_limit(1000);
			check_eq("<a title=\"" + std::string(50, 'v') + "\">", eng->execute(render).as_string(), "the trusted limit is not the untrusted render's");
			eng->untrusted_template_output_limit(30);
			check_eq(over, eng->execute(render).as_string(), "under both limits, the untrusted one speaks");
			eng->template_output_limit(1000);
			check_eq(over, eng->execute(render).as_string(), "and in the reverse order");
		});

		test("the_const_text_says_why_a_code_template_cannot_write", [=, this]() {
			folder f("why");
			auto eng = engine_for();
			f.write("w.spider", "$ count += 1;\n${count}");
			const std::string why = failure(eng, f, "int count = 1; template(\"w.spider\", count);");
			check(why.find("cannot assign to const 'count'") != std::string::npos && why.find("a template with code lines") != std::string::npos, "the cause is named: " + why);
		});

		test("untrusted_code_declares_with_var_or_auto_and_a_value", [=, this]() {
			auto eng = engine_for();
			auto refused = [&](const std::string& a_text, const std::string& a_message) {
				const std::string e = eng->execute("map<string, var> data = {\"xs\": [1, 2]}; string text = \"" + a_text + "\"; string e = \"<no error>\"; try { untrusted_template_text(text, data); } catch (err) { e = err; } e;").as_string();
				check(e.find(a_message) != std::string::npos, a_text + ": " + e);
			};
			refused("$ int x = \\\"hi\\\";\\n", "var or auto");
			refused("$ var y;\\n", "takes a value");
			refused("$ for (int i : args[\\\"xs\\\"]) {\\n$ }\\n", "var or auto");
			check_eq(std::string("3"), eng->execute("map<string, var> data = {\"xs\": [1, 2]}; untrusted_template_text(\"$ var z = args[\\\"xs\\\"][0] + args[\\\"xs\\\"][1];\\n${z}\", data).to_string();").as_string());
			check_eq(std::string("3|\n1|\n2|\n"), eng->execute("map<string, var> data = {\"xs\": [1, 2]}; untrusted_template_text(\"$ const auto& first = args[\\\"xs\\\"];\\n$ const var& z = first;\\n${z[0] + z[1]}|\\n$ for (const auto& x : z) {\\n${x}|\\n$ }\\n\", data).to_string();").as_string());
		});

		test("a_lambda_holding_statements_renders_in_a_trusted_splice_and_not_in_an_untrusted_one", [=, this]() {
			folder f("lambda");
			auto eng = engine_for();
			const std::string text = "<b>${[&]() { int t = 0; for (int i = 0; i < 3; i++) { t += i; } return t; }()}</b>";
			f.write("sum.spider", text);
			check_eq(std::string("<b>3</b>"), run(eng, f, "template(\"sum.spider\").to_string();"));
			eng->add_global("lambda_text", text);
			const std::string refused = eng->execute("map<string, var> data = {}; string e = \"<no error>\"; try { untrusted_template_text(lambda_text, data); } catch (err) { e = err; } e;").as_string();
			check(refused.find("an untrusted template does not call function values") != std::string::npos, "an untrusted template runs no lambda that holds statements: " + refused);
		});

		test("passed_names_are_const_in_a_template_with_code_lines", [=, this]() {
			folder f("const");
			auto eng = engine_for();
			const std::string script = "class Item { string name; int qty; } array<Item> items = [Item()]; string title = \"t\"; int count = 1;\n"
				"template(\"w.spider\", items, title, count);";
			auto refused = [&](const std::string& a_line, const std::string& a_text) {
				f.write("w.spider", "<p>\n$ " + a_line + "\n</p>");
				const std::string error = failure(eng, f, script);
				check(error.find(a_text) != std::string::npos && error.find('#') == std::string::npos, a_line + " is refused under the name as written: " + error);
			};
			refused("title = \"x\";", "w.spider:2:9: error: cannot assign to const 'title'");
			refused("count++;", "w.spider:2:8: error: cannot assign to const 'count'");
			refused("items.push(Item());", "cannot call 'push' on 'items': 'items' is const");
			refused("items.sort((a, b) => a.qty < b.qty);", "cannot call 'sort' on 'items': 'items' is const");
			refused("items[0].qty = 4;", "'items' is const");
			f.write("w.spider", "$ int local = count;\n$ local += 10;\n${local} ${count}");
			check_eq(std::string("11 1"), run(eng, f, script + " template(\"w.spider\", items, title, count).to_string();"), "a template's own locals are ordinary");
		});

		test("an_ordinary_immediately_called_lambda_keeps_its_var_parameters", [=, this]() {
			auto eng = engine_for();
			check_eq(std::string("s"), eng->execute("auto r = (x => { x = \"s\"; return x; })(1); r;").as_string());
			check_eq(std::string("now text"), eng->execute("var r = [](x) { x = \"now text\"; return x; }(1); r;").as_string());
		});

		test("text_belongs_to_the_template_or_a_web_html_function", [=, this]() {
			folder f("owner");
			auto eng = engine_for();
			f.write("bad.spider", "$ void helper() {\n<p>text</p>\n$ }\n");
			const std::string helper = failure(eng, f, "template(\"bad.spider\");");
			check(helper.find("bad.spider:2:1") != std::string::npos && helper.find("web::html") != std::string::npos,
				"text in a function that does not return web::html is refused at its line: " + helper);
			f.write("span.spider", "$ string s = `two\nlines`;\n");
			const std::string span = failure(eng, f, "template(\"span.spider\");");
			check(span.find("span.spider:1:") != std::string::npos, "a code line's code ends with its line: " + span);
			f.write("syntax.spider", "<p>\n$ int x = ;\n</p>");
			const std::string syntax = failure(eng, f, "template(\"syntax.spider\");");
			check(syntax.find("syntax.spider:2:11: error:") != std::string::npos, "a code line's error points at its own line and column: " + syntax);
			f.write("braceless.spider", "$ if (true)\n<p>text</p>\n");
			const std::string braceless = failure(eng, f, "template(\"braceless.spider\");");
			check(braceless.find("braceless.spider:2:1: error: template text after a $ line's if, else, for or while needs braces") != std::string::npos,
				"text after a braceless if asks for braces: " + braceless);
			f.write("member.spider", "$ for (const auto& item : items) {\n${item.nmae}\n$ }\n");
			const std::string member = failure(eng, f, "class Item { string name; } array<Item> items = [Item()]; template(\"member.spider\", items);");
			check(member.find("member.spider:2:8: error: no member 'nmae' in class 'Item'") != std::string::npos, "a template with code lines is checked at load: " + member);
		});

		test("a_code_line_template_renders_through_a_path_known_at_run_time", [=, this]() {
			folder f("dynamic");
			f.write("row.spider", "$ for (int i = 0; i < n; i++) {\n<b>${i}</b>\n$ }\n");
			auto eng = engine_for();
			check_eq(std::string("<b>0</b>\n<b>1</b>\n|<b>0</b>\n<b>1</b>\n"),
				run(eng, f, "int n = 2; string path = \"row.spider\"; template(path, n).to_string() + \"|\" + template(\"row.spider\", n).to_string();"));
		});

		test("nested_code_lines_stop_at_the_native_stack_limit", [=, this]() {
			folder f("deep");
			std::string text;
			for (int i = 0; i < 200000; ++i) { text += "$ if (true) {\n"; }
			text += "x\n";
			for (int i = 0; i < 200000; ++i) { text += "$ }\n"; }
			f.write("deep.spider", text);
			auto eng = engine_for();
			const std::string deep = failure(eng, f, "template(\"deep.spider\");");
			check(deep.find("nesting too deep") != std::string::npos, "deep nesting is refused, not a crash: " + deep);
			check_eq((int64_t)2, eng->execute("1 + 1").as_int(), "the engine still works");
		});

		test("untrusted_code_lines_loop_over_args_and_escape", [=, this]() {
			auto eng = engine_for();
			check_eq(std::string("<ul>\n<li>tea &lt;x&gt;</li>\n<li>cake</li>\n</ul>\n"), eng->execute(
				"map<string, var> data = {\"items\": [\"tea <x>\", \"cake\"]};\n"
				"untrusted_template_text(\"$ if (args[\\\"items\\\"].size() > 0) {\\n<ul>\\n$ for (var item : args[\\\"items\\\"]) {\\n<li>${item}</li>\\n$ }\\n</ul>\\n$ }\\n\", data).to_string();").as_string());
		});

		test("untrusted_code_lines_refuse_what_could_run_forever_or_run_code", [=, this]() {
			auto eng = engine_for();
			auto refused = [&](const std::string& a_text, const std::string& a_message) {
				const std::string script = "map<string, var> data = {\"n\": 1}; string text = \"" + a_text + "\"; string e = \"<no error>\"; try { untrusted_template_text(text, data); } catch (err) { e = err; } e;";
				const std::string error = eng->execute(script).as_string();
				check(error.find(a_message) != std::string::npos, a_text + ": " + error);
			};
			refused("$ while (true) {\\n$ }\\n", "while");
			refused("$ for (int i = 0; i < 3; i++) {\\n$ }\\n", "for");
			refused("$ args = {};\\n", "assign");
			refused("$ web::html f() {\\nx\\n$ }\\n", "function");
			refused("$ var f = (x => x);\\n${f(1)}\\n", "does not call function values");
			refused("$ return;\\n", "does not return");
		});

		test("an_untrusted_text_full_of_unmatched_code_compiles_in_one_pass", [=, this]() {
			auto eng = engine_for();
			std::string text;
			for (int i = 0; i < 20000; ++i) { text += "$ ) {\n"; }
			for (int i = 0; i < 20000; ++i) { text += "$ web::html f() {\nx\n"; }
			text += "$ /* open\n";
			eng->add_global("text", text);
			const std::string error = eng->execute("map<string, var> data = {}; string e = \"<no error>\"; try { untrusted_template_text(text, data); } catch (err) { e = err; } e;").as_string();
			check(error.find("parse failed") != std::string::npos, "the text is refused: " + error.substr(0, 200));
		});

		test("an_untrusted_render_stops_at_its_step_limit", [=, this]() {
			auto eng = engine_for();
			const std::string error = eng->execute(
				"array<int> xs = []; for (int i = 0; i < 1000; i++) { xs.push(i); }\n"
				"map<string, var> data = {\"xs\": xs}; string e = \"<no error>\";\n"
				"try { untrusted_template_text(\"$ for (var a : args[\\\"xs\\\"]) {\\n$ for (var b : args[\\\"xs\\\"]) {\\n$ for (var c : args[\\\"xs\\\"]) {\\n$ }\\n$ }\\n$ }\\n\", data); } catch (err) { e = err; } e;").as_string();
			check(error.find("step") != std::string::npos, "a billion untrusted steps stop at the default limit: " + error);
		});
	}
};

}

using template_code_tests = jai::foundry::tests::template_code_tests;
FOUNDRY_REGISTER(template_code_tests)
