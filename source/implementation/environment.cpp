#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/member_scope.hpp>
#include <jaiscript/detail/typed_slot.hpp>
#include <jaiscript/detail/value_locals.hpp>
#include <jaiscript/core/overload_resolution.hpp>
#include <jaiscript/core/coroutine.hpp>
#include <algorithm>
#include <cstdint>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// GetCurrentThreadStackLimits needs the Windows 8 API surface; MinGW headers
// default _WIN32_WINNT lower and hide it (MSVC's default is already high enough)
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0602
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sys/resource.h>
#endif

#if defined(__GLIBC__)
extern "C" void* __libc_stack_end;   // glibc: the top of the initial thread's stack
#endif

namespace {
// The method-kind fallback reaches the receiver's members by bare name: access applies as at every bare-name site
// (detail::bare_member_access's rule; ctx = the class whose method body runs)
inline jai::checked_result<void> receiver_member_access(const jai::environment& env, const jai::class_instance& instance, uint64_t id) {
    const jai::class_definition* def = instance.get_class_definition();
    if (!def || !def->chain_has_nonpublic()) [[likely]] { return {}; }
    return jai::detail::enforce_member_access(def, id, env.find_access_context());
}

inline jai::script_value* method_static_cell(const jai::environment& env, const jai::class_instance& instance, uint64_t id) {
    return jai::detail::bare_static_cell(env.get_access_context(), instance.get_class_definition(), id, env.region_pins());
}
}

namespace jai {

namespace detail {

namespace {
#if !defined(_WIN32)
// A stack the OS calls unlimited (glibc's main thread under ulimit -s unlimited) counts this much below its top, the reservation an
// engine::start fiber takes at most
constexpr std::uintptr_t k_unbounded_stack = std::uintptr_t(1) << 30;

std::uintptr_t lowest_of(std::uintptr_t high, std::uintptr_t size) noexcept {
    if (size == 0 || size > k_unbounded_stack) { size = k_unbounded_stack; }
    return high > size ? high - size : 0;
}
#endif

// Per-thread OS query, no static state: the lowest usable address of the stack the caller runs on (0: unknown). An engine::start run
// runs on its fiber's own stack; Windows keeps the thread's stack fields on it while it runs, elsewhere the fiber says.
std::uintptr_t native_stack_floor() noexcept {
    const std::uintptr_t here = native_stack_here();
#if defined(_WIN32)
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    (void)here;
    return static_cast<std::uintptr_t>(low);
#else
    std::uintptr_t low = 0, high = 0;
    if (running_fiber_stack(low, high) && here >= low && here < high) { return low; }
#if defined(__GLIBC__)
    // the initial thread: its top and RLIMIT_STACK, without pthread_getattr_np's walk of /proc/self/maps
    const auto top = reinterpret_cast<std::uintptr_t>(__libc_stack_end);
    rlimit limit{};
    if (top > here && getrlimit(RLIMIT_STACK, &limit) == 0) {
        const std::uintptr_t size = limit.rlim_cur == RLIM_INFINITY ? 0 : static_cast<std::uintptr_t>(limit.rlim_cur);
        const std::uintptr_t floor = lowest_of(top, size);
        if (here >= floor) { return floor; }
    }
#endif
#if defined(__APPLE__)
    const auto apple_top = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(pthread_self()));
    return lowest_of(apple_top, static_cast<std::uintptr_t>(pthread_get_stacksize_np(pthread_self())));
#elif defined(__linux__)
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) != 0) { return 0; }
    void* address = nullptr;
    size_t size = 0;
    const bool known = pthread_attr_getstack(&attr, &address, &size) == 0 && address;
    pthread_attr_destroy(&attr);
    if (!known) { return 0; }
    return lowest_of(reinterpret_cast<std::uintptr_t>(address) + size, size);
#else
    return 0;
#endif
#endif
}

// the bytes below this frame, SIZE_MAX where the stack cannot be asked
std::uintptr_t native_stack_left() noexcept {
    const std::uintptr_t floor = native_stack_floor();
    const std::uintptr_t here = native_stack_here();
    return floor == 0 ? SIZE_MAX : here > floor ? here - floor : 0;
}
}

// Recursive native call paths (constructor bodies stack 20-25 KB a level in Debug) raise the catchable recursion error here
// instead of dying on a stack overflow
bool native_stack_low() noexcept {
    return native_stack_left() < k_native_call_margin;
}

bool native_stack_nesting_low() noexcept {
    return native_stack_left() < k_native_nesting_margin;
}

bool native_stack_release_low() noexcept {
    return native_stack_left() < k_native_release_margin;
}

void native_stack_mark::arm() noexcept {
#if defined(_WIN32)
    limit_ = 0;   // low() asks the thread's bounds at each check, whatever thread runs the walk
#else
    const std::uintptr_t floor = native_stack_floor();
    const std::uintptr_t here = native_stack_here();
    if (floor != 0) {
        limit_ = floor + k_native_nesting_margin;
    } else {
        limit_ = here > native_stack_mark::k_native_stack_budget ? here - native_stack_mark::k_native_stack_budget : 0;
    }
#endif
}

nesting_exhausted::nesting_exhausted(const source_location& at) : script_exception(std::string(k_nesting_too_deep), at) {
    engine_access::set_exception_kind(*this, error_kind::limit);
}

void throw_nesting_exhausted(const source_location& at) {
    throw nesting_exhausted(at);
}

namespace {
// What a script callable declares: its parameters, its result (a coroutine's is the handle its call makes) and its name
struct declared_callable {
    const std::vector<parameter>* parameters = nullptr;
    const type_info* result = nullptr;
    bool coroutine = false;
    std::string_view name;
};

std::optional<declared_callable> declared_callable_of(const script_value& callable, engine* eng) {
    if (callable.raw_storage_index() != script_value::TYPEID_FUNCTION) { return std::nullopt; }
    const script_function& fn = callable.unchecked_as_function();
    const auto* thunk = fn.target<script_callable_thunk>();
    if (!thunk) {
        const auto* mint = fn.target<coroutine_mint>();
        if (!mint || !mint->declaration) { return std::nullopt; }
        return declared_callable{&mint->declaration->parameters, mint->declaration->return_type.get(), true, mint->declaration->name};
    }
    if (thunk->eng != eng) { return std::nullopt; }
    const script_callable& payload = thunk->payload;
    switch (payload.kind) {
        case script_callable::kind_type::function:
            if (!payload.fn) { return std::nullopt; }
            return declared_callable{&payload.fn->parameters(), payload.fn->return_type.get(), false, payload.fn->name};
        case script_callable::kind_type::method:
        case script_callable::kind_type::static_method:
            if (!payload.ast() || payload.ast()->is_coroutine) { return std::nullopt; }
            return declared_callable{&payload.ast()->parameters, payload.ast()->return_type.get(), false, payload.ast()->name};
        default:
            return std::nullopt;
    }
}

bool dynamic_type(const type_info* t) { return !t || t->base_type == script_value_type::jai_any_type; }

// A by-value slot of type `to` never takes a value of type `from` (the typed-slot table's rows by kind; a class may convert
// through a constructor or a to_X(), so an object on either side stays open)
bool kind_never_converts(const type_info& from, const type_info& to, engine* eng) {
    using k = script_value_type;
    const k f = from.base_type, t = to.base_type;
    const bool object_from = f == k::jai_object_type || f == k::jai_shared_ptr_type || f == k::jai_weak_ptr_type;
    switch (t) {
        case k::jai_int_type:
            return !(f == k::jai_int_type || f == k::jai_bool_type || object_from);
        case k::jai_float_type: return !(f == k::jai_float_type || f == k::jai_int_type || f == k::jai_bool_type || object_from);
        case k::jai_char_type: return !(f == k::jai_char_type || f == k::jai_string_type || object_from);
        case k::jai_string_type:
        case k::jai_utf8_string_type: return !(f == k::jai_string_type || f == k::jai_utf8_string_type || f == k::jai_char_type || object_from);
        case k::jai_bool_type: return false;
        case k::jai_array_type:
        case k::jai_map_type:
        case k::jai_function_type: return f != t;
        case k::jai_object_type:
            if (to.is_coroutine) { return !from.is_coroutine; }
            return (f == k::jai_array_type || f == k::jai_map_type || f == k::jai_function_type) &&
                   (to.is_enum || !has_true_single_param_conversion_ctor(engine_access::get_class_definition(eng, to.type_name)));
        case k::jai_shared_ptr_type:
        case k::jai_weak_ptr_type: return !(object_from || f == k::jai_null_type);
        default: return is_math_type(t) && !is_math_type(f);
    }
}

std::string callable_spelling(std::string_view name) {
    return name.empty() || name.front() == '<' ? std::string("a lambda") : "'" + std::string(name) + "'";
}

JAI_NOINLINE error_propagator signature_refused(const declared_callable& held, const type_info& signature, const std::string& reason, engine* eng) {
    return error_propagator{make_error_code(runtime_error_code::type_mismatch), "{0}",
        engine_access::symbolize(*eng, "Cannot use " + callable_spelling(held.name) + " as " + signature.canonical_name() + ": " + reason)};
}
}

// a handle slot resets to null, as a callable slot does
checked_result<slot_conversion> coroutine_slot_conversion(const script_value& value, const type_info_ptr& target, engine* eng) {
    if (value.raw_storage_index() == script_value::TYPEID_NULL) {
        script_value null_value(std::monostate{}, eng);
        null_value.set_type_info(target);
        return slot_conversion::converted_to(std::move(null_value));
    }
    return slot_conversion::of(coroutine_slot_admits(value, *target) ? slot_conversion::verdict::identity : slot_conversion::verdict::reject);
}

checked_result<slot_conversion> signature_slot_conversion(const script_value& value, const type_info_ptr& signature, engine* eng) {
    if (value.type() != script_value_type::jai_function_type) { return slot_conversion::of(slot_conversion::verdict::reject); }
    if (auto refusal = signature_slot_refusal(value, *signature, eng)) { return std::move(*refusal); }
    return slot_conversion::of(slot_conversion::verdict::identity);
}

static std::optional<error_propagator> signature_judgement(const script_value& callable, const type_info& signature, engine* eng) {
    if (!eng) { return std::nullopt; }
    const std::optional<declared_callable> held = declared_callable_of(callable, eng);
    if (!held) { return std::nullopt; }
    const std::vector<parameter>& params = *held->parameters;
    const size_t passed = signature.type_params.size() - 1;
    size_t required = 0;
    while (required < params.size() && !params[required].default_value) { ++required; }
    if (passed < required || passed > params.size()) {
        const std::string takes = required == params.size() ? std::to_string(required) : std::to_string(required) + " to " + std::to_string(params.size());
        return signature_refused(*held, signature, "it takes " + takes + (params.size() == 1 ? " argument" : " arguments") + ", the signature passes " +
                                 std::to_string(passed), eng);
    }
    for (size_t i = 0; i < passed; ++i) {
        const parameter& p = params[i];
        const type_info* argument = signature.type_params[i + 1].get();
        const bool by_reference = argument && argument->base_type == script_value_type::jai_reference_type;
        if (by_reference) { argument = argument->element_type().get(); }
        if (p.is_reference && !p.is_const && !by_reference) {
            return signature_refused(*held, signature, "parameter '" + p.name + "' is a reference (" + (p.type ? p.type->canonical_name() : std::string("auto")) +
                                     "&), the signature passes " + (dynamic_type(argument) ? std::string("var") : argument->canonical_name()) + " by value", eng);
        }
        if (dynamic_type(argument) || dynamic_type(p.type.get())) { continue; }
        const bool refused = p.is_reference && !p.is_const ? argument->base_type != p.type->base_type : kind_never_converts(*argument, *p.type, eng);
        if (refused) {
            return signature_refused(*held, signature, "parameter '" + p.name + "' (declared " + p.type->canonical_name() + (p.is_reference ? "&" : "") +
                                     ") does not take " + argument->canonical_name(), eng);
        }
    }
    const type_info* wanted = signature.type_params[0].get();
    if (dynamic_type(wanted) || wanted->base_type == script_value_type::jai_null_type) { return std::nullopt; }
    if (held->coroutine) {
        const type_info* yields = wanted->is_coroutine && !wanted->type_params.empty() ? wanted->type_params[0].get() : nullptr;
        const bool fits = wanted->is_coroutine && (dynamic_type(yields) || (!dynamic_type(held->result) && held->result->id == yields->id));
        if (fits) { return std::nullopt; }
        return signature_refused(*held, signature, "it returns coroutine<" + (dynamic_type(held->result) ? std::string("var") : held->result->canonical_name()) +
                                 ">, the signature returns " + wanted->canonical_name(), eng);
    }
    const type_info* declared = held->result;
    if (declared && declared->base_type == script_value_type::jai_reference_type) { declared = declared->element_type().get(); }
    if (dynamic_type(declared) || declared->id == wanted->id) { return std::nullopt; }
    const auto class_like = [](const type_info& t) {
        return (t.base_type == script_value_type::jai_object_type && !t.is_coroutine) || t.base_type == script_value_type::jai_shared_ptr_type;
    };
    if (class_like(*declared) && class_like(*wanted)) { return std::nullopt; }   // the value keeps its class; the store that takes the result judges it
    return signature_refused(*held, signature, "it returns " + (declared->base_type == script_value_type::jai_null_type ? std::string("void") : declared->canonical_name()) +
                             ", the signature returns " + wanted->canonical_name(), eng);
}

// A callable under the signature's own stamp took it from a slot that judged it
std::optional<error_propagator> signature_slot_refusal(const script_value& callable, const type_info& signature, engine* eng) {
    if (callable.raw_storage_index() == script_value::TYPEID_FUNCTION && callable.type_info_raw() == &signature) {
        assert(!signature_judgement(callable, signature, eng) && "a callable holds the stamp of a signature it does not fit");
        return std::nullopt;
    }
    return signature_judgement(callable, signature, eng);
}

// Out-of-line door for class_definition.hpp's field kernel (typed_slot.hpp holds the body)
checked_result<slot_conversion> convert_typed_slot_script_rows(slot_conversion pending, const script_value& value,
                                                              const type_info_ptr& target_type, engine* eng, script_value* consumable, slot_kind kind) {
    return convert_typed_slot_script_rows_impl(std::move(pending), value, target_type, eng, consumable, kind);
}

namespace {
class_instance* held_instance(const script_value& v) {
    auto holder = const_cast<script_value&>(v).get_object_holder();
    return holder && holder->is_instance() ? holder->unchecked_instance() : nullptr;
}

checked_result<value_store> run_assign_operator(const script_value& self, const class_definition* def, const script_value& method, const script_value& value, uint64_t assign_id, engine* eng) {
    if (auto access = enforce_operator_access(def, assign_id); !access) { return access.error_value(); }
    auto called = call_assign_operator(self, &method, value, assign_id, eng);
    if (!called) { return called.error_value(); }
    return value_store::assigned;
}

// A shared object keeps its class: a value of a class it does not derive from raises as a reference to the object does
JAI_NOINLINE checked_result<value_store> shared_object_keeps_its_class(const script_value& value, const class_definition* def, engine* eng) {
    return element_type_error(engine_access::get_symbolizer(*eng), runtime_error_code::array_element_type_mismatch,
                              "Cannot assign '{0}' to element of type '{1}'", value, def->get_type_info());
}

std::optional<checked_result<value_store>> handle_value_assign(const script_value& current, const type_info* tag, const script_value& value, bool dynamic, engine* eng) {
    const type_info* expected = tag->element_type().get();
    const std::string& expected_name = expected ? expected->type_name : std::string();
    bool compatible = false;
    const class_definition* source_def = nullptr;
    if (value.raw_storage_index() == script_value::TYPEID_OBJECT) {
        if (const class_instance* source = held_instance(value); source && source->get_class_definition()) {
            source_def = source->get_class_definition();
            compatible = !expected_name.empty() && (source_def->get_name() == expected_name || source_def->is_subtype_of(expected_name));
        }
    }
    if (dynamic && !compatible) { return value_store::rebind; }
    auto holder = const_cast<script_value&>(current).get_object_holder();
    if (!holder || !holder->holds_object()) {
        return checked_result<value_store>(make_error_code(runtime_error_code::invalid_reference), "Cannot assign to null shared_ptr");
    }
    class_instance* instance = held_instance(current);
    if (!instance || !instance->get_class_definition()) {
        auto value_tag = value.get_type_info();
        return checked_result<value_store>(make_error_code(runtime_error_code::type_mismatch),
            "Cannot assign {0} to shared_ptr - object is not a class instance", value_tag ? value_tag->id : 0);
    }
    const class_definition* def = instance->get_class_definition();
    const uint64_t assign_id = engine_access::get_symbolizer(*eng)->intern("=");
    const script_value* method = def->assignment_operator_ptr(assign_id);
    const bool has_operator = method && method->is_function();
    script_value pointee = current;   // shares the holder: a store into it is a store into the shared object
    pointee.set_type_info(def->get_type_info());
    if (compatible) {
        if (has_operator && binary_operator_accepts(def, assign_id, value)) { return run_assign_operator(pointee, def, *method, value, assign_id, eng); }
        if (!source_def->derives_from(def) && def->is_script_class() && source_def->is_script_class()) {
            return shared_object_keeps_its_class(value, def, eng);
        }
        if (auto copied = class_copy_assign(pointee, value, eng, expected)) {
            if (!*copied) { return copied->error_value(); }
            return value_store::assigned;
        }
    }
    if (dynamic) { return value_store::rebind; }   // a var takes the value a typed holder would reject
    if (has_operator) { return run_assign_operator(pointee, def, *method, value, assign_id, eng); }
    return std::nullopt;
}
}

namespace {
const script_value* host_part_operator(const class_instance& dest, const class_instance& source, const script_value& value, uint64_t assign_id, engine* eng) {
    if (!dest.native() || !source.native() || engine_access::parallel_region_active(*eng)) { return nullptr; }
    const auto base = dest.get_class_definition()->find_cpp_base_class();
    const script_value* bound = base && base == source.get_class_definition()->find_cpp_base_class() ? base->method_ptr(assign_id) : nullptr;
    return bound && host_operator_accepts(*bound, value) ? bound : nullptr;
}
}

bool host_part_assigns(const class_instance& dest, const class_instance& source, const script_value& value, engine* eng) {
    if (dest.script_layer_retired()) { return false; }
    return host_part_operator(dest, source, value, engine_access::get_symbolizer(*eng)->intern("="), eng) ||
           (!engine_access::host_owns_object_of(*eng, dest) && !source.get_class_definition()->nocopy());
}

checked_result<void> assign_host_part(const script_value& current, class_instance& dest, const class_instance& source, const script_value& value, engine* eng) {
    const uint64_t assign_id = engine_access::get_symbolizer(*eng)->intern("=");
    if (const script_value* bound = host_part_operator(dest, source, value, assign_id, eng)) { return call_assign_operator(current, bound, value, assign_id, eng); }
    if (source.native()) { dest.copy_native(source); }
    return {};
}

checked_result<void> judge_operator_access(const class_definition& cls, uint64_t method_id) {
    const execution_backend* backend = engine_access::calling_backend(*cls.get_engine());
    return backend && backend->is_executing() ? enforce_member_access(&cls, method_id, backend->current_access_context()) : checked_result<void>{};
}

std::optional<checked_result<void>> run_script_assign_operator(const script_value& current, const class_definition* def, uint64_t assign_id,
                                                               const script_value& value, engine* eng) {
    if (value.is_null() || !binary_operator_accepts(def, assign_id, value)) { return std::nullopt; }
    const script_value* method = def->assignment_operator_ptr(assign_id);
    if (!method || !method->is_function()) { return std::nullopt; }
    if (auto access = enforce_operator_access(def, assign_id); !access) { return access; }
    return call_assign_operator(current, method, value, assign_id, eng);
}

std::optional<checked_result<void>> converting_copy_assign(const script_value& current_in, const script_value& value_in, engine* eng,
                                                           const type_info* declared, script_value* consumable) {
    const script_value& current = current_in.is_reference() ? current_in.deref() : current_in;
    if (!eng || current.raw_storage_index() != script_value::TYPEID_OBJECT) { return std::nullopt; }
    const script_value& value = value_in.is_reference() ? value_in.deref() : value_in;
    const type_info* value_tag = value.type_info_raw();
    if (value.is_null() || (value_tag && value_tag->base_type == script_value_type::jai_shared_ptr_type)) { return std::nullopt; }
    class_instance* instance = held_instance(current);
    const class_definition* def = instance ? instance->get_class_definition() : nullptr;
    if (!def || !def->is_script_class() || (instance->native() && !host_part_assigns(*instance, *instance, current, eng))) { return std::nullopt; }
    const type_info_ptr tag = current.get_type_info();
    const type_info* slot_type = names_class(declared) ? declared : tag.get();
    if (!names_class(slot_type) || slot_type->dynamic_pointee) { return std::nullopt; }
    const class_definition* slot_class = chain_class_named(def, slot_type->type_name);
    if (!slot_class) { return std::nullopt; }
    if (class_instance* source = held_instance(value)) {
        const class_definition* source_def = source->get_class_definition();
        if (!source_def || source_def == slot_class || source_def->derives_from(slot_class)) { return std::nullopt; }
    }
    const type_info_ptr target = slot_class->get_type_info();
    auto core = convert_for_typed_slot_core(value, target, eng);
    if (!core || core.value().v != slot_conversion::verdict::needs_ctor) { return std::nullopt; }
    auto made = convert_typed_slot_script_rows_impl(std::move(core.value()), value, target, eng,
                                                    consumable && !value_in.is_reference() ? consumable : nullptr);
    if (!made) {
        checked_result<void> failed = made.error_value();
        return failed;
    }
    if (made.value().v != slot_conversion::verdict::converted) { return std::nullopt; }
    if (engine_access::backend_unwinding(*eng)) { return checked_result<void>(); }   // the constructor threw: the slot's object keeps its state, nothing is assigned
    script_value temporary = std::move(*made.value().value);
    return class_copy_assign(current_in, temporary, eng, declared);
}

checked_result<script_value> stored_by_place(const script_value& place, const std::string& class_name, engine* eng) {
    const auto cls = engine_access::get_class_definition(eng, class_name);
    if (cls && !binary_operator_accepts(cls.get(), engine_access::get_symbolizer(*eng)->intern("="), place.deref())) {
        auto made = convert_for_typed_slot(place, cls->get_type_info(), eng);
        if (!made) { return made.error_value(); }
        if (made.value().v == slot_conversion::verdict::converted) { return std::move(*made.value().value); }
    }
    return script_value(place.deref());
}

std::optional<checked_result<value_store>> slot_value_assign(const script_value& storage_in, const script_value& value_in, engine* eng, bool declared_var) {
    if (!eng) { return std::nullopt; }
    const script_value& storage = storage_in.is_reference() ? storage_in.deref() : storage_in;
    const script_value& value = value_in.is_reference() ? value_in.deref() : value_in;
    if (!slot_value_assign_candidate(storage) || value.is_null() || value.is_weak_ptr()) { return std::nullopt; }
    const type_info* value_tag = value.type_info_raw();
    if (value_tag && value_tag->base_type == script_value_type::jai_shared_ptr_type) { return std::nullopt; }   // a handle rebinds
    const type_info* tag = storage.type_info_raw();
    if (tag && tag->base_type == script_value_type::jai_shared_ptr_type) {
        const bool dynamic_holder = declared_var || tag->dynamic_pointee;
        if (!dynamic_holder) {   // a shared_ptr<T> slot takes a handle, never a class value (a var holding a handle assigns into its object)
            if (const std::string held = value_for_handle_slot(value); !held.empty()) { refuse_value_into_handle(held); }
        }
        return handle_value_assign(storage, tag, value, dynamic_holder, eng);
    }
    if (!declared_var && tag && !var_slot(tag)) { return std::nullopt; }
    class_instance* instance = held_instance(storage);
    const class_definition* def = instance ? instance->get_class_definition() : nullptr;
    if (!def) { return std::nullopt; }
    const uint64_t assign_id = engine_access::get_symbolizer(*eng)->intern("=");
    const script_value* method = def->assignment_operator_ptr(assign_id);
    if (!method || !method->is_function() || !binary_operator_accepts(def, assign_id, value)) { return std::nullopt; }
    return run_assign_operator(storage, def, *method, value, assign_id, eng);
}

std::optional<checked_result<void>> compound_into_held_object(const script_value& handle_in, const script_value& result_in, engine* eng) {
    if (!eng) { return std::nullopt; }
    const script_value& handle = handle_in.is_reference() ? handle_in.deref() : handle_in;
    const script_value& result = result_in.is_reference() ? result_in.deref() : result_in;
    if (handle.raw_storage_index() != script_value::TYPEID_OBJECT || result.raw_storage_index() != script_value::TYPEID_OBJECT) { return std::nullopt; }
    const type_info* tag = handle.type_info_raw();
    if (!tag || tag->base_type != script_value_type::jai_shared_ptr_type) { return std::nullopt; }
    const type_info* result_tag = result.type_info_raw();
    if (result_tag && result_tag->base_type == script_value_type::jai_shared_ptr_type) { return std::nullopt; }   // a handle rebinds
    auto stored = handle_value_assign(handle, tag, result, true, eng);
    if (!stored || (*stored && stored->value() == value_store::rebind)) { return std::nullopt; }
    if (!*stored) {
        checked_result<void> failed = stored->error_value();
        return failed;
    }
    return checked_result<void>();
}

} // namespace detail

namespace {
// The converted closure a dying value alone keeps alive (the value, or the cell holding it): its captures die on the caller's
// work list, so a chain of closures each capturing the last releases without native recursion
script_defined_function* sole_converted_closure(script_value& a_value) noexcept {
    script_value* function_value = &a_value;
    if (a_value.raw_storage_index() == script_value::TYPEID_REFERENCE) {
        if (!a_value.release_cascades()) { return nullptr; }
        auto* holder = a_value.get_reference_holder();
        if (!holder || !holder->plain_cell()) { return nullptr; }
        function_value = holder->cell();
    }
    if (function_value->raw_storage_index() != script_value::TYPEID_FUNCTION || !function_value->release_cascades()) { return nullptr; }
    auto* thunk = function_value->unchecked_as_function().target<script_callable_thunk>();
    if (!thunk || thunk->payload.kind != script_callable::kind_type::function || !thunk->payload.fn || thunk->payload.fn.use_count() != 1) {
        return nullptr;
    }
    return thunk->payload.fn->converted() ? thunk->payload.fn.get() : nullptr;
}
}

bool script_defined_function::stands_in_declaring_scope(const environment* env) const noexcept {
    if (captures_this) { return false; }   // its frame is a method frame over the object it holds
    if (!env || !env->parent_raw()) {
        if (!declaring_scope_raw) { return true; }
        auto scope = declaring_scope.lock();
        return !scope || !scope->parent_raw();
    }
    return env == declaring_scope_raw && !declaring_scope.expired();
}

script_defined_function::~script_defined_function() {
    if (!is_converted) { return; }
    const size_t n = captures_storage.size();
    bool has_nested_converted = false;
    for (size_t i = 0; i < n; ++i) {
        if (sole_converted_closure(captures_storage.at(i))) { has_nested_converted = true; break; }
    }
    if (!has_nested_converted) { return; }
    std::vector<script_value> work;
    work.reserve(n);
    for (size_t i = 0; i < n; ++i) { work.push_back(std::move(captures_storage.at(i))); }
    captures_storage.clear();
    while (!work.empty()) {
        script_value dying = std::move(work.back());
        work.pop_back();
        if (script_defined_function* inner = sole_converted_closure(dying)) {
            const size_t in_n = inner->captures_storage.size();
            for (size_t i = 0; i < in_n; ++i) { work.push_back(std::move(inner->captures_storage.at(i))); }
            inner->captures_storage.clear();
        }
    }
}

std::shared_ptr<script_defined_function> script_defined_function::environment_form(const std::shared_ptr<script_defined_function>& fn, engine* eng) {
    if (!fn || !fn->converted() || !eng) { return fn; }
    converted_captures& state = fn->captures_storage;
    if (!state.environment_twin) {
        auto* sym = detail::engine_access::get_symbolizer(*eng);
        std::shared_ptr<environment> parent = detail::engine_access::get_global_environment(*eng);
        if (fn->captures_this) {
            auto method_env = std::make_shared<environment>(std::move(parent), sym, fn->captured_this);
            method_env->set_access_context(fn->access_class);
            parent = std::move(method_env);
        }
        auto scope = std::make_shared<environment>(std::move(parent), sym);
        for (size_t i = 0; i < state.size(); ++i) { scope->define((*state.ids)[i], state.at(i)); }
        if (!fn->captures_this) { scope->set_access_context(fn->access_class); }
        auto twin = std::make_shared<script_defined_function>(fn->name, fn->shared_parameters, fn->return_type, fn->body, std::move(scope), fn->local_count);
        twin->unit = fn->unit;
        twin->access_class = fn->access_class;
        state.environment_twin = std::move(twin);
    }
    return state.environment_twin;
}

// The environment a dying function value alone keeps alive: a lambda's captures (and its unique enclosing scopes)
environment* environment::sole_closure_env(const script_value& a_value) noexcept {
    if (a_value.raw_storage_index() != script_value::TYPEID_FUNCTION || !a_value.release_cascades()) { return nullptr; }
    const auto* thunk = a_value.unchecked_as_function().target<script_callable_thunk>();
    if (!thunk || thunk->payload.kind != script_callable::kind_type::function || !thunk->payload.fn || thunk->payload.fn.use_count() != 1) {
        return nullptr;
    }
    const auto& env = thunk->payload.fn->closure_env;
    return env && env.use_count() == 1 ? env.get() : nullptr;
}

// A closure's captures live in its environment, so a chain of closures each capturing the last nests one environment per
// link: the values of an environment only a dying function holds die here, on a work list, instead of inside its destructor
environment::~environment() {
    std::vector<script_value> work;
    std::vector<std::shared_ptr<environment>> emptied;
    while (!local_storage_.empty()) {
        if (!sole_closure_env(local_storage_.back())) {
            local_storage_.pop_back();
            continue;
        }
        work.push_back(std::move(local_storage_.back()));
        local_storage_.pop_back();
        while (!work.empty()) {
            script_value dying = std::move(work.back());
            work.pop_back();
            for (environment* env = sole_closure_env(dying); env;) {
                for (auto& value : env->local_storage_) { work.push_back(std::move(value)); }
                env->local_storage_.clear();
                if (!env->parent_ || env->parent_.use_count() != 1) { break; }
                emptied.push_back(std::move(env->parent_));
                env = emptied.back().get();
            }
        }
        while (!emptied.empty()) { emptied.pop_back(); }
    }
}

void environment::define(const std::string& name, const script_value& value) {
    JAI_CENSUS(env_get_name);
    uint64_t id = symbolizer_->intern(name);
    define(id, value);
}

void environment::define(const std::string& name, script_value&& value) {
    JAI_CENSUS(env_get_name);
    uint64_t id = symbolizer_->intern(name);
    define(id, std::move(value));
}

void environment::define(uint64_t id, const script_value& value) {
    JAI_CENSUS(env_define_id);
    // Check if we're redefining a local variable (shadowing parent is ok)
    if (local_ids_.contains(id)) {
        // Redefining local variable - update in place via flat_lookup_
        if (auto* it = flat_lookup_.find(id); it && *it) {
            **it = value;
            if (engine_ && !parent_) { detail::engine_access::note_program_binding(*engine_, this, id); }
            return;
        }
    }

    // New local variable - add to stable storage
    flat_lookup_[id] = &local_storage_.push_back(value);  // Update/shadow in flat lookup
    local_ids_.insert(id);
    bump_env_epoch();   // a new name can shadow what the vm's lookup caches resolved
    if (engine_ && is_program_scope()) { detail::engine_access::note_program_scope_cell(*engine_, this, local_storage_.size() - 1); }
    if (engine_ && !parent_) { detail::engine_access::note_program_binding(*engine_, this, id); }
}

void environment::define(uint64_t id, script_value&& value) {
    JAI_CENSUS(env_define_id);
    // Check if we're redefining a local variable (shadowing parent is ok)
    if (local_ids_.contains(id)) {
        // Redefining local variable - update in place via flat_lookup_
        if (auto* it = flat_lookup_.find(id); it && *it) {
            **it = std::move(value);
            if (engine_ && !parent_) { detail::engine_access::note_program_binding(*engine_, this, id); }
            return;
        }
    }

    // New local variable - add to stable storage
    flat_lookup_[id] = &local_storage_.push_back(std::move(value));  // Update/shadow in flat lookup
    local_ids_.insert(id);
    bump_env_epoch();   // a new name can shadow what the vm's lookup caches resolved
    if (engine_ && is_program_scope()) { detail::engine_access::note_program_scope_cell(*engine_, this, local_storage_.size() - 1); }
    if (engine_ && !parent_) { detail::engine_access::note_program_binding(*engine_, this, id); }
}

// Follows a reference without reading through it: a property's read runs the host getter, the other scratch modes build a copy
bool environment::dies_at_teardown(const script_value& cell) {
    const script_value* named = &cell;
    while (script_value::reference_holder* ref = const_cast<script_value*>(named)->get_reference_holder()) {
        if (ref->property) {
            if (!ref->property->live_member) { return true; }   // it holds its receiver's handle
            named = ref->cell();
        } else if (ref->string_element() || ref->component_element()) {
            return false;
        } else if (ref->typed_element()) {
            return ref->container->kind() == script_array::kind_t::obj;
        } else if (!(named = ref->resolve_target())) {
            return false;
        }
    }
    const script_value& value = *named;
    switch (value.raw_storage_index()) {
    case script_value::TYPEID_OBJECT: case script_value::TYPEID_ARRAY: case script_value::TYPEID_MAP: return true;
    case script_value::TYPEID_FUNCTION: {
        const script_function& function = value.unchecked_as_function();
        if (function.target<bound_method_fn>()) { return true; }
        const auto* thunk = function.target<script_callable_thunk>();
        if (!thunk) { return false; }
        if (thunk->payload.kind == script_callable::kind_type::function) { return thunk->payload.fn && thunk->payload.fn->name == "<lambda>"; }
        return thunk->payload.this_obj().has_value();
    }
    default: return false;
    }
}

void environment::note_kept_name(uint64_t id) {
    if (!kept_names_) { kept_names_ = std::make_unique<detail::env_id_set<>>(); }
    kept_names_->insert(id);
}

// The variables of a scope that is kept die as any scope's do, last declared first. Its enums stay beside its functions, whose code
// may name them
void environment::end_variables() {
    const auto own = own_definitions();
    for (auto at = own.rbegin(); at != own.rend(); ++at) {
        script_value& cell = const_cast<script_value&>(*at->second);
        if (kept_names_->contains(at->first) || (cell.raw_storage_index() == script_value::TYPEID_MAP && cell.as_map().enum_values())) { continue; }
        flat_lookup_.erase(at->first);
        local_ids_.erase(at->first);
        bump_env_epoch();
        const script_value dying = std::move(cell);   // the scope has let go of it: what its destructor runs finds it gone
    }
}

bool environment::end_declaring_scope(const std::shared_ptr<environment>& self) {
    if (!self || !self->kept_names_) { return false; }
    // the scope's own function values: what each holds, and whether a value outside the scope shares its node
    auto declared_here = [&](const script_value& v) -> script_callable_thunk* {
        if (v.raw_storage_index() != script_value::TYPEID_FUNCTION) { return nullptr; }
        const auto& node = *v.get_storage().get_if<script_value::TYPEID_FUNCTION>();
        auto* thunk = node ? node->target<script_callable_thunk>() : nullptr;
        const script_defined_function* const declared = thunk && !thunk->payload.ended_scope_cell ? thunk->payload.declared_function() : nullptr;
        return declared && declared->declaring_scope_raw == self.get() ? thunk : nullptr;
    };
    auto coroutine_declared_here = [&](const script_value& v) {
        const auto* mint = v.raw_storage_index() == script_value::TYPEID_FUNCTION ? v.unchecked_as_function().target<coroutine_mint>() : nullptr;
        return mint && mint->closure == self;
    };
    // the functions of the overload set the cell at `at` holds, null where it holds none or an earlier cell holds that set
    auto overloads_at = [&](size_t at) -> const std::vector<script_value>* {
        const auto set_of = [&](size_t i) {
            const script_callable_thunk* const thunk = declared_here(self->local_storage_[i]);
            return thunk ? thunk->payload.overloads().get() : nullptr;
        };
        const function_overload_set* const set = set_of(at);
        for (size_t i = 0; set && i < at; ++i) {
            if (set_of(i) == set) { return nullptr; }
        }
        return set ? &set->values : nullptr;
    };
    // how many of the scope's values hold `held`, from the cell at `from` on
    auto holders_here = [&](const auto& held, size_t from = 0) {
        size_t result = 0;
        const auto count = [&](const script_value& v) {
            const auto* other = v.get_storage().get_if<std::remove_cvref_t<decltype(held)>>();
            result += other && other->get() == held.get();
        };
        for (size_t i = from; i < self->local_storage_.size(); ++i) {
            count(self->local_storage_[i]);
            if (const auto* overloads = overloads_at(i)) { std::for_each(overloads->begin(), overloads->end(), count); }
        }
        return result;
    };
    auto escaped = [&](const script_value& v) {
        if (!declared_here(v)) { return false; }
        const auto& node = *v.get_storage().get_if<script_value::TYPEID_FUNCTION>();
        return static_cast<size_t>(node.use_count()) > holders_here(node);
    };
    const auto any_escaped = [&](const std::vector<script_value>* overloads) { return overloads && std::any_of(overloads->begin(), overloads->end(), escaped); };
    for (script_value& cell : self->local_storage_) {
        // one a capture by reference shares: the cell is the scope's own again, and what the capture keeps is a value outside
        if (const script_value* const shared = cell.is_reference() ? value_of_cell(cell) : nullptr; shared && (declared_here(*shared) || coroutine_declared_here(*shared))) {
            script_value own(*shared);
            cell = std::move(own);
        }
        if (coroutine_declared_here(cell)) { cell = ended_scope_value(cell); }   // which lets go of the scope
    }
    auto held = [&]() {
        for (size_t i = 0; i < self->local_storage_.size(); ++i) {
            if (escaped(self->local_storage_[i]) || any_escaped(overloads_at(i))) { return true; }
        }
        // a coroutine, a handle or a scope inside this one that is kept: anything but the handles in its own cells
        size_t held_here = 1;   // the caller's
        for (size_t i = 0; i < self->local_storage_.size(); ++i) {
            if (self->local_storage_[i].raw_storage_index() != script_value::TYPEID_OBJECT) { continue; }
            const auto& holder = self->local_storage_[i].unchecked_get_object_storage();
            if (!holder || !holder->is_coroutine_handle() || holder->host_object().use_count() > 1) { continue; }
            const size_t cells = holders_here(holder);
            if (static_cast<size_t>(holder.use_count()) > cells || holders_here(holder, i) < cells) { continue; }   // held outside too, or counted at an earlier cell
            held_here += static_cast<const coroutine_handle*>(holder->host_object().get())->declaring_scope() == self.get();
        }
        return static_cast<size_t>(self.use_count()) > held_here;
    };
    if (!held() || (self->end_variables(), !held())) {   // what its own variables held ended with them
        self->clear_values();
        return false;
    }
    if (environment* const outer = self->parent_.get(); outer && !outer->is_program_scope() && !outer->kept_names_) {
        outer->kept_names_ = std::make_unique<detail::env_id_set<>>();   // this scope holds it past its end too
    }
    for (size_t i = 0; i < self->local_storage_.size(); ++i) {
        script_value& cell = self->local_storage_[i];
        script_callable_thunk* thunk = declared_here(cell);
        if (!thunk) { continue; }
        // an overload taken before the next one was declared: its node holds the scope, and the scope's set has its own
        std::shared_ptr<function_overload_set> own_set;
        if (const auto* overloads = overloads_at(i); any_escaped(overloads)) {
            for (const script_value& overload : *overloads) {
                if (escaped(overload)) { declared_here(overload)->payload.more().scope_hold = self; }
            }
            own_set = std::make_shared<function_overload_set>(*thunk->payload.overloads());
            for (script_value& overload : own_set->values) {
                if (declared_here(overload)) { overload = ended_scope_value(overload); }
            }
        }
        if (escaped(cell)) {
            thunk->payload.more().scope_hold = self;   // every outside copy shares this node
            cell = ended_scope_value(cell);
            thunk = cell.get_storage().get_if<script_value::TYPEID_FUNCTION>()->get()->target<script_callable_thunk>();
        }
        thunk->payload.ended_scope_cell = true;
        if (own_set) { thunk->payload.more().overloads = std::move(own_set); }
    }
    return true;
}

const script_value* environment::value_of_cell(const script_value& cell) noexcept {
    const auto* shared = cell.get_reference_holder();
    return !shared ? &cell : shared->plain_cell() ? shared->cell() : nullptr;
}

script_value environment::ended_scope_value(const script_value& v) {
    const script_function& declared = v.unchecked_as_function();
    if (const auto* mint = declared.target<coroutine_mint>()) {
        coroutine_mint inside(*mint);
        inside.ended_scope = std::exchange(inside.closure, nullptr);
        return script_value::make_function(std::move(inside), mint->eng);
    }
    const auto* thunk = declared.target<script_callable_thunk>();
    script_callable inside(thunk->payload);
    inside.more().scope_hold.reset();
    inside.ended_scope_cell = true;
    return script_value::make_function(script_callable_thunk{thunk->eng, std::move(inside)}, thunk->eng);
}

std::optional<script_value> environment::escaping_function_value(const script_value& v) {
    if (v.raw_storage_index() != script_value::TYPEID_FUNCTION) { return std::nullopt; }
    const auto* thunk = v.unchecked_as_function().target<script_callable_thunk>();
    if (const auto* mint = thunk ? nullptr : v.unchecked_as_function().target<coroutine_mint>()) {
        auto scope = mint->ended_scope.lock();
        if (!scope) { return std::nullopt; }
        coroutine_mint held(*mint);
        held.closure = std::move(scope);
        held.ended_scope.reset();
        return script_value::make_function(std::move(held), mint->eng);
    }
    if (!thunk || !thunk->payload.ended_scope_cell) { return std::nullopt; }
    auto scope = thunk->payload.declared_function()->declaring_scope.lock();
    if (!scope) { return std::nullopt; }
    script_callable held(thunk->payload);
    held.ended_scope_cell = false;
    held.more().scope_hold = std::move(scope);
    return script_value::make_function(script_callable_thunk{thunk->eng, std::move(held)}, thunk->eng);
}

void environment::bump_env_epoch() noexcept {
    take_serial();
    if (symbolizer_ && is_program_scope()) { symbolizer_->program_scope_changed(local_epoch_); }
}

void environment::take_serial() noexcept {
    // Re-serialize from the per-engine monotonic counter (see local_epoch() in the
    // header): invalidates only the vm lookup-cache entries resolved against THIS env,
    // instead of the old global bump that poisoned every cache in the engine on every
    // scope/method env reset. A monotonic SERIAL (not a per-env counter) on purpose:
    // two env lifetimes at the same recycled heap address would both count 1,2,3... and
    // a stale entry could false-hit dead storage; serials never repeat within an engine.
    local_epoch_ = symbolizer_ ? symbolizer_->next_env_serial() : 0;
}

#ifndef NDEBUG
const script_value* environment::walked_cell(uint64_t id) const {
    if (const script_value* cell = shadowed_cell(id)) { return cell; }
    for (const environment* env = this; env; env = env->parent_.get()) {
        if (env->local_ids_.contains(id)) { return *env->flat_lookup_.find(id); }
    }
    return nullptr;
}
#endif

script_value* environment::vm_storage_lookup(uint64_t id, uint64_t& kept_under) {
    JAI_CENSUS(env_vm_lookup);
    kept_under = 0;
    // Byte-parallel with the get_ref/get_value_ptr prefix: 'this' special-case first
    if (kind_ == env_kind::method && id == symbolizer_->get_this_id()) {
        return &method_->this_object;
    }
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { kept_under = symbolizer_->as_seen(local_epoch_); return cell; }
    }
    auto* it = flat_lookup_.find(id);
    if (it) {
        bool cacheable = local_ids_.contains(id);
        if (!cacheable) {
            // a memo of a parent's cell: cacheable when it is the cell of the nearest environment holding the name locally
            for (auto* p = chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
                if (!p->local_ids_.contains(id)) { continue; }
                auto* owner = p->flat_lookup_.find(id);
                cacheable = owner && (*owner) == (*it);
                break;
            }
        }
        if (cacheable) { kept_under = local_epoch_; }
        return (*it);
    }
    for (auto* p = chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { return nullptr; }   // a namespace view's own member that has not been declared: the full lookup ends there
            flat_lookup_[id] = (*parent_it);
            if (p->local_ids_.contains(id)) { kept_under = local_epoch_; }
            return (*parent_it);
        }
    }
    if (parent_) {
        script_value* ptr = parent_->uncached_value_ptr(id);
        if (ptr) {
            flat_lookup_[id] = ptr;
            return ptr;   // provenance unknown (may be a this/static-field fallback): not cacheable
        }
    }
    return nullptr;
}

// By-name lookups ask the interner without inserting: a name it never saw is defined nowhere, and its undefined text
// carries the name parked (never interned; the slot-less text while frozen)
JAI_NOINLINE std::pair<std::string_view, uint64_t> environment::unknown_name_error(std::string_view name) const {
    if (symbolizer_->frozen()) { return {"Undefined variable", 0}; }
    const uint64_t parked = symbolizer_->park(name);
    return {undefined_text(parked), parked};
}

checked_result<script_value> environment::get(const std::string& name) const {
    JAI_CENSUS(env_get_name);
    if (const auto id = symbolizer_->find(name)) { return get(*id); }
    const auto [text, parked] = unknown_name_error(name);
    return checked_result<script_value>(make_error_code(runtime_error_code::undefined_variable), text, parked);
}

checked_result<script_value> environment::get(const std::string& name, const string_symbolizer& program_symbols) const {
    if (const auto id = program_symbols.find(name)) { return get(*id); }
    return get(name);
}

checked_result<script_value> environment::get(uint64_t id) const {
    JAI_CENSUS(env_get_id);
    // For method environments, handle 'this' specially
    if (kind_ == env_kind::method && id == symbolizer_->get_this_id()) {
        return method_->this_object;
    }
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { return *cell; }
    }

    // Check cache first (O(1))
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        return **it;
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            // Found in ancestor cache - copy to our cache and return
            flat_lookup_[id] = (*parent_it);
            return *((*parent_it));
        }
    }

    // SLOW PATH: No ancestor had it cached - do full lookup
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            // Cache for future O(1) access
            flat_lookup_[id] = ptr;
            return *ptr;
        }
    }

    // Kind-specific fallback: check 'this' object fields for method environments
    if (kind_ == env_kind::method) {
        auto this_type = method_->this_object.type();
        if (id != symbolizer_->get_this_id() &&
            (this_type == script_value_type::jai_object_type || this_type == script_value_type::jai_shared_ptr_type) &&
            !method_->this_object.is_null()) {
            auto obj_holder = method_->this_object.get_object_holder();
            if (obj_holder && obj_holder->holds_object()) {
                auto instance = obj_holder->instance_handle();

                if (auto access = receiver_member_access(*this, *instance, id); !access) [[unlikely]] {
                    return access.error_value();
                }
                // Try to get field first (non-throwing). A C++ property's placeholder is
                // never an env cell: the this-tails read it through its getter
                const script_value& field_ref = instance->get_field(id, false);
                if (!field_ref.is_invalid() && !detail::cpp_property_getter_id(instance.get(), id)) {
                    return field_ref;
                }

                // Try to get method (non-throwing)
                script_value method = instance->get_method(id, false);
                if (!method.is_invalid()) {
                    // Typed thunk, not the anonymous make_bound_method lambda: hot vm
                    // call paths recover the payload (kind bound_method) and enter the
                    // method IN-LOOP — bare sibling calls stop paying the opaque
                    // lambda → dispatcher → execute_callable → env-acquire recursion.
                    // Opaque callers get make_bound_method's exact behavior from the
                    // thunk's operator() (engine.cpp), keep-alive anchor included.
                    script_callable payload;
                    payload.kind = script_callable::kind_type::bound_method;
                    payload.more().this_obj = method_->this_object;
                    payload.more().bound_dispatch = std::move(method);
                    method_->bound_method = script_value::make_function(
                        script_callable_thunk{method_->this_object.payload_engine(), std::move(payload)},
                        method_->this_object.payload_engine());
                    return method_->bound_method;
                }

                // Try to get static field from class definition
                if (script_value* static_ptr = method_static_cell(*this, *instance, id)) {
                    return *static_ptr;
                }
            }
        }
    }

    // Kind-specific fallback: check static fields for static_method environments
    if (kind_ == env_kind::static_method && method_ && method_->class_def) {
        // Check static fields
        if (script_value* static_ptr = method_->class_def->find_static_field_in_chain(id)) {
            return *static_ptr;
        }

        // Check static methods (for calling other static methods)
        if (const script_value* method = method_->class_def->find_static_method_in_chain(id)) {
            return *method;
        }
    }

    // Not found anywhere - id is already the interned variable name
    return checked_result<script_value>(make_error_code(runtime_error_code::undefined_variable),
        undefined_text(id), id);
}

environment::root_tables& environment::root_tables_mut() {
    if (!root_) { root_ = std::make_unique<root_tables>(); }
    return *root_;
}

void environment::share(uint64_t id) {
    if (!local_ids_.contains(id)) { return; }
    root_tables& r = root_tables_mut();
    r.unit_of.erase(id);   // the cell belongs to unit 0
    r.inline_cells[id] = { symbolizer_->current_unit().id };
}

environment::inline_verdict environment::inline_declare(uint64_t id, uint32_t& owner) {
    if (!get_own_value_ptr(id)) { return inline_verdict::create; }
    const uint32_t unit = symbolizer_->current_unit().id;
    root_tables& r = root_tables_mut();
    if (auto cell = r.inline_cells.find(id); cell != r.inline_cells.end()) {
        if (std::find(cell->second.begin(), cell->second.end(), unit) == cell->second.end()) { cell->second.push_back(unit); }
        return inline_verdict::adopt;
    }
    auto plain = r.unit_of.find(id);
    if (plain != r.unit_of.end()) {
        auto versions = r.versions.find(id);
        if (plain->second.id != unit || versions != r.versions.end()) {
            owner = plain->second.id != unit ? plain->second.id : versions->second.front().unit.id;
            return inline_verdict::conflict;
        }
        r.unit_of.erase(plain);   // the running unit's own plain cell turns inline
    }
    r.inline_cells[id] = { unit };
    return inline_verdict::adopt;
}

bool environment::plain_declare(uint64_t id) {
    const unit_stamp unit = symbolizer_->current_unit();
    root_tables& r = root_tables_mut();
    if (auto cell = r.inline_cells.find(id); cell != r.inline_cells.end()) {
        if (cell->second.size() != 1 || cell->second.front() != unit.id) { return false; }
        r.inline_cells.erase(cell);
    }
    r.unit_of[id] = unit;
    return true;
}

void environment::note_extern(uint64_t id, bool function) {
    environment* root = this;
    while (root->parent_) { root = root->parent_.get(); }
    root->root_tables_mut().extern_names[id] = function;
}

bool environment::extern_named(uint64_t id) const {
    const environment* root = this;
    while (root->parent_) { root = root->parent_.get(); }
    return root->root_ && root->root_->extern_names.count(id) != 0;
}

std::string_view environment::undefined_text(uint64_t id, std::string_view otherwise) const {
    const environment* root = this;
    while (root->parent_) { root = root->parent_.get(); }
    if (root->root_) {
        const auto& externs = root->root_->extern_names;
        if (auto it = externs.find(id); it != externs.end()) {
            return it->second ? "'{0}' is declared extern but never defined"
                              : "'{0}' is declared extern but never defined (an 'inline' declaration creates it)";
        }
        if (root->root_->undefined_reason) {
            if (const std::string_view reason = root->root_->undefined_reason(id); !reason.empty()) { return reason; }
        }
    }
    if (otherwise == "Undefined variable '{0}'") {
        if (const std::string_view later = later_member_text(id); !later.empty()) { return later; }
    }
    return otherwise;
}

// A name a namespace view of this chain does not hold but its namespace holds now: a unit loaded after the view's code declared it
JAI_NOINLINE std::string_view environment::later_member_text(uint64_t id) const {
    for (const environment* env = this; env && !symbolizer_->frozen(); env = env->parent_.get()) {
        if (env->local_ids_.contains(id)) { return {}; }   // the lookup ended here: the unit's own member waits for its declaration
        if (!env->root_ || !env->root_->viewed_scope || !env->root_->viewed_scope->get_own_value_ptr(id)) { continue; }
        const std::string qualified = std::string(symbolizer_->get_string(env->root_->viewed_namespace)) + "::" + std::string(symbolizer_->get_string(id));
        return symbolizer_->get_string(symbolizer_->intern("Undefined variable '{0}': '" + qualified + "' was declared by a unit loaded after this code; write " +
                                                           qualified + ", or reload this unit"));
    }
    return {};
}

void environment::view_namespace(std::shared_ptr<environment> a_scope, uint64_t a_namespace) {
    namespace_scope_ = true;
    root_tables& r = root_tables_mut();
    r.viewed_scope = std::move(a_scope);
    r.viewed_namespace = a_namespace;
}

void environment::alias(uint64_t id, script_value* cell) {
    if (auto* it = flat_lookup_.find(id); it && *it == cell && local_ids_.contains(id)) { return; }
    flat_lookup_[id] = cell;
    local_ids_.insert(id);
    bump_env_epoch();   // the name may hide what the vm's lookup caches resolved past this scope
}

void environment::alias_own_cells(environment& a_scope) {
    a_scope.local_ids_.for_each([&](uint64_t id, bool) {
        if (auto* cell = a_scope.flat_lookup_.find(id); cell && *cell) {
            flat_lookup_[id] = *cell;
            local_ids_.insert(id);
        }
    });
    bump_env_epoch();
}

void environment::explain_undefined(std::function<std::string_view(uint64_t)> a_reason) {
    root_tables_mut().undefined_reason = std::move(a_reason);
}

bool environment::define_variable(uint64_t id, const script_value& value) {
    JAI_CENSUS(env_define_id);
    return define_variable(id, script_value(value));
}

bool environment::define_variable(uint64_t id, script_value&& value) {
    JAI_CENSUS(env_define_id);
    if (parent_) {
        define(id, std::move(value));
        return true;
    }
    const unit_stamp unit = symbolizer_->current_unit();
    root_tables& r = root_tables_mut();
    if (!local_ids_.contains(id)) {
        define(id, std::move(value));
        r.unit_of[id] = unit;
        return true;
    }
    if (auto cell = r.inline_cells.find(id); cell != r.inline_cells.end()) {
        if (cell->second.size() != 1 || cell->second.front() != unit.id) { return false; }
        r.inline_cells.erase(cell);
        define(id, std::move(value));   // the running unit's own inline cell turns plain in place
        r.unit_of[id] = unit;
        return true;
    }
    auto owner = r.unit_of.find(id);
    const unit_stamp flat_unit = owner == r.unit_of.end() ? unit_stamp{} : owner->second;
    if (flat_unit.id == unit.id) {
        define(id, std::move(value));   // the same unit writes in place; the cell keeps the seq of its first declaration
        return true;
    }
    if (script_value* own = promote_version(id, unit)) {
        *own = std::move(value);
        return true;
    }
    auto* flat = flat_lookup_.find(id);
    if (!flat) {
        define(id, std::move(value));
        r.unit_of[id] = unit;
        return true;
    }
    std::vector<binding_version>& earlier = r.versions[id];
    if (earlier.empty()) { symbolizer_->add_shared_cell(flat_unit.seq); }
    symbolizer_->add_shared_cell(unit.seq);
    earlier.push_back({flat_unit, *flat});
    *flat = &local_storage_.push_back(std::move(value));
    r.unit_of[id] = unit;
    note_binding_moved(id);
    return true;
}

void environment::undeclare_variable(uint64_t id) {
    auto* flat = flat_lookup_.find(id);
    if (!flat || !*flat) { return; }
    const script_value dying = std::move(**flat);
    if (root_) {
        root_tables& r = *root_;
        r.inline_cells.erase(id);
        if (auto earlier = r.versions.find(id); earlier != r.versions.end()) {   // another unit's cell is the binding again
            const binding_version before = earlier->second.back();
            earlier->second.pop_back();
            symbolizer_->drop_shared_cell(r.unit_of[id].seq);
            if (earlier->second.empty()) {
                symbolizer_->drop_shared_cell(before.unit.seq);
                r.versions.erase(earlier);
            }
            *flat = before.cell;
            if (before.unit.id != 0) { r.unit_of[id] = before.unit; } else { r.unit_of.erase(id); }
            note_binding_moved(id);
            return;
        }
        r.unit_of.erase(id);
    }
    flat_lookup_.erase(id);
    local_ids_.erase(id);
    bump_env_epoch();
    if (engine_ && !parent_) { detail::engine_access::note_program_binding(*engine_, this, id); }
}

void environment::note_binding_moved(uint64_t id) {
    symbolizer_->note_shadow();
    if (engine_) {
        if (execution_backend* backend = detail::engine_access::get_execution_backend(*engine_)) { backend->call_gates_changed(); }   // its pushes now set the unit
    }
    bump_env_epoch();
    if (engine_) { detail::engine_access::note_program_binding(*engine_, this, id); }
}

// Every cell of the names several units declare, added to the runs' views or dropped from them, where the tables change as a whole
void environment::count_shared_cells(bool a_added) {
    if (!root_) { return; }
    const auto count = [&](const unit_stamp& unit) { a_added ? symbolizer_->add_shared_cell(unit.seq) : symbolizer_->drop_shared_cell(unit.seq); };
    for (const auto& [id, earlier] : root_->versions) {
        const auto owner = root_->unit_of.find(id);
        count(owner == root_->unit_of.end() ? unit_stamp{} : owner->second);
        for (const auto& v : earlier) { count(v.unit); }
    }
}

// A unit running again declares its name again: the cell it declared before is the newest binding once more, and the cell that
// shadowed it keeps its place among the versions
script_value* environment::promote_version(uint64_t id, const unit_stamp& unit) {
    root_tables& r = root_tables_mut();
    auto versions = r.versions.find(id);
    if (versions == r.versions.end()) { return nullptr; }
    for (auto& v : versions->second) {
        if (v.unit.id != unit.id || !v.cell) { continue; }
        auto* flat = flat_lookup_.find(id);
        if (!flat) { return nullptr; }
        auto owner = r.unit_of.find(id);
        script_value* own = v.cell;
        symbolizer_->drop_shared_cell(v.unit.seq);
        symbolizer_->add_shared_cell(unit.seq);
        v = {owner == r.unit_of.end() ? unit_stamp{} : owner->second, *flat};
        *flat = own;
        r.unit_of[id] = unit;
        note_binding_moved(id);
        return own;
    }
    return nullptr;
}

std::vector<std::pair<uint64_t, const script_value*>> environment::unit_variables(uint32_t unit) const {
    std::vector<std::pair<uint64_t, const script_value*>> out;
    if (parent_ || !root_) { return out; }
    for (const auto& [id, owner] : root_->unit_of) {
        if (owner.id != unit || root_->inline_cells.count(id)) { continue; }
        auto* flat = flat_lookup_.find(id);
        if (flat && *flat) { out.emplace_back(id, *flat); }
    }
    for (const auto& [id, versions] : root_->versions) {
        for (const auto& v : versions) { if (v.unit.id == unit && v.cell) { out.emplace_back(id, v.cell); } }
    }
    return out;
}

std::vector<uint32_t> environment::declaring_units(uint64_t id) const {
    std::vector<uint32_t> out;
    if (parent_ || !root_) { return out; }
    if (const auto owner = root_->unit_of.find(id); owner != root_->unit_of.end() && owner->second.id != 0) { out.push_back(owner->second.id); }
    if (const auto earlier = root_->versions.find(id); earlier != root_->versions.end()) {
        for (const auto& v : earlier->second) { if (v.unit.id != 0 && v.cell) { out.push_back(v.unit.id); } }
    }
    return out;
}

script_value* environment::same_unit_cell(uint64_t id) {
    if (parent_ || !local_ids_.contains(id)) { return nullptr; }
    const unit_stamp unit = symbolizer_->current_unit();
    root_tables& r = root_tables_mut();
    if (auto cell = r.inline_cells.find(id); cell != r.inline_cells.end()) {
        if (cell->second.size() != 1 || cell->second.front() != unit.id) { return nullptr; }
        r.inline_cells.erase(cell);   // the running unit's own inline cell turns plain in place
        r.unit_of[id] = unit;
    }
    auto owner = r.unit_of.find(id);
    if (owner != r.unit_of.end() && owner->second.id == unit.id) {
        auto* flat = flat_lookup_.find(id);
        return flat ? *flat : nullptr;
    }
    return promote_version(id, unit);
}

const script_value* environment::in_place_cell(uint64_t id) const {
    if (parent_ || !root_ || !local_ids_.contains(id)) { return nullptr; }
    const unit_stamp unit = symbolizer_->current_unit();
    if (auto cell = root_->inline_cells.find(id); cell != root_->inline_cells.end() && (cell->second.size() != 1 || cell->second.front() != unit.id)) { return nullptr; }
    auto owner = root_->unit_of.find(id);
    if (root_->inline_cells.count(id) || (owner != root_->unit_of.end() && owner->second.id == unit.id)) {
        auto* flat = flat_lookup_.find(id);
        return flat ? *flat : nullptr;
    }
    if (auto versions = root_->versions.find(id); versions != root_->versions.end()) {
        for (const auto& v : versions->second) { if (v.unit.id == unit.id) { return v.cell; } }
    }
    return nullptr;
}

// The binding of a versioned name for the running code: its own unit's cell when that unit declared the
// name, else the cell declared most recently among those declared no later than the code's execution
// (top-level code: its current run; a function: the run that minted it), else the flat cell (a forward
// reference keeps today's late binding); the host outside any execution (unit 0) reads the newest. A nearer scope that
// declares the name (a namespace's, a block's) holds its own cell, which no version of the global stands for
script_value* environment::shadowed_cell(uint64_t id) const {
    const environment* root = this;
    while (root->parent_) {
        if (root->local_ids_.contains(id)) { return nullptr; }
        root = root->parent_.get();
    }
    if (!root->root_ || root->root_->versions.empty()) { return nullptr; }
    const root_tables& r = *root->root_;
    auto versions = r.versions.find(id);
    if (versions == r.versions.end()) { return nullptr; }
    auto* flat = root->flat_lookup_.find(id);
    if (!flat) { return nullptr; }
    const unit_stamp me = symbolizer_->current_unit();
    if (me.id == 0) { return *flat; }
    auto owner = r.unit_of.find(id);
    const unit_stamp flat_unit = owner == r.unit_of.end() ? unit_stamp{} : owner->second;
    if (flat_unit.id == me.id) { return *flat; }
    for (const auto& v : versions->second) {
        if (v.unit.id == me.id) { return v.cell; }
    }
    script_value* pick = flat_unit.seq <= me.seq ? *flat : nullptr;
    std::uint64_t pick_seq = flat_unit.seq;
    for (const auto& v : versions->second) {
        if (v.unit.seq <= me.seq && (!pick || v.unit.seq > pick_seq)) { pick = v.cell; pick_seq = v.unit.seq; }
    }
    return pick ? pick : *flat;
}

checked_result<void> environment::assign(const std::string& name, const script_value& value) {
    JAI_CENSUS(env_get_name);
    if (const auto id = symbolizer_->find(name)) { return assign(*id, value); }
    const auto [text, parked] = unknown_name_error(name);
    return checked_result<void>(make_error_code(runtime_error_code::undefined_variable), text, parked);
}

checked_result<std::reference_wrapper<const script_value>> environment::get_ref(const std::string& name) const {
    JAI_CENSUS(env_get_name);
    if (const auto id = symbolizer_->find(name)) { return get_ref(*id); }
    const auto [text, parked] = unknown_name_error(name);
    return checked_result<std::reference_wrapper<const script_value>>(make_error_code(runtime_error_code::undefined_variable), text, parked);
}

checked_result<std::reference_wrapper<const script_value>> environment::get_ref(uint64_t id) const {
    JAI_CENSUS(env_get_ref_id);
    // For method environments, handle 'this' specially
    if (kind_ == env_kind::method && id == symbolizer_->get_this_id()) {
        return std::cref(method_->this_object);
    }
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { return std::cref(*cell); }
    }

    // Check cache first (O(1))
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        return std::cref(**it);
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            flat_lookup_[id] = (*parent_it);
            return std::cref(*((*parent_it)));
        }
    }

    // SLOW PATH: Cache miss - walk parent chain
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            return std::cref(*ptr);
        }
    }

    // Kind-specific fallback: check 'this' object fields for method environments
    if (kind_ == env_kind::method) {
        auto this_type = method_->this_object.type();
        if (id != symbolizer_->get_this_id() &&
            (this_type == script_value_type::jai_object_type || this_type == script_value_type::jai_shared_ptr_type) &&
            !method_->this_object.is_null()) {
            auto obj_holder = method_->this_object.get_object_holder();
            if (obj_holder && obj_holder->holds_object()) {
                auto instance = obj_holder->instance_handle();

                if (auto access = receiver_member_access(*this, *instance, id); !access) [[unlikely]] {
                    return access.error_value();
                }
                // Try to get instance field first (return const reference)
                const script_value& inst_field_ref = instance->get_field(id, false);
                if (!inst_field_ref.is_invalid() && !detail::cpp_property_getter_id(instance.get(), id)) {
                    return std::cref(inst_field_ref);
                }

                // Try to get static field from class definition (return const reference)
                if (const script_value* field_ptr = method_static_cell(*this, *instance, id)) {
                    return std::cref(*field_ptr);
                }
            }
        }
    }

    // Kind-specific fallback: check static fields for static_method environments
    if (kind_ == env_kind::static_method && method_ && method_->class_def) {
        const script_value* field_ptr = method_->class_def->find_static_field_in_chain(id);
        if (field_ptr) {
            return std::cref(*field_ptr);
        }
    }

    return checked_result<std::reference_wrapper<const script_value>>(
        make_error_code(runtime_error_code::undefined_variable),
        undefined_text(id), id);
}

checked_result<std::reference_wrapper<script_value>> environment::get_ref(const std::string& name) {
    JAI_CENSUS(env_get_name);
    if (const auto id = symbolizer_->find(name)) { return get_ref(*id); }
    const auto [text, parked] = unknown_name_error(name);
    return checked_result<std::reference_wrapper<script_value>>(make_error_code(runtime_error_code::undefined_variable), text, parked);
}

checked_result<std::reference_wrapper<script_value>> environment::get_ref(uint64_t id) {
    JAI_CENSUS(env_get_ref_id);
    // For method environments, handle 'this' specially (note: this is non-const so we return mutable ref)
    if (kind_ == env_kind::method && id == symbolizer_->get_this_id()) {
        return std::ref(method_->this_object);
    }

    // Check cache first (O(1))
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        return std::ref(**it);
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            flat_lookup_[id] = (*parent_it);
            return std::ref(*((*parent_it)));
        }
    }

    // SLOW PATH: Cache miss - walk parent chain
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            return std::ref(*ptr);
        }
    }

    // Kind-specific fallback: check 'this' object fields for method environments
    if (kind_ == env_kind::method) {
        auto this_type = method_->this_object.type();
        if (id != symbolizer_->get_this_id() &&
            (this_type == script_value_type::jai_object_type || this_type == script_value_type::jai_shared_ptr_type) &&
            !method_->this_object.is_null()) {
            auto obj_holder = method_->this_object.get_object_holder();
            if (obj_holder && obj_holder->holds_object()) {
                auto instance = obj_holder->instance_handle();

                if (auto access = receiver_member_access(*this, *instance, id); !access) [[unlikely]] {
                    return access.error_value();
                }
                // Try to get instance field first (return non-const reference)
                script_value& inst_field_ref = instance->get_field(id, false);
                if (!inst_field_ref.is_invalid() && !detail::cpp_property_getter_id(instance.get(), id)) {
                    return std::ref(inst_field_ref);
                }

                // Try to get static field from class definition (return non-const reference)
                if (script_value* field_ptr = method_static_cell(*this, *instance, id)) {
                    return std::ref(*field_ptr);
                }
            }
        }
    }

    // Kind-specific fallback: check static fields for static_method environments
    if (kind_ == env_kind::static_method && method_ && method_->class_def) {
        script_value* field_ptr = method_->class_def->find_static_field_in_chain(id);
        if (field_ptr) {
            return std::ref(*field_ptr);
        }
    }

    return checked_result<std::reference_wrapper<script_value>>(
        make_error_code(runtime_error_code::undefined_variable),
        undefined_text(id), id);
}

checked_result<void> environment::assign(const std::string& name, script_value&& value) {
    JAI_CENSUS(env_get_name);
    if (const auto id = symbolizer_->find(name)) { return assign(*id, std::move(value)); }
    const auto [text, parked] = unknown_name_error(name);
    return checked_result<void>(make_error_code(runtime_error_code::undefined_variable), text, parked);
}

checked_result<void> environment::assign(uint64_t id, const script_value& value) {
    JAI_CENSUS(env_assign_id);
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { *cell = value; return {}; }
    }
    // Check cache first (O(1))
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        **it = value;
        return {};
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            flat_lookup_[id] = (*parent_it);
            *((*parent_it)) = value;
            return {};
        }
    }

    // SLOW PATH: Cache miss - walk parent chain
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            *ptr = value;
            return {};
        }
    }

    // Kind-specific fallback: assign to 'this' object fields for method environments
    if (kind_ == env_kind::method) {
        auto this_type = method_->this_object.type();
        if (id != symbolizer_->get_this_id() &&
            (this_type == script_value_type::jai_object_type || this_type == script_value_type::jai_shared_ptr_type)) {
            auto obj_holder = method_->this_object.get_object_holder();
            if (obj_holder && obj_holder->holds_object()) {
                auto instance = obj_holder->instance_handle();
                if (instance && instance->has_field(id)) {
                    // A hybrid's C++ property stores through its setter (a same-named
                    // script field shadows it)
                    if (uint64_t setter_id = detail::cpp_property_setter_id(instance.get(), id)) {
                        return detail::write_cpp_property(method_->this_object, instance->get_class_definition(), setter_id, value);
                    }
                    // Typed fields enforce like locals (declared type; auto infers)
                    auto enforced = instance->field_store(id, value, [&] { return clone_for_assignment(value); });
                    if (!enforced) {
                        return enforced.error_value();
                    }
                    instance->set_field_unchecked(id, enforced.value());
                    return {};
                }
            }
        }
    }

    // Kind-specific fallback: assign to static fields for static_method environments
    if (kind_ == env_kind::static_method && method_ && method_->class_def) {
        if (class_definition* owner = detail::bare_static_owner(method_->class_def.get(), nullptr, id)) {
            auto enforced = owner->static_store(id, value, [&] { return clone_for_assignment(value); });
            if (!enforced) {
                return enforced.error_value();
            }
            if (owner->set_static_field(id, std::move(enforced.value()))) {
                return {};
            }
        }
    }

    return checked_result<void>(
        make_error_code(runtime_error_code::undefined_variable),
        undefined_text(id), id);
}

checked_result<void> environment::assign(uint64_t id, script_value&& value) {
    JAI_CENSUS(env_assign_id);
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { *cell = std::move(value); return {}; }
    }
    // Check cache first (O(1))
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        **it = std::move(value);
        return {};
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            flat_lookup_[id] = (*parent_it);
            *((*parent_it)) = std::move(value);
            return {};
        }
    }

    // SLOW PATH: Cache miss - walk parent chain
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            *ptr = std::move(value);
            return {};
        }
    }

    // Kind-specific fallback: assign to 'this' object fields for method environments
    if (kind_ == env_kind::method) {
        auto this_type = method_->this_object.type();
        if (id != symbolizer_->get_this_id() &&
            (this_type == script_value_type::jai_object_type || this_type == script_value_type::jai_shared_ptr_type)) {
            auto obj_holder = method_->this_object.get_object_holder();
            if (obj_holder && obj_holder->holds_object()) {
                auto instance = obj_holder->instance_handle();
                if (instance && instance->has_field(id)) {
                    if (uint64_t setter_id = detail::cpp_property_setter_id(instance.get(), id)) {
                        return detail::write_cpp_property(method_->this_object, instance->get_class_definition(), setter_id, value);
                    }
                    // Typed fields enforce like locals (declared type; auto infers)
                    auto enforced = instance->field_store(id, value, [&] { return std::move(value); });
                    if (!enforced) {
                        return enforced.error_value();
                    }
                    instance->set_field_unchecked(id, enforced.value());
                    return {};
                }
            }
        }
    }

    // Kind-specific fallback: assign to static fields for static_method environments
    if (kind_ == env_kind::static_method && method_ && method_->class_def) {
        if (class_definition* owner = detail::bare_static_owner(method_->class_def.get(), nullptr, id)) {
            auto enforced = owner->static_store(id, value, [&] { return std::move(value); });
            if (!enforced) {
                return enforced.error_value();
            }
            if (owner->set_static_field(id, std::move(enforced.value()))) {
                return {};
            }
        }
    }

    return checked_result<void>(
        make_error_code(runtime_error_code::undefined_variable),
        undefined_text(id), id);
}

bool environment::contains(const std::string& name) const {
    JAI_CENSUS(env_get_name);
    const auto id = symbolizer_->find(name);
    return id && contains(*id);
}

bool environment::contains(uint64_t id) const {
    JAI_CENSUS(env_contains);
    // Check cache first (O(1))
    const auto* own = flat_lookup_.find(id);
    if (own && *own) {
        return true;
    }
    const environment* waits = own ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        if (const auto* cell = p->flat_lookup_.find(id)) {
            if (!*cell) [[unlikely]] { waits = p; break; }
            // Found in ancestor cache - we know it exists
            // Note: we don't cache here since contains() is just a check
            return true;
        }
    }

    // SLOW PATH: Cache miss - walk parent chain
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            return true;
        }
    }
    return false;
}

std::unordered_map<std::string_view, script_value> environment::get_local_variables() const {
    std::unordered_map<std::string_view, script_value> result;
    local_ids_.for_each([&](uint64_t id, bool) {
        if (auto* it = flat_lookup_.find(id); it && *it) { result[symbolizer_->get_string(id)] = **it; }
    });
    return result;
}

void environment::append_scope_variables(const environment* from, const environment* stop,
                                         std::vector<std::pair<std::string, script_value>>& out) {
    for (const environment* env = from; env && env != stop && !env->is_program_scope(); env = env->parent_raw()) {
        std::vector<std::pair<std::string, script_value>> scope;
        env->local_ids_.for_each([&](uint64_t id, bool) {
            const std::string_view name = env->symbolizer_->get_string(id);
            if (name.empty() || name.starts_with("__") || name.front() == '\x01' || name.find('.') != std::string_view::npos) { return; }
            if (std::any_of(out.begin(), out.end(), [&](const auto& seen) { return seen.first == name; })) { return; }
            if (auto* cell = env->flat_lookup_.find(id); cell && *cell) { scope.emplace_back(std::string(name), **cell); }
        });
        for (auto& entry : scope) { out.push_back(std::move(entry)); }
        if (env->is_method_env() && !env->get_this_object().is_null() &&   // an instance scope names its object by itself: a closure's holds no other name for it
            std::none_of(out.begin(), out.end(), [](const auto& seen) { return seen.first == "this"; })) { out.emplace_back("this", env->get_this_object()); }
    }
}

script_value* environment::find_scope_variable(const environment* from, const environment* stop, uint64_t id) {
    for (const environment* env = from; env && env != stop && !env->is_program_scope(); env = env->parent_raw()) {
        if (auto* cell = env->flat_lookup_.find(id); cell && env->local_ids_.contains(id)) { return *cell; }
    }
    return nullptr;
}

std::vector<std::pair<uint64_t, const script_value*>> environment::own_definitions() const {
    std::vector<std::pair<uint64_t, const script_value*>> result(local_storage_.size(), {UINT64_MAX, nullptr});
    local_ids_.for_each([&](uint64_t id, bool) {
        auto* cell = flat_lookup_.find(id);
        if (!cell) { return; }
        for (size_t i = 0; i < local_storage_.size(); ++i) {
            if (&local_storage_[i] == *cell) { result[i] = {id, *cell}; break; }
        }
    });
    std::erase_if(result, [](const auto& entry) { return !entry.second; });
    return result;
}

static bool ends_shared(const script_value& v) { return script_value::is_shared_cell(v) && detail::pass_value_ends(v); }

// A variable its closures share takes its turn to die as a frame's slot does
void environment::end_shared_variables() {
    const detail::cell_recheck recheck{engine_};
    reverse_destroyed_values values;
    std::vector<script_value::scope_slot> below;
    for (script_value& v : local_storage_) {
        below.push_back({static_cast<uint32_t>(values.size()), false});
        values.push_back(std::move(v));
    }
    local_storage_.clear();
    while (!values.empty()) {
        below.pop_back();
        if (ends_shared(values.back())) { script_value::end_shared_slot(values.data(), values.size() - 1, below, engine_); }
        values.pop_back();
    }
}

void environment::clear_values() {
    if (local_ids_.empty() && local_storage_.empty()) {
        return;   // nothing to destroy, nothing for vm lookup caches to go stale on
    }
    local_ids_.for_each([&](uint64_t id, bool) { flat_lookup_.erase(id); });

    // Destroy locals in REVERSE declaration order (C++ LIFO semantics): script class
    // destructors observably fire here, and deque::clear()'s element destruction
    // order is implementation-defined (MS STL and libstdc++ disagree).
    while (!local_storage_.empty()) {
        if (parent_ && ends_shared(local_storage_.back())) {
            end_shared_variables();
            break;
        }
        local_storage_.pop_back();
    }
    local_ids_.clear();
    root_.reset();
    bump_env_epoch();   // local storage died: stale vm lookup-cache pointers must miss
}

void environment::clear_parent_cache() {
    // Remove non-local entries (parent/field pointers that may be stale)
    // Keep local variable entries (which have stable pointers into local_storage_)
    flat_lookup_.erase_if([&](uint64_t id, script_value*) { return !local_ids_.contains(id); });
    bump_env_epoch();
}

environment::sandbox_structure environment::capture_sandbox_structure() const {
    sandbox_structure snap;
    snap.storage_count = local_storage_.size();
    local_ids_.for_each([&](uint64_t id, bool) {
        snap.local_ids.insert(id);
        if (script_value** slot = flat_lookup_.find(id)) {
            snap.local_bindings.emplace(id, *slot);
        }
    });
    if (root_) {
        snap.has_root = true;
        snap.root_versions = root_->versions;
        snap.root_unit_of = root_->unit_of;
        snap.root_inlines = root_->inline_cells;
        snap.root_externs = root_->extern_names;
    }
    return snap;
}

void environment::restore_sandbox_structure(const sandbox_structure& snap) {
    count_shared_cells(false);
    // Drop newly appended cells in reverse order (E1 destructor suppression is active when called from rollback)
    while (local_storage_.size() > snap.storage_count) {
        local_storage_.pop_back();
    }
    local_ids_.clear();
    flat_lookup_.clear();
    for (uint64_t id : snap.local_ids) {
        local_ids_.insert(id);
    }
    for (const auto& [id, ptr] : snap.local_bindings) {
        flat_lookup_[id] = ptr;
    }
    if (snap.has_root) {
        root_tables& rt = root_tables_mut();
        rt.versions = snap.root_versions;
        rt.unit_of = snap.root_unit_of;
        rt.inline_cells = snap.root_inlines;
        rt.extern_names = snap.root_externs;
    } else if (root_) {
        root_->versions.clear();
        root_->unit_of.clear();
        root_->inline_cells.clear();
        root_->extern_names.clear();
    }
    count_shared_cells(true);
    if (symbolizer_->shadow_count() != 0) { symbolizer_->note_shadow(); }
    bump_env_epoch();
}

void environment::reset(std::shared_ptr<environment> new_parent) {
    JAI_CENSUS(env_reset);
    // Clear all local values first
    clear_values();

    // Only clear cache if parent actually changed
    // If same parent, cached pointers to parent chain remain valid
    // This is critical for recursive functions - avoids re-walking parent chain
    if (parent_.get() != new_parent.get()) {
        flat_lookup_.clear();
        take_serial();   // chain shape changed: vm lookup caches through this env are stale
    }

    parent_ = std::move(new_parent);
    if (parent_) { engine_ = parent_->engine_; }

    // Reset to standard kind and clear kind-specific fields
    kind_ = env_kind::standard;
    if (method_) {
        method_->this_object = script_value::make_null(nullptr);
        method_->class_def.reset();
    }
    access_context_ = nullptr;
    vm_pinned_scope_ = false;
    call_scope_ = false;
    if (method_) { method_->bound_method = script_value::make_null(nullptr); }
}

void environment::reset_as_method(std::shared_ptr<environment> parent, script_value this_obj) {
    JAI_CENSUS(env_reset);
    // Clear all local values first
    clear_values();

    // Only clear cache if parent actually changed
    if (parent_.get() != parent.get()) {
        flat_lookup_.clear();
        take_serial();   // chain shape changed: vm lookup caches through this env are stale
    }

    parent_ = std::move(parent);
    if (parent_) { engine_ = parent_->engine_; }

    // Set to method kind with this object (caller stamps set_access_context after)
    kind_ = env_kind::method;
    method_box().this_object = std::move(this_obj);
    method_->class_def.reset();
    access_context_ = nullptr;
    vm_pinned_scope_ = false;
    call_scope_ = false;
    method_->bound_method = script_value::make_null(nullptr);
}

void environment::reset_as_static_method(std::shared_ptr<environment> parent, std::shared_ptr<class_definition> class_def) {
    JAI_CENSUS(env_reset);
    // Clear all local values first
    clear_values();

    // Only clear cache if parent actually changed
    if (parent_.get() != parent.get()) {
        flat_lookup_.clear();
        take_serial();   // chain shape changed: vm lookup caches through this env are stale
    }

    parent_ = std::move(parent);
    if (parent_) { engine_ = parent_->engine_; }

    // Set to static_method kind with class definition
    kind_ = env_kind::static_method;
    method_box().this_object = script_value::make_null(nullptr);
    method_->class_def = class_def;
    access_context_ = method_->class_def.get();
    vm_pinned_scope_ = false;
    call_scope_ = false;
    method_->bound_method = script_value::make_null(nullptr);
}

std::unordered_map<std::string_view, script_value> environment::get_all_variables() const {
    // With lazy caching, we need to walk the parent chain to get all variables
    std::unordered_map<std::string_view, script_value> allVars;

    // First, get all from parent (if any)
    if (parent_) {
        allVars = parent_->get_all_variables();
    }

    // Then add/override with our local variables
    local_ids_.for_each([&](uint64_t id, bool) {
        if (auto* it = flat_lookup_.find(id); it && *it) { allVars[symbolizer_->get_string(id)] = **it; }
    });
    return allVars;
}

std::unordered_map<std::string_view, const script_value*> environment::get_all_variable_cells() const {
    std::unordered_map<std::string_view, const script_value*> cells;
    if (parent_) {
        cells = parent_->get_all_variable_cells();
    }
    local_ids_.for_each([&](uint64_t id, bool) {
        if (auto* it = flat_lookup_.find(id); it && *it) { cells[symbolizer_->get_string(id)] = *it; }
    });
    return cells;
}

script_value* environment::get_value_ptr(uint64_t id) {
    JAI_CENSUS(env_value_ptr);
    // For method environments, handle 'this' specially
    if (kind_ == env_kind::method && id == symbolizer_->get_this_id()) {
        return &method_->this_object;
    }
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { return cell; }
    }

    // Check cache first (O(1))
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        return (*it);
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup

    // FAST PATH: Iterate parent caches without function call overhead
    // This is critical for deep recursion (Fibonacci, BST) where the same
    // function name is looked up repeatedly at each call depth.
    // Once any ancestor has it cached, all descendants benefit.
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            // Found in ancestor cache - copy to our cache and return
            flat_lookup_[id] = (*parent_it);
            return (*parent_it);
        }
    }

    // SLOW PATH: No ancestor had it cached - do full lookup
    // This handles first-time lookups, locals, 'this' fields, static fields, etc.
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            return ptr;
        }
    }
    return kind_fallback_ptr(id);
}

// get_value_ptr's answer at this level once no cache from here up holds id (the recursion it replaces re-scanned every
// ancestor's cache at every level): each level's own 'this' and unit shadows nearest first, then the kind fallbacks farthest
// first; the levels between this one and the answering one memoize it, as the recursive form's returns did
script_value* environment::uncached_value_ptr(uint64_t id, const environment* stop) {
    const uint64_t this_id = symbolizer_->get_this_id();
    const bool shadows = symbolizer_->shadow_count() != 0;
    auto memoize_below = [&](const environment* answering, script_value* ptr) {
        for (environment* q = this; q != answering; q = chain_step(q->parent_.get())) { q->flat_lookup_[id] = ptr; }
        return ptr;
    };
    std::vector<environment*> with_fallback;
    for (environment* q = this; q != stop; q = chain_step(q->parent_.get())) {
        if (q->kind_ == env_kind::method && id == this_id) { return memoize_below(q, &q->method_->this_object); }
        if (shadows) [[unlikely]] {
            if (script_value* cell = q->shadowed_cell(id)) { return memoize_below(q, cell); }
        }
        if (q->kind_ != env_kind::standard) { with_fallback.push_back(q); }
    }
    for (auto it = with_fallback.rbegin(); it != with_fallback.rend(); ++it) {
        if (script_value* ptr = (*it)->kind_fallback_ptr(id)) { return memoize_below(*it, ptr); }
    }
    return nullptr;
}

// The kind-specific tail of get_value_ptr: a method environment's 'this' fields and statics, a static method's statics
script_value* environment::kind_fallback_ptr(uint64_t id) {
    // Kind-specific fallback: check 'this' object fields for method environments
    if (kind_ == env_kind::method) {
        auto this_type = method_->this_object.type();
        if (id != symbolizer_->get_this_id() &&
            (this_type == script_value_type::jai_object_type || this_type == script_value_type::jai_shared_ptr_type) &&
            !method_->this_object.is_null()) {
            auto obj_holder = method_->this_object.get_object_holder();
            if (obj_holder && obj_holder->holds_object()) {
                auto instance = obj_holder->instance_handle();

                if (!receiver_member_access(*this, *instance, id)) [[unlikely]] {
                    return nullptr;   // out of reach: the value site raises the access text
                }
                // Try to get instance field - get_field returns a reference. A C++ property's
                // placeholder is never an env cell (contains/get_env_var_ptr/vm_storage_lookup
                // walk through here): the this-tails read it through its getter
                script_value& field_ref = instance->get_field(id, false);
                if (!field_ref.is_invalid() && !detail::cpp_property_getter_id(instance.get(), id)) {
                    return &field_ref;
                }

                // Try to get static field from class definition
                if (script_value* static_ptr = method_static_cell(*this, *instance, id)) {
                    return static_ptr;
                }
            }
        }
    }

    // Kind-specific fallback: check static fields for static_method environments
    if (kind_ == env_kind::static_method && method_ && method_->class_def) {
        script_value* field_ptr = method_->class_def->find_static_field_in_chain(id);
        if (field_ptr) {
            return field_ptr;
        }
    }

    return nullptr;
}

script_value* environment::get_env_var_ptr(uint64_t id) {
    if (symbolizer_->shadow_count() != 0) [[unlikely]] {
        if (script_value* cell = shadowed_cell(id)) { return cell; }
    }
    auto* it = flat_lookup_.find(id);
    if (it && *it) {
        return (*it);
    }
    const environment* waits = it ? this : nullptr;   // a namespace view's own member that has not been declared ends the lookup
    for (auto* p = waits ? nullptr : chain_step(parent_.get()); p != nullptr; p = chain_step(p->parent_.get())) {
        auto* parent_it = p->flat_lookup_.find(id);
        if (parent_it) {
            if (!*parent_it) [[unlikely]] { waits = p; break; }
            flat_lookup_[id] = (*parent_it);
            return (*parent_it);
        }
    }
    if (parent_ && waits != this) {
        script_value* ptr = parent_->uncached_value_ptr(id, waits);
        if (ptr) {
            flat_lookup_[id] = ptr;
            return ptr;
        }
    }
    return nullptr;
}

checked_result<script_value> bound_method_fn::call(const std::vector<script_value>& args, bool host_call) const {
    const auto& method_func = method.as_function();
    const auto* dispatch = method_func.target<script_method_dispatch>();
    auto result = dispatch ? dispatch->invoke(this_obj, args, 0, host_call) : [&]() {
        std::vector<script_value> method_args;
        method_args.reserve(args.size() + 1);
        method_args.push_back(this_obj);
        method_args.insert(method_args.end(), args.begin(), args.end());
        return host_call ? method_func(method_args) : detail::call_function_value(method_func, method_args);
    }();

    detail::anchor_bound_method_result(this_obj, result);
    return result;
}

void detail::anchor_bound_method_result(const script_value& this_obj, checked_result<script_value>& result) {
    // If the method returned a NON-OWNING reference into its receiver (the
    // classic chaining idiom `Counter& increment() { ...; return *this; }`
    // produces a cpp-bound T& whose object_holder owns nothing), pin the
    // receiver's underlying object onto the result so it survives even when
    // the receiver was a temporary, e.g. `Counter().increment().add(5)`.
    // Without this, the temporary receiver is freed when this bound-method
    // closure is destroyed, leaving the returned reference dangling
    // (a use-after-free that Release builds happened to mask).
    if (result) { anchor_to_receiver(result.value(), this_obj); }
}

script_value make_bound_method(const script_value& this_obj, const script_value& method) {
    auto eng = this_obj.payload_engine();
    return script_value::make_function(bound_method_fn{this_obj, method}, eng);
}

} // namespace jai
