#pragma once

#include "value.hpp"
#include "runtime_errors.hpp"
#include <jaiscript/jaiscript_fwd.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/environment.hpp>
#include <memory>
#include <optional>
#include <vector>
#include <string>
#include <system_error>
#include <chrono>
#include <functional>

namespace jai {

// Forward declarations
class string_symbolizer;
class class_definition;
class class_instance;
class coroutine_handle;
namespace debug { class controller; }
namespace detail { class engine_operator_table; struct execution_limits; struct coroutine_site; struct coroutine_frame; struct coroutine_frame_view; struct profile_state; struct profile_frame_key; struct profile_section_record; }

struct script_callable;

// The declarations of one function name with distinct signatures (detail/function_overloads.hpp): each member's own function
// value beside it, so a call that selects a member runs exactly what a lone declaration of it would. A namespace's set knows its
// namespace, whose miss falls to a static method of a class sharing the namespace's name (detail/namespace_function.hpp)
struct function_overload_set {
    uint64_t name_id = 0;
    std::vector<std::shared_ptr<script_defined_function>> members;
    std::vector<script_value> values;
    detail::namespace_member home;
    bool last_on_miss = false;   // a class's static methods, whose miss calls the last declared: its parameters raise
};

// Backend-neutral payload describing a script-defined callable. Stored thunks capture
// (engine*, payload) and resolve the live backend at call time via
// engine::get_execution_backend()->execute_callable(), so no callable ever holds a
// backend or interpreter pointer.
struct script_callable {
    // bound_method: a receiver-bound method VALUE (the env method-fallback mint for
    // bare sibling calls) — this_obj + bound_dispatch (the class's methods_ dispatcher
    // value, which carries the sticky-env/body-cache state and pins the class). The
    // thunk's operator() replicates make_bound_method's exact behavior; the vm's call
    // path recovers the payload and enters the method in-loop instead.
    // overload_set: the program's or a namespace scope's declarations of one name; a call selects one member
    enum class kind_type : uint8_t { function, method, static_method, constructor, bound_method, overload_set };
    kind_type kind = kind_type::function;
    // function, overload_set: the value an ended scope's cell holds for one the scope declared (environment::end_declaring_scope); a
    // read of it in value position takes a value that holds the scope
    bool ended_scope_cell = false;

    std::shared_ptr<script_defined_function> fn;   // function (free functions, lambdas)

    // Every kind but function keeps the rest boxed, so a lambda's thunk fits std::function's inline storage
    struct extras {
        std::shared_ptr<function_decl> ast;            // method / static_method (resolved overload)
        std::shared_ptr<class_definition> cls;         // method / static_method / constructor
        std::shared_ptr<environment> definition_env;   // method / static_method / constructor
        std::optional<script_value> this_obj;          // method / bound_method ('this'; args exclude it)
        std::optional<script_value> bound_dispatch;    // bound_method: the method value to invoke
        std::shared_ptr<const function_overload_set> overloads;   // overload_set
        std::shared_ptr<environment> scope_hold;       // function, overload_set: the ended scope that declared it, held by this value outside it
    };

    script_callable() = default;
    script_callable(const script_callable& a_other) : kind(a_other.kind), ended_scope_cell(a_other.ended_scope_cell), fn(a_other.fn), extras_(a_other.extras_ ? std::make_unique<extras>(*a_other.extras_) : nullptr) {}
    script_callable(script_callable&&) noexcept = default;
    script_callable& operator=(const script_callable& a_other) {
        if (this != &a_other) {
            script_callable copy(a_other);
            *this = std::move(copy);
        }
        return *this;
    }
    script_callable& operator=(script_callable&&) noexcept = default;

    // the boxed fields to write (made on first use)
    extras& more() {
        if (!extras_) { extras_ = std::make_unique<extras>(); }
        return *extras_;
    }
    const std::shared_ptr<function_decl>& ast() const { return extras_ ? extras_->ast : empty_extras().ast; }
    const std::shared_ptr<class_definition>& cls() const { return extras_ ? extras_->cls : empty_extras().cls; }
    const std::shared_ptr<environment>& definition_env() const { return extras_ ? extras_->definition_env : empty_extras().definition_env; }
    const std::optional<script_value>& this_obj() const { return extras_ ? extras_->this_obj : empty_extras().this_obj; }
    const std::optional<script_value>& bound_dispatch() const { return extras_ ? extras_->bound_dispatch : empty_extras().bound_dispatch; }
    const std::shared_ptr<const function_overload_set>& overloads() const { return extras_ ? extras_->overloads : empty_extras().overloads; }
    const std::shared_ptr<environment>& scope_hold() const { return extras_ ? extras_->scope_hold : empty_extras().scope_hold; }
    // The function it was declared as, of an overload set the last, whose scope the set stands in; null for any other kind
    const script_defined_function* declared_function() const {
        if (kind == kind_type::overload_set) { return overloads() && !overloads()->members.empty() ? overloads()->members.back().get() : nullptr; }
        return kind == kind_type::function ? fn.get() : nullptr;
    }

private:
    static const extras& empty_extras() {
        static const extras none;
        return none;
    }
    std::unique_ptr<extras> extras_;
};

// Named trampoline for script-defined callables. Backends mint function values through
// this type (instead of an anonymous lambda) so hot call paths can recover the payload
// via std::function::target<script_callable_thunk>() and dispatch straight into their
// own call machinery — the analog of a bytecode VM's direct closure call — while any
// other caller still goes through operator() with identical behavior.
struct script_callable_thunk {
    engine* eng = nullptr;
    script_callable payload;
    checked_result<script_value> operator()(const std::vector<script_value>& args) const { return call(args, true); }
    // host_call: native code calls it (a run's sleep inside blocks); false: running script calls it (detail::call_function_value)
    checked_result<script_value> call(const std::vector<script_value>& args, bool host_call) const;
};

// Named dispatcher for script-class instance methods, stored in
// class_definition::methods_ (operator() defined in script_class.hpp). Same pattern as
// script_callable_thunk: hot call paths recover it via
// std::function::target<script_method_dispatch>() and enter the resolved method body
// directly; every other caller goes through operator() with identical behavior.
struct script_method_dispatch {
    engine* eng = nullptr;
    std::shared_ptr<class_definition> cls;
    uint64_t name_id = 0;
    std::shared_ptr<environment> definition_env;
    // Backend-owned compiled-body slot keyed by body identity, so the hot path skips
    // its body-keyed hash lookup. Method RESOLUTION still walks the live class every
    // call (hot reload). mutable: filled through the const target<>() pointer.
    mutable std::shared_ptr<void> body_cache;
    mutable const void* body_cache_key = nullptr;
    // the vm's entry plan for the overload a call's lane entered on a lean frame (vm_backend::lean_entry_plan); the interpreter ignores it
    mutable std::shared_ptr<const void> backend_entry_plan;
    // vm sticky method scope: ONE persistent method env (parent = the engine's global
    // env) reused across calls when the compiled body proves chunk::method_env_reusable
    // and the env is idle (use_count()==1; recursion/reentry falls back to the pooled
    // path). Function-value copies share the underlying dispatcher storage, so this slot
    // is per-method like body_cache. The interpreter ignores it.
    mutable std::shared_ptr<environment> backend_scope_env;
    // the overload an argument count alone picks, valid while the class's method epoch holds (class_definition's memo pattern)
    mutable const std::shared_ptr<function_decl>* resolved_memo = nullptr;
    mutable uint64_t resolved_memo_epoch = 0;
    mutable size_t resolved_memo_argc = 0;
    // the main backend's compiled function for the overload last entered, keyed by its declaration (the interpreter ignores it)
    mutable const void* backend_function_key = nullptr;
    mutable const void* backend_function = nullptr;
    mutable std::shared_ptr<const void> backend_function_pin;   // that declaration: the key never names a recycled address
    checked_result<script_value> operator()(const std::vector<script_value>& args) const;
    // The overload the arguments args[first..] call
    checked_result<const std::shared_ptr<function_decl>*> resolve(const std::vector<script_value>& args, size_t first) const;
    // The method on this_obj with the arguments args[first..] (host_call: script_callable_thunk::call's)
    checked_result<script_value> invoke(const script_value& this_obj, const std::vector<script_value>& args, size_t first, bool host_call = true) const;
};

// Script static overloads retain their identity through aliases, so argument capture can distinguish them from host calls.
struct script_static_method_dispatch {
    engine* eng = nullptr;
    std::shared_ptr<class_definition> cls;
    uint64_t name_id = 0;
    std::shared_ptr<environment> definition_env;
    std::shared_ptr<function_decl> fallback;
    // the vm's compiled-body slot for the overload last entered in-loop, keyed by its body (script_method_dispatch's)
    mutable std::shared_ptr<void> body_cache;
    mutable const void* body_cache_key = nullptr;
    // the vm's: the plain function of its one overload a call by the static's name runs where no frame of it needs the static scope and the
    // names its code was compiled over, that verdict now (vm::static_free_of_scope, 0: it does) and the class's method epoch it was asked at
    mutable script_value free_twin{std::monostate{}, static_cast<engine*>(nullptr)};
    mutable uint64_t free_names = 0;
    mutable uint64_t free_verdict = 0;
    mutable uint64_t free_epoch = 0;
    checked_result<script_value> operator()(const std::vector<script_value>& args) const { return call(args, true); }
    checked_result<script_value> call(const std::vector<script_value>& args, bool host_call) const;
};

namespace detail {
    // A function value running script calls (a call expression, an operator, an accessor): a script callable enters as the
    // script call it is and pins no run; anything else is host code, whose own calls into script pin
    checked_result<script_value> call_function_value(const script_function& function, const std::vector<script_value>& args);
}

namespace detail {
    struct parallel_method_pin_table;
    struct parallel_method_pin;

    // A nested run's failure (an include or import started by the running code), parked by the backend before the engine
    // turns it into a C++ exception and taken back by the op that started the run: the runtime error itself or the thrown
    // value, and the frames the nested run captured (its own level only; the op adds the frames at its site)
    struct nested_failure {
        bool parked = false;
        std::optional<error_propagator> error;
        std::optional<script_value> value;
        std::optional<script_exception> exception;
        std::vector<stack_frame> trace;
    };

    // A script throw on its way through host code: what a script callback the host called (a std::function made of a script
    // function, a signal's script receiver) raises for a throw it did not catch. The throw's own script_exception, carrying the
    // thrown value and the stack it was raised with, so the script it comes back to catches it by its type
    // The held value a throw rides through host code survives a snapshot the throw leaves (engine_sandbox.cpp)
    void note_thrown_through_host(held_value& a_carrier) noexcept;
    class script_throw_through_host : public script_exception {
    public:
        script_throw_through_host(const script_exception& a_raised, held_value a_value, std::vector<stack_frame> a_trace)
            : script_exception(a_raised), value(std::move(a_value)), trace(std::move(a_trace)) { note_thrown_through_host(value); }
        held_value value;
        std::vector<stack_frame> trace;
    };
}

// A suspendable run's own execution state on a backend (engine::start): what the backend changes as script runs, held apart so
// a suspended run and every other entry keep theirs (each backend derives its own)
struct backend_run_state {
    virtual ~backend_run_state() = default;
};

// The array's element a builtin's callback takes at a T& position, whose entry among the arguments is any null value
struct callback_element {
    const strong_ptr<script_array>& array;
    size_t index;
    const type_info_ptr& type;   // the array's element type (null: none)
    size_t position;
};

// The arguments of one call of a builtin's callback, where the builtin holds them: each is copied once, into the callback's parameter, and a
// handle of the builtin's own (owned, bit i) moves there. A T& position (references, bit i) names the builtin's variable itself, or the array's
// element; the variable comes back holding a reference to its value where something may have kept one
struct callback_arguments {
    script_value* const* values;
    size_t count;
    uint32_t owned = 0;
    uint32_t references = 0;
    const callback_element* element = nullptr;
};

// A builtin's callback over its calls: the function value, the script function a backend found that enters it by its plan (null: each call goes by
// the value) with its compiled body and the definitions it was found under, and the list of a call by the value, empty between calls
struct builtin_callee {
    script_value callable;   // held: a callback may replace the variable it was passed from
    engine* eng;
    const script_defined_function* function = nullptr;
    void* code = nullptr;
    uint64_t definitions = 0;
    void* entered = nullptr;   // the record the last call ran on, where its frame still stands for the next one (vm_backend::callback_stands)
    std::vector<script_value> list;
};

// a call by the function value, over a list the call owns: each T& position a reference to the variable, boxed in place, or to the element
checked_result<script_value> call_function_value(execution_backend* backend, builtin_callee& callee, const callback_arguments& args);

/**
 * Abstract interface for script execution backends.
 * This allows us to have both interpreter and bytecode VM implementations.
 */
// a running function's parameters of an object type, by name (detail::object_parameters): what a predicate over its frame reads beside
// its body
using frame_parameters = std::vector<std::pair<std::string_view, const type_info*>>;

namespace detail { struct reflected_arguments; }

class execution_backend {
    friend struct detail::reflected_arguments;
protected:
    const detail::reflected_arguments* reflected_ = nullptr;
public:
    virtual ~execution_backend() = default;

	// A parallel chunk's call of a class operator through its region pin (self the receiver); nullopt when this backend is not a
	// parallel worker or the region pinned no such operator of self's class
	virtual std::optional<checked_result<script_value>> parallel_operator_call(const script_value&, uint64_t, std::vector<script_value>) { return std::nullopt; }

	// one call of a builtin's callback
	virtual checked_result<script_value> call_back(builtin_callee& callee, const callback_arguments& args) { return call_function_value(this, callee, args); }

	// Cold library bridge: sorting uses the backend's ordinary < expression semantics.
	// Primitive buffers bypass this only while the backend's < has no global override.
	virtual checked_result<bool> language_less(const script_value&, const script_value&) = 0;
	virtual checked_result<bool> language_equal(const script_value&, const script_value&) = 0;
	// self's method name_id called with no arguments (a class value map key's hash())
	virtual checked_result<script_value> invoke_method(const script_value& self, uint64_t name_id) = 0;
	virtual bool native_less_available() const = 0;
	virtual checked_result<script_value> array_transform(uint64_t, script_value&, const std::vector<script_value>&) = 0;
	virtual checked_result<script_value> map_transform(uint64_t, script_value&, const std::vector<script_value>&) = 0;
	// a transform whose container argument is a declared container reference over an untyped container (declared: that container type):
	// a method that calls back per element runs its untyped instantiation (builtin_method_registries::untyped_array_callbacks)
	virtual checked_result<script_value> untyped_transform(bool map, uint64_t member, const type_info&, script_value& self, const std::vector<script_value>& args) {
		return map ? map_transform(member, self, args) : array_transform(member, self, args);
	}

    // Parallel workers: barrier-provisioned class-method pins for the active region
    // (null outside regions and on engine backends). A worker method wall consults it —
    // a hit dispatches on worker-private state, a miss is an admission verdict.
    virtual void set_parallel_method_pins(const detail::parallel_method_pin_table*) = 0;
    // A parallel worker's backend: its root environment, its environment epoch sink, its slice of the limits and its budget
    virtual void configure_parallel_worker(std::shared_ptr<environment> root_env, string_symbolizer* env_epoch_sink,
                                           detail::execution_limits* worker_limits, std::chrono::nanoseconds budget) = 0;

    // Debugger hook: engine::debugger() wires the controller here.
    virtual void set_debug_controller(debug::controller*) = 0;
    virtual cell_counters cells_counters() const { return {}; }

    // Innermost active environment during execution — the debugger enumerates in-scope
    // locals from it while parked.
    virtual std::shared_ptr<environment> get_current_environment() const = 0;

    // The call stack a parked debugger shows: innermost first, each frame named and located as an error trace has it,
    // the top level ("<script>") last while a top-level run is in flight
    virtual std::vector<stack_frame> debug_frames() const = 0;
    // Every name in scope at debug_frames()[frame]'s statement but the program's: its parameters and reached locals (an inner
    // declaration hiding an outer one), a closure's captures, `this`, and the block scopes of the top level; an inlined call's
    // own. A plain function never shows its caller's scopes.
    virtual std::vector<std::pair<std::string, script_value>> get_frame_locals(size_t frame) const = 0;
    // The storage `name` resolves to among debug_frames()[frame]'s own names (get_frame_locals' names but `this`): the innermost
    // declaration of a slot local, a closure's captured name, a block scope's variable; null for the program's names
    virtual script_value* debug_local_storage(const std::string& name, size_t frame) = 0;
    // The class whose statics a bare name in debug_frames()[frame] reaches (a method's class, static or instance); null for none
    virtual class_definition* debug_frame_statics(size_t frame) = 0;
    // The call depth the statement hook reports for a stop here (the step-over/out base)
    virtual int debug_depth() const = 0;
    // A debug sync point (script thread only): pull the controller's transport state into the statement gate
    virtual void sync_debug_hook() = 0;
    // A stop taken inside a statement rather than at its start (a sleep): the innermost frame's statement counts as entered, so a
    // step from it goes on to the next one
    virtual void debug_settle_statement() {}
    // Before frames are read while no session is armed (debug::locals, an uncaught error's dump): every value a frame holds
    // outside its slots (the VM's cells) goes back to them, and it keeps running as it was
    virtual void debug_settle_frames() {}
    // Before the debugger writes (a console evaluation, a set), ahead of reading the names the write goes through: every frame slot
    // holding its caller's object read-only (a by-value parameter or local bound without its copy) takes its own copy
    virtual void debug_own_aliases() {}
    // Ahead of any structural change to an array whose live_elem_refs > 0: mint counted element places naming a_array (or all if null)
    // into reference_holders linked in view_head before change_element_views walks it
    virtual void mint_element_places(const script_array*) noexcept {}
    // The same for the places of a map's entries (script_map::entry_places)
    virtual void mint_entry_places(const script_map&) noexcept {}
    // An element place gave way to its holder, which its record keeps (record.elem_minted) at this stack position until the frame exits;
    // SIZE_MAX: its slot took the holder
    virtual void note_minted_elem_place(size_t /*position*/, bool /*of_container*/) noexcept {}
    // A place over a frame's local gives way to its holder: the slot's value moves to a cell both share
    virtual void box_placed_local(script_value&) {}
    // On the engine's backend, as a parallel region starts: it runs nothing until the region ends, and the workers have backends of their own
    virtual void parallel_region_starts() noexcept {}
    // reflect::instances' class-value locals (detail/value_locals.hpp): the objects of a_class the locals of every frame the engine's runs
    // hold, outermost call first (the runs a nested one stands on, outermost first, then the running one, then the suspended ones in
    // the engine's order), each frame's in slot order
    virtual void collect_value_locals(const class_definition*, std::vector<script_value>&) {}
    // The name of the function a frame of every run runs whose body (with its parameters) the predicate picks (a call frame, the VM's inlined callee standing at a
    // frame's ip as the interpreter's frame does), else empty: what a retype (detail/redeclaration.hpp) or a change of a name's const-ness
    // (engine::change_const) asks of the code running now
    virtual std::string frame_where(const std::function<bool(const block_stmt*, const frame_parameters*)>&) { return {}; }
    // A program variable or a field (name_binding::origin_program / origin_field) whose declared type a redeclaration or a class reload
    // changed: what the VM compiled against the old type compiles again
    virtual void retyped(uint64_t, uint8_t, const type_info*, const type_info*) {}
    // A program variable whose const-ness a re-run changed in place, the loaded units' stamps judged again: what the VM built from a body
    // that writes it, or uses it as the const guard judges, compiles again (block_stmt::program_writes, program_uses)
    virtual void const_changed(uint64_t) {}
    // A program function's name a declaration bound to another body than the one it held: what the VM inlined of the earlier body
    // stops standing
    virtual void callee_rebound(uint64_t) {}
    // The debugger evaluates on the parked thread through a nested execute, which resets the run's exception in flight: begin saves
    // it and the budget (the evaluation's own deadline holds while a session is armed), end restores both, whatever the evaluation did
    virtual void begin_debug_evaluation(std::chrono::nanoseconds budget) = 0;
    virtual void end_debug_evaluation() = 0;
    // What a fold of a method's bare program-scope read rests on moved (the VM's proven reads): any class's member layout, a
    // program-scope binding of a name
    virtual void note_layout_move() noexcept {}
    virtual void note_program_binding(uint64_t) noexcept {}
    // a limit, the debugger or a name's versions changed what a backend's calls must ask
    virtual void call_gates_changed() noexcept {}
    // a reload left a class abstract that was not: what the backend cached to construct it asks again
    virtual void class_became_abstract(const class_definition&) {}
    // the first class that can run a writing operator or conversion, or the first callee that may take by reference what it took by value:
    // code compiled on the contrary is entered no more
    virtual void drop_outdated_code() {}
    // a class declaration moved a super:: call's stamp (call_expr::pure_super): what was compiled over the old one goes
    virtual void super_stamps_moved() {}
    // a script class was declared again: its constructors that run now and still construct their bases take the level's initializers as they are now
    virtual void class_declared_again(const class_definition&) {}

    // Core execution
    virtual script_value execute(const std::vector<declaration_ptr>& declarations) = 0;

    // Pre-parsed execution (engine::execute(jaibite&)). compiled_slot is a caller-owned
    // cache the backend may fill with a compiled artifact keyed to these declarations
    // (the vm stores its chunk there; the default ignores it and re-walks the AST).
    virtual script_value execute(const std::vector<declaration_ptr>& declarations, std::shared_ptr<void>& compiled_slot) {
        (void)compiled_slot;
        return execute(declarations);
    }

    // Textual execution (include): the declarations run in the backend's CURRENT environment under the running
    // unit, as if written at the include site
    virtual script_value execute_textual(const std::vector<declaration_ptr>& declarations, std::shared_ptr<void>& compiled_slot) = 0;

    virtual void prepare_for_execution() = 0;

    // Execute a script-defined callable (see script_callable). For kind::method the
    // receiver rides in payload.this_obj() and args exclude it.
    virtual checked_result<script_value> execute_callable(const script_callable& payload, const std::vector<script_value>& args) = 0;
    // execute_callable over args[first..]: the arguments after a receiver the caller's list carries ahead of them
    virtual checked_result<script_value> execute_callable_from(const script_callable& payload, const std::vector<script_value>& args, size_t first) {
        if (first == 0) { return execute_callable(payload, args); }
        const std::vector<script_value> rest(args.begin() + static_cast<std::ptrdiff_t>(first), args.end());
        return execute_callable(payload, rest);
    }
    // The overload a method dispatcher resolved, entered on this_obj with args[first..]
    virtual checked_result<script_value> execute_method_from(const script_method_dispatch& dispatch, const std::shared_ptr<function_decl>& ast,
                                                             const script_value& this_obj, const std::vector<script_value>& args, size_t first) {
        script_callable payload;
        payload.kind = script_callable::kind_type::method;
        payload.more().ast = ast;
        payload.more().cls = dispatch.cls;
        payload.more().definition_env = dispatch.definition_env;
        payload.more().this_obj = this_obj;
        return execute_callable_from(payload, args, first);
    }

    // Field initializers for an instance created OUTSIDE construction (engine::extend,
    // archive load): the declared initializers run chain-root first in declaration order
    // with 'this' bound, exactly as construction seeds them, parented on the global
    // environment. No ctor body.
    virtual void apply_field_initializers(const strong_ptr<class_instance>& instance,
                                          const std::shared_ptr<class_definition>& class_def) = 0;
    // A fresh layer (an extended object that held no script fields): every field's starting value at once, from what the
    // class's first fresh layer held after its defaults and initializers, when those are all constants. False: the caller
    // seeds defaults and runs apply_field_initializers, then hands the result to note_fresh_layer_fields.
    virtual bool seed_fresh_layer_fields(const strong_ptr<class_instance>&, const std::shared_ptr<class_definition>&) { return false; }
    virtual void note_fresh_layer_fields(const strong_ptr<class_instance>&, const std::shared_ptr<class_definition>&) {}
    
    // Variable access (needed by engine)
    virtual script_value get_variable(const std::string& name) const = 0;
    virtual bool has_variable(const std::string& name) const = 0;
    
    virtual void define_variable(const std::string& name, const script_value& value) = 0;
    // Instance-variable scope for execute(script, locals): rooted at the global env so a
    // reentrant run adopts it instead of bare global (receivers fired mid-script see their args)
    virtual void push_instance_scope() = 0;
    virtual void pop_instance_scope() = 0;
    
    // Configuration
    virtual void set_execution_budget(std::chrono::nanoseconds) = 0;
    // Moves the running deadline later by work the engine did for the script that is not the script's (building a thread pool)
    virtual void extend_execution_deadline(std::chrono::nanoseconds) = 0;
    // The running execute's deadline (a default time point when no budget is armed): what the extension moved, read as is
    virtual std::chrono::steady_clock::time_point execution_deadline() const = 0;
    // One read of the clock for the running entry, between the backend's own samples (detail::budget_clock_spent): a builtin's
    // work poll asks it (detail/work_budget.hpp). True once the budget is spent, the terminal latch set.
    virtual bool budget_spent_now() = 0;
    // A host entry about to hand the host a success: true when it outran its budget (detail::budget_overrun_at_return)
    virtual bool budget_overrun_at_return() = 0;
    // ANY user binary-operator / "[]" override registered: transient subscript reads fall
    // back to the reference mint (see detail/transient_read.hpp).
    virtual void set_has_custom_binary_ops(bool) = 0;
    // Engine-owned flat operator dispatch table (detail/operator_table.hpp): backends
    // resolve global operator overrides through it instead of probing environments.
    // Outlives the backend.
    virtual void set_operator_table(const detail::engine_operator_table*) = 0;
    virtual void set_class_lookup_callback(std::function<std::shared_ptr<class_definition>(const std::string&)> callback) = 0;
    virtual void set_engine_reference(engine* engine_ref) = 0;
    
    // cast<T>(v) asks for v's conversion to T, an explicit one included: the typed slot's script rows take the request once, before
    // any conversion body runs (detail::convert_typed_slot_script_rows_impl)
    virtual void request_explicit_conversion() noexcept = 0;
    virtual bool take_explicit_conversion_request() noexcept = 0;

    // Exception handling
    virtual bool is_unwinding() const = 0;
    virtual const script_exception& get_current_exception() const = 0;
    // The value a script throw carries while it unwinds (null otherwise: a caught exception is its handler's, not in flight)
    virtual const script_value* unwinding_value() const noexcept = 0;
    // The unwind ends here and lets go of what it carried
    virtual void drop_unwind() noexcept = 0;
    // The unwind a script callback the host called ended with leaves script as a C++ exception, and the backend unwinds no
    // more: a thrown value as a detail::script_throw_through_host, a run-time error as a runtime_error with its text
    [[noreturn]] virtual void throw_unwind_to_host() = 0;
    // A C++ exception coming back into script: one carrying a throw of this engine's script unwinds again with its value,
    // place and stack (true); any other is left to the caller (false)
    virtual bool resume_throw_from_host(const std::exception& e) = 0;
    // Runs a callback isolated from any outer script exception in flight: if the callback leaves
    // the backend unwinding, absorbs the inner exception text into `inner_error` and restores the
    // outer unwinding state untouched.
    virtual void run_isolated_hook(void (*fn)(void*), void* ctx, std::string& inner_error) {
        fn(ctx);
        (void)inner_error;
    }

    // Caller's access context at builtin-call time (reflect::set/invoke enforcement:
    // a builtin invocation does not push a script frame, so the backend's current
    // environment belongs to the caller). Null = top-level / free-function context.
    virtual const class_definition* current_access_context() const = 0;

    // True while a script is running on this backend (live frames / a top-level
    // execute in flight). The host-boundary discriminator: a stored-callable
    // invocation at is_executing()==false is a fresh host entry (same rule as the
    // backends' host-level resume detection), so an uncaught script throw converts
    // to a thrown script_exception there instead of staying a latched flag.
    virtual bool is_executing() const = 0;
    // Whether args[i], what the call being made passes, makes an auto parameter a var: the script's own expression for it has no static
    // type, or no expression gives it (an operator's operand, a setter's value, a builtin's own). A C++ caller's value keeps its type
    virtual bool auto_argument_is_var(const std::vector<script_value>& args, size_t i) const = 0;
    // The unit of the running code, derived from the executing frame: a function's own
    // stamp, the run's at top level. The symbolizer's ambient stamp is written only while a name has versions;
    // sync_unit re-aligns it with the executing frame after a nested run.
    virtual unit_stamp current_unit() const = 0;
    virtual void sync_unit() = 0;

    // A nested run (an include or import started by the running code) that ends unwinding parks its failure here before
    // the engine turns it into a C++ exception; the include/import op that started it takes it back into the outer run
    virtual void park_nested_failure() = 0;

    // Stack trace captured at the last unwind
    virtual std::vector<stack_frame> last_stack_trace() const = 0;
    virtual std::string format_stack_trace() const = 0;

    // The file stamped on the innermost executing statement (empty when no frame names one)
    virtual std::string current_source_file() const = 0;

    // Shelve/restore the in-flight call's argument metadata around an external (C++)
    // invocation of a script function (see engine::external_call_guard)
    virtual void push_external_call_scope() = 0;
    virtual void pop_external_call_scope() = 0;
    // A host callable's non-const T& argument: the reference a script T& parameter would bind for argument `index` of the
    // call in flight, or a non-reference when the argument names no lvalue or no script site
    // made this call; for an unboxed frame-slot local its value, with `slot` naming it for host_slot_store.
    // args is what the callable received, `offset` leading entries (a receiver) ahead of the arguments. written: the callable stores back
    // through it, which a const's place refuses.
    virtual checked_result<script_value> host_reference_argument(const std::vector<script_value>& args, size_t index, size_t offset,
                                                                 host_slot& slot, bool written) = 0;
    // A host mutating an argument in place needs the const check without binding a reference to the caller's variable.
    virtual checked_result<void> host_write_guard(const std::vector<script_value>& args, size_t index, const script_value* bound = nullptr) = 0;
    // A registered operator's right operand, held with its place (detail::hold_operand), bound as taker takes it: the place for a T& taker stores back
    // through, else its value
    virtual checked_result<void> bind_table_operand(const script_value& taker, std::string_view name, script_value& operand) = 0;
    // The store back into a local host_reference_argument named by its slot (the variable's own table)
    virtual checked_result<void> host_slot_store(const host_slot& slot, script_value& value) = 0;
    // A host calling a script function while no script runs: the deadline arms from the current budget and the entry's
    // limits reset, as at a top-level execute or resume
    virtual void begin_host_call() = 0;
    // A script callable called from C++ over `count` values the caller holds in a row
    virtual checked_result<script_value> call_from_host(const script_callable& payload, script_value* args, size_t count) {
        std::vector<script_value> list(std::make_move_iterator(args), std::make_move_iterator(args + count));
        auto result = execute_callable(payload, list);
        std::move(list.begin(), list.end(), args);   // they die where the caller's do
        return result;
    }
    // An outermost host entry returned (a host call, a coroutine resume, a run's switch): where code a reload replaced is freed
    virtual void end_host_entry() {}
    // The argument list a call owns from here (a prvalue in it binds as its parameter, as a call site's does); returns the
    // previous owner for the caller to restore
    virtual std::vector<script_value>* exchange_owned_arguments(std::vector<script_value>* args) = 0;

    // Coroutine resume
    virtual checked_result<script_value> resume_coroutine(coroutine_handle& handle) = 0;
    // A paused coroutine as data (detail/coroutine_snapshot.hpp). The site a suspended coroutine is paused at, by its number in
    // a_sites, and its frame there; false when the frame is not one a site describes
    virtual bool paused_coroutine_frame(coroutine_handle& a_handle, const std::vector<detail::coroutine_site>& a_sites, uint32_t& a_site,
                                        detail::coroutine_frame_view& a_frame) = 0;
    // A created coroutine paused at a site with the frame given, as if it had run to that yield; false leaves it created
    virtual bool pause_coroutine_at(coroutine_handle& a_handle, const std::vector<detail::coroutine_site>& a_sites, uint32_t a_site,
                                    detail::coroutine_frame&& a_frame) = 0;

    // Suspendable runs (engine::start): a fresh state, the O(1) exchange of the live state with a run's at every switch, a
    // finished run's state made fresh again for reuse, and a failed run's stack trace taken into the live state
    virtual std::unique_ptr<backend_run_state> make_run_state() = 0;
    virtual void swap_run_state(backend_run_state& state) noexcept = 0;
    virtual void reset_run_state(backend_run_state& state) = 0;
    virtual void adopt_run_trace(backend_run_state& state) = 0;

    // Backend name for debugging/logging
    virtual std::string get_backend_name() const = 0;
    // A value's text as string + value spells it: a class's own to_string() when it declares one
    virtual checked_result<std::string> text_of(const script_value& v) = 0;

    // The profiler (detail/profiler.hpp): the state this backend samples into while the engine profiles; null stops it
    virtual void profile_attach(std::shared_ptr<detail::profile_state>) {}
    // The running stack as a profile path, outermost first: a parallel region's workers root their samples under it
    virtual void profile_path(std::vector<detail::profile_frame_key>&) const {}
    // The state this backend's script markers (profile::scoped, profile::count) count into; null while the engine is not profiling
    virtual std::shared_ptr<detail::profile_state> profile_marks() const { return nullptr; }
    // A section's edge on a backend that samples: a stretch of the interval or more since its last look, which no poll fell in, is
    // charged to the stack as it stands, and a section opening here takes the innermost frame as its opener
    virtual void profile_section_edge(detail::profile_section_record* /*opening*/) {}
    // Called only on depth-0 structural sandbox rollback to drop inline caches / compiled chunks referencing rolled-back decls
    virtual void invalidate_sandbox_caches() {}
};

using execution_backend_ptr = std::unique_ptr<execution_backend>;

namespace detail {
    // The tree-walking interpreter is linked only into the parity verifiers (jaiscript_interpreter, JAISCRIPT_INTERPRETER);
    // a build without it answers false and null
    bool interpreter_compiled() noexcept;
    std::unique_ptr<execution_backend> make_interpreter_backend(string_symbolizer* symbolizer, std::shared_ptr<environment> global_env);
}

} // namespace jai
