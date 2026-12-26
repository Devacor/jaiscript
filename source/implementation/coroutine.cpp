#include "../../include/jaiscript/core/coroutine.hpp"
#include "../../include/jaiscript/core/engine.hpp"
#include "../../include/jaiscript/core/execution_backend.hpp"
#include "../../include/jaiscript/detail/arg_capture.hpp"
#include "../../include/jaiscript/core/function_binder.hpp"
#include "../../include/jaiscript/detail/class_runtime.hpp"
#include "../../include/jaiscript/detail/coroutine_snapshot.hpp"
#include "../../include/jaiscript/detail/namespace_function.hpp"
#include "../../include/jaiscript/detail/engine_access.hpp"
#include "../../include/jaiscript/detail/execution_limits.hpp"
#include "../../include/jaiscript/detail/release_machine.hpp"
#include <algorithm>
#include <utility>

namespace jai {

namespace {
// The type a coroutine declares for its yields and return; null when it declares none (var)
const type_info* declared_yield_type(const script_value& a_value) {
    const std::shared_ptr<coroutine_handle> handle = detail::coroutine_of(a_value);
    const std::shared_ptr<function_decl> function = handle ? handle->get_function() : nullptr;
    const type_info* declared = function ? function->return_type.get() : nullptr;
    return declared && declared->base_type != script_value_type::jai_any_type ? declared : nullptr;
}
}

bool detail::coroutine_slot_admits(const script_value& a_value, const type_info& a_target) {
    const auto* holder = a_value.peek_object_holder();
    if (!holder || !holder->is_coroutine_handle()) { return false; }
    const type_info* wanted = a_target.type_params.empty() ? nullptr : a_target.type_params[0].get();
    if (!wanted || wanted->base_type == script_value_type::jai_any_type) { return true; }
    const type_info* declared = declared_yield_type(a_value);
    return declared && (declared == wanted || declared->id == wanted->id);
}

uint64_t detail::coroutine_type_symbol(const script_value& a_value, engine* a_engine) {
    return engine_access::symbolize(*a_engine, coroutine_type_name(a_value));
}

std::string detail::coroutine_type_name(const script_value& a_value) {
    const type_info* declared = declared_yield_type(a_value);
    return "coroutine<" + (declared ? declared->canonical_name() : std::string("var")) + ">";
}

coroutine_contents::coroutine_contents(engine* eng)
    : yield_value_(std::monostate{}, eng)
    , result_(std::monostate{}, eng)
    , receiver_(std::monostate{}, eng) {}

bool coroutine_contents::release_next() noexcept {
    const auto let_go = [](script_value& held) {
        if (held.trivially_copies()) { return false; }
        const script_value dying = std::move(held);
        return true;
    };
    if (backend_state_) {
        if (!backend_state_->release_next()) { backend_state_.reset(); }
        return true;
    }
    if (let_go(receiver_)) { return true; }
    if (closure_env_) {
        closure_env_.reset();
        return true;
    }
    while (released_args_ < initial_args_.size()) { if (let_go(initial_args_[released_args_++])) { return true; } }
    function_.reset();
    return let_go(result_) || let_go(yield_value_);
}

coroutine_handle::coroutine_handle(engine* eng)
    : coroutine_contents(eng)
    , engine_(eng) {
    if (engine_) { detail::engine_access::register_coroutine(*engine_, this); }
}

coroutine_handle::~coroutine_handle() {
    give_back_state_charge();
    if (!engine_) { return; }
    detail::engine_access::unregister_coroutine(*engine_, this);
    detail::release_machine* m = detail::engine_access::release_machine_here(*engine_);
    if (!m) { return; }
    if (m->deferring || m->depth >= m->depth_limit) {
        detail::release_coroutine_frame(*engine_, *m, std::move(*this));
        return;
    }
    ++m->depth;
    while (release_next()) {}
    --m->depth;
}

void coroutine_handle::charge_state(detail::execution_limits& a_limits) noexcept {
    if (memory_charged_ || !a_limits.memory_armed()) { return; }
    memory_charged_ = detail::k_coroutine_state_charge;
    a_limits.memory_used += memory_charged_;
}

void coroutine_handle::give_back_state_charge() noexcept {
    if (!memory_charged_ || !engine_) { return; }
    detail::execution_limits& limits = detail::engine_access::execution_limits(*engine_);
    limits.memory_used -= std::min(limits.memory_used, memory_charged_);
    memory_charged_ = 0;
}

// What it holds dies as in the destructor. The coroutine is over: done() is true, so every resume path reaches resume_refusal
void coroutine_handle::retire() noexcept {
    give_back_state_charge();
    engine_ = nullptr;
    if (status_ != status::completed) { status_ = status::failed; }
    while (release_next()) {}
    receiver_ = script_value::outlived();
    result_ = script_value::outlived();
}

namespace {

struct scope_reference {
    std::shared_ptr<environment> scope;
    void operator()(environment*) noexcept { scope.reset(); }
};

bool holds_instance(const script_value& value) noexcept {
    return value.raw_storage_index() == script_value::TYPEID_OBJECT && !detail::handle_names_object(value) && value.unchecked_object_handle() &&
           value.unchecked_object_handle()->is_instance();
}

} // namespace

std::shared_ptr<environment> detail::coroutine_scope_hold(std::shared_ptr<environment> scope) {
    if (!scope || !scope->may_be_kept()) { return scope; }
    if (const auto* other = std::get_deleter<scope_reference>(scope)) { scope = other->scope; }   // a copied handle's: a reference of its own
    environment* const declared_in = scope.get();
    return std::shared_ptr<environment>(declared_in, scope_reference{std::move(scope)});
}

const environment* coroutine_handle::declaring_scope() const noexcept {
    const environment* const closure = closure_env_.get();
    return closure && (closure->is_method_env() || closure->is_static_method_env()) ? closure->parent_raw() : closure;
}

void coroutine_handle::set_function(std::shared_ptr<function_decl> func,
                                     const std::vector<script_value>& args,
                                     std::shared_ptr<environment> closure_env, bool a_called) {
    function_ = std::move(func);
    initial_args_.clear();
    initial_args_.reserve(args.size());
    closure_env_ = detail::coroutine_scope_hold(std::move(closure_env));
    // the call's arguments take their values at the call, a copy constructor run here included; the body binds them at the first resume. A
    // temporary only the call's list holds is the coroutine's already
    for (size_t i = 0; i < args.size(); ++i) {
        const bool temporary = detail::uniquely_held(args[i]);   // asked ahead of the coroutine's own hold
        script_value& arg = initial_args_.emplace_back(args[i]);
        if (temporary || !detail::capture_candidate(arg, detail::transient_read_marker::arg_capture_full)) continue;
        const auto binding = !function_ ? detail::arg_binding::opaque : i < function_->parameters.size() ? detail::parameter_binding(function_->parameters[i]) : detail::arg_binding::copy;
        detail::capture_argument(engine_, arg, detail::transient_read_marker::arg_capture_full, binding);
        if (binding != detail::arg_binding::copy) continue;
        const type_info* declared = i < function_->parameters.size() ? function_->parameters[i].type.get() : nullptr;
        if (declared && declared->base_type == script_value_type::jai_object_type && detail::handle_names_object(arg)) {
            if (detail::handle_holds_class(arg, std::string(declared->type_name), engine_)) { arg = detail::value_slot_object(arg, nullptr); }   // a class parameter takes the handle's object
        } else if (!detail::uniquely_held(arg) && (detail::copy_runs_copy_constructor(arg) || (a_called && holds_instance(arg)))) {
            arg = arg.clone();   // an instance capture_argument left shared refused its copy: nocopy raises here, at the call
        }
    }
}

void coroutine_handle::settle_auto_arguments(const execution_backend& backend, const std::vector<script_value>& passed) {
    for (size_t i = 0; i < initial_args_.size() && i < function_->parameters.size(); ++i) {
        if (!function_->parameters[i].follows_argument || !backend.auto_argument_is_var(passed, i)) { continue; }
        initial_args_[i] = script_value(initial_args_[i].deref());
        detail::var_stamp(initial_args_[i], nullptr, engine_);
    }
}

void coroutine_handle::do_yield(script_value value) {
    yield_value_ = std::move(value);
    status_ = status::suspended;
}

namespace {

JAI_NOINLINE checked_result<script_value> next_argument_count_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "next() takes 0 or 1 arguments ([count])");
}

JAI_NOINLINE checked_result<script_value> next_count_type_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), "next() count must be an integer");
}

JAI_NOINLINE checked_result<script_value> next_count_range_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::invalid_operation), "next() count must be at least 1");
}

JAI_NOINLINE checked_result<script_value> advance_argument_count_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "advance() takes 1 argument (the variable that receives the yielded value)");
}

JAI_NOINLINE checked_result<script_value> advance_non_lvalue_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::invalid_reference), "Cannot pass non-lvalue to reference parameter");
}

JAI_NOINLINE checked_result<script_value> result_argument_count_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "result() takes no arguments");
}

JAI_NOINLINE checked_result<script_value> outlived_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::engine_destroyed), "Value outlived its engine.");
}

JAI_NOINLINE checked_result<script_value> result_unfinished_error() {
    return checked_result<script_value>(make_error_code(runtime_error_code::invalid_operation),
        "Coroutine has not finished: result() is available once done() is true");
}

} // namespace

checked_result<script_value> coroutine_handle::next(engine* eng, script_int a_count) {
    if (a_count < 1) { return next_count_range_error(); }
    if (a_count == 1) { return resume_once(eng); }
    if (!engine_) { return resume_refusal(); }
    execution_backend* backend = detail::engine_access::get_execution_backend(*eng);
    if (backend->is_executing() || backend->is_unwinding()) { return resume_steps(*backend, a_count); }
    struct step_request { coroutine_handle* self; script_int count; } request{this, a_count};
    return detail::engine_access::checked_host_entry(*eng, [](execution_backend& a_backend, void* a_request) {
        auto* steps = static_cast<step_request*>(a_request);
        return steps->self->resume_steps(a_backend, steps->count);
    }, &request);
}

// The steps of one next(n) are one entry: the entry armed the deadline, no step re-arms it, and a step's throw ends them
checked_result<script_value> coroutine_handle::resume_steps(execution_backend& a_backend, script_int a_count) {
    struct entry_scope {
        bool& continues;
        bool saved;
        ~entry_scope() { continues = saved; }
    } scope{continues_host_entry_, continues_host_entry_};
    continues_host_entry_ = true;
    for (script_int step = 1;; ++step) {
        if (done() || status_ == status::running || uncopied_) { return resume_refusal(); }
        checked_result<script_value> result = a_backend.resume_coroutine(*this);
        if (step == a_count || !result || a_backend.is_unwinding()) { return result; }
    }
}

checked_result<script_value> coroutine_handle::next_from_script(engine* eng, const script_value* a_args, size_t a_argCount) {
    if (a_argCount == 0) { return resume_once(eng); }
    if (a_argCount > 1) { return next_argument_count_error(); }
    if (!a_args[0].is_int()) { return next_count_type_error(); }
    return next(eng, a_args[0].as_int());
}

checked_result<script_value> coroutine_handle::advance_from_script(engine* eng, const std::vector<script_value>& a_args) {
    if (a_args.size() != 1) { return advance_argument_count_error(); }
    if (status_ == status::running || uncopied_) { return resume_refusal(); }
    detail::host_reference out = detail::host_reference_argument(eng, a_args, 0, 0);
    if (!out.target.is_reference() && !out.slot.frame) { return advance_non_lvalue_error(); }
    if (done()) {
        if (!engine_) { return resume_refusal(); }
        return script_value(false, eng);
    }
    checked_result<script_value> resumed = resume_once(eng);
    if (!resumed || detail::engine_access::get_execution_backend(*eng)->is_unwinding()) { return resumed; }
    if (status_ != status::suspended) { return script_value(false, eng); }
    if (auto stored = detail::host_reference_store(eng, out.slot, out.target, std::move(resumed.value())); !stored) {
        return stored.error_value();
    }
    return script_value(true, eng);
}

void coroutine_handle::complete(const script_value& a_returned) {
    status_ = status::completed;
    result_ = a_returned.deref().clone_element();
}

checked_result<script_value> coroutine_handle::result_from_script(size_t a_argCount) const {
    if (a_argCount != 0) { return result_argument_count_error(); }
    if (!engine_) { return outlived_error(); }
    if (!done()) { return result_unfinished_error(); }
    return result_.clone_element();
}

void coroutine_handle::mark_uncopied(std::string a_name, std::string a_reason) {
    uncopied_ = std::make_unique<uncopied_state>();
    if (engine_) { uncopied_->resume_text = detail::engine_access::park_error_text(*engine_, "Cannot resume coroutine '" + a_name + "': it was not copied with its object: " + a_reason); }
    uncopied_->name = std::move(a_name);
    uncopied_->reason = std::move(a_reason);
    status_ = status::suspended;
}

checked_result<script_value> coroutine_handle::resume_refusal() const {
    if (!engine_) { return outlived_error(); }
    if (uncopied_) {
        return checked_result<script_value>(make_error_code(runtime_error_code::evaluation_failed), "{0}", uncopied_->resume_text);
    }
    if (done()) {
        return checked_result<script_value>(
            make_error_code(runtime_error_code::evaluation_failed),
            "Cannot resume a completed coroutine");
    }
    return checked_result<script_value>(
        make_error_code(runtime_error_code::evaluation_failed),
        "Coroutine is already running");
}

checked_result<script_value> coroutine_mint::operator()(const std::vector<script_value>& a_args) const {
    if (home.space && !arity_accepts(declaration->parameters, a_args.size())) [[unlikely]] { return detail::namespace_call_miss(*eng, home, a_args); }
    auto handle = std::make_shared<coroutine_handle>(eng);
    std::shared_ptr<environment> scope = closure ? closure : ended_scope.lock();
    if (code_class) {   // a member scope of its own over the declaring one, as a coroutine method's
        string_symbolizer* const symbols = detail::engine_access::get_symbolizer(*eng);
        scope = detail::coroutine_scope_hold(std::move(scope));
        scope = object.is_null() ? std::make_shared<environment>(std::move(scope), symbols, code_class)
                                 : detail::method_coroutine_scope(std::move(scope), symbols, symbols->get_this_id(), object, nullptr, code_class.get());
        handle->set_receiver(object);
    }
    handle->set_function(declaration, a_args, std::move(scope));
    handle->settle_auto_arguments(*detail::engine_access::calling_backend(*eng), a_args);
    return script_value::make_coroutine_handle(type_id, std::static_pointer_cast<void>(handle), eng);
}

checked_result<script_value> coroutine_handle::resume_once(engine* eng) {
    if (done() || status_ == status::running || uncopied_) { return resume_refusal(); }

    execution_backend* backend = detail::engine_access::get_execution_backend(*eng);
    if (backend->is_executing() || backend->is_unwinding()) { return backend->resume_coroutine(*this); }
    return detail::engine_access::checked_host_entry(*eng, [](execution_backend& be, void* self) { return be.resume_coroutine(*static_cast<coroutine_handle*>(self)); }, this);
}

} // namespace jai
