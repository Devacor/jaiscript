// Method bodies and method calls in the typed tier, piece by piece toward a game object's update end to end: each test runs on the interpreter,
// the vm and the vm-reference backend, with type proofs on and off, and checks the listing where a piece promises a shape.
#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <string>

using namespace jai;
using namespace jai::foundry;

namespace jai::foundry::tests {

class method_program_tests : public suite {
public:
	method_program_tests() : suite("Method Programs") {}

	enum class which { interp, vm, vm_reference };

	static std::string run(which w, bool proofs, const std::string& script) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (!proofs) { e->type_proofs(false); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		try { return e->execute(script).to_string(); }
		catch (const std::exception& ex) { return std::string("throw:") + ex.what(); }
	}

	void all(const std::string& script, const std::string& expected, const std::string& label) {
		check_eq(expected, run(which::interp, true, script), label + ": interpreter");
		check_eq(expected, run(which::vm, true, script), label + ": vm");
		check_eq(expected, run(which::vm_reference, true, script), label + ": vm-reference");
		check_eq(expected, run(which::interp, false, script), label + ": interpreter, no proofs");
		check_eq(expected, run(which::vm, false, script), label + ": vm, no proofs");
		if (!engine::miss_injection_available()) { return; }
		for (uint32_t every = 1; every <= 5; ++every) {
			auto e = jai::foundry::make_default_engine(); e->set_backend(backend_type::vm); e->cells_miss_every(every); e->execution_budget(0); stdlib::register_all(*e);
			std::string got;
			try { got = e->execute(script).to_string(); } catch (const std::exception& ex) { got = std::string("throw:") + ex.what(); }
			check_eq(expected, got, label + ": a miss at every " + std::to_string(every));
		}
	}

	// a called function whose leaf the inliner grafted (leaf's body inside work's loop): work stays a call, its recursion keeps it from
	// grafting into drive
	static constexpr const char* k_grafted_leaf = R"(
int leaf(int v) { return (v * 3 + 1) & 1023; }
int work(int k) {
	if (k < 0) { return work(k + 1) + 1; }
	int a = k;
	int s = 0;
	for (int i = 0; i < 4; ++i) { s += leaf(a + i); a = a * 5 + 1; }
	return s;
}
int drive(int n) { int t = 0; for (int j = 0; j < n; ++j) { t += work(j); } return t; }
drive(60);
)";
	// a method's program with a leaf whose callee name its class takes no member of (the leaf's guard reads it as the program's on the
	// receiver's layout): outer's loop enters step raw on its own receiver
	static constexpr const char* k_grafted_method_leaf = R"(
int leaf(int v) { return (v * 3 + 1) & 1023; }
class E {
	int x = 100;
	int y = 200;
	int vx = 3;
	int vy = -2;
	int hp = 50;
	int outer(int n) { int t = 0; for (int j = 0; j < n; ++j) { t += step(j, 300); } return t; }
	int step(int g, int px) {
		if (g < 0) { return step(g + 1, px) + 1; }
		int dx = px - x;
		int dy = g - y;
		int d2 = dx * dx + dy * dy;
		x += vx;
		y += vy;
		if (x < 0 || x >= 65536) { vx = -vx; }
		if (y < 0 || y >= 65536) { vy = -vy; }
		if (d2 < 4194304) { hp -= 3; } else if (g % 10 == 0) { --hp; }
		return (d2 & 7) + leaf(g & 15);
	}
}
E EE = E();
`${EE.outer(60)} ${EE.x} ${EE.hp}`;
)";

	static constexpr const char* k_switch_free = R"(
int classify(int k) {
	int r = 0;
	int m = k % 4;
	switch (m) {
		case 0: r = k * 2 + k / 3; break;
		case 1: r = k + 7 - (k & 1); break;
		case 2: r = k - 3; fallthrough;
		case 3: r = r + 11 + k % 5; break;
		default: r = -k; break;
	}
	return r * 3 + 1;
}
int drive(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += classify(i); } return t; }
drive(40);
)";
	static constexpr const char* k_switch_computed = R"(
int classify(int k) {
	int r = 0;
	switch (k % 4) {
		case 0: r = k * 2 + k / 3; break;
		case 1: r = k + 7 - (k & 1); break;
		case 2: r = k - 3; fallthrough;
		case 3: r = r + 11 + k % 5; break;
		default: r = -k; break;
	}
	return r * 3 + 1;
}
int drive(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += classify(i); } return t; }
drive(40);
)";
	static constexpr const char* k_switch_method = R"(
class Unit {
	int kind = 0;
	int x = 10;
	int hp = 30;
	int act(int frame) {
		if (frame < 0) { return act(frame + 1) + 1; }
		int shots = 0;
		switch (kind) {
			case 0: x += 3 + (frame & 1); if (frame % 4 == 0) { kind = 1; } break;
			case 1: x -= 2; hp -= 1 + frame % 2; if (hp < 20) { kind = 2; } break;
			case 2: if (frame % 3 == 0) { shots = 1; } kind = 0; hp += 2; break;
		}
		if (x > 100) { x = 0; }
		return shots + x % 5;
	}
	int run(int n) { int t = 0; for (int f = 0; f < n; ++f) { t += act(f); } return t; }
}
Unit u = Unit();
to_string(u.run(60)) + " " + to_string(u.x) + " " + to_string(u.hp) + " " + to_string(u.kind);
)";
	static constexpr const char* k_switch_returns = R"(
int pick(int k, int w) {
	int m = k & 3;
	switch (m) {
		case 0: return w * 2 + k;
		case 1: if (w > 5) { return w - 5 + k * 3; } break;
		case 2: return w * w + 100 - k;
		default: if (w < 2) { return k * 7 - w; } break;
	}
	return -w + (k ^ w);
}
int drive(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += pick(i, i % 9); } return t; }
drive(50);
)";
	static constexpr const char* k_switch_loop = R"(
int pick(int k, int w) {
	int m = k & 3;
	int s = 0;
	switch (m) {
		case 0: s = w * 2 + k; break;
		case 2: for (int j = 0; j < w % 4; ++j) { s += j; } s = s + 100; break;
		default: s = -w + (k ^ w); break;
	}
	return s;
}
int drive(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += pick(i, i % 9); } return t; }
drive(50);
)";

	static constexpr const char* k_reference_member = R"(
class Mover {
	int x = 0;
	int y = 0;
	int vx = 3;
	int vy = 2;
	int hp = 10;
	int step(int frame, int px, int py) {
		int shots = 0;
		int dx = px - x;
		int dy = py - y;
		int d2 = dx * dx + dy * dy;
		x = x + vx;
		y = y + vy;
		if (x > 100 || x < 0) { vx = -vx; }
		if (y > 100 || y < 0) { vy = -vy; }
		if (d2 < 900 && (frame + hp) % 7 == 0) { shots = 1; hp = hp - 1; }
		return shots;
	}
}
int drive(Mover& m, int frames) {
	int t = 0;
	for (int f = 0; f < frames; ++f) { int s = m.step(f, 40, 60); t += s; }
	return t;
}
Mover a = Mover();
int t = drive(a, 60) + drive(a, 60);
to_string(t) + " " + to_string(a.x) + " " + to_string(a.y) + " " + to_string(a.vx) + " " + to_string(a.hp);
)";
	static constexpr const char* k_element_member = R"(
int deaths = 0;
class Unit {
	int x = 1;
	int y = 2;
	~Unit() { deaths += 1; }
	int poke(int k) {
		int a = x * 3 + k;
		int b = y * 5 - k;
		for (int j = 0; j < 2; ++j) { x += k + j; y += a % 7; }
		act(k);
		return (a + b + x) % 1000003;
	}
	int calm(int k) {
		int a = x * 3 + k;
		int b = y * 5 - k;
		for (int j = 0; j < 2; ++j) { x = x + a % 5 + j; }
		y = y + b % 3;
		if (x > 1000) { x = x - 1000; }
		if (y > 1000) { y = y - 1000; }
		return (a + b) % 1000003;
	}
}
array<Unit> pool;
int mode = 0;
int act(int k) {
	if (mode == 1 && k == 2) { pool.clear(); }
	if (mode == 2 && k == 2 && pool.size() < 50) { for (int q = 0; q < 40; ++q) { pool.push(Unit()); } }
	if (mode == 3 && k == 2 && pool.size() > 1) { pool.erase(0); }
	return 0;
}
int pokes(int m) {
	mode = m;
	pool.clear(); for (int q = 0; q < 3; ++q) { pool.push(Unit()); }
	int t = 0;
	for (int i = 0; i < 4; ++i) { for (Unit& u : pool) { int k = i * 2; t += u.poke(k); } }
	return t;
}
int calms(int n) {
	pool.clear(); for (int q = 0; q < 5; ++q) { pool.push(Unit()); }
	int t = 0;
	for (int i = 0; i < n; ++i) { for (Unit& u : pool) { int k = i * 2; int s = u.calm(k); t += s; } }
	return t;
}
string out = "";
for (int m = 0; m <= 3; ++m) { deaths = 0; int p = pokes(m); out = out + to_string(m) + ":" + to_string(p) + "," + to_string(pool.size()) + "," + to_string(deaths) + " "; }
out = out + "calm:" + to_string(calms(40));
out;
)";
	static constexpr const char* k_slot_argument = R"(
class Unit {
	int x = 1;
	int y = 2;
	int calm(int k) {
		int a = x * 3 + k;
		int b = y * 5 - k;
		for (int j = 0; j < 2; ++j) { x = x + a % 5 + j; }
		y = y + b % 3;
		if (x > 1000) { x = x - 1000; }
		if (y > 1000) { y = y - 1000; }
		return (a + b) % 1000003;
	}
}
array<Unit> pool;
for (int q = 0; q < 5; ++q) { pool.push(Unit()); }
int t = 0;
for (int i = 0; i < 40; ++i) { for (Unit& u : pool) { int s = u.calm(i); t += s; } }
to_string(t) + " " + to_string(pool[2].x) + " " + to_string(pool[4].y);
)";
	static constexpr const char* k_member_shapes = R"(
int G = 3;
class Acc {
	int n = 0;
	int add(int k) {
		if (k < 0) { return add(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { n += k + j; }
		return n % 97;
	}
	int mix(int k) {
		int a = n + k;
		for (int j = 0; j < 3; ++j) { a = a * 3 + j; a = a % 10007; n += a & 7; }
		a = a ^ (k * 13); a = a % 997; n = n % 100003;
		a = a + n * 2; a = a % 1009; n += a % 5;
		a = a * 7 + 3; a = a % 3001; n += a % 3;
		a = a - k; a = a % 211; n = n % 50021;
		a = (a * 3 + 0) % 1009; n += a & 1;
		a = (a * 4 + 1) % 1011; n += a & 2;
		a = (a * 5 + 2) % 1013; n += a & 3;
		a = (a * 6 + 3) % 1015; n += a & 4;
		a = (a * 7 + 4) % 1017; n += a & 5;
		a = (a * 8 + 5) % 1019; n += a & 6;
		a = (a * 9 + 6) % 1021; n += a & 7;
		a = (a * 10 + 7) % 1023; n += a & 1;
		a = (a * 11 + 8) % 1025; n += a & 2;
		a = (a * 12 + 9) % 1027; n += a & 3;
		a = (a * 13 + 10) % 1029; n += a & 4;
		a = (a * 14 + 11) % 1031; n += a & 5;
		a = (a * 15 + 12) % 1033; n += a & 6;
		a = (a * 16 + 13) % 1035; n += a & 7;
		a = (a * 17 + 14) % 1037; n += a & 1;
		a = (a * 18 + 15) % 1039; n += a & 2;
		a = (a * 19 + 16) % 1041; n += a & 3;
		a = (a * 20 + 17) % 1043; n += a & 4;
		a = (a * 21 + 18) % 1045; n += a & 5;
		a = (a * 22 + 19) % 1047; n += a & 6;
		a = (a * 23 + 20) % 1049; n += a & 7;
		a = (a * 24 + 21) % 1051; n += a & 1;
		a = (a * 25 + 22) % 1053; n += a & 2;
		a = (a * 26 + 23) % 1055; n += a & 3;
		a = (a * 27 + 24) % 1057; n += a & 4;
		a = (a * 28 + 25) % 1059; n += a & 5;
		a = (a * 29 + 26) % 1061; n += a & 6;
		a = (a * 30 + 27) % 1063; n += a & 7;
		a = (a * 31 + 28) % 1065; n += a & 1;
		a = (a * 32 + 29) % 1067; n += a & 2;
		a = (a * 33 + 30) % 1069; n += a & 3;
		a = (a * 34 + 31) % 1071; n += a & 4;
		a = (a * 35 + 32) % 1073; n += a & 5;
		a = (a * 36 + 33) % 1075; n += a & 6;
		a = (a * 37 + 34) % 1077; n += a & 7;
		a = (a * 38 + 35) % 1079; n += a & 1;
		a = (a * 39 + 36) % 1081; n += a & 2;
		a = (a * 40 + 37) % 1083; n += a & 3;
		a = (a * 41 + 38) % 1085; n += a & 4;
		a = (a * 42 + 39) % 1087; n += a & 5;
		return a % 89;
	}
	int slow(int k) {
		if (k < 0) { return slow(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { n += k + j + G; }
		return n % 89;
	}
}
int drive(int m) {
	shared_ptr<Acc> a = make_shared<Acc>();
	int t = 0;
	int last = 0;
	for (int i = 0; i < m; ++i) {
		int v = a.add(i);
		t = t + v;
		int i1 = i + 1;
		if (a.add(i1) > 50) { t = t + 1; }
		a.add(2);
		last = a.add(i);
		int z = a.mix(i);
		t = t + z;
	}
	return t * 1000 + last + a.n % 1000;
}
drive(60);
)";
	static constexpr const char* k_member_residual = R"(
class Tagged {
	string tag = "a";
	int n = 0;
	int bump(int k) {
		if (k < 0) { return bump(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { n += k + j; }
		if (tag == "b") { n += 1; }
		return n % 97;
	}
}
int drive(int m) {
	shared_ptr<Tagged> a = make_shared<Tagged>();
	int t = 0;
	for (int i = 0; i < m; ++i) { int w = a.bump(i); t = t + w; }
	return t * 1000 + a.n % 1000;
}
drive(60);
)";
	static constexpr const char* k_member_declined = R"(
int G = 3;
class Acc {
	int n = 0;
	int add(int k) {
		if (k < 0) { return add(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { n += k + j; }
		return n % 97;
	}
	int mix(int k) {
		int a = n + k;
		for (int j = 0; j < 3; ++j) { a = a * 3 + j; a = a % 10007; n += a & 7; }
		a = a ^ (k * 13); a = a % 997; n = n % 100003;
		a = a + n * 2; a = a % 1009; n += a % 5;
		a = a * 7 + 3; a = a % 3001; n += a % 3;
		a = a - k; a = a % 211; n = n % 50021;
		a = (a * 3 + 0) % 1009; n += a & 1;
		a = (a * 4 + 1) % 1011; n += a & 2;
		a = (a * 5 + 2) % 1013; n += a & 3;
		a = (a * 6 + 3) % 1015; n += a & 4;
		a = (a * 7 + 4) % 1017; n += a & 5;
		a = (a * 8 + 5) % 1019; n += a & 6;
		a = (a * 9 + 6) % 1021; n += a & 7;
		a = (a * 10 + 7) % 1023; n += a & 1;
		a = (a * 11 + 8) % 1025; n += a & 2;
		a = (a * 12 + 9) % 1027; n += a & 3;
		a = (a * 13 + 10) % 1029; n += a & 4;
		a = (a * 14 + 11) % 1031; n += a & 5;
		a = (a * 15 + 12) % 1033; n += a & 6;
		a = (a * 16 + 13) % 1035; n += a & 7;
		a = (a * 17 + 14) % 1037; n += a & 1;
		a = (a * 18 + 15) % 1039; n += a & 2;
		a = (a * 19 + 16) % 1041; n += a & 3;
		a = (a * 20 + 17) % 1043; n += a & 4;
		a = (a * 21 + 18) % 1045; n += a & 5;
		a = (a * 22 + 19) % 1047; n += a & 6;
		a = (a * 23 + 20) % 1049; n += a & 7;
		a = (a * 24 + 21) % 1051; n += a & 1;
		a = (a * 25 + 22) % 1053; n += a & 2;
		a = (a * 26 + 23) % 1055; n += a & 3;
		a = (a * 27 + 24) % 1057; n += a & 4;
		a = (a * 28 + 25) % 1059; n += a & 5;
		a = (a * 29 + 26) % 1061; n += a & 6;
		a = (a * 30 + 27) % 1063; n += a & 7;
		a = (a * 31 + 28) % 1065; n += a & 1;
		a = (a * 32 + 29) % 1067; n += a & 2;
		a = (a * 33 + 30) % 1069; n += a & 3;
		a = (a * 34 + 31) % 1071; n += a & 4;
		a = (a * 35 + 32) % 1073; n += a & 5;
		a = (a * 36 + 33) % 1075; n += a & 6;
		a = (a * 37 + 34) % 1077; n += a & 7;
		a = (a * 38 + 35) % 1079; n += a & 1;
		a = (a * 39 + 36) % 1081; n += a & 2;
		a = (a * 40 + 37) % 1083; n += a & 3;
		a = (a * 41 + 38) % 1085; n += a & 4;
		a = (a * 42 + 39) % 1087; n += a & 5;
		return a % 89;
	}
	int slow(int k) {
		if (k < 0) { return slow(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { n += k + j + G; }
		return n % 89;
	}
}
int drive(int m) {
	shared_ptr<Acc> a = make_shared<Acc>();
	int t = 0;
	for (int i = 0; i < m; ++i) { int w = a.slow(i); t = t + w; }
	return t * 1000 + a.n % 1000;
}
drive(60);
)";
	// each mode's call clears or grows the array its receiver lives in, or replaces or drops the handle it came from: a range-for element's call,
	// a reference's to a global and an element reference's (the general form: the checker proves no method through a reference, and a loop
	// takes only a method call a raw entry may take) and a local handle's (raw, the receiver retained: poke calls)
	static constexpr const char* k_member_lifetimes = R"(
int deaths = 0;
class Unit {
	int x = 1;
	~Unit() { deaths += 1; }
	int poke(int k) {
		if (k < 0) { return poke(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { x += k; }
		act(k);
		return x % 1000003;
	}
	int pokeslow(int k) {
		if (k < 0) { return pokeslow(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { x += k + deaths * 0; }
		act(k);
		return x % 1000003;
	}
}
array<shared_ptr<Unit>> pool;
shared_ptr<Unit> g = make_shared<Unit>();
int mode = 0;
int act(int k) {
	if (mode == 1 && k == 2) { pool.clear(); }
	if (mode == 2 && k == 2 && pool.size() < 50) { for (int q = 0; q < 200; ++q) { pool.push(make_shared<Unit>()); } }
	if (mode == 3 && k == 2) { g = make_shared<Unit>(); }
	if (mode == 4 && k == 2) { g = null; }
	return 0;
}
int via_element(int m) {
	pool.clear(); pool.push(make_shared<Unit>()); pool.push(make_shared<Unit>());
	int t = 0;
	for (int i = 0; i < 4; ++i) {
		for (shared_ptr<Unit>& u : pool) { t += u.poke(i); }
	}
	return t;
}
int via_local(int m) {
	pool.clear(); pool.push(make_shared<Unit>());
	shared_ptr<Unit> h = pool[0];
	int t = 0;
	for (int i = 0; i < 4; ++i) { int v = h.poke(i); t = t + v; }
	return t;
}
int via_ref(bool slow) {
	g = make_shared<Unit>();
	shared_ptr<Unit>& h = g;
	int t = 0;
	for (int i = 0; i < 3; ++i) {
		int v = 0;
		if (slow) { v = h.pokeslow(i); } else { v = h.poke(i); }
		t = t + v;
	}
	return t;
}
int via_elemref(int m) {
	pool.clear(); pool.push(make_shared<Unit>()); pool.push(make_shared<Unit>());
	shared_ptr<Unit>& u = pool[1];
	int t = 0;
	for (int i = 0; i < 2; ++i) { int v = u.poke(i); t = t + v; }
	return t;
}
string out = "";
for (int md = 1; md <= 4; ++md) {
	mode = md;
	deaths = 0;
	int a = via_element(0);
	int b = via_local(0);
	int c = via_ref(false);
	int d = via_ref(true);
	int e = via_elemref(0);
	out = out + to_string(md) + ":" + to_string(a) + "," + to_string(b) + "," + to_string(c) + "," + to_string(d) + "," + to_string(e) + "," + to_string(deaths) + " ";
}
out;
)";

	static constexpr const char* k_member_compound = R"(
class Acc {
	int n = 0;
	int add(int k) {
		if (k < 0) { return add(k + 1) + 1; }
		for (int j = 0; j < 2; ++j) { n += k + j; }
		return n % 97;
	}
}
int drive(int m) {
	shared_ptr<Acc> a = make_shared<Acc>();
	int t = 0;
	for (int i = 0; i < m; ++i) {
		t += a.add(i);
		int k = i % 3;
		t -= a.add(k);
	}
	return t * 1000 + a.n % 1000;
}
drive(50);
)";

	static constexpr const char* k_boundary_free = R"(
string note = "";
int f(int k) {
	int t = k * 2;
	for (int j = 0; j < 3; ++j) { t = t + j * k + (t & 7); }
	if (k % 7 == 0) { note = note + to_string(k * 3 + 1) + ","; }
	return t % 1000 + k;
}
int drive(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; }
to_string(drive(100)) + " " + note;
)";
	static constexpr const char* k_boundary_throw = R"(
int made = 0;
int gone = 0;
class Loud { int v = 0; Loud(int a) { v = a; made += 1; } ~Loud() { gone += 1; } }
int risky(Loud l, int k) { if (k == 13) { throw "boom"; } return l.v; }
int g(int k) {
	int t = k;
	for (int j = 0; j < 3; ++j) { t = t + j * k + (t & 5); }
	if (k % 13 == 0) { t = t + risky(Loud(k), k); }
	return t % 997;
}
string drive2(int n) {
	int s = 0;
	string log = "";
	for (int i = 0; i < n; ++i) {
		try { s += g(i); } catch (e) { log = log + "caught " + to_string(i) + ";"; }
	}
	return to_string(s) + " " + log + " " + to_string(made) + "/" + to_string(gone);
}
drive2(40);
)";
	static constexpr const char* k_boundary_coroutine = R"(
string note = "";
coroutine int walk(int n) {
	int t = 0;
	for (int i = 0; i < n; ++i) {
		t = t + i * 3 + (t & 7);
		if (i % 5 == 0) { note = note + to_string(i) + ","; }
		if (i % 4 == 0) { yield t; }
	}
	return t;
}
auto c = walk(20);
int sum = 0;
while (!c.done()) { sum = sum + c.next(); }
to_string(sum) + " " + note;
)";
	static constexpr const char* k_boundary_reload = R"(
string note = "";
int h(int k) {
	int t = k;
	for (int j = 0; j < 3; ++j) { t = t + G * j + (t & 3); }
	if (k == 2) { note = note + to_string(reload(k)) + ";"; }
	t = t + G;
	return t % 1000;
}
int drive3(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += h(i); } return s; }
to_string(drive3(6)) + " " + note;
)";
	// k_boundary_reload on one backend: the unit that declares G is a file the cold statement runs again with `reloaded`
	static std::string run_reload(which w, bool proofs, uint32_t miss_every, const std::string& reloaded) {
		auto e = jai::foundry::make_default_engine();
		e->set_backend(w == which::interp ? backend_type::interpreter : backend_type::vm);
		if (w == which::vm_reference) { e->vm_reference_mode(true); }
		if (!proofs) { e->type_proofs(false); }
		if (miss_every) { e->cells_miss_every(miss_every); }
		e->execution_budget(0);
		stdlib::register_all(*e);
		e->disable(jai::permissions::filesystem);
		const std::string path = "D:/virtual/method_programs/globals.jai";
		engine* raw = e.get();
		e->add_function("reload", [raw, path, reloaded](script_int k) { raw->execute_file_source(path, reloaded); return k; });
		std::string out;
		try {
			e->execute_file_source(path, "int G = 5;");
			out = e->execute(k_boundary_reload).to_string();
		} catch (const std::exception& ex) { out = std::string("throw:") + ex.what(); }
		return out;
	}

	static constexpr const char* k_loop_method_door = R"(
int G = 0;
class E { int x = 100; int vx = 3; int step(int g) { if (g < 0) { return step(g + 1) + 1; } x += vx + G; return x & 7; } }
int outer(int n) { E e = E(); int t = 0; for (int j = 0; j < n; ++j) { int v = e.step(j); t = t + v; } return t; }
to_string(outer(40));
)";

	static constexpr const char* k_window_class = R"(
class Rng { int state = 7; int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; } }
class Mover {
	int x = 0;
	int vx = 3;
	int kind = 0;
	int step(Rng& rng, int frame) {
		int shots = 0;
		int dx = 500 - x;
		int dy = frame * 3 - vx;
		int d2 = dx * dx + dy * dy;
		switch (kind) {
			case 0:
				if (frame % 4 == 0) { int r = rng.next(); vx = vx + r % 5 - 2; }
				x += vx;
				break;
			case 1:
				x -= vx;
				shots = 1;
				break;
			default:
				x += 1;
				break;
		}
		if (x > 1000) { x = x - 1000; }
		if (d2 < 250000) { shots += 2; } else if (frame % 10 == 0) { shots -= 1; }
		return shots;
	}
}
Rng rng = Rng();
array<shared_ptr<Mover>> ms = [];
for (int i = 0; i < 6; ++i) { shared_ptr<Mover> m = make_shared<Mover>(); m.kind = i % 3; ms.push(m); }
int s = 0;
for (int f = 0; f < 40; ++f) { for (shared_ptr<Mover>& m : ms) { s += m.step(rng, f); } }
string out = to_string(s) + " " + to_string(rng.state);
for (shared_ptr<Mover>& m : ms) { out = out + " " + to_string(m.x); }
out;
)";
	static constexpr const char* k_window_scalar = R"(
class Rng { int state = 7; int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; } }
int g1(Rng& rng, int k) {
	int t = k * 3; int u = t + 7; int v = u * u - t; int w = v % 13 + u;
	for (int q = 0; q < 3; ++q) { t = t + q * k; }
	int x = w * 5 - v; int y = x + w * 2; int z = y % 17 + x;
	int r = rng.next();
	int p1 = z * 3 + y; int p2 = p1 - x * 2; int p3 = p2 % 11 + p1; int p4 = p3 * 7 - p2; int p5 = p4 + p3 * 3;
	return z + t + p5 + r;
}
int h1(int& acc, int k) {
	int t = k * 3; int u = t + 7; int v = u * u - t; int w = v % 13 + u;
	for (int q = 0; q < 3; ++q) { t = t + q * k; }
	int x = w * 5 - v; int y = x + w * 2; int z = y % 17 + x;
	acc += t;
	int p1 = z * 3 + y; int p2 = p1 - x * 2; int p3 = p2 % 11 + p1; int p4 = p3 * 7 - p2; int p5 = p4 + p3 * 3;
	return z + t + p5;
}
Rng rng = Rng(); int g = 0; int s = 0;
for (int i = 0; i < 30; ++i) { s += g1(rng, i) + h1(g, i); }
to_string(s + g);
)";
	static constexpr const char* k_window_branch_loop = R"(
int GV0 = 3; int GV1 = 4;
int f(array<int>& out, int k) {
	int t = k + GV0 + GV1;
	if (k % 4 == 0) { for (int i = 0; i < 4; ++i) { t = t * 3 + k; t = t - (t >> 3); } }
	t = t * 3 + k; t = t - (t >> 3);
	return t & 1023;
}
array<int> out = [0];
int s = 0;
for (int j = 0; j < 40; ++j) { s += f(out, j); }
to_string(s);
)";
	static constexpr const char* k_window_doors = R"(
int h(int v) { try { return v - (v >> 2) + 1; } catch (e) { return 0; } }
int f1(array<int>& out, int k) {
	int t = k;
	for (int i = 0; i < 4; ++i) { t = t * 3 + i; t = t + h(t + 1); t = t - (t >> 3); }
	return t & 1023;
}
int f2(array<int>& out, int k) {
	int t = k;
	for (int i = 0; i < 4; ++i) { t = t * 3 + i; t = t + h(t + 1); t = t + h(t + 2); t = t - (t >> 3); }
	return t & 1023;
}
array<int> out = [0];
int s = 0;
for (int j = 0; j < 40; ++j) { s += f1(out, j) + 2 * f2(out, j); }
to_string(s);
)";
	static constexpr const char* k_window_loop = R"(
class Rng { int state = 7; int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; } }
class Mover {
	int x = 0;
	int vx = 3;
	int sweep(Rng& rng, int frame) {
		int t = 0;
		for (int q = 0; q < 4; ++q) { t = t + (x + q * vx) % 7; x = x + vx - q; }
		if (frame % 5 == 0) { int r = rng.next(); vx = vx + r % 3 - 1; }
		if (x > 1000) { x = x - 1000; }
		return t;
	}
}
Rng rng = Rng();
array<shared_ptr<Mover>> ms = [];
for (int i = 0; i < 6; ++i) { shared_ptr<Mover> m = make_shared<Mover>(); m.vx = i + 1; ms.push(m); }
int s = 0;
for (int f = 0; f < 40; ++f) { for (shared_ptr<Mover>& m : ms) { s += m.sweep(rng, f); } }
string out = to_string(s) + " " + to_string(rng.state);
for (shared_ptr<Mover>& m : ms) { out = out + " " + to_string(m.x); }
out;
)";

	static constexpr const char* k_window_raw_method_first = R"(
class Rng { int s = 7; int next() { s = (s * 1103515245 + 12345) % 2147483648; return s / 65536; } }
int roll(Rng& r, int k) {
	int t = k;
	for (int q = 0; q < 3; ++q) { t = t * 3 + q; t = t - (t >> 3); }
	int x = r.next();
	return (t + x) & 1023;
}
class M { int x = 0; int touch(Rng& r, int k) { if (k < 0) { return touch(r, k + 1); } x = x + 1; return k & 3; } }
int run(int n) {
	M m; Rng rng; int s = 0;
	for (int i = 0; i < n; ++i) { int a = roll(rng, i); int b = m.touch(rng, i); s += a + b; }
	return s + rng.s % 1000 + m.x;
}
to_string(run(600));
)";
	static constexpr const char* k_window_raw_ticked = R"(
class Rng { int s = 7; int next() { s = (s * 1103515245 + 12345) % 2147483648; return s / 65536; } }
int roll(Rng& r, int k) {
	int t = k;
	for (int q = 0; q < 3; ++q) { t = t * 3 + q; t = t - (t >> 3); }
	int x = r.next();
	return (t + x) & 1023;
}
int peek(Rng& r, int k) { if (k < 0) { return peek(r, k + 1); } return (k * 7 + 3) & 7; }
int run(int n) {
	Rng rng; int s = 0;
	for (int i = 0; i < n; ++i) { int a = roll(rng, i); int b = peek(rng, i); int c = peek(rng, i); s += a + b + c; }
	return s + rng.s % 1000;
}
to_string(run(4000));
)";
	static constexpr const char* k_window_raw_place_read = R"(
class Rng { int s = 7; int next() { s = (s * 1103515245 + 12345) % 2147483648; return s / 65536; } }
int roll(Rng& r, int k) {
	int t = k;
	for (int q = 0; q < 3; ++q) { t = t * 3 + q; t = t - (t >> 3); }
	int x = r.next();
	return (t + x) & 1023;
}
int peek(Rng& r, int k) { if (k < 0) { return peek(r, k + 1); } return r.s & 7; }
int run(int n) {
	Rng rng; int s = 0;
	for (int i = 0; i < n; ++i) { int a = roll(rng, i); int b = peek(rng, i); s += a + b; }
	return s + rng.s % 1000;
}
to_string(run(600));
)";
	static constexpr const char* k_window_raw_place_declared = R"(
class Rng { int s = 7; int next() { s = (s * 1103515245 + 12345) % 2147483648; return s / 65536; } }
int roll(Rng& r, int k) {
	int t = k;
	for (int q = 0; q < 3; ++q) { t = t * 3 + q; t = t - (t >> 3); }
	int x = r.next();
	return (t + x) & 1023;
}
int fill(Rng& r, int k) { if (k < 0) { return fill(r, k + 1); } Rng& q = r; return q.next() & 7; }
int run(int n) {
	Rng rng; int s = 0;
	for (int i = 0; i < n; ++i) { int a = roll(rng, i); int b = fill(rng, i); s += a + b; }
	return s + rng.s % 1000;
}
to_string(run(600));
)";
	static constexpr const char* k_window_raw_place_relayed = R"(
class Rng { int s = 7; int next() { s = (s * 1103515245 + 12345) % 2147483648; return s / 65536; } }
int roll(Rng& r, int k) {
	int t = k;
	for (int q = 0; q < 3; ++q) { t = t * 3 + q; t = t - (t >> 3); }
	int x = r.next();
	return (t + x) & 1023;
}
int deep(Rng& r, int k, int extra = 0) { if (k < 0) { return deep(r, k + 1); } return (r.next() + extra) & 7; }
int relay(Rng& r, int k) { if (k < 0) { return relay(r, k + 1); } return deep(r, k); }
int run(int n) {
	Rng rng; int s = 0;
	for (int i = 0; i < n; ++i) { int a = roll(rng, i); int b = relay(rng, i); s += a + b; }
	return s + rng.s % 1000;
}
to_string(run(600));
)";
	static constexpr const char* k_field_partner = R"(
class Rng { int state = 7; int next() { state = (state * 1103515245 + 12345) & 0x7FFFFFFF; return state >> 16; } }
class Mover {
	int x = 0;
	int vx = 3;
	int kind = 0;
	shared_ptr<Rng> rng;
	int bump() { vx = vx + 100; return 1; }
	int step(int frame) {
		int shots = 0;
		int dx = 500 - x;
		int dy = frame * 3 - vx;
		int d2 = dx * dx + dy * dy;
		switch (kind) {
			case 0:
				if (frame % 4 == 0) { vx = vx + rng.next() % 5 - 2; }
				x += vx;
				break;
			case 1:
				x -= vx;
				shots = vx + bump() * 2 - 100;
				vx = vx - 100;
				break;
			default:
				x += 1;
				break;
		}
		if (x > 1000) { x = x - 1000; }
		if (d2 < 250000) { shots += 2; } else if (frame % 10 == 0) { shots -= 1; }
		return shots;
	}
}
shared_ptr<Rng> rng = make_shared<Rng>();
array<shared_ptr<Mover>> ms = [];
for (int i = 0; i < 6; ++i) { shared_ptr<Mover> m = make_shared<Mover>(); m.kind = i % 3; m.rng = rng; ms.push(m); }
int s = 0;
for (int f = 0; f < 40; ++f) { for (shared_ptr<Mover>& m : ms) { s += m.step(f); } }
string out = to_string(s) + " " + to_string(rng.state);
for (shared_ptr<Mover>& m : ms) { out = out + " " + to_string(m.x) + "/" + to_string(m.vx); }
out;
)";

	static constexpr const char* k_method_free_raw = R"(
int clampk(int v) {
	if (v < -1000000) { return clampk(v + 1) + 1; }
	int s = v;
	for (int i = 0; i < 3; ++i) { s = (s * 7 + i) % 193 - 96; }
	return s;
}
class E {
	int x = 100;
	int vx = 3;
	int step(int g) {
		if (g < 0) { return step(g + 1) + 1; }
		int t = 0;
		for (int k = 0; k < 4; ++k) { t += clampk(vx + g + k); }
		x += t;
		return x & 7;
	}
}
int outer(int n) { shared_ptr<E> e = make_shared<E>(); int t = 0; for (int j = 0; j < n; ++j) { t += e.step(j); } return t; }
to_string(outer(40));
)";

	static constexpr const char* k_carried_statement = R"(
string log = "";
class C {
	int x = 0;
	int vx = 3;
	int step(int k) {
		int t = k * 2 + vx * 3 - (k & 5) + (vx ^ 2) + (k >> 1) * 7;
		int u = t * t - k + (t & 15) * 3;
		log = log + to_string(k) + ";";
		x += vx + u % 7;
		vx = vx + (t & 3) - 1;
		return t;
	}
	int run(int n) {
		int t = 0;
		for (int i = 0; i < n; ++i) {
			t += i * 3 + (t & 7);
			if (i % 5 == 0) { log = log + to_string(i) + ","; }
			x += vx;
			t += x;
		}
		return t;
	}
}
string drive(int n) {
	shared_ptr<C> c = make_shared<C>();
	int s = 0;
	for (int j = 0; j < n; ++j) { s += c.step(j) + c.run(6); }
	return to_string(s) + " " + to_string(c.x) + " " + log;
}
drive(12);
)";

	static constexpr const char* k_update_shapes = R"(
string trail = "";
int clamp_speed(int v) { return v < -6 ? -6 : v > 6 ? 6 : v; }
int sign(int v) { return v < 0 ? -1 : v > 0 ? 1 : 0; }
class Ent {
	int kind = 0;
	int x = 0;
	int y = 0;
	int vx = 1;
	int vy = -1;
	int hp = 30;
	void bounce() {
		if (x < 0 || x >= 100) { vx = -vx; x = math::max(0, math::min(99, x)); }
		if (y < 0 || y >= 100) { vy = -vy; y = math::max(0, math::min(99, y)); }
	}
	int update(int frame, int px, int py) {
		int dx = px - x;
		int dy = py - y;
		int pad = 0;
		for (int q = 0; q < 2; ++q) { pad += q * dx; }
		if (pad == 123456789) { hp -= 1; }
		switch (kind) {
			case 0:
				if ((frame + hp) % 4 == 0) { trail = trail + "w"; }
				x += vx;
				y += vy;
				bounce();
				break;
			case 1:
				vx = clamp_speed(vx + 2 * sign(dx));
				vy = clamp_speed(vy + 2 * sign(dy));
				if (frame % 8 == 0) { trail = trail + "c"; }
				x = x + vx;
				y += vy;
				bounce();
				break;
			case 2:
				x += vx * 3;
				if (frame % 5 == 0) { trail = trail + "t"; }
				bounce();
				break;
		}
		if (dx * dx + dy * dy < 400) { hp -= 1; }
		return x + y;
	}
}
string drive(int frames) {
	array<Ent> es;
	for (int i = 0; i < 6; ++i) { Ent e; e.kind = i % 3; e.x = i * 15; e.y = 90 - i * 11; e.vx = 3 - i; es.push(e); }
	int s = 0;
	for (int f = 0; f < frames; ++f) { for (Ent& e : es) { s += e.update(f, (f * 37) % 100, (f * 53) % 100); } }
	string out = to_string(s);
	for (Ent& e : es) { out = out + " " + to_string(e.x) + "," + to_string(e.y) + "," + to_string(e.hp); }
	return out + " " + trail;
}
drive(40);
)";

	void forge_tests() override {
		// a switch's cases, a fallthrough, a default, returns from cases, a loop inside a case
		test("a_switch_body", [this]() {
			all(k_switch_free, "3331", "classify's switch");
			all(k_switch_computed, "3331", "classify's switch over a computed subject");
			all(k_switch_returns, "2531", "pick's switch returns from its cases");
			all(k_switch_loop, "2149", "pick's switch runs a loop in a case");
		});
		// a method whose switch reads and writes its receiver's fields, called by a sibling's loop
		test("a_method_switch_body", [this]() {
			all(k_switch_method, "80 70 21 0", "Unit::act's switch over its kind");
		});
		// sibling calls by a bare name and through this; a call of a method a derived class overrides dispatches
		test("a_method_whose_calls_are_its_siblings", [this]() {
			const std::string script = R"(
class M {
	int base = 0;
	int fib(int n) { if (n < 2) { return n + base; } return fib(n - 2) + fib(n - 1); }
	int fibt(int n) { if (n < 2) { return n; } return this.fibt(n - 2) + this.fibt(n - 1); }
	int pick(int n) { return n; }
	int via(int n) { return pick(n) + 1; }
}
class D : M { int pick(int n) override { return 50; } }
M m = M(); M b = M(); b.base = 1; D d = D();
to_string(m.fib(15)) + " " + to_string(b.fib(10)) + " " + to_string(d.fib(15)) + " " + to_string(m.fibt(12)) + " " + to_string(m.via(3)) + " " + to_string(d.via(3));
)";
			all(script, "610 144 610 144 4 51", "sibling calls");
		});
		// a namespace's function called by its qualified and by its bare name from inside it
		test("a_namespace_functions_calls_of_its_own", [this]() {
			const std::string script = R"(
namespace nums {
	int fib(int n) { if (n < 2) { return n; } return fib(n - 2) + fib(n - 1); }
	int fibq(int n) { if (n < 2) { return n; } return nums::fibq(n - 2) + nums::fibq(n - 1); }
	float half(int n) { return n * 0.5; }
	float halves(int n) { if (n < 1) { return 0.0; } return half(n) + halves(n - 1); }
}
to_string(nums::fib(15)) + " " + to_string(nums::fibq(15)) + " " + to_string(nums::halves(10));
)";
			all(script, "610 610 27.5", "namespace functions");
		});
		// a returned ternary is the if / else of two returns it reads as (the ternary converts neither arm); a return conversion stays the return's
		test("a_returned_ternary_over_calls", [this]() {
			const std::string script = R"(
int fibt(int n) { return n < 2 ? n : fibt(n - 2) + fibt(n - 1); }
float mix(int n) { return n < 2 ? n : mix(n - 1) + 0.5; }
int deep(int n) { return n < 1 ? 0 : n < 2 ? 1 : deep(n - 2) + deep(n - 1); }
int clip(var v) { return v > 3.5 ? v : 3; }
string fails() { try { return to_string(clip(4.5)); } catch (err) { return err; } }
to_string(fibt(15)) + " " + to_string(mix(3)) + " " + to_string(deep(15)) + " " + to_string(clip(1.5)) + " " + fails();
)";
			all(script, "610 2.0 610 3 Cannot return float from 'clip' (declared -> int)", "returned ternaries");
		});
		// a declaration, a store, a branch and a statement consume the call of a method on a local handle's object
		test("a_method_call_on_a_local_in_a_loop", [this]() {
			all(k_member_shapes, "5714767", "drive's method calls");
		});
		// the receiver's class differs from call to call
		test("a_method_call_through_a_reference_in_a_loop", [this]() {
			all(k_reference_member, "16 54 32 -3 -6", "drive's calls through Mover&");
		});
		// a method call on an inline array's element through a range-for reference: poke's call clears, grows or erases the array under it
		test("an_inline_elements_method_call_in_a_loop", [this]() {
			all(k_element_member, "0:966,3,3 1:98,0,9 2:21366,83,83 3:405,1,88 calm:91700", "pokes and calms over the pool's elements");
		});
		test("an_outer_loops_counter_is_an_inner_calls_argument", [this]() {
			all(k_slot_argument, "104825 221 81", "calm(i) over the pool's elements");
		});
		test("a_loop_whose_method_reads_a_global", [this]() {
			all(k_member_declined, "2732960", "drive's call of a method that reads a global");
		});
		test("a_loop_whose_method_reads_a_string_field", [this]() {
			all(k_member_residual, "3000600", "drive's call of a method over a string field");
		});
		test("a_compound_over_a_method_calls_result", [this]() {
			all(k_member_compound, "-147352", "drive's compounds over method calls");
		});
		// the cold statement builds a string into a global
		test("a_cold_statement_in_a_typed_function", [this]() {
			all(k_boundary_free, "30542 1,22,43,64,85,106,127,148,169,190,211,232,253,274,295,", "f's cold statement");
		});
		// the temporary the cold statement made is destroyed once, the callee's frame unwinds, and the loop goes on
		test("a_cold_statement_that_throws_unwinds_to_the_callers_try", [this]() {
			all(k_boundary_throw, "3363 caught 13; 4/4", "g's cold statement throws at 13");
		});
		test("a_coroutines_cold_statements_around_its_yield", [this]() {
			all(k_boundary_coroutine, "1529 0,5,10,15,", "walk's cold statements around its yield");
		});
		// the cold statement runs the unit that declares G again: the same kind, another kind, its declarations reordered, G no longer declared
		test("a_reload_from_a_cold_statement_changes_a_global_the_function_reads", [this]() {
			for (const std::string reloaded : { std::string("int G = 40;"), std::string("float G = 2.5;"), std::string("int H = 1; int G = 40;"), std::string("int H = 1;") }) {
				const std::string want = run_reload(which::interp, true, 0, reloaded);
				check_eq(want, run_reload(which::vm, true, 0, reloaded), reloaded + ": vm");
				check_eq(want, run_reload(which::vm_reference, true, 0, reloaded), reloaded + ": vm-reference");
				check_eq(want, run_reload(which::interp, false, 0, reloaded), reloaded + ": interpreter, no proofs");
				check_eq(want, run_reload(which::vm, false, 0, reloaded), reloaded + ": vm, no proofs");
				if (engine::miss_injection_available()) {
					for (uint32_t every = 1; every <= 5; ++every) { check_eq(want, run_reload(which::vm, true, every, reloaded), reloaded + ": a miss at every " + std::to_string(every)); }
				}
			}
		});
		test("a_method_call_in_a_loop_beside_a_cold_statement", [this]() {
			all(k_loop_method_door, "140", "outer's loop calls e.step");
		});
		// a class and an int by reference, in loops, in straight work and under a branch
		test("a_reference_parameter_a_body_writes_through", [this]() {
			all(k_window_class, "380 488910227 200 -120 40 116 -120 40", "step through Rng&");
			all(k_window_loop, "2089 465583831 -60 624 552 440 756 992", "sweep through Rng&");
			all(k_window_scalar, "-6211043", "g1 through Rng&, h1 through int&");
			all(k_window_branch_loop, "8341", "f's loop under a branch");
		});
		test("a_reference_parameter_beside_kept_calls", [this]() {
			all(k_window_doors, "65382", "f1 and f2 call h through its door");
		});
		// a method's first call binds its T& parameter to the caller's local in place as its later calls do
		test("a_methods_first_call_leaves_the_local_unboxed", [this]() {
			all(k_window_raw_method_first, "302817", "roll through Rng& beside m.touch's calls");
		});
		// a call the plain frame declines at a budget tick takes the general push, which binds its T& parameter in place as the plain frame does
		test("a_door_call_past_a_budget_tick_leaves_a_window_local_unboxed", [this]() {
			all(k_window_raw_ticked, "2070964", "roll through Rng& beside peek's door calls");
			auto e = jai::foundry::make_default_engine(); e->set_backend(backend_type::vm); stdlib::register_all(*e);
			check_eq(std::string("2070964"), e->execute(k_window_raw_ticked).to_string(), "under the default budget, whose ticks its calls meet");
		});
		// a field read through a place, at a site's first sight too, reads the referent as a load does
		test("a_field_read_through_a_place_leaves_the_local_unboxed", [this]() {
			all(k_window_raw_place_read, "303417", "roll through Rng& beside peek's field read");
		});
		// a reference declared from a T& parameter that holds a place takes the place on
		test("a_reference_declared_from_a_place_leaves_the_local_unboxed", [this]() {
			all(k_window_raw_place_declared, "322811", "roll through Rng& beside fill's declared reference");
		});
		// a place a frame passes on to a callee its general push binds (deep has a defaulted parameter) stays a place
		test("a_place_passed_on_through_a_general_push_leaves_the_local_unboxed", [this]() {
			all(k_window_raw_place_relayed, "322811", "roll through Rng& beside relay's place passed on to deep");
		});
		// a field read before a method call in one expression: the lift copies the field into a temp ahead of the call, so a call that writes the field
		// leaves the value the expression read
		test("a_field_read_before_a_method_call_is_copied_ahead", [this]() {
			all(k_field_partner, "-7300 488910227 200/2 -120/3 40/3 116/4 -120/3 40/3", "step reads vx before rng.next() and bump()");
		});
		test("a_method_calls_a_free_function_in_its_loop", [this]() {
			all(k_method_free_raw, "136", "step calls clampk in its loop");
		});
		// the statement after a cold one (a string built into a global) is a field compound
		test("a_statement_after_a_cold_one", [this]() {
			all(k_carried_statement, "22388 655 0;0,5,1;0,5,2;0,5,3;0,5,4;0,5,5;0,5,6;0,5,7;0,5,8;0,5,9;0,5,10;0,5,11;0,5,", "x += vx after the cold statement");
		});
		// a cold statement in each arm's if, then a field compound, a field store and a grafted method call
		test("an_update_whose_arms_hold_cold_statements", [this]() {
			all(k_update_shapes, "25038 81,50,27 65,45,26 51,68,25 45,17,25 28,53,27 39,35,27 ctctwwttwwccttwwwttcwcwtwtwcctwtwwttwccwttww", "the arms over 40 frames");
		});
		test("a_called_function_with_a_grafted_leaf", [this]() {
			all(k_grafted_leaf, "92072", "work's grafted leaf");
		});
		test("a_method_with_a_grafted_leaf_on_its_callers_receiver", [this]() {
			all(k_grafted_method_leaf, "1398 280 -130", "step's grafted leaf");
		});
		test("a_receiver_outlives_what_its_call_does", [this]() {
			all(k_member_lifetimes, "1:15,24,11,11,4,5 2:3248,24,11,11,4,407 3:48,24,11,11,4,12 4:48,24,11,11,4,8 ", "each receiver through its call's clear, growth, replacement and drop");
		});
	}
};

} // namespace jai::foundry::tests

using method_program_tests = jai::foundry::tests::method_program_tests;
FOUNDRY_REGISTER(method_program_tests)
