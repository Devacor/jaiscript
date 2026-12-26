#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/debug/controller.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/testing/temporary_directory.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <chrono>
#include <future>
#include <optional>
#include <filesystem>
#include <fstream>
#include <random>

using namespace jai::foundry;

namespace jai::foundry::tests {

// A wait for what must happen fails only past this guard against a hang: it never bounds speed
constexpr auto kHangGuard = std::chrono::minutes(10);
// A register-form twin waits this long for its stop: the stop its vm twin gets, which a frame that never left the register loop would miss
constexpr auto kRegisterFormStopGuard = std::chrono::seconds(60);

// The old connector performed this normalization before its native setter. Keep
// that baseline spelling available while the new source-path entry point is added.
template<typename Controller>
void set_source_breakpoints_for_test(Controller& dbg, const std::string& path, std::vector<int> lines) {
    if constexpr (requires { dbg.set_source_breakpoints(path, lines); }) {
        dbg.set_source_breakpoints(path, std::move(lines));
    } else {
        dbg.set_breakpoints(std::filesystem::weakly_canonical(path).string(), std::move(lines));
    }
}

// BOTH backends carry the statement hook, driven by the one engine-owned
// controller. The core flows run twice — an interpreter engine and a vm engine built
// explicitly (not via the backend-aware make_engine(); the suite is backend-agnostic
// by construction, so it runs identically under --backend=vm).
class debugger_tests : public suite {
public:
    debugger_tests() : suite("Debugger") {}

    // Benchmark engines (one per cost-model configuration), built lazily inside the
    // benchmark lambdas so setup cost stays out of the measured loop.
    std::shared_ptr<jai::engine> bench_eng_;

    // A twin test sets it: its vm engines run function bodies in register form (engine_access::register_vm), and its stops are waited for
    // kRegisterFormStopGuard
    bool register_form_ = false;

    void pre_test() override { bench_eng_.reset(); register_form_ = false; }

    static std::shared_ptr<jai::engine> make_backend_engine(jai::backend_type type, bool registers) {
        auto eng = jai::foundry::make_default_engine();
        eng->set_backend(type);
        if (registers && type == jai::backend_type::vm) { jai::detail::engine_access::register_vm(*eng, true); }
        return eng;
    }
    std::shared_ptr<jai::engine> make_backend_engine(jai::backend_type type) { return make_backend_engine(type, register_form_); }
    std::chrono::steady_clock::duration stop_guard() const { return register_form_ ? std::chrono::steady_clock::duration(kRegisterFormStopGuard) : std::chrono::steady_clock::duration(kHangGuard); }

    // Full core flow: breakpoint -> inspect -> step -> inspect -> resume. Identical
    // DAP-visible behavior expected from both backends.
    void breakpoint_inspect_step_resume(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();

        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        jai::debug::stop_info last;
        dbg.set_on_stopped([&](const jai::debug::stop_info& si) {
            std::lock_guard<std::mutex> lk(m);
            last = si;
            stopped = true;
            cv.notify_all();
        });

        auto wait_for_stop = [&]() -> bool {
            std::unique_lock<std::mutex> lk(m);
            bool got = cv.wait_for(lk, kHangGuard, [&] { return stopped; });
            stopped = false;   // re-arm for the next stop
            return got;
        };

        dbg.set_breakpoints("<script>", {2});
        dbg.set_enabled(true);

        const std::string src =
            "var x = 1;\n"       // line 1
            "var y = 2;\n"       // line 2  (breakpoint: stop BEFORE this runs)
            "var z = x + y;\n";  // line 3

        std::atomic<bool> done{false};
        std::thread script([&] { eng->execute(src); done = true; });

        // --- breakpoint hit at line 2 ---
        check_true(wait_for_stop());
        check_eq(std::string("breakpoint"), last.reason);
        check_eq(2, last.line);
        check_true(dbg.is_paused());

        // inspect on the parked thread: line 1 ran (x==1), line 2 hasn't (y undefined)
        std::promise<int> px;
        dbg.post_command([&] { px.set_value(static_cast<int>(dbg.get_variable("x").as_int())); });
        check_eq(1, px.get_future().get());

        // --- step to line 3 ---
        dbg.step_into();
        check_true(wait_for_stop());
        check_eq(std::string("step"), last.reason);
        check_eq(3, last.line);

        // now line 2 has run: y==2
        std::promise<int> py;
        dbg.post_command([&] { py.set_value(static_cast<int>(dbg.get_variable("y").as_int())); });
        check_eq(2, py.get_future().get());

        // --- resume to completion ---
        dbg.resume();
        script.join();
        check_true(done.load());
        check_eq(static_cast<int64_t>(3), eng->get_variable("z").as_int());
    }

    int breakpoint_hits(jai::backend_type type, const std::string& src, int line) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        bool finished = false;
        dbg.set_on_stopped([&](const jai::debug::stop_info&) { std::lock_guard<std::mutex> lk(m); stopped = true; cv.notify_all(); });
        dbg.set_breakpoints("<script>", {line});
        dbg.set_enabled(true);
        std::thread script([&] { eng->execute(src); std::lock_guard<std::mutex> lk(m); finished = true; cv.notify_all(); });
        int hits = 0;
        for (;;) {
            std::unique_lock<std::mutex> lk(m);
            if (!cv.wait_for(lk, kHangGuard, [&] { return stopped || finished; }) || finished) break;
            stopped = false;
            ++hits;
            lk.unlock();
            dbg.resume();
        }
        dbg.set_enabled(false);
        script.join();
        return hits;
    }

    // A breakpoint on a loop-body line re-fires every iteration (the vm's boundary
    // detector must treat a backward jump into the same statement as a fresh statement).
    void loop_breakpoint_hits_each_iteration(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();

        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        bool finished = false;
        dbg.set_on_stopped([&](const jai::debug::stop_info&) {
            std::lock_guard<std::mutex> lk(m);
            stopped = true;
            cv.notify_all();
        });

        dbg.set_breakpoints("<script>", {3});
        dbg.set_enabled(true);

        const std::string src =
            "auto total = 0;\n"                      // line 1
            "for (auto i = 0; i < 3; i += 1) {\n"    // line 2
            "    total += i;\n"                      // line 3  (breakpoint)
            "}\n";                                   // line 4

        std::thread script([&] {
            eng->execute(src);
            std::lock_guard<std::mutex> lk(m);
            finished = true;
            cv.notify_all();
        });

        int hits = 0;
        for (;;) {
            std::unique_lock<std::mutex> lk(m);
            if (!cv.wait_for(lk, kHangGuard, [&] { return stopped || finished; })) break;
            if (finished) break;
            stopped = false;
            ++hits;
            lk.unlock();
            dbg.resume();
        }
        dbg.set_enabled(false);   // stray stop can never park past this; join is hang-proof
        script.join();
        check_eq(3, hits);
        check_eq(static_cast<int64_t>(3), eng->get_variable("total").as_int());
    }

    // Named frame locals at a stop inside a function: parameters + reached body locals
    // with their live values. Interpreter reads the frame's function AST; the vm
    // reconstructs slot names lazily from the chunk's decl/load/store operands.
    // A stop inside a lambda made in a function over its locals (the vm's converted form): its captures are not frame locals,
    // a read names them through the stop's scope as the environment form does, and a set writes the program scope
    std::string captured_names_at_a_closure_stop(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {5});
        dbg.set_enabled(true);
        const std::string src =
            "function run() -> string {\n"                              // line 1
            "    int r = 5; int c = 1; int s = 10;\n"                   // line 2
            "    var f = [r, c, &s]() -> int {\n"                       // line 3
            "        c = c + 1;\n"                                      // line 4
            "        s = s + r;\n"                                      // line 5 (breakpoint)
            "        return c + s;\n"                                   // line 6
            "    };\n"
            "    return to_string(f()) + \",\" + to_string(s);\n"
            "}\n"
            "auto out = run();\n";
        std::string script_error;
        std::string out;
        std::promise<void> detached;
        std::thread script([&, detached_future = detached.get_future()] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
            // the engine dies on the thread that parsed it: a canary build tags its literals to that thread
            detached_future.wait();
            out = eng->get_variable("out").to_string();
            eng.reset();
        });
        std::string seen = "no stop";
        if (const auto hit = stops.wait()) {
            seen = parked_read(dbg, [&] {
                std::string text = "line " + std::to_string(hit->line) + ";";
                for (const auto& v : dbg.list_locals()) { text += " local " + v.name + "=" + v.value; }
                for (const char* name : {"r", "c", "s"}) {
                    try { text += std::string(" ") + name + "=" + dbg.get_variable(name).to_string(); }
                    catch (const std::exception& e) { text += std::string(" ") + name + ":" + e.what(); }
                }
                dbg.set_variable("r", eng->make_value(7));
                text += " r after set=" + dbg.get_variable("r").to_string();
                return text;
            }).value_or("no read");
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        detached.set_value();
        script.join();
        return seen + " | " + script_error + " | " + out;
    }

    // A debugger that arms while a method's loop is running over its receiver's field (the vm's block holds the field in a cell): the
    // loop notices at its next budget sample and stops at the breakpoint, and a write to the field there is what the loop reads next,
    // so the write ends the loop wherever the stop fell
    std::string field_write_at_a_stop_in_a_methods_loop(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->execution_budget(600.0);   // a budget keeps the 1024-tick sample running: the sync point a running loop notices the debugger at
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        // the fifth pass waits inside the host call until the test has armed the debugger
        std::promise<void> reached, armed;
        eng->add_function("arm", [&reached, armed_future = armed.get_future().share()](int i) -> int {
            if (i == 5) { reached.set_value(); armed_future.wait(); }
            return i;
        });
        const std::string src =
            "class P { int x = 0;\n"                                    // line 1
            "    int run() { int s = 0;\n"                              // line 2
            "        while (x < 500000) {\n"                            // line 3
            "            x += 1;\n"                                     // line 4
            "            int r = arm(x);\n"                             // line 5
            "            s += r & 1;\n"                                 // line 6 (breakpoint, armed while x == 5)
            "        }\n"
            "        return s; } }\n"
            "P p;\n"
            "int spins = p.run();\n"
            "string out = to_string(p.x);\n";
        std::string script_error;
        std::string out;
        std::promise<void> detached;
        std::thread script([&, detached_future = detached.get_future()] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
            detached_future.wait();
            try { out = eng->get_variable("out").to_string(); } catch (const std::exception& e) { out = e.what(); }
            eng.reset();
        });
        std::string seen = "no stop";
        const bool looping = reached.get_future().wait_for(kHangGuard) == std::future_status::ready;
        if (looping) { dbg.set_breakpoints("<script>", {6}); dbg.set_enabled(true); }
        armed.set_value();
        if (const auto hit = looping ? stops.wait() : std::nullopt) {
            seen = parked_read(dbg, [&] {
                try {
                    dbg.evaluate("x = 1000000", 0, jai::debug::evaluation_mode::console);
                    return "line " + std::to_string(hit->line) + "; x after set=" + dbg.evaluate("x", 0, jai::debug::evaluation_mode::console).value;
                } catch (const std::exception& e) { return std::string("the write threw: ") + e.what(); }
            }).value_or("no read");
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        detached.set_value();
        script.join();
        return seen + " | " + script_error + " | " + out;
    }

    void frame_locals_at_breakpoint(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();

        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        dbg.set_on_stopped([&](const jai::debug::stop_info&) {
            std::lock_guard<std::mutex> lk(m);
            stopped = true;
            cv.notify_all();
        });

        dbg.set_breakpoints("<script>", {4});
        dbg.set_enabled(true);

        const std::string src =
            "function calc(int a, int b) -> int {\n"   // line 1
            "    int c = a + b;\n"                     // line 2
            "    int d = c * 2;\n"                     // line 3
            "    return d;\n"                          // line 4  (breakpoint: a,b,c,d live)
            "}\n"
            "auto r = calc(3, 4);\n";                  // line 6

        std::atomic<bool> done{false};
        std::thread script([&] { eng->execute(src); done = true; });

        bool got_stop = false;
        {
            std::unique_lock<std::mutex> lk(m);
            got_stop = cv.wait_for(lk, kHangGuard, [&] { return stopped; });
        }

        // Gather while parked, then ALWAYS release the script thread before asserting —
        // a failed check must never leave a parked thread for the std::thread dtor.
        std::vector<jai::debug::variable_info> locals;
        bool got_locals = false;
        if (got_stop) {
            std::promise<std::vector<jai::debug::variable_info>> pv;
            auto fut = pv.get_future();
            dbg.post_command([&] { pv.set_value(dbg.list_locals()); });
            got_locals = fut.wait_for(kHangGuard) == std::future_status::ready;
            if (got_locals) locals = fut.get();
            dbg.resume();
        }
        dbg.detach();
        script.join();

        check_true(got_stop);
        check_true(got_locals);
        auto value_of = [&](const char* name) -> std::string {
            for (const auto& v : locals) { if (v.name == name) return v.value; }
            return "<missing>";
        };
        check_eq(std::string("3"), value_of("a"));
        check_eq(std::string("4"), value_of("b"));
        check_eq(std::string("7"), value_of("c"));
        check_eq(std::string("14"), value_of("d"));
        check_true(done.load());
        check_eq(static_cast<int64_t>(14), eng->get_variable("r").as_int());
    }

    // A parameter whose ONLY use is a bare compound rhs (`total += bump`) keeps its name
    // at a stop: the vm fuses that op_load away, so naming rides the compound_fused
    // proto's bare rhs operand (the interpreter reads the frame's AST as usual).
    void frame_locals_name_bare_compound_rhs(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();

        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        dbg.set_on_stopped([&](const jai::debug::stop_info&) {
            std::lock_guard<std::mutex> lk(m);
            stopped = true;
            cv.notify_all();
        });

        dbg.set_breakpoints("<script>", {4});
        dbg.set_enabled(true);

        const std::string src =
            "function acc(int seed, int bump) -> int {\n"   // line 1
            "    int total = seed;\n"                       // line 2
            "    total += bump;\n"                          // line 3  (bare compound rhs)
            "    return total;\n"                           // line 4  (breakpoint)
            "}\n"
            "auto r = acc(30, 12);\n";                      // line 6

        std::atomic<bool> done{false};
        std::thread script([&] { eng->execute(src); done = true; });

        bool got_stop = false;
        {
            std::unique_lock<std::mutex> lk(m);
            got_stop = cv.wait_for(lk, kHangGuard, [&] { return stopped; });
        }

        std::vector<jai::debug::variable_info> locals;
        bool got_locals = false;
        if (got_stop) {
            std::promise<std::vector<jai::debug::variable_info>> pv;
            auto fut = pv.get_future();
            dbg.post_command([&] { pv.set_value(dbg.list_locals()); });
            got_locals = fut.wait_for(kHangGuard) == std::future_status::ready;
            if (got_locals) locals = fut.get();
            dbg.resume();
        }
        dbg.detach();
        script.join();

        check_true(got_stop);
        check_true(got_locals);
        auto value_of = [&](const char* name) -> std::string {
            for (const auto& v : locals) { if (v.name == name) return v.value; }
            return "<missing>";
        };
        check_eq(std::string("30"), value_of("seed"));
        check_eq(std::string("12"), value_of("bump"));
        check_eq(std::string("42"), value_of("total"));
        check_true(done.load());
        check_eq(static_cast<int64_t>(42), eng->get_variable("r").as_int());
    }

    // Stops reported on the script thread, waited for one at a time from the driver thread
    struct stop_waiter {
        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        jai::debug::stop_info last;
        std::chrono::steady_clock::duration guard;

        explicit stop_waiter(jai::debug::controller& dbg, std::chrono::steady_clock::duration a_guard = kHangGuard) : guard(a_guard) {
            dbg.set_on_stopped([this](const jai::debug::stop_info& si) {
                std::lock_guard<std::mutex> lk(m);
                last = si;
                stopped = true;
                cv.notify_all();
            });
        }

        // The stop, or nothing when none came before the hang guard
        std::optional<jai::debug::stop_info> wait() {
            std::unique_lock<std::mutex> lk(m);
            if (!cv.wait_for(lk, guard, [&] { return stopped; })) return std::nullopt;
            stopped = false;
            return last;
        }
    };

    // Runs read on the parked script thread and hands back its answer (nothing when the thread never ran it)
    template<typename Read>
    static auto parked_read(jai::debug::controller& dbg, Read read) -> std::optional<decltype(read())> {
        auto answer = std::make_shared<std::promise<decltype(read())>>();
        auto fut = answer->get_future();
        dbg.post_command([answer, read] { answer->set_value(read()); });
        if (fut.wait_for(kHangGuard) != std::future_status::ready) return std::nullopt;
        return fut.get();
    }

    static std::string value_named(const std::vector<jai::debug::variable_info>& vars, const std::string& name) {
        for (const auto& v : vars) { if (v.name == name) return v.value; }
        return "<missing>";
    }

    // The loop head of a sleep-paced frame loop: the driver holds the script there to act between two known iterations, and
    // learns whether a stop or the next iteration came first
    struct paced_loop_gate {
        std::mutex m;
        std::condition_variable cv;
        int64_t ticks = 0;
        bool holding = false;
        bool step = true;          // hold at every tick until released
        bool released = false;
        bool keep_going = true;
        int64_t stops = 0;
        jai::debug::stop_info last;

        bool tick() {
            std::unique_lock<std::mutex> lk(m);
            ++ticks;
            holding = true;
            cv.notify_all();
            cv.wait(lk, [&] { return released || !step; });
            released = false;
            holding = false;
            return keep_going;
        }
        // The tick the script is held at, once it is
        int64_t held() {
            std::unique_lock<std::mutex> lk(m);
            cv.wait_for(lk, kHangGuard, [&] { return holding && !released; });
            return ticks;
        }
        // Lets the held script run on; true when it stopped before reaching its next tick
        bool release_until_stop_or_next_tick() {
            std::unique_lock<std::mutex> lk(m);
            const int64_t at = ticks;
            const int64_t stops_before = stops;
            released = true;
            cv.notify_all();
            cv.wait_for(lk, kHangGuard, [&] { return stops > stops_before || ticks > at; });
            return stops > stops_before;
        }
        void finish() {
            std::lock_guard<std::mutex> lk(m);
            step = false;
            keep_going = false;
            cv.notify_all();
        }
    };

    // A frame loop paced by sleeps runs a few statements between them, far fewer than the 1024 back edges and calls the
    // budget clock samples at: an attach with a breakpoint, and then a pause, made while it runs stop it within the iteration
    void sleep_paced_loop_stops_promptly(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        paced_loop_gate gate;
        dbg.set_on_stopped([&gate](const jai::debug::stop_info& si) {
            std::lock_guard<std::mutex> lk(gate.m);
            gate.last = si;
            ++gate.stops;
            gate.cv.notify_all();
        });
        eng->add_function("tick", [&gate] { return gate.tick(); });

        const std::string src =
            "int frames = 0;\n"                         // line 1
            "bool quit = false;\n"                      // line 2
            "while (!quit && tick()) {\n"               // line 3
            "    sleep(0.02);\n"                        // line 4
            "    frames = frames + 1;\n"                // line 5
            "}\n";
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });

        const int64_t armed_at = gate.held();   // running, no session armed
        dbg.set_breakpoints("<script>", {5});
        dbg.set_enabled(true);
        const bool hit = gate.release_until_stop_or_next_tick();
        jai::debug::stop_info hit_info;
        std::optional<int64_t> frames_at_hit;
        if (hit) {
            hit_info = gate.last;
            frames_at_hit = parked_read(dbg, [&] { return eng->get_variable("frames").as_int(); });
            dbg.clear_breakpoints();
            dbg.resume();
        }

        const int64_t paused_at = gate.held();
        dbg.request_pause();
        const bool pause = gate.release_until_stop_or_next_tick();
        jai::debug::stop_info pause_info;
        std::optional<int64_t> frames_at_pause;
        if (pause) {
            pause_info = gate.last;
            frames_at_pause = parked_read(dbg, [&] {
                dbg.set_variable("quit", eng->make_value(true));
                return eng->get_variable("frames").as_int();
            });
        }
        gate.finish();
        dbg.detach();
        script.join();

        check_eq(std::string(), script_error);
        check_true(hit, "a breakpoint set while a sleep-paced loop runs stops it before the loop comes round again");
        if (hit) {
            check_eq(std::string("breakpoint"), hit_info.reason);
            check_eq(5, hit_info.line);
        }
        check_true(frames_at_hit.has_value() && *frames_at_hit == armed_at - 1, "the stop comes at the sleep after the attach");
        check_true(pause, "a pause while a sleep-paced loop runs stops it before the loop comes round again");
        if (pause) check_eq(std::string("pause"), pause_info.reason);
        check_true(frames_at_pause.has_value() && *frames_at_pause == paused_at - 1, "the pause comes at the sleep after the request");
        check_true(pause && eng->get_variable("quit").as<bool>(), "the paused loop was released through quit");
    }

    // A pause while the script sleeps parks it inside the sleep, at the statement that sleeps; the rest of the sleep runs
    // after the resume
    void pause_wakes_a_sleeping_script(jai::backend_type type) {
        using clock = std::chrono::steady_clock;
        const auto give_up = clock::now() + kHangGuard;
        for (;;) {
            if (pause_wakes_a_sleeping_script_attempt(type)) { return; }
            if (clock::now() > give_up) {
                check_true(false, "no attempt requested its pause before the sleep could end");
                return;
            }
        }
    }

    // False when the pause was requested too late to prove anything (a starved driver thread): the sleep may have ended
    bool pause_wakes_a_sleeping_script_attempt(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_enabled(true);
        // a fixed delay before the pause let a loaded machine pause before line 1 declared done
        std::promise<std::chrono::steady_clock::time_point> declared;
        eng->add_function("declared", [&declared] { declared.set_value(std::chrono::steady_clock::now()); });

        const std::string src =
            "int done = 0; declared();\n"               // line 1
            "sleep(1.5);\n"                             // line 2
            "done = 1;\n";                              // line 3
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        const auto sleep_starts_after = declared.get_future().get();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        dbg.request_pause();
        if (std::chrono::steady_clock::now() - sleep_starts_after > std::chrono::seconds(1)) {
            dbg.detach();
            script.join();
            return false;
        }
        const auto pause = stops.wait();
        std::optional<int64_t> done_at_pause;
        if (pause) {
            done_at_pause = parked_read(dbg, [&] { return eng->get_variable("done").as_int(); });
            dbg.resume();
        }
        dbg.detach();
        script.join();

        check_eq(std::string(), script_error);
        check_true(pause.has_value(), "a pause reaches a sleeping script");
        if (pause) {
            check_eq(std::string("pause"), pause->reason);
            check_eq(2, pause->line);
        }
        check_true(done_at_pause.has_value() && *done_at_pause == 0, "parked inside the sleep, before the next statement");
        check_eq(int64_t(1), eng->get_variable("done").as_int());
        return true;
    }

    // sleep(0) waits for nothing and is the sync point a loop calls: a session armed mid-run takes its breakpoint at the
    // next statement that has one, a pause parks at the sleep(0) itself
    void sleep_zero_is_a_sync_point(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {5}); dbg.set_enabled(true); });
        eng->add_function("arm_pause", [&dbg] { dbg.set_enabled(true); dbg.request_pause(); });
        const std::string src =
            "int at = -1;\n"                            // line 1
            "for (int i = 0; i < 10; ++i) {\n"          // line 2
            "    if (i == 3) { arm_breakpoint(); }\n"   // line 3
            "    sleep(0);\n"                           // line 4
            "    at = i;\n"                             // line 5  (breakpoint)
            "}\n";
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        const auto hit = stops.wait();
        std::optional<int64_t> at_hit;
        if (hit) {
            at_hit = parked_read(dbg, [&] { return eng->get_variable("at").as_int(); });
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        check_eq(std::string(), script_error);
        check_true(hit.has_value(), "the breakpoint armed mid-loop is hit");
        if (hit) { check_eq(5, hit->line); }
        check_true(at_hit.has_value() && *at_hit == 2, "on the iteration that armed it, right after the sleep(0)");

        auto eng2 = make_backend_engine(type);
        eng2->execution_budget(0);
        jai::stdlib::register_all(eng2);
        auto& dbg2 = eng2->debugger();
        stop_waiter stops2(dbg2);
        eng2->add_function("arm_pause", [&dbg2] { dbg2.set_enabled(true); dbg2.request_pause(); });
        const std::string paused_src =
            "int reached = 0;\n"                        // line 1
            "arm_pause();\n"                            // line 2
            "sleep(0);\n"                               // line 3
            "reached = 1;\n";                           // line 4
        std::thread paused([&] {
            try { eng2->execute(paused_src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        const auto pause = stops2.wait();
        std::optional<int64_t> reached_at_pause;
        if (pause) {
            reached_at_pause = parked_read(dbg2, [&] { return eng2->get_variable("reached").as_int(); });
            dbg2.resume();
        }
        dbg2.detach();
        paused.join();
        check_eq(std::string(), script_error);
        check_true(pause.has_value(), "the pause takes effect at the sleep(0)");
        if (pause) {
            check_eq(std::string("pause"), pause->reason);
            check_eq(3, pause->line);
        }
        check_true(reached_at_pause.has_value() && *reached_at_pause == 0, "before the statement after it");
    }

    struct stack_view {
        std::vector<jai::debug::frame_info> frames;
        std::vector<std::vector<jai::debug::variable_info>> locals;
        std::vector<jai::debug::variable_info> globals;
    };

    static stack_view read_stack(jai::debug::controller& dbg) {
        stack_view result;
        result.frames = dbg.list_frames();
        for (size_t i = 0; i < result.frames.size(); ++i) { result.locals.push_back(dbg.list_locals(i)); }
        result.globals = dbg.list_globals();
        return result;
    }

    // The stack at a stop lists every frame innermost first, named and located as an error trace has it, the top level
    // last; each frame has its own locals and the program scope its globals
    void stack_trace_lists_every_frame_with_its_locals(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {4, 13});
        dbg.set_enabled(true);

        const std::string src =
            "int counter = 7;\n"                        // line 1
            "function inner(int a) -> int {\n"          // line 2
            "    int b = a + 1;\n"                      // line 3
            "    return b * 2;\n"                       // line 4  (breakpoint)
            "}\n"                                       // line 5
            "function tick(int n) -> int {\n"           // line 6
            "    int local_tick = n + 10;\n"            // line 7
            "    return inner(local_tick);\n"           // line 8
            "}\n"                                       // line 9
            "auto result = tick(counter);\n"            // line 10
            "{\n"                                       // line 11
            "    int block_local = result + 1;\n"       // line 12
            "    int twice = block_local * 2;\n"        // line 13 (breakpoint, at the top level)
            "}\n";
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });

        const auto nested = stops.wait();
        std::optional<stack_view> in_inner;
        if (nested) {
            in_inner = parked_read(dbg, [&] { return read_stack(dbg); });
            dbg.resume();
        }
        const auto top = stops.wait();
        std::optional<stack_view> at_top;
        if (top) {
            at_top = parked_read(dbg, [&] { return read_stack(dbg); });
            dbg.resume();
        }
        dbg.detach();
        script.join();

        check_eq(std::string(), script_error);
        check_true(in_inner.has_value());
        if (in_inner) {
            const auto& s = *in_inner;
            check_eq(size_t(3), s.frames.size());
            if (s.frames.size() == 3) {
                check_eq(std::string("inner"), s.frames[0].name);
                check_eq(4, s.frames[0].line);
                check_eq(std::string("tick"), s.frames[1].name);
                check_eq(8, s.frames[1].line);
                check_eq(std::string("<script>"), s.frames[2].name);
                check_eq(10, s.frames[2].line);
                check_eq(std::string("<script>"), s.frames[1].file);
                check_eq(std::string("17"), value_named(s.locals[0], "a"));
                check_eq(std::string("18"), value_named(s.locals[0], "b"));
                check_eq(std::string("<missing>"), value_named(s.locals[0], "n"));
                check_eq(std::string("7"), value_named(s.locals[1], "n"));
                check_eq(std::string("17"), value_named(s.locals[1], "local_tick"));
                check_eq(std::string("<missing>"), value_named(s.locals[1], "a"));
                check_true(s.locals[2].empty(), "the top level's block scopes are out of reach below a call");
            }
            check_eq(std::string("7"), value_named(s.globals, "counter"));
            check_eq(std::string("<missing>"), value_named(s.globals, "result"));
            check_eq(std::string("<missing>"), value_named(s.globals, "tick"));
        }
        check_true(at_top.has_value());
        if (at_top) {
            const auto& s = *at_top;
            check_eq(size_t(1), s.frames.size());
            if (s.frames.size() == 1) {
                check_eq(std::string("<script>"), s.frames[0].name);
                check_eq(13, s.frames[0].line);
                check_eq(std::string("37"), value_named(s.locals[0], "block_local"));
                check_eq(std::string("<missing>"), value_named(s.locals[0], "counter"));
            }
            check_eq(std::string("36"), value_named(s.globals, "result"));
        }
    }

    // Every stop of a construction, as frames (innermost first: name:line) and each frame's local names: a base level's
    // initializer-list argument, field initializer and body, then the class's own
    std::string construction_stops(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {2, 7, 13});
        dbg.set_enabled(true);
        const std::string src =
            "int hook(int v) {\n"                       // line 1
            "    return v;\n"                           // line 2  (breakpoint)
            "}\n"                                       // line 3
            "class A {\n"                               // line 4
            "    int a = hook(1);\n"                    // line 5
            "    A(int x) {\n"                          // line 6
            "        int ax = x;\n"                     // line 7  (breakpoint)
            "    }\n"                                   // line 8
            "}\n"                                       // line 9
            "class B : A {\n"                           // line 10
            "    int b = hook(2);\n"                    // line 11
            "    B(int y) : super(hook(y + 2)) {\n"     // line 12
            "        int by = y;\n"                     // line 13 (breakpoint)
            "    }\n"                                   // line 14
            "}\n"                                       // line 15
            "B made = B(1);\n";                         // line 16
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string result;
        for (int stop = 0; stop < 5; ++stop) {
            const auto at = stops.wait();
            if (!at) { result += "<no stop>"; break; }
            auto seen = parked_read(dbg, [&] { return read_stack(dbg); });
            if (seen) {
                for (size_t i = 0; i < seen->frames.size(); ++i) {
                    result += (i ? " " : "") + seen->frames[i].name + ":" + std::to_string(seen->frames[i].line) + "(";
                    for (size_t j = 0; j < seen->locals[i].size(); ++j) { result += (j ? "," : "") + seen->locals[i][j].name; }
                    result += ")";
                }
            }
            result += " | ";
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return result + script_error;
    }

    // Each stop's frames as name:line(local=value,...): only what is in scope at the frame's statement, an inner name hiding
    // an outer one, a parameter whether or not the body reads it; then reads, writes and evaluations through the stop's scope
    // a stop in a switch's body at program scope where the statement keeps its names in scopes: the subject the switch's pushed scope
    // holds is no name the stop lists
    std::string switch_subject_scope_locals(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {5});
        dbg.set_enabled(true);
        const std::string src =
            "class Tok { int id = 0; Tok(int i) { id = i; } bool operator==(int v) { return id == v; } }\n"   // line 1
            "{\n"                                                                                              // line 2
            "    int q = 1; auto lf = [&]() { return q; };\n"                                                  // line 3
            "    switch (Tok(2)) { case 2: {\n"                                                                // line 4
            "        int w = q + lf(); } }\n"                                                                  // line 5 (breakpoint)
            "}\n";                                                                                             // line 6
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string result;
        if (const auto at = stops.wait()) {
            auto seen = parked_read(dbg, [&] {
                std::string text;
                const auto stack = read_stack(dbg);
                for (size_t i = 0; i < stack.frames.size(); ++i) {
                    std::vector<std::string> names;
                    for (const auto& local : stack.locals[i]) { names.push_back(local.name); }
                    std::sort(names.begin(), names.end());
                    text += (i ? " " : "") + stack.frames[i].name + ":" + std::to_string(stack.frames[i].line) + "(";
                    for (size_t j = 0; j < names.size(); ++j) { text += (j ? "," : "") + names[j]; }
                    text += ")";
                }
                return text;
            });
            result += seen ? *seen : std::string("<no read>");
            dbg.resume();
        } else {
            result += "<no stop>";
        }
        dbg.detach();
        script.join();
        return result + script_error;
    }

    // A stop inside a call that was handed a vector, whole and one component: the calling frame shows the vector, before and after a T& wrote it
    std::string a_vector_handed_to_calls(jai::backend_type type, bool armed_inside) {
        auto eng = make_backend_engine(type);
        jai::stdlib::register_all(eng);
        eng->execution_budget(0);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        const auto arm = [&dbg] { dbg.set_breakpoints("<script>", {4, 9}); dbg.set_enabled(true); };
        eng->add_function("arm_breakpoints", [&] { if (armed_inside) { arm(); } });
        if (!armed_inside) { arm(); }
        const std::string src =
            "float sum(math::vec2 v, float k) {\n"                                              // line 1
            "    arm_breakpoints();\n"                                                          // line 2
            "    sleep(0);\n"                                                                   // line 3
            "    return v.x + v.y * k;\n"                                                       // line 4 (breakpoint)
            "}\n"                                                                               // line 5
            "float bump(math::vec2& v) {\n"                                                     // line 6
            "    v.x += 10.0;\n"                                                                // line 7
            "    sleep(0);\n"                                                                   // line 8
            "    return v.y;\n"                                                                 // line 9 (breakpoint)
            "}\n"                                                                               // line 10
            "float go() {\n"                                                                    // line 11
            "    float out = 0.0;\n"                                                            // line 12
            "    for (int i = 1; i < 2; ++i) {\n"                                               // line 13
            "        math::vec2 at = math::vec2(i, 0.5) * 2.0; math::vec2 to = at + at; math::color own = math::color(0.25, 0.5, i, 0.0); own += own;\n"      // line 14
            "        out += sum(at, at.y) + at.x + at.y;\n"                                     // line 15
            "        out += bump(to) + to.x + to.y + own.g;\n"                                          // line 16
            "    }\n"                                                                           // line 17
            "    return out;\n"                                                                 // line 18
            "}\n"                                                                               // line 19
            "float r = go();\n";                                                                // line 20
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string result;
        for (int stop = 0; stop < 2; ++stop) {
            if (!stops.wait()) { result += "<no stop>"; break; }
            auto seen = parked_read(dbg, [&]() -> std::string {
                try {
                    std::string text;
                    for (const auto& v : dbg.list_locals(1)) { text += v.name + "=" + v.value + " "; }
                    return text + "at.y=" + dbg.evaluate("at.y", 1).value + " to.x=" + dbg.evaluate("to.x", 1).value + "; ";
                } catch (const std::exception& e) { return std::string("error: ") + e.what(); }
            });
            result += seen ? *seen : "<no read>";
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return result + (script_error.empty() ? eng->get_variable("r").to_string() : script_error);
    }

    std::string scoped_locals(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->add_global("host_value", eng->make_value(1));
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {4, 9, 13});
        dbg.set_enabled(true);
        const std::string src =
            "int g = 5;\n"                                                   // line 1
            "class Token { string n; Token(string a) { n = a; } }\n"         // line 2
            "function take(Token t) -> string {\n"                           // line 3
            "    return t.n;\n"                                              // line 4  (breakpoint)
            "}\n"                                                            // line 5
            "function f(int x) -> int {\n"                                   // line 6
            "    int v = 1;\n"                                               // line 7
            "    { int v = 2;\n"                                             // line 8
            "        g = v; }\n"                                             // line 9  (breakpoint)
            "    for (int i = 0; i < 1; i++) { int t = i; g += t; }\n"       // line 10
            "    for (int i = 5; i < 6; i++) { string t = \"s\"; g += 1; }\n" // line 11
            "    string s = take(Token(\"tk\"));\n"                          // line 12
            "    return v;\n"                                                // line 13 (breakpoint)
            "}\n"                                                            // line 14
            "auto r = f(3);\n";                                              // line 15
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        auto attempt = [&](auto&& step) -> std::string {
            try { return step(); } catch (const std::exception& e) { return std::string("error: ") + e.what(); }
        };
        std::string result;
        for (int stop = 0; stop < 3; ++stop) {
            const auto at = stops.wait();
            if (!at) { result += "<no stop>"; break; }
            auto seen = parked_read(dbg, [&] {
                std::string text;
                const auto stack = read_stack(dbg);
                for (size_t i = 0; i < stack.frames.size(); ++i) {
                    text += (i ? " " : "") + stack.frames[i].name + ":" + std::to_string(stack.frames[i].line) + "(";
                    for (size_t j = 0; j < stack.locals[i].size(); ++j) { text += (j ? "," : "") + stack.locals[i][j].name + "=" + stack.locals[i][j].value; }
                    text += ")";
                }
                text += " globals(";
                for (const auto& g : stack.globals) { text += g.name + ","; }
                text += ")";
                if (at->line == 4) {
                    text += " t.n=" + attempt([&] { const auto v = dbg.evaluate("t.n"); return v.value + ":" + v.type; });
                    text += " t.m=" + attempt([&] { return dbg.evaluate("t.m").value; });
                } else if (at->line == 9) {
                    text += " v=" + attempt([&] { return dbg.get_variable("v").to_string(); });
                    text += " x=" + attempt([&] { return dbg.get_variable("x").to_string(); });
                    text += " g=" + attempt([&] { return dbg.get_variable("g").to_string(); });
                    text += " set v=" + attempt([&] { dbg.set_variable("v", eng->make_value(20)); return dbg.get_variable("v").to_string(); });
                } else {
                    text += " set v=" + attempt([&] { dbg.set_variable("v", eng->make_value(7)); return std::string("7"); });
                    text += " set v text=" + attempt([&] { dbg.set_variable("v", eng->make_value(std::string("oops"))); return std::string("set"); });
                    text += " nope=" + attempt([&] { dbg.set_variable("nope", eng->make_value(1)); return std::string("set"); });
                }
                return text;
            });
            result += (seen ? *seen : std::string("<no read>")) + " | ";
            dbg.resume();
        }
        dbg.detach();
        script.join();
        result += "r=" + attempt([&] { return eng->get_variable("r").to_string(); }) + " g=" + attempt([&] { return eng->get_variable("g").to_string(); });
        result += " nope=" + attempt([&] { return eng->get_variable("nope").to_string(); }).substr(0, 5);
        return result + script_error;
    }

    // A by-value int / float / bool parameter holds its declared type at a stop whatever its argument carried (a literal, a computed
    // value, a host's bare value): a write of another kind, through setVariable or the console, is refused as a declared local's is
    enum class argument_form { literal, computed, host };
    std::string typed_parameter_writes(jai::backend_type type, bool reference, bool via_console, argument_form form) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {2});
        dbg.set_enabled(true);
        const std::string src =
            "int work(int n, float scale, bool on) {\n"          // line 1
            "    int acc = n + 1;\n"                             // line 2 (breakpoint)
            "    return acc + int(scale) + (on ? 1 : 0);\n"      // line 3
            "}\n";                                               // line 4
        std::string result;
        std::string script_error;
        if (form == argument_form::host) { eng->execute(src); }
        std::thread script([&] {
            try {
                if (form == argument_form::host) {
                    const jai::script_value bare_int(static_cast<jai::script_int>(10), static_cast<jai::engine*>(nullptr));
                    const jai::script_value bare_float(static_cast<jai::script_float>(2.0), static_cast<jai::engine*>(nullptr));
                    const jai::script_value bare_bool(true, static_cast<jai::engine*>(nullptr));
                    auto called = eng->get_variable("work").as_function()({bare_int, bare_float, bare_bool});
                    result = "r=" + (called ? called.value().to_string() : std::string("error"));
                } else if (form == argument_form::literal) {
                    eng->execute(src + "int r = work(10, 2.0, true);\n");   // line 5
                    result = "r=" + eng->get_variable("r").to_string();
                } else {
                    eng->execute(src + "int n0 = 5; float s0 = 1.0;\nint r = work(n0 + 5, s0 * 2.0, n0 > 1);\n");   // lines 5-6
                    result = "r=" + eng->get_variable("r").to_string();
                }
            } catch (const std::exception& e) { script_error = e.what(); }
        });
        auto attempt = [&](auto&& step) -> std::string {
            try { return step(); } catch (const std::exception& e) { return std::string("error: ") + e.what(); }
        };
        std::string seen = "<no stop>";
        if (stops.wait()) {
            auto wrote = parked_read(dbg, [&] {
                std::string text;
                if (via_console) {
                    const auto console = [&](const std::string& line) { return dbg.evaluate(line, 0, jai::debug::evaluation_mode::console).value; };
                    text += "n=" + attempt([&] { return console("n = \"oops\""); });
                    text += " scale=" + attempt([&] { return console("scale = \"oops\""); });
                    text += " on=" + attempt([&] { return console("on = \"oops\""); });
                    text += " n=" + attempt([&] { return console("n = 20"); });
                    text += " scale=" + attempt([&] { return console("scale = 7"); });
                } else {
                    const auto set = [&](const std::string& name, const jai::script_value& value) { dbg.set_variable(name, value); return dbg.get_variable(name).to_string(); };
                    text += "n=" + attempt([&] { return set("n", eng->make_value(std::string("oops"))); });
                    text += " scale=" + attempt([&] { return set("scale", eng->make_value(std::string("oops"))); });
                    text += " on=" + attempt([&] { return set("on", eng->make_value(std::string("oops"))); });
                    text += " n=" + attempt([&] { return set("n", eng->make_value(static_cast<jai::script_int>(20))); });
                    text += " scale=" + attempt([&] { return set("scale", eng->make_value(static_cast<jai::script_int>(7))); });
                }
                return text;
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + result + script_error;
    }

    // the console takes what the method's own code takes: a generic method called through this or bare, a plain method called bare
    std::string console_calls_in_a_generic_method(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {3});
        dbg.set_enabled(true);
        const std::string src =
            "class Box<T> {\n"                                                       // line 1
            "    T item;\n"                                                          // line 2
            "    T twice(T extra) { T sum = item + extra; return sum + sum; }\n"     // line 3 (breakpoint)
            "    U tagged<U>(U tag) { U copy = tag; return copy; }\n"                // line 4
            "}\n"                                                                    // line 5
            "Box<int> b; b.item = 4;\n"                                              // line 6
            "Box<string> s; s.item = \"a\";\n"                                       // line 7
            "int r1 = b.twice(1);\n"                                                 // line 8
            "string r2 = s.twice(\"b\");\n";                                         // line 9
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        auto attempt = [&](auto&& step) -> std::string {
            try { return step(); } catch (const std::exception& e) { return std::string("error: ") + e.what(); }
        };
        std::string result;
        for (int stop = 0; stop < 4; ++stop) {   // line 3 stops at both its statements, in Box<int> then in Box<string>
            if (!stops.wait()) { result += "<no stop>"; break; }
            auto seen = parked_read(dbg, [&] {
                std::string text;
                for (const char* expression : {"this.tagged<int>(7)", "tagged<int>(8)", "twice(extra)", "this.twice(extra)", "b.tagged<string>(\"q\")"}) {
                    text += std::string(expression) + "=" + attempt([&] { return dbg.evaluate(expression, 0, debug::evaluation_mode::console).value; }) + " ";
                }
                return text;
            });
            result += (seen ? *seen : std::string("<no read>")) + "| ";
            dbg.resume();
        }
        dbg.clear_breakpoints();
        dbg.detach();
        script.join();
        return result + script_error;
    }

    // A session armed while references to a map's entries are bound: the console reads and writes through them, and one whose entry it erases raises
    std::string references_to_entries_at_a_stop(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {5}); dbg.set_enabled(true); });
        const std::string src =
            "map<string, map<string, int>> T = {\"a\": {\"n\": 1}, \"b\": {\"n\": 2}}; string log = \"\";\n"   // line 1
            "int step(string k, int i) {\n"                                         // line 2
            "    map<string, int>& u = T[k]; int& n = T[k][\"n\"];\n"               // line 3
            "    if (i == 6) { arm_breakpoint(); sleep(0); }\n"                     // line 4
            "    n += 1;\n"                                                         // line 5 (breakpoint)
            "    return u[\"n\"] * 100 + n;\n"                                      // line 6
            "}\n"                                                                   // line 7
            "for (int i = 0; i < 9; ++i) { try { log += `${step(i % 2 == 0 ? \"a\" : \"b\", i)} `; } catch (e) { log += `[${e.message}] `; } }\n";   // line 8
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        auto attempt = [&](auto&& step) -> std::string {
            try { return step(); } catch (const std::exception& e) { return std::string("error: ") + e.what(); }
        };
        std::string result;
        for (int stop = 0; stop < 3; ++stop) {
            if (!stops.wait()) { result += "<no stop>"; break; }
            auto seen = parked_read(dbg, [&] {
                std::string text;
                for (const char* expression : {"u", "n", "u[\"n\"] = u[\"n\"] + 40", "n", "n += 1", "T[k]", stop == 2 ? "T.erase(k)" : "T.size()"}) {
                    text += std::string(expression) + "=" + attempt([&] { return dbg.evaluate(expression, 0, debug::evaluation_mode::console).value; }) + " ";
                }
                return text;
            });
            result += (seen ? *seen : std::string("<no read>")) + "| ";
            dbg.resume();
        }
        dbg.clear_breakpoints();
        dbg.detach();
        script.join();
        return result + attempt([&] { return eng->get_variable("log").to_string(); }) + script_error;
    }

    // A session armed inside a method its caller entered by a slot call (the vm borrows the receiver from the caller's slot)
    // nulls that slot from the console or through the locals' setVariable: the object lives until its method returns and its
    // destructor runs at the pop, as on the interpreter
    std::string a_write_over_a_borrowed_receivers_slot(jai::backend_type type, bool reference, bool through_set_variable) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {8}); dbg.set_enabled(true); });
        const std::string src =
            "string log = \"\";\n"                                         // line 1
            "class Boss {\n"                                               // line 2
            "    string name = \"\";\n"                                    // line 3
            "    Boss(string n) { name = n; }\n"                           // line 4
            "    ~Boss() { ::log += \"dtor;\"; }\n"                        // line 5
            "    void work(int k) {\n"                                     // line 6
            "        if (k == 5) { arm_breakpoint(); sleep(0); }\n"        // line 7 (the armed session is taken at the sync point)
            "        ::log += \"work \" + name + to_string(k) + \";\";\n"   // line 8 (breakpoint)
            "    }\n"                                                      // line 9
            "}\n"                                                          // line 10
            "function go() {\n"                                            // line 11
            "    shared_ptr<Boss> b = make_shared<Boss>(\"x\");\n"          // line 12
            "    for (int i = 0; i < 6; ++i) { b.work(i); }\n"             // line 13
            "    ::log += \"returned;\";\n"                                // line 14
            "}\n"                                                          // line 15
            "go();\n";                                                     // line 16
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            const int line = hit->line;
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    if (through_set_variable) {
                        dbg.set_variable(dbg.locals_reference(1), "b", "null", 1);
                    } else {
                        dbg.evaluate("b = null", 1, jai::debug::evaluation_mode::console);
                    }
                    return "line " + std::to_string(line) + " b=" + dbg.evaluate("b", 1).value + " name=" + dbg.evaluate("name").value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A session armed inside a typed function's cold statement: the stop on the next cold statement shows the function's local, and a console
    // write to it is what the rest of the call reads
    std::string a_session_armed_inside_a_boundary(jai::backend_type type, bool reference, uint32_t miss_every) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        if (miss_every) { eng->cells_miss_every(miss_every); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {7}); dbg.set_enabled(true); });
        const std::string src =
            "string log = \"\";\n"                                                          // line 1
            "int f(int k) {\n"                                                              // line 2
            "    int t = k * 2;\n"                                                          // line 3
            "    for (int j = 0; j < 3; ++j) { t = t + j * k + (t & 7); }\n"                // line 4
            "    if (k == 5) {\n"                                                           // line 5
            "        log = log + \"armed;\"; arm_breakpoint(); sleep(0);\n"                // line 6 (the armed session is taken at the sync point)
            "        log = log + \"t=\" + to_string(t) + \";\";\n"                          // line 7 (breakpoint)
            "    }\n"                                                                       // line 8
            "    return t % 1000 + k;\n"                                                    // line 9
            "}\n"                                                                           // line 10
            "int drive(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; }\n"   // line 11
            "int total = drive(8); log = log + to_string(total);\n";                       // line 12
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            const int line = hit->line;
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    const std::string before = dbg.evaluate("t", 0).value;
                    dbg.evaluate("t = 995", 0, jai::debug::evaluation_mode::console);
                    return "line " + std::to_string(line) + " t=" + before + " now=" + dbg.evaluate("t", 0).value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // The statement after a typed function's cold one: the session armed in the cold statement stops at it once, where it is written, and a stop
    // in the function it calls reads the local in the caller's frame
    std::string a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type type, bool reference, uint32_t miss_every) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        if (miss_every) { eng->cells_miss_every(miss_every); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {2, 7}); dbg.set_enabled(true); });
        const std::string src =
            "string log = \"\";\n"                                                          // line 1
            "int peek(int v) { if (v < 0) { return peek(v + 1); } return v + 1; }\n"        // line 2 (breakpoint; recursive, so called rather than grafted)
            "int f(int k) {\n"                                                              // line 3
            "    int t = k * 2;\n"                                                          // line 4
            "    for (int j = 0; j < 3; ++j) { t = t + j * k + (t & 7); }\n"                // line 5
            "    if (k == 5) { log = log + \"armed;\"; arm_breakpoint(); sleep(0); }\n"     // line 6 (the boundary; the session is taken at the sync point)
            "    int u = peek(t) + t;\n"                                                    // line 7 (breakpoint: carried whole after the boundary)
            "    return u % 1000 + k;\n"                                                    // line 8
            "}\n"                                                                           // line 9
            "int drive(int n) { int s = 0; for (int i = 0; i < n; ++i) { s += f(i); } return s; }\n"   // line 10
            "int total = drive(8); log = log + to_string(total);\n";                       // line 11
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen;
        for (int stop = 0; stop < 2; ++stop) {
            const auto hit = stops.wait();
            if (!hit) { seen += "<no stop>"; break; }
            const int line = hit->line;
            auto read = parked_read(dbg, [&]() -> std::string {
                try {
                    return "line " + std::to_string(line) + (line == 2 ? " v=" + dbg.evaluate("v", 0).value + " t=" + dbg.evaluate("t", 1).value : " t=" + dbg.evaluate("t", 0).value) + ";";
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what() + ";";
                }
            });
            seen += read ? *read : "<no read>;";
            if (stop == 1) { dbg.clear_breakpoints(); }
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A session armed inside a sibling method its caller entered by its bare name (op_probe_callee's head on the vm, the caller's receiver
    // borrowed, itself borrowed from the outer caller's slot): the frames and their lines are the program's, and nulling the outer slot from
    // the console keeps the object until the method holding it returns, as on the interpreter
    std::string a_session_inside_a_bare_sibling_call(jai::backend_type type, bool reference) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {8}); dbg.set_enabled(true); });
        const std::string src =
            "string log = \"\";\n"                                                // line 1
            "class Boss {\n"                                                      // line 2
            "    string name = \"\";\n"                                           // line 3
            "    Boss(string n) { name = n; }\n"                                  // line 4
            "    ~Boss() { ::log += \"dtor;\"; }\n"                               // line 5
            "    int inner(int k) {\n"                                            // line 6
            "        if (k == 5) { arm_breakpoint(); sleep(0); }\n"               // line 7
            "        ::log += \"inner \" + name + to_string(k) + \";\";\n"         // line 8 (breakpoint)
            "        return k;\n"                                                 // line 9
            "    }\n"                                                             // line 10
            "    void work(int k) { int j = k; inner(j); }\n"                     // line 11
            "}\n"                                                                 // line 12
            "int helper(int k) { return k; }\n"                                   // line 13
            "function go() {\n"                                                   // line 14
            "    shared_ptr<Boss> b = make_shared<Boss>(\"x\");\n"                 // line 15
            "    for (int i = 0; i < 6; ++i) { int h = helper(i); b.work(h); }\n"  // line 16
            "    ::log += \"returned;\";\n"                                       // line 17
            "}\n"                                                                 // line 18
            "go();\n";                                                            // line 19
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    std::string frames;
                    for (const auto& fr : dbg.list_frames()) { frames += fr.name + ":" + std::to_string(fr.line) + " "; }
                    dbg.evaluate("b = null", 2, jai::debug::evaluation_mode::console);
                    return frames + "b=" + dbg.evaluate("b", 2).value + " name=" + dbg.evaluate("name").value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A session armed inside a callee of a typed loop: writes from the console and through the Variables tree into the calling frame are
    // what its next reads see. in_progress: the call sits in `acc = acc + look(i)`, a statement that may use the acc it
    // read before the call (the debugging page's rule for a private variable), so only the locals it does not read are written
    std::string a_write_into_a_parked_regions_locals(jai::backend_type type, bool reference, bool through_set_variable, bool in_progress = false) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {5}); dbg.set_enabled(true); });
        const std::string src =
            "int G = 2;\n"                                                                               // line 1
            "string log = \"\";\n"                                                                       // line 2
            "function look(int i) -> int {\n"                                                            // line 3
            "    if (i == 4) { arm_breakpoint(); sleep(0); }\n"                                          // line 4
            "    return i;\n"                                                                            // line 5 (breakpoint)
            "}\n"                                                                                        // line 6
            "function go() {\n"                                                                          // line 7
            "    int acc = 0; float f = 0.5; bool odd = false; string s = \"\";\n"                       // line 8
            "    for (int i = 0; i < 9; ++i) { acc = acc + i * G; f = f + 0.25; odd = !odd; s += \"x\"; " +
            std::string(in_progress ? "acc = acc + look(i); }\n" : "int r = look(i); acc = acc + r; }\n") +        // line 9
            "    ::log = to_string(acc) + \" \" + to_string(f) + \" \" + to_string(odd) + \" \" + to_string(s.size());\n"            // line 10
            "}\n"                                                                                        // line 11
            "go();\n";                                                                                   // line 12
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    const std::string before = dbg.evaluate("acc", 1).value + " " + dbg.evaluate("f", 1).value + " " + dbg.evaluate("odd", 1).value + " " + dbg.evaluate("s", 1).value;
                    if (through_set_variable) {
                        if (!in_progress) { dbg.set_variable(dbg.locals_reference(1), "acc", "1000", 1); }
                        dbg.set_variable(dbg.locals_reference(1), "f", "10.5", 1);
                        dbg.set_variable(dbg.locals_reference(1), "odd", "false", 1);
                    } else {
                        if (!in_progress) { dbg.evaluate("acc = 1000", 1, jai::debug::evaluation_mode::console); }
                        dbg.evaluate("f = 10.5", 1, jai::debug::evaluation_mode::console);
                        dbg.evaluate("odd = false", 1, jai::debug::evaluation_mode::console);
                    }
                    return "before " + before + " after " + dbg.evaluate("acc", 1).value + " " + dbg.evaluate("f", 1).value + " " + dbg.evaluate("odd", 1).value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A session armed inside a callee of a walk over a typed array by an element alias (`for (auto& p : a)`, the class boxed or inline):
    // console writes into the calling frame (the alias's field, another element's field, an element replaced) are what the walk reads next
    std::string a_write_into_a_walked_typed_arrays_elements(jai::backend_type type, bool reference, bool boxed) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        eng->add_function("arm_breakpoint", [&dbg] { dbg.set_breakpoints("<script>", {5}); dbg.set_enabled(true); });
        const std::string src =
            "string log = \"\";\n"                                                                                                  // line 1
            "class P { int x = 0; int y = 0; " + std::string(boxed ? "string tag = \"t\"; " : "") + "P(int a, int b) { x = a; y = b; } }\n"   // line 2
            "function look(int i) -> int {\n"                                                                                       // line 3
            "    if (i == 3) { arm_breakpoint(); sleep(0); }\n"                                                                     // line 4
            "    return i;\n"                                                                                                       // line 5 (breakpoint)
            "}\n"                                                                                                                   // line 6
            "function walk(array<P>& a) -> int {\n"                                                                                 // line 7
            "    int s = 0; int i = 0;\n"                                                                                           // line 8
            "    for (auto& p : a) { s = s * 3 + p.x * 2 + p.y; int r = look(i); s = s + p.x + r; ++i; }\n"                         // line 9
            "    return s;\n"                                                                                                       // line 10
            "}\n"                                                                                                                   // line 11
            "array<P> ps = [];\n"                                                                                                   // line 12
            "for (int i = 0; i < 8; ++i) { ps.push(P(i, 10 * i)); }\n"                                                              // line 13
            "int total = walk(ps);\n"                                                                                               // line 14
            "log = to_string(total) + \" \" + to_string(ps[3].x) + \" \" + to_string(ps[4].y) + \" \" + to_string(ps[5].x);\n";   // line 15
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    dbg.evaluate("p.x = 300", 1, jai::debug::evaluation_mode::console);
                    dbg.evaluate("a[5].x = 500", 1, jai::debug::evaluation_mode::console);
                    dbg.evaluate("a[4] = P(40, 400)", 1, jai::debug::evaluation_mode::console);
                    return "after " + dbg.evaluate("p.x", 1).value + " " + dbg.evaluate("a[4].y", 1).value + " " + dbg.evaluate("a[5].x", 1).value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A console store, or a set through the Variables tree, into a by-value parameter or local that holds its caller's object
    // read-only (parallel_design.md 15: the call or the declaration elided the copy) writes the frame's own copy: the caller's object
    // keeps its value, the frame reads the written one. how: 0 console, 1 setVariable, 2 console into the local, 3 console inside the
    // VM's graft of a loop's call
    std::string a_write_into_a_read_only_alias(jai::backend_type type, bool reference, int how, unsigned long long* aliases) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {how == 2 ? 14 : 10});
        dbg.set_enabled(true);
        const std::string src =
            "string log = \"\";\n"                                     // line 1
            "class Point {\n"                                          // line 2
            "    int x = 0;\n"                                         // line 3
            "    int y = 1;\n"                                         // line 4
            "}\n"                                                      // line 5
            "Point a;\n"                                               // line 6
            "array<int> w = [3];\n"                                    // line 7
            "int show(Point p, array<int> v) {\n"                      // line 8
            "    int s = p.y;\n"                                       // line 9
            "    return s + p.x * 10 + v[0] * 100;\n"                  // line 10 (breakpoint)
            "}\n"                                                      // line 11
            "int look() {\n"                                           // line 12
            "    Point q = a;\n"                                       // line 13
            "    return q.y + q.x * 10;\n"                             // line 14 (breakpoint)
            "}\n"                                                      // line 15
            "a.x = 2;\n"                                               // line 16
            + std::string(how == 3 ? "int first = 0;\nfor (int i = 0; i < 2; ++i) { first += show(a, w); }\n" : "int first = show(a, w);\n") +
            "int second = show(a, w);\n"
            "int third = look();\n"
            "int fourth = look();\n"
            "log = to_string(first) + \" \" + to_string(second) + \" \" + to_string(third) + \" \" + to_string(fourth) + \" a.x=\" + "
            "to_string(a.x) + \" w[0]=\" + to_string(w[0]);\n";
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            const int line = hit->line;
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    if (how == 2) {
                        dbg.evaluate("q.x = 9", 0, jai::debug::evaluation_mode::console);
                        return "line " + std::to_string(line) + " q.x=" + dbg.evaluate("q.x").value;
                    }
                    if (how == 1) {
                        uint32_t p = 0, v = 0;
                        for (const auto& local : dbg.list_locals(0)) {
                            if (local.name == "p") { p = local.reference; }
                            if (local.name == "v") { v = local.reference; }
                        }
                        dbg.set_variable(p, "x", "9", 0);
                        dbg.set_variable(v, "[0]", "4", 0);
                    } else {
                        dbg.evaluate("p.x = 9", 0, jai::debug::evaluation_mode::console);
                        dbg.evaluate("v[0] = 4", 0, jai::debug::evaluation_mode::console);
                    }
                    return "line " + std::to_string(line) + " p.x=" + dbg.evaluate("p.x").value + " v[0]=" + dbg.evaluate("v[0]").value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        if (aliases) { *aliases = jai::detail::engine_access::parameter_alias_binds(*eng) + jai::detail::engine_access::local_alias_binds(*eng); }
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A console store into a callback's parameter that holds the container's element read-only (a capture-free lambda's var parameter,
    // proven by the element's class) writes the frame's own copy: the element keeps its value
    std::string a_write_into_a_callbacks_aliased_element(jai::backend_type type, bool reference, unsigned long long* aliases) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {8});
        dbg.set_enabled(true);
        const std::string src =
            "class Entity {\n"                                                 // line 1
            "    int hp = 0;\n"                                                // line 2
            "    Entity(int h) { hp = h; }\n"                                  // line 3
            "}\n"                                                              // line 4
            "class Loud { int hp = 0; Loud(int h) { hp = h; } ~Loud() {} }\n"  // line 5 (its destructor refuses the alias: the first call copies)
            "array<var> es = [Loud(1), Entity(2), Entity(3)];\n"               // line 6
            "int n = array::filter(es, e => {\n"                               // line 7
            "    return e.hp >= 2;\n"                                          // line 8 (breakpoint)
            "}).size();\n"                                                     // line 9
            "string log = to_string(n) + \" \" + to_string(es[0].hp) + \" \" + to_string(es[1].hp) + \" \" + to_string(es[2].hp);\n";
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (stops.wait()) { dbg.resume(); }   // the first call copies its Loud; the second binds its Entity read-only (the VM's door)
        if (const auto hit = stops.wait()) {
            const int line = hit->line;
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    dbg.evaluate("e.hp = 5", 0, jai::debug::evaluation_mode::console);
                    return "line " + std::to_string(line) + " e.hp=" + dbg.evaluate("e.hp").value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        if (aliases) { *aliases = jai::detail::engine_access::parameter_alias_binds(*eng); }
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A call that copies its argument, after an earlier call of the same function bound the same parameter read-only (the VM runs both on
    // one record), holds its own value: a console write copies nothing of it, so its Loud dies once, at the call's end
    std::string a_copy_after_an_aliasing_call(jai::backend_type type, bool reference, unsigned long long* aliases) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {6});
        dbg.set_enabled(true);
        const std::string src =
            "string log = \"\";\n"                                                                  // line 1
            "class Plain { int hp = 0; Plain(int h) { hp = h; } }\n"                                // line 2
            "class Loud { int hp = 0; Loud(int h) { hp = h; } ~Loud() { ::log += \"~Loud;\"; } }\n" // line 3 (its destructor refuses the alias)
            "int peek(var e) {\n"                                                                   // line 4
            "    int k = e.hp;\n"                                                                   // line 5
            "    return k;\n"                                                                       // line 6 (breakpoint)
            "}\n"                                                                                   // line 7
            "Plain p = Plain(1);\n"                                                                 // line 8
            "Loud l = Loud(2);\n"                                                                   // line 9
            "int first = peek(p);\n"                                                                // line 10
            "log += \"called;\";\n"                                                                 // line 11
            "int second = peek(l);\n"                                                               // line 12
            "log += \"returned \" + to_string(first) + \" \" + to_string(second) + \";\";\n";       // line 13
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (stops.wait()) { dbg.resume(); }   // the first call binds its Plain read-only
        if (const auto hit = stops.wait()) {
            const int line = hit->line;
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    dbg.evaluate("k = 7", 0, jai::debug::evaluation_mode::console);
                    return "line " + std::to_string(line) + " e.hp=" + dbg.evaluate("e.hp").value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        if (aliases) { *aliases = jai::detail::engine_access::parameter_alias_binds(*eng); }
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // A console evaluation runs nested (the interpreter's on a call stack of its own, from depth 0): a function it calls binding a
    // parameter read-only marks its own frame, never the stopped frame at its depth, so a later console write copies no slot of the stopped
    // frame the evaluation's frame marked: the stopped frame's Loud dies once, at its end
    std::string an_aliasing_call_in_a_console_evaluation(jai::backend_type type, bool reference, unsigned long long* aliases) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {11});
        dbg.set_enabled(true);
        const std::string src =
            "string log = \"\";\n"                                                                  // line 1
            "class Point { int x = 0; int y = 1; }\n"                                               // line 2
            "class Loud { int hp = 0; Loud(int h) { hp = h; } ~Loud() { ::log += \"~Loud;\"; } }\n" // line 3
            "Point a;\n"                                                                            // line 4
            "Point b;\n"                                                                            // line 5
            "int inner(int n, Point q) { return q.x + n; }\n"                                       // line 6 (q: slot 1)
            "int outer(int n) {\n"                                                                  // line 7
            "    Loud l = Loud(4);\n"                                                               // line 8 (l: slot 1)
            "    int s = 0;\n"                                                                      // line 9
            "    { Point c = a; s = c.x; }\n"                                                       // line 10 (c binds a read-only)
            "    return s + l.hp + n;\n"                                                            // line 11 (breakpoint)
            "}\n"                                                                                   // line 12
            "a.x = 2;\n"                                                                            // line 13
            "int got = outer(1);\n"                                                                 // line 14
            "log += \"returned \" + to_string(got) + \";\";\n";                                     // line 15
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            const int line = hit->line;
            auto wrote = parked_read(dbg, [&]() -> std::string {
                try {
                    const std::string called = dbg.evaluate("inner(1, b)", 0, jai::debug::evaluation_mode::console).value;
                    dbg.evaluate("n = 5", 0, jai::debug::evaluation_mode::console);
                    return "line " + std::to_string(line) + " inner=" + called + " log=" + dbg.evaluate("log").value;
                } catch (const std::exception& e) {
                    return std::string("error: ") + e.what();
                }
            });
            seen = wrote ? *wrote : "<no read>";
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        script.join();
        if (aliases) { *aliases = jai::detail::engine_access::parameter_alias_binds(*eng) + jai::detail::engine_access::local_alias_binds(*eng); }
        return seen + " | " + eng->get_variable("log").to_string() + script_error;
    }

    // a `?.` chain's lambda is no frame of the debugger's list, as of a trace: the frames, their lines and their locals are the program's
    std::string chain_frames_at_a_stop(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {3});
        dbg.set_enabled(true);
        const std::string src =
            "class W {\n"
            "    int x = 1;\n"
            "    int boom(int k) { int y = k + x; return y; }\n"                 // line 3 (breakpoint)
            "}\n"
            "class C { shared_ptr<W> w = make_shared<W>(); }\n"
            "shared_ptr<C> mk() { return make_shared<C>(); }\n"
            "int f(int q) {\n"
            "    int r = mk()?.w.boom(q);\n"                                     // line 8
            "    return r;\n"
            "}\n"
            "int out = f(4);\n";                                                 // line 11
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });
        std::string result;
        if (stops.wait()) {
            auto seen = parked_read(dbg, [&] {
                std::string text;
                const auto stack = read_stack(dbg);
                for (size_t i = 0; i < stack.frames.size(); ++i) {
                    text += (i ? " " : "") + stack.frames[i].name + ":" + std::to_string(stack.frames[i].line) + "(";
                    for (size_t j = 0; j < stack.locals[i].size(); ++j) { text += (j ? "," : "") + stack.locals[i][j].name + "=" + stack.locals[i][j].value; }
                    text += ")";
                }
                return text;
            });
            result = seen ? *seen : std::string("<no read>");
        }
        dbg.clear_breakpoints();
        dbg.detach();
        script.join();
        return result + script_error;
    }

    // a reserved word naming a method or a field is a member like any other: the frame names it, its reads show in the locals
    void keyword_named_members_in_frames_and_locals(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {5});
        dbg.set_enabled(true);

        const std::string src =
            "class Promise {\n"                         // line 1
            "    int default = 7;\n"                    // line 2
            "    int catch(int code) {\n"               // line 3
            "        int settled = this.default;\n"     // line 4
            "        return code + settled;\n"          // line 5  (breakpoint)
            "    }\n"                                   // line 6
            "}\n"                                       // line 7
            "Promise p;\n"                              // line 8
            "auto r = p.catch(3);\n";                   // line 9
        std::string script_error;
        std::thread script([&] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
        });

        const auto stop = stops.wait();
        std::optional<stack_view> in_catch;
        if (stop) {
            in_catch = parked_read(dbg, [&] { return read_stack(dbg); });
            dbg.resume();
        }
        dbg.detach();
        script.join();

        check_eq(std::string(), script_error);
        check_true(in_catch.has_value());
        if (in_catch) {
            const auto& s = *in_catch;
            check_eq(size_t(2), s.frames.size());
            if (s.frames.size() == 2) {
                check_eq(std::string("catch"), s.frames[0].name);
                check_eq(5, s.frames[0].line);
                check_eq(9, s.frames[1].line);
                check_eq(std::string("3"), value_named(s.locals[0], "code"));
                check_eq(std::string("7"), value_named(s.locals[0], "settled"));
            }
        }
        check_eq(static_cast<int64_t>(10), eng->get_variable("r").as_int());
    }

    // Parallel regions are ATOMIC to the debugger. A breakpoint inside the
    // body never fires while the body runs as part of a region — including chunk 0 on
    // the calling thread (structural: every region context is a fresh slot backend the
    // controller was never wired to) — but the SAME body called serially hits normally.
    void parallel_region_atomic_to_debugger(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();

        std::mutex m;
        std::condition_variable cv;
        bool stopped = false;
        bool finished = false;
        std::vector<jai::debug::stop_info> stops;
        dbg.set_on_stopped([&](const jai::debug::stop_info& si) {
            std::lock_guard<std::mutex> lk(m);
            stops.push_back(si);
            stopped = true;
            cv.notify_all();
        });

        dbg.set_breakpoints("<script>", {2, 6});

        dbg.set_enabled(true);

        const std::string src =
            "int double_it(int x) {\n"                            // line 1
            "    return x * 2;\n"                                 // line 2  (breakpoint)
            "}\n"                                                 // line 3
            "auto arr = [1, 2, 3, 4];\n"                          // line 4
            "auto pout = parallel_transform(arr, double_it);\n"   // line 5 (region: MUST be silent)
            "auto marker = 0;\n"                                  // line 6  (breakpoint: order sentinel)
            "auto serial = double_it(21);\n";                     // line 7 (serial: hits)

        std::thread script([&] {
            eng->execute(src);
            std::lock_guard<std::mutex> lk(m);
            finished = true;
            cv.notify_all();
        });

        int hits = 0;
        for (;;) {
            std::unique_lock<std::mutex> lk(m);
            if (!cv.wait_for(lk, kHangGuard, [&] { return stopped || finished; })) break;
            if (finished) break;
            stopped = false;
            ++hits;
            lk.unlock();
            dbg.resume();
        }
        dbg.set_enabled(false);   // stray stop can never park past this; join is hang-proof
        script.join();
        if (hits != 2) {
            for (const auto& s : stops) {
                std::cout << "    stop: " << s.reason << " " << s.file << ":" << s.line
                          << " depth=" << s.depth << std::endl;
            }
        }
        check_eq(2, hits);   // marker + serial call ONLY; the region ran the body 4x silently
        check_eq(static_cast<size_t>(2), stops.size());
        check_eq(6, stops[0].line);   // region produced no stop before the sentinel
        check_eq(2, stops[1].line);
        check_eq(static_cast<int64_t>(42), eng->get_variable("serial").as_int());
        // pout is an inferred array<int> (raw buffer): the host extracts the typed vector
        const auto pout = eng->get_variable("pout").as<std::vector<jai::script_int>>();
        check_eq(static_cast<size_t>(4), pout.size());
        check_eq(static_cast<int64_t>(8), pout[3]);
    }

    // A name read at a stop through the controller, or the text it raises
    static std::string read_name(jai::debug::controller& dbg, const std::string& name) {
        try { return name + "=" + dbg.get_variable(name).to_string(); } catch (const std::exception& e) { return name + ": " + e.what(); }
    }

    static std::string write_name(jai::debug::controller& dbg, const std::string& name, const jai::script_value& value) {
        try { dbg.set_variable(name, value); return "set " + name; } catch (const std::exception& e) { return "set " + name + ": " + e.what(); }
    }

    static std::string evaluated(jai::debug::controller& dbg, const std::string& text) {
        try { return text + "=>" + dbg.evaluate(text).value; } catch (const std::exception& e) { return text + "=>" + e.what(); }
    }

    static std::string listed(jai::debug::controller& dbg, size_t frame = 0) {
        std::string result = "locals(";
        for (const auto& v : dbg.list_locals(frame)) { result += v.name + "=" + v.value + ","; }
        return result + ")";
    }

    using stop_reads = std::function<std::string(jai::engine&, jai::debug::controller&)>;

    // Runs src to its first stop (a breakpoint on `line`, or, when `line` is 0, the pause arm_pause(true) asks for, which the backend takes
    // at its next sync point), runs `at_stop` on the parked thread, then clears the breakpoints and runs to the end:
    // "what the stop read | the script's error | out"
    std::string names_at_a_stop(jai::backend_type type, bool reference, const std::string& src, int line, const stop_reads& at_stop) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(0);
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        bool armed = false;
        eng->add_function("arm_pause", [&dbg, &armed](bool now) {
            if (armed || !now) { return; }
            armed = true;
            dbg.set_enabled(true);
            dbg.request_pause();
        });
        if (line) {
            dbg.set_breakpoints("<script>", {line});
            dbg.set_enabled(true);
        }
        std::string script_error;
        std::string out;
        std::promise<void> detached;
        std::thread script([&, detached_future = detached.get_future()] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
            detached_future.wait();
            try { out = eng->get_variable("out").to_string(); } catch (const std::exception& e) { out = std::string("no out: ") + e.what(); }
            eng.reset();
        });
        std::string seen = "<no stop>";
        if (const auto hit = stops.wait()) {
            seen = parked_read(dbg, [&] { return "line " + std::to_string(hit->line) + " " + at_stop(*eng, dbg); }).value_or("<no read>");
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        detached.set_value();
        script.join();
        return seen + " | " + script_error + " | " + out;
    }

    // Fields of each kind and a base's, a local that hides one, a global another hides; the stop at the method body's own level (line 13)
    static constexpr const char* fields_in_a_method =
        "int x = 999;\n"                                   // 1
        "class Base { int b = 3; }\n"                      // 2
        "class P : Base {\n"                               // 3
        "    int x = 5;\n"                                 // 4
        "    float f = 1.5;\n"                             // 5
        "    bool ok = true;\n"                            // 6
        "    string s = \"hi\";\n"                         // 7
        "    var v = 7;\n"                                 // 8
        "    int shadow = 1;\n"                            // 9
        "    static int count = 4;\n"                      // 10
        "    int run(int n) {\n"                           // 11
        "        int shadow = 100;\n"                      // 12
        "        int t = x + n + shadow;\n"                // 13 (breakpoint)
        "        return t;\n"                              // 14
        "    }\n"                                          // 15
        "}\n"                                              // 16
        "P p;\n"                                           // 17
        "int got = p.run(1);\n"                            // 18
        "string out = to_string(got) + \" x=\" + to_string(p.x) + \" f=\" + to_string(p.f) + \" ok=\" + to_string(p.ok) + \" s=\" + p.s + "
        "\" v=\" + to_string(p.v) + \" b=\" + to_string(p.b) + \" shadow=\" + to_string(p.shadow) + \" count=\" + to_string(P::count) + \" global=\" + to_string(x);\n";

    static std::string fields_in_a_method_reads(jai::engine& eng, jai::debug::controller& dbg) {
        std::string result;
        for (const char* name : {"x", "f", "ok", "s", "v", "b", "shadow", "n", "this.x", "this", "nope"}) { result += read_name(dbg, name) + "; "; }
        result += listed(dbg) + "; ";
        result += evaluated(dbg, "x") + "; ";
        result += evaluated(dbg, "shadow") + "; ";
        result += write_name(dbg, "x", eng.make_value(77)) + "; ";
        result += write_name(dbg, "f", eng.make_value(2.5)) + "; ";
        result += write_name(dbg, "ok", eng.make_value(false)) + "; ";
        result += write_name(dbg, "s", eng.make_value(std::string("yo"))) + "; ";
        result += write_name(dbg, "v", eng.make_value(std::string("text"))) + "; ";
        result += write_name(dbg, "b", eng.make_value(30)) + "; ";
        result += write_name(dbg, "shadow", eng.make_value(200)) + "; ";
        result += write_name(dbg, "x", eng.make_value(std::string("str"))) + "; ";
        result += read_name(dbg, "x") + "; ";
        result += read_name(dbg, "shadow") + "; ";
        result += evaluated(dbg, "x") + "; ";
        return result + evaluated(dbg, "this.x");
    }

    // The statics a bare name reaches at a stop (a static method's, line 8, and an instance method's, line 10): the class's and a base's,
    // ahead of a global of the name; a const one read-only
    static std::string statics_at_a_stop(bool instance) {
        return std::string(
            "int count = 999;\n"                                                         // 1
            "class Base { static int based = 7; }\n"                                     // 2
            "class P : Base {\n"                                                         // 3
            "    static int count = 4;\n"                                                // 4
            "    static const int limit = 10;\n"                                         // 5
            "    int x = 1;\n"                                                           // 6
            "    static int bump(int k) {\n"                                             // 7
            "        int t = count + k + based + limit;\n"                               // 8 (breakpoint)
            "        return t; }\n"                                                      // 9
            "    int inst() { int u = count + based + x; return u; } }\n"               // 10 (breakpoint)
            "P p;\n"                                                                     // 11
            "int got = ") + (instance ? "p.inst()" : "P::bump(1)") + ";\n"              // 12
            "string out = to_string(got) + \" count=\" + to_string(P::count) + \" based=\" + to_string(Base::based) + \" global=\" + to_string(count);\n";
    }

    static std::string statics_at_a_stop_reads(jai::engine& eng, jai::debug::controller& dbg) {
        std::string result;
        for (const char* name : {"count", "based", "limit", "nope"}) { result += read_name(dbg, name) + "; "; }
        result += listed(dbg) + "; ";
        result += evaluated(dbg, "count + based") + "; ";
        result += write_name(dbg, "count", eng.make_value(40)) + "; ";
        result += write_name(dbg, "based", eng.make_value(70)) + "; ";
        result += write_name(dbg, "limit", eng.make_value(1)) + "; ";
        result += write_name(dbg, "count", eng.make_value(std::string("str"))) + "; ";
        result += read_name(dbg, "count") + "; ";
        try { result += "console " + dbg.evaluate("count = count + 1; based", 0, jai::debug::evaluation_mode::console).value + "; "; } catch (const std::exception& e) { result += std::string("console: ") + e.what() + "; "; }
        return result + read_name(dbg, "count");
    }

    // A field read and written at a stop in a method's loop (line 4), with or without a global of its name ahead of the class
    static std::string field_in_a_methods_loop(bool global) {
        return std::string(global ? "int x = 999;\n" : "") +
            "class P { int x = 5; int y = 6;\n"                // 1
            "    int run(int n) { int s = 0;\n"                // 2
            "        for (int i = 0; i < n; ++i) {\n"          // 3
            "            s += x + i;\n"                        // 4 (breakpoint)
            "        }\n"                                      // 5
            "        return s; } }\n"                          // 6
            "P p;\n"                                           // 7
            "string out = to_string(p.run(3)) + \" \" + to_string(p.x)" + (global ? " + \" global=\" + to_string(x)" : "") + ";\n";
    }

    static std::string field_in_a_methods_loop_reads(jai::engine& eng, jai::debug::controller& dbg) {
        std::string result = read_name(dbg, "x") + "; ";
        result += listed(dbg) + "; ";
        result += write_name(dbg, "x", eng.make_value(77)) + "; ";
        result += read_name(dbg, "x") + "; ";
        return result + evaluated(dbg, "x");
    }

    // A pause inside a method the VM inlines into its caller (a sibling call on the frame's object, its body's sleep(0) the sync point
    // that takes the pause the caller's arm_pause asked for), and the same method called on a field's object and on a local object
    static std::string inlined_method(const std::string& call) {
        return
            "class G {\n"                                      // 1
            "    int x = 5;\n"                                 // 2
            "    int bump(int k) {\n"                          // 3
            "        sleep(0);\n"                              // 4 (the pause)
            "        int r = x + k;\n"                         // 5
            "        return r;\n"                              // 6
            "    }\n"                                          // 7
            "    int run() {\n"                                // 8
            "        int total = 0;\n"                         // 9
            "        for (int i = 0; i < 3; ++i) { arm_pause(i == 1); total += bump(i); }\n"   // 10
            "        return total;\n"                          // 11
            "    }\n"                                          // 12
            "}\n"                                              // 13
            "class H { shared_ptr<G> n = new G(); int run() { int total = 0; for (int i = 0; i < 3; ++i) { arm_pause(i == 1); total += n.bump(i); } return total; } }\n"   // 14
            "int local_run() { G h; int total = 0; for (int i = 0; i < 3; ++i) { arm_pause(i == 1); total += h.bump(i); } return h.x * 1000 + total; }\n"   // 15
            "G g;\n"                                           // 16
            "H holder;\n"                                      // 17
            "int got = " + call + ";\n"                        // 18
            "string out = to_string(got) + \" x=\" + to_string(g.x) + \" n.x=\" + to_string(holder.n.x);\n";
    }

    // Lambdas in a method that capture its object ([this], [=] and [&] naming a field), a global of the field's name ahead of the class;
    // the lambdas' bodies stop on lines 7, 11 and 15
    static constexpr const char* lambdas_holding_the_object =
        "int x = 999;\n"                                       // 1
        "class Q {\n"                                          // 2
        "    int x = 5;\n"                                     // 3
        "    int run(int k) {\n"                               // 4
        "        int local = 10;\n"                            // 5
        "        auto f = [this, local](int a) -> int {\n"     // 6
        "            int t = a + x + local;\n"                 // 7
        "            return t;\n"                              // 8
        "        };\n"                                         // 9
        "        auto g = [=](int a) -> int {\n"               // 10
        "            int t = a + x;\n"                         // 11
        "            return t;\n"                              // 12
        "        };\n"                                         // 13
        "        auto h = [&](int a) -> int {\n"               // 14
        "            int t = a + x + local;\n"                 // 15
        "            return t;\n"                              // 16
        "        };\n"                                         // 17
        "        return f(k) + g(k) + h(k);\n"                 // 18
        "    }\n"                                              // 19
        "}\n"                                                  // 20
        "Q q;\n"                                               // 21
        "int got = q.run(1);\n"                                // 22
        "string out = to_string(got) + \" x=\" + to_string(q.x) + \" global=\" + to_string(x);\n";

    static std::string lambdas_holding_the_object_reads(jai::engine& eng, jai::debug::controller& dbg) {
        std::string result = read_name(dbg, "x") + "; ";
        result += listed(dbg) + "; ";
        result += evaluated(dbg, "x") + "; ";
        result += evaluated(dbg, "this.x") + "; ";
        result += write_name(dbg, "x", eng.make_value(77)) + "; ";
        result += read_name(dbg, "x") + "; ";
        return result + evaluated(dbg, "x");
    }

    static std::string inlined_method_reads(jai::engine& eng, jai::debug::controller& dbg) {
        std::string result;
        for (const auto& f : dbg.list_frames()) { result += f.name + ":" + std::to_string(f.line) + " "; }
        result += "; " + read_name(dbg, "x") + "; ";
        result += read_name(dbg, "k") + "; ";
        result += listed(dbg) + "; ";
        result += evaluated(dbg, "x") + "; ";
        result += write_name(dbg, "x", eng.make_value(77)) + "; ";
        result += read_name(dbg, "x") + "; ";
        return result + evaluated(dbg, "x");
    }

    // A loop the VM runs as a block, its receiver's field among what the block holds: the session arms while the loop waits in a host
    // call and takes its stop at a sync point (the budget's sample); the field set at the stop is what the loop reads next
    std::string field_set_at_a_stop_in_a_running_methods_loop(jai::backend_type type, bool reference) {
        auto eng = make_backend_engine(type);
        if (reference) { eng->vm_reference_mode(true); }
        eng->execution_budget(600.0);   // the budget's 1024-tick sample is the sync point a running loop notices the session at
        jai::stdlib::register_all(eng);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        std::promise<void> reached, armed;
        eng->add_function("arm", [&reached, armed_future = armed.get_future().share()](int64_t i) -> int64_t {
            if (i == 5) { reached.set_value(); armed_future.wait(); }
            return i;
        });
        const std::string src =
            "class P { int x = 0;\n"                                    // line 1
            "    int run() { int s = 0;\n"                              // line 2
            "        while (x < 500000) {\n"                            // line 3
            "            x += 1;\n"                                     // line 4
            "            int r = arm(x);\n"                             // line 5
            "            s += r & 1;\n"                                 // line 6 (breakpoint, set while x == 5)
            "        }\n"
            "        return s; } }\n"
            "P p;\n"
            "int spins = p.run();\n"
            "string out = to_string(p.x);\n";
        std::string script_error;
        std::string out;
        std::promise<void> detached;
        std::thread script([&, detached_future = detached.get_future()] {
            try { eng->execute(src); } catch (const std::exception& e) { script_error = e.what(); }
            detached_future.wait();
            try { out = eng->get_variable("out").to_string(); } catch (const std::exception& e) { out = e.what(); }
            eng.reset();
        });
        std::string seen = "<no stop>";
        const bool looping = reached.get_future().wait_for(kHangGuard) == std::future_status::ready;
        if (looping) { dbg.set_breakpoints("<script>", {6}); dbg.set_enabled(true); }
        armed.set_value();
        if (const auto hit = looping ? stops.wait() : std::nullopt) {
            seen = parked_read(dbg, [&] {
                std::string result = "line " + std::to_string(hit->line) + "; " + write_name(dbg, "x", eng->make_value(1000000)) + "; ";
                return result + read_name(dbg, "x");
            }).value_or("<no read>");
            dbg.clear_breakpoints();
            dbg.resume();
        }
        dbg.detach();
        detached.set_value();
        script.join();
        return seen + " | " + script_error + " | " + out;
    }

    // A posted command that lets its failure escape (an unknown name): the script stays parked, takes the next command and runs on
    // without an error; "what the next command read | the script's error | c"
    std::string a_failing_command_at_a_stop(jai::backend_type type) {
        auto eng = make_backend_engine(type);
        auto& dbg = eng->debugger();
        stop_waiter stops(dbg, stop_guard());
        dbg.set_breakpoints("<script>", {2});
        dbg.set_enabled(true);
        std::mutex m;
        std::condition_variable cv;
        bool script_done = false;
        std::string script_error;
        std::thread script([&] {
            try { eng->execute("int a = 1;\nint b = a + 1;\nint c = b + 1;\n"); } catch (const std::exception& e) { script_error = e.what(); }
            std::lock_guard<std::mutex> lk(m);
            script_done = true;
            cv.notify_all();
        });
        std::string read = "<no stop>";
        if (stops.wait()) {
            dbg.post_command([&dbg] { (void)dbg.get_variable("nope"); });
            bool answered = false;
            dbg.post_command([&] {
                std::string text = read_name(dbg, "a");
                std::lock_guard<std::mutex> lk(m);
                read = text;
                answered = true;
                cv.notify_all();
            });
            {
                std::unique_lock<std::mutex> lk(m);
                if (!cv.wait_for(lk, kHangGuard, [&] { return answered || script_done; })) { read = "<hung>"; }
                else if (!answered) { read = "<the script left its stop>"; }
            }
            dbg.resume();
        }
        dbg.detach();
        script.join();
        std::string c;
        try { c = eng->get_variable("c").to_string(); } catch (const std::exception& e) { c = e.what(); }
        return read + " | " + script_error + " | c=" + c;
    }

    // How a run is driven at each stop: one step kind, a fixed cycle of them, or breakpoints on the odd lines and a resume.
    enum class drive { into, over, mixed, odd_breakpoints };

    // Drives a whole run from its first statement on the script thread (the stop callback queues the next step before the park
    // waits) and returns the stop lines. Stops past the cap resume, so a runaway sequence still ends.
    static std::vector<int> step_line_sequence(jai::backend_type type, const std::string& src, drive how = drive::into) {
        auto eng = make_backend_engine(type, false);
        auto& dbg = eng->debugger();
        std::vector<int> lines;
        dbg.set_on_stopped([&](const jai::debug::stop_info& si) {
            lines.push_back(si.line);
            if (lines.size() > 4000 || how == drive::odd_breakpoints) { dbg.resume(); return; }
            static constexpr jai::debug::step_mode mixed[] = { jai::debug::step_mode::into, jai::debug::step_mode::into,
                jai::debug::step_mode::into, jai::debug::step_mode::over, jai::debug::step_mode::into, jai::debug::step_mode::out };
            const auto mode = how == drive::mixed ? mixed[(lines.size() - 1) % 6]
                : how == drive::over ? jai::debug::step_mode::over : jai::debug::step_mode::into;
            switch (mode) {
                case jai::debug::step_mode::over: dbg.step_over(); break;
                case jai::debug::step_mode::out: dbg.step_out(); break;
                default: dbg.step_into(); break;
            }
        });
        if (how == drive::odd_breakpoints) {
            std::vector<int> odd;
            for (int line = 1; line < 64; line += 2) { odd.push_back(line); }
            dbg.set_breakpoints("<script>", odd);
        }
        dbg.set_enabled(true);
        if (how != drive::odd_breakpoints) { dbg.request_pause(); }
        try { eng->execute(src); } catch (...) { lines.push_back(-1); }
        dbg.set_enabled(false);
        return lines;
    }

    static std::string line_list(const std::vector<int>& lines) {
        std::string out;
        for (int l : lines) { out += (out.empty() ? "" : " ") + std::to_string(l); }
        return out;
    }

    void forge_tests() override {
        test("step_into_line_sequence_through_hot_loops", [this]() {
            const std::string src =
                "int s = 0;\n"                                   // 1
                "int t = 0;\n"                                   // 2
                "for (int i = 0; i < 4; i += 1) {\n"             // 3
                "    t = t + 60;\n"                              // 4
                "    if (t > 100) { s = 0; }\n"                  // 5
                "}\n"
                "auto done = s + t;\n";                          // 7
            // one stop per statement execution: the header once, then each iteration's statements (the then-branch's
            // block holds a statement, it is not one)
            const std::string expected = "1 2 3 4 5 4 5 5 4 5 5 4 5 5 7";
            check_eq(expected, line_list(step_line_sequence(jai::backend_type::interpreter, src)));
            check_eq(expected, line_list(step_line_sequence(jai::backend_type::vm, src)), "the vm stops where the interpreter stops");
        });

        test("step_out_of_plain_exit_callees_stops_where_the_interpreter_stops", [this]() {
            // the vm's plan frames return through their plain exits under a session: a step into, over and out of each stops on the
            // interpreter's lines
            const std::string src =
                "class Box {\n"                                              // 1
                "    int n = 0;\n"                                           // 2
                "    int one(int k) {\n"                                     // 3
                "        int r = k + n;\n"                                   // 4
                "        return r;\n"                                        // 5
                "    }\n"                                                    // 6
                "    string label(int k) { return \"b\" + to_string(k); }\n" // 7
                "}\n"                                                        // 8
                "int twice(int k) {\n"                                       // 9
                "    int t = k * 2;\n"                                       // 10
                "    return t;\n"                                            // 11
                "}\n"                                                        // 12
                "function drive() -> int {\n"                               // 13
                "    shared_ptr<Box> b = make_shared<Box>();\n"              // 14
                "    int s = 0;\n"                                           // 15
                "    for (int i = 0; i < 3; ++i) {\n"                        // 16
                "        s += b.one(i);\n"                                   // 17
                "        s += twice(i);\n"                                   // 18
                "        string l = b.label(i);\n"                           // 19
                "    }\n"                                                    // 20
                "    return s;\n"                                            // 21
                "}\n"                                                        // 22
                "auto done = drive();\n";                                    // 23
            for (drive how : { drive::into, drive::over, drive::mixed, drive::odd_breakpoints }) {
                const auto interp = line_list(step_line_sequence(jai::backend_type::interpreter, src, how));
                check_eq(interp, line_list(step_line_sequence(jai::backend_type::vm, src, how)), "the vm stops where the interpreter stops");
            }
        });

        test("step_line_sequences_match_the_interpreter_over_statement_shapes", [this]() {
            struct shape { const char* name; const char* src; };
            const shape shapes[] = {
                { "untyped loop, if last", "var s = 0;\nvar t = 0;\nfor (var i = 0; i < 4; i += 1) {\n    t = t + 60;\n    if (t > 100) { s = 0; }\n}\nvar done = s;\n" },
                { "if/else blocks", "var a = 3;\nif (a > 2) {\n    a = 1;\n} else {\n    a = 2;\n}\nif (a > 2) {\n    a = 5;\n} else {\n    a = 6;\n}\nvar b = a;\n" },
                { "if/else one line", "var a = 3;\nif (a > 2) a = 1; else a = 2;\nif (a > 2) a = 5; else { a = 6; }\nvar b = a;\n" },
                { "else if chain", "var a = 0;\nfor (var i = 0; i < 4; i += 1) {\n    if (i == 0) a += 1;\n    else if (i == 1) a += 2;\n    else if (i == 2) { a += 3; }\n    else a += 4;\n}\nvar b = a;\n" },
                { "while", "var n = 0;\nwhile (n < 3) {\n    n += 1;\n}\nwhile (n < 6) n += 1;\nvar b = n;\n" },
                { "typed while", "int n = 0;\nint m = 0;\nwhile (n < 5) {\n    n += 1;\n    m += n;\n}\nauto b = m;\n" },
                { "do while", "var n = 0;\ndo {\n    n += 1;\n} while (n < 3);\nvar b = n;\n" },
                { "counted for, typed", "int s = 0;\nfor (int i = 0; i < 5; i++) {\n    s += i;\n}\nauto b = s;\n" },
                { "counted for from a name", "int lo = 1;\nint s = 0;\nfor (int i = lo; i < 5; i++) {\n    s += i;\n}\nauto b = s;\n" },
                { "counted for, the variable on the right", "int s = 0;\nint n = 4;\nfor (int i = 0; n > i; ++i) {\n    s += i;\n}\nauto b = s;\n" },
                { "counted for, the step written out", "int s = 0;\nfor (int i = 0; i < 6; i = i + 2) {\n    s += i;\n    if (s > 100) { s = 0; }\n}\nauto b = s;\n" },
                { "counted for in a function, every part respelled", "function f(int lo, int n) -> int {\n    int s = 0;\n    for (int i = lo + 1; n >= i; i = i + 1) {\n        if (i == 3) continue;\n        s += i;\n    }\n    return s;\n}\nauto b = f(0, 5);\n" },
                { "nested loops break continue", "var s = 0;\nfor (var i = 0; i < 3; i += 1) {\n    for (var j = 0; j < 3; j += 1) {\n        if (j == 1) continue;\n        if (i == 2) break;\n        s += j;\n    }\n}\nvar b = s;\n" },
                { "range for", "var s = 0;\nvar arr = [1, 2, 3];\nfor (auto x : arr) {\n    s += x;\n}\nfor (auto& y : arr) y *= 2;\nvar b = s;\n" },
                { "switch", "var r = 0;\nfor (var i = 0; i < 4; i += 1) {\n    switch (i) {\n        case 0:\n            r += 1;\n        case 1:\n            r += 2;\n            fallthrough;\n        case 2:\n            r += 3;\n        default:\n            r += 4;\n    }\n}\nvar b = r;\n" },
                { "and or chains", "var a = 1;\nvar b = 0;\nfor (var i = 0; i < 3; i += 1) {\n    if (a > 0 && b < 2 || i == 7) {\n        b += 1;\n    }\n    var c = a > 0 && b > 1;\n    if (!(a < 0 || b > 5)) a += 1;\n}\nvar d = b;\n" },
                { "ternary", "var a = 0;\nfor (var i = 0; i < 3; i += 1) {\n    a = i > 1 ? a + 10 : a + 1;\n    var c = (a > 5) ? 1 : 2;\n}\nvar d = a;\n" },
                { "return with expression", "function f(int x) -> int {\n    if (x > 2) {\n        return x * 2;\n    }\n    return x + 1;\n}\nvar s = 0;\nfor (var i = 0; i < 4; i += 1) {\n    s += f(i);\n}\nvar d = s;\n" },
                { "a graft whose body calls", "int far(int x) {\n    return x * 2;\n}\nint near(int x) {\n    if (x > 1) {\n        return far(x);\n    }\n    return x + 1;\n}\nint s = 0;\nfor (int i = 0; i < 4; i++) {\n    s = s + near(i);\n}\nauto d = s + near(5);\n" },
                { "a call-free graft holding a graft that calls", "int fact(int n) {\n    if (n <= 1) {\n        return 1;\n    }\n    return n * fact(n - 1);\n}\nint deep(int x) {\n    int f = fact(x);\n    return f + 1;\n}\nint outer(int x) {\n    int y = deep(x);\n    return y * 2;\n}\nint s = 0;\nfor (int i = 0; i < 3; i++) {\n    s = s + outer(i);\n}\nauto d = s + outer(3);\n" },
                { "typed calls in a loop", "int add(int a, int b) {\n    return a + b;\n}\nint s = 0;\nfor (int i = 0; i < 4; i++) {\n    s = add(s, i);\n}\nauto d = s;\n" },
                { "void call statement", "var total = 0;\nfunction bump(int by) {\n    total += by;\n}\nfor (var i = 0; i < 3; i += 1) {\n    bump(i);\n}\nvar d = total;\n" },
                { "lambda", "var k = 2;\nauto mul = [k](int x) {\n    return x * k;\n};\nvar s = 0;\nfor (var i = 0; i < 3; i += 1) {\n    s += mul(i);\n}\nvar d = s;\n" },
                { "class method", "class C {\n    int v = 0;\n    void add(int x) {\n        v += x;\n    }\n    int get() { return v; }\n}\nauto c = C();\nfor (var i = 0; i < 3; i += 1) {\n    c.add(i);\n}\nvar d = c.get();\n" },
                { "sibling and field receiver grafts", "class N {\n    int v = 0;\n    int twice() {\n        return v * 2;\n    }\n    void add(int x) {\n        v = v + x;\n    }\n}\nclass W {\n    shared_ptr<N> n = new N();\n    int t = 0;\n    void step(int x) {\n        n.add(x);\n        t = t + n.twice() + more();\n    }\n    int more() {\n        return t + 1;\n    }\n}\nW w = W();\nfor (int i = 0; i < 3; i++) {\n    w.step(i);\n}\nauto d = w.t;\n" },
                { "condition graft", "class N {\n    int v = 0;\n    bool big() {\n        return v > 1;\n    }\n}\nclass W {\n    shared_ptr<N> n = new N();\n    int t = 0;\n    void step(int x) {\n        n.v = x;\n        if (n.big()) {\n            t = t + 1;\n        }\n    }\n}\nW w = W();\nfor (int i = 0; i < 4; i++) {\n    w.step(i);\n}\nauto d = w.t;\n" },
                { "try catch", "var r = 0;\ntry {\n    r = 1;\n    throw \"x\";\n    r = 2;\n} catch (e) {\n    r = 3;\n}\nvar d = r;\n" },
                { "blocks and empty branches", "var a = 1;\n{\n    var b = 2;\n    a += b;\n}\nif (a > 0) { }\nif (a < 0) { } else { a += 1; }\nvar d = a;\n" },
                { "while first in a function", "function drain(int n) -> int {\n    while (n > 0) {\n        n -= 1;\n    }\n    return n;\n}\nvar s = 0;\nfor (var i = 0; i < 3; i += 1) {\n    s += drain(i);\n}\nvar d = s;\n" },
                { "while true with break", "var n = 0;\nvar m = 1;\nwhile (true) {\n    n += 1;\n    if (n > 2) {\n        break;\n    }\n}\nwhile (true) { n += 1; if (n > 5) break; }\nvar b = n;\n" },
                { "while true in a function", "function drain(int n) -> int {\n    int z = n;\n    while (true) {\n        if (n <= 0) {\n            break;\n        }\n        n -= 1;\n    }\n    return n;\n}\nvar s = 0;\nfor (var i = 0; i < 3; i += 1) {\n    s += drain(i);\n}\nvar d = s;\n" },
                { "literal conditions", "var a = 0;\nfor (var i = 0; i < 3; i += 1) {\n    if (true) {\n        a += 1;\n    }\n    if (1 < 2) a += 2;\n    if (false) {\n        a += 100;\n    } else {\n        a += 3;\n    }\n    while (false) {\n        a += 5;\n    }\n    if (true) { }\n    a = true ? a + 1 : a;\n}\nvar b = a;\n" },
                { "literal conditions in a function", "function f(int n) -> int {\n    int s = 0;\n    if (true) {\n        s += n;\n    }\n    while (true) {\n        s += 1;\n        if (s > 3) break;\n    }\n    if (false) s = 9;\n    return s;\n}\nvar r = 0;\nfor (var i = 0; i < 3; i += 1) {\n    r += f(i);\n}\nvar d = r;\n" },
                { "while true off the cell tier", "class P { int v = 0; }\nfunction drain(int n) -> int {\n    shared_ptr<P> go = new P();\n    int z = n;\n    while (true) {\n        if (go == null || n <= 0) {\n            break;\n        }\n        n -= 1;\n        if (n == 1) continue;\n        n += 0;\n    }\n    return n;\n}\nvar s = 0;\nfor (var i = 0; i < 3; i += 1) {\n    s += drain(i);\n}\nvar d = s;\n" },
                { "single statement function called twice", "function twice(int x) -> int { return x * 2; }\nvar a = twice(1);\nvar b = twice(a);\nvar c = twice(twice(b));\n" },
                { "recursion", "function fact(int n) -> int {\n    if (n <= 1) return 1;\n    return n * fact(n - 1);\n}\nvar f = fact(4);\n" },
                { "builtin callback", "function g(int x) -> int {\n    return x * 2;\n}\nvar arr = [1, 2, 3];\nvar m = array::map(arr, g);\nvar n = m.size();\n" },
                { "dot builtin callbacks", "function less(int a, int b) -> bool { return a < b; }\narray<int> arr = [3, 1, 2];\narr.sort(less);\nvar t = 0;\narr.for_each([&](int x) {\n    t += x;\n});\narr.sort([](int a, int b) -> bool { return a > b; });\nvar n = arr.filter((x) => x > 1).size();\n" },
                { "nested function and class declarations", "var r = 0;\nfor (var i = 0; i < 2; i += 1) {\n    function inner(int v) -> int { return v + 1; }\n    r = inner(r);\n}\nclass K { int z = 3; }\nauto k = K();\nvar d = r + k.z;\n" },
                { "coroutine", "coroutine gen(int n) -> int {\n    for (int i = 0; i < n; i++) {\n        yield i;\n    }\n}\nvar s = 0;\nfor (auto v : gen(3)) {\n    s += v;\n}\nvar d = s;\n" },
                { "namespace", "namespace ns {\n    int base = 4;\n    int twice(int x) { return x * 2; }\n    class P { int q = 1; }\n    int third = base + 1;\n}\nvar d = ns::twice(ns::base);\n" },
                { "return from inside a loop", "function find(int target) -> int {\n    for (int i = 0; i < 10; i++) {\n        if (i == target) {\n            return i;\n        }\n    }\n    return -1;\n}\nvar a = find(2);\nvar b = find(20);\n" },
                { "throw through a call", "function boom(int x) {\n    if (x > 1) {\n        throw \"x\";\n    }\n}\nvar r = 0;\nfor (var i = 0; i < 3; i += 1) {\n    try {\n        boom(i);\n        r += 1;\n    } catch (e) {\n        r += 10;\n    }\n}\nvar d = r;\n" },
                { "typed cell loop body", "int s = 0;\nint t = 0;\nint i = 0;\nwhile (i < 6) {\n    t = t + 3;\n    s = s + t;\n    i = i + 1;\n}\nauto d = s;\n" },
                { "a break and a continue as else arms", "var s = 0;\nfor (var i = 0; i < 7; i += 1) {\n    if (i < 5) {\n        if (i == 2) { s += 5; }\n    }\n    else\n        break;\n    if (i % 2 == 0) {\n        s += 1;\n    }\n    else\n        continue;\n    s += 10;\n}\nvar b = s;\n" },
                { "a break and a continue as else arms off the cell tier", "class P { int v = 0; }\nfunction walk(int n) -> int {\n    shared_ptr<P> go = new P();\n    int s = 0;\n    int i = 0;\n    while (go != null) {\n        i += 1;\n        if (i <= n) {\n            if (i == 2) { s += 5; }\n        }\n        else\n            break;\n        if (i % 2 == 0) {\n            s += 1;\n        }\n        else\n            continue;\n        s += 10;\n    }\n    return s;\n}\nvar d = walk(6);\n" },
            };
            std::string mismatches;
            for (const auto& sh : shapes) {
                for (auto how : { drive::into, drive::over, drive::mixed, drive::odd_breakpoints }) {
                    const auto interp = line_list(step_line_sequence(jai::backend_type::interpreter, sh.src, how));
                    const auto vm = line_list(step_line_sequence(jai::backend_type::vm, sh.src, how));
                    if (interp != vm) {
                        mismatches += std::string("\n    ") + sh.name + (how == drive::into ? " (into)" : how == drive::over ? " (over)" : how == drive::mixed ? " (mixed)" : " (breakpoints)")
                            + "\n      interpreter: " + interp + "\n      vm:          " + vm;
                    }
                }
            }
            check_eq(std::string(), mismatches);
        });

        test("native_and_source_breakpoints_with_same_spelling_remain_distinct", [this]() {
            auto eng = make_engine();
            eng->jaibite_cache(false);
            auto& dbg = eng->debugger();
            const std::string raw = "./virtual/../mixed.jai";
            const std::string canonical = std::filesystem::weakly_canonical(raw).string();
            std::vector<jai::debug::stop_info> stops;
            dbg.set_on_stopped([&](const jai::debug::stop_info& info) {
                stops.push_back(info);
                dbg.resume();
            });
            dbg.set_breakpoints(raw, {1});
            set_source_breakpoints_for_test(dbg, raw, {2});
            dbg.set_enabled(true);
            eng->execute_file_source(raw, "1;\n2;\n");
            eng->execute_file_source(canonical, "1;\n2;\n");
            dbg.set_enabled(false);
            check_eq(size_t(2), stops.size());
            check_eq(raw, stops[0].file);
            check_eq(1, stops[0].line);
            check_eq(canonical, stops[1].file);
            check_eq(2, stops[1].line);
        });

        test("execute_file_attributes_the_canonical_path_so_source_breakpoints_bind", [this]() {
            auto dir = jai::foundry::test_temp_directory() / "execute_file_canonical";
            std::filesystem::create_directories(dir);
            { std::ofstream(dir / "mixed.jai") << "var a = 1;\nvar b = 2;\n"; }
            const std::string canonical = std::filesystem::canonical(dir / "mixed.jai").string();
            const std::string mixed = dir.generic_string() + "/./" + "mixed.jai";   // forward slashes and a dot segment
            auto eng = make_engine();
            eng->jaibite_cache(false);
            auto& dbg = eng->debugger();
            std::vector<jai::debug::stop_info> stops;
            dbg.set_on_stopped([&](const jai::debug::stop_info& info) {
                stops.push_back(info);
                dbg.resume();
            });
            set_source_breakpoints_for_test(dbg, canonical, {2});
            dbg.set_enabled(true);
            eng->execute_file(mixed);
            dbg.set_enabled(false);
            check_eq(size_t(1), stops.size(), "a breakpoint set on the canonical path binds a file run through another spelling");
            if (!stops.empty()) { check_eq(canonical, stops[0].file); }
            { std::ofstream(dir / "throws.jai") << "function f() { throw \"x\"; }\nf();\n"; }
            try {
                eng->execute_file(dir.generic_string() + "/./throws.jai");
            } catch (...) {}
            auto trace = eng->last_stack_trace();
            check_false(trace.empty());
            if (!trace.empty()) { check_eq(std::filesystem::canonical(dir / "throws.jai").string(), trace[0].file); }
        });

        // a module's line between two of its imports stops like any other line, while a unit's proofs wait for the second import
        test("a_breakpoint_between_two_nested_imports_stops_and_the_load_goes_on", [this]() {
            auto dir = jai::foundry::test_temp_directory() / "between_imports";
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
            { std::ofstream(dir / "bi_a.jai") << "class BiA { int x = 2; }\n"; }
            { std::ofstream(dir / "bi_b.jai") << "class BiB { int y = 5; }\n"; }
            { std::ofstream(dir / "bi_user.jai") << "int bi_half() { BiA a; return a.x + 1; }\nint bi_use() { BiA a; BiB b; return a.x * 10 + b.y; }\n"; }
            { std::ofstream(dir / "bi_outer.jai") << "import \"bi_user.jai\";\nimport \"bi_a.jai\";\nint bi_mid = bi_half();\nimport \"bi_b.jai\";\nint bi_all = bi_use();\n"; }
            const std::string outer = std::filesystem::canonical(dir / "bi_outer.jai").string();
            auto eng = make_engine();
            eng->jaibite_cache(false);
            eng->add_include_path(dir.string());
            auto& dbg = eng->debugger();
            std::vector<jai::debug::stop_info> stops;
            dbg.set_on_stopped([&](const jai::debug::stop_info& info) {
                stops.push_back(info);
                dbg.resume();
            });
            set_source_breakpoints_for_test(dbg, outer, {3});
            dbg.set_enabled(true);
            check_eq((int64_t)28, eng->execute("import \"bi_outer.jai\";\nbi_mid + bi_all").as_int());
            dbg.set_enabled(false);
            check_eq(size_t(1), stops.size(), "the line between the imports stops once");
            if (!stops.empty()) {
                check_eq(outer, stops[0].file);
                check_eq(3, stops[0].line);
            }
            std::filesystem::remove_all(dir);
        });

        test("native_breakpoint_labels_survive_disable_and_rearm", [this]() {
            auto eng = make_engine();
            eng->jaibite_cache(false);
            auto& dbg = eng->debugger();
            const std::string first = "./virtual/../first.jai";
            const std::string second = "./virtual/../second.jai";
            std::vector<jai::debug::stop_info> stops;
            dbg.set_on_stopped([&](const jai::debug::stop_info& info) {
                stops.push_back(info);
                dbg.resume();
            });
            dbg.set_breakpoints(first, {1});
            dbg.set_enabled(true);
            eng->execute_file_source(first, "1;\n2;\n");
            check_eq(size_t(1), stops.size());

            dbg.set_enabled(false);
            check_false(dbg.sync_hot_state());
            dbg.set_breakpoints(second, {2});
            check_false(dbg.sync_hot_state());
            dbg.set_enabled(true);
            eng->execute_file_source(first, "1;\n2;\n");
            eng->execute_file_source(second, "1;\n2;\n");
            check_eq(size_t(3), stops.size(), "rearm must retain installed and queued breakpoints");
            check_eq(first, stops[1].file, "native breakpoint labels are exact, never filesystem-normalized");
            check_eq(second, stops[2].file);
            check_eq(2, stops[2].line);

            dbg.set_breakpoints(first, {2});
            dbg.clear_breakpoints();
            dbg.set_breakpoints(second, {1});
            eng->execute_file_source(first, "1;\n2;\n");
            eng->execute_file_source(second, "1;\n2;\n");
            check_eq(size_t(4), stops.size(), "clear-all must preserve its order among queued updates");
            check_eq(second, stops[3].file);
            check_eq(1, stops[3].line);
            dbg.set_enabled(false);
        });

        test("a_breakpoint_on_a_statement_that_computes_nothing_stops_in_code_that_ran_hot", [this]() {
            auto eng = make_engine();
            auto& dbg = eng->debugger();
            size_t stops = 0;
            dbg.set_on_stopped([&](const jai::debug::stop_info&) {
                ++stops;
                dbg.resume();
            });
            eng->execute("int s = 0;\nvoid f() {\n    1;\n    s += 1;\n}\nfor (int i = 0; i < 3000; ++i) { f(); }");
            dbg.set_breakpoints("<script>", {3});
            dbg.set_enabled(true);
            eng->execute("f(); f();");
            check_eq(size_t(2), stops);
            dbg.set_enabled(false);
            check_eq((int64_t)3003, eng->execute("f(); s;").as_int());
        });

        test("breakpoint_edit_while_paused_applies_at_park_exit", [this]() {
            auto eng = make_engine();
            auto& dbg = eng->debugger();
            std::vector<int> lines;
            dbg.set_on_stopped([&](const jai::debug::stop_info& info) {
                lines.push_back(info.line);
                if (lines.size() == 1) dbg.set_breakpoints("<script>", {2});
                dbg.resume();
            });
            dbg.set_breakpoints("<script>", {1});
            dbg.set_enabled(true);
            eng->execute("1;\n2;\n3;\n");
            dbg.set_enabled(false);
            check_eq(size_t(2), lines.size());
            check_eq(1, lines[0]);
            check_eq(2, lines[1]);
        });

        test("breakpoint_inspect_step_resume", [this]() {
            breakpoint_inspect_step_resume(jai::backend_type::interpreter);
        });
        test("vm_breakpoint_inspect_step_resume", [this]() {
            breakpoint_inspect_step_resume(jai::backend_type::vm);
        });
        test("loop_breakpoint_hits_each_iteration", [this]() {
            loop_breakpoint_hits_each_iteration(jai::backend_type::interpreter);
        });
        test("vm_loop_breakpoint_hits_each_iteration", [this]() {
            loop_breakpoint_hits_each_iteration(jai::backend_type::vm);
        });
        test("a_breakpoint_on_a_removed_literal_condition_stops_each_time", [this]() {
            // the vm compiles `if (true)` as its arm alone; its line still stops, where the arm begins, as the interpreter's does
            const std::string src = "auto total = 0;\nfor (auto i = 0; i < 3; i += 1) {\n    if (true) {\n        total += i;\n    }\n    if (true) { }\n}\n";
            for (auto type : { jai::backend_type::interpreter, jai::backend_type::vm }) {
                check_eq(3, breakpoint_hits(type, src, 3), "the if over its arm");
                check_eq(3, breakpoint_hits(type, src, 6), "the if over nothing");
            }
        });
        test("captured_names_at_a_closure_stop_read_alike_on_both_backends", [this]() {
            const std::string interp = captured_names_at_a_closure_stop(jai::backend_type::interpreter);
            const std::string vm = captured_names_at_a_closure_stop(jai::backend_type::vm);
            check_eq(interp, vm, "the vm's converted closure reads and sets its captured names as the interpreter's environment does");
            check_true(interp.find("r=5 c=2 s=10") != std::string::npos, interp);
        });
        test("a_field_written_at_a_stop_in_a_methods_loop_is_what_the_loop_reads_next", [this]() {
            const std::string interp = field_write_at_a_stop_in_a_methods_loop(jai::backend_type::interpreter);
            const std::string vm = field_write_at_a_stop_in_a_methods_loop(jai::backend_type::vm);
            check_eq(interp, vm, "the vm's block gives the field back at the stop and reads the debugger's write");
            check_eq(std::string("line 6; x after set=1000000 |  | 1000000"), interp, "the write is the field's value from the stop on");
        });
        test("a_field_written_at_a_stop_in_a_methods_loop_in_register_form", [this]() {
            register_form_ = true;
            check_eq(std::string("line 6; x after set=1000000 |  | 1000000"), field_write_at_a_stop_in_a_methods_loop(jai::backend_type::vm), "the loop's frame, in the register loop when the session arms");
        });
        test("frame_locals_at_breakpoint", [this]() {
            frame_locals_at_breakpoint(jai::backend_type::interpreter);
        });
        test("vm_frame_locals_at_breakpoint", [this]() {
            frame_locals_at_breakpoint(jai::backend_type::vm);
        });
        test("frame_locals_name_bare_compound_rhs", [this]() {
            frame_locals_name_bare_compound_rhs(jai::backend_type::interpreter);
        });
        test("vm_frame_locals_name_bare_compound_rhs", [this]() {
            frame_locals_name_bare_compound_rhs(jai::backend_type::vm);
        });
        test("sleep_paced_loop_stops_promptly", [this]() {
            sleep_paced_loop_stops_promptly(jai::backend_type::interpreter);
        });
        test("vm_sleep_paced_loop_stops_promptly", [this]() {
            sleep_paced_loop_stops_promptly(jai::backend_type::vm);
        });
        test("pause_wakes_a_sleeping_script", [this]() {
            pause_wakes_a_sleeping_script(jai::backend_type::interpreter);
        });
        test("vm_pause_wakes_a_sleeping_script", [this]() {
            pause_wakes_a_sleeping_script(jai::backend_type::vm);
        });
        test("sleep_zero_is_a_sync_point", [this]() {
            sleep_zero_is_a_sync_point(jai::backend_type::interpreter);
        });
        test("vm_sleep_zero_is_a_sync_point", [this]() {
            sleep_zero_is_a_sync_point(jai::backend_type::vm);
        });
        test("stack_trace_lists_every_frame_with_its_locals", [this]() {
            stack_trace_lists_every_frame_with_its_locals(jai::backend_type::interpreter);
        });
        test("vm_stack_trace_lists_every_frame_with_its_locals", [this]() {
            stack_trace_lists_every_frame_with_its_locals(jai::backend_type::vm);
        });
        test("a_construction_stops_in_each_level_with_its_frames", [this]() {
            // each constructor's activation is a frame with its parameters, the level answering at its argument's or field's line
            const std::string levels = "hook:2(v) B:12(this,y) <script>:16() | hook:2(v) A:5(this,x) B:12(this,y) <script>:16() | "
                                       "A:7(this,x) B:12(this,y) <script>:16() | hook:2(v) B:11(this,y) <script>:16() | B:13(this,y) <script>:16() | ";
            check_eq(levels, construction_stops(jai::backend_type::interpreter), "interpreter");
            check_eq(levels, construction_stops(jai::backend_type::vm), "vm");
        });
        test("a_switch_subject_held_in_a_program_scope_is_no_name_a_stop_lists", [this]() {
            const std::string interp = switch_subject_scope_locals(jai::backend_type::interpreter);
            check_eq(interp, switch_subject_scope_locals(jai::backend_type::vm), "the vm lists the names the interpreter's scopes hold");
            check_eq(std::string("<script>:5(lf,q)"), interp);
        });
        test("a_vector_handed_to_a_call_shows_in_the_calling_frame", [this]() {
            const std::string interp = a_vector_handed_to_calls(jai::backend_type::interpreter, false);
            for (const bool armed_inside : {false, true}) {
                check_eq(interp, a_vector_handed_to_calls(jai::backend_type::vm, armed_inside), armed_inside ? "a session armed inside the call" : "a session from the start");
            }
            check_true(interp.find("at=(2.0, 1.0) i=1 out=0.0 own=(0.5, 1.0, 2.0, 0.0)") != std::string::npos && interp.find("to=(14.0, 2.0)") != std::string::npos, interp);
        });
        test("locals_follow_scope_and_reads_resolve_through_it_alike_on_both_backends", [this]() {
            const std::string interp = scoped_locals(jai::backend_type::interpreter);
            check_eq(interp, scoped_locals(jai::backend_type::vm), "the vm's locals table answers as the interpreter's scopes do");
            check_eq(std::string("f:9(v=2,x=3) <script>:15() globals(g,) v=2 x=3 g=5 set v=20 | "
                                    "take:4(t=Token{n: \"tk\"}) f:12(v=1,x=3) <script>:15() globals(g,) t.n=\"tk\":string t.m=error: Token has no member 'm' | "
                                    "f:13(s=\"tk\",v=1,x=3) <script>:15() globals(g,) set v=7 set v text=error: Cannot assign string to 'v' (declared int) "
                                    "nope=error: No variable 'nope' is in scope at this stop | "
                                    "r=7 g=21 nope=error"), interp);
        });
        test("a_typed_parameter_refuses_a_write_of_another_kind_whatever_its_argument_carried", [this]() {
            const std::string set_rows = "n=error: Cannot assign string to 'n' (declared int) scale=error: Cannot assign string to 'scale' (declared float) "
                                         "on=error: Cannot assign string to 'on' (declared bool) n=20 scale=7.0 | r=29";
            for (argument_form form : { argument_form::literal, argument_form::computed, argument_form::host }) {
                for (bool via_console : { false, true }) {
                    const std::string what = std::string(form == argument_form::literal ? "literal" : form == argument_form::computed ? "computed" : "host call") +
                                             (via_console ? ", console" : ", setVariable");
                    const std::string interp = typed_parameter_writes(jai::backend_type::interpreter, false, via_console, form);
                    check_eq(interp, typed_parameter_writes(jai::backend_type::vm, false, via_console, form), what + ": vm");
                    check_eq(interp, typed_parameter_writes(jai::backend_type::vm, true, via_console, form), what + ": vm-reference");
                    if (!via_console) { check_eq(set_rows, interp, what + ": interpreter"); }
                    check_true(interp.find("n=error: ") == 0 && interp.find(" scale=error: ") != std::string::npos && interp.find(" on=error: ") != std::string::npos &&
                               interp.find("| r=29") != std::string::npos, what + ": " + interp);
                }
            }
        });
        test("a_chain_lambda_is_no_frame_of_the_stop", [this]() {
            const std::string want = "boom:3(k=4,this=W{x: 1}) f:8(q=4) <script>:11()";
            check_eq(want, chain_frames_at_a_stop(jai::backend_type::interpreter), "interpreter");
            check_eq(want, chain_frames_at_a_stop(jai::backend_type::vm), "vm");
        });
        test("the_console_calls_generic_and_bare_methods_in_a_method_frame", [this]() {
            const std::string in_int = "this.tagged<int>(7)=7 tagged<int>(8)=8 twice(extra)=10 this.twice(extra)=10 b.tagged<string>(\"q\")=\"q\" | ";
            const std::string in_string = "this.tagged<int>(7)=7 tagged<int>(8)=8 twice(extra)=\"abab\" this.twice(extra)=\"abab\" b.tagged<string>(\"q\")=\"q\" | ";
            const std::string want = in_int + in_int + in_string + in_string;
            check_eq(want, console_calls_in_a_generic_method(jai::backend_type::interpreter), "interpreter");
            check_eq(want, console_calls_in_a_generic_method(jai::backend_type::vm), "vm");
        });
        test("the_console_reaches_a_map_through_references_to_its_entries", [this]() {
            const std::string interp = references_to_entries_at_a_stop(jai::backend_type::interpreter);
            check_eq(interp, references_to_entries_at_a_stop(jai::backend_type::vm), "vm");
            check_true(interp.find("<no") == std::string::npos && interp.find("[Reference to a removed map entry]") != std::string::npos, interp);
        });
        test("a_bare_field_reads_and_writes_at_a_stop_in_a_method_as_the_statement_names_it", [this]() {
            // a field the method names bare (a base's too) answers by name, a local of its name hides it, and it hides a global of its name;
            // a set is the script's own field store and its type holds
            const std::string object = "P{b: 3, x: 5, f: 1.5, ok: true, s: \"hi\", v: 7, shadow: 1}";
            const std::string want = "line 13 x=5; f=1.5; ok=true; s=hi; v=7; b=3; shadow=100; n=1; this.x: No variable 'this.x' is in scope at this stop; this=" + object +
                "; nope: No variable 'nope' is in scope at this stop; locals(n=1,shadow=100,this=" + object + ",); x=>5; shadow=>100; set x; set f; set ok; set s; "
                "set v; set b; set shadow; set x: Cannot assign string to field 'x' of P (declared int); x=77; shadow=200; x=>77; this.x=>77 |  | "
                "278 x=77 f=2.5 ok=false s=yo v=text b=30 shadow=1 count=4 global=999";
            check_eq(want, names_at_a_stop(jai::backend_type::interpreter, false, fields_in_a_method, 13, fields_in_a_method_reads), "interpreter");
            check_eq(want, names_at_a_stop(jai::backend_type::vm, false, fields_in_a_method, 13, fields_in_a_method_reads), "vm");
            check_eq(want, names_at_a_stop(jai::backend_type::vm, true, fields_in_a_method, 13, fields_in_a_method_reads), "vm-reference");
        });
        test("a_bare_static_reads_and_writes_at_a_stop_as_the_statement_names_it", [this]() {
            // in a static method and in an instance method: the class's static and a base's answer ahead of a global of the name, a set is
            // the script's own static store (its type holds, a const one is read-only), and the Debug Console reads and writes them alike
            const std::string in_static = "line 8 count=4; based=7; limit=10; nope: No variable 'nope' is in scope at this stop; locals(k=1,); count + based=>11; set count; set based; set limit: Cannot assign to 'limit': it is read-only; set count: Cannot assign string to static 'count' of P (declared int); count=40; console 70; count=41 |  | 122 count=41 based=70 global=999";
            const std::string in_instance = "line 10 count=4; based=7; limit=10; nope: No variable 'nope' is in scope at this stop; locals(this=P{x: 1},); count + based=>11; set count; set based; set limit: Cannot assign to 'limit': it is read-only; set count: Cannot assign string to static 'count' of P (declared int); count=40; console 70; count=41 |  | 112 count=41 based=70 global=999";
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                check_eq(in_static, names_at_a_stop(type, reference, statics_at_a_stop(false), 8, statics_at_a_stop_reads), std::string(label) + ", a static method");
                check_eq(in_instance, names_at_a_stop(type, reference, statics_at_a_stop(true), 10, statics_at_a_stop_reads), std::string(label) + ", an instance method");
            }
        });
        test("a_bare_field_set_at_a_stop_in_a_methods_loop_is_what_the_loop_reads_next", [this]() {
            const std::string loop = "line 4 x=5; locals(i=0,n=3,s=0,this=P{x: 5, y: 6},); set x; x=77; x=>77 |  | 234 77";
            const std::string under_a_global = "line 5 x=5; locals(i=0,n=3,s=0,this=P{x: 5, y: 6},); set x; x=77; x=>77 |  | 234 77 global=999";
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                check_eq(loop, names_at_a_stop(type, reference, field_in_a_methods_loop(false), 4, field_in_a_methods_loop_reads), label);
                check_eq(under_a_global, names_at_a_stop(type, reference, field_in_a_methods_loop(true), 5, field_in_a_methods_loop_reads), std::string(label) + ", a global of its name");
                check_eq(std::string("line 6; set x; x=1000000 |  | 1000000"), field_set_at_a_stop_in_a_running_methods_loop(type, reference), std::string(label) + ", the loop running");
            }
        });
        test("a_bare_field_set_at_a_stop_in_a_methods_loop_in_register_form", [this]() {
            register_form_ = true;
            check_eq(std::string("line 4 x=5; locals(i=0,n=3,s=0,this=P{x: 5, y: 6},); set x; x=77; x=>77 |  | 234 77"),
                     names_at_a_stop(jai::backend_type::vm, false, field_in_a_methods_loop(false), 4, field_in_a_methods_loop_reads), "the loop");
            check_eq(std::string("line 5 x=5; locals(i=0,n=3,s=0,this=P{x: 5, y: 6},); set x; x=77; x=>77 |  | 234 77 global=999"),
                     names_at_a_stop(jai::backend_type::vm, false, field_in_a_methods_loop(true), 5, field_in_a_methods_loop_reads), "a global of its name");
            check_eq(std::string("line 6; set x; x=1000000 |  | 1000000"), field_set_at_a_stop_in_a_running_methods_loop(jai::backend_type::vm, false), "the loop running");
        });
        test("an_inlined_methods_frame_holds_its_object_as_the_called_methods_frame_does", [this]() {
            // the vm inlines the sibling call (the frame's object): its frame lists `this`, and the fields it names bare answer, as the
            // interpreter's frame of the call has them; the same method called on a field's object and on a local object
            const std::string reads = "; x=5; k=1; locals(k=1,this=G{x: 5},); x=>5; set x; x=77; x=>77 |  | ";
            const std::string sibling = "line 4 bump:4 run:10 <script>:18 " + reads + "162 x=77 n.x=5";
            const std::string field = "line 4 bump:4 run:14 <script>:18 " + reads + "162 x=5 n.x=77";
            const std::string local = "line 4 bump:4 local_run:15 <script>:18 " + reads + "77162 x=5 n.x=5";
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                check_eq(sibling, names_at_a_stop(type, reference, inlined_method("g.run()"), 0, inlined_method_reads), label);
                check_eq(field, names_at_a_stop(type, reference, inlined_method("holder.run()"), 0, inlined_method_reads), std::string(label) + ", a field's object");
                check_eq(local, names_at_a_stop(type, reference, inlined_method("local_run()"), 0, inlined_method_reads), std::string(label) + ", a local object");
            }
        });
        test("a_lambda_that_holds_the_methods_object_lists_it_and_its_fields_answer_ahead_of_a_global", [this]() {
            // [this], and [=] and [&] naming a field, capture the object: the lambda's frame lists `this`, and a bare field reads, writes and
            // evaluates through it, never the global of its name
            const std::string object = "this=Q{x: 5},); x=>5; this.x=>5; set x; x=77; x=>77 |  | ";
            const std::string this_capture = "line 7 x=5; locals(a=1,local=10," + object + "254 x=77 global=999";
            const std::string copy_capture = "line 11 x=5; locals(a=1," + object + "182 x=77 global=999";
            const std::string reference_capture = "line 15 x=5; locals(a=1,local=10," + object + "110 x=77 global=999";
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                check_eq(this_capture, names_at_a_stop(type, reference, lambdas_holding_the_object, 7, lambdas_holding_the_object_reads), std::string(label) + ", [this]");
                check_eq(copy_capture, names_at_a_stop(type, reference, lambdas_holding_the_object, 11, lambdas_holding_the_object_reads), std::string(label) + ", [=]");
                check_eq(reference_capture, names_at_a_stop(type, reference, lambdas_holding_the_object, 15, lambdas_holding_the_object_reads), std::string(label) + ", [&]");
            }
        });
        test("debug_locals_in_a_lambda_that_holds_the_object_lists_this", [this]() {
            const std::string src =
                "class Q {\n"
                "    int x = 5;\n"
                "    string run() {\n"
                "        int local = 10;\n"
                "        auto f = [this, local](int a) -> string { int t = a + x + local; return to_string(debug::locals()); };\n"
                "        auto g = [=](int a) -> string { int t = a + x; return to_string(debug::locals()); };\n"
                "        auto h = [&](int a) -> string { int t = a + x + local; return to_string(debug::locals()); };\n"
                "        auto e = [](int a) -> string { int t = a * 2; return to_string(debug::locals()); };\n"
                "        return f(1) + \" | \" + g(1) + \" | \" + h(1) + \" | \" + e(1);\n"
                "    }\n"
                "}\n"
                "string out = Q().run();\n";
            const std::string want = "{\"a\": 1, \"local\": 10, \"t\": 16, \"this\": Q{x: 5}} | {\"a\": 1, \"t\": 6, \"this\": Q{x: 5}} | "
                                     "{\"a\": 1, \"local\": 10, \"t\": 16, \"this\": Q{x: 5}} | {\"a\": 1, \"t\": 2}";
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                auto eng = make_backend_engine(type);
                if (reference) { eng->vm_reference_mode(true); }
                jai::stdlib::register_all(eng);
                std::string out;
                try { eng->execute(src); out = eng->get_variable("out").to_string(); } catch (const std::exception& e) { out = e.what(); }
                check_eq(want, out, label);
            }
        });
        test("a_static_its_qualified_call_runs_as_a_plain_function_reads_its_class_statics_at_a_stop", [this]() {
            // S::bump needs no static scope, so the vm's call by its qualified name runs a plain function of it; the debugger attaches
            // inside that frame (its arm_pause, then its sleep(0) the sync point that takes the pause), and at the stop the class's statics
            // read and write as in the static method's own frame
            const std::string statics =
                "class S {\n"                                              // 1
                "    static int count = 4;\n"                              // 2
                "    static int bump(int k) {\n"                           // 3
                "        arm_pause(k == 1); sleep(0);\n"                   // 4 (the pause)
                "        if (k > 9) { return S::bump(k - 1); }\n"          // 5
                "        int r = k * 2;\n"                                 // 6
                "        return r;\n"                                      // 7
                "    }\n"                                                  // 8
                "}\n"                                                      // 9
                "int run() { int total = 0; for (int i = 0; i < 3; ++i) { total += S::bump(i); } return total; }\n"   // 10
                "int got = run();\n"                                      // 11
                "string out = to_string(got) + \" count=\" + to_string(S::count);\n";
            const stop_reads reads = [](jai::engine& eng, jai::debug::controller& dbg) {
                std::string result = read_name(dbg, "count") + "; ";
                result += listed(dbg) + "; ";
                return result + write_name(dbg, "count", eng.make_value(40));
            };
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                check_eq(std::string("line 4 count=4; locals(k=1,); set count |  | 6 count=40"), names_at_a_stop(type, reference, statics, 0, reads), label);
            }
        });
        test("a_static_method_and_a_free_function_have_no_receiver_field", [this]() {
            const std::string statics =
                "class S {\n"                                      // 1
                "    static int count = 4;\n"                      // 2
                "    int x = 5;\n"                                 // 3
                "    static int bump(int k) {\n"                   // 4
                "        int r = k + count;\n"                     // 5 (breakpoint)
                "        return r;\n"                              // 6
                "    }\n"                                          // 7
                "}\n"                                              // 8
                "int got = S::bump(1);\n"                          // 9
                "string out = to_string(got) + \" count=\" + to_string(S::count);\n";
            const std::string free_function =
                "int g = 3;\n"                                     // 1
                "function twice(int a) -> int {\n"                 // 2
                "    int r = a * 2;\n"                             // 3 (breakpoint)
                "    return r;\n"                                  // 4
                "}\n"                                              // 5
                "int got = twice(4);\n"                            // 6
                "string out = to_string(got);\n";
            const stop_reads no_receiver = [](jai::engine& eng, jai::debug::controller& dbg) {
                std::string result = read_name(dbg, "x") + "; ";
                result += listed(dbg) + "; ";
                return result + write_name(dbg, "x", eng.make_value(1));
            };
            const std::string missing = "x: No variable 'x' is in scope at this stop; ";
            for (const auto& [label, type, reference] : {std::tuple{"interpreter", jai::backend_type::interpreter, false},
                                                         std::tuple{"vm", jai::backend_type::vm, false}, std::tuple{"vm-reference", jai::backend_type::vm, true}}) {
                check_eq("line 5 " + missing + "locals(k=1,); set " + missing.substr(0, missing.size() - 2) + " |  | 5 count=4",
                         names_at_a_stop(type, reference, statics, 5, no_receiver), std::string(label) + ", a static method");
                check_eq("line 3 " + missing + "locals(a=4,); set " + missing.substr(0, missing.size() - 2) + " |  | 8",
                         names_at_a_stop(type, reference, free_function, 3, no_receiver), std::string(label) + ", a free function");
            }
        });
        test("an_error_the_on_stopped_callback_throws_is_the_scripts_error", [this]() {
            for (const auto type : {jai::backend_type::interpreter, jai::backend_type::vm}) {
                auto eng = make_backend_engine(type);
                auto& dbg = eng->debugger();
                dbg.set_on_stopped([](const jai::debug::stop_info&) { throw jai::runtime_error("the host's callback failed"); });
                dbg.set_breakpoints("<script>", {2});
                dbg.set_enabled(true);
                std::string script_error;
                try { eng->execute("int a = 1;\nint b = a + 1;\n"); } catch (const std::exception& e) { script_error = e.what(); }
                dbg.detach();
                check_true(script_error.find("the host's callback failed") != std::string::npos, (type == jai::backend_type::vm ? "vm: " : "interpreter: ") + script_error);
            }
        });
        test("a_command_that_fails_at_a_stop_never_fails_the_script", [this]() {
            const std::string want = "a=1 |  | c=3";
            check_eq(want, a_failing_command_at_a_stop(jai::backend_type::interpreter), "interpreter");
            check_eq(want, a_failing_command_at_a_stop(jai::backend_type::vm), "vm");
        });
        test("a_commands_failure_is_its_callers", [this]() {
            for (const auto type : {jai::backend_type::interpreter, jai::backend_type::vm}) {
                auto eng = make_backend_engine(type);
                auto& dbg = eng->debugger();
                stop_waiter stops(dbg, stop_guard());
                dbg.set_breakpoints("<script>", {2});
                dbg.set_enabled(true);
                std::string script_error;
                std::thread script([&] {
                    try { eng->execute("int a = 1;\nint b = a + 1;\n"); } catch (const std::exception& e) { script_error = e.what(); }
                });
                std::string failure = "<no stop>";
                std::string read = "<no stop>";
                if (stops.wait()) {
                    auto failed = dbg.post_command([&dbg] { (void)dbg.get_variable("nope"); });
                    auto ran = dbg.post_command([&] { read = read_name(dbg, "a"); });
                    failure = "<no error>";
                    if (failed.wait_for(kHangGuard) == std::future_status::ready) {
                        try { failed.get(); } catch (const std::exception& e) { failure = e.what(); }
                    }
                    ran.wait_for(kHangGuard);
                    dbg.resume();
                }
                dbg.detach();
                script.join();
                const std::string label = type == jai::backend_type::vm ? "vm" : "interpreter";
                check_eq(std::string("No variable 'nope' is in scope at this stop"), failure, label + ": the caller's future holds the failure");
                check_eq(std::string("a=1"), read, label + ": the next command runs at the same stop");
                check_eq(std::string(), script_error, label);
            }
        });
        test("a_session_armed_inside_a_bare_sibling_call_lists_its_frames_and_writes_the_outer_slot", [this]() {
            const std::string want = "inner:8 work:11 go:16 <script>:19 b=null name=\"x\" | inner x0;inner x1;inner x2;inner x3;inner x4;inner x5;dtor;returned;";
            check_eq(want, a_session_inside_a_bare_sibling_call(jai::backend_type::interpreter, false), "interpreter");
            check_eq(want, a_session_inside_a_bare_sibling_call(jai::backend_type::vm, false), "vm");
            check_eq(want, a_session_inside_a_bare_sibling_call(jai::backend_type::vm, true), "vm-reference");
        });
        test("a_session_armed_inside_a_bare_sibling_call_in_register_form", [this]() {
            register_form_ = true;
            check_eq(std::string("inner:8 work:11 go:16 <script>:19 b=null name=\"x\" | inner x0;inner x1;inner x2;inner x3;inner x4;inner x5;dtor;returned;"),
                     a_session_inside_a_bare_sibling_call(jai::backend_type::vm, false));
        });
        test("a_write_into_a_parked_regions_locals_is_what_the_loop_reads_next", [this]() {
            for (bool through_set_variable : {false, true}) {
                const std::string how = through_set_variable ? "setVariable" : "console";
                const std::string want = a_write_into_a_parked_regions_locals(jai::backend_type::interpreter, false, through_set_variable);
                check_true(want.rfind("before ", 0) == 0 && want.find("after 1000 10.5 false") != std::string::npos, how + ": the interpreter's stop reads and writes the locals: " + want);
                check_eq(want, a_write_into_a_parked_regions_locals(jai::backend_type::vm, false, through_set_variable), how + ": vm");
                check_eq(want, a_write_into_a_parked_regions_locals(jai::backend_type::vm, true, through_set_variable), how + ": vm-reference");
                const std::string in_progress = a_write_into_a_parked_regions_locals(jai::backend_type::interpreter, false, through_set_variable, true);
                check_true(in_progress.find(" 10.5 false |") != std::string::npos, how + ": the locals the statement in progress does not read: " + in_progress);
                check_eq(in_progress, a_write_into_a_parked_regions_locals(jai::backend_type::vm, false, through_set_variable, true), how + ", the call inside the statement: vm");
                check_eq(in_progress, a_write_into_a_parked_regions_locals(jai::backend_type::vm, true, through_set_variable, true), how + ", the call inside the statement: vm-reference");
            }
        });
        test("a_write_into_a_calling_frames_locals_in_register_form", [this]() {
            register_form_ = true;
            for (bool through_set_variable : {false, true}) {
                const std::string how = through_set_variable ? "setVariable" : "console";
                check_eq(a_write_into_a_parked_regions_locals(jai::backend_type::interpreter, false, through_set_variable),
                         a_write_into_a_parked_regions_locals(jai::backend_type::vm, false, through_set_variable), how);
                check_eq(a_write_into_a_parked_regions_locals(jai::backend_type::interpreter, false, through_set_variable, true),
                         a_write_into_a_parked_regions_locals(jai::backend_type::vm, false, through_set_variable, true), how + ", the call inside the statement");
            }
        });
        test("a_write_into_a_walked_typed_arrays_elements_is_what_the_walk_reads_next", [this]() {
            for (const bool boxed : {true, false}) {
                const std::string how = boxed ? "boxed" : "inline";
                const std::string want = a_write_into_a_walked_typed_arrays_elements(jai::backend_type::interpreter, false, boxed);
                check_eq(std::string("after 300 400 500 | 72962 300 400 500"), want, how + ": the interpreter's stop writes the elements");
                check_eq(want, a_write_into_a_walked_typed_arrays_elements(jai::backend_type::vm, false, boxed), how + ": vm");
                check_eq(want, a_write_into_a_walked_typed_arrays_elements(jai::backend_type::vm, true, boxed), how + ": vm-reference");
            }
        });
        test("a_write_into_a_walked_typed_arrays_elements_in_register_form", [this]() {
            register_form_ = true;
            for (const bool boxed : {true, false}) {
                check_eq(std::string("after 300 400 500 | 72962 300 400 500"), a_write_into_a_walked_typed_arrays_elements(jai::backend_type::vm, false, boxed), boxed ? "boxed" : "inline");
            }
        });
        test("a_session_armed_mid_call_writes_a_borrowed_receivers_slot", [this]() {
            const std::string log = "work x0;work x1;work x2;work x3;work x4;work x5;dtor;returned;";
            for (bool through_set_variable : {false, true}) {
                const std::string how = through_set_variable ? "setVariable" : "console";
                const std::string want = "line 8 b=null name=\"x\" | " + log;
                check_eq(want, a_write_over_a_borrowed_receivers_slot(jai::backend_type::interpreter, false, through_set_variable), how + ": interpreter");
                check_eq(want, a_write_over_a_borrowed_receivers_slot(jai::backend_type::vm, false, through_set_variable), how + ": vm");
                check_eq(want, a_write_over_a_borrowed_receivers_slot(jai::backend_type::vm, true, through_set_variable), how + ": vm-reference");
            }
        });
        test("a_session_armed_mid_call_writes_a_borrowed_receivers_slot_in_register_form", [this]() {
            register_form_ = true;
            for (bool through_set_variable : {false, true}) {
                check_eq(std::string("line 8 b=null name=\"x\" | work x0;work x1;work x2;work x3;work x4;work x5;dtor;returned;"),
                         a_write_over_a_borrowed_receivers_slot(jai::backend_type::vm, false, through_set_variable), through_set_variable ? "setVariable" : "console");
            }
        });
        test("a_session_armed_inside_a_frame_programs_boundary_reads_and_writes_its_locals", [this]() {
            const std::string want = a_session_armed_inside_a_boundary(jai::backend_type::interpreter, false, 0);
            check_true(want.rfind("line 7 t=36 now=995 | armed;t=995;", 0) == 0, "interpreter: " + want);
            check_eq(want, a_session_armed_inside_a_boundary(jai::backend_type::vm, false, 0), "vm");
            check_eq(want, a_session_armed_inside_a_boundary(jai::backend_type::vm, true, 0), "vm-reference");
            if (jai::engine::miss_injection_available()) {
                for (uint32_t every = 1; every <= 3; ++every) { check_eq(want, a_session_armed_inside_a_boundary(jai::backend_type::vm, false, every), "vm, a miss at every " + std::to_string(every)); }
            }
        });
        test("a_session_armed_inside_a_callee_of_a_typed_frame_in_register_form", [this]() {
            register_form_ = true;
            check_eq(a_session_armed_inside_a_boundary(jai::backend_type::interpreter, false, 0), a_session_armed_inside_a_boundary(jai::backend_type::vm, false, 0));
        });
        test("a_stop_in_a_statement_carried_after_a_boundary_reads_the_programs_locals", [this]() {
            const std::string want = a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type::interpreter, false, 0);
            check_true(want.rfind("line 7 t=36;line 2 v=36 t=36; | armed;", 0) == 0, "interpreter: " + want);
            check_eq(want, a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type::vm, false, 0), "vm");
            check_eq(want, a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type::vm, true, 0), "vm-reference");
            if (jai::engine::miss_injection_available()) {
                for (uint32_t every = 1; every <= 3; ++every) { check_eq(want, a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type::vm, false, every), "vm, a miss at every " + std::to_string(every)); }
            }
        });
        test("a_stop_in_a_statement_after_a_cold_call_in_register_form", [this]() {
            register_form_ = true;
            check_eq(a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type::interpreter, false, 0),
                     a_stop_in_a_statement_carried_after_a_boundary(jai::backend_type::vm, false, 0));
        });
        test("a_write_into_a_read_only_alias_writes_the_frames_copy", [this]() {
            for (int how : {0, 1, 2, 3}) {
                const std::string label = how == 0 ? "console" : how == 1 ? "setVariable" : how == 2 ? "local" : "graft";
                const std::string want = how == 2 ? "line 14 q.x=9 | 321 321 91 21 a.x=2 w[0]=3"
                                       : how == 3 ? "line 10 p.x=9 v[0]=4 | 812 321 21 21 a.x=2 w[0]=3" : "line 10 p.x=9 v[0]=4 | 491 321 21 21 a.x=2 w[0]=3";
                unsigned long long interpreted = 0, vm = 0, reference = 0;
                check_eq(want, a_write_into_a_read_only_alias(jai::backend_type::interpreter, false, how, &interpreted), label + ": interpreter");
                check_eq(want, a_write_into_a_read_only_alias(jai::backend_type::vm, false, how, &vm), label + ": vm");
                check_eq(want, a_write_into_a_read_only_alias(jai::backend_type::vm, true, how, &reference), label + ": vm-reference");
                check_true(interpreted >= 2 && vm >= 2, label + ": the calls and the declaration took the alias: " + std::to_string(interpreted) + " " + std::to_string(vm));
                check_eq(0ull, reference, label + ": vm-reference copies");
            }
        });
        test("a_write_into_a_callbacks_aliased_element_writes_the_frames_copy", [this]() {
            const std::string want = "line 8 e.hp=5 | 2 1 2 3";
            unsigned long long interpreted = 0, vm = 0, reference = 0;
            check_eq(want, a_write_into_a_callbacks_aliased_element(jai::backend_type::interpreter, false, &interpreted), "interpreter");
            check_eq(want, a_write_into_a_callbacks_aliased_element(jai::backend_type::vm, false, &vm), "vm");
            check_eq(want, a_write_into_a_callbacks_aliased_element(jai::backend_type::vm, true, &reference), "vm-reference");
            check_true(interpreted >= 2 && vm >= 2, "each Entity took the alias: " + std::to_string(interpreted) + " " + std::to_string(vm));
            check_eq(0ull, reference, "vm-reference copies");
        });
        test("a_write_into_a_callbacks_aliased_element_in_register_form", [this]() {
            register_form_ = true;
            check_eq(std::string("line 8 e.hp=5 | 2 1 2 3"), a_write_into_a_callbacks_aliased_element(jai::backend_type::vm, false, nullptr));
        });
        test("a_call_that_copies_after_an_aliasing_call_keeps_its_copy", [this]() {
            const std::string want = "line 6 e.hp=2 | called;~Loud;returned 1 7;";
            unsigned long long interpreted = 0, vm = 0, reference = 0;
            check_eq(want, a_copy_after_an_aliasing_call(jai::backend_type::interpreter, false, &interpreted), "interpreter");
            check_eq(want, a_copy_after_an_aliasing_call(jai::backend_type::vm, false, &vm), "vm");
            check_eq(want, a_copy_after_an_aliasing_call(jai::backend_type::vm, true, &reference), "vm-reference");
            check_true(interpreted == 1 && vm == 1, "the Plain took the alias, the Loud the copy: " + std::to_string(interpreted) + " " + std::to_string(vm));
            check_eq(0ull, reference, "vm-reference copies");
        });
        test("an_aliasing_call_in_a_console_evaluation_marks_no_slot_of_the_stopped_frame", [this]() {
            const std::string want = "line 11 inner=1 log=\"\" | ~Loud;returned 11;";
            unsigned long long interpreted = 0, vm = 0, reference = 0;
            check_eq(want, an_aliasing_call_in_a_console_evaluation(jai::backend_type::interpreter, false, &interpreted), "interpreter");
            check_eq(want, an_aliasing_call_in_a_console_evaluation(jai::backend_type::vm, false, &vm), "vm");
            check_eq(want, an_aliasing_call_in_a_console_evaluation(jai::backend_type::vm, true, &reference), "vm-reference");
            check_true(interpreted == 2 && vm == 2, "the local and the evaluation's call took the alias: " + std::to_string(interpreted) + " " + std::to_string(vm));
            check_eq(0ull, reference, "vm-reference copies");
        });
        test("keyword_named_members_in_frames_and_locals", [this]() {
            keyword_named_members_in_frames_and_locals(jai::backend_type::interpreter);
        });
        test("vm_keyword_named_members_in_frames_and_locals", [this]() {
            keyword_named_members_in_frames_and_locals(jai::backend_type::vm);
        });
        test("parallel_region_atomic_to_debugger", [this]() {
            parallel_region_atomic_to_debugger(jai::backend_type::interpreter);
        });
        test("vm_parallel_region_atomic_to_debugger", [this]() {
            parallel_region_atomic_to_debugger(jai::backend_type::vm);
        });

        test("detach_wakes_a_parked_thread", [this]() {
            // A client disconnect / shutdown must force-resume a parked script, never hang.
            auto eng = jai::foundry::make_engine();
            auto& dbg = eng->debugger();

            std::mutex m;
            std::condition_variable cv;
            bool stopped = false;
            dbg.set_on_stopped([&](const jai::debug::stop_info&) {
                std::lock_guard<std::mutex> lk(m);
                stopped = true;
                cv.notify_all();
            });

            dbg.set_breakpoints("<script>", {1});
            dbg.set_enabled(true);

            std::atomic<bool> done{false};
            std::thread script([&] { eng->execute("var a = 1;\nvar b = 2;\n"); done = true; });

            {
                std::unique_lock<std::mutex> lk(m);
                check_true(cv.wait_for(lk, kHangGuard, [&] { return stopped; }));
            }
            check_true(dbg.is_paused());

            dbg.detach();                 // no resume() — detach must unblock it
            script.join();
            check_true(done.load());
        });

        test("a_park_only_command_after_the_resume_is_refused_not_kept_for_the_next_stop", [this]() {
            // The paused test and the queueing are one step under the park's lock: a command posted once the script thread has
            // left its park is refused (the connector answers "not stopped") instead of running at a later stop against it
            auto eng = jai::foundry::make_engine();
            auto& dbg = eng->debugger();
            std::mutex m;
            std::condition_variable cv;
            int stops = 0;
            bool between = false;
            bool posted = false;
            dbg.set_on_stopped([&](const jai::debug::stop_info&) { std::lock_guard<std::mutex> lk(m); ++stops; cv.notify_all(); });
            // the script holds between its stops until the late command is posted, so a loaded machine cannot miss the window
            eng->add_function("between_stops", [&] {
                std::unique_lock<std::mutex> lk(m);
                between = true;
                cv.notify_all();
                cv.wait_for(lk, kHangGuard, [&] { return posted; });
            });
            dbg.set_breakpoints("<script>", {1, 3});
            dbg.set_enabled(true);
            std::thread script([&] { eng->execute("var a = 1;\nbetween_stops();\nvar c = 3;\n"); });
            const auto wait_stops = [&](int n) {
                std::unique_lock<std::mutex> lk(m);
                return cv.wait_for(lk, kHangGuard, [&] { return stops >= n && dbg.is_paused(); });
            };
            check_true(wait_stops(1));
            int ran = 0;
            check_true(dbg.post_command_while_paused([&] { ++ran; }), "a parked thread takes the command");
            dbg.resume();
            bool left_park = false;
            {
                std::unique_lock<std::mutex> lk(m);
                left_park = cv.wait_for(lk, kHangGuard, [&] { return between; });
            }
            const bool stale = dbg.post_command_while_paused([&] { ran += 100; });
            {
                std::lock_guard<std::mutex> lk(m);
                posted = true;
            }
            cv.notify_all();
            check_true(left_park, "the script left its first park");
            check_true(wait_stops(2));
            dbg.set_enabled(false);
            script.join();
            check_false(stale, "a command posted after the park ended is refused");
            check_eq(1, ran, "only the command posted while parked ran");
        });

        test("a_detach_racing_a_stop_never_strands_the_script", [this]() {
            // A session that ends while the script thread is between its stop test and its park must not leave it parked: the park
            // used to clear the resume the detach had just requested
            auto eng = jai::foundry::make_engine();
            eng->execution_budget(0);
            auto& dbg = eng->debugger();
            std::atomic<size_t> stops{0};
            dbg.set_on_stopped([&stops](const jai::debug::stop_info&) { ++stops; });
            std::atomic<bool> finish{false};
            std::atomic<size_t> loop_heads{0};
            eng->add_function("keep_going", [&finish, &loop_heads]() { ++loop_heads; return !finish.load(); });
            std::thread script([&] { eng->execute("while (keep_going()) { sleep(0.00001); }"); });
            // once a session ends the script reaches two more loop heads (the first may have begun before the end), so no park
            // outlived it; a script that reaches none for the hang guard is parked for a session that is gone
            const auto runs_on = [&] {
                const size_t target = loop_heads.load() + 2;
                size_t seen = loop_heads.load();
                auto progressed_at = std::chrono::steady_clock::now();
                while (loop_heads.load() < target) {
                    const size_t now_seen = loop_heads.load();
                    const auto now = std::chrono::steady_clock::now();
                    if (now_seen != seen) {
                        seen = now_seen;
                        progressed_at = now;
                    } else if (now - progressed_at > kHangGuard) {
                        return false;
                    }
                    std::this_thread::yield();
                }
                return true;
            };
            size_t stranded = 0;
            std::mt19937 rng(7);
            const size_t rounds = 1000;
            for (size_t round = 0; round < rounds; ++round) {
                dbg.set_enabled(true);
                dbg.request_pause();
                const int spins = static_cast<int>(rng() % 200000);
                for (volatile int spin = 0; spin < spins; ++spin) {}
                dbg.set_enabled(false);
                if (!runs_on()) {
                    ++stranded;
                    dbg.resume();
                }
            }
            // a session that waits for its pause sees the script stop, then run on once it ends
            dbg.set_enabled(true);
            const size_t raced_stops = stops.load();
            dbg.request_pause();
            {
                size_t seen = loop_heads.load();
                auto progressed_at = std::chrono::steady_clock::now();
                while (stops.load() == raced_stops) {
                    const auto now = std::chrono::steady_clock::now();
                    if (loop_heads.load() != seen) {
                        seen = loop_heads.load();
                        progressed_at = now;
                    } else if (now - progressed_at > kHangGuard) {
                        break;
                    }
                    std::this_thread::yield();
                }
            }
            const bool waited_stop = stops.load() > raced_stops;
            dbg.set_enabled(false);
            const bool ran_after_waited_stop = runs_on();
            finish = true;
            dbg.detach();
            script.join();
            check_eq(size_t(0), stranded, "a parked thread outlived the session that stopped it (" + std::to_string(raced_stops) + " stops in " +
                std::to_string(rounds) + " rounds)");
            check_true(waited_stop, "the requested pause stopped the script");
            check_true(ran_after_waited_stop, "the script ran on after the session that stopped it ended");
        });

        // ---- cost-model benchmarks (verbose runs only; non-asserting) ----
        // The same script as Performance Benchmarks' "Hot Loop (1000 iterations)", run
        // under each debugger configuration. The loop-body statement sits on line 4 of the source.
        static constexpr const char* hot_loop_src = R"(
                auto sum = 0;
                for (auto i = 0; i < 1000; i += 1) {
                    sum += i * 2;
                }
            )";

        benchmark("Hot Loop: no debugger constructed", [this]() {
            if (!bench_eng_) bench_eng_ = jai::foundry::make_engine();
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop: controller constructed, no session", [this]() {
            if (!bench_eng_) {
                bench_eng_ = jai::foundry::make_engine();
                bench_eng_->debugger();   // = connector listening, no client attached
            }
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop: session enabled, no breakpoints", [this]() {
            if (!bench_eng_) {
                bench_eng_ = jai::foundry::make_engine();
                bench_eng_->debugger().set_enabled(true);
            }
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop: session enabled, bp in cold file", [this]() {
            if (!bench_eng_) {
                bench_eng_ = jai::foundry::make_engine();
                auto& dbg = bench_eng_->debugger();
                dbg.set_breakpoints("cold.jai", {50});   // no line in the script matches
                dbg.set_enabled(true);
            }
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop: session enabled, bp line collides", [this]() {
            if (!bench_eng_) {
                bench_eng_ = jai::foundry::make_engine();
                auto& dbg = bench_eng_->debugger();
                dbg.set_breakpoints("cold.jai", {4});    // same line as the hot statement
                dbg.set_enabled(true);
            }
            bench_eng_->execute(hot_loop_src);
        });

        // Same 5 configurations on the vm backend (the per-dispatch gate must hold the
        // vm's hot-loop band).
        benchmark("Hot Loop [vm]: no debugger constructed", [this]() {
            if (!bench_eng_) bench_eng_ = make_backend_engine(jai::backend_type::vm);
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop [vm]: controller constructed, no session", [this]() {
            if (!bench_eng_) {
                bench_eng_ = make_backend_engine(jai::backend_type::vm);
                bench_eng_->debugger();
            }
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop [vm]: session enabled, no breakpoints", [this]() {
            if (!bench_eng_) {
                bench_eng_ = make_backend_engine(jai::backend_type::vm);
                bench_eng_->debugger().set_enabled(true);
            }
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop [vm]: session enabled, bp in cold file", [this]() {
            if (!bench_eng_) {
                bench_eng_ = make_backend_engine(jai::backend_type::vm);
                auto& dbg = bench_eng_->debugger();
                dbg.set_breakpoints("cold.jai", {50});
                dbg.set_enabled(true);
            }
            bench_eng_->execute(hot_loop_src);
        });

        benchmark("Hot Loop [vm]: session enabled, bp line collides", [this]() {
            if (!bench_eng_) {
                bench_eng_ = make_backend_engine(jai::backend_type::vm);
                auto& dbg = bench_eng_->debugger();
                dbg.set_breakpoints("cold.jai", {4});
                dbg.set_enabled(true);
            }
            bench_eng_->execute(hot_loop_src);
        });
    }
};

} // namespace jai::foundry::tests

using debugger_tests = jai::foundry::tests::debugger_tests;
FOUNDRY_REGISTER(debugger_tests)
