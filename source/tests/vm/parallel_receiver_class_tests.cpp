#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace jai::foundry::tests {

// Which method a call in a parallel body, or in what it calls, is judged by: one of the class its receiver is declared, or of a class
// derived from it, never one another class has under the name
class parallel_receiver_class_tests : public suite {
public:
	parallel_receiver_class_tests() : suite("Parallel Receiver Classes") {}

	void forge_tests() override {
		// Film.picture writes a global's object, and no loop here reaches a Film
		test("the_class_a_receiver_is_declared", [this]() {
			for (const auto& [body, expected] : std::vector<std::pair<std::string, std::string>>{
				{ "s.light = s.film.picture(1.0);", "2.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += s.film.picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += s.films[pick(x)].picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += s.named[\"a\"].picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { auto& f = s.film; s.light += f.picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { auto f = s.film; s.light += f.picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { const FilmStrip& f = s.films[x % 2]; s.light += f.picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { for (auto& f : s.films) { s.light += f.picture(1.0); } }", "16.0" },
				{ "for (int x = 0; x < s.width; ++x) { for (auto f : s.films) { s.light += f.picture(1.0); } }", "16.0" },
				{ "for (int x = 0; x < s.width; ++x) { for (const FilmStrip& f : s.films) { s.light += f.picture(1.0); } }", "16.0" },
				{ "for (int x = 0; x < s.width; ++x) { for (auto& [name, f] : s.named) { s.light += f.picture(1.0); } }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { for (const auto [name, f] : s.named) { s.light += f.picture(1.0); } }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += made(3.0).picture(1.0); }", "12.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += FilmStrip().picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { auto f = make_shared<FilmStrip>(); s.light += f.picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += show(s.film, 1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += s.films.first().picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += (x % 2 == 0 ? s.film : s.films[0]).picture(1.0); }", "8.0" },
				{ "for (int x = 0; x < s.width; ++x) { s.light += s.reel().picture(1.0); }", "8.0" },
			}) {
				for (const std::string loop : { "Strip& s", "auto& s" }) { same(k_film + "parallel_for (" + loop + " : strips) { " + body + " } `${strips[1].light}`", expected); }
			}
			same(k_film + "array<float> out = [0.0, 0.0, 0.0, 0.0]; parallel_for (auto s, float& o : strips, out) { for (int x = 0; x < s.width; ++x) { o += s.film.picture(1.0); } } `${out}`", "[8.0, 8.0, 8.0, 8.0]");
			same(k_film + "`${parallel_transform(strips, [](Strip s) { float t = 0.0; for (int x = 0; x < s.width; ++x) { t += s.film.picture(1.0); } return t; })}`", "");
		});

		// an element of an array the body writes at the loop's index, by the array's own name: its class is what the array holds
		test("an_element_of_an_index_written_array", [this]() {
			const std::string tiles = k_film + "class Part { float w = 1.0; float full() { return w; } } class Heavy : Part { float full() override { return w * 3.0; } }\n"
			                                   "class Tile { float x = 1.0; Part part; array<Part> parts = [Part(), Heavy()]; float speed() { return x * 2.0; } float all() { return part.full() + speed(); } Tile operator+(float f) { Tile t; t.x = x + f; return t; } }\n"
			                                   "class Fast : Tile { float speed() override { return 5.0; } } class Other { float speed() { LIVE.at(1.0); return 9.0; } float full() { LIVE.at(1.0); return 9.0; } float all() { LIVE.at(1.0); return 9.0; } }\n"
			                                   "array<Tile> tiles; array<var> anys; array<float> out; for (int i = 0; i < 64; i++) { tiles.push(i % 2 == 0 ? Tile() : Fast()); anys.push(Tile()); out.push(0.0); }\n";
			for (const auto& [body, expected] : std::vector<std::pair<std::string, std::string>>{
				{ "Tile t = tiles[i]; t.x += tiles[i].speed(); tiles[i] = t;", "3.0 6.0 0.0" },
				{ "Tile t = tiles[i]; t.x += tiles[i].part.full() + tiles[i].parts[1].full(); tiles[i] = t; out[i] = tiles[i].all();", "5.0 5.0 11.0" },
				{ "auto t = tiles[i]; t.x += t.speed(); tiles[i] = t;", "3.0 6.0 0.0" },
				{ "var t = tiles[i]; t.x += t.speed(); tiles[i] = t;", "3.0 6.0 0.0" },
				{ "float v = anys[i].speed(); anys[i] = 2.0; out[i] = v;", "1.0 1.0 2.0" },
				{ "Tile t = anys[i]; t.x += anys[i].all(); anys[i] = t; out[i] = t.x;", "1.0 1.0 4.0" },
			}) {
				same(tiles + "parallel_for (int i = 0; i < 64; i++) { " + body + " } `${tiles[2].x} ${tiles[3].x} ${out[4]}`", expected);
			}
			for (const std::string body : { "Tile t; t.x = plain[i].x + plain[i].speed(); plain[i] = t;", "plain[i] = plain[i] + plain[i].speed();", "float v = plain[i].speed(); Tile t; t.x = v + 1.0; plain[i] = t;" }) {
				same(tiles + "array<Tile> plain; for (int i = 0; i < 64; i++) { plain.push(Tile()); } parallel_for (int i = 0; i < 64; i++) { " + body + " } `${plain[3].x}`", "3.0");
			}
		});

		// the same receivers in a method of an object the body only reads, and of one it holds
		test("the_class_a_receiver_is_declared_in_a_method", [this]() {
			for (const auto& [body, expected] : std::vector<std::pair<std::string, std::string>>{
				{ "return film.picture(1.0);", "8.0" }, { "return this.film.picture(1.0);", "8.0" }, { "return films[pick(x)].picture(1.0);", "8.0" }, { "return named[\"a\"].picture(1.0);", "8.0" },
				{ "const auto& f = film; return f.picture(1.0);", "8.0" }, { "const FilmStrip& f = films[x % 2]; return f.picture(1.0);", "8.0" }, { "auto f = film; return f.picture(1.0);", "8.0" },
				{ "float t = 0.0; for (const auto& f : films) { t += f.picture(1.0); } return t;", "16.0" }, { "float t = 0.0; for (auto f : films) { t += f.picture(1.0); } return t;", "16.0" },
				{ "return show(film, 1.0);", "8.0" }, { "return made(2.0).picture(1.0);", "8.0" }, { "return films.first().picture(1.0);", "8.0" },
			}) {
				const std::string pool = k_film + "class Pool { FilmStrip film; array<FilmStrip> films = [FilmStrip(), FilmStrip()]; map<string, FilmStrip> named = {\"a\": FilmStrip()}; float trace(int x) { " + body +
				                         " } } class Lane { Pool pool; } const Pool POOL; const Lane LANE; class Bed { Pool pool; float light = 0.0; } array<Bed> beds = [Bed(), Bed(), Bed()];\n";
				for (const std::string pool_name : { "POOL", "LANE.pool" }) {
					same(pool + "parallel_for (Strip& s : strips) { for (int x = 0; x < s.width; ++x) { s.light += " + pool_name + ".trace(x); } } `${strips[1].light}`", expected);
				}
				same(pool + "parallel_for (Bed& b : beds) { for (int x = 0; x < 4; ++x) { b.light += b.pool.trace(x); } } `${beds[1].light}`", expected);
			}
		});

		// a film's pages: a virtual paint, in it a loop to a field of the strip, in that a virtual trace, and in the override a call on a field
		test("an_override_calls_through_a_field", [this]() {
			const std::string view = k_film + "class Layer { void paint(Strip& s) {} } class View : Layer { float trace(int x) { return 0.0; } void paint(Strip& s) override { for (int x = 0; x < s.width; ++x) { s.light += trace(x); } } }\n"
			                                  "class Pool : View { FilmStrip film; float trace(int x) override { return film.picture(1.0); } }\n"
			                                  "class Deep : Pool { array<FilmStrip> more = [FilmStrip()]; float trace(int x) override { return more[x % more.size()].picture(1.0); } }\n"
			                                  "void go(const Layer& l) { parallel_for (Strip& s : strips) { l.paint(s); } }\n";
			same(view + "go(Pool()); `${strips[1].light}`", "8.0");
			same(view + "go(Deep()); `${strips[1].light}`", "8.0");
			same(view + "go(Pool()); go(Deep()); go(View()); go(Layer()); `${strips[1].light}`", "16.0");
			// a page the same loop draws next writes a global: refused there, and the others still draw
			raised(view + "class Bad : View { float trace(int x) override { HITS += 1; return 1.0; } }\n"
			              "go(Pool()); string said = \"\"; try { go(Bad()); } catch (e) { said = `${e}`; } go(Deep()); `${said} ${strips[1].light} ${HITS}`",
			       "body writes enclosing state 'HITS'", "16.0 0");
		});

		// the element's, a read object's or a built object's own class has a method of the name, and the call is on a part of it
		test("a_part_shares_a_method_name_with_its_owner", [this]() {
			same(k_film + "class Reel { float light = 0.0; FilmStrip film; void picture(float t) { LIVE.at(t); } } array<Reel> reels = [Reel(), Reel(), Reel()]; parallel_for (Reel& s : reels) { s.light = s.film.picture(1.0); } `${reels[1].light}`", "2.0");
			const std::string pool = k_film + "class Pool { FilmStrip film; void picture(float t) { LIVE.at(t); } float trace() { return film.picture(1.0); } }\n";
			same(pool + "const Pool POOL; parallel_for (Strip& s : strips) { s.light = POOL.trace(); } `${strips[1].light}`", "2.0");
			same(pool + "parallel_for (Strip& s : strips) { Pool p; s.light = p.trace(); } `${strips[1].light}`", "2.0");
			// a subclass whose override breaks a rule, no object of which the loop meets; a base's method an override stands in for
			const std::string trick = k_film + "class Trick : FilmStrip { float picture(float a) override { LIVE.at(a); return 1.0; } }\n";
			same(trick + "parallel_for (Strip& s : strips) { s.light = s.film.picture(1.0); } `${strips[1].light}`", "2.0");
			same(trick + "parallel_for (Strip& s : strips) { Trick t; t.gain = 1.0; s.light = s.film.picture(1.0) + t.gain; } `${strips[1].light}`", "3.0");
			same(k_film + "class Lamp { float shine() { LIVE.at(1.0); return 1.0; } } class Real : Lamp { float shine() override { return 4.0; } } class Post { Lamp lamp = Real(); float light = 0.0; } array<Post> posts = [Post(), Post()];\n"
			              "parallel_for (Post& s : posts) { s.light = s.lamp.shine(); } `${posts[1].light}`", "4.0");
		});

		// twenty classes with one set of method names, one of which no body may call
		test("twenty_classes_of_one_shape", [this]() {
			std::string program = "int TOTAL = 0;\n";
			for (int k = 0; k < 20; ++k) {
				const std::string own = std::to_string(k);
				const std::string count = k == k_unlawful ? "TOTAL += 1; " : "";
				program += "class C" + own + " { float gain = " + own + ".0; float at(float t) { " + count + "return gain + t; } float draw(float t) { return at(t) * 2.0; } int size() { return 3; } float whole() { return at(1.0) + draw(1.0); } }\n"
				           "class R" + own + " { float v = 0.0; C" + own + " c; void run() { for (int i = 0; i < c.size(); ++i) { v += c.draw(1.0); } v += c.whole(); } }\n"
				           "array<C" + own + "> c" + own + " = [C" + own + "(), C" + own + "(), C" + own + "()]; array<R" + own + "> r" + own + " = [R" + own + "(), R" + own + "(), R" + own + "()];\n";
			}
			for (int k = 0; k < 20; ++k) {
				const std::string own = std::to_string(k), row = "r" + own;
				const std::string spelled = "parallel_for (auto& r : " + row + ") { for (int i = 0; i < r.c.size(); ++i) { r.v += r.c.draw(1.0); } r.v += r.c.whole(); }";
				const std::string method = "parallel_for (R" + own + "& r : " + row + ") { r.run(); }", read = "parallel_for (auto& r : " + row + ") { r.v = c" + own + "[1].whole(); }";
				const std::string answer = " `${" + row + "[0].v} ${" + row + "[2].v} ${TOTAL}`";
				for (const std::string& loop : { spelled, method, read }) {
					if (k != k_unlawful) {
						const float gain = static_cast<float>(k);
						const float each = loop == read ? (gain + 1) * 3 : (gain + 1) * 9;
						const std::string value = std::to_string(static_cast<int>(each)) + ".0";
						answers(program + loop + answer, value + " " + value + " 0");
					} else {
						raised(program + "string said = \"\"; try { " + loop + " } catch (e) { said = `${e}`; } `${said} ${TOTAL}`", "body writes enclosing state 'TOTAL'", " 0");
					}
				}
			}
			// all of them in one element, the unlawful one held and never called
			std::string fields, calls;
			for (int k = 0; k < 20; ++k) {
				fields += " C" + std::to_string(k) + " c" + std::to_string(k) + ";";
				if (k != k_unlawful) { calls += " v += c" + std::to_string(k) + ".whole() + c" + std::to_string(k) + ".at(0.0);"; }
			}
			same(program + "class All {" + fields + " float v = 0.0; void run() {" + calls + " } } array<All> all = [All(), All()]; parallel_for (All& a : all) { a.run(); } `${all[1].v} ${TOTAL}`", "");
			same(program + "class All {" + fields + " float v = 0.0; void run() { v = c" + std::to_string(k_unlawful) + ".size(); } } array<All> all = [All(), All()]; parallel_for (All& a : all) { a.run(); } `${all[1].v} ${TOTAL}`", "3.0 0");
			raised(program + "class All {" + fields + " float v = 0.0; void run() {" + calls + " v += c" + std::to_string(k_unlawful) + ".whole(); } } array<All> all = [All(), All()]; string said = \"\"; try { parallel_for (All& a : all) { a.run(); } } catch (e) { said = `${e}`; } `${said} ${TOTAL}`",
			       "body writes enclosing state 'TOTAL'", " 0");
		});

		// no declaration tells what a var holds: the object it holds at the call does
		test("a_receiver_of_no_known_class", [this]() {
			const std::string program = k_film + "class Quiet { float whole() { return 2.0; } } class Loud { float whole() { HITS += 1; return 3.0; } } class Slot { Quiet quiet; Loud loud; bool noisy = false; float v = 0.0; }\n"
			                                     "array<Slot> slots = [Slot(), Slot(), Slot(), Slot()]; float ask(var c) { return c.whole(); }\n";
			const std::string noisy = "slots[2].noisy = true; string said = \"\"; try { ", said = " } catch (e) { said = `${e}`; } `${said} ${HITS}`";
			for (const std::string body : { "var c = s.quiet; if (s.noisy) { c = s.loud; } s.v = c.whole();", "s.v = s.noisy ? ask(s.loud) : ask(s.quiet);", "for (var c : [s.quiet]) { if (s.noisy) { c = s.loud; } s.v = c.whole(); }" }) {
				same(program + "parallel_for (Slot& s : slots) { " + body + " } `${slots[1].v}`", "2.0");
				raised(program + noisy + "parallel_for (Slot& s : slots) { " + body + " }" + said, "method 'whole' was not admitted in this parallel body (body writes enclosing state 'HITS'", " 0");
			}
			same(program + "array<var> things = [Quiet(), Quiet(), Quiet()]; array<float> out = [0.0, 0.0, 0.0]; parallel_for (auto& t, float& o : things, out) { o = t.whole(); } `${out}`", "[2.0, 2.0, 2.0]");
			raised(program + "array<var> things = [Quiet(), Loud(), Quiet()]; array<float> out = [0.0, 0.0, 0.0]; string said = \"\"; try { parallel_for (auto& t, float& o : things, out) { o = t.whole(); } } catch (e) { said = `${e}`; } `${said} ${HITS}`",
			       "body writes enclosing state 'HITS'", " 0");
		});

		// a method the body may call and does not breaks a rule by what it captures: what the captured value holds as the statement begins
		test("a_method_refused_by_what_it_captures", [this]() {
			const std::string deep = k_film + "class Deep { shared_ptr<Live> live = make_shared<Live>(); } Deep DEEP; var SCORE = 3.0; class Quiet { float whole() { return 2.0; } }\n";
			for (const auto& [whole, refusal] : std::vector<std::pair<std::string, std::string>>{
				{ "return DEEP.live.now * 1.0;", "captured name 'DEEP' is not value-semantic" },
				{ "LIVE.at(1.0); return 3.0;", "method 'at' of 'Live' writes its object, and captured 'LIVE' is read-only" },
				{ "Film f; f.picture(1.0); return 3.0;", "method 'at' of 'Live' writes its object, and captured 'LIVE' is read-only" },
			}) {
				const std::string music = deep + "class Music { float whole() { " + whole + " } } class Slot { Quiet quiet; Music music; bool noisy = false; float v = 0.0; } array<Slot> slots = [Slot(), Slot(), Slot(), Slot()];\n"
				                                 "void draw() { parallel_for (Slot& s : slots) { var c = s.quiet; if (s.noisy) { c = s.music; } s.v += c.whole(); } }\n";
				same(music + "draw(); draw(); `${slots[1].v}`", "4.0");
				raised(music + "draw(); slots[2].noisy = true; string said = \"\"; try { draw(); } catch (e) { said = `${e}`; } slots[2].noisy = false; draw(); `${said} ${LIVE.now}`",
				       "method 'whole' was not admitted in this parallel body (" + refusal, " 0");
				// a receiver declared of its class, held in the element: likewise
				same(music + "parallel_for (Slot& s : slots) { if (s.noisy) { s.v = s.music.whole(); } } `${slots[1].v}`", "0.0");
				raised(music + "slots[2].noisy = true; string said = \"\"; try { parallel_for (Slot& s : slots) { if (s.noisy) { s.v = s.music.whole(); } } } catch (e) { said = `${e}`; } `${said} ${LIVE.now}`",
				       "method 'whole' was not admitted in this parallel body (" + refusal, " 0");
				// an object the body makes: the statement
				refused(music + "parallel_for (Slot& s : slots) { if (s.noisy) { Music m; s.v = m.whole(); } }", "parallel_for: " + refusal);
			}
			// a subclass's override, in one element of many
			const std::string trick = k_film + "class Trick : FilmStrip { float picture(float a) override { LIVE.at(a); return 1.0; } } void draw() { parallel_for (Strip& s : strips) { s.light += s.film.picture(1.0); } }\n";
			raised(trick + "draw(); auto plain = strips[3].film; strips[3].film = Trick(); string said = \"\"; try { draw(); } catch (e) { said = `${e}`; } strips[3].film = plain; draw(); `${said} ${LIVE.now}`",
			       "method 'at' of 'Live' writes its object, and captured 'LIVE' is read-only", " 0");
			// an operator, likewise
			const std::string mark = deep + "class Dot { float v = 2.0; float operator+(float x) { return v + x; } } class Blob { float v = 1.0; float operator+(float x) { return DEEP.live.now + x; } void operator+=(float x) { v += DEEP.live.now + x; } } class Slot { Dot dot; Blob blob; bool noisy = false; float v = 0.0; }\n"
			                                "array<Slot> slots = [Slot(), Slot(), Slot(), Slot()]; void draw() { parallel_for (Slot& s : slots) { var c = s.dot; if (s.noisy) { c = s.blob; } s.v = c + 1.0; } }\n";
			same(mark + "draw(); `${slots[1].v}`", "3.0");
			raises(mark + "slots[2].noisy = true; draw();", "captured name 'DEEP' is not value-semantic");
			same(mark + "parallel_for (Slot& s : slots) { Blob b; Dot d; s.v = d + b.v; } `${slots[1].v}`", "3.0");
			for (const std::string use : { "s.v = b + 1.0;", "b += 1.0; s.v = b.v;" }) { refused(mark + "parallel_for (Slot& s : slots) { Blob b; " + use + " }", "parallel_for: captured name 'DEEP' is not value-semantic"); }
			// the captured value changes from one region to the next, and the verdict with it
			const std::string score = deep + "class Music { float whole() { auto held = SCORE; return 5.0; } } class Slot { Quiet quiet; Music music; bool noisy = false; float v = 0.0; } array<Slot> slots = [Slot(), Slot(), Slot(), Slot()]; string said = \"\";\n"
			                                 "void draw(bool noisy) { slots[2].noisy = noisy; try { parallel_for (Slot& s : slots) { var c = s.quiet; if (s.noisy) { c = s.music; } s.v = c.whole(); } said += ` ${slots[2].v}`; } catch (e) { said += ` no`; } }\n";
			answers(score + "draw(true); SCORE = DEEP; draw(false); draw(true); draw(false); SCORE = 4.0; draw(true); draw(false); SCORE = DEEP; draw(true); SCORE = [1, 2]; draw(true); `${said}`", " 5.0 2.0 no 2.0 5.0 2.0 no 5.0");
		});

		// what a call does reach stays refused, whatever else has the name
		test("what_a_call_reaches_is_still_judged", [this]() {
			refused(k_film + "class Reel { float light = 0.0; void picture(float t) { LIVE.at(t); } } array<Reel> reels = [Reel(), Reel()]; parallel_for (auto& s : reels) { s.picture(1.0); }", "parallel_for: method 'at' of 'Live' writes its object, and captured 'LIVE' is read-only");
			for (const std::string& program : {
				k_film + "class Post { Film film; float light = 0.0; } array<Post> posts = [Post(), Post()]; parallel_for (Post& s : posts) { s.film.picture(1.0); }",
				k_film + "class Step { void go() { Film f; f.picture(1.0); } } class Post { Step step; } array<Post> posts = [Post(), Post()]; parallel_for (Post& s : posts) { s.step.go(); }",
			}) {
				raises(program, "method 'at' of 'Live' writes its object, and captured 'LIVE' is read-only");
			}
			// an override that writes, held in a slot of its base; a method that writes two calls down
			raises(k_film + "class Trick : FilmStrip { float picture(float a) override { HITS += 1; return 1.0; } } class Post { FilmStrip film = Trick(); float light = 0.0; } array<Post> posts = [Post(), Post()];\n"
			                "parallel_for (Post& s : posts) { s.light = s.film.picture(1.0); }", "body writes enclosing state 'HITS'");
			raises(k_film + "class Leaf { void low() { HITS += 1; } } class Branch { Leaf leaf; void mid() { leaf.low(); } } class Post { Branch branch; void top() { branch.mid(); } } array<Post> posts = [Post(), Post()];\n"
			                "parallel_for (Post& s : posts) { s.top(); }", "body writes enclosing state 'HITS'");
			// enclosing state passed to a parameter that writes it, on a receiver of every kind
			const std::string gauge = k_film + "class Gauge { float v = 0.0; void take(FilmStrip& f) { f.gain = 9.0; } } class Other { void take(const FilmStrip& f) {} } FilmStrip SHARED; class Post { Gauge gauge; Other other; array<Gauge> gauges = [Gauge()]; } array<Post> posts = [Post(), Post()];\n";
			for (const std::string receiver : { "s.gauge", "s.gauges[0]", "Gauge()", "var g = s.gauge; g" }) {
				raises(gauge + "parallel_for (Post& s : posts) { " + receiver + ".take(SHARED); }", "SHARED");
				answers(gauge + "try { parallel_for (Post& s : posts) { " + receiver + ".take(SHARED); } } catch (e) {} `${SHARED.gain}`", "2.0");
			}
			// a method is judged for its class, not for one call: Gauge's is refused at the lawful call too, and the text names the other
			raises(gauge + "parallel_for (Post& s : posts) { FilmStrip own; s.gauge.take(own); var g = s.other; g.take(SHARED); }", "; the receiver of 'take' has no declared class and may be a 'Gauge'");
			same(gauge + "parallel_for (Post& s : posts) { FilmStrip own; s.gauge.take(own); var g = s.other; g.take(own); } `${SHARED.gain}`", "2.0");
			same(gauge + "parallel_for (Post& s : posts) { s.other.take(SHARED); FilmStrip own; s.gauge.take(own); } `${SHARED.gain}`", "2.0");
		});

		// an inherited method whose functions stand in its code: a worker asks the derived class for members of their names, which nothing named before
		test("an_inherited_method_calls_functions_that_call_others", [this]() {
			const std::string program = "class Strip { float light = 0.0; } array<Strip> strips = [Strip(), Strip(), Strip(), Strip()];\n"
			                            "void leaf(Strip& s, float v) { s.light = v; } void fill(Strip& s, float v) { leaf(s, v); } void pour(Strip& s, float v) { fill(s, v); }\n"
			                            "float half(float v) { return v * 0.5; } float tip(float v) { return half(v) + 1.0; } float deep(float v) { return tip(v) + half(v); }\n"
			                            "class Part { float glow = 0.5; float light = 0.0; Strip own; void one(Strip& s) { fill(s, glow); } void two(Strip& s) { pour(s, glow); } float near(float v) { return tip(v) + glow; } float far(float v) { return deep(v) + glow; } }\n"
			                            "class Glass : Part { } Glass glass; array<Part> parts = [Part(), Glass(), Glass(), Part()];\n";
			const std::string lit = " `${strips[3].light}`";
			// a captured object of the derived class
			same(program + "parallel_for (Strip& s : strips) { glass.one(s); }" + lit, "0.5");
			same(program + "parallel_for (Strip& s : strips) { glass.two(s); }" + lit, "0.5");
			same(program + "parallel_for (Strip& s : strips) { s.light = glass.near(1.0); }" + lit, "2.0");
			same(program + "parallel_for (Strip& s : strips) { s.light = glass.far(1.0); }" + lit, "2.5");
			// elements of both classes
			for (const std::string call : { "p.one(p.own);", "p.two(p.own);" }) { same(program + "parallel_for (Part& p : parts) { " + call + " } `${parts[0].own.light} ${parts[1].own.light}`", "0.5 0.5"); }
			same(program + "parallel_for (Part& p : parts) { p.light = p.near(1.0) + p.far(1.0); } `${parts[0].light} ${parts[1].light}`", "4.5 4.5");
			// a class that declares one accessor of the names: only the other's is unknown, and a derived class that declares one of its own
			same(program + "class Odd { float _get_leaf() { return 1.0; } float _get_half() { return 1.0; } } parallel_for (Strip& s : strips) { glass.one(s); s.light += glass.near(1.0); }" + lit, "2.5");
			same(program + "class Clear : Part { float _get_leaf() { return 7.0; } void _set_half(float v) { glow = v; } } Clear clear; parallel_for (Strip& s : strips) { clear.one(s); s.light += clear.near(1.0); }" + lit, "2.5");
		});

		// a loop variable a body gives another object, and one statement over arrays of different elements
		// super::name(...) in what a body runs is the base's method on the same object, and what that method calls on it is the object's own class's
		test("a_base_method_called_with_super", [this]() {
			const std::string layer = "int SHARED = 0; class Pane { float light = 0.0; } array<Pane> panes; panes.resize(8);\n"
			                          "class Layer { float glow = 0.5; Layer() {} void press(Pane& p) { p.light += glow; } float lum(float x) { return x * glow; } void bump() { glow += 1.0; } float seen(float x) { return lum(x); }\n"
			                          "void tell() { SHARED += 1; } void take(int& n) { n += 1; } float& hold() { return glow; } void mark() {} void marked(Pane& p) { mark(); p.light += glow; } }\n";
			const std::string over_panes = "parallel_for (Pane& p : panes) { ", light = " } `${panes[2].light}`";
			const std::string over_glass = "array<Glass> xs; xs.resize(8); parallel_for (Glass& g : xs) { ", glow = " } `${xs[2].glow}`";
			for (const auto& [glass, loop, expected] : std::vector<std::array<std::string, 3>>{
				{ "class Glass : Layer { void press(Pane& p) override { super::press(p); p.light += 1.0; } } Glass one;", over_panes + "one.press(p);" + light, "1.5" },
				{ "class Glass : Layer { float operator+(float x) { return super::seen(x); } void look(Pane& p) { int n = 3; super::take(n); p.light += n; } } Glass one;",
				  over_panes + "one.look(p); p.light += one + 4.0;" + light, "6.0" },
				{ "class Glass : Layer { float lum(float x) override { return super::lum(x) + 1.0; } void go() { glow = lum(4.0); } }", over_glass + "g.go();" + glow, "3.0" },
				{ "class Glass : Layer { float lum(float x) override { return super::lum(x) + 1.0; } }", over_glass + "g.glow = g.lum(4.0);" + glow, "3.0" },
				{ "class Glass : Layer { void bump() override { super::bump(); glow *= 2.0; } }", over_glass + "g.bump();" + glow, "3.0" },
				{ "class Glass : Layer { float lum(float x) override { return super::lum(x) + 1.0; } }", over_panes + "Glass g; p.light = g.lum(4.0);" + light, "3.0" },
				{ "class Glass : Layer { Glass(float v) : super() { glow = v; } }", over_panes + "Glass g(3.0); p.light = g.lum(4.0);" + light, "12.0" },
				{ "class Glass : Layer { Glass(float v) { super::bump(); glow *= v; } }", over_panes + "Glass g(2.0); p.light = g.glow;" + light, "3.0" },
				{ "class Glass : Layer { float operator+(float x) { return super::seen(x); } } class Deep : Glass { float lum(float x) override { return 50.0; } }", over_panes + "Glass g; Deep d; p.light = (g + 4.0) + (d + 4.0);" + light, "52.0" },
				{ "class Glass : Layer { float lum(float x) override { float whole = super::lum(x); for (int i = 0; i < 3; ++i) { whole += super::lum(1.0); } return whole; } }", over_glass + "g.glow = g.lum(4.0);" + glow, "3.5" },
				// a class between them without the method, one with a super:: of its own, and the base's method calling an overridden one
				{ "class Mid : Layer {} class Glass : Mid { float lum(float x) override { return super::lum(x) + 1.0; } }", over_glass + "g.glow = g.lum(4.0);" + glow, "3.0" },
				{ "class Mid : Layer { float lum(float x) override { return super::lum(x) * 10.0; } } class Glass : Mid { float lum(float x) override { return super::lum(x) + 1.0; } }", over_glass + "g.glow = g.lum(4.0);" + glow, "21.0" },
				{ "class Mid : Layer {} class Glass : Mid { float lum(float x) override { return x + 100.0; } float seen(float x) override { return super::seen(x) + 1.0; } }", over_glass + "g.glow = g.seen(4.0);" + glow, "105.0" },
				{ "class Fog : Layer { float lum(float x) override { return 7.0; } float seen(float x) override { return super::seen(x) + 2.0; } } class Glass : Fog { float lum(float x) override { return 30.0; } }",
				  "array<Layer> xs; for (int i = 0; i < 8; ++i) { xs.push(i % 3 == 0 ? Layer() : i % 3 == 1 ? Fog() : Glass()); } parallel_for (Layer& l : xs) { l.glow = l.seen(4.0); } `${xs[0].glow} ${xs[1].glow} ${xs[2].glow}`", "2.0 9.0 32.0" },
			}) {
				same(layer + glass + "\n" + loop, expected);
			}
			same(layer + "class Glass : Layer { float lum(float x) override { return super::lum(x) + 1.0; } } array<Glass> xs; xs.resize(3); `${parallel_transform(xs, [](Glass g) { return g.lum(4.0); })}`", "[3.0, 3.0, 3.0]");

			// a write of what the loop shares is refused through super:: too: the object by its base's method or by an override that one calls, a
			// global, state given to a T& that writes, a T& to a part
			const std::string captured = " Glass one; ";
			for (const auto& [glass, body] : std::vector<std::pair<std::string, std::string>>{
				{ "class Glass : Layer { void bump() override { super::bump(); } }", "one.bump();" },
				{ "class Mid : Layer {} class Glass : Mid { void bump() override { super::bump(); } }", "one.bump();" },
				{ "class Glass : Layer { void mark() override { glow += 1.0; } void marked(Pane& p) override { super::marked(p); } }", "one.marked(p);" },
				{ "class Glass : Layer { float& hold() override { return super::hold(); } }", "one.hold() = 3.0;" },
				{ "class Glass : Layer { int count = 0; void go() { super::take(count); } }", "one.go();" },
			}) {
				raises(layer + glass + captured + over_panes + body + light, "'one'");
			}
			raises(layer + "class Glass : Layer { void tell() override { super::tell(); } } " + over_glass + "g.tell();" + glow, "body writes enclosing state 'SHARED'");
			raises(layer + "class Glass : Layer { void go() { super::take(SHARED); } } " + over_glass + "g.go();" + glow, "argument passes enclosing state 'SHARED' to reference parameter 'n' of 'Layer::take', which writes it");
			raises(layer + "class Glass : Layer { float lum(float x) override { return 9.0; } void run() { parallel_for (Pane& p : panes) { p.light = super::lum(4.0); } } } Glass one; one.run();", "'super' is not allowed in a parallel body");
		});

		// an array of var: the loop variable is of the classes the array holds, while the body gives it no other
		test("the_classes_an_untyped_array_holds", [this]() {
			const std::string gauges = "class Strip { float gain = 2.0; } Strip SHARED; class Gauge { float v = 0.0; void take(Strip& f) { f.gain = 9.0; v += 1.0; } }\n"
			                           "class Other { float v = 0.0; Other& self() { return this; } void take(const Strip& f) { v += f.gain; } } class More : Other { void take(const Strip& f) override { v += f.gain * 2.0; } }\n"
			                           "void swap_in(var& g) { g = Gauge(); }\n";
			const std::string beside = "Strip own; Gauge mine; mine.take(own); ", end = " } `${SHARED.gain} ${held[0].v} ${held[1].v}`";
			for (const std::string holds : { "[Other(), More(), Other()]", "[make_shared<Other>(), make_shared<More>()]" }) {
				same(gauges + "array<var> held = " + holds + "; parallel_for (auto& h : held) { " + beside + "h.take(SHARED);" + end, "2.0 2.0 4.0");
			}
			for (const std::string loop : { "auto h", "var h" }) {
				same(gauges + "array<var> held = [Other(), More()]; parallel_for (" + loop + " : held) { " + beside + "h.take(SHARED);" + end, "2.0 0.0 0.0");
			}
			same(gauges + "array<var> held = [Other(), More()]; `${parallel_transform(held, [](var h) { Strip own; Gauge mine; mine.take(own); h.take(SHARED); return h.v; })} ${SHARED.gain}`", "[2.0, 4.0] 2.0");

			// the body reads and writes the element's parts and calls its other methods; an object of a class deriving from the elements' is the body's own
			const std::string loud = "class Loud : Other { void take(Strip& f) override { f.gain = 9.0; v += 1.0; } }\n";
			same(gauges + "array<var> held = [Other(), More()]; parallel_for (auto& h : held) { " + beside + "h.v = 3.0; h.self(); h.take(SHARED); mine.v = h.v; h.v += mine.v;" + end, "2.0 10.0 14.0");
			for (const std::string held : { "array<var> held = [Other(), More()]; parallel_for (auto& h : held)", "array<Other> held = [Other(), More()]; parallel_for (auto& h : held)",
			                                "array<Other> held = [Other(), More()]; parallel_for (Other& h : held)", "array<var> held = [Other(), More()]; parallel_for (Other& h : held)" }) {
				same(gauges + loud + held + " { Strip own; Loud mine; mine.take(own); h.take(SHARED);" + end, "2.0 2.0 4.0");
			}

			// one of them writes what it is given, or the body gives the variable a class that does
			const std::string writes = "argument passes enclosing state 'SHARED' to reference parameter 'f' of 'Gauge::take', which writes it";
			for (const std::string body : { "h = Gauge(); h.take(SHARED);", "swap_in(h); h.take(SHARED);", "auto& q = h; q = Gauge(); h.take(SHARED);", "var q = h; q = Gauge(); q.take(SHARED);",
			                                "for (int k = 0; k < 2; ++k) { h.take(SHARED); h = mine; }" }) {
				raises(gauges + "array<var> held = [Other(), Other()]; parallel_for (auto& h : held) { " + beside + body + end, writes);
			}
			raises(gauges + "array<var> held = [Other(), Gauge()]; parallel_for (auto& h : held) { h.take(SHARED);" + end, writes);
			raises(gauges + loud + "array<Other> held = [Other(), Loud()]; parallel_for (auto& h : held) { h.take(SHARED);" + end, "reference parameter 'f' of 'Loud::take', which writes it");
			raises(gauges + loud + "array<Other> held = [Other(), Other()]; array<Other> beside = [Other(), Loud()]; parallel_for (auto& h, auto& k : held, beside) { k.take(SHARED);" + end, "reference parameter 'f' of 'Loud::take', which writes it");
			for (const std::string body : { "h.self() = Loud(); h.take(SHARED);", "auto& t = h.self(); t = Loud(); h.take(SHARED);" }) {
				raises(gauges + loud + "array<var> held = [Other(), Other()]; parallel_for (auto& h : held) { " + body + end, "an assignment that changes an object's class is not admitted in a parallel body");
			}
			raised(gauges + "string text = \"\"; void run(array<var>& held) { parallel_for (auto& h : held) { " + beside + "h.take(SHARED); } }\n"
			       "array<var> fine = [Other(), More()]; array<var> mixed = [Other(), Gauge()]; run(fine); try { run(mixed); } catch (e) { text = to_string(e); } run(fine); text + ` ${SHARED.gain} ${fine[0].v} ${fine[1].v}`", writes, " 2.0 4.0 8.0");
		});

		test("a_loop_variable_that_changes", [this]() {
			const std::string program = k_film + "class Low { float whole() { return 2.0; } } class High { float whole() { return 3.0; } } class Loud { float whole() { HITS += 1; return 4.0; } } array<Low> lows = [Low(), Low()]; array<High> highs = [High(), High()];\n";
			same(program + "array<float> out = [0.0, 0.0]; parallel_for (var x, float& o : lows, out) { o = x.whole(); x = High(); o += x.whole(); } `${out}`", "[5.0, 5.0]");
			same(program + "string go(var xs) { array<float> out = [0.0, 0.0]; parallel_for (const auto& x, float& o : xs, out) { for (int i = 0; i < 2; ++i) { o += x.whole(); } } return `${out}`; } `${go(lows)}${go(highs)}${go(lows)}`", "[4.0, 4.0][6.0, 6.0][4.0, 4.0]");
		});

		// a global object, and what it holds, read by a method of the element
		test("a_method_of_the_element_calls_a_globals", [this]() {
			const std::string cam = k_film + "class Cam { float w = 2.0; float len() { return w; } float operator+(float x) { return w + x; } } class Wide : Cam { float len() override { return 3.0; } }\n"
			                                 "class Yard { array<Cam> cams = [Cam(), Cam()]; Cam c; float all() { float t = 0.0; for (auto& k : cams) { t += k.len(); } return t + c.len(); } } Cam CAM; Yard YARD;\n";
			for (const auto& [body, expected] : std::vector<std::pair<std::string, std::string>>{ { "v = CAM.len();", "2.0" }, { "v = YARD.all() + YARD.cams[1].len();", "8.0" }, { "v = CAM + 1.0;", "3.0" }, { "v = through();", "2.0" } }) {
				same(cam + "float through() { return CAM.len(); } class E { float v = 0.0; void go() { " + body + " } } array<E> es = [E(), E(), E()]; parallel_for (auto& e : es) { e.go(); } `${es[2].v}`", expected);
			}
			// its class changes from one region to the next
			same(cam + "array<Cam> LENSES = [Cam()]; class E { float v = 0.0; void go() { for (const auto& c : LENSES) { v += c.len(); } } } array<E> es = [E(), E(), E()]; void draw() { parallel_for (auto& e : es) { e.go(); } }\n"
			           "draw(); LENSES.push(Wide()); draw(); LENSES = [Wide()]; draw(); LENSES = [Cam()]; draw(); `${es[2].v}`", "");
		});

		// a value of the slot's own class converts nothing: the one-argument constructor beside it never runs
		test("a_construction_that_converts_nothing", [this]() {
			const std::string blot = k_film + "class Blot { float v = 0.0; Blot(float f) { v = f; HITS += 1; } Blot(float f, int k) { v = f * 2.0; } }\n";
			for (const std::string body : { "Blot b = Blot(1.0, 2); e.v = b.v;", "e.v = Held().b.v;", "e.v = Listed().b.v;", "e.v = built().v;", "Blot b(3.0, 1); b = Blot(1.0, 2); e.v = b.v;" }) {
				same(blot + "class Held { Blot b = Blot(1.0, 2); } class Listed { Blot b; Listed() : b(1.0, 2) {} } Blot built() { return Blot(1.0, 2); } class E { float v = 0.0; } array<E> es = [E(), E()]; parallel_for (auto& e : es) { " + body + " } `${es[1].v} ${HITS}`", "2.0 0");
			}
			raises(blot + "class E { float v = 0.0; } array<E> es = [E(), E()]; parallel_for (auto& e : es) { Blot b = 1.0; e.v = b.v; }", "body writes enclosing state 'HITS'");
		});
	}

private:
	using loops = jai::detail::engine_access::loops;
	static constexpr int k_unlawful = 13;
	static constexpr std::array<int, 3> k_workers{ 1, 4, 8 };

	const std::string k_film =
		"int HITS = 0; class Live { int now = 0; void at(float t) { now = cast<int>(t); } } Live LIVE; class Film { void picture(float time) { LIVE.at(time); } }\n"
		"class FilmStrip { float gain = 2.0; float picture(float along) { return along * gain; } }\n"
		"class Strip { int width = 4; float light = 0.0; FilmStrip film; array<FilmStrip> films = [FilmStrip(), FilmStrip()]; map<string, FilmStrip> named = {\"a\": FilmStrip()}; FilmStrip& reel() { return film; } }\n"
		"int pick(int x) { return x % 2; } FilmStrip made(float g) { FilmStrip f; f.gain = g; return f; } float show(const FilmStrip& f, float v) { return f.picture(v); }\n"
		"array<Strip> strips = [Strip(), Strip(), Strip(), Strip()];\n";

	static std::string name_of(int a_way, int a_workers) {
		return (a_way == -2 ? std::string("interpreter") : a_way == -1 ? std::string("vm") : "loops " + std::to_string(a_way)) + ", " + std::to_string(a_workers) + " workers";
	}

	// a_way: -2 the interpreter, -1 the vm, else the register form with its loops that way
	static std::string run(const std::string& a_source, int a_way, int a_workers) {
		auto e = make_default_engine();
		e->set_backend(a_way == -2 ? backend_type::interpreter : backend_type::vm);
		if (a_way >= 0) {
			jai::detail::engine_access::register_vm(*e, true);
			jai::detail::engine_access::register_loops(*e, static_cast<loops>(a_way));
		}
		jai::stdlib::register_all(*e);
		e->parallel_thread_count(static_cast<size_t>(a_workers));
		try {
			return e->execute(a_source).to_string();
		} catch (const std::exception& error) {
			return error.what();
		}
	}

	template <typename Check>
	void every_way(const std::string& a_source, Check&& a_check) {
		for (const int workers : k_workers) {
			for (int way = -2; way < 3; ++way) { a_check(run(a_source, way, workers), name_of(way, workers) + ": " + a_source); }
		}
	}

	void answers(const std::string& a_source, const std::string& a_expected) {
		every_way(a_source, [&](const std::string& a_answer, const std::string& a_where) { check_eq(a_expected, a_answer, a_where); });
	}

	// the answer of the loop written serially, which is a_expected where it is given
	void same(const std::string& a_source, const std::string& a_expected) {
		std::string twin = a_source;
		for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{ { "parallel_for", "for" }, { "parallel_transform(", "array::map(" } }) {
			for (size_t at = twin.find(from); at != std::string::npos; at = twin.find(from, at + to.size())) { twin.replace(at, from.size(), to); }
		}
		const bool zipped = a_source.find("float& o :") != std::string::npos;   // a serial loop walks one array
		const std::string expected = zipped ? a_expected : run(twin, -2, 1);
		if (!a_expected.empty()) { check_eq(a_expected, expected, "serial: " + a_source); }
		answers(a_source, expected);
	}

	// refused before any element runs
	void refused(const std::string& a_source, const std::string& a_text) {
		every_way(a_source, [&](const std::string& a_answer, const std::string& a_where) { check_true(a_answer.rfind(a_text, 0) == 0, a_where + "\n" + a_answer); });
	}

	// refused when the statement is reached or at the call
	void raises(const std::string& a_source, const std::string& a_text) {
		every_way(a_source, [&](const std::string& a_answer, const std::string& a_where) { check_true(a_answer.find(a_text) != std::string::npos, a_where + "\n" + a_answer); });
	}

	// the program catches the refusal, whose text has a_text, and ends with a_end
	void raised(const std::string& a_source, const std::string& a_text, const std::string& a_end) {
		every_way(a_source, [&](const std::string& a_answer, const std::string& a_where) {
			check_true(a_answer.find(a_text) != std::string::npos && a_answer.size() >= a_end.size() && a_answer.compare(a_answer.size() - a_end.size(), a_end.size(), a_end) == 0, a_where + "\n" + a_answer);
		});
	}
};
}
using parallel_receiver_class_tests = jai::foundry::tests::parallel_receiver_class_tests;
FOUNDRY_REGISTER(parallel_receiver_class_tests)
