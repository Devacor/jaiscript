#include <jaiscript/jaiscript.hpp>
#include <jaiscript/detail/less_than.hpp>
#include <jaiscript/detail/asan_recycling.hpp>
#include <jaiscript/detail/method_value.hpp>
#include <jaiscript/core/script_type.hpp>
#include <jaiscript/core/engine_time.hpp>
#include <jaiscript/core/http_transport.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/coroutine.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/null_member_diagnostic.hpp>
#include <jaiscript/detail/redeclaration.hpp>
#include <jaiscript/detail/declared_names.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/float_text.hpp>
#include <jaiscript/detail/type_name_key.hpp>
#include <jaiscript/serialization/json_archive.hpp>
#include <jaiscript/stdlib/json.hpp>   // reconstruct_archive_value (hybrid field hydration)
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/integer_ops.hpp>   // kCheckedOverflow (overflow policy)
#include <jaiscript/detail/enum_value.hpp>
#include <jaiscript/detail/container_enforce.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/math_namespace.hpp>
#include <jaiscript/detail/array_namespace.hpp>
#include <jaiscript/detail/aggregate_lowering.hpp>
#include <jaiscript/detail/operator_table.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/work_budget.hpp>
#include <jaiscript/detail/host_time.hpp>
#include <jaiscript/detail/parallel_transform.hpp>
#include <jaiscript/detail/thread_pool_access.hpp>
#include <jaiscript/thread_pool.hpp>
#include <jaiscript/detail/ast_serializer.hpp>   // jaibite save/load
#include <jaiscript/core/load_report.hpp>
#include <jaiscript/detail/load_collector.hpp>
#include <jaiscript/detail/structural_equality.hpp>
#include <jaiscript/detail/format_spec.hpp>       // format_value builtin (template-string specs)
#include <jaiscript/detail/value_text.hpp>
#include <jaiscript/detail/binary_data.hpp>
#include <jaiscript/detail/regex_library.hpp>
#include <jaiscript/detail/template_library.hpp>
#include <jaiscript/debug/controller.hpp>         // engine::debugger()
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/arg_capture.hpp>
#include <jaiscript/detail/math_component_store.hpp>
#include <jaiscript/detail/release_machine.hpp>
#include <jaiscript/detail/constant_arguments.hpp>
#include <jaiscript/detail/type_value.hpp>
#include <jaiscript/detail/generics.hpp>
#include <jaiscript/detail/function_overloads.hpp>
#include <jaiscript/detail/run_record.hpp>
#include <jaiscript/detail/sandbox_state.hpp>
#include <jaiscript/core/script_run.hpp>
#include <jaiscript/detail/profiler.hpp>
#include <jaiscript/detail/profile_markers.hpp>
#ifdef JAISCRIPT_VM_COVERAGE
#include <jaiscript/vm/coverage.hpp>
#include <deque>
#include <mutex>
#endif
#if defined(__GNUC__)
#include <cxxabi.h>
#endif
#include <charconv>
#include <iostream>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <filesystem>
#include <thread>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

// One-syscall (mtime, size) stat for the execute_file fast lane.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <climits>
#else
#include <unistd.h>
#include <climits>
#endif

namespace jai {
// the engine's classes by name: transparent lookups, so a type name held as an interned view finds its class without a copy
struct class_name_hash { using is_transparent = void; size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); } };
using class_name_map = std::unordered_map<std::string, std::shared_ptr<class_definition>, class_name_hash, std::equal_to<>>;

// Factory defined by the VM backend TU (source/implementation/vm/vm_backend.cpp), and the backend's layout line
std::unique_ptr<execution_backend> create_vm_backend();
std::string vm_layout_line(const execution_backend* backend);
std::string vm_leaf_exit_line(const execution_backend* backend);

namespace {

// A checked error leaves a backend as "<text>: <category>" (std::system_error's what()). A text says everything the
// category would: the host sees the text alone, and the category only for an error that carries no text.
script_exception without_category_suffix(const script_exception& e) {
    if (e.thrown) { return e; }
    const std::string_view text = e.what();
    const auto& errors = runtime_error_category();
    // matched as a whole suffix: a category text may itself hold ": "
    for (int ev = 1; ev <= static_cast<int>(runtime_error_code::run_cancelled); ++ev) {
        const std::string category = errors.message(ev);
        if (text.size() > category.size() + 2 && text.ends_with(category) &&
            text.substr(text.size() - category.size() - 2, 2) == ": ") {
            return script_exception(std::string(text.substr(0, text.size() - category.size() - 2)), e.location());
        }
    }
    return e;
}

}

checked_result<script_value> detail::call_function_value(const script_function& function, const std::vector<script_value>& args) {
    if (const auto* thunk = function.target<script_callable_thunk>()) { return thunk->call(args, false); }
    if (const auto* method = function.target<script_method_dispatch>()) {
        if (args.empty()) { return method->operator()(args); }
        return method->invoke(args[0], args, 1, false);
    }
    if (const auto* static_method = function.target<script_static_method_dispatch>()) { return static_method->call(args, false); }
    if (const auto* bound = function.target<bound_method_fn>()) { return bound->call(args, false); }
    return function(args);
}

checked_result<script_value> script_callable_thunk::call(const std::vector<script_value>& args, bool host_call) const {
    // a bound method value's call, no host-boundary wrapping: hot vm call paths never get here (they recover the payload and enter in-loop)
    if (payload.kind == script_callable::kind_type::bound_method) { return bound_method_fn{*payload.this_obj(), *payload.bound_dispatch()}.call(args, host_call); }
    if (!eng) {
        return checked_result<script_value>(make_error_code(runtime_error_code::engine_destroyed), "Engine backend unavailable");
    }
    struct call { const script_callable& payload; const std::vector<script_value>& args; } c{payload, args};
    return detail::engine_access::checked_host_entry(*eng, [](execution_backend& be, void* ctx) {
        auto* cc = static_cast<call*>(ctx);
        return be.execute_callable(cc->payload, cc->args);
    }, &c, host_call);
}

namespace {

// A region waits for its slowest chunk, so only performance cores take one, leaving a hardware thread to the host
size_t automatic_parallel_thread_count() {
    const size_t hardware = std::max<size_t>(1, std::thread::hardware_concurrency());
    return std::max<size_t>(1, std::min(thread_pool::performance_core_count(), hardware - 1));
}

const char* spec_value_type_name(const script_value& v) {
    switch (v.type()) {
        case script_value_type::jai_null_type: return "null";
        case script_value_type::jai_bool_type: return "bool";
        case script_value_type::jai_int_type: return "int";
        case script_value_type::jai_float_type: return "float";
        case script_value_type::jai_char_type: return "char";
        case script_value_type::jai_string_type: return "string";
        case script_value_type::jai_utf8_string_type: return "utf8_string";
        case script_value_type::jai_array_type: return "array";
        case script_value_type::jai_map_type: return "map";
        case script_value_type::jai_function_type: return "function";
        case script_value_type::jai_object_type: return "object";
        case script_value_type::jai_shared_ptr_type: return "object";
        case script_value_type::jai_reference_type: return "reference";
        case script_value_type::jai_weak_ptr_type: return "weak_ptr";
        case script_value_type::jai_vec2_type:
        case script_value_type::jai_vec3_type:
        case script_value_type::jai_vec4_type:
        case script_value_type::jai_color_type:
        case script_value_type::jai_ivec2_type:
        case script_value_type::jai_ivec3_type: return math_type_name(v.type());
        case script_value_type::jai_profile_section_type: return "profile::section";
        default: return "unknown";
    }
}

void spec_format_int(std::string& out, script_int v, char type) {
    char buf[72];   // 64 binary digits + sign fits easily
    int base = type == 'b' ? 2 : (type == 'x' || type == 'X') ? 16 : 10;
    auto res = std::to_chars(buf, buf + sizeof(buf), v, base);
    out.assign(buf, res.ptr);
    if (type == 'X') {
        for (auto& c : out) { c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); }
    }
}

void spec_format_fixed(std::string& out, script_float v, int precision) {
    // Worst case: sign + 309 integral digits + '.' + capped precision (1024)
    if (std::isnan(v)) { out.assign(detail::k_nan_text); return; }
    char buf[1500];
    auto res = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, precision);
    out.assign(buf, res.ptr);
}

// The spec's grouping over a formatted number: its integer digits (hex digits for x / X / b) in groups of `group` joined by `sep`;
// zero_width > 0 pads that run with zeros (grouped too) until the whole text is at least that wide
void spec_group_digits(std::string& body, char sep, size_t group, int zero_width) {
    const size_t start = !body.empty() && (body[0] == '-' || body[0] == '+' || body[0] == ' ') ? 1 : 0;
    size_t end = start;
    while (end < body.size() && (group == 4 ? std::isxdigit(static_cast<unsigned char>(body[end])) : std::isdigit(static_cast<unsigned char>(body[end])))) { ++end; }
    std::string digits = body.substr(start, end - start);
    if (digits.empty()) { return; }
    const size_t fixed = start + (body.size() - end);
    auto grouped_size = [group](size_t n) { return n + (n - 1) / group; };
    while (zero_width > 0 && fixed + grouped_size(digits.size()) < static_cast<size_t>(zero_width)) { digits.insert(0, 1, '0'); }
    std::string out = body.substr(0, start);
    out.reserve(fixed + grouped_size(digits.size()));
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % group == 0) { out += sep; }
        out += digits[i];
    }
    out.append(body, end, std::string::npos);
    body = std::move(out);
}

void spec_format_float(std::string& out, script_float v, std::chars_format fmt, int precision) {
    if (std::isnan(v)) { out.assign(detail::k_nan_text); return; }
    char buf[1500];
    auto res = std::to_chars(buf, buf + sizeof(buf), v, fmt, precision);
    out.assign(buf, res.ptr);
}

// an enum's value under a spec that leaves it text: its name, or an enum_flags value's flags' names, into body; false for a value that
// shows as its number (out of line: an int's common path never reaches it)
JAI_NOINLINE bool enum_name_into(std::string& body, const type_info& shown, const script_value& v) {
    if (shown.enum_flags ? !detail::enum_flags_named(shown, v) : !shown.enum_name_of(v.unchecked_as_int())) { return false; }
    body.clear();
    detail::append_enum_value_text(body, shown, v);
    return true;
}

} // namespace

// Single runtime formatter behind `${expr:spec}` splices and stdlib {:spec} placeholders
// (declared in detail/format_spec.hpp). One definition = byte-identical output and error
// text on both backends.
std::string detail::format_value_with_spec(const script_value& value, const format_spec& spec, std::string_view raw_spec) {
    std::string result;
    format_value_into(result, value, spec, raw_spec);
    return result;
}

void detail::format_value_into(std::string& body, const script_value& value, const format_spec& spec, std::string_view raw_spec) {
    const script_value& v = value.is_reference() ? value.deref() : value;
    // an enum's value is its name (an enum_flags value its flags' names), which fill, align and width pad as text; any numeric part of a
    // spec formats its number
    const type_info* const shown = format_spec_needs_number(spec) || spec.group ? nullptr : shown_enum(v);
    bool numeric = v.is_int() || v.is_float();
    if (!format_spec_fits(spec, v.is_int(), v.is_float())) {
        throw runtime_error("format spec ':" + std::string(raw_spec) + "' does not apply to " + spec_value_type_name(v) + " value");
    }
    if (spec.type == 'x' || spec.type == 'X' || spec.type == 'b' || spec.type == 'd') {
        spec_format_int(body, v.as_int(), spec.type);
    } else if (spec.type == 'e' || spec.type == 'g') {
        const int precision = spec.precision >= 0 ? spec.precision : 6;   // std::format's {:e} / {:g} default
        const script_float f = v.is_int() ? static_cast<script_float>(v.as_int()) : v.as_float();
        spec_format_float(body, f, spec.type == 'e' ? std::chars_format::scientific : std::chars_format::general, spec.type == 'g' && precision == 0 ? 1 : precision);
    } else if (spec.type == 'f' || spec.precision >= 0) {
        const int precision = spec.precision >= 0 ? spec.precision : 6;   // std::format's {:f} default
        spec_format_fixed(body, v.is_int() ? static_cast<script_float>(v.as_int()) : v.as_float(), precision);
    } else if (v.raw_storage_index() == script_value::TYPEID_STRING) {
        body.assign(v.unchecked_as_string());
    } else if (shown && enum_name_into(body, *shown, v)) {
        numeric = false;
    } else if (v.raw_storage_index() == script_value::TYPEID_INT) {
        spec_format_int(body, v.unchecked_as_int(), 'd');
    } else {
        body = v.to_string();
    }
    if (numeric && spec.sign && !body.empty() && body[0] != '-') {
        body.insert(0, 1, spec.sign);   // '+' or ' ' before a non-negative number
    }
    if (numeric && spec.group) {
        const bool radix = spec.type == 'x' || spec.type == 'X' || spec.type == 'b';
        spec_group_digits(body, spec.group, radix ? 4 : 3, spec.zero && !spec.align ? spec.width : 0);
    } else if (numeric && spec.zero && !spec.align && static_cast<int>(body.size()) < spec.width) {
        // zero padding goes after the sign
        const size_t at = !body.empty() && (body[0] == '-' || body[0] == '+' || body[0] == ' ') ? 1 : 0;
        body.insert(at, static_cast<size_t>(spec.width) - body.size(), '0');
    }
    if (static_cast<int>(body.size()) < spec.width) {
        const size_t pad = static_cast<size_t>(spec.width) - body.size();
        const char align = spec.align ? spec.align : (numeric ? '>' : '<');
        if (align == '<') {
            body.append(pad, spec.fill);
        } else if (align == '>') {
            body.insert(0, pad, spec.fill);
        } else {   // '^' — like std::format, the extra fill char goes to the right
            const size_t left = pad / 2;
            body.insert(0, left, spec.fill);
            body.append(pad - left, spec.fill);
        }
    }
}

// Cost of matching args[0 .. paramTypes.size()) against paramTypes, using the same ranking as
// free-function overload resolution: exact 0 > int<->float small > convertible >
// object/inheritance, with a non-match returning -1. Single source of truth shared by
// OverloadSet::findBestMatch (free functions / constructors) and engine::cpp_signature_cost
// (C++ method dispatch, past 'this').
// Cost of an object argument for an object, shared_ptr<T> or weak_ptr<T> parameter, or -1 when its class cannot reach T
static int object_param_cost(
        const script_value& arg,
        script_value_type argType,
        const param_type_info& paramInfo,
        const std::unordered_map<std::type_index, std::shared_ptr<class_definition>>* classes_by_type,
        const class_name_map* classes_by_name) {
    if (!classes_by_type || paramInfo.cpp_type == std::type_index(typeid(void))) {
        return 50;                               // no C++ type info - typed overloads preferred
    }
    auto paramClassIt = classes_by_type->find(paramInfo.cpp_type);
    if (paramClassIt == classes_by_type->end()) {
        return 100;                              // expected class not found - accept with high cost
    }
    const std::string& expectedClassName = paramClassIt->second->get_name();
    auto instance = const_cast<script_value&>(arg).get_class_instance();
    class_definition* argClassDef = nullptr;
    std::optional<std::string_view> argClassName;
    if (instance) {
        argClassDef = instance->get_class_definition();
        if (!argClassDef) { argClassName = instance->get_class_name(); }
    } else {
        // cpp_bound / raw C++ holders carry the registered name on the holder
        auto holder = arg.get_object_holder();
        if (holder && !holder->type_name().empty()) {
            argClassName = holder->type_name();
            if (classes_by_name) {
                auto argClassIt = classes_by_name->find(holder->type_name());
                if (argClassIt != classes_by_name->end()) {
                    argClassDef = argClassIt->second.get();
                }
            }
        }
    }
    if (argClassDef) {
        if (argClassDef->get_name() == expectedClassName) {
            // Exact match; shared_ptr<T> -> T counts as a small conversion.
            return argType == script_value_type::jai_shared_ptr_type && paramInfo.base_type == script_value_type::jai_object_type ? 1 : 0;
        }
        if (argClassDef->is_subtype_of(expectedClassName)) { return 1; }
        // a layer speaks for its object as the object's own C++ type too: a Sprite under class Ext : Node is a Sprite
        if (instance && argClassDef->is_script_class() && classes_by_name) {
            const script_value* native = instance->native();
            const auto* native_holder = native ? native->peek_object_holder() : nullptr;
            if (native_holder && !native_holder->is_instance() && !native_holder->type_name().empty()) {
                auto stored = classes_by_name->find(native_holder->type_name());
                if (stored != classes_by_name->end() &&
                    (stored->second->get_name() == expectedClassName || stored->second->is_subtype_of(expectedClassName))) {
                    return 1;
                }
            }
        }
        return -1;
    }
    if (argClassName) {
        return *argClassName == expectedClassName ? 0 : -1;
    }
    return -1;                                   // no class identity - not a valid object
}

// What a host parameter costs an argument of a kind no class decides; -1: it takes none
static int kind_match_cost(script_value_type kind, const param_type_info& param, const conversions::conversion_registry* convReg) {
    // A wildcard (script_value) parameter accepts any argument at a small fixed cost: low enough to stay viable, high enough that a
    // concrete-typed overload still wins.
    if (param.base_type == script_value_type::jai_null_type) { return 5; }
    if (is_math_type(param.base_type)) {   // an adapted host parameter takes its kind exactly and the other precision by the typed-slot table
        return kind == param.base_type ? 0 : detail::math::converts(kind, param.base_type) ? 1 : -1;
    }
    const int cost = convReg ? convReg->get_builtin_conversion_cost(kind, param.base_type) : (kind == param.base_type ? 0 : 1000);
    return cost >= 1000 ? -1 : cost;
}

static int compute_param_match_cost(
        const script_value* args,
        const std::vector<param_type_info>& paramTypes,
        const conversions::conversion_registry* convReg,
        const std::unordered_map<std::type_index, std::shared_ptr<class_definition>>* classes_by_type,
        const class_name_map* classes_by_name) {
    int totalCost = 0;
    for (size_t i = 0; i < paramTypes.size(); ++i) {
        const auto& paramInfo = paramTypes[i];
        // Lvalue call args (arr[i], obj.field) arrive as references: match their targets
        const script_value& arg = args[i].deref();
        script_value_type argType = arg.type();

        const bool handleParam = paramInfo.base_type == script_value_type::jai_shared_ptr_type ||
                                 paramInfo.base_type == script_value_type::jai_weak_ptr_type;
        // null converts to an empty handle, as nullptr does in C++ (a typed handle variable may hold null too)
        if (handleParam && arg.is_null()) {
            totalCost += 1;
            continue;
        }

        if ((paramInfo.base_type == script_value_type::jai_object_type || handleParam) &&
            (argType == script_value_type::jai_object_type ||
             argType == script_value_type::jai_shared_ptr_type)) {
            const int cost = object_param_cost(arg, argType, paramInfo, classes_by_type, classes_by_name);
            if (cost < 0) {
                return -1;
            }
            // shared_ptr<T> -> weak_ptr<T> is a conversion
            totalCost += cost + (paramInfo.base_type == script_value_type::jai_weak_ptr_type ? 1 : 0);
        } else if (paramInfo.base_type == script_value_type::jai_weak_ptr_type && argType == script_value_type::jai_weak_ptr_type) {
            auto locked = arg.get_weak_ptr().lock();
            if (!locked) {
                totalCost += 1;                  // an expired weak_ptr is an empty one
                continue;
            }
            script_value target(std::monostate{}, locked->owner());
            target.set_object_holder(locked);
            const int cost = object_param_cost(target, script_value_type::jai_shared_ptr_type, paramInfo, classes_by_type, classes_by_name);
            if (cost < 0) {
                return -1;
            }
            totalCost += cost;
        } else {
            const int cost = kind_match_cost(argType, paramInfo, convReg);
            if (cost < 0) { return -1; }
            totalCost += cost;
        }
    }
    return totalCost;
}

namespace detail {
    // One static local's storage: every declaration a unit's run placed there shares it. A declaration placed after the one
    // that last set the value is a redefinition (its unit ran again, changed or not), and its first reach applies it as a re-run
    // program-scope declaration does (redeclaration_keeps_value): an initializer runs again, a declaration without one keeps
    // the value
    struct static_local_storage {
        script_value cell{std::monostate{}, nullptr};   // the cell every binding of the static shares: null until its first initialization
        uint64_t generation = 0;   // how many times a run placed a declaration here
        uint64_t applied = 0;      // the generation of the declaration that last set the value
    };
    struct static_local_site {
        std::shared_ptr<static_local_storage> storage;
        uint64_t generation = 0;
    };
}

struct engine::implementation {
    // Engine-thread state. A C++ callback may change grants before returning to
    // script; parallel regions keep them immutable until their workers join.
    permission_set permissions_ = detail::permission_set_of(permissions::filesystem, permissions::untrusted_template, permissions::source_receivers);
    std::vector<std::string> untrusted_template_dirs_{"template"};   // engine::untrusted_template_dirs, relative ones from the calling script's directory
    // Before every member that owns values, so destroyed after them: what they release at teardown comes back to live pools
    detail::block_pool_set block_pools_;
    std::thread::id pool_home_thread_ = std::this_thread::get_id();   // engine::enter_on_this_thread
    // Outlives every value-owning member below: their releases at teardown can still run on it
    detail::release_machine release_;

    // Unified conversion registry (replaces both type_conversions and custom_conversions)
    std::shared_ptr<conversions::conversion_registry> conversions;


    std::vector<engine::host_direct_row> host_direct_rows_;
    std::vector<engine::format_literal_row> format_literal_rows_;
    const uint64_t host_direct_generation_ = 0;

    // Current parameter storage for function calls (replaces thread_local)
    detail::parameter_storage* current_parameter_storage = nullptr;

    // Script execution budget in seconds (0 = unlimited); mirrored into the backend
    double execution_budget_seconds_ = 5.0;

    // Per-engine execution-limit state (terminal latch, memory accounting): the active
    // backend caches a pointer, so reentrant executes share one instance
    detail::execution_limits limits_;

    // Parallel machinery (parallel_transform v0): null until first touched, so an engine
    // that never runs a region carries only this pointer
    std::unique_ptr<detail::parallel_engine_state> parallel_;
#ifndef NDEBUG
    std::atomic<std::thread::id> debug_execution_thread_{};   // engine::debug_enter_execution
#endif
    // Resolved when set, so a region reads its context count without a branch
    size_t parallel_thread_count_ = automatic_parallel_thread_count();

    // Custom output stream for print() - nullptr means use std::cout
    std::shared_ptr<std::ostream> output_stream;

    // Sink for script errors surfacing at the C++ boundary - nullptr means std::cerr
    std::function<void(const std::string&)> script_error_handler;

    // Hybrid reverse lookup (complete C++ object pointer -> owning script instance),
    // weak entries swept lazily when the watermark is crossed
    // Script layers of objects whose type carries no script_extensible slot, keyed by the
    // pointer stored in _cpp_object.
    std::unordered_map<const void*, weaker_ptr<class_instance>> script_layers_;
    std::unordered_map<std::string, parallel_mark> refused_functions_;   // the names a parallel body may not call, and why (settle_function_mark)
    std::unordered_set<std::string> serial_namespaces_;
    std::unordered_set<std::string> library_classes_;
    std::unordered_set<std::string> nodiscard_callables_;
    std::unordered_map<std::string, uint8_t> type_result_callables_;
    std::unordered_set<std::string> host_function_names_;
    std::unordered_set<std::string> host_global_names_;
    size_t script_layer_sweep_watermark_ = 64;
    // Layers of slotless objects extended through this engine: nothing else can own them,
    // so the engine does until script_layer_detach (the layer keeps its object alive).
    std::unordered_map<const void*, strong_ptr<class_instance>> owned_script_layers_;

    // Sink for advisory warnings (builtin-method shadowing) - nullptr means std::cerr
    std::function<void(const std::string&)> script_warning_handler;

    // Serialization registry for class metadata (non-static to ensure test isolation)
    serialization::serialization_registry serialization_registry;
    
    // Class registry for both C++ and script classes (replaces global singleton)
    class_registry class_registry_;
    

    // Structure to hold overloaded functions with type information
    struct OverloadSet {
        // Marker for variadic functions that accept any number of arguments
        static constexpr size_t VARIADIC_ARITY = SIZE_MAX;

        struct Overload {
            size_t argCount;
            script_value function;
            std::vector<param_type_info> paramTypes; // Extended type signature for type-based matching
            std::function<bool(const std::vector<script_value>&)> typeMatcher; // Custom type matcher
            engine::host_direct_entry direct;
            const void* direct_target = nullptr;   // the binding inside function that direct.invoke runs
            parallel_mark mark = parallel_mark::parallel;

            Overload(size_t count, const script_value& func, const std::vector<param_type_info>& types = {})
                : argCount(count), function(func), paramTypes(types) {}

            bool is_variadic() const { return argCount == VARIADIC_ARITY; }
        };
        
        std::vector<Overload> overloads;
        uint64_t generation = 0;   // moves on every change to overloads (a vm call site's direct lane compares it)

        // Reference to the conversion registry and class lookups
        std::shared_ptr<const conversions::conversion_registry> conversions;
        std::unordered_map<std::type_index, std::shared_ptr<class_definition>>* classes_by_type = nullptr;
        class_name_map* classes_by_name = nullptr;

        OverloadSet() : conversions() {}

        void set_conversion_registry(std::shared_ptr<const conversions::conversion_registry> registry) {
            conversions = registry;
        }

        void set_class_lookup(std::unordered_map<std::type_index, std::shared_ptr<class_definition>>* lookup,
                              class_name_map* name_lookup) {
            classes_by_type = lookup;
            classes_by_name = name_lookup;
        }

        // Convert legacy script_value_type vector to param_type_info vector
        void add_overload(size_t argCount, const script_value& func, const std::vector<script_value_type>& types = {}) {
            std::vector<param_type_info> paramTypes;
            paramTypes.reserve(types.size());
            for (auto t : types) {
                paramTypes.emplace_back(t);
            }
            add_overload_with_types(argCount, func, paramTypes);
        }

        void add_overload_with_types(size_t argCount, const script_value& func, const std::vector<param_type_info>& paramTypes,
                                     engine::host_direct_entry direct = {}, parallel_mark mark = parallel_mark::parallel) {
            ++generation;
            resolved_[0] = resolved_[1] = resolved_shape{};
            auto set_direct = [&](Overload& o) {
                o.mark = mark;
                o.direct = direct;
                o.direct_target = direct.locate ? direct.locate(o.function.as_function()) : nullptr;
                if (!o.direct_target) { o.direct = {}; }
            };
            // If we have type info, check for exact type match first
            if (!paramTypes.empty()) {
                auto it = std::find_if(overloads.begin(), overloads.end(),
                    [&](const Overload& o) {
                        return o.argCount == argCount && o.paramTypes == paramTypes;
                    });
                if (it != overloads.end()) {
                    it->function = func;
                    set_direct(*it);
                    return;
                }
            } else {
                // No type info - remove any existing overload with same arg count and no type info
                auto it = std::find_if(overloads.begin(), overloads.end(),
                    [argCount](const Overload& o) {
                        return o.argCount == argCount && o.paramTypes.empty();
                    });
                if (it != overloads.end()) {
                    it->function = func;
                    set_direct(*it);
                    return;
                }
            }
            
            overloads.emplace_back(argCount, func, paramTypes);
            set_direct(overloads.back());
        }

        // A call may reach any overload: one a parallel body may not call refuses the name
        parallel_mark mark() const {
            parallel_mark result = parallel_mark::parallel;
            for (const Overload& o : overloads) {
                if (o.mark == parallel_mark::serial || result == parallel_mark::parallel) { result = o.mark; }
                if (result == parallel_mark::serial) { break; }
            }
            return result;
        }
        
        // The overload an argument shape (the count and each argument's type, no object among them: an object's cost
        // follows its class) selects is fixed while the set is: the newest two shapes are remembered, an added overload
        // forgets them. Only the engine thread caches (may_cache); a parallel worker resolves in full.
        struct resolved_shape { uint64_t shape = 0; uint32_t index = 0; };
        mutable resolved_shape resolved_[2];

        static uint64_t argument_shape(const std::vector<script_value>& args) {
            if (args.size() > 7) { return 0; }
            uint64_t shape = args.size() + 1;
            for (size_t i = 0; i < args.size(); ++i) {
                const script_value_type t = args[i].deref().type();
                if (t == script_value_type::jai_object_type || t == script_value_type::jai_shared_ptr_type) { return 0; }
                shape |= static_cast<uint64_t>(static_cast<uint8_t>(t)) << (8 + 8 * i);
            }
            return shape;
        }

        // C++-style resolution in one pass: the viable overload of lowest cost, the first of equal costs (a variadic one
        // costs 2000, an untyped one 1000, a typed one the shared scorer's sum)
        script_value findBestMatch(const std::vector<script_value>& args, bool may_cache = false) const {
            const size_t argCount = args.size();
            const uint64_t shape = may_cache && overloads.size() > 1 ? argument_shape(args) : 0;
            if (shape) {
                for (const resolved_shape& r : resolved_) {
                    if (r.shape == shape) { return overloads[r.index].function; }
                }
            }
            const Overload* best = nullptr;
            int best_cost = 0;
            for (const auto& overload : overloads) {
                int cost;
                if (overload.is_variadic()) {
                    cost = 2000;
                } else if (overload.argCount != argCount) {
                    continue;
                } else if (overload.paramTypes.empty()) {
                    cost = 1000;
                } else {
                    cost = compute_param_match_cost(args.data(), overload.paramTypes, conversions.get(), classes_by_type, classes_by_name);
                    if (cost < 0) { continue; }
                }
                if (!best || cost < best_cost) {
                    best = &overload;
                    best_cost = cost;
                }
            }
            if (!best) {
                return script_value::make_null(static_cast<engine*>(nullptr));   // the dispatcher names the miss (detail::overload_miss)
            }
            if (shape) {
                resolved_[1] = resolved_[0];
                resolved_[0] = {shape, static_cast<uint32_t>(best - overloads.data())};
            }
            return best->function;
        }

        // engine_operator_table's picker: the overload taking a binary operator's operands, null when none does
        static script_value operator_overload(const void* set, const script_value& left, const script_value& right) {
            return static_cast<const OverloadSet*>(set)->findBestMatch({left, right});
        }
    };
    
    // Track which globals should NOT be serialized (most are serializable by default)
    // Uses string_view pointing into symbolizer storage for efficiency
    std::unordered_set<std::string_view, sv_hash, sv_equal> nonSerializableGlobals;
    
    // Overloaded functions (support multiple functions with same name)
    std::unordered_map<std::string, OverloadSet> overloadedFunctions;
    
    // Registered classes
    class_name_map classes;

    // Type ID to class definition mapping for fast lookups (type_id is interned string)
    std::unordered_map<uint64_t, std::shared_ptr<class_definition>> classesByTypeId;

    // Type index to class definition mapping for efficient lookups
    std::unordered_map<std::type_index, std::shared_ptr<class_definition>> classesByType;

    // Derived classes whose base_class<Base>() ran before Base registered (registrar
    // iteration order is type_index order, not dependency order) — linked when the
    // base's definition arrives in register_class_by_type.
    std::unordered_map<std::type_index, std::vector<std::shared_ptr<class_definition>>> pendingBaseLinks;
    
    // Function arity info for proper overloading
    std::unordered_map<std::string, size_t> functionArities;
    
    // Shared string symbolizer for consistent variable name mapping
    string_symbolizer string_symbolizer_;

    // Cached symbol IDs for common type names (initialized in constructor)
    uint64_t class_definition_type_id_;

    // Cached symbol IDs for operator overloading (initialized in initialize_engine_reference)
    uint64_t op_plus_id_ = 0;
    uint64_t op_minus_id_ = 0;
    uint64_t op_star_id_ = 0;
    uint64_t op_slash_id_ = 0;
    uint64_t op_percent_id_ = 0;
    uint64_t op_less_id_ = 0;
    uint64_t op_less_equal_id_ = 0;
    uint64_t op_greater_id_ = 0;
    uint64_t op_greater_equal_id_ = 0;
    uint64_t op_equal_equal_id_ = 0;
    uint64_t op_bang_equal_id_ = 0;
    uint64_t op_spaceship_id_ = 0;
    uint64_t op_ampersand_id_ = 0;
    uint64_t op_pipe_id_ = 0;
    uint64_t op_caret_id_ = 0;
    uint64_t op_left_shift_id_ = 0;
    uint64_t op_right_shift_id_ = 0;
    uint64_t post_load_id_ = 0;
    std::vector<std::pair<uint64_t, uint64_t>> reflected_operator_ids_;   // a binary operator's id -> its reflected binding's name id
    std::vector<std::pair<uint64_t, uint64_t>> compound_operator_ids_;    // + -> +=, and so on for the compound forms
    map_key_ids map_key_ids_;

    // Type name registry for custom classes (maps typeid name to user-friendly name)

    // Composite key for type interning - avoids string construction on lookup
    struct type_key {
        script_value_type base_type;
		bool dynamic_slot = false;
		type_key(script_value_type a_base, uint64_t a_first = 0, uint64_t a_second = 0, bool a_dynamic = false) :
			base_type(a_base), dynamic_slot(a_dynamic), param1_id(a_first), param2_id(a_second) {}
        uint64_t param1_id = 0;  // For array<T>, map<K,_>, weak_ptr<T>, reference<T>, etc.
        uint64_t param2_id = 0;  // For map<_,V>

        bool operator==(const type_key& other) const {
            return base_type == other.base_type && dynamic_slot == other.dynamic_slot &&
                   param1_id == other.param1_id &&
                   param2_id == other.param2_id;
        }
    };

    struct type_key_hash {
        size_t operator()(const type_key& k) const {
            size_t h = std::hash<int>{}(static_cast<int>(k.base_type));
            h ^= k.param1_id + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= k.param2_id + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= static_cast<size_t>(k.dynamic_slot) << 1;
            return h;
        }
    };

    // Every type_info the engine interns, packed in 512-aligned slabs (a value's tag word holds the pointer above its low
    // 9 bits): one aligned block per 64 types instead of an over-aligned map node each; never moved, freed with the engine
    struct type_info_arena {
        static constexpr size_t k_per_slab = 64;
        struct alignas(type_info) slab { unsigned char bytes[k_per_slab * sizeof(type_info)]; };
        std::vector<std::unique_ptr<slab>> slabs;
        size_t used = k_per_slab;
        type_info* make(const type_info& info) {
            if (used == k_per_slab) { slabs.push_back(std::make_unique<slab>()); used = 0; }
            return new (slabs.back()->bytes + sizeof(type_info) * used++) type_info(info);
        }
        ~type_info_arena() {
            for (size_t s = 0; s < slabs.size(); ++s) {
                const size_t n = s + 1 == slabs.size() ? used : k_per_slab;
                for (size_t i = 0; i < n; ++i) { reinterpret_cast<type_info*>(slabs[s]->bytes + sizeof(type_info) * i)->~type_info(); }
            }
        }
    };
    type_info_arena type_arena_;
    std::unordered_map<type_key, type_info*, type_key_hash> type_infos_;
    std::mutex held_lock;   // the held values' registry (held_value): touched only when a host constructs, copies, moves or drops one
    held_value* held_head[2] = {nullptr, nullptr};   // the plain holds, then the callbacks' (held_value::callback_), each the last made first
    // Engine teardown: the instances destroy_surviving_instances found alive, pinned until their members are released
    std::vector<strong_ptr<class_instance>> teardown_survivors_;
    coroutine_handle* coroutine_head = nullptr;   // live coroutines, the last made first (engine::register_coroutine)

    // Secondary index for O(1) lookup by type ID (stores pointers into type_infos_)
    std::unordered_map<uint64_t, type_info*> type_id_index_;
    // The types a parallel region's workers intern that its barrier did not warm, each with whether it is a twin spelling: the shared tables
    // stay frozen for the lanes' lock-free reads, and these join them when the region closes (close_region_types). A row is written under
    // the lock before the count that publishes it, so a lane finds a published type without the lock; past the rows' capacity (reserved
    // once, so a published row never moves) the rest wait in region_overflow_
    struct region_type_row { type_key key; type_info* type; bool twin; };
    static constexpr size_t k_region_type_rows = 64;
    mutable std::mutex region_types_lock_;
    std::vector<region_type_row> region_rows_;
    std::atomic<size_t> region_row_count_{0};
    std::vector<region_type_row> region_overflow_;

    // Commonly used type_info pointers for fast access
    type_info* type_info_int_ = nullptr;
    type_info* type_info_float_ = nullptr;
    type_info* type_info_string_ = nullptr;
    type_info* type_info_utf8_string_ = nullptr;
    type_info* type_info_bool_ = nullptr;
    type_info* type_info_char_ = nullptr;
    type_info* type_info_uint8_ = nullptr;
    type_info* type_info_int8_ = nullptr;
    type_info* type_info_void_ = nullptr;
    type_info* type_info_invalid_ = nullptr;
    type_info* type_info_any_ = nullptr;
    type_info* type_info_error_[k_error_kind_count] = {};   // the dynamic type a caught run-time error carries, one per kind
    type_info* type_info_reference_null_ = nullptr;   // interned "null&" twin (get_type_info_reference fast path)
    type_info* type_info_untyped_function_ = nullptr;

    
    // Template type registry for parsing (stores base template names like "Point", "MyMap")
    std::unordered_set<std::string> registeredTemplateTypes;
    
    // Global environment shared with interpreter
    std::shared_ptr<environment> global_environment_;
    
    execution_backend_ptr backend;   // constructed lazily via engine::backend()
    backend_type current_backend_type = backend_type::vm;
    bool has_executed_ = false; // Once true, set_backend is forbidden (defined callables capture the backend)

    struct unresolved_binding_type {
        std::string class_name;
        std::string member;
        std::type_index type;
    };
    std::vector<unresolved_binding_type> unresolved_binding_types_;
    std::vector<std::string> binding_commit_failures_;
    detail::pending_binder* first_pending_binder_ = nullptr;
    detail::pending_binder* last_pending_binder_ = nullptr;
    bool bindings_unsettled_ = false;   // a live binder, an unresolved type or a recorded commit failure
    size_t binding_settle_count_ = 0;
    void binding_gate(engine& self) {
        if (bindings_unsettled_) [[unlikely]] { self.settle_bindings(); }
    }
    bool tearing_down = false;  // engine dtor: backend() must not reconstruct for late thunks
    bool process_ends_ = false;   // engine_access::process_ends
    std::unique_ptr<script_array> spare_elements_;   // engine_access::spare_elements
    // Sticky: ANY binary-operator / "[]" symbol registered as a global function. While set,
    // transient subscript reads keep minting references (detail/transient_read.hpp gate).
    bool custom_binary_ops_flag_ = false;

    // Flat operator dispatch table (detail/operator_table.hpp - THE operator enumeration):
    // one mask test + array read replaces every env/string probe on operator paths in both
    // backends. Holds the current global dispatcher per operator; overload/arity/type
    // matching stays inside that value.
    detail::engine_operator_table operator_table_;

    void latch_custom_binary_ops() {
        if (!custom_binary_ops_flag_) {
            custom_binary_ops_flag_ = true;
            if (backend) {
                backend->set_has_custom_binary_ops(true);
            }
        }
    }

    // Sync the table with the global environment after a registration. Class operator
    // METHODS deliberately do not participate: an engine-wide latch would kill the
    // transient-read elision for any host binding operator types (dynamic_binder
    // overloading), and elided operands match the interpreter's historical
    // read-at-evaluation order (see transient_read.hpp).
    void refresh_operator_entry(std::string_view name) {
        detail::op_slot slot = detail::op_slot_for_name(name);
        if (slot == detail::op_slot::none) {
            return;
        }
        auto val = global_environment_->get(string_symbolizer_.intern(name));
        if (val && val.value().is_function()) {
            // a typed registration dispatches over its set, whose pick the table asks; a lone untyped function takes any operands
            const auto set = overloadedFunctions.find(std::string(name));
            const bool dispatches = set != overloadedFunctions.end() && val.value().as_function().target<engine::overload_dispatch>();
            operator_table_.set(slot, std::move(val.value()), dispatches ? &OverloadSet::operator_overload : nullptr, dispatches ? &set->second : nullptr);
            latch_custom_binary_ops();
        } else {
            // Operator name rebound to a non-function: dispatch falls back to builtins
            // (matches the old contains+is_function probe); the transient gate stays
            // conservatively latched
            operator_table_.clear(slot);
        }
    }

    // Step-debugger controller, lazily created on first engine::debugger() call.
    std::unique_ptr<debug::controller> debugger_;
    instance_variables* evaluation_scope_ = nullptr;   // debug_evaluate's names: each one's value after the run is written back
    // Optional debug transport (e.g. a DAP socket server). Stopped before teardown.
    std::shared_ptr<debug::transport> debug_transport_;

    // Script namespace registry (engine-owned so namespaces survive across backends)
    std::unordered_map<uint64_t, std::shared_ptr<script_namespace_data>> script_namespaces_;
    std::unordered_set<uint64_t> enum_names_;
    std::vector<std::pair<std::type_index, type_info*>> host_enum_types_;   // the C++ enums bind_registrar declared, few: a scan finds one
    std::unordered_set<uint64_t> host_enum_names_;

    // Include/Import support
    std::vector<std::string> include_paths;
    std::vector<std::filesystem::path> confined_roots_;   // engine::confine_paths, canonical
    bool outside_confined_roots(const std::filesystem::path& path) const {
        if (confined_roots_.empty()) { return false; }
        for (const auto& root : confined_roots_) {
            auto p = path.begin();
            bool within = true;
            for (auto r = root.begin(); within && r != root.end(); ++r, ++p) { within = p != path.end() && *p == *r; }
            if (within) { return false; }
        }
        return true;
    }
    engine::import_behavior import_behavior = engine::import_behavior::file_timestamp; // Default
    
    using closure_stamp = detail::source_stamp;   // a file under the stamp the loader gave its text (load_source)
    struct script_cache_entry;
    // a loaded unit as a check judged it: the unit and the entry it had run from
    using judged_unit = std::pair<uint32_t, std::weak_ptr<script_cache_entry>>;
    struct import_record {
        std::string resolved_path;
        // (mtime, size) stamp via stat_mtime_size, matching the script cache: 100 ns
        // FILETIME on Windows on every compiler - libstdc++'s last_write_time answers
        // whole SECONDS there, which missed same-second edits (save + import inside
        // one second never re-imported under GCC builds)
        uint64_t mtime = 0;
        uint64_t size = 0;
        uint64_t checked_pass = 0;   // the check pass that last looked at the stamp
        // a check failure at this stamp: the module (and a group naming it) waits until the file changes again
        bool failed = false;
        uint64_t failed_mtime = 0;
        uint64_t failed_size = 0;
        std::vector<closure_stamp> failed_closure;   // other files the failure involved (a dependent it broke, a file its parse read): a change to one lets it try again
        std::vector<judged_unit> failed_units;       // the loaded units the failure broke, as it judged them: one that is loaded again lets it try again
        bool missing = false;   // its file was gone at a check (raised once): it waits until a check finds the file again
        uint64_t runs = 0;      // runs started: a nested module queued to re-run is skipped when something ran it meanwhile
        // the rest of the module's closure: every file its last run included (top level, nested, spliced into a function
        // body), each under the stamp its text was loaded with; a pass queries each like the module itself
        std::vector<closure_stamp> closure;
        // the modules its last run imported: a pass that checks this module checks them too, and a changed one re-runs alone
        std::vector<std::string> children;
    };
    std::unordered_map<std::string, import_record> import_cache;
    uint64_t import_runs_ = 0;   // module runs started, a reload's included: a snapshot's baseline takes the records it saw back
    // the engine-wide import check pass (engine::import_recheck_interval): the window in steady ticks, the generation every
    // setting that changes what an import would do moves (a site that loaded under another generation resolves again), the
    // pass counter, the reach counter that decides when the coarse clock is refreshed, the filesystem query counter
    int64_t import_recheck_ticks_ = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(200)).count();
    double import_recheck_seconds_ = 0.2;
    uint64_t import_generation_ = 1;
    uint64_t import_pass_id_ = 0;
    uint64_t import_stats_ = 0;
    uint64_t source_reads_ = 0;
    uint64_t check_walks_ = 0;
    std::string cwd_;   // the working directory resolution keys use, refreshed when a check pass opens
    // caught values (engine::make_caught_error), keyed by the catch variable's node: a string's entry goes when nothing but
    // this table holds the string; an instance's, an array's or a map's (text null) goes when its handlers are done
    struct caught_error {
        script_value text;
        std::string message;     // a thrown instance's, array's or map's display text
        size_t handlers = 1;     // the handlers that hold a node-keyed value
        bool runtime = false;    // a run-time error, of `kind`
        error_kind kind = error_kind::other;
        bool has_site = false;   // a throw's own place; else the innermost frame's statement, read from the trace
        std::string site_file;
        size_t site_line = 0;
        size_t site_column = 0;
        std::vector<stack_frame> trace;   // spelled when e.stack / e.file is read
        script_value value;
    };
    std::unordered_map<const void*, caught_error> caught_errors_;
    struct program_scope_birth {
        environment* scope = nullptr;   // a variable's cell: its scope and slot; null for a class static
        size_t slot = 0;
        class_definition* cls = nullptr;
        uint64_t static_id = 0;
        // a static local's storage (static_locals_ holds it until teardown) rides in slot, with no scope and no class
        static program_scope_birth of_local(detail::static_local_storage& storage) { return {nullptr, reinterpret_cast<size_t>(&storage), nullptr, 0}; }
        detail::static_local_storage* local() const { return !scope && !cls ? reinterpret_cast<detail::static_local_storage*>(slot) : nullptr; }
    };
    std::vector<program_scope_birth> program_scope_births_;
    std::unordered_map<std::string, std::shared_ptr<detail::static_local_storage>> static_locals_;   // by place in the program
    std::vector<detail::static_local_site> static_local_sites_;   // by variable_decl::static_site: one per declaration a run placed, [0] unused
    uint64_t unplaced_static_locals_ = 0;
    uint64_t static_local_epoch_ = 0;
    bool static_locals_used_ = false;   // a parse saw a static local: a unit's run places its own
    std::vector<std::pair<const variable_decl*, script_value>> loaded_static_locals_;   // the cells a load in progress made for statics
    size_t caught_errors_sweep_at_ = 32;   // twice the live count after a sweep: a catch per level of a deep recursion sweeps O(1) amortized
    struct resolution_entry {
        std::vector<std::string> misses;   // the earlier rungs' candidates, which held no file
        std::string candidate;             // the rung that answered
        std::string resolved;              // its canonical spelling
    };
    std::unordered_map<std::string, resolution_entry> resolution_memo_;
    std::optional<std::array<std::unordered_set<uint64_t>, 4>> builtin_method_ids_;
    std::unordered_set<std::string> importing_;   // resolved paths mid-execution: a cyclic import's back edge is a no-op
    std::vector<std::string> running_roots_;      // the root files the host is running (execute_file, execute_file_source): an import of one is a back edge too
    bool import_in_progress(const std::string& path) const {
        return importing_.count(path) || std::find(running_roots_.begin(), running_roots_.end(), path) != running_roots_.end();
    }
    // a suspended run keeps its root marked, and runs finish in any order: the scope removes its own entry
    struct running_root_scope {
        std::vector<std::string>& roots;
        std::string path;
        running_root_scope(std::vector<std::string>& a_roots, std::string a_path) : roots(a_roots), path(std::move(a_path)) { roots.push_back(path); }
        ~running_root_scope() {
            if (auto it = std::find(roots.rbegin(), roots.rend(), path); it != roots.rend()) { roots.erase(std::next(it).base()); }
        }
        running_root_scope(const running_root_scope&) = delete;
        running_root_scope& operator=(const running_root_scope&) = delete;
    };
    std::unordered_map<std::string, std::string> import_vanished_;   // resolution key -> the module whose file the ladder lost
    struct import_frame {
        std::vector<closure_stamp> files;    // the files its run included
        std::vector<std::string> children;   // the modules its run imported
    };
    std::vector<import_frame> import_frames_;   // per running import, innermost last

    // a file the running import loaded, under the stamp of the text it loaded (unstamped: a file the stamp source cannot
    // stamp, or one that never read whole): a second load under another stamp leaves a zero stamp, which the next pass sees moved
    void note_closure_file(const std::string& path, bool stamped, uint64_t mtime, uint64_t size) {
        if (import_frames_.empty()) { return; }
        if (!stamped) { mtime = 0; size = 0; }
        auto& closure = import_frames_.back().files;
        for (auto& s : closure) {
            if (s.path != path) { continue; }
            if (s.mtime != mtime || s.size != size) { s.mtime = 0; s.size = 0; }
            return;
        }
        closure.push_back({path, mtime, size});
    }
    void note_import_child(const std::string& resolved) {
        if (import_frames_.empty()) { return; }
        auto& children = import_frames_.back().children;
        if (std::find(children.begin(), children.end(), resolved) == children.end()) { children.push_back(resolved); }
    }
    import_frame end_import_frame() {
        import_frame frame = std::move(import_frames_.back());
        import_frames_.pop_back();
        return frame;
    }
    // a run that failed keeps the closure it had and adds what it read, so fixing any file it touched re-runs it
    void merge_import_frame(const std::string& resolved, const import_frame& read) {
        auto rec = import_cache.find(resolved);
        if (rec == import_cache.end()) { return; }
        for (const auto& s : read.files) {
            bool known = false;
            for (auto& k : rec->second.closure) { if (k.path == s.path) { k = s; known = true; break; } }
            if (!known) { rec->second.closure.push_back(s); }
        }
        auto& children = rec->second.children;
        for (const auto& c : read.children) {
            if (std::find(children.begin(), children.end(), c) == children.end()) { children.push_back(c); }
        }
    }
    bool closure_moved(const import_record& record) { return stamps_moved(record.closure); }
    // The host running a file an import loaded runs that module's unit (docs/site/embedding/07-hot-reload.html): a run that succeeds is
    // the module's as an import's re-run would be (the record takes its stamp, closure and children), so the next import finds it
    // current; a rejected or failed run leaves the record, and the import meets that text on its own route. Text the host supplied
    // (execute_file_source) leaves the file's stamp
    template <class Run>
    script_value run_as_module(const std::string& path, const detail::text_stamp* stamp, Run&& run) {
        if (!import_cache.count(path) || importing_.count(path)) { return run(); }
        import_frames_.emplace_back();
        std::optional<script_value> result;
        try {
            result.emplace(run());
        } catch (...) {
            end_import_frame();
            throw;
        }
        import_frame frame = end_import_frame();
        if (auto rec = import_cache.find(path); rec != import_cache.end()) {
            if (stamp && stamp->stamped) {
                rec->second.mtime = stamp->mtime;
                rec->second.size = stamp->size;
            }
            rec->second.checked_pass = import_pass_id_;
            rec->second.missing = false;
            rec->second.failed = false;
            ++rec->second.runs;
            ++import_runs_;
            rec->second.closure = std::move(frame.files);
            rec->second.children = std::move(frame.children);
        }
        return std::move(*result);
    }
    bool held_failure(const import_record& record, uint64_t mtime, uint64_t size) {
        return record.failed && mtime == record.failed_mtime && size == record.failed_size && !stamps_moved(record.failed_closure) &&
               units_stand(record.failed_units);
    }
    bool stamps_moved(const std::vector<closure_stamp>& stamps) {
        for (const auto& s : stamps) {
            ++import_stats_;
            uint64_t mtime = 0, size = 0;
            if (!stat_mtime_size(s.path, mtime, size) || mtime != s.mtime || size != s.size) { return true; }
        }
        return false;
    }

    // Source-string execution cache: re-executing identical source skips lex/parse
    // (both backends) and bytecode compilation (the vm fills the compiled slot), with
    // the same semantics as re-executing a jaibite. Bounded LRU; parse-affecting
    // registrations (template types, classes) bump the epoch and invalidate.
    struct script_cache_entry {
        std::vector<declaration_ptr> declarations;
        std::string source_path;   // the spelling the unit was parsed under ("<script>" for raw content)
        std::string included_as;   // the text of a file an include runs in a block: the path that include spells
        std::shared_ptr<void> compiled;
        std::unordered_map<uint32_t, std::shared_ptr<void>> textual_compiled;   // an include's program per including unit: a chunk belongs to one unit
        uint64_t epoch = 0;
        uint64_t last_used = 0;
        uint32_t unit = 0;   // shadowing unit (the path for a file, the content for a literal); 0 until first run
        uint64_t names_text = 0;   // its number in declared_names_
        bool loaded_noted = false;   // run_unit looked at it for loaded_units_ (which holds the entry each unit last ran)
        bool keeps_statics = false;   // its code declares a static local, whose place its number names
        bool from_bite = false;   // the unit a jaibite's runs are: no text to key it by, so a callable it made keys as the host's do
        bool constants_gathered = false;   // its const texts and constant arguments are in the engine's tables (gather_constant_texts)
        // Static-check result, cached beside the parse (amortized once per unique
        // source); re-run when the registration surface epoch or the program's union moves.
        bool checked = false;
        uint64_t checked_epoch = 0;
        uint64_t checked_union = 0;
        check_report check_result;
        // its check with a host's instance variables defined, by their names, while the program stands as it stood
        struct named_check {
            std::vector<std::string> names;
            uint64_t surface = 0;
            uint64_t union_epoch = 0;
            check_report report;
        };
        std::vector<named_check> named_checks;
        uint64_t proof_epoch = UINT64_MAX;   // surface epoch the nodes' proofs were stamped at; UINT64_MAX = unproven
        bool autos_typed = false;            // the first proof pass types the auto slots
        bool proofs_deferred = false;        // the proof pass met a class the engine had not defined yet: re-stamp after an import defines one
        bool proofs_moved = false;           // a reload replaced declarations of the program its proofs read: re-stamp after the import
        std::vector<std::string> deferred_classes;   // those classes' names
        // Program closure (checked_report): gathered once per surface epoch, and again
        // whenever a unit's (mtime, size) stamp moves or the program is failing.
        uint64_t closure_epoch = UINT64_MAX;
        bool closure_root = false;   // has literal top-level import/include paths
        bool closure_filesystem = true;   // permission under which dependencies were gathered
        std::vector<closure_stamp> closure_stamps;
        std::vector<closure_stamp> spliced_stamps;   // files spliced into blocks and function bodies at parse time: a change re-parses this entry, and its jaibite cache records each by identity
        std::vector<detail::generic_definition_ptr> generics;   // the generics its text declares (note_text_stamp)
        bool generics_gathered = false;
        detail::text_stamp loaded_under;   // the stamp its text was last loaded with (note_text_stamp): a parse of that text again keeps it
        // the unit's reload hook (hot_reload_migrate at its top level): kept off the program - never defined, never callable - and
        // run after a re-run of the unit; check_declarations = the program and the hook, what the checker and the proof pass walk
        std::shared_ptr<function_decl> reload_hook;
        std::vector<declaration_ptr> check_declarations;
        std::optional<std::vector<std::string>> nested_imports;   // the imports its text holds below the top level (literal_unit_paths)
        // the jaibite cache file this entry last wrote or loaded, by its path and (mtime, size) stamp: while it stays in place
        // it holds this source, so a hit queries one stat; the source's identity is computed once, when a cache first needs it
        std::filesystem::path cache_file;
        uint64_t cache_mtime = 0, cache_size = 0;
        bool cache_stamped = false;
        std::filesystem::path cache_write_failed;   // the cache file this source text could not write: never retried on every hit
        bool foreign_cache_replaced = false;   // a run of this text has written its cache (or chosen not to): another registration's is adopted after
        bool identity_known = false;
        detail::jaibite_source_identity identity;
        // what the parse and a clean check rest on beyond the text: the parse holds while the namespace classes it asked about
        // answer alike (namespace_classes: the engine's count when they last did), a checked-clean stamp while the names the
        // check resolved outside the unit resolve to what context.outside_key records (outside_keyed: they describe this check)
        detail::jaibite_context context;
        size_t namespace_classes = 0;
        bool outside_keyed = false;
        bool context_recorded = false;   // the first check ran: its context is the one the cache keeps
        bool stamp_loaded = false;   // the loaded cache's stamp, held against the context at the check it stands in for
        bool cache_unstamped = false;   // the loaded cache held no stamp this checker's revision trusts
        bool restamp = false;        // the stamp did not hold, or a clean check found none to trust: the cache is written again under this context
        // it made instances from generics another unit declares, or made again instances the engine held: like a spliced
        // include, no cache holds them
        bool outside_generics = false;
        // the names the check that gave check_result asked for outside the text, and where the include it was judged for stands: the
        // entry serves every place that answers them alike
        std::vector<std::string> asked;
        detail::include_place place;
        std::string closure_listing;                   // erroring units' listings, each against its own source + path
        std::vector<check_diagnostic> closure_diags;   // every unit diagnostic, its file named
        std::vector<check_diagnostic> old_shape_reads;   // check_options::old_shape_reads of the check that gave check_result
        std::string closure_parse_failures;            // units that failed to parse: the program stops there, before any check
        // The aggregate lowering's sites: the checker's diagnostics and the jaibite writer see the parsed bodies, the proof
        // pass and both backends the lowered ones (engine::aggregate_lowering)
        mutable detail::aggregate_lowering_state lowering;
    };
    uint64_t script_cache_epoch = 0;
    engine* self_ = nullptr;
    // '<' after a name. A unit parsed before the files it names are pooled is provisional; the
    // parses and the freshness checks made once they are pooled settle (reparse_if_moved)
    bool settle_parses_ = false;
    std::string less_answers_now(const std::vector<declaration_ptr>& decls, const std::vector<std::string>& queries) {
        return detail::less_than_answers(*self_, decls, queries, program_check_options(detail::check_options::proofs_t::leave));
    }
    // a site of the unit would read otherwise than its parse read it
    bool less_moved(const std::vector<declaration_ptr>& decls, detail::jaibite_context& context) {
        if (context.less_queries.empty()) { return false; }
        const bool settled = context.less_settled || settle_parses_;
        std::string now = less_answers_now(decls, context.less_queries);
        if (!detail::less_readings_equal(context.less_answers, context.less_settled, now, settled)) { return true; }
        if (settled != context.less_settled) {
            context.less_answers = std::move(now);
            context.less_settled = true;
        }
        return false;
    }
    static const char* less_named(char answer, bool past) {
        switch (answer) {
            case detail::k_less_variable: return past ? "named a variable" : "names a variable";
            case detail::k_less_declared: return past ? "named a function or a type" : "names a function or a type";
            default: return past ? "named nothing declared" : "names nothing declared";
        }
    }
    // A bite's parse read '<' after a name by what the name named; here it names something that reads otherwise, and the bite
    // carries no text to parse again
    void refuse_less_answers(detail::jaibite_context& context, const std::vector<declaration_ptr>& decls) {
        if (context.less_queries.empty()) { return; }
        const std::string now = less_answers_now(decls, context.less_queries);
        check_report report;
        for (size_t i = 0; i < context.less_queries.size() && i < now.size() && i < context.less_answers.size(); ++i) {
            if (detail::less_opens(context.less_answers[i], context.less_settled) == detail::less_opens(now[i], true)) { continue; }
            report.diagnostics.push_back({check_diagnostic::level::error, 0, 0, "the bite was parsed where '" + detail::less_query::parse(context.less_queries[i]).head + "' " +
                                          less_named(context.less_answers[i], true) + "; here it " + less_named(now[i], false) + ", so '<' after it reads otherwise: save it again from source"});
        }
        if (report.diagnostics.empty()) { return; }
        last_check_ = report;
        throw static_check_error("static check failed:\n" + report.format());
    }
    uint64_t layout_generation_ = 0;
    uint64_t region_layout_generation_ = 0;   // the generation an outermost parallel region started at
    uint64_t script_cache_clock = 0;
    static constexpr size_t script_cache_max = 64;

    // Literal fast lane (engine::execute(script_source)): consteval tagging guarantees
    // the pointer is immutable static storage, so pointer+length IS content identity —
    // a hit touches zero source bytes. Entries are shared with (and outlive eviction
    // from) the content-keyed cache; epoch staleness is re-checked on every hit.
    struct literal_key {
        const char* ptr;
        size_t len;
        bool operator==(const literal_key&) const = default;
    };
    struct literal_key_hash {
        size_t operator()(const literal_key& k) const noexcept {
            size_t h = std::hash<const void*>{}(k.ptr);
            h ^= k.len + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<literal_key, std::shared_ptr<script_cache_entry>, literal_key_hash> literal_script_cache;

    // Static type checking: every load is checked, and an error outside a [[warn_mode]] region fails it.
    // check_surface_epoch_ moves on every registration the checker can see
    // (functions, globals, classes, template types), invalidating cached check results
    // without touching the parse cache.
    check_report last_check_;
    uint64_t check_surface_epoch_ = 0;
    // engine::registration_fingerprint's last answer, kept while the surface it hashes has not moved
    struct fingerprint_memo {
        uint64_t epoch = UINT64_MAX;
        size_t overloads = 0, plain = 0, classes = 0, templates = 0;
        uint64_t value = 0;
        bool same_surface(const fingerprint_memo& a_other) const {
            return epoch == a_other.epoch && overloads == a_other.overloads && plain == a_other.plain && classes == a_other.classes && templates == a_other.templates;
        }
    };
    mutable fingerprint_memo fingerprint_memo_;
    uint64_t registration_fingerprint_now() const;
    // Parse-time type proofs (engine::type_proofs): the proof pass rides the same walk.
    bool type_proofs_ = true;
    bool normalize_ = true;
    // engine::vm_reference_mode: the switches it turns off hold their effective values (type_proofs_,
    // parameter_alias_, local_alias_ are read where they decide), the *_set_ fields what the host asked for
    bool vm_reference_ = false;
    bool type_proofs_set_ = true;
    bool parameter_alias_set_ = true;
    bool local_alias_set_ = true;
    void apply_vm_reference() {
        type_proofs_ = type_proofs_set_ && !vm_reference_;
        parameter_alias_ = parameter_alias_set_ && !vm_reference_;
        local_alias_ = local_alias_set_ && !vm_reference_;
    }
    uint32_t cells_miss_every_ = 0;   // the miss injection lever; the VM reads it as a run begins, under JAISCRIPT_MISS_INJECTION
#ifdef JAISCRIPT_VM_COVERAGE
    std::mutex coverage_mutex_;
    std::vector<std::shared_ptr<vm::coverage_tables>> coverage_tables_;   // every vm backend's census tables (vm/coverage.hpp), the workers' included
#endif
    engine::disassembly_sink_fn disassembly_sink_;   // the listing tool's sink; unset = no listing
    // The profiler (detail/profiler.hpp): the session's states, the engine's backend's first, then its parallel workers'; the
    // generation moves at every switch, so a worker's state from an earlier session is replaced at its next region
    std::vector<std::shared_ptr<detail::profile_state>> profile_states_;
    bool profiling_ = false;
    bool profile_every_poll_ = false;
    uint64_t profile_generation_ = 0;
    int64_t profile_interval_ns_ = detail::k_profile_interval_ns;
    int64_t profile_started_ = 0;
    uint64_t profile_wall_ns_ = 0;
    script_value profile_inert_section_{std::monostate{}, nullptr};
    detail::profile_section_methods profile_section_methods_;
    proof_stats last_proof_stats_;

    // Program closure: a unit with literal top-level
    // import/include paths is checked together with every unit those paths reach, before
    // any of them runs. The union of their top-level names lives for the engine's lifetime
    // and rides every check as extra_globals - a superset never makes a false error, and a
    // leaf re-checked alone after a hot edit still knows its program. program_classes_ carries
    // the same units' class declarations (a subclass resolves a parent another unit declares).
    std::unordered_set<std::string> program_names_;
    detail::program_class_map program_classes_;
    detail::program_enum_map program_enums_;   // the closure units' enums, a namespace's under its qualified name (an enum value read is no user code: member_expr::enum_constant)
    detail::program_enum_map block_enums_;   // the enums of the units' blocks, by type ({menu.jai}.Kind): each unit's that is pooled or passed its check
    detail::program_function_map program_functions_;   // the closure units' free functions, a namespace's qualified (the inliner's cross-unit leaves)
    detail::program_global_map program_globals_;   // the closure units' top-level and namespace variables: the proof pass types the top-level ones
    std::unordered_map<std::string, std::unordered_map<std::string, uint64_t>> program_name_units_;   // name -> unit path -> unit_key of the unit declaring it
    std::unordered_map<std::string, uint64_t> pooled_unit_keys_;   // unit path -> the unit_key its names were pooled under
    std::unordered_map<std::string, std::vector<declaration_ptr>> pooled_unit_declarations_;   // unit path -> its functions, variables and enums the tables hold
    // moves whenever what the checker reads of the pools (names, class models, enums) changes: a verdict holds while it stands
    uint64_t program_union_epoch_ = 0;
    // the declarations the path-keyed tables hold of a unit: its functions, variables and enums, and those of its namespaces
    static void pooled_by_path(const std::vector<declaration_ptr>& decls, std::vector<declaration_ptr>& out) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            const node_type type = d->get_type();
            if (type == node_type::function_decl || type == node_type::variable_decl || type == node_type::enum_decl) { out.push_back(d); }
            else if (type == node_type::namespace_decl) { pooled_by_path(static_cast<const namespace_decl*>(d.get())->declarations, out); }
        }
    }
    // The pooled classes and enums a namespace declares, by bare name, and a count that moves whenever they do: a parse reads a
    // bare name in a namespace's code as that namespace's class or enum (parser::qualify_namespace_classes), whichever unit
    // declares it
    std::unordered_set<std::string> pooled_namespace_classes_;
    std::unordered_set<std::string> pooled_nested_classes_;   // the classes and enums declared in a class, by bare name
    size_t pooled_class_moves_ = 0;
    void index_pooled_namespace_classes() {
        ++pooled_class_moves_;
        pooled_namespace_classes_.clear();
        pooled_nested_classes_.clear();
        for (const auto& [name, declaration] : program_classes_) {
            if (const size_t cut = class_qualifier_cut(name); cut != std::string::npos && !declaration->nested) { pooled_namespace_classes_.insert(name.substr(cut + 2)); }
            for (const auto& type : declaration->nested_types) { pooled_nested_classes_.emplace(type.name); }
        }
        for (const auto& [name, units] : program_enums_) {
            if (const size_t cut = name.rfind("::"); cut != std::string::npos && !program_classes_.count(name.substr(0, cut))) { pooled_namespace_classes_.insert(name.substr(cut + 2)); }
        }
    }
    // The namespaces the pooled units open inside another, by last segment: a parse reads inner::k in outer's code as
    // outer::inner::k (program_names_ holds each path as "outer::inner::")
    std::unordered_set<std::string> pooled_nested_namespaces_;
    void note_pooled_namespace_path(const std::string& name) {
        if (name.size() < 2 || name.compare(name.size() - 2, 2, "::") != 0) { return; }
        const size_t cut = name.rfind("::", name.size() - 3);
        if (cut == std::string::npos) { return; }
        pooled_nested_namespaces_.insert(name.substr(cut + 2, name.size() - cut - 4));
        ++pooled_class_moves_;
    }
    void index_pooled_namespace_paths() {
        pooled_nested_namespaces_.clear();
        for (const auto& name : program_names_) { note_pooled_namespace_path(name); }
    }
    // Where a unit's own text starts: the instances it holds stand ahead of it (expand_generics)
    static std::vector<declaration_ptr>::const_iterator text_start(const std::vector<declaration_ptr>& decls) {
        return std::find_if(decls.begin(), decls.end(), [](const declaration_ptr& d) { return d && d->get_type() != node_type::generic_instance_decl && instance_of(*d).name.empty(); });
    }
    // A unit's declarations into the program pools, each name under the unit that declares it; a unit pooled again under the
    // key it was pooled with brings the names it brought before, and again with the same declarations changes nothing but the
    // class models, where the unit pooled last wins
    void pool_unit(const std::vector<declaration_ptr>& decls, const std::string& path, uint64_t key) {
        bool moved = false;
        if (auto [pooled, fresh] = pooled_unit_keys_.try_emplace(path, key); fresh || pooled->second != key) {
            pooled->second = key;
            // the names its text declares: an instance a loaded cache carries (they stand ahead) is no name of the program's until
            // its unit runs, as where a check made it
            std::unordered_set<std::string> names;
            const auto text_starts = text_start(decls);
            detail::collect_unit_names(text_starts == decls.begin() ? decls : std::vector<declaration_ptr>(text_starts, decls.end()), names);
            for (const auto& n : names) {
                program_name_units_[n][path] = key;
                if (program_names_.insert(n).second) {
                    moved = true;
                    note_pooled_namespace_path(n);
                }
            }
            moved = detail::collect_block_enums(decls, path, block_enums_) || moved;
        }
        const size_t classes_before = program_classes_.size();
        if (detail::collect_unit_classes(decls, program_classes_)) {
            moved = true;
            if (!pooled_nested_classes_.empty()) { ++pooled_class_moves_; }   // a class declared again may answer a nested class's code otherwise (class_member)
        }
        if (program_classes_.size() != classes_before) { index_pooled_namespace_classes(); }
        register_generics(decls, path);
        std::vector<declaration_ptr> held;
        pooled_by_path(decls, held);
        if (std::vector<declaration_ptr>& pooled = pooled_unit_declarations_[path]; pooled != held) {
            pooled = std::move(held);
            const size_t enums_before = program_enums_.size();
            detail::collect_unit_enums(decls, path, program_enums_);
            if (program_enums_.size() != enums_before) { index_pooled_namespace_classes(); }
            detail::collect_unit_functions(decls, path, program_functions_);
            detail::collect_unit_globals(decls, path, program_globals_);
            moved = true;
        }
        if (moved) { ++program_union_epoch_; }
    }
    // ---- Generics (detail/generics.hpp, docs/site/guide/21-generics.html)
    // Every definition the program declares, by qualified name: the closure units' as they are pooled and those of every unit
    // that ran. A generic class's definition replaces the earlier one of its name, a function's or a method's its file's
    // earlier one of the same shape; a file's removed ones leave with it, and a class declared under a generic class's name
    // takes the name.
    std::unordered_map<std::string, std::vector<detail::generic_definition_ptr>> generics_;
    // The generic classes the pooled units declare in a namespace, by qualified and by bare name: classes of the namespace to a
    // parse, as program_classes_ holds the plain ones (namespace_class_known)
    std::unordered_set<std::string> pooled_namespace_generics_;
    void index_pooled_namespace_generics() {
        std::unordered_set<std::string> named;
        for (const auto& [name, held] : generics_) {
            const size_t cut = name.rfind("::");
            if (cut == std::string::npos || std::none_of(held.begin(), held.end(), [](const detail::generic_definition_ptr& g) { return g->kind == detail::generic_kind::class_type; })) { continue; }
            named.insert(name);
            named.insert(name.substr(cut + 2));
        }
        if (named == pooled_namespace_generics_) { return; }
        pooled_namespace_generics_ = std::move(named);
        ++pooled_class_moves_;
    }
    // each instance made, by name: what it was made from (a deduction reads Name<T> against the arguments)
    struct generic_instance_record {
        std::string generic;
        std::vector<type_info_ptr> arguments;
    };
    std::unordered_map<std::string, generic_instance_record> generic_instances_;
    std::unordered_map<std::string, std::vector<std::string>> instances_of_;   // the instances made of each generic, by its qualified name
    // The shape of each function's and method's definition an instance was made from, by its stamp: a later declaration of that
    // shape is the definition declared again (note_remade_instances), one of another shape an overload beside it
    std::unordered_map<uint64_t, detail::generic_definition_ptr> instance_shapes_;
    std::unordered_set<std::string> generic_method_names_;   // the bare names of the generic methods ever declared
    // The definitions a file dropped altogether while instances of them were made, by qualified name: each stays in generics_,
    // as a function or a class a file drops stays, for every unit, until something of its kind takes the name (a generic, a
    // class for a generic class's, a function for a generic function's). A unit that makes an instance from one depends on
    // the file under the stamp of the text that dropped it.
    std::unordered_map<std::string, std::vector<detail::generic_definition_ptr>> dropped_generics_;
    std::unordered_map<std::string, detail::text_stamp> pooled_text_stamps_;   // each file's text as it was last pooled
    static void collect_plain_functions(const std::vector<declaration_ptr>& decls, const std::string& space, std::vector<std::string>& out) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::function_decl) {
                const auto* f = static_cast<const function_decl*>(d.get());
                if (f->instance_stamp == 0) { out.push_back(space.empty() ? std::string(f->name) : space + "::" + std::string(f->name)); }
            } else if (d->get_type() == node_type::namespace_decl) {
                const auto* n = static_cast<const namespace_decl*>(d.get());
                collect_plain_functions(n->declarations, space.empty() ? std::string(n->name) : space + "::" + std::string(n->name), out);
            }
        }
    }
    static void collect_enum_names(const std::vector<declaration_ptr>& decls, const std::string& space, std::vector<std::string>& out) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::enum_decl) {
                const auto* e = static_cast<const enum_decl*>(d.get());
                out.push_back(space.empty() ? std::string(e->name) : space + "::" + std::string(e->name));
            } else if (d->get_type() == node_type::namespace_decl) {
                const auto* n = static_cast<const namespace_decl*>(d.get());
                collect_enum_names(n->declarations, space.empty() ? std::string(n->name) : space + "::" + std::string(n->name), out);
            }
        }
    }
    // a dropped definition leaves the pool: something of its kind took its name
    void evict_dropped(const std::string& name, detail::generic_kind kind) {
        const auto dropped = dropped_generics_.find(name);
        if (dropped == dropped_generics_.end()) { return; }
        auto& held = generics_[name];
        std::erase_if(dropped->second, [&](const detail::generic_definition_ptr& g) {
            if (g->kind != kind) { return false; }
            if (std::erase(held, g) != 0) { ++script_cache_epoch; }
            return true;
        });
        if (dropped->second.empty()) { dropped_generics_.erase(dropped); }
    }
    void note_instance(const std::string& name, const std::string& generic, const std::vector<type_info_ptr>& arguments) {
        const auto [held, fresh] = generic_instances_.try_emplace(name);
        if (fresh) { instances_of_[generic].push_back(name); }
        held->second = {generic, arguments};
    }

    static bool same_generic_shape(const detail::generic_definition& a, const detail::generic_definition& b) { return detail::same_generic_signature(a, b); }
    // A namespace's generic function that another file (or another executed text) already declares with the same value
    // parameters, and that is not written `override`: its declaration raises as it runs, as a plain namespace function's does
    // (class_registry.cpp declare_script_class), so the pool keeps the declaration that stands
    bool namespace_function_collides(const detail::generic_definition& definition) const {
        if (definition.kind != detail::generic_kind::function || definition.space.empty()) { return false; }
        const auto held = generics_.find(definition.qualified_name());
        if (held == generics_.end()) { return false; }
        const std::string& file = definition.location.filename;
        for (const auto& g : held->second) {
            if (g->stamp == definition.stamp || !same_generic_shape(*g, definition)) { continue; }
            const bool other_text = g->location.filename != file || file.empty() || file == "<script>";
            return other_text && !detail::generic_declared_override(definition);
        }
        return false;
    }
    static void collect_generics(const std::vector<declaration_ptr>& decls, std::vector<detail::generic_definition_ptr>& out) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::generic_decl) {
                out.push_back(static_cast<const generic_decl*>(d.get())->definition);
            } else if (d->get_type() == node_type::namespace_decl) {
                collect_generics(static_cast<const namespace_decl*>(d.get())->declarations, out);
            } else if (d->get_type() == node_type::class_decl) {
                for (const auto& m : static_cast<const class_decl*>(d.get())->members) {
                    if (m.declaration && m.declaration->get_type() == node_type::generic_decl) {
                        out.push_back(static_cast<const generic_decl*>(m.declaration.get())->definition);
                    }
                }
            }
        }
    }
    // the classes a unit declares that are no generic's instance, through its namespaces
    static void collect_plain_classes(const std::vector<declaration_ptr>& decls, std::vector<const class_decl*>& out) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::class_decl) {
                const auto* c = static_cast<const class_decl*>(d.get());
                if (c->instance_stamp == 0 && !c->method_instances) { out.push_back(c); }
            } else if (d->get_type() == node_type::namespace_decl) {
                collect_plain_classes(static_cast<const namespace_decl*>(d.get())->declarations, out);
            }
        }
    }
    void register_generics(const std::vector<declaration_ptr>& decls, const std::string& file) {
        std::vector<detail::generic_definition_ptr> declared;
        collect_generics(decls, declared);
        if (declared.empty() && generics_.empty()) { return; }
        std::vector<const class_decl*> plain;
        collect_plain_classes(decls, plain);
        for (const class_decl* c : plain) {   // a class declared under a generic class's name takes the name
            const auto held = generics_.find(std::string(c->name));
            if (held == generics_.end()) { continue; }
            if (std::erase_if(held->second, [](const detail::generic_definition_ptr& g) { return g->kind == detail::generic_kind::class_type; }) != 0) { ++script_cache_epoch; }
            if (const auto dropped = dropped_generics_.find(std::string(c->name)); dropped != dropped_generics_.end()) {
                std::erase_if(dropped->second, [](const detail::generic_definition_ptr& g) { return g->kind == detail::generic_kind::class_type; });
            }
        }
        if (!dropped_generics_.empty()) {
            // a function declared under a dropped generic function's name takes the name, an enum a dropped generic class's; a
            // class declared again leaves none of the generic methods its dropped text declared
            std::vector<std::string> functions;
            collect_plain_functions(decls, {}, functions);
            for (const std::string& name : functions) { evict_dropped(name, detail::generic_kind::function); }
            std::vector<std::string> enums;
            collect_enum_names(decls, {}, enums);
            for (const std::string& name : enums) { evict_dropped(name, detail::generic_kind::class_type); }
            for (const class_decl* c : plain) {
                std::vector<std::string> methods;
                for (const auto& [name, held] : dropped_generics_) {
                    if (std::any_of(held.begin(), held.end(), [&](const detail::generic_definition_ptr& g) { return g->kind == detail::generic_kind::method && g->owner == c->name; })) { methods.push_back(name); }
                }
                for (const std::string& name : methods) { evict_dropped(name, detail::generic_kind::method); }
            }
        }
        const bool named_file = !file.empty() && file != "<script>";
        if (named_file) {   // what the file no longer declares
            const auto loaded_under = pooled_text_stamps_.find(file);
            for (auto& [name, held] : generics_) {
                std::erase_if(held, [&](const detail::generic_definition_ptr& g) {
                    if (g->location.filename != file) { return false; }
                    const bool kept = std::any_of(declared.begin(), declared.end(), [&](const detail::generic_definition_ptr& d) {
                        return d->qualified_name() == name && same_generic_shape(*d, *g);
                    });
                    if (kept) { return false; }
                    // dropped altogether, with instances made: it stays, as a function or a class the file drops does. A name the
                    // text declares another way (a generic of another shape, a class or a function of the name, a method's class
                    // without it) is declared again, and what cannot be made from that is the reload's to refuse.
                    const bool standing = std::any_of(dropped_generics_[name].begin(), dropped_generics_[name].end(), [&](const detail::generic_definition_ptr& d) { return d == g; });
                    const bool renamed = std::any_of(declared.begin(), declared.end(), [&](const detail::generic_definition_ptr& d) { return d->qualified_name() == name; }) ||
                                         (g->kind == detail::generic_kind::class_type && unit_declares_class(decls, name)) ||
                                         (g->kind == detail::generic_kind::function && unit_declares_function(decls, name)) ||
                                         (g->kind == detail::generic_kind::method && unit_declares_class(decls, g->owner));
                    if (!renamed && (standing || instances_of_.count(name) != 0)) {
                        if (!standing) { dropped_generics_[name].push_back(g); }
                        if (loaded_under != pooled_text_stamps_.end()) {
                            g->file_stamped = loaded_under->second.stamped;
                            g->file_mtime = loaded_under->second.stamped ? loaded_under->second.mtime : 0;
                            g->file_size = loaded_under->second.stamped ? loaded_under->second.size : 0;
                        }
                        return false;
                    }
                    ++script_cache_epoch;
                    std::erase(dropped_generics_[name], g);
                    return true;
                });
            }
            std::erase_if(dropped_generics_, [](const auto& entry) { return entry.second.empty(); });
        }
        for (const auto& definition : declared) {
            if (definition->kind == detail::generic_kind::method) { generic_method_names_.emplace(definition->name); }
            if (namespace_function_collides(*definition)) { continue; }   // what stands stays the program's: this declaration raises when it runs
            if (const auto dropped = dropped_generics_.find(definition->qualified_name()); dropped != dropped_generics_.end()) {   // the name is a generic's again
                auto& standing = generics_[definition->qualified_name()];
                for (const auto& g : dropped->second) { if (std::erase(standing, g) != 0) { ++script_cache_epoch; } }
                dropped_generics_.erase(dropped);
            }
            auto& held = generics_[definition->qualified_name()];
            // a class's name is one generic class, whatever file or parameter list declared it before; a function's or a method's
            // is one per shape, whatever file declared it before: the declaration pooled last stands for the program, as the
            // function a later file declares replaces an earlier file's of its signature
            auto earlier = std::find_if(held.begin(), held.end(), [&](const detail::generic_definition_ptr& g) {
                if (definition->kind == detail::generic_kind::class_type) { return g->kind == detail::generic_kind::class_type; }
                return same_generic_shape(*g, *definition);
            });
            if (earlier == held.end()) {
                held.push_back(definition);
            } else if (*earlier != definition) {
                // a parse that made instances from the old text makes them again; where no instance of the generic was ever made, none did
                if ((*earlier)->stamp != definition->stamp && instances_of_.count(definition->qualified_name()) != 0) { ++script_cache_epoch; }
                *earlier = definition;
            }
        }
        index_pooled_namespace_generics();
    }
    void forget_generics() {
        if (generics_.empty() && dropped_generics_.empty() && generic_instances_.empty() && generic_method_names_.empty()) { return; }
        generics_.clear();
        dropped_generics_.clear();
        generic_instances_.clear();
        instances_of_.clear();
        instance_shapes_.clear();
        generic_method_names_.clear();
        ++script_cache_epoch;
        index_pooled_namespace_generics();
    }
    // The instance a declaration was made for (a class's, a function's, a method's), through the namespaces its text stands
    // in; its name is empty for any other declaration
    static detail::generic_instance_id instance_of(const declaration& d) { return instance_of_impl(d); }
    // The file a unit's own text is in: an instance's declarations, which stand first, carry their generic's
    static std::string unit_file(const std::vector<declaration_ptr>& decls) {
        for (const auto& d : decls) {
            if (!d || !instance_of(*d).name.empty()) { continue; }
            if (d->get_type() == node_type::generic_instance_decl && !static_cast<const generic_instance_decl&>(*d).within.empty()) { continue; }
            return d->location.filename;
        }
        for (const auto& d : decls) { if (d && d->get_type() == node_type::generic_instance_decl) { return d->location.filename; } }
        return {};
    }
    // the unit's declarations being run, innermost last, each with the unit it runs as: where a waiting instance's owner is found
    // (engine::instance_owner) and the members a unit declares in a namespace (engine::running_declarations_of)
    struct running_unit { const std::vector<declaration_ptr>* declarations; unit_stamp unit; };
    std::vector<running_unit> running_declarations_;

    static const detail::generic_definition_ptr* unit_class_generic(const std::vector<declaration_ptr>& decls, std::string_view qualified) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::generic_decl) {
                const auto& definition = static_cast<const generic_decl*>(d.get())->definition;
                if (definition->kind == detail::generic_kind::class_type && definition->qualified_name() == qualified) { return &definition; }
            } else if (d->get_type() == node_type::namespace_decl) {
                if (const auto* found = unit_class_generic(static_cast<const namespace_decl*>(d.get())->declarations, qualified)) { return found; }
            }
        }
        return nullptr;
    }
    static bool unit_declares_enum(const std::vector<declaration_ptr>& decls, std::string_view name) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::enum_decl && static_cast<const enum_decl*>(d.get())->name == name) { return true; }
            if (d->get_type() == node_type::namespace_decl && unit_declares_enum(static_cast<const namespace_decl*>(d.get())->declarations, name)) { return true; }
        }
        return false;
    }
    // What a name that no generic class declares is, where type arguments follow it
    detail::plain_type_kind plain_type_named(engine& self, const std::vector<declaration_ptr>& decls, const std::string& name) {
        if (detail::builtin_type_name(name)) { return detail::plain_type_kind::builtin; }
        if (unit_declares_enum(decls, name) || program_enums_.count(name) != 0 || self.is_enum_name(string_symbolizer_.intern(name))) { return detail::plain_type_kind::enumeration; }
        if (unit_declares_class(decls, name) || program_classes_.count(name) != 0 || self.get_class_registry().find_script_class(name) != nullptr) { return detail::plain_type_kind::script_class; }
        const auto held = self.get_class_definition(name);
        return held ? (held->is_cpp_class() ? detail::plain_type_kind::host_class : detail::plain_type_kind::script_class) : detail::plain_type_kind::none;
    }
    static bool unit_declares_function(const std::vector<declaration_ptr>& decls, const std::string& qualified) {
        std::vector<std::string> functions;
        collect_plain_functions(decls, {}, functions);
        return std::find(functions.begin(), functions.end(), qualified) != functions.end();
    }
    static bool unit_declares_class(const std::vector<declaration_ptr>& decls, std::string_view name) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::class_decl && static_cast<const class_decl*>(d.get())->name == name) { return true; }
            if (d->get_type() == node_type::namespace_decl && unit_declares_class(static_cast<const namespace_decl*>(d.get())->declarations, name)) { return true; }
        }
        return false;
    }
    static void stamp_instance(declaration& d, const detail::generic_definition& definition, std::string_view name, std::string_view simple, bool remade) {
        switch (d.get_type()) {
            case node_type::namespace_decl:
                for (const auto& member : static_cast<namespace_decl&>(d).declarations) { if (member) { stamp_instance(*member, definition, name, simple, remade); } }
                break;
            case node_type::class_decl: {
                auto& c = static_cast<class_decl&>(d);
                if (definition.kind == detail::generic_kind::method) {
                    c.method_instances = true;
                    c.instance_remade = remade;
                    for (const auto& m : c.members) {
                        if (!m.declaration || m.declaration->get_type() != node_type::function_decl) { continue; }
                        auto& f = static_cast<function_decl&>(*m.declaration);
                        f.instance_stamp = definition.stamp;
                        f.instance_name = name;
                        f.method_instance = true;
                        f.instance_remade = remade;
                    }
                } else if (definition.kind == detail::generic_kind::class_type && c.name == name) {
                    c.instance_stamp = definition.stamp;
                    c.instance_remade = remade;
                }
                break;
            }
            case node_type::function_decl: {
                auto& f = static_cast<function_decl&>(d);
                if (definition.kind == detail::generic_kind::function && f.name == simple) {
                    f.instance_stamp = definition.stamp;
                    f.instance_name = name;
                    f.instance_remade = remade;
                }
                break;
            }
            default:
                break;
        }
    }

    // What an instance is built on (class_decl::instance_needs): the classes and enums its type arguments name, through containers
    // and handles, an instance among them by its own name; its bases; for a method's instance, the class it joins. A builtin
    // type needs no declaration, and a signature or a coroutine type only what it names. The request keeps the same names for
    // the checker's order rule.
    void argument_needs(engine& self, const std::vector<declaration_ptr>& decls, const type_info* type, std::vector<std::string_view>& out) {
        if (!type) { return; }
        if ((type->base_type == script_value_type::jai_object_type || type->is_enum) && !type->type_name.empty() && !type->is_coroutine) {
            const std::string name(type->type_name);
            const bool declared = generic_instances_.count(name) != 0 || name.find_first_of("<.") != std::string::npos ||   // an instance, a body's enum
                                  unit_declares_class(decls, name) || program_classes_.count(name) != 0 || self.get_class_registry().find_script_class(name) != nullptr ||
                                  self.get_class_definition(name) != nullptr || plain_type_named(self, decls, name) == detail::plain_type_kind::enumeration;
            if (declared) {
                const std::string_view held = string_symbolizer_.intern_with_view(name).second;
                if (std::find(out.begin(), out.end(), held) == out.end()) { out.push_back(held); }
            }
            return;   // an instance's own arguments are what that instance waits for
        }
        for (const auto& parameter : type->type_params) { argument_needs(self, decls, parameter.get(), out); }
    }
    // The sized numbers among an instance's arguments (detail::generic_spelling::sized): a host's spelling of one that no
    // class or enum of the program has taken for its own name
    void sized_arguments(engine& self, const std::vector<declaration_ptr>& decls, const type_info* type, std::vector<std::string_view>& out, int depth = 0) {
        if (!type || depth > 64) { return; }
        if (type->base_type == script_value_type::jai_object_type && !type->is_coroutine) {
            if (sized_number_kind(type->type_name) != script_value_type::jai_null_type && std::find(out.begin(), out.end(), type->type_name) == out.end() &&
                plain_type_named(self, decls, type->type_name) == detail::plain_type_kind::none) { out.push_back(type->type_name); }
            return;
        }
        for (const auto& parameter : type->type_params) { sized_arguments(self, decls, parameter.get(), out, depth + 1); }
    }
    void note_instance_needs(engine& self, const std::vector<declaration_ptr>& decls, declaration& made, const detail::generic_definition& definition,
                             generic_instance_decl& request) {
        if (made.get_type() == node_type::namespace_decl) {
            for (const auto& member : static_cast<namespace_decl&>(made).declarations) { if (member) { note_instance_needs(self, decls, *member, definition, request); } }
            return;
        }
        if (made.get_type() != node_type::class_decl) { return; }   // a function's instance has no declaration-time work: it is declared as the unit starts
        auto& c = static_cast<class_decl&>(made);
        if (c.instance_stamp == 0 && !c.method_instances) { return; }
        std::vector<std::string_view> needs;
        if (c.method_instances) {
            needs.push_back(c.name);
        } else {
            c.instance_generic = string_symbolizer_.intern_with_view(definition.qualified_name()).second;
        }
        for (const auto& argument : request.arguments) { argument_needs(self, decls, argument.get(), needs); }
        for (const std::string_view base : c.base_classes) { if (std::find(needs.begin(), needs.end(), base) == needs.end()) { needs.push_back(base); } }
        c.instance_needs = needs;
        request.needs = std::move(needs);
    }

    // a unit's requests, each by what identifies its instance: the name and, for a function's or a method's, its definition
    using generic_request_index = std::unordered_map<detail::generic_instance_id, generic_instance_decl*, detail::generic_instance_id_hash>;
    static bool type_names_class(const type_info* type, std::string_view name, int depth = 0) {
        if (!type || depth > 64) { return false; }
        if (type->base_type == script_value_type::jai_object_type && type->type_name == name) { return true; }
        return std::any_of(type->type_params.begin(), type->type_params.end(), [&](const type_info_ptr& p) { return type_names_class(p.get(), name, depth + 1); });
    }
    // The member of a generic class's text that the token at `at` stands in, by its name (empty when none does); `method`
    // when a parameter list follows the name
    static std::string_view generic_member_at(const detail::generic_definition& definition, const source_location& at, bool& method) {
        const std::vector<token>& tokens = definition.tokens;
        size_t target = SIZE_MAX;
        for (size_t i = 0; i < tokens.size() && target == SIZE_MAX; ++i) {
            if (tokens[i].location.line == at.line && tokens[i].location.column == at.column) { target = i; }
        }
        size_t open = definition.list_end;
        while (open < tokens.size() && tokens[open].type != token_type::left_brace) { ++open; }
        if (target == SIZE_MAX || target <= open) { return {}; }
        const auto named = [&](size_t begin, size_t end) {   // the last name outside angle brackets before '(' (a method), '=' or the end
            std::string_view name;
            int angles = 0;
            for (size_t i = begin; i < end; ++i) {
                const token_type kind = tokens[i].type;
                if (kind == token_type::less) { ++angles; }
                else if (kind == token_type::greater) { --angles; }
                else if (kind == token_type::right_shift) { angles -= 2; }
                else if (kind == token_type::left_paren && angles <= 0) { method = !name.empty(); return name; }
                else if ((kind == token_type::equal || kind == token_type::left_brace) && angles <= 0) { return name; }
                else if (kind == token_type::identifier && angles <= 0) { name = tokens[i].lexeme; }
            }
            return name;
        };
        int depth = 0;
        size_t begin = open + 1;
        for (size_t i = open; i < tokens.size(); ++i) {
            const token_type kind = tokens[i].type;
            if (kind == token_type::left_brace) { ++depth; continue; }
            const bool closes = kind == token_type::right_brace && --depth == 1;
            if (!closes && !(kind == token_type::semicolon && depth == 1)) { continue; }
            if (target >= begin && target <= i) { return named(begin, i); }
            begin = i + 1;
        }
        return {};
    }
    // "'List<int>' would need 'List<List<int>>' and so on without end: the member 'chunks' names an instance of 'List' built
    // from the instance itself; ...": `request`, asked for in the text of `asker` (made from `asked_in`), is an instance of
    // the generic `outer` is one of, built from `outer`
    static std::string endless_instance_text(const detail::generic_definition& definition, const generic_instance_decl& outer, const generic_instance_decl& request,
                                             const detail::generic_definition* asked_in) {
        std::string text = "'" + std::string(outer.name) + "' would need '" + std::string(request.name) + "' and so on without end: ";
        bool method = false;
        const std::string_view member = asked_in ? generic_member_at(*asked_in, request.location, method) : std::string_view();
        text += member.empty() ? "its text names" : "the member '" + std::string(member) + "' names";
        text += " an instance of '" + definition.qualified_name() + "' built from the instance itself; a class's members are made with it and a generic function only where it is called, so ";
        if (member.empty() || !method || asked_in != &definition) { return text + "let a generic function outside the class make that instance"; }
        std::string parameters;
        for (size_t i = 0; i < definition.parameters.size(); ++i) { parameters += (i ? ", " : "") + std::string(definition.parameters[i].name); }
        return text + "write it as one outside the class: " + std::string(member) + "<" + parameters + ">(" + std::string(definition.name) + "<" + parameters + "> self)";
    }
    // The request of the unit's own text that `request` was asked for through, by its chain of askers; itself when the
    // unit's text asked for it
    static generic_instance_decl& request_root(const generic_request_index& requests, generic_instance_decl& request) {
        generic_instance_decl* root = &request;
        for (size_t levels = 0; !root->within.empty() && levels <= detail::k_generic_depth_limit; ++levels) {
            const auto outer = requests.find(root->asker());
            if (outer == requests.end() || outer->second == root) { break; }
            root = outer->second;
        }
        return *root;
    }
    // One instance: the definition's text with the request's arguments, parsed as program text; its declarations, stamped, come
    // back in `made` behind the requests that text makes itself. What keeps it from being made stays on the request, for the
    // check to report. Instantiation is limited in everything that grows (docs/site/guide/21-generics.html "Limits and what
    // is not here"): how deep it nests, how long an instance's name is, how many instances `root`, the unit's own use, sets
    // off. The request that passes a limit says so, and nothing more is made for that use (expand_generics).
    void instantiate_generic(engine& self, const std::vector<declaration_ptr>& decls, const generic_request_index& requests,
                             generic_instance_decl& request, generic_instance_decl& root, std::vector<declaration_ptr>& made, std::vector<closure_stamp>& files) {
        const auto fail = [&](std::string message, bool unresolved = false) {
            request.failures.push_back({request.location, std::move(message)});
            request.unresolved = unresolved;
        };
        const auto outgrown = [&](const std::string& limit, const char* and_so_on) {
            std::vector<std::string_view> askers;
            for (detail::generic_instance_id outer = request.asker(); !outer.name.empty() && askers.size() <= detail::k_generic_depth_limit;) {
                askers.push_back(outer.name);
                const auto held = requests.find(outer);
                if (held == requests.end()) { break; }
                outer = held->second->asker();
            }
            bool more = false;
            const std::string chain = detail::instance_chain_text(askers, request.name, more);
            fail("generic instantiation " + limit + ": " + chain + (more ? and_so_on : ""));
            root.overgrown = true;
        };
        // a name a level of a multiplying chain made: no text is made from it, whatever it names
        if (request.name.size() > detail::k_generic_name_limit) {
            outgrown("names an instance of more than " + std::to_string(detail::k_generic_name_limit) + " characters", ", and so on, each name longer than the last");
            return;
        }
        const std::string generic(request.generic);
        detail::generic_definition_ptr definition = std::move(request.definition);
        request.definition.reset();
        if (!definition) {
            if (const auto* own = unit_class_generic(decls, generic)) {
                definition = *own;
            } else if (auto held = generics_.find(generic); held != generics_.end() && !unit_declares_class(decls, generic)) {   // the unit's own class takes the name
                for (const auto& g : held->second) {
                    if (g->kind == detail::generic_kind::class_type) { definition = g; break; }
                }
            }
            if (!definition && request.as_value) {   // a generic function's instance where a value stands: no value either
                std::vector<detail::generic_definition_ptr> declared;
                collect_generics(decls, declared);
                if (const auto held = generics_.find(generic); held != generics_.end()) { declared.insert(declared.end(), held->second.begin(), held->second.end()); }
                const auto callable = std::find_if(declared.begin(), declared.end(), [&](const detail::generic_definition_ptr& g) {
                    return g->kind != detail::generic_kind::class_type && g->qualified_name() == generic;
                });
                if (callable != declared.end()) {
                    fail(detail::generic_value_text(request.name, generic, (*callable)->kind == detail::generic_kind::method, request.name));
                    return;
                }
            }
            if (!definition) {
                const detail::plain_type_kind plain = plain_type_named(self, decls, generic);
                const std::string_view written = detail::foreign_type_text(generic);
                fail(plain != detail::plain_type_kind::none ? detail::no_type_arguments_text(generic, plain)
                                                            : "unknown type '" + std::string(request.name) + "': no generic class '" + generic + "' is declared" + (written.empty() ? "" : "; " + std::string(written)),
                     plain == detail::plain_type_kind::none);
                return;
            }
        }
        if (definition->parameters.size() != request.arguments.size()) {
            fail("'" + generic + "' takes " + std::to_string(definition->parameters.size()) + (definition->parameters.size() == 1 ? " type argument" : " type arguments") +
                 ", not " + std::to_string(request.arguments.size()));
            return;
        }
        std::vector<std::string_view> chain;
        for (detail::generic_instance_id outer = request.asker(); !outer.name.empty();) {
            chain.push_back(outer.name);
            const auto held = requests.find(outer);
            if (held == requests.end() || chain.size() > detail::k_generic_depth_limit) { break; }
            // An instance whose text asks for an instance of its own generic built from itself asks without end (List<int> for
            // List<List<int>>, that one for List<List<List<int>>>): the first step says so, where the member stands
            if (definition->kind == detail::generic_kind::class_type && held->second->generic == request.generic &&
                std::any_of(request.arguments.begin(), request.arguments.end(), [&](const type_info_ptr& a) { return type_names_class(a.get(), outer.name); })) {
                const auto asker = requests.find(request.asker());
                detail::generic_definition_ptr asked_in;
                if (asker != requests.end() && asker->second->generic == request.generic) {
                    asked_in = definition;
                } else if (asker != requests.end()) {
                    const std::string asking(asker->second->generic);
                    if (const auto* own = unit_class_generic(decls, asking)) {
                        asked_in = *own;
                    } else if (const auto held_generics = generics_.find(asking); held_generics != generics_.end()) {
                        for (const auto& g : held_generics->second) { if (g->kind == detail::generic_kind::class_type) { asked_in = g; break; } }
                    }
                }
                fail(endless_instance_text(*definition, *held->second, request, asked_in.get()));
                return;
            }
            outer = held->second->asker();
        }
        if (chain.size() >= detail::k_generic_depth_limit) {
            std::string text = "generic instantiation nests more than " + std::to_string(detail::k_generic_depth_limit) + " deep: '" + std::string(chain.back()) + "'";
            for (size_t i = chain.size() - 1; i-- > 0 && chain.size() - i <= 3;) { text += " needs '" + std::string(chain[i]) + "'"; }
            fail(text + ", and so on without end");
            root.overgrown = true;
            return;
        }
        if (++root.set_off > detail::k_generic_instance_limit) {
            outgrown("makes more than " + std::to_string(detail::k_generic_instance_limit) + " instances from one use", ", and so on");
            return;
        }
        for (const auto& argument : request.arguments) {
            std::vector<token> spelled;
            if (!argument || !detail::generic_argument_tokens(*argument, request.location, string_symbolizer_, spelled)) {
                fail("'" + (argument ? argument->canonical_name() : std::string("auto")) + "' is not a type an instance is made with: '" + std::string(request.name) + "'");
                return;
            }
        }
        const std::string& file = definition->location.filename;
        detail::generic_spelling host{&registeredTemplateTypes, {}};
        for (const auto& argument : request.arguments) { sized_arguments(self, decls, argument.get(), host.sized); }
        for (size_t p = 0; p < definition->parameters.size(); ++p) {
            if (definition->parameters[p].bound.empty()) { continue; }
            // a handle meets the bound its class meets: the parameter reads as that class in its own bound (T : Comparable<T>)
            std::vector<type_info_ptr> bounded = request.arguments;
            if (const type_info* held = bounded[p].get(); held && held->base_type == script_value_type::jai_shared_ptr_type && held->element_type()) {
                bounded[p] = held->element_type();
            }
            std::vector<token> bound = detail::generic_bound_tokens(*definition, p, bounded, string_symbolizer_, &host);
            bound.emplace_back(token_type::eof, "", definition->parameters[p].location);
            parser reader(bound, &string_symbolizer_, &self, registeredTemplateTypes, file);
            reader.class_answers(definition->class_answers, decls, definition->owner);
            auto type = reader.parse_type_text(made);
            if (!type || !type.value() || reader.has_errors()) {
                for (auto& issue : reader.issues()) { request.failures.push_back({std::move(issue.at), std::move(issue.message)}); }
                if (request.failures.empty()) { request.failures.push_back({definition->parameters[p].location, "expected a class after ':'"}); }
                made.clear();
                return;
            }
            request.bounds.push_back({std::string(definition->parameters[p].name), request.arguments[p]->canonical_name(), type.value()->canonical_name()});
        }
        // The name the instance declares: a class's and a function's without the namespace around it; a method's in full
        // (Base::tag<int>), so a derived class's instance of the name is another method and none overrides the other
        std::string_view simple = request.name;
        const std::string& prefix = definition->space;
        if (definition->kind != detail::generic_kind::method && !prefix.empty() && simple.size() > prefix.size() + 2 && simple.substr(0, prefix.size()) == prefix) {
            simple.remove_prefix(prefix.size() + 2);
        }
        const std::vector<token> text = detail::generic_instance_tokens(*definition, request.arguments, simple, string_symbolizer_, &host);
        parser reader(text, &string_symbolizer_, &self, registeredTemplateTypes, file);
        reader.inherit_check_mode(definition->check_mode);
        reader.class_answers(definition->class_answers, decls);
        auto parsed = reader.parse();
        refuse_unsettled(reader);
        for (const auto& spliced : reader.spliced_files()) { files.push_back(spliced); }
        if (!parsed) {
            for (auto& issue : reader.issues()) { request.failures.push_back({std::move(issue.at), std::move(issue.message)}); }
            if (request.failures.empty()) { request.failures.push_back({definition->location, self.format_error(parsed)}); }
            made.clear();
            return;
        }
        const auto asked_here = [&](declaration& asked) {
            auto& inner = static_cast<generic_instance_decl&>(asked);
            inner.within = request.name;
            inner.within_stamp = request.stamp;
        };
        for (auto& d : made) { asked_here(*d); }   // the bounds' own instances
        for (auto& d : parsed.value()) {
            if (!d) { continue; }
            if (d->get_type() == node_type::generic_instance_decl) {
                asked_here(*d);
            } else {
                stamp_instance(*d, *definition, request.name, simple, request.remade);
                note_instance_needs(self, decls, *d, *definition, request);
            }
            made.push_back(std::move(d));
        }
        request.expanded = true;
        request.file = file;
        // the generic's file under the stamp its text was loaded with; text the host supplied (execute_file_source) was never
        // loaded here, so its file is stamped as it stands now
        closure_stamp origin{file, definition->file_mtime, definition->file_size, definition->file_identity, true};
        if (!definition->file_stamped && !file.empty() && file != "<script>") { (void)stat_mtime_size(file, origin.mtime, origin.size); }
        files.push_back(std::move(origin));
        note_instance(std::string(request.name), generic, request.arguments);
        keep_instance_shape(*definition);
    }
    // the shape of a function's or a method's definition an instance was made from, by its stamp (instance_shapes_)
    void keep_instance_shape(const detail::generic_definition& definition) {
        if (definition.kind == detail::generic_kind::class_type || instance_shapes_.count(definition.stamp)) { return; }
        auto shape = std::make_shared<detail::generic_definition>(definition);
        shape->tokens = {};
        for (auto& parameter : shape->parameters) { parameter.bound = {}; }
        instance_shapes_.emplace(definition.stamp, std::move(shape));
    }
    // A loaded unit's instance (a saved bite's, a cached unit's) was made where the engine did not see it: its request names
    // the stamp of the definition it was made from, which the unit itself declares or the engine holds
    void note_loaded_instance(const std::vector<declaration_ptr>& decls, const generic_instance_decl& request) {
        if (!generic_instances_.count(std::string(request.name))) { note_instance(std::string(request.name), std::string(request.generic), request.arguments); }
        if (request.stamp == 0 || instance_shapes_.count(request.stamp)) { return; }
        std::vector<detail::generic_definition_ptr> declared;
        collect_generics(decls, declared);
        if (const auto held = generics_.find(std::string(request.generic)); held != generics_.end()) { declared.insert(declared.end(), held->second.begin(), held->second.end()); }
        const auto made_from = std::find_if(declared.begin(), declared.end(), [&](const detail::generic_definition_ptr& g) { return g->stamp == request.stamp; });
        if (made_from != declared.end()) { keep_instance_shape(**made_from); }
    }

    // The request a unit only makes again (generic_instance_decl::remade) that `request` is, or was asked for by; null for one
    // the unit's own text asked for
    static generic_instance_decl* remade_root(const generic_request_index& requests, generic_instance_decl* request) {
        for (size_t levels = 0; request && levels <= detail::k_generic_depth_limit; ++levels) {
            if (request->remade) { return request; }
            const auto outer = request->within.empty() ? requests.end() : requests.find(request->asker());
            request = outer != requests.end() ? outer->second : nullptr;
        }
        return nullptr;
    }
    static generic_request_index index_requests(const std::vector<declaration_ptr>& decls) {
        generic_request_index requests;
        for (const auto& d : decls) {
            if (d && d->get_type() == node_type::generic_instance_decl) { requests.emplace(static_cast<generic_instance_decl*>(d.get())->id(), static_cast<generic_instance_decl*>(d.get())); }
        }
        return requests;
    }
    // The unit's own text (at `at`, in the instance `within`) names an instance the unit was only making again: the instance
    // is the unit's from here, asked for there. True when it was not the unit's already.
    static bool claim_instance(const generic_request_index& requests, generic_instance_decl& standing, const source_location& at, const detail::generic_instance_id& within) {
        if (!remade_root(requests, &standing)) { return false; }
        if (const auto asker = requests.find(within); !within.name.empty() && asker != requests.end() && remade_root(requests, asker->second)) { return false; }
        standing.remade = false;
        standing.location = at;
        standing.within = within.name;
        standing.within_stamp = within.stamp;
        return true;
    }

    // A unit that declares a generic again makes again every instance of it the engine holds, at that declaration, whatever
    // the unit's text names (docs/site/guide/21-generics.html "Declaring it again"): each is a request the unit did not write,
    // flagged remade, made from the unit's definition like any other and declared as that definition's declaration runs (the
    // linker in class_registry.cpp). An instance is held when a class, a method or a function is declared under its name from
    // another stamp; a function's and a method's also when that stamp's definition has the shape of the unit's (another shape
    // is another overload, whose instance of the name is its own). `kept` are the instances the unit's declarations cannot
    // make: none is asked for again, and a class the unit declares under a generic class's name adds that generic's instances
    // to them. True when a request was added.
    bool note_remade_instances(engine& self, std::vector<declaration_ptr>& decls, std::vector<detail::generic_kept_instance>& kept) {
        if (instances_of_.empty()) { return false; }
        const auto given_up = [&](const std::string& name, uint64_t stamp) {
            return std::any_of(kept.begin(), kept.end(), [&](const detail::generic_kept_instance& k) { return k.name == name && k.stamp == stamp; });
        };
        std::vector<const class_decl*> plain;
        collect_plain_classes(decls, plain);
        for (const class_decl* c : plain) {
            const auto made = instances_of_.find(std::string(c->name));
            if (made == instances_of_.end()) { continue; }
            for (const std::string& name : made->second) {
                const auto held = self.get_class_definition(name);
                if (!held || held->generic_stamp() == 0 || given_up(name, 0)) { continue; }
                kept.push_back({name, std::string(c->name), detail::no_type_arguments_text(c->name, detail::plain_type_kind::script_class), c->location});
            }
        }
        std::vector<detail::generic_definition_ptr> declared;
        collect_generics(decls, declared);
        bool added = false;
        generic_request_index requests;   // the unit's requests, read once a generic it declares has instances
        bool indexed = false;
        for (const auto& definition : declared) {
            const std::string generic = definition->qualified_name();
            const auto made = instances_of_.find(generic);
            if (made == instances_of_.end()) { continue; }
            const uint64_t asked = detail::generic_instance_stamp(*definition);
            if (!indexed) {
                requests = index_requests(decls);
                indexed = true;
            }
            for (const std::string& name : made->second) {
                if (given_up(name, asked)) { continue; }
                if (requests.count(detail::generic_instance_id{name, asked}) != 0) { continue; }
                const std::vector<uint64_t> stamps = detail::declared_instance_stamps(self, name);
                const bool held = std::any_of(stamps.begin(), stamps.end(), [&](uint64_t stamp) {
                    if (stamp == definition->stamp) { return false; }
                    if (definition->kind == detail::generic_kind::class_type) { return true; }
                    const auto shape = instance_shapes_.find(stamp);
                    return shape == instance_shapes_.end() || same_generic_shape(*shape->second, *definition);
                });
                if (!held) { continue; }
                const auto [id, interned] = string_symbolizer_.intern_with_view(name);
                auto request = std::make_shared<generic_instance_decl>(definition->location, interned, id);
                request->generic = string_symbolizer_.intern_with_view(generic).second;
                request->stamp = asked;
                request->arguments = generic_instances_[name].arguments;
                request->definition = definition;
                request->remade = true;
                requests.emplace(request->id(), request.get());
                decls.push_back(std::move(request));   // behind the unit's own requests: an instance the unit's text names is the unit's
                added = true;
            }
        }
        return added;
    }
    // the stamp of the definition a made declaration came from (a class's, a function's, a method's), through its namespaces
    static const function_decl* made_function(const declaration& d) {
        switch (d.get_type()) {
            case node_type::function_decl:
                return static_cast<const function_decl*>(&d);
            case node_type::class_decl:
                for (const auto& m : static_cast<const class_decl&>(d).members) {
                    if (m.declaration && m.declaration->get_type() == node_type::function_decl) { return static_cast<const function_decl*>(m.declaration.get()); }
                }
                return nullptr;
            case node_type::namespace_decl:
                for (const auto& member : static_cast<const namespace_decl&>(d).declarations) {
                    if (!member) { continue; }
                    if (const function_decl* found = made_function(*member)) { return found; }
                }
                return nullptr;
            default:
                return nullptr;
        }
    }
    static uint64_t made_from_stamp(const declaration& d) {
        switch (d.get_type()) {
            case node_type::class_decl: {
                const auto& c = static_cast<const class_decl&>(d);
                if (c.instance_stamp != 0) { return c.instance_stamp; }
                if (!c.method_instances) { return 0; }
                for (const auto& m : c.members) {
                    if (m.declaration && m.declaration->get_type() == node_type::function_decl) { return static_cast<const function_decl&>(*m.declaration).instance_stamp; }
                }
                return 0;
            }
            case node_type::function_decl:
                return static_cast<const function_decl&>(d).instance_stamp;
            case node_type::namespace_decl:
                for (const auto& member : static_cast<const namespace_decl&>(d).declarations) {
                    if (!member) { continue; }
                    if (const uint64_t stamp = made_from_stamp(*member)) { return stamp; }
                }
                return 0;
            default:
                return 0;
        }
    }
    static const class_decl* method_instances_of(const declaration& d) {
        if (d.get_type() == node_type::class_decl) { return static_cast<const class_decl&>(d).method_instances ? static_cast<const class_decl*>(&d) : nullptr; }
        if (d.get_type() != node_type::namespace_decl) { return nullptr; }
        for (const auto& member : static_cast<const namespace_decl&>(d).declarations) {
            if (!member) { continue; }
            if (const class_decl* found = method_instances_of(*member)) { return found; }
        }
        return nullptr;
    }
    // A unit held past a change of the program's generics (a bite: one loaded from a save, or one made before a generic it
    // names was declared again) carries instances made from text the engine does not hold for the generic. Offered as the
    // unit starts, one would replace the class or the function live code uses with the text the bite was saved from. So
    // where one is not as the engine would make it, the unit's instances are made again from the declarations the unit and
    // the engine hold, as a unit parsed again makes its own. Each instance the unit's own text asked for is asked for
    // again: a class's of the declaration of its name, a function's or a method's of the definition it was made from, else
    // of the one declaration the engine holds that takes its type arguments (of several, the one that takes its value
    // parameters too). The unit's calls name the instance already, so no check asks again, and a call the declaration does
    // not take is the call's error. An instance only another instance's text asked for leaves: that text asks again where
    // it still names it. An instance no declaration makes fails the unit's check: a class's through its request asked
    // again, a function's or a method's through its request, which stays and says so. An instance the unit only makes
    // again (generic_instance_decl::remade) leaves with what its text asked for: the check that follows makes again what
    // the engine holds of the generics the unit declares (note_remade_instances), as a parse of the unit's text does, so
    // what such an instance is built on is asked for by its own text. True when the unit changed.
    bool withdraw_stale_instances(std::vector<declaration_ptr>& decls) {
        const generic_request_index requests = index_requests(decls);
        if (requests.empty()) { return false; }
        std::vector<detail::generic_definition_ptr> own;
        collect_generics(decls, own);
        std::unordered_map<const generic_instance_decl*, uint64_t> made;   // each request's declarations, by the stamp they carry
        std::unordered_map<const generic_instance_decl*, size_t> taken;    // and, for a function's or a method's, its value parameters
        std::unordered_set<const generic_instance_decl*> methods;          // the requests of a method's instance
        for (const auto& d : decls) {
            if (!d || d->get_type() == node_type::generic_instance_decl) { continue; }
            const auto asked = requests.find(instance_of(*d));
            if (asked == requests.end()) { continue; }
            made.emplace(asked->second, made_from_stamp(*d));
            if (const function_decl* fn = made_function(*d)) { taken.emplace(asked->second, fn->parameters.size()); }
            if (method_instances_of(*d)) { methods.insert(asked->second); }
        }
        struct standing_instance {
            detail::generic_definition_ptr from;   // the definition that makes it here; none for a class's whose text is not held (its name finds one)
            std::string unmade;                    // a function's or a method's no declaration here makes: what its request says
            bool held = false;                     // the unit or the engine holds the text it was made from
        };
        std::unordered_map<const generic_instance_decl*, standing_instance> judged;
        bool remake = false;   // an instance is not as the engine would make it
        for (const auto& [id, request] : requests) {
            if (!request->expanded || request->remade) { continue; }
            const auto from = made.find(request);
            if (from == made.end() || from->second == 0) { continue; }
            const uint64_t stamp = from->second;
            standing_instance& instance = judged[request];
            const auto holds = [&](const std::vector<detail::generic_definition_ptr>& declared) {
                const auto same_text = std::find_if(declared.begin(), declared.end(), [&](const detail::generic_definition_ptr& g) { return g->stamp == stamp; });
                if (same_text == declared.end()) { return false; }
                instance.from = *same_text;
                instance.held = true;
                return true;
            };
            const std::string generic(request->generic);
            const auto gone = dropped_generics_.find(generic);   // a generic a file dropped stands for every unit
            const auto held = generics_.find(generic);
            if (holds(own) || (gone != dropped_generics_.end() && holds(gone->second)) || (held != generics_.end() && holds(held->second))) { continue; }
            remake = true;
            if (request->stamp == 0) { continue; }   // a class's: its name finds the declaration, or its request asked again says that none does
            detail::generic_definition_ptr sole, sole_fitting;
            size_t typed = 0, fitting = 0;
            const auto parameters = taken.find(request);
            const bool declared = held != generics_.end() && !held->second.empty();
            for (size_t i = 0; declared && i < held->second.size(); ++i) {
                const auto& g = held->second[i];
                if (g->kind == detail::generic_kind::class_type || g->parameters.size() != request->arguments.size()) { continue; }
                sole = g;
                ++typed;
                if (parameters == taken.end() || parameters->second < g->required_values() || parameters->second > g->values.size()) { continue; }
                sole_fitting = g;
                ++fitting;
            }
            if (typed == 1) {
                instance.from = std::move(sole);
            } else if (fitting == 1) {
                instance.from = std::move(sole_fitting);
            } else {
                const std::string kind = methods.count(request) != 0 ? "method" : "function";
                instance.unmade = "unknown " + kind + " '" + std::string(request->name) + "': " +
                                  (declared ? "no single generic " + kind + " '" + generic + "' takes its type arguments and parameters"
                                            : "no generic " + kind + " '" + generic + "' is declared");
            }
        }
        if (!remake) { return false; }
        std::unordered_set<const generic_instance_decl*> leaving, again;
        for (const auto& [id, request] : requests) {
            const auto instance = judged.find(request);
            if (remade_root(requests, request)) {
                leaving.insert(request);
            } else if (request->within.empty()) {
                if (instance != judged.end()) { again.insert(request); }
            } else if (const generic_instance_decl& root = request_root(requests, *request); root.within.empty() && judged.count(&root) != 0) {
                leaving.insert(request);
            } else if (instance != judged.end() && !instance->second.held) {   // its asker is no instance the unit makes again here
                again.insert(request);
            }
        }
        std::erase_if(decls, [&](const declaration_ptr& d) {   // the declarations first: each is found by its request
            if (!d || d->get_type() == node_type::generic_instance_decl) { return false; }
            const auto asked = requests.find(instance_of(*d));
            return asked != requests.end() && (leaving.count(asked->second) != 0 || again.count(asked->second) != 0);
        });
        std::erase_if(decls, [&](const declaration_ptr& d) {
            return d && d->get_type() == node_type::generic_instance_decl && leaving.count(static_cast<const generic_instance_decl*>(d.get())) != 0;
        });
        for (const auto& d : decls) {
            if (!d || d->get_type() != node_type::generic_instance_decl) { continue; }
            auto& request = static_cast<generic_instance_decl&>(*d);
            if (again.count(&request) == 0) { continue; }
            standing_instance& instance = judged[&request];
            request.expanded = false;
            request.unresolved = false;
            request.failures.clear();
            request.bounds.clear();
            request.needs.clear();
            request.file.clear();
            request.definition = std::move(instance.from);
            if (request.definition) { request.stamp = detail::generic_instance_stamp(*request.definition); }
            if (!instance.unmade.empty()) { request.failures.push_back({request.location, std::move(instance.unmade)}); }
        }
        return true;
    }
    // The unit declares again a generic (or declares a class under a generic class's name) the engine holds instances of:
    // its check has instances to make again or to warn of, whatever a loaded stamp says of its text
    bool remakes_instances(engine& self, const std::vector<declaration_ptr>& decls) {
        if (instances_of_.empty()) { return false; }
        std::vector<declaration_ptr> probe = decls;
        std::vector<detail::generic_kept_instance> kept;
        return note_remade_instances(self, probe, kept) || !kept.empty();
    }
    // An instance the unit only made again and its declaration cannot make leaves the unit: its request, its declarations and
    // the instances its text alone asked for. False when the unit's own text names it by now (its errors are the unit's).
    static bool drop_remade_instance(std::vector<declaration_ptr>& decls, const detail::generic_instance_id& instance) {
        const generic_request_index requests = index_requests(decls);
        const auto held = requests.find(instance);
        if (held == requests.end() || !held->second->remade) { return false; }
        std::erase_if(decls, [&](const declaration_ptr& d) {
            if (!d) { return false; }
            if (d->get_type() == node_type::generic_instance_decl) { return remade_root(requests, static_cast<generic_instance_decl*>(d.get())) == held->second; }
            const detail::generic_instance_id made = instance_of(*d);
            const auto asked = made.name.empty() ? requests.end() : requests.find(made);
            return asked != requests.end() && remade_root(requests, asked->second) == held->second;
        });
        return true;
    }

    // A unit's declarations as a saved bite carries them: less the instances the unit only made again
    // (generic_instance_decl::remade) and what their text alone asked for. Those rest on what the engine held when the unit
    // was checked, not on the unit: the engine that loads the bite makes again the instances it holds itself, as a unit
    // freshly checked there does (check_bite).
    static std::vector<declaration_ptr> carried_declarations(const std::vector<declaration_ptr>& decls) {
        const generic_request_index requests = index_requests(decls);
        std::vector<declaration_ptr> carried;
        carried.reserve(decls.size());
        for (const auto& d : decls) {
            generic_instance_decl* request = nullptr;
            if (d && d->get_type() == node_type::generic_instance_decl) {
                request = static_cast<generic_instance_decl*>(d.get());
            } else if (d) {
                const detail::generic_instance_id made = instance_of(*d);
                const auto asked = made.name.empty() ? requests.end() : requests.find(made);
                if (asked != requests.end()) { request = asked->second; }
            }
            if (!remade_root(requests, request)) { carried.push_back(d); }
        }
        return carried;
    }

    // Every request of the unit that is not made yet, in order; an instance's own requests follow its request, ahead of its
    // declarations (a base's instance before the class that derives from it). True when the declarations changed.
    bool expand_generics(engine& self, std::vector<declaration_ptr>& decls, std::vector<closure_stamp>& files) {
        detail::load_phase_scope reporting(collector(), load_phase::generics);
        bool changed = false;
        generic_request_index requests = index_requests(decls);   // every request there is, whatever its place: an instance's chain of askers reads it
        for (size_t i = 0; i < decls.size(); ++i) {
            if (!decls[i] || decls[i]->get_type() != node_type::generic_instance_decl) { continue; }
            auto* request = static_cast<generic_instance_decl*>(decls[i].get());
            if (generic_instance_decl* standing = requests.emplace(request->id(), request).first->second; standing != request) {   // the unit asks for an instance once: the earliest request stands
                claim_instance(requests, *standing, request->location, request->asker());
                decls.erase(decls.begin() + static_cast<std::ptrdiff_t>(i--));
                changed = true;
                continue;
            }
            if (request->expanded || (!request->failures.empty() && !request->unresolved)) {
                if (request->expanded) { note_loaded_instance(decls, *request); }
                continue;
            }
            generic_instance_decl& root = request_root(requests, *request);
            if (root.overgrown) { continue; }   // an instance of that use passed a limit: its one error stands, and nothing more is made for it
            request->failures.clear();
            request->bounds.clear();
            request->unresolved = false;
            std::vector<declaration_ptr> made;
            instantiate_generic(self, decls, requests, *request, root, made, files);
            decls.insert(decls.begin() + static_cast<std::ptrdiff_t>(i) + 1, made.begin(), made.end());
            changed = true;
        }
        // the unit's requests and instances stand ahead of its own declarations, in the order asked: running them is the unit
        // offering its instances as it starts (the linker in class_registry.cpp declares each when all it is built on is)
        const auto instance_node = [](const declaration_ptr& d) { return d && (d->get_type() == node_type::generic_instance_decl || !instance_of(*d).name.empty()); };
        if (!std::is_partitioned(decls.begin(), decls.end(), instance_node)) {
            std::stable_partition(decls.begin(), decls.end(), instance_node);
            changed = true;
        }
        return changed;
    }

    static detail::generic_instance_id instance_of_impl(const declaration& d) {
        const auto function_instance = [](const function_decl& f) { return f.instance_stamp != 0 ? detail::generic_instance_id{f.instance_name, f.instance_stamp} : detail::generic_instance_id{}; };
        switch (d.get_type()) {
            case node_type::class_decl: {
                const auto& c = static_cast<const class_decl&>(d);
                if (c.instance_stamp != 0) { return {c.name, 0}; }
                if (!c.method_instances) { return {}; }
                for (const auto& m : c.members) {
                    if (m.declaration && m.declaration->get_type() == node_type::function_decl) { return function_instance(static_cast<const function_decl&>(*m.declaration)); }
                }
                return {};
            }
            case node_type::function_decl:
                return function_instance(static_cast<const function_decl&>(d));
            case node_type::namespace_decl:
                for (const auto& member : static_cast<const namespace_decl&>(d).declarations) {
                    if (!member) { continue; }
                    if (const detail::generic_instance_id found = instance_of_impl(*member); !found.name.empty()) { return found; }
                }
                return {};
            default:
                return {};
        }
    }
    // An instance a check found the unit to need: a request among the unit's others. No place is computed for it: the unit
    // offers every instance as it starts, and the linker declares each the moment all it is built on is declared.
    bool request_instance(std::vector<declaration_ptr>& decls, detail::generic_request& asked) {
        const uint64_t stamp = asked.definition ? detail::generic_instance_stamp(*asked.definition) : 0;
        const detail::generic_instance_id within{asked.within.empty() ? std::string_view() : string_symbolizer_.intern_with_view(asked.within).second, asked.within_stamp};
        for (const auto& d : decls) {
            if (d && d->get_type() == node_type::generic_instance_decl && static_cast<const generic_instance_decl*>(d.get())->id() == detail::generic_instance_id{asked.name, stamp}) {
                auto& standing = static_cast<generic_instance_decl&>(*d);
                if (claim_instance(index_requests(decls), standing, asked.at, within)) { return true; }
                // the unit's own text asks for an instance only an instance's text had asked for: it is the unit's own from
                // here, and stays when that instance is made again (withdraw_stale_instances)
                if (within.name.empty() && !standing.within.empty()) {
                    standing.location = asked.at;
                    standing.within = {};
                    standing.within_stamp = 0;
                }
                return false;
            }
        }
        const auto [id, name] = string_symbolizer_.intern_with_view(asked.name);
        auto request = std::make_shared<generic_instance_decl>(asked.at, name, id);
        request->generic = string_symbolizer_.intern_with_view(asked.generic).second;
        request->stamp = stamp;
        request->arguments = std::move(asked.arguments);
        request->within = within.name;
        request->within_stamp = within.stamp;
        request->definition = std::move(asked.definition);
        decls.insert(decls.begin(), std::move(request));
        return true;
    }

    // A unit's check with its generics: the instances its text names are declared, then each check's requests (a call's given or
    // deduced type arguments, a generic method's receiver), until a check asks for nothing new. `view` answers what to check:
    // the declarations, with a reload hook after them.
    template <typename View>
    check_report check_expanding(engine& self, std::vector<declaration_ptr>& declarations, View&& view, detail::check_options o,
                                 std::vector<closure_stamp>& files, bool& changed, const std::vector<std::string>* extra_globals = nullptr) {
        changed = expand_generics(self, declarations, files);
        std::vector<detail::generic_kept_instance> kept;   // what the unit's declarations cannot make again: the check warns of each
        const auto remake = [&] {   // a class made again declares its generic methods again: until nothing more is held
            while (note_remade_instances(self, declarations, kept)) {
                expand_generics(self, declarations, files);
                changed = true;
            }
        };
        remake();
        o.kept_instances = &kept;
        for (int round = 0;; ++round) {
            std::vector<detail::generic_request> asked;
            std::vector<detail::generic_kept_instance> failed;
            o.generic_requests = &asked;
            o.remade_failures = &failed;
            ++check_walks_;
            check_report report = detail::run_static_check(self, view(), extra_globals, o);
            bool moved = false;
            if (round < 1024) { for (auto& request : asked) { moved = request_instance(declarations, request) || moved; } }
            for (auto& failure : failed) {   // the first error in each: the instance leaves the unit and keeps the declaration it has
                if (!drop_remade_instance(declarations, {failure.name, failure.stamp})) { continue; }
                kept.push_back(std::move(failure));
                moved = true;
            }
            if (!moved) { return report; }
            expand_generics(self, declarations, files);
            remake();
            changed = true;
        }
    }
    // the files an entry's instances were made from stand beside its spliced includes, each under the stamp and the identity
    // the text it was made from was loaded with: a change re-parses the entry. Text no file's identity stands for (the
    // host's, a script's) is nothing the entry's cache file can record.
    void stamp_generic_files(script_cache_entry& entry, const std::vector<closure_stamp>& files) {
        for (const auto& made_from : files) {
            const std::string& f = made_from.path;
            if (f != entry.source_path && made_from.text && made_from.identity.size == 0) { entry.outside_generics = true; }
            if (f.empty() || f == "<script>") { continue; }
            if (f == entry.source_path || std::any_of(entry.spliced_stamps.begin(), entry.spliced_stamps.end(), [&](const closure_stamp& s) { return s.path == f && s.text == made_from.text; })) { continue; }
            entry.spliced_stamps.push_back(made_from);
        }
    }
    // The stamp an entry's text was loaded with, and that text's identity, reach the generics it declares: an instance made
    // from one is stamped with them (null: the host supplied the text)
    void note_text_stamp(script_cache_entry& entry, const detail::text_stamp* loaded_under, std::string_view source) {
        entry.loaded_under = loaded_under ? *loaded_under : detail::text_stamp{};
        if (!entry.source_path.empty() && entry.source_path != "<script>") { pooled_text_stamps_[entry.source_path] = entry.loaded_under; }
        if (!entry.generics_gathered) {
            entry.generics_gathered = true;
            collect_generics(entry.declarations, entry.generics);
        }
        for (const auto& g : entry.generics) {
            g->file_stamped = loaded_under && loaded_under->stamped;
            g->file_mtime = g->file_stamped ? loaded_under->mtime : 0;
            g->file_size = g->file_stamped ? loaded_under->size : 0;
            g->file_identity = g->file_stamped ? identity_of(entry, source) : detail::jaibite_source_identity{};
        }
    }

    struct closure_unit {
        std::string path;   // resolved spelling: the key the unit later executes under
        std::string source;
        std::shared_ptr<script_cache_entry> entry;
        bool pending = false;   // a loaded module read from other text than it runs from (pending_text)
    };
    struct program_pools;
    std::unordered_set<std::string> reload_group_;   // the modules a reload is deciding now: what it pools is its own to keep or put back
    // The root's closure findings, republished by every checked_report: the strict throw
    // text and the diagnostics folded into the caller-visible report.
    std::string program_check_listing_;
    std::vector<check_diagnostic> program_check_diags_;
    // The load a root's gather is checking (null outside one) and each unit's place in its run, worked out when a unit's check first
    // asks (check_options::unit_run_chain): a load in which no two units define one function never orders its units
    struct load_order {
        engine& self;
        implementation& impl;
        const script_cache_entry& root;
        const std::vector<closure_unit>& closure;
        bool ordered = false;
    };
    load_order* load_order_ = nullptr;
    std::unordered_map<std::string, std::vector<std::pair<size_t, size_t>>> load_run_chains_;
    static const std::vector<std::pair<size_t, size_t>>* unit_run_chain(void* a_load, const std::string& a_unit) {
        load_order& load = *static_cast<load_order*>(a_load);
        if (!load.ordered) {
            load.ordered = true;
            load.impl.order_load_units(load.self, load.root.declarations, load.root.source_path, {}, load.closure);
        }
        const auto found = load.impl.load_run_chains_.find(a_unit);
        return found == load.impl.load_run_chains_.end() ? nullptr : &found->second;
    }
    std::string program_parse_failures_;
    // Host functions' declared results (engine::host_function_result): jai_invalid_type = void, jai_null_type = unknown or disagreeing;
    // an object result's class where the host names it (register_host_object_result), with the arity of its overload: the name's
    // other overloads may return something else
    struct host_result {
        script_value_type kind = script_value_type::jai_null_type;
        type_info_ptr object;
        size_t object_arity = 0;
    };
    std::unordered_map<std::string, host_result> host_results_;
    // Side table for custom cross-engine host cloners (empty unless registered, e.g. jai_spider::database; 0 bytes on class_definition)
    std::unordered_map<const class_definition*, class_definition::engine_clone_function> class_clone_functions_;
    // What each host-registered name's cell held after its last registration, with the name's result (engine::host_result_binding)
    struct host_result_row {
        script_value value{std::monostate{}, nullptr};   // pins the node: a freed function's address never matches later
        const void* identity = nullptr;
        script_value_type result = script_value_type::jai_null_type;
    };
    std::unordered_map<uint64_t, host_result_row> host_result_rows_;
    // Constant arguments (engine::constant_argument): the rules in registration order (stable addresses), indexed by the key
    // a call spells ("name", ".member"), and the program's const texts by name
    struct constant_argument_entry {
        std::string callable;
        detail::constant_argument_rule rule;
    };
    std::deque<constant_argument_entry> constant_arguments_;
    detail::constant_rule_map constant_rule_index_;
    detail::constant_table program_constants_;

    void gather_constant_texts(const std::vector<declaration_ptr>& declarations) {
        detail::gather_constants(declarations, program_constants_, constant_rule_index_);
        detail::gather_constant_arguments(declarations, program_constants_, constant_rule_index_);
    }
    void gather_entry_constants(script_cache_entry& entry) {
        if (entry.constants_gathered) { return; }
        entry.constants_gathered = true;
        gather_constant_texts(entry.declarations);
    }

    static void top_unit_paths(const std::vector<declaration_ptr>& decls, std::vector<std::string>& out) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::import_decl) {
                auto* imp = static_cast<const import_decl*>(d.get());
                if (!imp->path_expr) { out.push_back(imp->path); }
            } else if (d->get_type() == node_type::include_decl) {
                auto* inc = static_cast<const include_decl*>(d.get());
                if (!inc->path_expr) { out.push_back(inc->path); }
            }
        }
    }
    // What a unit's own text imports below its top level. An instance it holds adds nothing: its imports are its generic's,
    // gathered with the file that declares it and looked up from that file's folder
    static std::vector<std::string> nested_unit_paths(const std::vector<declaration_ptr>& decls) {
        std::vector<std::string> result;
        detail::collect_unit_imports(std::vector<declaration_ptr>(text_start(decls), decls.end()), result);
        return result;
    }
    static void literal_unit_paths(const std::vector<declaration_ptr>& decls, std::vector<std::string>& out) {
        top_unit_paths(decls, out);
        const std::vector<std::string> nested = nested_unit_paths(decls);
        out.insert(out.end(), nested.begin(), nested.end());
    }
    // An entry's, in the same order: its text never changes and is walked once
    static void literal_unit_paths(script_cache_entry& entry, std::vector<std::string>& out) {
        if (!entry.nested_imports) { entry.nested_imports = nested_unit_paths(entry.declarations); }
        top_unit_paths(entry.declarations, out);
        out.insert(out.end(), entry.nested_imports->begin(), entry.nested_imports->end());
    }

    // A unit's reload hook leaves its program: the parser checked its shape; it checks and runs under an unspellable name
    std::shared_ptr<function_decl> take_reload_hook(std::vector<declaration_ptr>& decls) {
        for (auto it = decls.begin(); it != decls.end(); ++it) {
            if (!*it || (*it)->get_type() != node_type::function_decl) { continue; }
            auto f = std::static_pointer_cast<function_decl>(*it);
            if (f->name != "hot_reload_migrate" && f->name != k_reload_hook_name) { continue; }
            decls.erase(it);
            f->name_id = string_symbolizer_.intern(k_reload_hook_name);
            f->name = string_symbolizer_.get_string(f->name_id);
            return f;
        }
        return nullptr;
    }
    static constexpr std::string_view k_reload_hook_name = "<hot_reload_migrate>";
    void adopt_reload_hook(script_cache_entry& entry, std::shared_ptr<function_decl> hook) {
        entry.reload_hook = std::move(hook);
        entry.check_declarations.clear();
        if (!entry.reload_hook) { return; }
        entry.check_declarations = entry.declarations;
        entry.check_declarations.push_back(entry.reload_hook);
    }
    static const std::vector<declaration_ptr>& checked_declarations(const script_cache_entry& entry) {
        return entry.reload_hook ? entry.check_declarations : entry.declarations;
    }

    // The parse-cache entry for (sourcePath, content): a hit, a fresh jaibite cache file, or a
    // fresh parse stored under that key. Throws parse_error. cacheFile/cacheFresh tell the
    // caller whether to rewrite the cache afterwards. The text of a file an include runs in a block (`included_as`, the path
    // written there) is another parse, whose enums are the block's: it has an entry of its own and no cache file.
    std::shared_ptr<script_cache_entry> acquire_entry(engine& self, const std::string& content, const std::string& sourcePath,
                                                      std::filesystem::path& cacheFile, bool& cacheFresh, const std::string& included_as = {},
                                                      detail::include_place place = {}) {
        detail::load_collector* report = collector();
        detail::load_phase_scope reporting(report, sourcePath, load_phase::other);
        if (report) { report->row(report->row_of(sourcePath)).source_bytes = content.size(); }
        cacheFile.clear();
        cacheFresh = false;
        std::filesystem::path shipped;   // with a cache directory set, the .cache beside the source is read, never written
        if (jaibite_cache_enabled && included_as.empty() && sourcePath != "<script>" && self.is_enabled(permissions::filesystem)) {
            cacheFile = jaibite_cache_file(sourcePath);
            if (!cacheFile.empty() && !jaibite_cache_directory_.empty()) { shipped = jaibite_beside_file(sourcePath); }
        }
        if (report && cacheFile.empty()) { report->note_cache(sourcePath, load_cache::not_cacheable, included_as.empty() ? no_cache_reason(self, sourcePath) : "included in a block"); }
        const std::string key = included_as.empty() ? sourcePath : sourcePath + '\n';   // no path holds a line break
        auto cached = find_cached_script(key, content, place);
        std::optional<detail::jaibite_source_identity> identity;
        if (cached) {
            if (report && !cacheFile.empty()) { report->note_cache(sourcePath, load_cache::memory, ""); }
            detail::load_phase_scope comparing(report, load_phase::freshness);
            cacheFresh = !cacheFile.empty() && (cache_holds(self, *cached, cacheFile, content) || (!shipped.empty() && cache_holds(self, *cached, shipped, content)));
        } else if (!cacheFile.empty()) {
            // a cache loads only when it records this exact source; anything else parses below and is rewritten
            cached = try_load_jaibite_entry(self, cacheFile, sourcePath, content, identity);
            if (!cached && !shipped.empty()) { cached = try_load_jaibite_entry(self, shipped, sourcePath, content, identity); }
            cacheFresh = cached != nullptr;
        }
        if (!cached) {
            lexer lex(content, &string_symbolizer_, sourcePath);
            auto tokens = [&] {
                detail::load_phase_scope timed(report, load_phase::lex);
                return lex.tokenize();
            }();
            parser prs(tokens, &string_symbolizer_, &self, registeredTemplateTypes);
            prs.source_text(content);
            prs.stands_in_block(included_as, place.around.get());
            prs.less_provisional(!settle_parses_);
            auto parse_result = [&] {
                detail::load_phase_scope timed(report, load_phase::parse);
                return prs.parse();
            }();
            if (!parse_result) {
                for (const auto& f : prs.spliced_files()) { note_closure_file(f.path, true, f.mtime, f.size); }
                if (!prs.unsettled_file().empty()) { note_closure_file(prs.unsettled_file(), false, 0, 0); }
                refuse_unsettled(prs);
                throw parse_error(self.format_error(parse_result));
            }
            auto decls = std::move(parse_result.value());
            auto hook = take_reload_hook(decls);
            cached = store_cached_script(key, content, std::move(decls));
            cached->source_path = sourcePath;
            cached->included_as = included_as;
            adopt_reload_hook(*cached, std::move(hook));
            stamp_spliced(*cached, prs.spliced_files());
            note_parse_context(*cached, prs);
            if (identity) { cached->identity = *identity; cached->identity_known = true; }
        }
        if (cached->checked) { place.names = std::move(cached->place.names); }
        cached->place = std::move(place);
        if (debugger_) { debugger_->note_source(sourcePath, &cached->declarations); }
        return cached;
    }

    // Why a unit keeps no cache file whatever its text: an instance it only makes again or one made from a generic no file's
    // identity stands for, or a literal untrusted template (judged against the engine's untrusted folders at every parse)
    static const char* uncacheable(const script_cache_entry& entry) {
        if (entry.outside_generics) { return "another file's generics"; }
        for (const auto& file : entry.spliced_stamps) { if (file.identity.size == 0) { return "untrusted templates"; } }
        return nullptr;
    }
    // Why a source has no cache file to look at (the load report)
    const char* no_cache_reason(const engine& self, const std::string& sourcePath) const {
        if (sourcePath == "<script>") { return "source text"; }
        if (!jaibite_cache_enabled) { return "cache off"; }
        if (!self.is_enabled(permissions::filesystem)) { return "filesystem off"; }
        return "no cache path";
    }
    // What became of a unit's cache file once its check passed; the unit's reason for keeping none outranks how it was found
    void note_cache_write(detail::load_collector& report, const script_cache_entry& entry, const std::string& sourcePath,
                          const std::filesystem::path& cacheFile, bool wanted) {
        load_report_row& row = report.row(report.row_of(sourcePath));
        if (const char* why = uncacheable(entry)) {
            report.note_cache(sourcePath, load_cache::not_cacheable, why);
            row.cache_write = why;
        } else if (!wanted) {
            if (row.cache_write.empty()) { row.cache_write = "up to date"; }
        } else if (entry.cache_write_failed == cacheFile) {
            row.cache_write = "failed";
        } else {
            row.cache_write = "written";
            if (row.cache_bytes == 0) { row.cache_bytes = entry.cache_size; }
        }
    }

    static void note_parse_failure(const parse_error& e, std::string& parse_failures) {
        std::string_view listing = e.what();
        constexpr std::string_view k_header = "parse failed:\n";
        if (listing.substr(0, k_header.size()) == k_header) { listing.remove_prefix(k_header.size()); }   // the program's own header leads them all
        parse_failures += listing;
        if (parse_failures.empty() || parse_failures.back() != '\n') { parse_failures += '\n'; }
    }

    // A unit parsed before the pools held a namespace class it names bare read that name unqualified: it parses again once its
    // program is pooled, and pools what the new parse declares (the classes a unit declares do not depend on the answer, so one
    // pass over a program settles it). True when the entry was replaced; throws parse_error.
    bool reparse_if_moved(engine& self, std::shared_ptr<script_cache_entry>& held, const std::string& source) {
        struct settling { bool& slot; bool saved; ~settling() { slot = saved; } } settle{settle_parses_, settle_parses_};
        settle_parses_ = true;
        if (!parse_moved(*held)) { return false; }
        const std::string path = held->source_path;
        detail::load_collector* report = collector();
        detail::load_phase_scope reporting(report, path, load_phase::reparse);
        detail::load_reparse_scope reparsing(report);
        const detail::text_stamp loaded_under = held->loaded_under;   // the same text, parsed again: no file is read for it
        std::filesystem::path cacheFile;
        bool cacheFresh = false;
        held = acquire_entry(self, source, path, cacheFile, cacheFresh, std::string(held->included_as), {held->place.in, held->place.program, held->place.around, {}});
        note_text_stamp(*held, loaded_under.stamped ? &loaded_under : nullptr, source);
        pool_unit(held->declarations, path, unit_key(*held, source));
        return true;
    }

    // Depth-first in source order; a unit the runtime cannot resolve or read is skipped here
    // and reported by the runtime exactly as before, when it executes. A unit that fails to
    // parse is collected in parse_failures (its text, path and position included). Every
    // resolved unit leaves the stamp its text was loaded with. A unit that never read whole
    // keeps the declarations the program has for it and leaves a zero stamp, so the next
    // gather is due; one the program never loaded ends the gather (source_unsettled): no
    // check stands on a text nobody read.
    void collect_closure_units(engine& self, const std::vector<std::string>& paths, std::unordered_set<std::string>& visited,
                               std::vector<closure_unit>& out, std::vector<closure_stamp>& stamps, const std::string& from_file,
                               std::string& parse_failures, std::shared_ptr<program_pools>& before_pending) {
        detail::load_phase_scope reporting(collector(), detail::load_collector::k_no_file, load_phase::import_bookkeeping);
        for (const auto& path : paths) {
            closure_unit unit;
            try {
                auto resolved = resolve_include_path(path, &self, from_file);
                if (!resolved || !visited.insert(resolved.value()).second) { continue; }
                unit.path = std::move(resolved.value());
                detail::loaded_source loaded = load_source(unit.path, detail::source_mode::text);
                if (loaded.status == detail::loaded_source::state::unsettled) {
                    if (!pooled_unit_keys_.count(unit.path)) { throw detail::source_unsettled(unit.path); }
                    stamps.push_back({unit.path, 0, 0});
                    continue;
                }
                stamps.push_back({unit.path, loaded.stamp.mtime, loaded.stamp.size});
                if (loaded.status == detail::loaded_source::state::missing) { continue; }
                unit.source = std::move(loaded.text);
                std::filesystem::path cacheFile;
                bool cacheFresh = false;
                unit.entry = acquire_entry(self, unit.source, unit.path, cacheFile, cacheFresh);
                note_text_stamp(*unit.entry, &loaded.stamp, unit.source);
            } catch (const detail::source_unsettled&) {
                throw;
            } catch (const parse_error& e) {
                note_parse_failure(e, parse_failures);
                continue;
            } catch (...) {
                continue;
            }
            std::vector<std::string> nested;
            literal_unit_paths(*unit.entry, nested);
            unit.pending = pending_text(unit);
            if (unit.pending && !before_pending) { before_pending = saved_pools(); }
            pool_unit(unit.entry->declarations, unit.path, unit_key(*unit.entry, unit.source));
            std::string unit_path = unit.path;
            out.push_back(std::move(unit));
            collect_closure_units(self, nested, visited, out, stamps, unit_path, parse_failures, before_pending);
        }
    }

    // A gather is due once per surface epoch, then whenever a unit's stamp moved or the
    // program is failing - a fix in any file, or a missing file appearing, is seen on the
    // next run without waiting for the epoch.
    bool closure_due(const script_cache_entry& entry) const {
        if (entry.closure_epoch != check_surface_epoch_) { return true; }
        if (!entry.closure_root) { return false; }
        const bool filesystem_allowed = permissions_.contains(detail::permission_id(permissions::filesystem));
        if (entry.closure_filesystem != filesystem_allowed) { return true; }
        if (!filesystem_allowed) { return false; }
        if (!entry.closure_listing.empty() || !entry.closure_parse_failures.empty() || entry.check_result.has_errors()) { return true; }
        for (const auto& s : entry.closure_stamps) {
            uint64_t mtime = 0, size = 0;
            stat_mtime_size(s.path, mtime, size);
            if (mtime != s.mtime || size != s.size) { return true; }
        }
        return false;
    }

    // A proof-only walk over an entry (diagnostics off): the program's globals type here, and a class-typed one waits for its class
    // (entry.proofs_deferred; restamp_deferred after an import completes)
    void stamp_proofs(engine& self, script_cache_entry& entry, const_undo_log* const_undo = nullptr, bool a_ran = true) {
        detail::load_phase_scope reporting(collector(), entry.source_path, load_phase::proofs);
        detail::check_options o = program_check_options(type_proofs_ ? detail::check_options::proofs_t::stamp : detail::check_options::proofs_t::clear);
        o.const_undo = const_undo;
        o.unit_ran = a_ran;
        o.diagnostics = false;
        o.stats = &last_proof_stats_;
        entry.deferred_classes.clear();
        o.deferred_classes = &entry.deferred_classes;
        o.place = entry.place.given() ? &entry.place : nullptr;
        detail::run_static_check(self, checked_declarations(entry), nullptr, o);
        entry.proofs_deferred = type_proofs_ && !entry.deferred_classes.empty();
    }
    bool class_defined_now(engine& self, const std::string& name) { return self.get_class_definition(name) || self.get_class_registry().find_script_class(name); }
    bool proofs_moved_ = false;   // some loaded unit's proofs wait for a reload's modules to run (script_cache_entry::proofs_moved)
    // a reload moves declarations the other units' proofs were stamped by (a program function's result, the inliner's decl)
    void move_proofs(const std::unordered_set<uint32_t>& rerunning) {
        for (auto& [unit, loaded] : loaded_units_) { if (!rerunning.count(unit) && loaded.entry) { loaded.entry->proofs_moved = true; } }
        proofs_moved_ = true;
    }
    // every unit that ran judged again under the marks and declarations as they stand, each name read as the unit's last run reads it
    void restamp_loaded(engine& self, const_undo_log* const_undo) {
        std::unordered_set<const script_cache_entry*> stamped;
        struct unit_scope { string_symbolizer& s; unit_stamp prev; ~unit_scope() { s.set_current_unit(prev); } } back{ string_symbolizer_, string_symbolizer_.current_unit() };
        auto restamp = [&](script_cache_entry& entry, unit_stamp unit) {
            if (!stamped.insert(&entry).second) { return; }
            string_symbolizer_.set_current_unit(unit);
            lowering_view(self, checked_declarations(entry), entry.lowering);
            stamp_proofs(self, entry, const_undo);
        };
        for (auto& [unit, loaded] : loaded_units_) { if (loaded.entry) { restamp(*loaded.entry, {unit, unit_runs_[unit].last}); } }
        for (const running_unit& running : running_declarations_) {   // a running string that declares nothing lasting is no loaded unit
            if (script_cache_entry* entry = entry_declaring(running.declarations)) { restamp(*entry, running.unit); }
        }
    }
    script_cache_entry* entry_declaring(const std::vector<declaration_ptr>* declarations) {
        for (auto& node : script_cache) { if (node.entry && &node.entry->declarations == declarations) { return node.entry.get(); } }
        for (auto& [key, entry] : literal_script_cache) { if (entry && &entry->declarations == declarations) { return entry.get(); } }
        return nullptr;
    }
    // the program chunks the units' runs compiled, dropped so a unit run again compiles from its stamps as they stand (a running one stays)
    void drop_compiled_programs() {
        auto running = [&](const script_cache_entry& e) { return std::any_of(running_declarations_.begin(), running_declarations_.end(), [&](const running_unit& r) { return r.declarations == &e.declarations; }); };
        for (auto& node : script_cache) {
            if (node.entry && !running(*node.entry)) { node.entry->compiled.reset(); node.entry->textual_compiled.clear(); }
        }
        for (auto& [key, entry] : literal_script_cache) {
            if (entry && !running(*entry)) { entry->compiled.reset(); entry->textual_compiled.clear(); }
        }
    }
    // A unit whose proofs wait for classes is walked again after a nested import once every class it waits for is defined, and
    // after an outermost import once any is: each class an import chain defines would otherwise walk it again
    void restamp_deferred(engine& self, bool outermost) {
        if (!type_proofs_) { return; }
        const auto due = [&](const script_cache_entry& entry) {
            if (!entry.proofs_deferred) { return false; }
            const auto defined = [&](const std::string& name) { return class_defined_now(self, name); };
            return outermost ? std::any_of(entry.deferred_classes.begin(), entry.deferred_classes.end(), defined)
                             : std::all_of(entry.deferred_classes.begin(), entry.deferred_classes.end(), defined);
        };
        for (auto& node : script_cache) { if (node.entry && due(*node.entry)) { stamp_proofs(self, *node.entry); } }
        for (auto& [key, entry] : literal_script_cache) { if (entry && due(*entry)) { stamp_proofs(self, *entry); } }
        if (!proofs_moved_) { return; }
        proofs_moved_ = false;
        for (auto& [unit, loaded] : loaded_units_) {
            if (loaded.entry && loaded.entry->proofs_moved) {
                loaded.entry->proofs_moved = false;
                lowering_view(self, checked_declarations(*loaded.entry), loaded.entry->lowering);
                stamp_proofs(self, *loaded.entry);
            }
        }
    }

    // One entry's check: diagnostics when wanted (and stale), proofs whenever the entry's
    // stamps disagree with the switch/surface epoch (stamp on, clear off). A trusted
    // jaibite entry (checked, epoch current) never re-collects diagnostics; its proofs
    // still stamp.
    // The lowering runs where it pays: the vm's typed rows and cells run component slots at the float-local floor, while the
    // interpreter's per-node dispatch makes a scalarized vector slower than the boxed kernel (an explicit setting wins)
    bool lowering_on() const { return !vm_reference_ && (aggregate_lowering_ < 0 ? current_backend_type == backend_type::vm : aggregate_lowering_ != 0); }

    // The view the backends run: the lowered bodies (built on first use) or the parsed ones
    void lowering_view(engine& self, const std::vector<declaration_ptr>& declarations, detail::aggregate_lowering_state& state) {
        if (lowering_on() && !state.built) {
            detail::build_aggregate_lowering(self, declarations, state);
            aggregate_lowered_locals_ += state.lowered_locals;
            aggregate_lowered_sites_ += state.sites.size() + state.late_sites;
        }
        detail::set_aggregate_view(state, lowering_on());
    }

    // the unit declares its instances now: what was built from its declarations is built again
    void adopt_expanded_instances(script_cache_entry& entry, const std::vector<closure_stamp>& generic_files) {
        entry.compiled.reset();
        if (entry.lowering.built) { entry.lowering = detail::aggregate_lowering_state{}; }
        stamp_generic_files(entry, generic_files);
        if (std::any_of(entry.declarations.begin(), entry.declarations.end(), [](const declaration_ptr& d) {
                return d && d->get_type() == node_type::generic_instance_decl && static_cast<const generic_instance_decl&>(*d).remade; })) {
            entry.outside_generics = true;
        }
        if (pooled_unit_keys_.count(entry.source_path) && detail::collect_unit_classes(entry.declarations, program_classes_)) { ++program_union_epoch_; }
    }

    // A block's enum is typed by its file's base name, so two files of one name in different folders would make one type of two
    // enums: refused where their members differ
    void refuse_shared_enums(script_cache_entry& entry) {
        detail::program_enum_map own;
        if (!detail::collect_block_enums(entry.declarations, entry.source_path, own) && block_enums_.empty()) { return; }
        const auto members = [&](const enum_decl& e) { return detail::structural_node_key(&e, string_symbolizer_); };
        for (const auto& [name, declared] : own) {
            const enum_decl& mine = *declared.begin()->second;
            const std::string& file = mine.location.filename;
            const enum_decl* other = nullptr;
            if (const auto held = block_enums_.find(name); held != block_enums_.end()) {
                for (const auto& [unit, e] : held->second) {
                    std::error_code none;
                    if (e->location.filename == file || (other && other->location.filename <= e->location.filename) || members(*e) == members(mine) ||
                        std::filesystem::equivalent(e->location.filename, file, none)) { continue; }
                    other = e.get();
                }
            }
            if (!other) { continue; }
            check_diagnostic refused{check_diagnostic::level::error, mine.location.line, mine.location.column, "enum '" + std::string(mine.written()) + "' of a block has the type '" + name +
                "', which a block of another file declares with other members: rename one of the two, or declare it in a namespace", other->location.line, other->location.column};
            if (file != entry.source_path) { refused.file = file; }
            refused.related_file = other->location.filename;
            entry.check_result.diagnostics.push_back(std::move(refused));
        }
        if (!entry.check_result.has_errors() && detail::collect_block_enums(entry.declarations, entry.source_path, block_enums_)) { ++program_union_epoch_; }
    }
    static bool same_diagnostic(const check_diagnostic& a, const check_diagnostic& b) { return a.line == b.line && a.column == b.column && a.message == b.message; }
    void check_entry(engine& self, script_cache_entry& entry, bool want_diagnostics) {
        detail::load_collector* report = collector();
        detail::load_phase_scope reporting(report, entry.source_path, load_phase::other);
        gather_entry_constants(entry);
        const uint64_t want_proof_epoch = type_proofs_ ? check_surface_epoch_ : UINT64_MAX;
        // a moved union re-derives a failing verdict (the names it lacked may be there now); a clean one breaking is a reload's
        // dependents check (check_group), and a gather re-derives its root
        // a unit that declares a generic again is checked against the instances the engine holds as it starts to run, which may
        // be more than its last check saw (a unit that ran since made one): it makes each again (note_remade_instances)
        const bool remakes = want_diagnostics && remakes_instances(self, entry.declarations);
        const bool need_check = want_diagnostics && (!entry.checked || entry.checked_epoch != check_surface_epoch_ || remakes ||
                                                     (entry.checked_union != program_union_epoch_ && entry.check_result.has_errors()));
        const bool need_proofs = entry.proof_epoch != want_proof_epoch || !entry.autos_typed ||
                                 (lowering_on() && !entry.lowering.built) || entry.lowering.lowered_view != lowering_on();
        const detail::include_place& place = entry.place;
        if (need_check && entry.stamp_loaded && !remakes && outside_key(self, entry.context.outside) == entry.context.outside_key &&
            !(place.given() && std::any_of(entry.context.outside.begin(), entry.context.outside.end(), [&](const std::string& n) { return place.holds(self, n).held; }))) {
            entry.check_result = {};   // the loaded stamp's names resolve here as where it was checked
            entry.asked = entry.context.outside;
            entry.outside_keyed = true;
            if (report) { ++report->row(report->current_row()).checks_trusted; }
            std::vector<closure_stamp> generic_files;
            expand_generics(self, entry.declarations, generic_files);   // a cached unit holds its instances: the engine learns what each was made from
        } else if (need_check) {   // the diagnostics walk leaves the proofs alone: the proof pass follows, and it alone reads the program's globals
            detail::load_phase_scope checking(report, load_phase::check);
            if (report) { ++report->row(report->current_row()).checks_run; }
            detail::set_aggregate_view(entry.lowering, false);   // diagnostics read the parsed bodies
            detail::check_options o = program_check_options(detail::check_options::proofs_t::leave);
            o.diagnostics = true;
            std::vector<check_diagnostic> allowed = std::exchange(entry.old_shape_reads, {});
            o.old_shape_reads = &entry.old_shape_reads;
            if (load_order_) {
                o.unit_run_chain = &unit_run_chain;
                o.load = load_order_;
                o.unit_path = &entry.source_path;
            }
            if (!entry.included_as.empty()) { o.unit_file = &entry.source_path; }
            // the entry's first check keys its stamp: the next run's first check of the file meets that context again
            const bool named = entry.source_path != "<script>";
            const bool first = jaibite_cache_enabled && named && !entry.context_recorded;
            std::vector<std::string> outside;
            if (named) { o.outside = &outside; }
            if (place.given()) { o.place = &entry.place; }
            std::vector<closure_stamp> generic_files;
            bool expanded = false;
            entry.check_result = check_expanding(self, entry.declarations, [&]() -> const std::vector<declaration_ptr>& {
                if (entry.reload_hook) {
                    entry.check_declarations = entry.declarations;
                    entry.check_declarations.push_back(entry.reload_hook);
                }
                return checked_declarations(entry);
            }, o, generic_files, expanded);
            if (expanded) { adopt_expanded_instances(entry, generic_files); }
            // the same text checked again after its reload migrated the old shape away: a read it was allowed then stands
            for (check_diagnostic& d : allowed) {
                if (std::erase_if(entry.check_result.diagnostics, [&](const check_diagnostic& found) { return same_diagnostic(found, d); }) != 0) { entry.old_shape_reads.push_back(std::move(d)); }
            }
            entry.asked = outside;
            if (first) {
                entry.outside_keyed = !entry.check_result.has_errors() && entry.old_shape_reads.empty() && place.names.empty();   // a stamp says nothing of the shape it read, nor of a place
                entry.restamp = place.names.empty() && (entry.stamp_loaded || (entry.cache_unstamped && entry.outside_keyed));
                if (rests_on_generics(entry.spliced_stamps)) {   // its stamp rests on the definitions its instances were made among
                    for (const auto& d : entry.declarations) {
                        if (d && d->get_type() == node_type::generic_instance_decl) { outside.push_back(k_generic_definitions + std::string(static_cast<const generic_instance_decl&>(*d).generic)); }
                    }
                }
                entry.context.outside = entry.outside_keyed ? std::move(outside) : std::vector<std::string>{};
                entry.context.outside_key = entry.outside_keyed ? outside_key(self, entry.context.outside) : 0;
            }
        }
        if (need_check) {
            refuse_shared_enums(entry);
            entry.context_recorded = true;
            entry.stamp_loaded = false;
            entry.checked = true;
            entry.named_checks.clear();
            entry.checked_epoch = check_surface_epoch_;
            entry.checked_union = program_union_epoch_;
        }
        if (need_check || need_proofs) {
            detail::load_phase_scope proving(report, load_phase::proofs);
            lowering_view(self, checked_declarations(entry), entry.lowering);
            stamp_proofs(self, entry, nullptr, /*a_ran=*/false);
            entry.proof_epoch = want_proof_epoch;
            entry.autos_typed = true;
        }
    }

    // The ONE cached checker entry point. A root with literal imports
    // gathers its closure when due (names first, so the root's own check already knows
    // them; the root's verdict is re-derived when the union moved), then
    // checks every closure unit whose entry is stale so the unit's later execute through
    // import finds it checked. A unit that fails to parse stops the program there: its
    // parse error is the whole report (the names it would have declared are unknown, so
    // any check would only cascade). The findings live on the root entry and are
    // republished on every call, gathered or not.
    // Each unit of a load at its place in the run: the (line, column) of every top-level literal import or include from the root down
    // to it, as collect_closure_units reached it first
    void order_load_units(engine& self, const std::vector<declaration_ptr>& decls, const std::string& path, std::vector<std::pair<size_t, size_t>> chain,
                          const std::vector<closure_unit>& closure) {
        if (!load_run_chains_.emplace(path, chain).second) { return; }
        for (const auto& d : decls) {
            const std::string* spelled = nullptr;
            if (d && d->get_type() == node_type::import_decl && !static_cast<const import_decl*>(d.get())->path_expr) {
                spelled = &static_cast<const import_decl*>(d.get())->path;
            } else if (d && d->get_type() == node_type::include_decl && !static_cast<const include_decl*>(d.get())->path_expr) {
                spelled = &static_cast<const include_decl*>(d.get())->path;
            }
            if (!spelled) { continue; }
            std::string resolved;
            try {
                auto found = resolve_include_path(*spelled, &self, path);
                if (!found) { continue; }
                resolved = std::move(found.value());
            } catch (...) {
                continue;
            }
            const auto unit = std::find_if(closure.begin(), closure.end(), [&](const closure_unit& u) { return u.path == resolved; });
            if (unit == closure.end() || !unit->entry) { continue; }
            std::vector<std::pair<size_t, size_t>> next = chain;
            next.emplace_back(d->location.line, d->location.column);
            order_load_units(self, unit->entry->declarations, unit->path, std::move(next), closure);
        }
    }

    const check_report& checked_report(engine& self, std::shared_ptr<script_cache_entry>& held, std::string_view source) {
        if (closure_due(*held)) {
            held->closure_epoch = UINT64_MAX;   // a gather that does not end (a unit never read whole) is due again
            std::vector<std::string> roots;
            literal_unit_paths(*held, roots);
            std::vector<closure_unit> closure;
            std::vector<closure_stamp> stamps;
            std::string parse_failures;
            std::shared_ptr<program_pools> before_pending;
            std::vector<closure_unit> standing;   // the gathered units that are no pending text: what stays pooled
            if (!roots.empty()) {
                pool_unit(held->declarations, held->source_path, unit_key(*held, source));
                std::unordered_set<std::string> visited;
                collect_closure_units(self, roots, visited, closure, stamps, held->source_path, parse_failures, before_pending);
                for (auto& unit : closure) {
                    try {
                        reparse_if_moved(self, unit.entry, unit.source);
                    } catch (const parse_error& e) {
                        note_parse_failure(e, parse_failures);
                    }
                }
                reparse_if_moved(self, held, std::string(source));
                if (before_pending) {
                    for (const auto& unit : closure) { if (!unit.pending) { standing.push_back(unit); } }
                }
                // the instances each unit's text names, before any unit is checked: the type of another unit's variable or result may be one
                if (parse_failures.empty()) {
                    for (auto& unit : closure) {
                        std::vector<closure_stamp> generic_files;
                        if (expand_generics(self, unit.entry->declarations, generic_files)) { adopt_expanded_instances(*unit.entry, generic_files); }
                    }
                }
            } else if (rests_on_generics(held->spliced_stamps)) {
                reparse_if_moved(self, held, std::string(source));   // a root that names no file is settled as the engine stands
            }
            script_cache_entry& entry = *held;
            entry.closure_root = !roots.empty();
            entry.closure_stamps = std::move(stamps);
            entry.closure_listing.clear();
            entry.closure_diags.clear();
            entry.closure_parse_failures = std::move(parse_failures);
            if (entry.closure_root) {
                if (entry.checked_union != program_union_epoch_) { entry.checked = false; }
                // every unit's consts before any unit's check: a constant argument may name a const a later unit declares
                detail::gather_constants(entry.declarations, program_constants_, constant_rule_index_);
                for (const auto& unit : closure) { detail::gather_constants(unit.entry->declarations, program_constants_, constant_rule_index_); }
            }
            entry.closure_epoch = check_surface_epoch_;
            entry.closure_filesystem = self.is_enabled(permissions::filesystem);
            load_order order{self, *this, entry, closure};
            struct load_order_scope { implementation& impl; ~load_order_scope() { impl.load_order_ = nullptr; impl.load_run_chains_.clear(); } } ordering{*this};
            if (entry.closure_root && entry.closure_parse_failures.empty()) { load_order_ = &order; }
            if (!entry.closure_parse_failures.empty()) {
                entry.check_result = {};
                check_entry(self, entry, false);
                closure.clear();
                size_t start = 0;
                const std::string& failures = entry.closure_parse_failures;
                while (start < failures.size()) {
                    size_t end = failures.find('\n', start);
                    if (end == std::string::npos) { end = failures.size(); }
                    std::string line = failures.substr(start, end - start);
                    if (!line.empty() && line.rfind("    ", 0) != 0) {   // a listing entry, not its source line or caret
                        if (const size_t marker = line.find(": error: "); marker != std::string::npos) { line.erase(marker + 1, 7); }
                        entry.closure_diags.push_back({check_diagnostic::level::error, 0, 0, std::move(line)});
                    }
                    start = end + 1;
                }
            } else {
                check_entry(self, entry, true);
            }
            const auto beside = entry.place.in.lock();
            for (const auto& unit : closure) {
                if (beside && beside->program_top()) { unit.entry->place = place_at(beside); }   // what it includes stands beside the same variables
                check_entry(self, *unit.entry, true);
                const check_report& r = unit.entry->check_result;
                if (r.diagnostics.empty()) { continue; }
                if (r.has_errors()) { entry.closure_listing += r.format(unit.source, unit.path); }
                for (const auto& d : r.diagnostics) {
                    entry.closure_diags.push_back({d.severity, d.line, d.column, d.message, d.related_line, d.related_column,
                        d.file.empty() ? unit.path : d.file, d.notes, d.related_file});
                }
            }
            if (before_pending) { withdraw_pending_text(*held, source, *before_pending, standing); }
        } else {
            check_entry(self, *held, true);
        }
        program_check_listing_ = held->closure_listing;
        program_check_diags_ = held->closure_diags;
        program_parse_failures_ = held->closure_parse_failures;
        return held->check_result;
    }

    // A bite loaded from its bytes holds no text: the files its import and include lines name are gathered, pooled and checked as a
    // root's are (checked_report), so its own check knows what they declare and their errors list as a root's closure lists them.
    // A gather that pooled a pending text leaves the pools as a root's does once the bite is judged (settle_bite_closure).
    struct bite_closure {
        std::string listing;
        std::shared_ptr<program_pools> before_pending;
        std::vector<closure_unit> standing;
    };
    bite_closure gather_bite_closure(engine& self, const std::vector<declaration_ptr>& declarations) {
        bite_closure result;
        std::vector<std::string> roots;
        literal_unit_paths(declarations, roots);
        if (roots.empty()) { return result; }
        std::vector<closure_unit> closure;
        std::vector<closure_stamp> stamps;
        std::string parse_failures;
        std::unordered_set<std::string> visited;
        const std::string from = unit_file(declarations);
        collect_closure_units(self, roots, visited, closure, stamps, from.empty() ? std::string("<script>") : from, parse_failures, result.before_pending);
        for (auto& unit : closure) {
            try {
                reparse_if_moved(self, unit.entry, unit.source);
            } catch (const parse_error& e) {
                note_parse_failure(e, parse_failures);
            }
        }
        if (result.before_pending) {
            for (const auto& unit : closure) { if (!unit.pending) { result.standing.push_back(unit); } }
        }
        if (!parse_failures.empty()) {
            settle_bite_closure(result);
            throw parse_error("parse failed:\n" + parse_failures.substr(0, parse_failures.size() - 1));
        }
        for (auto& unit : closure) {
            std::vector<closure_stamp> generic_files;
            if (expand_generics(self, unit.entry->declarations, generic_files)) { adopt_expanded_instances(*unit.entry, generic_files); }
        }
        for (const auto& unit : closure) { detail::gather_constants(unit.entry->declarations, program_constants_, constant_rule_index_); }
        for (const auto& unit : closure) {
            check_entry(self, *unit.entry, true);
            if (unit.entry->check_result.has_errors()) { result.listing += unit.entry->check_result.format(unit.source, unit.path); }
        }
        return result;
    }
    void settle_bite_closure(bite_closure& closure) {
        if (!closure.before_pending) { return; }
        restore_program_pools(std::move(*closure.before_pending));
        closure.before_pending.reset();
        for (const auto& unit : closure.standing) {
            if (unit.entry) { pool_unit(unit.entry->declarations, unit.path, unit_key(*unit.entry, unit.source)); }
        }
    }

    // What a caller sees: the root's diagnostics followed by the closure's, each naming its file (the snippet belongs to another source)
    check_report program_report(const check_report& root) const {
        check_report r = root;
        r.diagnostics.insert(r.diagnostics.end(), program_check_diags_.begin(), program_check_diags_.end());
        return r;
    }

    // The tail every checked execute shares: publish last_check_, gate with the root listing
    // followed by each closure unit's own. A unit that failed to parse fails the load as
    // the parse error itself.
    void gate_checked(const check_report& root, std::string_view source, std::string_view name = "<script>") {
        last_check_ = program_report(root);
        if (!program_parse_failures_.empty()) {
            throw parse_error("parse failed:\n" + program_parse_failures_.substr(0, program_parse_failures_.size() - 1));
        }
        if (last_check_.has_errors()) {
            throw static_check_error("static check failed:\n" + root.format(source, name) + program_check_listing_);
        }
    }

    // An include that runs inside a function or a block runs there: an enum the file declares is that scope's own, so one of a
    // program-scope enum's name leaves that enum unchanged: said at the include site, as the checker says it of an enum written there
    void warn_scoped_enums(engine& self, const script_cache_entry& entry, const std::string& path, std::string_view scope) {
        for (const auto& d : entry.declarations) {
            if (!d || d->get_type() != node_type::enum_decl) { continue; }
            const auto* e = static_cast<const enum_decl*>(d.get());
            const std::string name(e->written());
            if (!self.has_variable(name) && !program_names_.count(name)) { continue; }
            std::string text = path + ":" + std::to_string(e->location.line) + ":" + std::to_string(e->location.column) + ": enum '" + name +
                "' declared in " + std::string(scope) + " is local to it: the program-scope '" + name + "' keeps its values";
            self.report_script_warning(text);   // a run-time include has no load listing: the host's warning channel carries it
            last_check_.diagnostics.push_back({check_diagnostic::level::warning, 0, 0, std::move(text)});
        }
    }

    // The include that runs its file in a block or a function's body: its path as written, that scope and the variables its text declares
    struct block_include {
        std::string written;
        environment* in;
        std::vector<uint64_t> names;
        const include_names& around;
    };
    block_include* block_include_ = nullptr;   // the innermost one running; null where the innermost include stands at program scope

    // The text an include pastes into a block declares no variable and no enum the block declares itself. Refused as the checker refuses what is
    // written there
    void refuse_redeclared(const script_cache_entry& entry, std::string_view source, block_include& at_site) {
        check_report refused;
        std::vector<uint64_t> own;
        const auto declared = [&](uint64_t id) {
            const auto among = [id](const std::vector<uint64_t>& names) { return std::find(names.begin(), names.end(), id) != names.end(); };
            return among(own) || among(at_site.names) || at_site.in->declares(id);
        };
        const auto declare = [&](std::string_view name, const source_location& at, const enum_decl* as_enum = nullptr) {
            if (name == "_") { return; }
            const uint64_t id = string_symbolizer_.intern(name);
            const bool twice = declared(id);
            const uint64_t place = as_enum ? string_symbolizer_.intern(as_enum->location.to_string()) : id;
            const bool read_again = as_enum && (declared(place) || at_site.in->keeps_name(place));
            own.insert(own.end(), {id, place});
            if (!twice) { return; }
            refused.diagnostics.push_back({check_diagnostic::level::error, at.line, at.column, detail::redeclaration_text(name, read_again ? std::string_view(at.filename) : std::string_view{})});
            if (at.filename != entry.source_path) { refused.diagnostics.back().file = at.filename; }
        };
        for (const auto& d : entry.declarations) {
            if (d && d->get_type() == node_type::variable_decl) {
                declare(static_cast<const variable_decl&>(*d).name, d->location);
            } else if (d && d->get_type() == node_type::enum_decl) {
                const auto& e = static_cast<const enum_decl&>(*d);
                declare(e.written(), e.location, &e);
            } else if (d && d->get_type() == node_type::destructuring_decl) {
                for (const auto& name : static_cast<const destructuring_decl&>(*d).names) { declare(name.first, d->location); }
            }
        }
        if (!refused.diagnostics.empty()) { throw static_check_error("static check failed:\n" + refused.format(source, entry.source_path)); }
        at_site.names.insert(at_site.names.end(), own.begin(), own.end());   // what the file includes stands in the same scope
        for (const uint64_t id : own) { at_site.in->note_kept_name(id); }
    }

    // Check options over the program's names, classes, enums, functions and globals
    detail::check_options program_check_options(detail::check_options::proofs_t a_proofs) {
        detail::check_options result;
        result.proofs = a_proofs;
        result.program_names = &program_names_;
        result.program_classes = &program_classes_;
        result.program_enums = &program_enums_;
        result.program_functions = &program_functions_;
        result.program_globals = &program_globals_;
        return result;
    }

    // Per-call check with host instance variables: diagnostics only, never touches the
    // entry's stamps (proofs_t::leave).
    const check_report& check_with_instance_vars(engine& self, script_cache_entry& entry, const instance_variables& instanceVars) {
        constexpr size_t k_kept = 8;
        auto& kept = entry.named_checks;
        std::erase_if(kept, [&](const auto& c) { return c.surface != check_surface_epoch_ || c.union_epoch != program_union_epoch_; });
        for (const auto& c : kept) {
            if (std::equal(c.names.begin(), c.names.end(), instanceVars.begin(), instanceVars.end(), [](const std::string& name, const auto& given) { return name == given.first; })) { return c.report; }
        }
        std::vector<std::string> extra;
        extra.reserve(instanceVars.size());
        for (const auto& [name, value] : instanceVars) { extra.push_back(name); }
        detail::aggregate_source_view source(&entry.lowering);
        const detail::check_options o = program_check_options(detail::check_options::proofs_t::leave);
        check_report report = detail::run_static_check(self, checked_declarations(entry), &extra, o);
        if (kept.size() == k_kept) { kept.clear(); }
        return kept.emplace_back(std::move(extra), check_surface_epoch_, program_union_epoch_, std::move(report)).report;
    }

    // The one cache-hit execution tail (execute_file fast lane + the literal lane):
    // mirrors execute_source's hit path — prepare, static-check hook, execute_parsed.
    // The entry of a text the program ran before and declares as it runs: a host that executes one text every frame goes straight to its run. Null: the full route
    std::shared_ptr<script_cache_entry> text_run_last(const std::string& content) {
        if (collector() || debugger_) { return nullptr; }
        static const std::string path = "<script>";
        if (!pooled_unit_keys_.empty() && pooled_unit_keys_.count(path)) { return nullptr; }
        auto entry = find_cached_script(path, content);
        return entry && entry->loaded_noted && entry->spliced_stamps.empty() && entry->generics.empty() ? entry : nullptr;
    }

    script_value execute_cache_hit(engine& self, std::shared_ptr<script_cache_entry> held,
                                   const instance_variables& instanceVars, std::string_view source) {
        detail::load_phase_scope reporting(collector(), held->source_path, load_phase::other);
        binding_gate(self);
        has_executed_ = true;
        load_scope loading(*this);
        self.backend()->prepare_for_execution();
        held->last_used = ++script_cache_clock;
        const check_report& rep = checked_report(self, held, source);
        if (instanceVars.empty()) {
            gate_checked(rep, source);
        } else {
            gate_checked(check_with_instance_vars(self, *held, instanceVars), source);
        }
        return run_unit(self, held, held->compiled, instanceVars.empty() ? nullptr : &instanceVars, source, false);
    }

    // Every unit that ran, at the entry it last ran: a module's reload re-checks them against the declarations it brings before
    // any of it runs (reload_dependents_listing). A string unit is kept only when it declares something that outlives its run,
    // and only while something it declared is current (claim_unit_declarations).
    struct loaded_unit {
        std::shared_ptr<script_cache_entry> entry;
        std::string source;
        size_t declarations_held = 0;   // the declaration keys this unit is the last to have run
        bool holds_all = false;   // it holds every key of its entry: running it again changes no holder
    };
    std::unordered_map<uint32_t, loaded_unit> loaded_units_;
    static bool declares_lasting_code(const std::vector<declaration_ptr>& decls) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            switch (d->get_type()) {
                case node_type::function_decl: case node_type::class_decl: case node_type::namespace_decl:
                case node_type::variable_decl: case node_type::destructuring_decl:
                    return true;
                default:
                    break;
            }
        }
        return false;
    }
    // A text of expressions and statements alone declares nothing: it does what a function's body may, and a call of one moves no epoch.
    // An import or an include among them is a run of its own
    static bool declares_names(const std::vector<declaration_ptr>& decls) {
        return std::any_of(decls.begin(), decls.end(), [](const declaration_ptr& d) {
            return d && d->get_type() != node_type::expression_decl && d->get_type() != node_type::statement_decl;
        });
    }
    void note_loaded_unit(const std::shared_ptr<script_cache_entry>& held, std::string_view source) {
        held->loaded_noted = true;
        if (held->source_path == "<script>" && !declares_lasting_code(held->declarations)) { return; }
        loaded_unit& slot = loaded_units_[unit_of(*held, source)];
        if (slot.entry) { slot.entry->loaded_noted = false; }
        slot.entry = held;
        slot.source.assign(source);
        slot.holds_all = false;
    }
    // A declaration's key, what a later declaration of it replaces: a function by its qualified name, parameters and result (an
    // overload of another signature stands beside it), a class, variable or enum by its qualified name. A generic's declaration
    // or instance keys to its own unit, which no other unit takes.
    std::unordered_map<std::string, uint32_t> declaration_holders_;   // key -> the loaded unit that ran it last
    std::unordered_map<uint32_t, uint64_t> dropped_unit_keys_;   // a dropped string unit's unit_key: a callable it made still names it
    static void declaration_keys(const std::vector<declaration_ptr>& decls, const std::string& space, uint32_t unit, std::vector<std::string>& out) {
        const auto spelled = [](const type_info_ptr& type) { return type ? type->spelling() : std::string(); };
        const std::string own = "unit " + std::to_string(unit) + " ";
        for (const auto& d : decls) {
            if (!d) { continue; }
            switch (d->get_type()) {
                case node_type::function_decl: {
                    const auto* f = static_cast<const function_decl*>(d.get());
                    if (f->instance_stamp != 0 || f->method_instance) { out.push_back(own); break; }
                    std::string key = "function " + space + std::string(f->name) + "(";
                    for (const auto& p : f->parameters) { key += spelled(p.type) + (p.is_const ? " const" : "") + (p.is_reference ? "&," : ","); }
                    key += ")" + spelled(f->return_type) + (f->is_coroutine ? " coroutine" : "");
                    out.push_back(std::move(key));
                    break;
                }
                case node_type::class_decl: {
                    const auto* c = static_cast<const class_decl*>(d.get());
                    if (c->instance_stamp != 0 || c->method_instances || c->generic_marker) { out.push_back(own); break; }
                    out.push_back("class " + std::string(c->name));   // a namespace's class carries its qualified name
                    break;
                }
                case node_type::variable_decl:
                    out.push_back("variable " + space + std::string(static_cast<const variable_decl*>(d.get())->name));
                    break;
                case node_type::destructuring_decl:
                    for (const auto& [name, id] : static_cast<const destructuring_decl*>(d.get())->names) { out.push_back("variable " + space + std::string(name)); }
                    break;
                case node_type::enum_decl:
                    out.push_back("enum " + std::string(static_cast<const enum_decl*>(d.get())->name));
                    break;
                case node_type::namespace_decl: {
                    const auto* n = static_cast<const namespace_decl*>(d.get());
                    declaration_keys(n->declarations, std::string(n->name) + "::", unit, out);
                    break;
                }
                case node_type::generic_decl: case node_type::generic_instance_decl:
                    out.push_back(own);
                    break;
                default:
                    break;
            }
        }
    }
    // A unit that ran to its end takes the keys of its declarations; a string unit left holding none is dropped, since nothing it
    // declared is current: no reload checks its text any more, as none checks a file's earlier text (docs/site/embedding/
    // 07-hot-reload.html "Callers in other files"). A unit whose run failed takes none and keeps what it held.
    void claim_unit_declarations(script_cache_entry& entry) {
        const auto loaded = loaded_units_.find(entry.unit);
        if (loaded == loaded_units_.end() || loaded->second.entry.get() != &entry || loaded->second.holds_all) { return; }
        loaded->second.holds_all = true;
        dropped_unit_keys_.erase(entry.unit);
        std::vector<std::string> keys;
        declaration_keys(entry.declarations, std::string(), entry.unit, keys);
        for (auto& key : keys) {
            const auto [holder, fresh] = declaration_holders_.try_emplace(std::move(key), entry.unit);
            if (!fresh) {
                if (holder->second == entry.unit) { continue; }
                release_declaration(std::exchange(holder->second, entry.unit));
            }
            ++loaded->second.declarations_held;
        }
    }
    void release_declaration(uint32_t unit) {
        const auto loaded = loaded_units_.find(unit);
        if (loaded == loaded_units_.end() || loaded->second.declarations_held == 0) { return; }
        loaded->second.holds_all = false;
        if (--loaded->second.declarations_held != 0) { return; }
        if (loaded->second.entry->source_path != "<script>") { return; }
        dropped_unit_keys_[unit] = loaded->second.entry->from_bite ? 0 : unit_key(*loaded->second.entry, loaded->second.source);
        loaded->second.entry->loaded_noted = false;
        loaded_units_.erase(loaded);
    }

    // ---- A reload and the instances the loaded units use (docs/site/embedding/07-hot-reload.html "Callers in other files")
    // A unit that is not run again keeps the instances it declared, and the reloading text makes each again as it runs: one it
    // cannot make would keep its earlier declaration beside code that took the new text. So a unit that names an instance of
    // a generic the reload declares otherwise is checked from its own text before anything runs, each instance made from the
    // declarations the reload brings.
    // `files`: every file the reload reads (its modules and what they import). What each declares now is pooled; what it
    // declared when it last ran is its loaded entry's. The names: the generics those files declare otherwise than they ran,
    // or no longer declare, and the classes they declare anew (one takes a generic class's name).
    std::unordered_set<std::string> generics_a_reload_moves(const std::unordered_set<std::string>& files) const {
        std::unordered_set<std::string> result;
        std::unordered_map<std::string, std::pair<std::vector<uint64_t>, std::vector<uint64_t>>> stamps;   // by name: as the files ran, as they are pooled
        std::unordered_set<std::string> ran_classes;
        for (const std::string& file : files) {
            const auto loaded = loaded_units_.find(loaded_unit_of(file));
            if (loaded == loaded_units_.end() || !loaded->second.entry) { continue; }
            std::vector<detail::generic_definition_ptr> declared;
            collect_generics(loaded->second.entry->declarations, declared);
            for (const auto& g : declared) { if (g->location.filename == file) { stamps[g->qualified_name()].first.push_back(g->stamp); } }
            std::vector<const class_decl*> plain;
            collect_plain_classes(loaded->second.entry->declarations, plain);
            for (const class_decl* c : plain) { ran_classes.emplace(c->name); }
        }
        const auto theirs = [&](const source_location& at) { return files.count(std::string(at.filename)) != 0; };
        for (const auto& [name, held] : generics_) {
            for (const auto& g : held) { if (theirs(g->location)) { stamps[name].second.push_back(g->stamp); } }
        }
        for (auto& [name, both] : stamps) {
            std::sort(both.first.begin(), both.first.end());
            std::sort(both.second.begin(), both.second.end());
            if (both.first != both.second) { result.insert(name); }
        }
        for (const auto& [name, declared] : program_classes_) {
            if (declared && declared->instance_stamp == 0 && theirs(declared->location) && !ran_classes.count(name)) { result.insert(name); }
        }
        return result;
    }
    // the unit's own text names an instance of one of those generics
    static bool names_instance_of(const std::vector<declaration_ptr>& decls, const std::unordered_set<std::string>& generics) {
        const generic_request_index requests = index_requests(decls);
        for (const auto& [id, request] : requests) {
            if (!remade_root(requests, request) && generics.count(std::string(request->generic)) != 0) { return true; }
        }
        return false;
    }
    // A function or a class a file drops stays for the units that use it, and so does an instance of a generic it drops
    // (dropped_generics_): while such a unit is checked from its text the definition stands in the pool again, unless the
    // name went to something of its kind (a generic, a class for a generic class's, a function for a generic function's; a
    // generic method stands while the class the program holds still declares it). `placed` takes what was added.
    void place_dropped_generics(engine& self, const std::vector<declaration_ptr>& decls, std::vector<detail::generic_definition_ptr>& placed) {
        if (dropped_generics_.empty()) { return; }
        const generic_request_index requests = index_requests(decls);
        for (const auto& [id, request] : requests) {
            if (remade_root(requests, request)) { continue; }
            const std::string name(request->generic);
            const auto dropped = dropped_generics_.find(name);
            if (dropped == dropped_generics_.end()) { continue; }
            if (const auto held = generics_.find(name); held != generics_.end() && !held->second.empty()) { continue; }
            for (const auto& g : dropped->second) {
                bool taken = false;
                switch (g->kind) {
                    case detail::generic_kind::class_type:
                        taken = plain_type_named(self, {}, name) != detail::plain_type_kind::none;
                        break;
                    case detail::generic_kind::function: {
                        const auto functions = program_functions_.find(name);
                        taken = functions != program_functions_.end() &&
                                std::any_of(functions->second.begin(), functions->second.end(), [](const auto& unit) { return !unit.second.empty(); });
                        break;
                    }
                    case detail::generic_kind::method: {   // an instance's own generic method comes with the instance
                        const auto owner = program_classes_.find(g->owner);
                        taken = g->owner.find('<') != std::string::npos || owner == program_classes_.end() || !owner->second ||
                                std::none_of(owner->second->members.begin(), owner->second->members.end(), [&](const auto& member) {
                                    return member.declaration && member.declaration->get_type() == node_type::generic_decl &&
                                           static_cast<const generic_decl&>(*member.declaration).definition->stamp == g->stamp;
                                });
                        break;
                    }
                }
                if (taken) { continue; }
                generics_[name].push_back(g);
                placed.push_back(g);
            }
        }
    }
    struct standing_generics {   // the dropped definitions the checked units use, in the pool until the dependents are checked
        implementation& impl;
        std::vector<detail::generic_definition_ptr> placed;
        void place(engine& self, const std::vector<declaration_ptr>& decls) {
            const size_t before = placed.size();
            impl.place_dropped_generics(self, decls, placed);
            if (placed.size() != before) { impl.index_pooled_namespace_generics(); }
        }
        ~standing_generics() {
            if (placed.empty()) { return; }
            for (const auto& g : placed) { std::erase(impl.generics_[g->qualified_name()], g); }
            impl.index_pooled_namespace_generics();
        }
    };
    // A loaded unit read again from its text and checked as a run of it would be. Nothing of the parse is kept; a text that no
    // longer reads (a file spliced into it changed) gives no verdict.
    check_report check_unit_text(engine& self, const loaded_unit& loaded) {
        try {
            lexer lex(loaded.source, &string_symbolizer_, loaded.entry->source_path);
            auto tokens = lex.tokenize();
            parser reader(tokens, &string_symbolizer_, &self, registeredTemplateTypes);
            reader.source_text(loaded.source);
            auto parsed = reader.parse();
            if (!parsed) { return {}; }
            std::vector<declaration_ptr> declarations = std::move(parsed.value());
            const std::shared_ptr<function_decl> hook = take_reload_hook(declarations);
            std::vector<declaration_ptr> hooked;
            detail::check_options o = program_check_options(detail::check_options::proofs_t::leave);
            o.reload_dependent = true;
            o.place = loaded.entry->place.given() ? &loaded.entry->place : nullptr;
            std::vector<closure_stamp> files;
            bool changed = false;
            return check_expanding(self, declarations, [&]() -> const std::vector<declaration_ptr>& {
                if (!hook) { return declarations; }
                hooked = declarations;
                hooked.push_back(hook);
                return hooked;
            }, o, files, changed);
        } catch (...) {
            return {};
        }
    }

    // A reload's dependents: every loaded unit but the re-running ones, checked again (never run again) against the program as
    // the reload would leave it, its new declarations pooled (`files`: every file the reload reads). A gating diagnostic the
    // unit's own last check did not raise is the reload's; the listing names the unit's file and line, the files that failed
    // land in failing_files (unstamped) and the units, each with the entry that was judged, in failing_units.
    std::string reload_dependents_listing(engine& self, const std::unordered_set<uint32_t>& rerunning, const std::unordered_set<std::string>& files,
                                          std::vector<closure_stamp>& failing_files, std::vector<judged_unit>& failing_units,
                                          std::vector<check_diagnostic>* found = nullptr) {
        std::vector<uint32_t> units;
        for (const auto& [unit, loaded] : loaded_units_) {
            if (!rerunning.count(unit) && loaded.entry->checked) { units.push_back(unit); }
        }
        std::sort(units.begin(), units.end());
        const std::unordered_set<std::string> moved = instances_of_.empty() ? std::unordered_set<std::string>{} : generics_a_reload_moves(files);
        standing_generics dropped{*this, {}};
        std::string listing;
        for (const uint32_t unit : units) {
            const loaded_unit& loaded = loaded_units_[unit];
            script_cache_entry& entry = *loaded.entry;
            const bool lowered = entry.lowering.lowered_view;
            detail::set_aggregate_view(entry.lowering, false);
            detail::check_options o = program_check_options(detail::check_options::proofs_t::leave);
            o.reload_dependent = true;
            o.place = entry.place.given() ? &entry.place : nullptr;
            const check_report recheck = detail::run_static_check(self, checked_declarations(entry), nullptr, o);
            detail::set_aggregate_view(entry.lowering, lowered);
            check_report broken;
            const auto raise = [&](const check_diagnostic& d) {
                if (d.severity != check_diagnostic::level::error) { return; }
                const auto same = [&](const check_diagnostic& b) { return same_diagnostic(b, d); };
                const auto& known = entry.check_result.diagnostics;
                if (std::any_of(known.begin(), known.end(), same) || std::any_of(entry.old_shape_reads.begin(), entry.old_shape_reads.end(), same)) { return; }
                if (std::any_of(broken.diagnostics.begin(), broken.diagnostics.end(), [&](const check_diagnostic& b) { return same(b) && b.file == d.file; })) { return; }
                broken.diagnostics.push_back(d);
                if (found) {   // each with the file it stands in
                    found->push_back(d);
                    if (found->back().file.empty()) { found->back().file = entry.source_path; }
                }
            };
            for (const auto& d : recheck.diagnostics) { raise(d); }
            if (!moved.empty() && names_instance_of(entry.declarations, moved)) {
                dropped.place(self, entry.declarations);
                for (const auto& d : check_unit_text(self, loaded).diagnostics) { raise(d); }
            }
            if (broken.diagnostics.empty()) { continue; }
            listing += broken.format(loaded.source, entry.source_path);
            if (entry.source_path != "<script>") { failing_files.push_back({entry.source_path, 0, 0}); }
            failing_units.emplace_back(unit, loaded.entry);
        }
        return listing;
    }
    // every unit is still loaded from the entry a check judged
    bool units_stand(const std::vector<judged_unit>& units) const {
        for (const auto& [unit, judged] : units) {
            const auto loaded = loaded_units_.find(unit);
            const auto entry = judged.lock();
            if (!entry || loaded == loaded_units_.end() || loaded->second.entry != entry) { return false; }
        }
        return true;
    }
    uint32_t loaded_unit_of(const std::string& path) const {
        auto it = unit_index_.find(std::filesystem::path(path).lexically_normal().string());
        return it != unit_index_.end() ? it->second : 0;
    }

    // The program pools as a reload found them: a reload whose checks fail puts them back, so nothing of it stays
    struct program_pools {
        std::unordered_set<std::string> names;
        detail::program_class_map classes;
        detail::program_enum_map enums;
        detail::program_enum_map block_enums;
        detail::program_function_map functions;
        detail::program_global_map globals;
        std::unordered_map<std::string, std::unordered_map<std::string, uint64_t>> name_units;
        std::unordered_map<std::string, uint64_t> unit_keys;
        std::unordered_map<std::string, std::vector<declaration_ptr>> unit_declarations;
        std::unordered_map<std::string, std::vector<detail::generic_definition_ptr>> generics;
        std::unordered_map<std::string, std::vector<detail::generic_definition_ptr>> dropped_generics;
    };
    program_pools save_program_pools() const {
        return {program_names_, program_classes_, program_enums_, block_enums_, program_functions_, program_globals_, program_name_units_, pooled_unit_keys_,
                pooled_unit_declarations_, generics_, dropped_generics_};
    }
    std::shared_ptr<program_pools> saved_pools() const { return std::make_shared<program_pools>(save_program_pools()); }
    // A loaded module whose file changed is pending until an import of it is reached and its reload is decided. A root's
    // gather reads its new text, since the root is checked against what its imports will bring; the pools hold the text
    // a module runs from everywhere else, so a reload that is rejected, or never reached, leaves nothing of the edit in
    // them (docs/site/embedding/07-hot-reload.html "Check, then apply"). A reload's own gather is no such root: what its
    // modules read stays pooled until its verdict, since its dependents are checked against every file it reads.
    bool pending_text(const closure_unit& unit) const {
        if (!reload_group_.empty()) { return false; }
        const auto loaded = loaded_units_.find(loaded_unit_of(unit.path));
        return loaded != loaded_units_.end() && loaded->second.entry && loaded->second.entry != unit.entry;
    }
    // The root is judged: the pools as they stood before its gather pooled a pending text, then what the gather may leave
    void withdraw_pending_text(script_cache_entry& root, std::string_view source, program_pools& before_pending, const std::vector<closure_unit>& standing) {
        restore_program_pools(std::move(before_pending));
        pool_unit(root.declarations, root.source_path, unit_key(root, source));
        for (const auto& unit : standing) {
            if (unit.entry) { pool_unit(unit.entry->declarations, unit.path, unit_key(*unit.entry, unit.source)); }
        }
    }
    void restore_program_pools(program_pools&& saved) {
        ++program_union_epoch_;
        program_names_ = std::move(saved.names);
        index_pooled_namespace_paths();
        program_name_units_ = std::move(saved.name_units);
        pooled_unit_keys_ = std::move(saved.unit_keys);
        pooled_unit_declarations_ = std::move(saved.unit_declarations);
        program_classes_ = std::move(saved.classes);
        program_enums_ = std::move(saved.enums);
        block_enums_ = std::move(saved.block_enums);
        index_pooled_namespace_classes();
        program_functions_ = std::move(saved.functions);
        program_globals_ = std::move(saved.globals);
        generics_ = std::move(saved.generics);
        dropped_generics_ = std::move(saved.dropped_generics);
        index_pooled_namespace_generics();
    }

    // the unit declares a function or a class at program scope under a name the engine already holds
    static bool declares_held_code(engine& self, const std::vector<declaration_ptr>& decls) {
        for (const auto& d : decls) {
            if (!d) { continue; }
            if (d->get_type() == node_type::function_decl) {
                const auto& f = static_cast<const function_decl&>(*d);
                if (f.instance_stamp == 0 && self.has_function(std::string(f.name))) { return true; }
            } else if (d->get_type() == node_type::class_decl) {
                const auto& c = static_cast<const class_decl&>(*d);
                if (c.instance_stamp == 0 && !c.method_instances && self.get_class_definition(std::string(c.name))) { return true; }
            }
        }
        return false;
    }
    // Text the host executes as a string checks no unit but its own (docs/site/embedding/07-hot-reload.html "Callers in other
    // files"). Where it declares again a function or a class the engine holds, what a reload of that text would be rejected
    // for is a warning of its check instead, naming each use's file and line: nothing is refused.
    // the script functions the engine holds at program scope under a name
    std::vector<std::shared_ptr<script_defined_function>> held_functions(engine& self, std::string_view name) {
        std::vector<std::shared_ptr<script_defined_function>> result;
        const auto id = string_symbolizer_.find(name);
        const script_value* value = id && global_environment_ ? global_environment_->get_own_value_ptr(*id) : nullptr;
        const script_callable* callable = value ? detail::script_callable_of(*value, &self) : nullptr;
        if (!callable) { return result; }
        if (callable->kind == script_callable::kind_type::function && callable->fn && callable->fn->declared) {
            result.push_back(callable->fn);
        } else if (callable->kind == script_callable::kind_type::overload_set && callable->overloads()) {
            result = callable->overloads()->members;
        }
        return result;
    }
    // What the text's run replaces is what the borrowed tables say it declares: a class of the name, and a program-scope
    // function of the same parameters. A function the engine holds with other parameters stays an overload beside the text's,
    // so that name's callers are left unchecked, as are a namespace's functions (they collide or are written override) and
    // the variables the text declares.
    void pool_text_for_warning(engine& self, script_cache_entry& held, std::string_view source, const program_pools& before) {
        pool_unit(held.declarations, held.source_path, unit_key(held, source));
        program_globals_ = before.globals;
        const auto declares_with = [&](std::string_view name, const std::vector<parameter>& parameters) {
            return std::any_of(held.declarations.begin(), held.declarations.end(), [&](const declaration_ptr& d) {
                return d && d->get_type() == node_type::function_decl && static_cast<const function_decl&>(*d).name == name &&
                       detail::same_signature(static_cast<const function_decl&>(*d).parameters, parameters);
            });
        };
        for (auto& [name, units] : program_functions_) {
            const auto own = units.find(held.source_path);
            if (own == units.end()) { continue; }
            const auto kept = held_functions(self, name);
            const bool beside = std::any_of(kept.begin(), kept.end(), [&](const std::shared_ptr<script_defined_function>& fn) { return fn && !declares_with(name, fn->parameters()); });
            if (beside || name.find("::") != std::string::npos) { units.erase(own); }
        }
    }
    void warn_text_dependents(engine& self, const std::shared_ptr<script_cache_entry>& held, std::string_view source) {
        if (loaded_units_.empty() || unit_ran_before(*held, source) || !declares_held_code(self, held->declarations)) { return; }
        program_pools pools = save_program_pools();
        pool_text_for_warning(self, *held, source, pools);
        std::vector<closure_stamp> failing_files;
        std::vector<judged_unit> failing_units;
        std::vector<check_diagnostic> found;
        (void)reload_dependents_listing(self, {}, {}, failing_files, failing_units, &found);
        restore_program_pools(std::move(pools));
        for (const auto& d : found) {
            std::string text = "a use in another unit no longer fits what this text declares: " + d.message + " (" + d.file + ":" + std::to_string(d.line) + ":" + std::to_string(d.column) + ")";
            for (const auto& note : d.notes) { text += " " + note; }
            last_check_.diagnostics.push_back({check_diagnostic::level::warning, 0, 0, std::move(text)});
        }
    }

    // A file the host runs again from other text (execute_file, execute_file_source of a path that already ran) is a reload of
    // that unit: every other loaded unit is checked against the declarations it brings before any of it runs, and one that
    // no longer fits rejects it with its own file and line, nothing applied (docs/site/embedding/07-hot-reload.html "Callers
    // in other files"). A module's import was judged with its group (check_group), and text the host executes as a string
    // checks no unit but its own. The pools are the check's to borrow: they go back as they were either way.
    void check_rerun_dependents(engine& self, const std::shared_ptr<script_cache_entry>& held, std::string_view source) {
        if (held->loaded_noted) { return; }   // the entry its unit last ran: the same text, at no cost to a host that runs it every frame
        const std::string& path = held->source_path;
        if (path == "<script>") { warn_text_dependents(self, held, source); return; }
        if (path.empty() || importing_.count(path)) { return; }
        const uint32_t unit = loaded_unit_of(path);
        const auto loaded = loaded_units_.find(unit);
        if (unit == 0 || loaded == loaded_units_.end() || !loaded->second.entry || loaded->second.entry == held) { return; }
        if (unit_key(*loaded->second.entry, loaded->second.source) == unit_key(*held, source)) { return; }   // the text it ran from
        program_pools pools = save_program_pools();
        pool_unit(held->declarations, path, unit_key(*held, source));
        std::unordered_set<std::string> reads{path};
        for (const auto& gathered : held->closure_stamps) { reads.insert(gathered.path); }
        std::vector<closure_stamp> failing_files;
        std::vector<judged_unit> failing_units;
        const std::string listing = reload_dependents_listing(self, {unit}, reads, failing_files, failing_units);
        restore_program_pools(std::move(pools));
        if (!listing.empty()) { throw static_check_error("static check failed:\n" + listing); }
        move_proofs({unit});
    }

    // The check tables as that reload finds them, taken before its check pools any of the new text: a reload rejected for its
    // own mistake or for another unit's use puts them back, so nothing of it stays (as a module's rejected reload leaves
    // nothing). Null for any other run.
    std::shared_ptr<program_pools> pools_before_rerun(script_cache_entry& held, std::string_view source, bool textual) {
        const std::string& path = held.source_path;
        if (textual || held.loaded_noted || path.empty() || path == "<script>" || importing_.count(path)) { return nullptr; }
        const auto loaded = loaded_units_.find(loaded_unit_of(path));
        if (loaded == loaded_units_.end() || !loaded->second.entry || loaded->second.entry.get() == &held) { return nullptr; }
        if (unit_key(*loaded->second.entry, loaded->second.source) == unit_key(held, source)) { return nullptr; }
        return saved_pools();
    }
    struct rerun_pools {
        implementation& impl;
        std::shared_ptr<program_pools> before;
        int unwinding = std::uncaught_exceptions();
        ~rerun_pools() {
            if (before && std::uncaught_exceptions() > unwinding) { impl.restore_program_pools(std::move(*before)); }
        }
        void accept() { before.reset(); }
    };

    // A unit's run. A re-run of a unit whose source declares a reload hook snapshots the unit's program-scope variables first and
    // hands them to the hook once the run's top-level code finishes; a unit without one pays nothing. A textual include runs under
    // the including unit: its re-run is the same file included again by the same unit, and its snapshot is that unit's.
    std::unordered_set<uint64_t> textual_runs_;   // (included file's unit, including unit) pairs that ran
    bool unit_ran_before(const script_cache_entry& entry, std::string_view content) const {
        if (entry.unit != 0) { return true; }
        const std::string key = entry.source_path == "<script>" ? std::string("\n").append(content)
                                                                : std::filesystem::path(entry.source_path).lexically_normal().string();
        return unit_index_.count(key) != 0;
    }
    script_value unit_snapshot(engine& self, uint32_t unit, const std::vector<declaration_ptr>& declarations) {
        auto previous = script_value::make_map(self.get_type_info_string(), nullptr, &self);
        auto& map = const_cast<script_map&>(previous.as_map());
        for (const auto& [id, cell] : global_environment_->unit_variables(unit)) {
            map[script_value(std::string(string_symbolizer_.get_string(id)), &self)] = cell->deref().clone_element();
        }
        // an enum the re-run declares again: its member table as the run before left it, which a hook remaps live values by
        for (const auto& d : declarations) {
            if (!d || d->get_type() != node_type::enum_decl) { continue; }
            const auto* e = static_cast<const enum_decl*>(d.get());
            const script_value* cell = global_environment_->get_own_value_ptr(e->name_id);
            if (!cell || cell->deref().raw_storage_index() != script_value::TYPEID_MAP || !cell->deref().as_map().enum_values()) { continue; }
            map[script_value(std::string(e->written()), &self)] = cell->deref().clone_element();
        }
        return previous;
    }
    void run_reload_hook(engine& self, const function_decl& hook, uint32_t unit, script_value previous) {
        script_callable payload;
        payload.kind = script_callable::kind_type::function;
        payload.fn = std::make_shared<script_defined_function>(string_symbolizer_.get_string(string_symbolizer_.intern("hot_reload_migrate")),
                                                                shared_parameters_for(&hook), hook.return_type, hook.body, nullptr, hook.local_count);
        payload.fn->unit = unit_stamp{unit, string_symbolizer_.next_execution()};
        execution_backend* be = self.backend();
        engine::run_pin pin(&self);
        auto result = script_callable_thunk{&self, std::move(payload)}({std::move(previous)});
        if (be->is_unwinding()) {
            if (be->is_executing()) { be->park_nested_failure(); }
            throw without_category_suffix(be->get_current_exception());
        }
        if (!result) { throw runtime_error(self.format_error(result)); }
    }
    detail::declared_names declared_names_;
    // Runs a unit's text with its names noted ahead, which drops the code that rests on one it declares again. A reload's names stand once
    // it ran and the units it left alone are stamped by its declarations
    template<class Run>
    script_value run_declaring(engine& self, script_cache_entry& entry, uint32_t unit, bool textual, const Run& run) {
        const uint64_t moves = declared_names_.moves();
        const uint32_t declaring = textual && block_include_ ? unit | detail::declared_names::k_in_block : unit;
        const bool reload = declared_names_.declare(declaring, entry.names_text, entry.declarations, string_symbolizer_);
        if (backend && declared_names_.moves() != moves) { backend->drop_outdated_code(); }
        script_value result = run();
        if (reload) {
            if (textual) { move_proofs({unit}); }   // no check judged the units it leaves alone
            restamp_deferred(self, false);
            declared_names_.settle(declaring);
        }
        return result;
    }
    void host_declares(uint64_t id) {
        declared_names_.host_declares(id);
        if (backend) { backend->drop_outdated_code(); }
    }
    script_value run_unit(engine& self, const std::shared_ptr<script_cache_entry>& held, std::shared_ptr<void>& compiled_slot,
                          const instance_variables* instanceVars, std::string_view source, bool textual) {
        script_cache_entry& entry = *held;
        std::optional<script_value> previous;
        uint32_t runner = 0;
        if (textual) {
            runner = self.backend()->current_unit().id;
            const bool rerun = !textual_runs_.insert((uint64_t(unit_of(entry, source)) << 32) | runner).second;
            if (rerun && entry.reload_hook) { previous = unit_snapshot(self, runner, entry.declarations); }
        } else if (entry.reload_hook && unit_ran_before(entry, source)) {
            runner = unit_of(entry, source);
            previous = unit_snapshot(self, runner, entry.declarations);
        }
        if (!entry.loaded_noted) { note_loaded_unit(held, source); }   // after the re-run test: noting numbers the unit
        detail::load_phase_scope running(collector(), entry.source_path, load_phase::run);
        if (static_locals_used_) { entry.keeps_statics |= detail::place_static_locals(entry.declarations, self, unit_of(entry, source)); }
        const uint32_t unit = unit_of(entry, source);
        script_value result = run_declaring(self, entry, unit, textual, [&] { return self.execute_parsed(entry.declarations, compiled_slot, instanceVars, unit, textual); });
        claim_unit_declarations(entry);
        if (previous) { run_reload_hook(self, *entry.reload_hook, runner, std::move(*previous)); }
        return result;
    }

    // Keyed on (sourcePath, content) so identical text under different paths does not
    // alias one AST (each AST is stamped with its own filename — breakpoints/traces
    // stay distinct). The INDEX is a constant-time discriminator, not a digest: lengths
    // + 24 sampled content bytes narrow the ≤64-node flat scan, then ONE memcmp against
    // the stored source verifies exactly — no content hashing anywhere on the hot path,
    // and change detection stays byte-exact (hot-reload semantics). A discriminator
    // collision just keeps scanning; memcmp is the arbiter.
    static void content_samples(const std::string& source, uint64_t& head, uint64_t& mid, uint64_t& tail) {
        head = mid = tail = 0;
        const char* data = source.data();
        size_t n = source.size();
        if (n >= 8) {
            std::memcpy(&head, data, 8);
            std::memcpy(&mid, data + (n / 2) - 4, 8);
            std::memcpy(&tail, data + n - 8, 8);
        } else if (n > 0) {
            std::memcpy(&head, data, n);
        }
    }

    struct script_cache_node {
        uint64_t path_len = 0;
        uint64_t content_len = 0;
        uint64_t head = 0, mid = 0, tail = 0;
        std::string path;
        std::string source;
        std::shared_ptr<script_cache_entry> entry;
        bool replaced = false;   // another text of its path was stored after it
    };
    std::vector<script_cache_node> script_cache;
    // A text that declares no name and keeps no static runs alike under another number: what the engine keeps by its number goes
    // with its parse, so a host that builds a text for each call grows no table
    void forget_text(const script_cache_node& node) {
        const uint32_t unit = node.entry->unit;
        if (unit == 0 || node.path != "<script>" || node.entry->keeps_statics || !declared_names_.forget(unit)) { return; }
        unit_index_.erase(std::string("\n").append(node.source));
        unit_runs_.erase(unit);
    }
    // Room for one more: script_cache_max bounds what no program holds. A file the pools hold stays at its last text, however many
    // they are (a program is gathered whole before its first file runs, so one file evicted would have each parsed twice)
    void make_cache_room(const std::string& path) {
        for (auto& node : script_cache) { node.replaced = node.replaced || node.path == path; }
        while (script_cache.size() >= script_cache_max) {
            size_t counted = 0, victim = 0;
            for (size_t i = 0; i < script_cache.size(); ++i) {
                if (!script_cache[i].replaced && pooled_unit_keys_.count(script_cache[i].path)) { continue; }
                if (counted++ == 0 || script_cache[i].entry->last_used < script_cache[victim].entry->last_used) { victim = i; }
            }
            if (counted < script_cache_max) { return; }
            forget_text(script_cache[victim]);
            script_cache[victim] = std::move(script_cache.back());
            script_cache.pop_back();
        }
    }

    detail::include_place place_at(const std::shared_ptr<environment>& in) const { return {in, in && in->program_top() ? &program_names_ : nullptr, nullptr, {}}; }
    // The names around an include as its file finds them: a lambda that captures by default holds, once it is made, what its code names
    std::shared_ptr<const include_names> names_held(const block_include& at_site) const {
        auto result = std::make_shared<include_names>(at_site.around);
        const auto held = [&](const std::string& name) {
            const auto id = string_symbolizer_.find(name);
            for (environment* e = at_site.in; id && e && !e->is_program_scope(); e = e->parent_raw()) { if (e->declares(*id)) { return true; } }
            return false;
        };
        for (auto& seen : result->seen) {
            if (seen.held_out == include_names::barrier::default_capture && held(seen.spelled)) { seen.held_out = include_names::barrier::none; }
        }
        if (result->object == include_names::barrier::default_capture && at_site.in->get_value_ptr(string_symbolizer_.get_this_id())) { result->object = include_names::barrier::none; }
        return result;
    }
    // An entry read and judged for one place stands at another that holds the same of the names it asked for
    bool judged_alike(const script_cache_entry& entry, const detail::include_place& place) const {
        if (entry.place.around != place.around && !(entry.place.around && place.around && *entry.place.around == *place.around)) { return false; }
        if (!entry.checked) { return true; }
        if (!place.given()) { return entry.place.names.empty(); }
        return std::all_of(entry.asked.begin(), entry.asked.end(), [&](const std::string& n) {
            const auto judged = entry.place.names.find(n);
            return place.holds(*self_, n) == (judged != entry.place.names.end() ? judged->second : detail::include_place::found{});
        });
    }
    std::shared_ptr<script_cache_entry> find_cached_script(const std::string& sourcePath, const std::string& source, const detail::include_place& place = {}) {
        uint64_t head, mid, tail;
        content_samples(source, head, mid, tail);
        for (size_t i = 0; i < script_cache.size(); ++i) {
            auto& node = script_cache[i];
            if (node.content_len != source.size() || node.path_len != sourcePath.size() ||
                node.head != head || node.mid != mid || node.tail != tail) {
                continue;
            }
            if (std::memcmp(node.path.data(), sourcePath.data(), sourcePath.size()) != 0 ||
                std::memcmp(node.source.data(), source.data(), source.size()) != 0) {
                continue;   // discriminator collision: memcmp is the arbiter, keep scanning
            }
            if (!judged_alike(*node.entry, place)) { continue; }
            if (node.entry->epoch != script_cache_epoch || parse_moved(*node.entry)) {
                script_cache[i] = std::move(script_cache.back());
                script_cache.pop_back();
                return nullptr;
            }
            node.entry->last_used = ++script_cache_clock;
            return node.entry;
        }
        return nullptr;
    }

    // the files a parse spliced into function bodies, each under the stamp the spliced text was loaded with; a later stamp
    // change makes the entry stale
    void stamp_spliced(script_cache_entry& entry, const std::vector<closure_stamp>& files) {
        entry.spliced_stamps = files;
    }
    static constexpr char k_generic_definitions = '<';   // leads an outside name that stands for a generic's definitions: no name is spelled so
    static bool rests_on_generics(const std::vector<closure_stamp>& files) {
        return std::any_of(files.begin(), files.end(), [](const closure_stamp& s) { return s.text; });
    }
    // A loaded cache's instances of other units' generics stand under its stamp alone. Once its program is pooled, a name its
    // check resolved outside the unit that resolves otherwise (a generic declared otherwise among them), or an instance the
    // unit makes again here, has the unit parsed again: a parse makes the instances this program's declarations make.
    bool outside_instances_moved(script_cache_entry& entry) {
        if (!settle_parses_ || entry.checked || !(entry.stamp_loaded || entry.cache_unstamped) || !rests_on_generics(entry.spliced_stamps)) { return false; }
        return !entry.stamp_loaded || outside_key(*self_, entry.context.outside) != entry.context.outside_key || remakes_instances(*self_, entry.declarations);
    }
    // A cached parse no longer stands for its text: an include it spliced changed, or a namespace class or enum it asked about is answered otherwise
    bool parse_moved(script_cache_entry& entry) {
        for (const auto& s : entry.spliced_stamps) { uint64_t mtime = 0, size = 0; if (!stat_mtime_size(s.path, mtime, size) || mtime != s.mtime || size != s.size) return true; }
        if (less_moved(entry.declarations, entry.context) || outside_instances_moved(entry)) { return true; }
        if (entry.context.namespace_queries.empty()) { return false; }
        const size_t classes = namespace_class_count();
        if (classes == entry.namespace_classes) { return false; }
        if (namespace_answers(entry.context.namespace_queries) != entry.context.namespace_answers) { return true; }
        entry.namespace_classes = classes;
        return false;
    }
    // A parse's namespace-class questions (parser::namespace_queries) as the engine answers them now, '1' where the class or enum
    // exists (an earlier run defined it, or a unit of the program declares it)
    std::string namespace_answers(const std::vector<std::string>& queries) const {
        std::string result;
        result.reserve(queries.size());
        for (const auto& q : queries) { result.push_back(namespace_class_known(q) ? '1' : '0'); }
        return result;
    }
    // "outer::inner" opens a namespace; a bare "inner": some namespace nested in another ends in it
    bool nested_namespace_known(std::string_view path) const {
        const size_t cut = path.rfind("::");
        if (cut != std::string_view::npos) {
            if (program_names_.count(std::string(path) + "::") != 0) { return true; }
            const auto id = string_symbolizer_.find(path);
            return id && script_namespaces_.count(*id) != 0;
        }
        if (pooled_nested_namespaces_.count(std::string(path)) != 0) { return true; }
        const std::string ending = "::" + std::string(path);
        return std::any_of(script_namespaces_.begin(), script_namespaces_.end(), [&](const auto& entry) {
            const std::string_view held = string_symbolizer_.get_string(entry.first);
            return held.size() > ending.size() && held.compare(held.size() - ending.size(), ending.size(), ending) == 0;
        });
    }
    // Some class or enum of the program is declared in a class: under that name, or, for an empty one, at all
    bool nested_class_known(std::string_view name) const {
        if (name.empty() ? !pooled_nested_classes_.empty() : pooled_nested_classes_.count(std::string(name)) != 0) { return true; }
        return std::any_of(class_registry_.script_classes_.begin(), class_registry_.script_classes_.end(), [&](const auto& held) {
            return held.second && (name.empty() ? !held.second->nested_types().empty() : held.second->nested_types().count(name) != 0);
        });
    }
    std::string class_member(std::string_view cls, std::string_view name) const {
        return detail::class_member(program_classes_, cls, name, [&](const std::string& held) { return defined_class_member(held, name); });
    }
    std::string defined_class_member(const std::string& cls, std::string_view name) const {
        if (name.substr(0, 1) == ":" && name.substr(1) == cls) { return std::string(name); }
        const auto def = self_->get_class_definition(cls);
        if (!def) { return {}; }
        if (const auto nested = def->nested_types().find(name); nested != def->nested_types().end()) { return (nested->second ? "C" : "c") + cls; }
        if (const auto id = string_symbolizer_.find(name)) {
            if (def->is_static_field(*id) || def->has_static_method(*id)) { return "s" + cls; }
            if (def->chain_declares_field(*id)) { return "f" + cls; }
            if (def->method_ptr(*id)) { return "m" + cls; }
        }
        for (const auto& parent : def->get_parent_classes()) {
            if (std::string found = defined_class_member(parent->get_name(), name); !found.empty()) { return found; }
        }
        return {};
    }
    bool namespace_class_known(std::string_view query) const {
        if (query.substr(0, 2) == "::") { return nested_class_known(query.substr(2)); }
        if (const size_t asked = query.find('='); asked != std::string_view::npos) {
            const size_t cut = query.find('|');
            return class_member(query.substr(0, cut), query.substr(cut + 1, asked - cut - 1)) == query.substr(asked + 1);
        }
        if (query.size() > 2 && query.compare(query.size() - 2, 2, "::") == 0) { return nested_namespace_known(query.substr(0, query.size() - 2)); }
        const size_t cut = query.rfind("::");
        const std::string spelled(query);
        if (cut == std::string_view::npos ? pooled_namespace_classes_.count(spelled) != 0 : program_classes_.count(spelled) != 0 || program_enums_.count(spelled) != 0) { return true; }
        if (pooled_namespace_generics_.count(spelled) != 0) { return true; }   // a generic class is a class of its namespace
        const auto name = string_symbolizer_.find(cut == std::string_view::npos ? query : query.substr(cut + 2));
        if (!name) { return false; }
        const auto declares = [&](const std::shared_ptr<script_namespace_data>& space) { return space && (space->classes.count(*name) != 0 || space->enums.count(*name) != 0); };
        if (cut == std::string_view::npos) {
            return std::any_of(script_namespaces_.begin(), script_namespaces_.end(), [&](const auto& entry) { return declares(entry.second); });
        }
        const auto space = string_symbolizer_.find(query.substr(0, cut));
        if (!space) { return false; }
        const auto it = script_namespaces_.find(*space);
        return it != script_namespaces_.end() && declares(it->second);
    }
    // namespaces, and the classes and enums in them, are only ever added and the pools count their own moves, so an unchanged count answers every question as before
    size_t namespace_class_count() const {
        size_t result = pooled_class_moves_ + script_namespaces_.size() + class_registry_.script_classes_.size();
        for (const auto& [id, space] : script_namespaces_) { if (space) { result += space->classes.size() + space->enums.size(); } }
        return result;
    }
    // A bite's parse read a bare class or enum name inside a namespace by namespace classes and enums this engine answers
    // otherwise: its text would parse otherwise here, and the bite carries no text to parse again
    [[noreturn]] void refuse_namespace_answers(const detail::jaibite_context& context, const std::string& answers) {
        check_report report;
        for (size_t i = 0; i < context.namespace_queries.size() && i < answers.size(); ++i) {
            if (i < context.namespace_answers.size() && context.namespace_answers[i] == answers[i]) { continue; }
            const std::string& query = context.namespace_queries[i];
            const bool saved = i < context.namespace_answers.size() && context.namespace_answers[i] == '1';
            if (const size_t cut = query.find('|'); cut != std::string::npos) {
                const std::string name = query.substr(cut + 1, query.find('=') - cut - 1);
                report.diagnostics.push_back({check_diagnostic::level::error, 0, 0, "the bite was parsed where class '" + query.substr(0, cut) + "' had " +
                                              (name[0] == ':' ? "other bases" : "another '" + name + "' or none") + ": save it again from source"});
                continue;
            }
            if (query.size() > 2 && query.compare(query.size() - 2, 2, "::") == 0) {
                const std::string path = query.substr(0, query.size() - 2);
                const std::string nested = path.find("::") == std::string::npos ? "a namespace nested in another ending in '" + path + "'" : "'" + path + "' a namespace";
                report.diagnostics.push_back({check_diagnostic::level::error, 0, 0, "the bite was parsed " + std::string(saved ? "with " : "without ") + nested + "; here " +
                                              (saved ? "there is none" : "there is one") + ": save it again from source"});
                continue;
            }
            const size_t cut = query.rfind("::");
            const std::string what = cut == std::string::npos
                ? std::string(saved ? "a namespace declared class or enum '" : "no namespace declared class or enum '") + query + "'; here " + (saved ? "none does" : "one does")
                : "'" + query + "' " + (saved ? "was" : "was not") + " a class or an enum (a bare '" + query.substr(cut + 2) + "' inside namespace '" + query.substr(0, cut) +
                  "' names it); here it " + (saved ? "is not" : "is");
            report.diagnostics.push_back({check_diagnostic::level::error, 0, 0, "the bite was parsed where " + what + ": save it again from source"});
        }
        last_check_ = report;
        throw static_check_error("static check failed:\n" + report.format());
    }
    void note_parse_context(script_cache_entry& entry, const parser& prs) {
        entry.context.namespace_queries = prs.namespace_queries();
        entry.context.namespace_answers = namespace_answers(entry.context.namespace_queries);
        entry.namespace_classes = namespace_class_count();
        entry.context.less_queries = prs.less_queries();
        entry.context.less_answers = prs.less_answers();
        entry.context.less_settled = prs.less_settled();
    }
    static uint64_t mix_key(uint64_t h, uint64_t x) {
        h ^= x + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xBF58476D1CE4E5B9ull;
        return h ^ (h >> 31);
    }
    // A unit as the program pools hold it: its text and the namespace answers its parse rests on
    uint64_t unit_key(script_cache_entry& entry, std::string_view source) {
        const auto& id = identity_of(entry, source);
        uint64_t key = mix_key(mix_key(id.size, id.hash), detail::jaibite_identity_of(entry.context.namespace_answers).hash);
        for (const auto& q : entry.context.namespace_queries) { if (q.find('=') != std::string::npos) { key = mix_key(key, detail::jaibite_identity_of(q).hash); } }
        return entry.context.less_queries.empty() ? key : mix_key(key, detail::jaibite_identity_of(entry.context.less_answers).hash + entry.context.less_settled);
    }
    // The unit that ran a declaration the engine holds, by its key; 0 when no unit that ran is it (the host's)
    uint64_t ran_unit_key(uint32_t unit) {
        auto it = loaded_units_.find(unit);
        if (it == loaded_units_.end() || !it->second.entry) {
            const auto dropped = dropped_unit_keys_.find(unit);
            return dropped == dropped_unit_keys_.end() ? 0 : dropped->second;
        }
        return it->second.entry->from_bite ? 0 : unit_key(*it->second.entry, it->second.source);
    }
    // A value the engine holds under a name as the checker reads it: its slot's kind and type, a script callable by the unit
    // that declared it
    uint64_t value_signature(const script_value& value) {
        const type_info* ti = value.get_type_info();
        const script_value& held = value.deref();
        uint64_t result = mix_key(uint64_t(value.is_cpp_bound()) | uint64_t(value.is_reference()) << 1 | uint64_t(ti && ti->dynamic_slot) << 2 |
                                  uint64_t(held.is_function()) << 3, ti ? detail::jaibite_identity_of(ti->spelling()).hash : 0);
        if (!held.is_function()) { return result; }
        const auto* thunk = held.as_function().target<script_callable_thunk>();
        if (!thunk) { return mix_key(result, 1); }
        const script_callable& p = thunk->payload;
        result = mix_key(result, uint64_t(p.kind));
        switch (p.kind) {
            case script_callable::kind_type::function: return p.fn ? mix_key(result, ran_unit_key(p.fn->unit.id)) : result;
            case script_callable::kind_type::method:
            case script_callable::kind_type::static_method: return p.ast() ? mix_key(result, ran_unit_key(p.ast()->unit.id)) : result;
            case script_callable::kind_type::constructor: return p.cls() ? mix_key(result, ran_unit_key(p.cls()->unit().id)) : result;
            case script_callable::kind_type::overload_set: {
                uint64_t members = 0;
                if (p.overloads()) { for (const auto& m : p.overloads()->members) { members += mix_key(0xF5, m ? ran_unit_key(m->unit.id) : 0); } }
                return mix_key(result, members);
            }
            default: return result;
        }
    }
    uint64_t param_signature(engine& self, const param_type_info& param) {
        uint64_t result = (uint64_t(param.base_type) + 1) | uint64_t(param.written) << 32;
        if (param.base_type == script_value_type::jai_int_type) {   // a C++ enum's: its script name when a registrar declared it
            if (const type_info* host_enum = param.cpp_type != std::type_index(typeid(void)) ? detail::engine_access::host_enum_type(self, param.cpp_type) : nullptr) {
                result = mix_key(result, detail::jaibite_identity_of(host_enum->type_name).hash);
            }
        } else if (param.cpp_type != std::type_index(typeid(void))) {
            const auto def = self.get_class_definition_by_type(param.cpp_type);
            result = mix_key(result, detail::jaibite_identity_of(def ? std::string_view(def->get_name()) : std::string_view(param.cpp_type.name())).hash);
        }
        return result;
    }
    uint64_t overload_signature(engine& self, size_t arity, const std::vector<param_type_info>& params, const param_type_info& result_type) {
        uint64_t result = mix_key(arity, param_signature(self, result_type));
        for (const auto& p : params) { result = mix_key(result, param_signature(self, p)); }
        return result;
    }
    // A host class's bound tables as the checker reads them: methods by overload, static methods by parameters, fields and
    // properties, its bases'; sums keep it independent of table order
    uint64_t host_class_signature(engine& self, const class_definition& cls, int depth) {
        const auto name_hash = [this](uint64_t id) { return detail::jaibite_identity_of(string_symbolizer_.get_string(id)).hash; };
        uint64_t methods = 0;
        for (const auto& [id, by_arity] : cls.cpp_method_overload_table()) {
            for (const auto& [arity, entries] : by_arity) {
                for (const auto& e : entries) { methods += mix_key(name_hash(id), overload_signature(self, arity, e.param_types, e.result)); }
            }
        }
        for (const auto& [id, value] : cls.method_values()) { methods += mix_key(name_hash(id), 3); }
        for (const auto& [id, value] : cls.static_method_values()) {
            const auto* const params = cls.static_method_params(id);
            methods += mix_key(name_hash(id), mix_key(5, params ? overload_signature(self, params->size(), *params, {}) : SIZE_MAX));
        }
        uint64_t fields = 0;
        for (const auto& [id, value] : cls.get_all_field_defaults()) { fields += mix_key(name_hash(id), cls.is_read_only_property(id) ? 7 : 9); }
        for (const auto& name : cls.get_property_names(false)) { fields += mix_key(detail::jaibite_identity_of(name).hash, 11); }
        for (const auto name : cls.get_static_field_names()) { fields += mix_key(detail::jaibite_identity_of(name).hash, 13); }
        uint64_t result = mix_key(mix_key(uint64_t(cls.strict_signatures()), methods), fields);
        if (depth < 32) {
            for (const auto& parent : cls.get_parent_classes()) {
                if (parent) { result = mix_key(result, mix_key(detail::jaibite_identity_of(parent->get_name()).hash, host_class_signature(self, *parent, depth + 1))); }
            }
        }
        return result;
    }
    // A host class's tables digested once while the registration surface and its own method and field epochs stand
    struct host_class_entry {
        uint64_t surface = UINT64_MAX, methods = 0, fields = 0, digest = 0;
    };
    std::unordered_map<const class_definition*, host_class_entry> host_classes_;
    // A name's host registrations as the checker reads them (host_function_signatures, host_function_result, a host class's
    // tables); a name the host never registered costs three lookups
    uint64_t host_signature(engine& self, const std::string& name) {
        uint64_t result = 0;
        if (auto it = overloadedFunctions.find(name); it != overloadedFunctions.end()) {
            for (const auto& o : it->second.overloads) { result += overload_signature(self, o.argCount, o.paramTypes, {}); }
        } else if (auto arity = functionArities.find(name); arity != functionArities.end()) {
            result = mix_key(arity->second, 0);
        }
        if (auto found = host_results_.find(name); found != host_results_.end()) {
            result = mix_key(result, uint64_t(found->second.kind) + 1);
            if (found->second.object) [[unlikely]] {
                result = mix_key(result, mix_key(detail::jaibite_identity_of(found->second.object->type_name).hash, found->second.object_arity));
            }
        }
        if (auto found = classes.find(name); found != classes.end() && found->second && found->second->is_cpp_class()) {
            const class_definition& cls = *found->second;
            host_class_entry& entry = host_classes_[&cls];
            if (entry.surface != check_surface_epoch_ || entry.methods != cls.method_epoch() || entry.fields != cls.field_shape_epoch()) {
                entry = {check_surface_epoch_, cls.method_epoch(), cls.field_shape_epoch(), host_class_signature(self, cls, 0)};
            }
            result = mix_key(result, entry.digest);
        }
        return result;
    }
    // What a check can learn about a name outside the unit asking (check_options::outside): the program's declarations of it by
    // their units, the engine's cell, registrations by their signatures, script class and namespace of that name, the namespace
    // member a qualified name spells, each script declaration by the unit that ran it. Equal signatures answer every question alike.
    uint64_t outside_signature(engine& self, const std::string& name) {
        uint64_t result = detail::jaibite_identity_of(name).hash;
        const auto fold = [&result](uint64_t x) { result = mix_key(result, x); };
        if (!name.empty() && name.front() == k_generic_definitions) {   // the definitions the engine holds of a generic (check_entry adds the name)
            if (auto held = generics_.find(name.substr(1)); held != generics_.end()) { for (const auto& g : held->second) { fold(g->stamp); } }
            return result;
        }
        fold(program_names_.count(name));
        if (auto it = program_name_units_.find(name); it != program_name_units_.end()) {
            uint64_t units = 0;
            for (const auto& [path, key] : it->second) { units += mix_key(key, 0); }
            fold(units);
        }
        fold(uint64_t(overloadedFunctions.count(name)) | uint64_t(functionArities.count(name)) << 1 | uint64_t(classes.count(name)) << 2 |
             uint64_t(registeredTemplateTypes.count(name)) << 3 | uint64_t(self.is_const_global(name)) << 4);
        fold(host_signature(self, name));
        if (const auto id = string_symbolizer_.find(name)) {
            if (const script_value* cell = global_environment_->get_value_ptr(*id)) { fold(value_signature(*cell)); }
            if (auto it = script_namespaces_.find(*id); it != script_namespaces_.end() && it->second) { fold(0x51); }
            if (enum_names_.count(*id)) { fold(0xE1); }
        }
        if (auto c = class_registry_.find_script_class(name)) { fold(mix_key(0xC1, ran_unit_key(c->unit().id))); }
        if (const size_t cut = name.rfind("::"); cut != std::string::npos) {
            const auto space = string_symbolizer_.find(std::string_view(name).substr(0, cut));
            const auto member = string_symbolizer_.find(std::string_view(name).substr(cut + 2));
            const auto it = space ? script_namespaces_.find(*space) : script_namespaces_.end();
            if (member && it != script_namespaces_.end() && it->second) {
                const script_namespace_data& ns = *it->second;
                if (auto f = ns.functions.find(*member); f != ns.functions.end()) {
                    for (const auto& decl : f->second) { fold(mix_key(0xF1, decl ? ran_unit_key(decl->unit.id) : 0)); }
                }
                if (auto v = ns.variables.find(*member); v != ns.variables.end()) {   // its kind too: the checker types a host's value by it
                    fold(mix_key(0xB1, mix_key(value_signature(v->second), uint64_t(v->second.deref().raw_storage_index()))));
                }
                if (auto c = ns.classes.find(*member); c != ns.classes.end() && c->second) { fold(mix_key(0xC2, ran_unit_key(c->second->unit().id))); }
                if (auto h = ns.signatures.find(*member); h != ns.signatures.end()) {
                    const host_entry_signature& sig = h->second;
                    fold(mix_key(uint64_t(sig.min_args) | uint64_t(sig.max_args) << 8 | uint64_t(sig.result_follows_first) << 16 |
                                 uint64_t(sig.nodiscard) << 17 | uint64_t(sig.in_place_twin) << 18, uint64_t(sig.result)));
                    for (const auto p : sig.params) { fold(uint64_t(p) + 1); }
                    fold(detail::jaibite_identity_of(sig.result_class).hash);
                }
            }
        }
        for (const auto& [index, refusal] : self.constant_argument_indexes(name)) { fold(mix_key(0xA1, index)); }
        if (nodiscard_callables_.count(name)) { fold(0xD1); }
        if (library_classes_.count(name)) { fold(0xD3); }
        if (auto typed = type_result_callables_.find(name); typed != type_result_callables_.end()) { fold(mix_key(0xD2, typed->second)); }
        if (name == detail::k_outside_constants) {
            std::vector<const std::pair<const std::string, std::vector<std::string>>*> texts;
            for (const auto& entry : self.constant_texts_by_name()) { texts.push_back(&entry); }
            std::sort(texts.begin(), texts.end(), [](const auto* a, const auto* b) { return a->first < b->first; });
            for (const auto* entry : texts) {
                fold(detail::jaibite_identity_of(entry->first).hash);
                for (const auto& text : entry->second) { fold(detail::jaibite_identity_of(text).hash); }
            }
        }
        return result;
    }
    // The key of a clean check's context: what each name it resolved outside the unit resolves to now
    uint64_t outside_key(engine& self, const std::vector<std::string>& names) {
        uint64_t result = names.size();
        for (const auto& n : names) { result = mix_key(result, outside_signature(self, n)); }
        return result;
    }
    std::shared_ptr<script_cache_entry> store_cached_script(const std::string& sourcePath, const std::string& source, std::vector<declaration_ptr> decls) {
        make_cache_room(sourcePath);
        auto entry = std::make_shared<script_cache_entry>();
        entry->declarations = std::move(decls);
        entry->source_path = sourcePath;
        entry->epoch = script_cache_epoch;
        entry->last_used = ++script_cache_clock;
        script_cache_node node;
        node.path_len = sourcePath.size();
        node.content_len = source.size();
        content_samples(source, node.head, node.mid, node.tail);
        node.path = sourcePath;
        node.source = source;
        node.entry = entry;
        script_cache.push_back(std::move(node));
        return entry;
    }

    // File fast lane (engine::execute_file): canonical-path keyed, gated by ONE stat.
    // Reuse touches zero file bytes; stamp-equal content is verified by a single
    // read+memcmp after the initial store (same-tick-edit hazard), then trusted while
    // the (mtime, size) stamp is equal. Any other stamp, older included, = stale.
    struct file_cache_node {
        uint64_t mtime = 0;
        uint64_t size = 0;
        bool verified = false;        // one-shot equal-stamp re-read confirmed the content
        std::string attributed_path;  // as-given spelling the cached AST was stamped with
        std::string source;           // for the verify memcmp + check-report formatting
        std::shared_ptr<script_cache_entry> entry;
    };
    std::unordered_map<std::string, file_cache_node> file_script_cache;
    std::unordered_map<std::string, std::string> canonical_path_cache;   // as-given -> weakly_canonical

    // One stat of a file or folder: on Windows the times are 100 ns FILETIME ticks (the import cache's stamp unit)
    struct entry_stat {
        bool is_directory = false;
        uint64_t size = 0;
        int64_t modified_ms = 0;   // since the Unix epoch
        bool has_created = false;
        int64_t created_ms = 0;
        uint64_t mtime_ticks = 0;
    };
    static bool stat_entry(const std::string& path, entry_stat& out) {
#ifdef _WIN32
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        std::filesystem::path widePath(path);
        if (!GetFileAttributesExW(widePath.c_str(), GetFileExInfoStandard, &fad)) {
            return false;
        }
        const auto ticks = [](const FILETIME& ft) { return (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime; };
        const auto unix_ms = [](uint64_t t) { return (static_cast<int64_t>(t) - 116444736000000000LL) / 10000; };
        out.is_directory = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out.size = out.is_directory ? 0 : (uint64_t(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        out.mtime_ticks = ticks(fad.ftLastWriteTime);
        out.modified_ms = unix_ms(out.mtime_ticks);
        out.has_created = true;
        out.created_ms = unix_ms(ticks(fad.ftCreationTime));
        return true;
#else
        struct stat st{};
        if (::stat(path.c_str(), &st) != 0) { return false; }
        out.is_directory = S_ISDIR(st.st_mode);
        out.size = out.is_directory ? 0 : static_cast<uint64_t>(st.st_size);
#ifdef __APPLE__
        out.modified_ms = static_cast<int64_t>(st.st_mtimespec.tv_sec) * 1000 + st.st_mtimespec.tv_nsec / 1000000;
        out.has_created = true;
        out.created_ms = static_cast<int64_t>(st.st_birthtimespec.tv_sec) * 1000 + st.st_birthtimespec.tv_nsec / 1000000;
#else
        out.modified_ms = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000 + st.st_mtim.tv_nsec / 1000000;
#endif
        return true;
#endif
    }

    // mtime (100 ns FILETIME on Windows) + size from a single syscall. false = file
    // unreachable; callers fall back to the legacy read path (today's error text).
    static bool stat_file(const std::string& path, uint64_t& mtime, uint64_t& size) {
#ifdef _WIN32
        entry_stat st;
        if (!stat_entry(path, st) || st.is_directory) {
            return false;
        }
        mtime = st.mtime_ticks;
        size = st.size;
        return true;
#else
        std::error_code timeEc, sizeEc;
        auto writeTime = std::filesystem::last_write_time(path, timeEc);
        auto byteSize = std::filesystem::file_size(path, sizeEc);
        if (timeEc || sizeEc) {
            return false;
        }
        mtime = uint64_t(writeTime.time_since_epoch().count());
        size = uint64_t(byteSize);
        return true;
#endif
    }

    std::shared_ptr<jai::http_transport> http_transport;

    // A file's stamp through the host's engine::file_stamp_source, else the file system's
    engine::file_stamp_reading file_stamp_source;
    bool stat_mtime_size(const std::string& path, uint64_t& mtime, uint64_t& size) const {
        if (stamp_window_) {
            if (const auto it = window_stamps_.find(path); it != window_stamps_.end()) {
                if (it->second.stamped) { mtime = it->second.mtime; size = it->second.size; }
                return it->second.stamped;
            }
        }
        return stat_now(path, mtime, size);
    }
    bool stat_now(const std::string& path, uint64_t& mtime, uint64_t& size) const {
        detail::load_collector* report = collector();
        bool stamped = false;
        if (report) [[unlikely]] {
            detail::load_phase_scope querying(report, load_phase::stamp_query);
            stamped = query_stamp(path, mtime, size);
            if (stamped) { report->retarget(report->row_of(path)); }   // a file that is not there has no row
        } else {
            stamped = query_stamp(path, mtime, size);
        }
        if (stamp_window_) { window_stamps_[path] = stamped ? detail::text_stamp{mtime, size, true} : detail::text_stamp{}; }
        return stamped;
    }
    // While no script code has run since a load began (its gather, its imports' freshness checks, its reads), each file's stamp
    // is asked once: a run closes the window, since its code may save a file the load reads again, and so does the end of the
    // load that opened it
    mutable std::unordered_map<std::string, detail::text_stamp> window_stamps_;
    bool stamp_window_ = false;
    bool open_stamp_window() {
        if (stamp_window_ || region_active()) { return false; }
        stamp_window_ = true;
        return true;
    }
    void close_stamp_window() {
        stamp_window_ = false;
        window_stamps_.clear();
    }
    // A file the loader read within racy_window of its last write (git's racy index): a write of the same length in that tick keeps
    // the file system's stamp, so the engine's stamp of it takes the bytes' hash in while that stamp stands. The bytes it was read
    // with keep the plain stamp; others are told apart by their hash. Once the window has passed with those bytes, the entry goes.
    struct racy_file {
        uint64_t mtime = 0, size = 0;
        uint64_t read_hash = 0;
    };
    mutable std::unordered_map<std::string, racy_file> racy_files_;
    static uint64_t file_bytes_hash(const std::string& bytes) { return uint64_t(std::hash<std::string_view>{}(bytes)); }
    // the file system's clock, in its stamps' units, and how close to it a stamp is racy (2 s covers the coarsest file systems)
    static bool stamp_is_racy(uint64_t mtime) {
#ifdef _WIN32
        FILETIME now_time{};
        GetSystemTimePreciseAsFileTime(&now_time);
        const uint64_t now = (uint64_t(now_time.dwHighDateTime) << 32) | now_time.dwLowDateTime;
        const uint64_t window = 20000000;   // 2 s of 100 ns ticks
#else
        const uint64_t now = uint64_t(std::filesystem::file_time_type::clock::now().time_since_epoch().count());
        const uint64_t window = uint64_t(std::chrono::duration_cast<std::filesystem::file_time_type::duration>(std::chrono::seconds(2)).count());
#endif
        return mtime + window > now;
    }
    JAI_NOINLINE void racy_stamp(const std::string& path, uint64_t& mtime, uint64_t size) const {
        const auto it = racy_files_.find(path);
        if (it == racy_files_.end()) { return; }
        if (it->second.mtime != mtime || it->second.size != size) {   // a later write moved the stamp
            racy_files_.erase(it);
            return;
        }
        std::ifstream file(path, std::ios::binary);
        std::stringstream bytes;
        bytes << file.rdbuf();
        const uint64_t hash = file_bytes_hash(std::move(bytes).str());
        if (hash != it->second.read_hash) {
            mtime ^= hash | 1;
        } else if (!stamp_is_racy(mtime)) {
            racy_files_.erase(it);   // past the window with the bytes it was read with: a later write moves the stamp
        }
    }
    void note_racy_read(const std::string& path, const detail::text_stamp& stamp, const std::string& bytes) {
        if (file_stamp_source || !stamp.stamped || racy_files_.count(path) || !stamp_is_racy(stamp.mtime)) { return; }
        racy_files_[path] = racy_file{stamp.mtime, stamp.size, file_bytes_hash(bytes)};
    }
    bool query_stamp(const std::string& path, uint64_t& mtime, uint64_t& size) const {
        if (!file_stamp_source) {
            if (!stat_file(path, mtime, size)) { return false; }
            if (!racy_files_.empty()) [[unlikely]] { racy_stamp(path, mtime, size); }
            return true;
        }
        const std::optional<engine::file_stamp> stamp = file_stamp_source(path);
        if (!stamp) { return false; }
        mtime = stamp->mtime;
        size = stamp->size;
        return true;
    }

    // A load (an execute, or an import the host's call reached) reads each file once: the closure gather, the imports and
    // includes that run the gathered units and the gathers nested in them take a text loaded earlier in the load while the
    // file's stamp still matches the one it was loaded with. The texts go when the outermost load ends.
    struct load_text {
        bool held = false;
        uint64_t mtime = 0, size = 0;
        std::string text;
    };
    std::unordered_map<std::string, std::array<load_text, 2>> load_texts_;   // per file, by detail::source_mode
    uint32_t load_depth_ = 0;
    engine::source_file_observing source_file_observer;
    // The load report while it is on. One replaced in the middle of a load stays until the engine goes: its scopes are still open.
    std::unique_ptr<detail::load_collector> load_collector_;
    std::vector<std::unique_ptr<detail::load_collector>> retired_load_collectors_;
    detail::load_collector* collector() const noexcept {
        if (!load_collector_) [[likely]] { return nullptr; }
        return parallel_ && parallel_->active_region ? nullptr : load_collector_.get();
    }

    // What the platform's text mode reads of a file's bytes, as a script always was read: on Windows a "\r\n" is one '\n'
    // and the text ends at a Ctrl-Z; elsewhere the bytes
    static std::string text_mode_reading(std::string bytes) {
#ifdef _WIN32
        if (bytes.find_first_of("\r\x1A") == std::string::npos) { return bytes; }
        size_t kept = 0;
        for (size_t i = 0; i < bytes.size(); ++i) {
            const char c = bytes[i];
            if (c == '\x1A') { break; }
            if (c == '\r' && i + 1 < bytes.size() && bytes[i + 1] == '\n') { continue; }
            bytes[kept++] = c;
        }
        bytes.resize(kept);
#endif
        return bytes;
    }

    // THE source loader: the one place the engine, the parser and the template machinery open a source file (a root, a
    // module, an include, a file spliced into a function body, a template, a generic's file). It returns the file's bytes
    // with the stamp of exactly those bytes: the stamp is queried, the bytes are read, and the stamp queried again must
    // agree, or a save landed in between and the file is read again, k_source_load_tries times in all. A file whose stamp
    // moved during every read is unsettled: no read of it stands for a version of the file, so nothing is parsed, run or
    // remembered from it. Every stamp the engine remembers for a file is one returned here with the bytes it stands for.
    detail::loaded_source load_source(const std::string& path, detail::source_mode mode) {
        detail::load_collector* report = collector();
        detail::load_phase_scope reporting(report, load_phase::source_read);
        const auto report_row = [&]() -> load_report_row& {   // the file is there: the read is its own
            report->retarget(report->row_of(path));
            return report->row(report->current_row());
        };
        detail::loaded_source result;
        for (int attempt = 0; attempt < detail::k_source_load_tries; ++attempt) {
            detail::text_stamp before;
            before.stamped = stat_mtime_size(path, before.mtime, before.size);
            load_text* kept = nullptr;
            if (before.stamped && load_depth_ > 0) {
                kept = &load_texts_[path][static_cast<size_t>(mode)];
                if (kept->held && kept->mtime == before.mtime && kept->size == before.size) {
                    if (report) { ++report_row().source_reuses; }
                    result.status = detail::loaded_source::state::loaded;
                    result.stamp = before;
                    result.text = kept->text;
                    return result;
                }
            }
            std::string bytes;
            {
                ++source_reads_;
                std::ifstream file(path, std::ios::binary);
                if (!file.is_open()) { return result; }
                if (report) { ++report_row().source_reads; }
                std::stringstream buffer;
                buffer << file.rdbuf();
                bytes = std::move(buffer).str();
                if (report) { report_row().source_bytes = bytes.size(); }
            }
            detail::text_stamp after;
            after.stamped = stat_now(path, after.mtime, after.size);
            if (after.stamped != before.stamped || after.mtime != before.mtime || after.size != before.size) { continue; }
            if (source_file_observer) {
                source_file_observer(path, before.stamped ? std::optional<engine::file_stamp>(engine::file_stamp{before.mtime, before.size}) : std::nullopt, bytes);
            }
            note_racy_read(path, before, bytes);
            result.status = detail::loaded_source::state::loaded;
            result.stamp = before;
            result.text = mode == detail::source_mode::text ? text_mode_reading(std::move(bytes)) : std::move(bytes);
            if (kept) { *kept = {true, before.mtime, before.size, result.text}; }
            return result;
        }
        result.status = detail::loaded_source::state::unsettled;
        return result;
    }
    // a parse that met a file that never read whole is no verdict on the program's text
    static void refuse_unsettled(const parser& prs) {
        if (!prs.unsettled_file().empty()) { throw detail::source_unsettled(prs.unsettled_file()); }
    }
    // every file still carries the stamp it is remembered under
    bool stamps_stand(const std::vector<closure_stamp>& stamps) const {
        for (const auto& s : stamps) {
            uint64_t mtime = 0, size = 0;
            if (!stat_mtime_size(s.path, mtime, size) || mtime != s.mtime || size != s.size) { return false; }
        }
        return true;
    }
    struct load_scope {
        implementation& impl;
        const bool opened_window;
        explicit load_scope(implementation& a_impl) : impl(a_impl), opened_window(a_impl.open_stamp_window()) { ++impl.load_depth_; }
        load_scope(const load_scope&) = delete;
        load_scope& operator=(const load_scope&) = delete;
        ~load_scope() {
            if (opened_window) { impl.close_stamp_window(); }
            if (--impl.load_depth_ == 0) { impl.load_texts_.clear(); }
        }
    };
    // Jaibite disk cache (engine.hpp doc): <folder>/.cache/<file>.jaibite, or below the host's cache directory, maintained
    // for every file-based load. std::filesystem only; every touch is best-effort via error_code.
    bool jaibite_cache_enabled = true;
    bool library_names_open_ = false;   // engine::library_names_open: closed in a clone, whose host's initializer runs next
    size_t jaibite_cache_write_failures_ = 0;
    uint64_t jaibite_temporary_serial_ = 0;
    std::filesystem::path jaibite_cache_directory_;
    std::filesystem::path jaibite_cache_source_root_;

    std::string root_source_file_;   // engine::root_source_file
    std::function<std::string(const std::string&)> app_data_resolver;    // engine::app_directory_resolvers
    std::function<std::string(const std::string&)> app_cache_resolver;
    std::mutex app_resolver_lock;   // a parallel region's threads call a host resolver one at a time
    engine_time::clock_reading monotonic_clock, wall_clock;   // engine_time::source (empty = system)
    engine_time::clock_sleep sleep_clock;
    std::chrono::nanoseconds system_origin = std::chrono::steady_clock::now().time_since_epoch();
    std::chrono::nanoseconds entry_start{};
    uint64_t entry_generation = 0;
    uint64_t entry_generations_issued = 0;   // every entry takes the next: a suspended run's entry keeps its own number
    uint64_t stamped_generation = UINT64_MAX;
    bool entry_stamps = false;
    detail::run_registry runs;
    void note_root_source(const std::string& path) {
        if (path.empty() || path == "<script>") return;
        if (!backend || !backend->is_executing()) root_source_file_ = path;
    }

    // Class-shape cache validity (engine::class_definition_epoch): starts at 1 so a
    // cache initialized to epoch 0 always misses its first query.
    uint64_t class_definition_epoch_ = 1;
    uint64_t definition_epoch_ = 1;
    uint64_t fold_epoch_ = 1;
    uint64_t const_epoch_ = 1;
    std::unordered_set<const script_value*> const_cells_;
    std::unordered_set<const script_value*> function_cells_;
    // Shadowing units (environment::define_variable): a file by its lexically normal path, a
    // literal by its content, numbered at first execution; 0 is the host
    std::unordered_map<std::string, uint32_t> unit_index_;
    uint32_t unit_count_ = 0;
    struct unit_runs { uint64_t first = 0, last = 0; };
    std::unordered_map<uint32_t, unit_runs> unit_runs_;   // each unit's first execution (engine::unit_rerun) and its last (restamp_loaded)
    uint32_t unit_for(const std::string& key) {
        auto it = unit_index_.find(key);
        if (it != unit_index_.end()) { return it->second; }
        return unit_index_.emplace(key, ++unit_count_).first->second;
    }
    uint32_t unit_of(script_cache_entry& entry, std::string_view content) {
        if (entry.unit == 0) {
            entry.unit = entry.source_path == "<script>"
                ? unit_for(std::string("\n").append(content))
                : unit_for(std::filesystem::path(entry.source_path).lexically_normal().string());
        }
        return entry.unit;
    }
    uint64_t parameter_alias_binds_ = 0;
    bool parameter_alias_ = true;
    uint64_t local_alias_binds_ = 0;
    bool local_alias_ = true;

    static std::filesystem::path jaibite_cache_name(const std::filesystem::path& source) {
        std::filesystem::path result = source.filename();
        result += k_jaibite_extension;
        return result;
    }
    static std::filesystem::path jaibite_beside_file(const std::filesystem::path& source) {
        return source.parent_path() / k_jaibite_cache_folder / jaibite_cache_name(source);
    }
    // The source's folders below the host's cache directory: relative to the source root when it lies under it, else its
    // whole path with a drive or share as the first folder; a ".." step stays inside the directory as "^"
    std::filesystem::path jaibite_mirrored_file(const std::filesystem::path& source) const {
        namespace fs = std::filesystem;
        fs::path folders = source.lexically_normal().parent_path();
        if (!jaibite_cache_source_root_.empty()) {
            const fs::path relative = folders.lexically_relative(jaibite_cache_source_root_);
            if (!relative.empty() && *relative.begin() != fs::path("..")) { folders = relative; }
        }
        fs::path result = jaibite_cache_directory_;
        std::string drive = folders.root_name().string();
        drive.erase(std::remove_if(drive.begin(), drive.end(), [](char c) { return c == ':' || c == '/' || c == '\\'; }), drive.end());
        if (!drive.empty()) { result /= drive; }
        for (const auto& part : folders.relative_path()) {
            if (part.empty() || part == fs::path(".")) { continue; }
            result /= part == fs::path("..") ? fs::path("^") : part;
        }
        return result / jaibite_cache_name(source);
    }
    // Empty = no cache for this source: a .jaibite loaded as source keeps none
    std::filesystem::path jaibite_cache_file(const std::string& sourcePath) const {
        const std::filesystem::path source(sourcePath);
        if (source.extension() == k_jaibite_extension) { return {}; }
        if (jaibite_cache_directory_.empty()) { return outside_confined_roots(source) ? std::filesystem::path() : jaibite_beside_file(source); }
        return jaibite_mirrored_file(source);
    }

    static bool stat_cache_file(const std::filesystem::path& cacheFile, uint64_t& mtime, uint64_t& size) {
        return stat_file(cacheFile.string(), mtime, size);
    }
    const detail::jaibite_source_identity& identity_of(script_cache_entry& entry, std::string_view source) {
        if (!entry.identity_known) { entry.identity = detail::jaibite_identity_of(source); entry.identity_known = true; }
        return entry.identity;
    }

    // An in-memory hit rewrites its cache unless it is the file the entry last wrote or loaded, or a file whose header
    // records this source under this engine's registration fingerprint. Another registration's cache of the text is replaced
    // once, so the next load of this surface hits, and adopted after that, so engines of two surfaces sharing a file never
    // take turns rewriting it on every hit.
    bool cache_holds(const engine& self, script_cache_entry& entry, const std::filesystem::path& cacheFile, const std::string& source) {
        uint64_t mtime = 0, size = 0;
        if (!stat_cache_file(cacheFile, mtime, size)) { return false; }
        if (entry.cache_stamped && mtime == entry.cache_mtime && size == entry.cache_size && entry.cache_file == cacheFile) { return true; }
        if (!entry.spliced_stamps.empty()) { return false; }   // its header records the unit's text alone
        uint8_t header[detail::k_jaibite_header_size];
        std::ifstream file(cacheFile, std::ios::binary);
        if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) { return false; }
        uint64_t fingerprint = 0;
        detail::jaibite_source_identity recorded;
        if (!detail::read_jaibite_header(header, sizeof(header), fingerprint, recorded) || recorded != identity_of(entry, source)) {
            return false;
        }
        if (fingerprint != self.registration_fingerprint() && !entry.foreign_cache_replaced) { return false; }
        entry.cache_file = cacheFile;
        entry.cache_mtime = mtime;
        entry.cache_size = size;
        entry.cache_stamped = true;
        return true;
    }

    // Load a cache file into the normal parse-entry pipeline when its header records exactly this source (size and hash,
    // compared for equality: a file put in place with an older mtime, or restored with its old one, is judged by its
    // bytes) and this engine's registration fingerprint. nullptr = parse instead (absent, corrupt, truncated, another
    // version, another source, another surface); never throws, the source is still in hand. The deserialized AST
    // carries its saved filename stamps, so stack traces and the debugger still name the .jai.
    std::shared_ptr<script_cache_entry> try_load_jaibite_entry(engine& self, const std::filesystem::path& cacheFile,
                                                               const std::string& sourcePath, const std::string& source,
                                                               std::optional<detail::jaibite_source_identity>& identity) {
        detail::load_collector* report = collector();
        const auto missed = [&](const char* why) -> std::shared_ptr<script_cache_entry> {
            if (report) { report->note_cache(sourcePath, load_cache::miss, why); }
            return nullptr;
        };
        try {
            uint64_t cacheMtime = 0, cacheSize = 0;
            {
                detail::load_phase_scope comparing(report, sourcePath, load_phase::freshness);
                if (!stat_cache_file(cacheFile, cacheMtime, cacheSize)) {
                    return missed("no file");
                }
                if (!identity) { identity = detail::jaibite_identity_of(source); }
            }
            std::vector<uint8_t> bytes;
            {
                detail::load_phase_scope reading(report, sourcePath, load_phase::cache_read);
                std::ifstream file(cacheFile, std::ios::binary);
                if (!file.is_open()) {
                    return missed("no file");
                }
                bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
                if (report) { report->row(report->current_row()).cache_bytes = bytes.size(); }
            }
            uint64_t savedFingerprint = 0;
            detail::jaibite_source_identity recorded;
            if (!detail::read_jaibite_header(bytes.data(), bytes.size(), savedFingerprint, recorded) ||
                recorded != *identity || savedFingerprint != self.registration_fingerprint()) {
                if (!report) { return nullptr; }
                if (bytes.size() < 8 || std::memcmp(bytes.data(), detail::k_jaibite_magic, 4) != 0) { return missed("corrupt"); }
                if (std::memcmp(bytes.data() + 4, &detail::k_jaibite_version, 4) != 0) { return missed("format version"); }
                if (bytes.size() < detail::k_jaibite_header_size) { return missed("corrupt"); }
                return missed(recorded != *identity ? "different source" : "fingerprint");
            }
            uint32_t flags = 0;
            detail::jaibite_context context;
            std::vector<declaration_ptr> declarations;
            {
                detail::load_phase_scope decoding(report, sourcePath, load_phase::decode);
                declarations = detail::deserialize_jaibite(bytes.data(), bytes.size(), &self, savedFingerprint, &flags, nullptr, sourcePath, &context);
                if (namespace_answers(context.namespace_queries) != context.namespace_answers) {
                    return missed("namespace classes");   // a namespace class the parse asked about is answered otherwise here: the text parses otherwise
                }
                if (less_moved(declarations, context)) { return missed("names after '<'"); }   // a head names another kind of thing here
                // jaibite carries structure, not the parser-pass flags (ref-escape,
                // value-decl naming, transient reads) — re-derive
                // them exactly like the parse tail does
                if (detail::run_ast_marking_passes(declarations, &string_symbolizer_, &self)) { entry_stamps = true; }
            }
            std::vector<closure_stamp> spliced;
            if (settle_parses_ && rests_on_generics(context.spliced)) { return missed("another file's generics"); }   // parsed again (parse_moved): this file is what moved
            if (const char* moved = spliced_files_moved(context, sourcePath, spliced)) { return missed(moved); }
            if (report) { report->note_cache(sourcePath, load_cache::hit, ""); }
            auto hook = take_reload_hook(declarations);
            auto entry = store_cached_script(sourcePath, source, std::move(declarations));
            entry->spliced_stamps = std::move(spliced);
            adopt_reload_hook(*entry, std::move(hook));
            entry->identity = *identity;
            entry->identity_known = true;
            entry->cache_file = cacheFile;
            entry->cache_mtime = cacheMtime;
            entry->cache_size = cacheSize;
            entry->cache_stamped = true;
            entry->context = std::move(context);
            entry->namespace_classes = namespace_class_count();
            entry->stamp_loaded = detail::jaibite_stamped_clean(flags);   // it stands in for the first check while its names resolve alike
            entry->cache_unstamped = !entry->stamp_loaded;
            return entry;
        } catch (...) {
            return missed("corrupt");
        }
    }

    // A cache file of a unit that spliced files or made instances of other units' generics stands for it at the path it was
    // written for, while each of those files loads with the identity it records (a spliced file's bytes, a unit's text); the
    // files' stamps become the entry's as a parse's and a check's would. Null, or the reason of the miss.
    const char* spliced_files_moved(const detail::jaibite_context& context, const std::string& sourcePath, std::vector<closure_stamp>& stamps) {
        if (context.spliced.empty()) { return nullptr; }
        const auto why = [](const closure_stamp& file) { return file.text ? "another file's generics" : "spliced files"; };
        if (context.spliced_into != sourcePath || context.spliced_ladder != splice_ladder_key()) { return why(context.spliced.front()); }
        for (const auto& file : context.spliced) {
            if (outside_confined_roots(file.path)) { return why(file); }
            const detail::loaded_source loaded = load_source(file.path, file.text ? detail::source_mode::text : detail::source_mode::binary);
            if (loaded.status != detail::loaded_source::state::loaded || detail::jaibite_identity_of(loaded.text) != file.identity) { return why(file); }
            stamps.push_back({file.path, loaded.stamp.mtime, loaded.stamp.size, file.identity, file.text});
        }
        return nullptr;
    }
    // what a spliced path resolves against besides the folder of the file naming it: the include paths in order, then the working directory
    uint64_t splice_ladder_key() const {
        std::string ladder;
        for (const auto& path : include_paths) { ladder.append(path).push_back('\n'); }
        std::error_code ec;
        ladder += std::filesystem::current_path(ec).string();
        return detail::jaibite_identity_of(ladder).hash;
    }

    // What only the program's trees can tell the load report: each file's functions, which were compiled, their encoded size
    void count_report_functions(const std::vector<declaration_ptr>& declarations, const detail::load_collector& report, const std::string& path, load_report_row& row) const {
        for (const auto& d : declarations) {
            if (!d) { continue; }
            if (d->get_type() == node_type::namespace_decl) {
                count_report_functions(static_cast<const namespace_decl&>(*d).declarations, report, path, row);
            } else if (d->get_type() == node_type::class_decl) {
                std::vector<declaration_ptr> members;
                for (const auto& m : static_cast<const class_decl&>(*d).members) { members.push_back(m.declaration); }
                count_report_functions(members, report, path, row);
            } else if (d->get_type() == node_type::function_decl) {
                const auto& f = static_cast<const function_decl&>(*d);
                if (!f.body) { continue; }
                uint64_t bytes = 0;
                try {
                    bytes = detail::ast_writer(string_symbolizer_, true, path).in_body().as_parsed().node_key(f.body.get()).size();
                } catch (const std::exception&) {
                }
                ++row.functions;
                row.function_bytes += bytes;
                if (report.body_compiled(f.body.get())) {
                    ++row.functions_compiled;
                    row.function_bytes_compiled += bytes;
                }
            }
        }
    }
    load_report_summary load_report_snapshot() {
        detail::load_collector& report = *load_collector_;
        for (auto& [unit, loaded] : loaded_units_) {   // every text run as source shares the one "<script>" row
            if (!loaded.entry) { continue; }
            load_report_row& row = report.row(report.row_of(loaded.entry->source_path));
            row.functions = row.functions_compiled = row.function_bytes = row.function_bytes_compiled = 0;
        }
        for (auto& [unit, loaded] : loaded_units_) {
            if (!loaded.entry) { continue; }
            load_report_row& row = report.row(report.row_of(loaded.entry->source_path));
            detail::aggregate_source_view view(&loaded.entry->lowering);   // what a cache holds: the parsed bodies
            count_report_functions(loaded.entry->declarations, report, loaded.entry->source_path, row);
        }
        return report.summary();
    }

    // Best-effort cache write: failures are SILENT (cache is an optimization, never an error — read-only asset dirs,
    // shipped games), counted for diagnostics and not retried for the same source text and file. The folder is created
    // when missing; the bytes go to a temporary file beside the cache that is renamed over it, so a reader (another
    // engine, another process, a crash mid-write) sees the old file or the new one, never part of one. A failed write
    // keeps the cache it could not replace: its recorded source identity stops it standing in for other text, and
    // deleting it threw away another engine's fresh write whenever two engines raced on one file.
    void write_jaibite_cache(engine& self, const std::filesystem::path& cacheFile, script_cache_entry& entry,
                             const std::string& sourcePath, const std::string& source) noexcept {
        if (!self.is_enabled(permissions::filesystem) || entry.cache_write_failed == cacheFile) { return; }
        if (std::error_code none; jaibite_cache_directory_.empty() && !std::filesystem::is_directory(cacheFile.parent_path().parent_path(), none)) { return; }   // a source under a path that is no folder here
        std::filesystem::path temporary;
        try {
            uint32_t flags = 0;
            detail::jaibite_context context = entry.context;
            context.spliced.clear();   // a loaded cache's list: the entry's stamps are the files this write records
            for (const auto& file : entry.spliced_stamps) { context.spliced.push_back({file.path, 0, 0, file.identity, file.text}); }
            if (!context.spliced.empty()) {
                context.spliced_into = sourcePath;
                context.spliced_ladder = splice_ladder_key();
            }
            if (entry.checked && entry.checked_epoch == check_surface_epoch_ && !entry.check_result.has_errors() && entry.outside_keyed) {
                flags |= detail::jaibite_checked_clean_flags();
            } else {
                context.outside.clear();
                context.outside_key = 0;
            }
            std::vector<uint8_t> bytes;
            {
                detail::aggregate_source_view view(&entry.lowering);   // a cache holds the parsed program
                bytes = detail::serialize_jaibite(checked_declarations(entry), string_symbolizer_, self.registration_fingerprint(), flags, sourcePath,
                                                  identity_of(entry, source), &context);
            }
#ifdef _WIN32
            const uint64_t process = GetCurrentProcessId();
#else
            const uint64_t process = static_cast<uint64_t>(getpid());
#endif
            std::error_code ec;
            std::filesystem::create_directories(cacheFile.parent_path(), ec);
            temporary = cacheFile;
            temporary += "." + std::to_string(process) + "-" + std::to_string(reinterpret_cast<uintptr_t>(this)) + "-" +
                         std::to_string(++jaibite_temporary_serial_) + ".tmp";
            bool written = false;
            {
                std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
                if (file.is_open()) {
                    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                    file.close();
                    written = static_cast<bool>(file);
                }
            }
            if (written) {
                std::filesystem::rename(temporary, cacheFile, ec);
                if (!ec) {
                    entry.cache_file = cacheFile;
                    entry.cache_stamped = stat_cache_file(cacheFile, entry.cache_mtime, entry.cache_size);
                    entry.restamp = false;
                    return;
                }
            }
        } catch (...) {
        }
        ++jaibite_cache_write_failures_;
        entry.cache_stamped = false;
        std::error_code ec;
        if (!temporary.empty()) { std::filesystem::remove(temporary, ec); }
        try { entry.cache_write_failed = cacheFile; } catch (...) {}
    }

    implementation();
    ~implementation();
    
    // Update interpreter when an overloaded function changes
    void updateOverloadedFunction(const std::string& name, engine* engine_ptr);
    
    // forced: the hit stays inline in every get_type_info_*; a miss during a region is region_find_type's, out of line
    JAI_FORCEINLINE type_info* find_type(const type_key& a_key) const {
        auto found = type_infos_.find(a_key);
        if (found != type_infos_.end()) [[likely]] { return found->second; }
        return region_find_type(a_key);
    }
    bool region_active() const noexcept { return parallel_ && parallel_->active_region; }
    JAI_NOINLINE type_info* region_find_type(const type_key& a_key) const {
        if (!region_active()) { return nullptr; }
        const size_t published = region_row_count_.load(std::memory_order_acquire);
        for (size_t i = 0; i < published; ++i) {
            if (region_rows_[i].key == a_key) { return region_rows_[i].type; }
        }
        std::lock_guard<std::mutex> held(region_types_lock_);
        return region_type_locked(a_key);
    }
    type_info* region_type_locked(const type_key& a_key) const {
        const size_t published = region_row_count_.load(std::memory_order_relaxed);
        for (size_t i = 0; i < published; ++i) {
            if (region_rows_[i].key == a_key) { return region_rows_[i].type; }
        }
        for (const region_type_row& row : region_overflow_) {
            if (row.key == a_key) { return row.type; }
        }
        return nullptr;
    }
    JAI_NOINLINE type_info* region_intern_type(const type_key& a_key, const type_info& a_prototype, bool a_twin) {
        std::lock_guard<std::mutex> held(region_types_lock_);
        if (type_info* found = region_type_locked(a_key)) { return found; }
        type_info* result = type_arena_.make(a_prototype);
        const size_t published = region_row_count_.load(std::memory_order_relaxed);
        if (published == 0 && region_rows_.capacity() < k_region_type_rows) { region_rows_.reserve(k_region_type_rows); }
        if (published < k_region_type_rows) {
            region_rows_.push_back({a_key, result, a_twin});
            region_row_count_.store(published + 1, std::memory_order_release);
        } else {
            region_overflow_.push_back({a_key, result, a_twin});
        }
        return result;
    }
    JAI_NOINLINE type_info* region_type_by_id(uint64_t a_id) const {
        if (!region_active()) { return nullptr; }
        std::lock_guard<std::mutex> held(region_types_lock_);
        type_info* result = nullptr;
        auto take = [&](const region_type_row& row) { if (row.type->id == a_id && (!result || !row.twin)) { result = row.type; } };
        for (size_t i = 0; i < region_row_count_.load(std::memory_order_relaxed); ++i) { take(region_rows_[i]); }
        for (const region_type_row& row : region_overflow_) { take(row); }
        return result;
    }
    void close_region_types() {
        std::lock_guard<std::mutex> held(region_types_lock_);
        auto join = [&](const region_type_row& row) {
            type_infos_.emplace(row.key, row.type);
            if (row.twin) { type_id_index_.try_emplace(row.type->id, row.type); } else { type_id_index_[row.type->id] = row.type; }
        };
        for (size_t i = 0; i < region_row_count_.load(std::memory_order_relaxed); ++i) { join(region_rows_[i]); }
        for (const region_type_row& row : region_overflow_) { join(row); }
        region_rows_.clear();
        region_overflow_.clear();
        region_row_count_.store(0, std::memory_order_relaxed);
    }
    bool interned_here(const type_info* a_type) const {
        auto found = type_id_index_.find(a_type->id);
        return found != type_id_index_.end() && found->second == a_type;
    }
    // a twin spelling (var-held, declared reference) never displaces the plain spelling in the id index
    type_info* intern_type(const type_key& a_key, const type_info& a_prototype, bool a_twin = false) {
        if (region_active()) [[unlikely]] { return region_intern_type(a_key, a_prototype, a_twin); }
        type_info* result = type_infos_.emplace(a_key, type_arena_.make(a_prototype)).first->second;
        if (result->base_type == script_value_type::jai_map_type) { result->derive_map_key_facts(); }   // a prototype no make_map built (a bite's)
        if (a_twin) { type_id_index_.try_emplace(result->id, result); } else { type_id_index_[result->id] = result; }
        return result;
    }

    // Helper to ensure overload set has conversion registry
    OverloadSet& getOrCreateOverloadSet(const std::string& name) {
        auto& overloadSet = overloadedFunctions[name];
        if (!overloadSet.conversions) {
            overloadSet.set_conversion_registry(conversions);
            overloadSet.set_class_lookup(&classesByType, &classes);
        }
        return overloadSet;
    }

    // The interned display name of each host permission a denial names (engine::register_permission), or its id parked when it
    // has none; empty until a host permission is named or guarded
    std::unordered_map<std::int32_t, uint64_t> permission_names_;

    // The math vectors' canonical stamps
    type_info* type_info_math_[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};   // vec2, vec3, ivec2, ivec3, vec4, color
    type_info* type_info_profile_section_ = nullptr;
    struct cell_cycle_registry_holder {
        void* registry = nullptr;
        void (*teardown)(void*) = nullptr;
        ~cell_cycle_registry_holder() { if (registry && teardown) { teardown(registry); } }
    } cell_cycle_registry_;
    int8_t aggregate_lowering_ = -1;   // engine::aggregate_lowering: 1 on, 0 off, -1 the backend's default (on for the vm)
    uint64_t aggregate_lowered_locals_ = 0;
    uint64_t aggregate_lowered_sites_ = 0;

    // Sandbox state (implemented in engine_sandbox.cpp)
    std::shared_ptr<void> sandbox_state_;
    mutable uint64_t sandbox_scope_type_id_ = UINT64_MAX;
    uint64_t rb_destroy_id_ = UINT64_MAX;
    uint64_t rb_create_id_ = UINT64_MAX;
    uint64_t rb_update_id_ = UINT64_MAX;
    std::shared_ptr<const void> cached_sandbox_baseline_;
    std::function<void(engine&)> on_clone_hook_;
};

engine::implementation::implementation()
    : conversions(std::make_shared<conversions::conversion_registry>()),
      class_definition_type_id_(string_symbolizer_.intern("class_definition")) {
    global_environment_ = std::make_shared<environment>(&string_symbolizer_);

    // The backend is constructed lazily by engine::backend() (callbacks/config applied
    // there via engine::wire_backend()), so unused engines never pay for one.


    // Initialize commonly used type_info objects for fast access
    // These are interned immediately so basic types are always available
    type_info int_info = type_info::make_int(string_symbolizer_);
    type_info_int_ = intern_type(type_key{script_value_type::jai_int_type, 0, 0}, int_info);

    type_info float_info = type_info::make_float(string_symbolizer_);
    type_info_float_ = intern_type(type_key{script_value_type::jai_float_type, 0, 0}, float_info);

    type_info string_info = type_info::make_string(string_symbolizer_);
    type_info_string_ = intern_type(type_key{script_value_type::jai_string_type, 0, 0}, string_info);
    type_info utf8_info = type_info::make_utf8_string(string_symbolizer_);
    type_info_utf8_string_ = intern_type(type_key{script_value_type::jai_utf8_string_type, 0, 0}, utf8_info);

    type_info bool_info = type_info::make_bool(string_symbolizer_);
    type_info_bool_ = intern_type(type_key{script_value_type::jai_bool_type, 0, 0}, bool_info);

    type_info char_info = type_info::make_char(string_symbolizer_);
    type_info_char_ = intern_type(type_key{script_value_type::jai_char_type, 0, 0}, char_info);

    type_info uint8_info = type_info::make_uint8(string_symbolizer_);
    type_info_uint8_ = intern_type(type_key{script_value_type::jai_int_type, uint8_info.id, 0}, uint8_info);
    type_info int8_info = type_info::make_int8(string_symbolizer_);
    type_info_int8_ = intern_type(type_key{script_value_type::jai_int_type, int8_info.id, 0}, int8_info);

    type_info void_info = type_info::make_void(string_symbolizer_);
    type_info_void_ = intern_type(type_key{script_value_type::jai_null_type, 0, 0}, void_info);

    type_info invalid_info = type_info::make_invalid(string_symbolizer_);
    type_info_invalid_ = intern_type(type_key{script_value_type::jai_invalid_type, 0, 0}, invalid_info);

    type_info any_info = type_info::make_any(string_symbolizer_);
    type_info_any_ = intern_type(type_key{script_value_type::jai_any_type, 0, 0}, any_info);

    // after the older canonical types, so their interned ids stay put
    const script_value_type math_kinds[6] = {script_value_type::jai_vec2_type, script_value_type::jai_vec3_type,
                                             script_value_type::jai_ivec2_type, script_value_type::jai_ivec3_type,
                                             script_value_type::jai_vec4_type, script_value_type::jai_color_type};
    for (size_t k = 0; k < 6; ++k) {
        type_info math_info = type_info::make_math(string_symbolizer_, math_kinds[k]);
        type_info_math_[k] = intern_type(type_key{math_kinds[k], 0, 0}, math_info);
    }
    for (unsigned k = 0; k < k_error_kind_count; ++k) {
        type_info_error_[k] = intern_type(type_key{script_value_type::jai_any_type, k + 1, 0}, any_info);
    }
    type_info section_info = type_info::make_profile_section(string_symbolizer_);
    type_info_profile_section_ = intern_type(type_key{script_value_type::jai_profile_section_type, 0, 0}, section_info);

    // Register standard C++ implicit conversions
    // NOTE: These conversions can't use engine reference yet because the engine isn't fully constructed
    // They will be updated to use proper engine references in initialize_engine_reference()
    // For now, we'll leave them empty and register them properly after engine construction
}

engine::implementation::~implementation() = default;

detail::block_pool_set& engine::block_pools() noexcept { return impl->block_pools_; }

detail::block_pool_set* engine::block_pools_here() noexcept {
    if (!parallel_region_active()) [[likely]] { return &impl->block_pools_; }
    const auto* region = impl->parallel_ ? impl->parallel_->active_region : nullptr;
    const auto* chunk = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
    return chunk ? chunk->block_pools : nullptr;
}

void*& engine::cell_cycle_registry_slot() {
    return impl->cell_cycle_registry_.registry;
}

void engine::set_cell_cycle_registry_teardown(void (*teardown)(void*)) {
    impl->cell_cycle_registry_.teardown = teardown;
}

bool engine::pools_home_here() const noexcept { return std::this_thread::get_id() == impl->pool_home_thread_; }

void engine::enter_on_this_thread() {
    if (std::this_thread::get_id() != impl->pool_home_thread_) [[unlikely]] { home_pools_here(); }
}

// A region's workers mint from their own pools and never take the engine's
JAI_NOINLINE void engine::home_pools_here() {
    if (parallel_region_active()) { return; }
    impl->pool_home_thread_ = std::this_thread::get_id();
    script_value::own_block_pools(impl->block_pools_);
    detail::memory_account_rehome(impl->limits_.account);
}

std::unique_lock<std::mutex> engine::parallel_instance_registry_lock() {
    return std::unique_lock<std::mutex>(parallel_state().instance_registry_mutex);
}

bool engine::park_parallel_registration(class_instance& instance) {
    if (!impl->parallel_ || !impl->parallel_->active_region) { return false; }
    const auto* chunk = impl->parallel_->active_region->find_entry(std::this_thread::get_id());
    if (!chunk || !chunk->births) { return false; }
    if (!instance.registered_.load(std::memory_order_relaxed) && !instance.registry_prev_) { chunk->births->instances.park(chunk->element(), instance); }
    return true;
}

uint32_t engine::parallel_region_serial() const {
    return impl->parallel_ && impl->parallel_->active_region ? impl->parallel_->region_serial : 0;
}

bool engine::region_defers_output() const {
    if (!parallel_region_active_ || !impl->parallel_ || !impl->parallel_->active_region) { return false; }
    const auto* chunk = impl->parallel_->active_region->find_entry(std::this_thread::get_id());
    return chunk && chunk->deferred_outputs;
}

void engine::defer_region_output(std::string text) const {
    const auto* chunk = impl->parallel_ && impl->parallel_->active_region ? impl->parallel_->active_region->find_entry(std::this_thread::get_id()) : nullptr;
    if (chunk && chunk->deferred_outputs) { chunk->deferred_outputs->push_back(detail::deferred_output{ chunk->element(), std::move(text) }); }
}

execution_backend* engine::region_chunk_backend() const {
    if (impl->parallel_ && impl->parallel_->active_region) {
        if (const auto* chunk = impl->parallel_->active_region->find_entry(std::this_thread::get_id()); chunk && chunk->backend) {
            return chunk->backend;
        }
    }
    return get_execution_backend();
}

void engine::recover_parallel_registrations() {
    if (impl->parallel_) { detail::recover_pending_registrations(*impl->parallel_); }
}

void engine::implementation::updateOverloadedFunction(const std::string& name, engine* engine_ptr) {
    // Create a dispatch function that selects the right overload
    script_function dispatcher = engine::overload_dispatch{ engine_ptr, string_symbolizer_.intern(name), name, &overloadedFunctions.at(name) };
    
    // Update in global environment
    script_value dispatcherValue = script_value::make_function(dispatcher, engine_ptr);
    global_environment_->define(name, dispatcherValue);
    if (engine_ptr) { engine_ptr->bump_definition_epoch(); }
}

// The one overload, typed, every argument of its parameter's exact kind: the selection findBestMatch makes, run on the
// arguments where they are (no vector, no hop)
bool engine::overload_dispatch::try_direct(const script_value* args, size_t argc, std::optional<checked_result<script_value>>& out) const {
    const auto* overloads = static_cast<const implementation::OverloadSet*>(set);
    if (!overloads || overloads->overloads.size() != 1) { return false; }
    const auto& only = overloads->overloads.front();
    if (!only.direct_target || only.argCount != argc || only.paramTypes.size() != argc) { return false; }
    for (size_t i = 0; i < argc; ++i) {
        const script_value_type want = only.paramTypes[i].base_type;
        if (want == script_value_type::jai_null_type) {   // a script_value parameter
            if (args[i].is_reference()) { return false; }
            continue;
        }
        if (!(want == script_value_type::jai_int_type || want == script_value_type::jai_float_type || want == script_value_type::jai_bool_type ||
              want == script_value_type::jai_char_type || want == script_value_type::jai_string_type) || args[i].deref().type() != want) { return false; }
    }
    const script_value pin = only.function;   // a re-registration during the call cannot free the running binding
    out.emplace(only.direct.invoke(only.direct_target, args, argc));
    return true;
}

bool engine::overload_dispatch::direct_entry(direct_snapshot& out) const {
    const auto* overloads = static_cast<const implementation::OverloadSet*>(set);
    if (!overloads || overloads->overloads.size() != 1) { return false; }
    const auto& only = overloads->overloads.front();
    if (!only.direct_target || only.argCount != only.paramTypes.size() || only.argCount > std::size(out.kinds)) { return false; }
    for (size_t i = 0; i < only.argCount; ++i) {
        const script_value_type want = only.paramTypes[i].base_type;
        const bool any = want == script_value_type::jai_null_type;   // a script_value parameter: every kind but a reference
        if (!(any || want == script_value_type::jai_int_type || want == script_value_type::jai_float_type || want == script_value_type::jai_bool_type ||
              want == script_value_type::jai_char_type || want == script_value_type::jai_string_type)) { return false; }
        out.kinds[i] = any ? script_value_type::jai_any_type : want;
    }
    out.target = only.direct_target;
    out.invoke = only.direct.invoke;
    out.argc = only.argCount;
    out.owner = only.function;
    out.generation = &overloads->generation;
    out.at = overloads->generation;
    out.scalar = only.direct.scalar;
    for (size_t i = 0; out.scalar.invoke && i < only.argCount; ++i) {   // the scalar entry reads each word as the kind the direct lane admits there
        const uint32_t word = (out.scalar.kinds >> (4 * i)) & 7u;
        const script_value_type want = out.kinds[i];
        const bool agrees = want == script_value_type::jai_int_type ? word == script_value::TYPEID_INT : want == script_value_type::jai_float_type ? word == script_value::TYPEID_FLOAT :
                            want == script_value_type::jai_bool_type ? word == script_value::TYPEID_BOOL : want == script_value_type::jai_string_type && word == script_value::TYPEID_STRING;
        if (!agrees) { out.scalar = {}; }
    }
    return true;
}

checked_result<script_value> engine::overload_dispatch::operator()(const std::vector<script_value>& args) const {
    const auto* overloads = static_cast<const implementation::OverloadSet*>(set);
    if (!overloads) {
        auto it = eng->impl->overloadedFunctions.find(name);
        if (it == eng->impl->overloadedFunctions.end()) {
            return checked_result<script_value>(make_error_code(runtime_error_code::not_a_function),
                "Overloaded function '{0}' not found", name_id);
        }
        overloads = &it->second;
    }

    if (std::optional<checked_result<script_value>> out; try_direct(args.data(), args.size(), out)) { return std::move(*out); }
    script_value bestMatch = overloads->findBestMatch(args, !eng->impl->string_symbolizer_.frozen());
    if (bestMatch.is_null()) {
        return detail::overload_miss(make_error_code(runtime_error_code::argument_count_mismatch),
            name_id, args.data(), args.size(), eng);
    }

    const script_function& func = bestMatch.as_function();
    return func(args);
}

uint8_t engine::overload_dispatch::argument_binding(size_t i, size_t argc) const {
    uint8_t bits = 0;
    if (auto it = eng->impl->overloadedFunctions.find(name); it != eng->impl->overloadedFunctions.end()) {
        for (const auto& overload : it->second.overloads) {
            if (argc != SIZE_MAX && overload.argCount != argc) { continue; }
            bits |= static_cast<uint8_t>(detail::callee_binding(overload.function, i, false, argc));
        }
    }
    return bits ? bits : static_cast<uint8_t>(detail::arg_binding::opaque);
}

namespace detail {

checked_result<script_value> host_call_exception(engine* eng, const std::exception& e) {
    if (execution_backend* backend = eng ? engine_access::calling_backend(*eng) : nullptr; backend && backend->resume_throw_from_host(e)) {
        return script_value(std::monostate{}, eng);
    }
    return host_exception_error(eng, native_exception_text(e));
}

host_reference host_reference_argument(engine* eng, const std::vector<script_value>& args, size_t index, size_t offset) {
    host_reference ref{ script_value(std::monostate{}, eng), script_value(std::monostate{}, eng) };
    execution_backend* backend = eng ? engine_access::calling_backend(*eng) : nullptr;   // a worker's own: its admission let no enclosing state through
    if (!backend) { return ref; }
    host_slot slot;
    auto resolved = backend->host_reference_argument(args, index, offset, slot, /*written=*/true);
    if (!resolved) {
        throw_checked_error(eng, resolved.message(), resolved.symbol_id(), resolved.symbol_id2());
    }
    if (slot.frame) {
        ref.value = std::move(resolved.value());
        ref.slot = slot;
        return ref;
    }
    script_value target = std::move(resolved.value());
    if (!target.is_reference()) {
        // no script site named the argument: a reference the caller passed (a builtin hands its callback its elements)
        const script_value& received = args[index + offset];
        if (!received.is_reference()) {
            return ref;
        }
        target = received;
    }
    auto current = ref_checked_deref(target);
    if (!current) {
        throw_checked_error(eng, current.message(), current.symbol_id(), current.symbol_id2());
    }
    ref.value = std::move(current.value());
    ref.target = std::move(target);
    return ref;
}

checked_result<void> host_reference_store(engine* eng, const host_slot& slot, script_value& target, script_value&& value) {
    if (slot.frame) {
        execution_backend* backend = engine_access::calling_backend(*eng);
        return backend ? backend->host_slot_store(slot, value) : checked_result<void>{};
    }
    try {
        return ref_store_through(target, value, eng, engine_access::get_symbolizer(*eng));
    } catch (const std::exception& e) {
        auto outcome = host_call_exception(eng, e);
        if (!outcome) { return outcome.error_value(); }
        return {};
    }
}

}

engine::engine() : impl(std::make_unique<implementation>()) {
    impl->self_ = this;
    impl->limits_.account = detail::memory_account_open(*this, impl->limits_);
    assert(detail::object_ref::layout_holds() && "object_ref reads a shared_ptr as (stored pointer, control block)");
    impl->global_environment_->bind_engine(this);
    impl->global_environment_->explain_undefined([this](uint64_t id) { return detail::undeclared_instance_text(*this, id); });
}

bool engine_quiet(const engine* a_engine) {
    return a_engine && (a_engine->loading() || detail::engine_access::callbacks_released(*a_engine));
}

// Only a load started by user code needs a separate queue. The outer walk still points into its field orders.
struct engine::load_session::suspended_load {
    decltype(engine::deferred_post_loads_) hooks;
    decltype(engine::load_field_orders_) orders;
    decltype(engine::implementation::loaded_static_locals_) locals;

    void exchange(engine& e) noexcept {
        hooks.swap(e.deferred_post_loads_);
        orders.swap(e.load_field_orders_);
        locals.swap(e.impl->loaded_static_locals_);
    }
};

engine::load_session::load_session(engine* a_engine) : eng(a_engine) {
    if (!eng) { return; }
    if (eng->loading() && !eng->restoring_data()) {
        suspended = std::make_unique<suspended_load>();
        suspended->exchange(*eng);
    }
    ++eng->load_depth_;
}

engine::load_session::~load_session() {
    if (eng && !completed && --eng->load_depth_ == eng->load_boundary_) {
        eng->deferred_post_loads_.clear();
        eng->load_field_orders_.clear();
        eng->impl->loaded_static_locals_.clear();
    }
    if (suspended) { suspended->exchange(*eng); }
}

const std::vector<engine::load_field>& engine::load_field_order(const class_definition& cls) {
    if (load_depth_ == 0) { load_field_orders_.clear(); }   // kept only while a load is in progress (a reload may follow)
    auto it = load_field_orders_.find(&cls);
    if (it != load_field_orders_.end()) { return it->second; }
    std::vector<load_field> order;
    for (const std::string& name : cls.get_property_names()) {
        order.push_back(load_field{symbolize(name), symbolize("_set_" + name), script_value(name, this)});
    }
    return load_field_orders_.emplace(&cls, std::move(order)).first->second;
}

void engine::load_session::complete() {
    if (!eng || completed) { return; }
    completed = true;
    if (--eng->load_depth_ > eng->load_boundary_) { return; }
    eng->load_field_orders_.clear();
    if (!eng->impl->loaded_static_locals_.empty()) {
        for (auto& [decl, cell] : std::exchange(eng->impl->loaded_static_locals_, {})) {
            if (!eng->static_local_cell(*decl)) { eng->static_local_initialized(*decl, cell); }
        }
    }
    // the outermost load is done and its objects are whole: their post_load hooks run once each in completion order,
    // outside the load (a hook's writes notify as usual, and a hook that loads again gets a load of its own)
    auto hooks = std::move(eng->deferred_post_loads_);
    eng->deferred_post_loads_.clear();
    const uint64_t post_load_id = eng->symbolize("post_load");
    bool ran_hook = false;
    for (auto& [self, version, copied_field, shown] : hooks) {
        if (self.raw_storage_index() == script_value::TYPEID_MAP) {
            if (ran_hook) {
                load_callout callout(eng);
                self.unchecked_get_map_storage()->finish_loaded_keys();
                if (eng->backend_unwinding()) { eng->throw_backend_unwind(); }
            }
            continue;
        }
        auto instance = self.is_object() ? self.get_class_instance() : nullptr;
        auto* def = instance ? instance->get_class_definition() : nullptr;
        if (copied_field) {
            // the shown objects' hooks have run, the hook of the object that holds the field has not. A field that no longer shows what the
            // load put there (a hook or a copy constructor stored to it, or reloaded its class) keeps what it holds
            const auto declared_while_shown = [&]() -> type_info_ptr {
                const script_value* field = instance->find_script_field_value(copied_field);
                return field && detail::same_argument(shown, field->deref()) ? instance->get_class_definition()->get_field_declared_type(copied_field) : nullptr;
            };
            {
                load_callout callout(eng);
                if (const type_info_ptr declared = declared_while_shown()) {
                    auto own = [&]() -> std::optional<script_value> {
                        if (shown.is_object()) { return detail::value_slot_object(shown, nullptr); }
                        load_session restoring(eng);   // the archive's rules for a map's keys, as when the field was read
                        return detail::saved_value_in_shape(shown, declared, eng, true);
                    }();
                    if (eng->backend_unwinding()) { eng->throw_backend_unwind(); }
                    const type_info_ptr still_declared = own ? declared_while_shown() : nullptr;
                    if (still_declared && still_declared->canonical_name() == declared->canonical_name()) {
                        detail::declared_stamp(*own, still_declared);
                        instance->set_field_unchecked(copied_field, *own);
                    }
                }
                shown = script_value();
            }
            if (eng->backend_unwinding()) { eng->throw_backend_unwind(); }   // a shown object's destructor may have run
            continue;
        }
        script_value post_load = def ? def->get_method(post_load_id, false) : script_value(std::monostate{}, eng);
        if (post_load.type() != script_value_type::jai_function_type) { continue; }
        ran_hook = true;
        auto ran = [&]() {
            load_callout callout(eng);
            return post_load.as_function()({ self, script_value(version, eng) });
        }();
        if (!ran) { throw runtime_error(eng->format_error(ran)); }
        if (eng->backend_unwinding()) { eng->throw_backend_unwind(); }
    }
}

void engine::defer_field_copy(const script_value& self, uint64_t field_id, const script_value& shown) {
    deferred_post_loads_.push_back({self, 0, field_id, shown});
}

void engine::defer_post_load(const script_value& self, script_int version) {
    if (restoring_data()) {
        deferred_post_loads_.push_back({self, version});
        return;
    }
    load_session session(this);
    deferred_post_loads_.push_back({self, version});
    session.complete();
}

std::weak_ptr<const void> engine::lifetime_token() const noexcept {
    return lifetime_;
}

std::weak_ptr<const void> engine_lifetime_token(engine* a_engine) {
    if (a_engine) { return detail::engine_access::lifetime_token(*a_engine); }
    return std::weak_ptr<const void>();
}

void engine::note_program_scope_cell(environment* scope, size_t slot) {
    if (!impl || impl->tearing_down || parallel_region_active_ || (scope != impl->global_environment_.get() && !scope->get_parent())) { return; }
    impl->program_scope_births_.push_back({scope, slot, nullptr, 0});
}

void engine::note_static_field(class_definition* cls, uint64_t id) {
    if (!impl || impl->tearing_down || parallel_region_active_) { return; }
    impl->program_scope_births_.push_back({nullptr, 0, cls, id});
}

void engine::note_static_local_use() noexcept { impl->static_locals_used_ = true; }
size_t engine::numbered_texts() const noexcept { return impl->unit_index_.size(); }

void engine::note_static_local_site(variable_decl& decl, const std::string& place) {
    auto& storage = impl->static_locals_[place];
    if (!storage) { storage = std::make_shared<detail::static_local_storage>(); }
    auto& sites = impl->static_local_sites_;
    if (decl.static_site == 0) {
        if (sites.empty()) { sites.emplace_back(); }
        decl.static_site = static_cast<uint32_t>(sites.size());
        sites.emplace_back();
    }
    sites[decl.static_site].storage = storage;
    sites[decl.static_site].generation = ++storage->generation;
    ++impl->static_local_epoch_;
}

const script_value* engine::static_local_cell(const variable_decl& decl) {
    if (decl.static_site == 0) { note_static_local_site(const_cast<variable_decl&>(decl), "<unplaced>#" + std::to_string(++impl->unplaced_static_locals_)); }
    const detail::static_local_storage& storage = *impl->static_local_sites_[decl.static_site].storage;
    return storage.cell.is_null() ? nullptr : &storage.cell;
}

const script_value* engine::static_local_bound(const variable_decl& decl) {
    const script_value* cell = static_local_cell(decl);
    if (!cell) { return nullptr; }
    detail::static_local_site& site = impl->static_local_sites_[decl.static_site];
    detail::static_local_storage& storage = *site.storage;
    if (site.generation > storage.applied) {   // a redefinition's first reach (one parsed since that never ran applies nothing)
        if (!detail::redeclaration_keeps_value(decl, storage.cell)) { return nullptr; }
        storage.applied = site.generation;
    }
    return cell;
}

void engine::static_local_initialized(const variable_decl& decl, script_value& slot) {
    const detail::static_local_site& site = impl->static_local_sites_[decl.static_site];
    detail::static_local_storage& storage = *site.storage;   // the storage outlives a conversion below that places other statics
    storage.applied = std::max(storage.applied, site.generation);
    auto* held = storage.cell.is_null() ? nullptr : storage.cell.get_reference_holder();
    auto* made = slot.is_reference() ? slot.get_reference_holder() : nullptr;
    if (held && held->plain_cell() && made && made->plain_cell() && !(decl.type && decl.type->is_reference())) {
        // a redefinition's declaration ran over the value the static holds: the value goes into the storage, as a re-run
        // program-scope declaration writes its variable in place
        const script_value ran = std::exchange(slot, storage.cell);   // ahead of what may run script: the slot may stand in the vm's value stack
        script_value value = std::move(*made->cell());
        if (decl.default_initialized) {
            if (auto kept = detail::redeclared_value_kept(decl, held->cell(), this)) { value = std::move(*kept); }
        }
        *held->cell() = std::move(value);
        return;
    }
    const bool born = storage.cell.is_null();
    storage.cell = slot;   // a static reference binds again: a reference names no storage of its own to write in place
    if (born && !impl->tearing_down && !parallel_region_active_) { impl->program_scope_births_.push_back(implementation::program_scope_birth::of_local(storage)); }
}

script_value engine::static_local_loading(const variable_decl& decl, script_value* a_value) {
    if (const script_value* cell = static_local_cell(decl)) { return *cell; }
    const detail::static_local_storage* storage = impl->static_local_sites_[decl.static_site].storage.get();
    for (const auto& [loaded, cell] : impl->loaded_static_locals_) {
        if (impl->static_local_sites_[loaded->static_site].storage.get() == storage) { return cell; }
    }
    if (!a_value) { return script_value(std::monostate{}, this); }
    script_value cell = script_value::make_cell_reference(std::move(*a_value), this);
    if (load_depth_ == 0) {
        static_local_initialized(decl, cell);
    } else {
        impl->loaded_static_locals_.emplace_back(&decl, cell);
    }
    return cell;
}

// Program-scope variables, namespace variables and class statics die in reverse construction order (C++ statics at exit); a
// scope or class gone since (a replaced class) is skipped, and whatever no birth names dies after, the last defined first
void engine::release_program_scope_in_reverse() noexcept {
    std::unordered_set<const environment*> scopes;
    std::unordered_set<const class_definition*> classes;
    try {
        if (impl->global_environment_) { scopes.insert(impl->global_environment_.get()); }
        for (const auto& [id, ns] : script_namespaces()) {
            if (ns && ns->scope) { scopes.insert(ns->scope.get()); }
        }
        for (const auto& [name, def] : impl->classes) { if (def) { classes.insert(def.get()); } }
        for (const auto& [name, def] : impl->class_registry_.script_classes_) { if (def) { classes.insert(def.get()); } }
    } catch (...) {}
    const std::vector<implementation::program_scope_birth> births = std::move(impl->program_scope_births_);
    impl->program_scope_births_.clear();
    for (size_t i = births.size(); i-- > 0;) {
        const auto& birth = births[i];
        try {
            script_value* cell = nullptr;
            if (birth.scope) {
                if (scopes.count(birth.scope)) { cell = birth.scope->own_cell(birth.slot); }
            } else if (detail::static_local_storage* local = birth.local()) {
                cell = &local->cell;
            } else if (classes.count(birth.cls)) {
                cell = birth.cls->get_static_field_ptr(birth.static_id);
            }
            if (cell && environment::dies_at_teardown(*cell)) { script_value dying = std::move(*cell); }
        } catch (...) {}
    }
    for (const environment* scope : scopes) {
        try { const_cast<environment*>(scope)->release_values_in_reverse(); } catch (...) {}
    }
    for (auto& [place, storage] : impl->static_locals_) {
        try { script_value dying = std::move(storage->cell); } catch (...) {}
    }
}

// Every definition an instance can still belong to, in name order: the teardown's walks over the instances alive take them in it
std::vector<std::shared_ptr<class_definition>> engine::definitions_for_teardown() const {
    std::vector<std::shared_ptr<class_definition>> result;
    std::unordered_set<const class_definition*> seen;
    const auto add = [&](std::shared_ptr<class_definition> def) {
        if (def && seen.insert(def.get()).second) { result.push_back(std::move(def)); }
    };
    for (const auto& [name, def] : impl->class_registry_.script_classes_) { add(def); }
    for (const auto& [name, def] : impl->classes) { add(def); }
    for (const auto& [id, def] : impl->classesByTypeId) { add(def); }
    for (const auto& [type, def] : impl->classesByType) { add(def); }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a->get_name() < b->get_name(); });
    return result;
}

// An instance alive here is one a reference cycle keeps or one the host still holds: its destructors run now, and it stays
// pinned with its members in place until no script can run (release_surviving_instances), so no destructor meets a half-dead object
void engine::destroy_surviving_instances() noexcept {
    try {
        std::vector<strong_ptr<class_instance>>& survivors = impl->teardown_survivors_;
        for (const auto& def : definitions_for_teardown()) {
            for (auto& live : def->live_instances()) { survivors.push_back(std::move(live)); }
        }
        if (!survivors.empty()) { class_definition::run_surviving_destructors(*this, survivors); }
    } catch (...) {}
}

// Called with the backend gone and before the definitions detach: every instance alive is pinned across the detach, and
// the caller lets go of their members after it
void engine::release_surviving_instances() noexcept {
    std::vector<strong_ptr<class_instance>> survivors = std::move(impl->teardown_survivors_);
    impl->teardown_survivors_.clear();
    for (size_t i = survivors.size(); i-- > 0;) { class_definition::release_survivor_members(*survivors[i]); }
}

// Reset the backend before impl members unwind so callable thunks (destructor deleters,
// stored function values) firing during teardown see get_execution_backend() == nullptr
// and fail soft instead of re-entering a half-destroyed backend.
engine::~engine() {
    if (impl) {
        // Drop live sandbox state before teardown so engine destruction rewinds nothing
        sandbox_depth_ = 0;
        impl->sandbox_state_.reset();
        impl->cached_sandbox_baseline_.reset();
        // A binder that outlives the engine commits nothing and never reaches it
        for (detail::pending_binder* binder = impl->first_pending_binder_; binder;) {
            detail::pending_binder* next = binder->next_;
            binder->owner_ = nullptr;
            binder->previous_ = nullptr;
            binder->next_ = nullptr;
            binder = next;
        }
        impl->first_pending_binder_ = nullptr;
        impl->last_pending_binder_ = nullptr;
        // Tear the transport down first (join its thread, detach the controller) so no
        // parked script thread stays blocked in the hook once anything it touches dies.
        if (impl->debug_transport_) {
            impl->debug_transport_->stop();
            impl->debug_transport_.reset();
        }
        // A run still suspended ends here: its sleep raises the cancel, its frames unwind and its destructors run
        cancel_suspended_runs();
        // Held values give up their payloads while the engine still runs destructors, then read as outlived
        release_held_values();
        impl->runs.release_pools();
        impl->runs.sleep_function = script_value(std::monostate{}, nullptr);
        impl->runs.sleep_identity = nullptr;
        // Program-scope variables die in reverse construction order while the engine still runs their destructors;
        // a destructor's error is reported through the script error handler, never propagated
        if (impl->backend && impl->global_environment_) {
            release_program_scope_in_reverse();
        }
        retire_coroutines();
        // What the host still holds of the program goes next: the functions its callbacks and receivers call, then every
        // instance still alive (a reference cycle keeps it, or a value the host kept) runs its destructors
        release_held_values(true);
        if (impl->backend) { destroy_surviving_instances(); }
        impl->format_literal_rows_.clear();
        impl->tearing_down = true;
        impl->backend.reset();
        // no script runs from here: the markers' inert section goes, and a section a host value still holds is inert past the engine
        impl->profile_inert_section_ = script_value(std::monostate{}, nullptr);
        for (const auto& state : impl->profile_states_) { state->end_sections(); }
        try {
            for (const auto& def : definitions_for_teardown()) {
                for (auto& live : def->live_instances()) { impl->teardown_survivors_.push_back(std::move(live)); }
            }
        } catch (...) {}
        // Definitions a host or a captured environment keeps alive past this point must not
        // consult the engine from an instance destructor (registry_lock reads it)
        for (auto& [name, def] : impl->classes) { if (def) { def->detach_for_teardown(); } }
        for (auto& [id, def] : impl->classesByTypeId) { if (def) { def->detach_for_teardown(); } }
        for (auto& [type, def] : impl->classesByType) { if (def) { def->detach_for_teardown(); } }
        for (auto& [name, def] : impl->class_registry_.script_classes_) { if (def) { def->detach_for_teardown(); } }
        // a definition no map holds (a binder that outlives the engine) would erase its clone function through a dead engine
        for (auto& [def, clone] : std::exchange(impl->class_clone_functions_, {})) { const_cast<class_definition*>(def)->detach_for_teardown(); }
        // Program-scope values close cycles through the environment (a class's methods and a closure reach it as their
        // definition scope while it holds them): emptying it lets every one of them die with the engine
        if (impl->backend) { impl->backend->note_layout_move(); }   // no folded program-scope read outlives the scope's values
        if (impl->global_environment_) { impl->global_environment_->clear_values(); }
        for (auto& [place, storage] : impl->static_locals_) { script_value dying = std::move(storage->cell); }   // one a teardown destructor set
        for (auto& [name, def] : impl->class_registry_.script_classes_) { if (def) { def->release_values_for_teardown(); } }
        for (auto& [name, def] : impl->classes) { if (def && def->is_script_class()) { def->release_values_for_teardown(); } }
        script_value::release_deferred_cell_cycles(this);
        release_surviving_instances();
        // a destructor that ran during teardown may have held a value
        release_held_values();
        release_held_values(true);
        retire_coroutines();
#ifdef JAISCRIPT_VM_COVERAGE
        census::clear_position();   // no script runs past here, and the coverage rows the position names die with the engine
#endif
        // what a host still holds counts on past the engine, and gives its charges back to the account alone
        detail::memory_account_close(impl->limits_.account, impl->limits_);
        impl->limits_.account = nullptr;
        if (impl->process_ends_) { (void)impl.release(); }
    }
}

std::unique_ptr<script_array>& detail::engine_access::spare_elements(engine& a_engine) noexcept { return a_engine.impl->spare_elements_; }
void detail::engine_access::process_ends(engine& a_engine) noexcept {
#ifndef JAISCRIPT_ASAN   // a leak check wants every block back
    a_engine.impl->process_ends_ = true;
#endif
}

execution_backend* engine::backend() const {
    if (!impl->backend) {
        if (impl->tearing_down) {
            return nullptr;
        }
        auto* self = const_cast<engine*>(this);
        if (impl->current_backend_type == backend_type::vm) {
            impl->backend = create_vm_backend();
        } else {
            impl->backend = detail::make_interpreter_backend(&impl->string_symbolizer_, impl->global_environment_);
        }
        self->wire_backend();
    }
    return impl->backend.get();
}

int engine::cpp_signature_cost(const script_value* args, const std::vector<param_type_info>& signature) const {
    // an empty signature is an untyped (legacy) entry: viable at a high cost, so a typed overload always wins
    return signature.empty() ? 1000 : compute_param_match_cost(args, signature, impl->conversions.get(), &impl->classesByType, &impl->classes);
}

std::optional<checked_result<script_value>> engine::parallel_operator_call(const script_value& self, uint64_t id, std::vector<script_value> args) const {
    if (!parallel_region_active()) { return std::nullopt; }
    execution_backend* backend = region_chunk_backend();
    return backend ? backend->parallel_operator_call(self, id, std::move(args)) : std::nullopt;
}

uint64_t engine::reflected_operator_id(uint64_t op_id) const noexcept {
    for (const auto& [op, reflected] : impl->reflected_operator_ids_) {
        if (op == op_id) { return reflected; }
    }
    return 0;
}

bool engine::global_plus_takes(const script_value& left, const script_value& right) const {
    return impl->operator_table_.overload(detail::op_slot::plus, left, right).is_function();
}

const engine::map_key_ids& engine::map_key_operator_ids() const noexcept { return impl->map_key_ids_; }

uint64_t engine::compound_operator_id(uint64_t op_id) const noexcept {
    for (const auto& [op, compound] : impl->compound_operator_ids_) {
        if (op == op_id) { return compound; }
    }
    return 0;
}

void engine::initialize_engine_reference() {
    // Pass the engine reference to the conversion registry
    impl->conversions->set_engine(this);

    // Initialize cached operator symbol IDs for fast operator overload lookup
    impl->op_plus_id_ = impl->string_symbolizer_.intern("+");
    impl->op_minus_id_ = impl->string_symbolizer_.intern("-");
    impl->op_star_id_ = impl->string_symbolizer_.intern("*");
    impl->op_slash_id_ = impl->string_symbolizer_.intern("/");
    impl->op_percent_id_ = impl->string_symbolizer_.intern("%");
    impl->op_less_id_ = impl->string_symbolizer_.intern("<");
    impl->op_less_equal_id_ = impl->string_symbolizer_.intern("<=");
    impl->op_greater_id_ = impl->string_symbolizer_.intern(">");
    impl->op_greater_equal_id_ = impl->string_symbolizer_.intern(">=");
    impl->op_equal_equal_id_ = impl->string_symbolizer_.intern("==");
    impl->op_bang_equal_id_ = impl->string_symbolizer_.intern("!=");
    impl->op_spaceship_id_ = impl->string_symbolizer_.intern("<=>");
    impl->op_ampersand_id_ = impl->string_symbolizer_.intern("&");
    impl->op_pipe_id_ = impl->string_symbolizer_.intern("|");
    impl->op_caret_id_ = impl->string_symbolizer_.intern("^");
    impl->op_left_shift_id_ = impl->string_symbolizer_.intern("<<");
    impl->op_right_shift_id_ = impl->string_symbolizer_.intern(">>");
    impl->post_load_id_ = impl->string_symbolizer_.intern("post_load");
    for (const char* op : {"+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>", "<", "<=", ">", ">=", "==", "!=", "<=>"}) {
        impl->reflected_operator_ids_.emplace_back(impl->string_symbolizer_.intern(op), impl->string_symbolizer_.intern(reflected_operator_name(op)));
    }
    impl->map_key_ids_ = map_key_ids{impl->op_less_id_, impl->op_spaceship_id_, impl->op_equal_equal_id_, impl->string_symbolizer_.intern("hash")};
    for (const char* op : {"+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"}) {
        impl->compound_operator_ids_.emplace_back(impl->string_symbolizer_.intern(op), impl->string_symbolizer_.intern(std::string(op) + "="));
    }

    // Now that we have a proper engine reference, add conversions and functions that create script_value
    auto engine_weak = this;
    
    // Set up custom extractor for class_instance objects in the conversion registry
    impl->conversions->set_custom_extractor([this](std::string_view type_name, const detail::object_ref& obj) -> std::shared_ptr<void> {
        // dynamic_binder creates objects with type_name matching the class name
        auto classIt = impl->classes.find(type_name);
        if (classIt != impl->classes.end()) {
            // This is a registered class, obj should be a class_instance
            auto* instance = static_cast<class_instance*>(obj.instance_pointer());
            if (!instance) { return nullptr; }

            if (instance->script_layer_retired()) { instance->throw_retired_script_layer(); }
            script_value cppObjValue = instance->native_or_throw();
            if (!cppObjValue.is_null() && cppObjValue.type() == script_value_type::jai_object_type) {
                // Direct access to the object_holder to avoid recursive extraction. An extended
                // object's holder is non-owning: hand its pointer out as an unowned alias (the
                // shared_ptr extraction path upgrades it through engine_lock_instance_cpp_object).
                auto objHolder = cppObjValue.get_object_holder();
                if (objHolder->holds_object()) { return objHolder->host_object(); }
                if (objHolder->bound_object()) { return std::shared_ptr<void>(std::shared_ptr<void>(), objHolder->bound_object()); }
            }
        }
        return nullptr;
    });
    
    // Register standard container conversions for common types
    conversions::conversion_manager conv_mgr(impl->conversions, this);
    
    // Vector conversions for common types
    conv_mgr.add_vector_conversion<int>();           // Platform int (usually int32_t)
    conv_mgr.add_vector_conversion<int32_t>();       // Explicit 32-bit
    conv_mgr.add_vector_conversion<int64_t>();       // Explicit 64-bit (same as script_int)
    conv_mgr.add_vector_conversion<float>();         // 32-bit float
    conv_mgr.add_vector_conversion<double>();        // 64-bit double (same as script_float)
    conv_mgr.add_vector_conversion<char>();          // Single character
    conv_mgr.add_vector_conversion<std::string>();   // Strings
    conv_mgr.add_vector_conversion<bool>();          // Booleans
    
    // Map conversions for common key/value combinations
    // String keys (most common)
    conv_mgr.add_map_conversion<std::string, int>();
    conv_mgr.add_map_conversion<std::string, int32_t>();
    conv_mgr.add_map_conversion<std::string, int64_t>();
    conv_mgr.add_map_conversion<std::string, double>();
    conv_mgr.add_map_conversion<std::string, float>();
    conv_mgr.add_map_conversion<std::string, std::string>();
    conv_mgr.add_map_conversion<std::string, bool>();
    
    // Integer keys
    conv_mgr.add_map_conversion<int, int>();
    conv_mgr.add_map_conversion<int, int32_t>();
    conv_mgr.add_map_conversion<int, int64_t>();
    conv_mgr.add_map_conversion<int, double>();
    conv_mgr.add_map_conversion<int, float>();
    conv_mgr.add_map_conversion<int, std::string>();
    conv_mgr.add_map_conversion<int, bool>();
    
    conv_mgr.add_map_conversion<int32_t, int>();
    conv_mgr.add_map_conversion<int32_t, int32_t>();
    conv_mgr.add_map_conversion<int32_t, int64_t>();
    conv_mgr.add_map_conversion<int32_t, double>();
    conv_mgr.add_map_conversion<int32_t, std::string>();
    
    conv_mgr.add_map_conversion<int64_t, int>();
    conv_mgr.add_map_conversion<int64_t, int32_t>();
    conv_mgr.add_map_conversion<int64_t, int64_t>();
    conv_mgr.add_map_conversion<int64_t, double>();
    conv_mgr.add_map_conversion<int64_t, std::string>();
    
    // Double keys
    conv_mgr.add_map_conversion<double, double>();
    conv_mgr.add_map_conversion<double, int>();
    conv_mgr.add_map_conversion<double, std::string>();
    
    // Nested vector conversions
    conv_mgr.add_vector_conversion<std::vector<int>>();
    conv_mgr.add_vector_conversion<std::vector<double>>();
    conv_mgr.add_vector_conversion<std::vector<std::string>>();
    
    // Map of vectors
    conv_mgr.add_map_conversion<std::string, std::vector<int>>();
    conv_mgr.add_map_conversion<std::string, std::vector<double>>();
    conv_mgr.add_map_conversion<std::string, std::vector<std::string>>();
    
    // Bound array conversions for zero-copy performance
    conv_mgr.add_bound_array_conversion<int>();
    conv_mgr.add_bound_array_conversion<int32_t>();
    conv_mgr.add_bound_array_conversion<int64_t>();
    conv_mgr.add_bound_array_conversion<float>();
    conv_mgr.add_bound_array_conversion<double>();
    conv_mgr.add_bound_array_conversion<char>();
    conv_mgr.add_bound_array_conversion<std::string>();
    conv_mgr.add_bound_array_conversion<bool>();
    
    // Bound map conversions
    conv_mgr.add_bound_map_conversion<std::string, int>();
    conv_mgr.add_bound_map_conversion<std::string, int64_t>();
    conv_mgr.add_bound_map_conversion<std::string, double>();
    conv_mgr.add_bound_map_conversion<std::string, float>();
    conv_mgr.add_bound_map_conversion<std::string, std::string>();
    conv_mgr.add_bound_map_conversion<std::string, bool>();
    
    // Register custom conversions for numeric types
    // int32_t conversion with bounds checking
    conv_mgr.add_custom_conversion<int32_t>(
        [](const script_value& v) -> int32_t {
            script_int val = v.as_int();
            if (val > std::numeric_limits<int32_t>::max() || val < std::numeric_limits<int32_t>::min()) {
                throw std::overflow_error("Value " + std::to_string(val) + " is out of range for int32_t");
            }
            return static_cast<int32_t>(val);
        },
        [engine_weak](const int32_t& val) -> script_value {
            return script_value(static_cast<script_int>(val), engine_weak);
        }
    );
    
    // int64_t is the same as script_int, so direct conversion
    conv_mgr.add_custom_conversion<int64_t>(
        [](const script_value& v) -> int64_t {
            return v.as_int();
        },
        [engine_weak](const int64_t& val) -> script_value {
            return script_value(val, engine_weak);
        }
    );
    
    // float conversion with potential precision loss
    conv_mgr.add_custom_conversion<float>(
        [](const script_value& v) -> float {
            return static_cast<float>(v.as_float());
        },
        [engine_weak](const float& val) -> script_value {
            return script_value(static_cast<script_float>(val), engine_weak);
        }
    );

    // Register standard container conversions now that we have engine reference
    add_standard_conversions();

    // BOOTSTRAP: Manually register class_definition to avoid chicken-and-egg problem
    // We can't use dynamic_binder because it would try to create a script_value wrapping
    // a class_definition, which requires class_definition to already be registered!
    {
        auto class_def = std::make_shared<class_definition>("class_definition",
            impl->class_definition_type_id_, class_definition::cpp_class, engine_weak);
        // Manually set the persistent type_info using engine's interning
        class_def->set_type_info(get_type_info_object("class_definition"));
        // Register in all the maps
        impl->classes["class_definition"] = class_def;
        impl->classesByTypeId[impl->class_definition_type_id_] = class_def;
        auto reg_result = impl->class_registry_.register_cpp_class(class_def);
        if (!reg_result) {
            throw runtime_error("Failed to register class_definition metaclass during bootstrap");
        }
    }

    // Register int64_t to int conversion with bounds checking
    conversions::conversion_manager conv_manager(impl->conversions, this);
    conv_manager.add_custom_conversion<int>(
        [](const script_value& v) -> int {
            script_int val = v.as_int();  // Use as_int() instead of as<int64_t>()
            if (val > std::numeric_limits<int>::max() || val < std::numeric_limits<int>::min()) {
                throw std::overflow_error("Value " + std::to_string(val) + " is out of range for int");
            }
            return static_cast<int>(val);
        },
        [engine_weak](const int& val) -> script_value {
            return script_value(static_cast<script_int>(val), engine_weak);
        }
    );
    
    // Add built-in functions
    add_variadic_function("print", [engine_weak](const std::vector<script_value>& args) -> checked_result<script_value> {
        std::string line;
        for (const auto& arg : args) {
            if (detail::plain_text_value(arg)) {
                line += arg.to_string();
                continue;
            }
            auto text = engine_weak->text_of(arg);   // the display text, a class's own to_string() speaking for its instances
            if (!text) { return text.error_value(); }
            if (engine_weak->backend_unwinding()) { return script_value(std::monostate{}, engine_weak); }
            line += text.value();
        }
        if (engine_weak->region_defers_output()) {
            engine_weak->defer_region_output(line + "\n");
            return script_value(std::monostate{}, engine_weak);
        }
        auto& out = engine_weak->get_output_stream();
        out << line;
        out << std::endl;
        return script_value(std::monostate{}, engine_weak);
    });
    
    // Template-string format specs (`${hp:.1f}`) desugar to a call of it at lex time, by the name no script reaches
    // (detail::k_splice_formatter); it is engine-core (not stdlib) so the language feature works on every engine. Directly
    // callable as format_value: format_value(3.14159, ".2f") -> "3.14".
    auto format_value_builtin = [engine_weak](const std::vector<script_value>& args) -> checked_result<script_value> {
        if (args.size() != 2 || !args[1].is_string()) {
            throw runtime_error("format_value expects (value, spec_string)");
        }
        const std::string& raw = args[1].as_string();
        detail::format_spec spec;
        if (!detail::parse_format_spec(raw, spec)) {
            throw runtime_error("unsupported format spec ':" + raw + "'");
        }
        if (!detail::plain_text_value(args[0]) && !detail::format_spec_needs_number(spec)) {
            auto text = engine_weak->text_of(args[0]);   // width and align pad the display text
            if (!text) { return text.error_value(); }
            if (engine_weak->backend_unwinding()) { return script_value(std::monostate{}, engine_weak); }
            return script_value(detail::format_value_with_spec(script_value(std::move(text.value()), engine_weak), spec, raw), engine_weak);
        }
        return script_value(detail::format_value_with_spec(args[0], spec, raw), engine_weak);
    };
    add_variadic_function("format_value", format_value_builtin);
    {
        detail::engine_access::library_names own_names(*this);
        add_variadic_function(std::string(detail::k_splice_formatter), format_value_builtin);
    }

    // same_object(x, y): the identity question `==` no longer asks (== is memberwise on
    // arrays, maps and class instances). References resolve to their referents, shared_ptr
    // handles to the shared object; primitives and strings carry no identity and compare
    // as values (detail/structural_equality.hpp). Engine-core so it exists on every engine.
    add_variadic_function("same_object", [engine_weak](const std::vector<script_value>& args) -> checked_result<script_value> {
        if (args.size() != 2) {
            throw runtime_error("'same_object' expects 2 arguments, got " + std::to_string(args.size()));
        }
        return script_value(detail::same_object(args[0], args[1]), engine_weak);
    });

    // debug::stack() and debug::locals([frame]) (docs/site/guide/05-control-flow.html): the running code's call stack, innermost first,
    // each frame as a trace line names it, and a frame's locals (0, the default: the caller's) as name -> a copy of the value.
    // Engine-core; they read the backend only when called. A parallel region's chunk answers from its own backend's frames, the body's
    // and the calls under it: the loop the engine runs a body in is that body's frame when the body is grafted into it (it carries the
    // body's name), and no frame of the script's when it calls the body
    auto script_frames = [engine_weak](execution_backend& be) {
        be.debug_settle_frames();
        std::vector<stack_frame> frames = be.debug_frames();
        if (&be != engine_weak->backend() && !frames.empty() && frames.back().function.starts_with("__jai_")) { frames.pop_back(); }
        return frames;
    };
    add_function("debug::stack", [engine_weak, script_frames]() -> std::vector<std::string> {
        std::vector<std::string> out;
        for (const auto& f : script_frames(*engine_weak->calling_backend())) { out.push_back(debug::controller::frame_text(f.function, f.file, f.line)); }
        return out;
    });
    add_variadic_function("debug::locals", [engine_weak, script_frames](const std::vector<script_value>& args) -> checked_result<script_value> {
        if (args.size() > 1 || (args.size() == 1 && !args[0].deref().is_int())) {
            throw runtime_error("'debug::locals' takes the frame to read as an int (0, the default: the caller's)");
        }
        const script_int frame = args.empty() ? 0 : args[0].deref().as_int();
        execution_backend* be = engine_weak->calling_backend();
        if (frame < 0 || static_cast<size_t>(frame) >= script_frames(*be).size()) {
            throw runtime_error("'debug::locals' has no frame " + std::to_string(frame) + ": debug::stack() lists the frames");
        }
        script_value out = script_value::make_map(engine_weak->get_type_info_string(), nullptr, engine_weak);
        auto& entries = const_cast<script_map&>(out.as_map());
        const bool chunk = be != engine_weak->backend();
        for (const auto& [name, value] : be->get_frame_locals(static_cast<size_t>(frame))) {
            if (chunk && name.starts_with("__")) { continue; }   // the chunk loop's own counters, in the frame a grafted body shares with it
            entries[script_value(name, engine_weak)] = clone_for_assignment(value);
        }
        return out;
    });

    // Locations (docs/site/guide/10-modules.html "Where files are"): where the running code, the
    // program's root file and the executable are, and the same resolution ladder import walks.
    // Engine-core so a program answers the same on every host; the file IO that USES a path
    // (file::read, file::write, file::list_directory) stays the host's to grant. Defined after the impl so
    // the helpers above this constructor's TU position are visible: see location builtins below.
	detail::register_math_namespace(*this);
	detail::register_array_namespace(*this);
	detail::register_map_namespace(*this);
    register_permission_builtins();
    register_location_builtins();

    // extend(object, Class): a script class layer over a C++ object, or a re-derived script
    // instance (docs/site/embedding/13-script-extensible.html). Engine-core so the language feature exists on
    // every engine.
    add_variadic_function("extend", [engine_weak](const std::vector<script_value>& args) -> checked_result<script_value> {
        if (args.size() != 2) {
            return checked_result<script_value>(make_error_code(runtime_error_code::extend_rejected), "extend expects (object, Class)");
        }
        auto extended = engine_weak->extend_checked(args[0], args[1], std::string());
        if (!extended) { return extended; }
        // A pure script value is C++'s T& extend(T& object, Class): the result names the argument, so `var w = extend(v, B)`
        // copies and `var& w = extend(v, B)` aliases v (the call-result rule)
        const script_value& object = args[0].deref();
        auto holder = object.raw_storage_index() == script_value::TYPEID_OBJECT && !object.is_shared_ptr_type() ? object.get_object_holder() : nullptr;
        if (!holder || !holder->is_instance() ||
            holder->unchecked_instance()->has_cpp_object()) {
            return extended;
        }
        if (auto* backend = engine_weak->get_execution_backend()) {
            host_slot slot;
            auto named = backend->host_reference_argument(args, 0, 0, slot, /*written=*/false);
            if (named && named.value().is_reference() && detail::same_object(named.value(), extended.value())) { return std::move(named.value()); }
        }
        return script_value::make_cell_reference(std::move(extended.value()), engine_weak);
    });

    // a typed catch clause's test and its variable's value (the parser's lowering, parser::try_statement)
    {
        detail::engine_access::library_names own_names(*this);
        add_function("catch_takes#", [this](const script_value& caught, const std::string& type_name) -> bool {
            return catch_clause_takes(caught, type_name);
        });
        add_function("catch_value#", [](const script_value& caught) -> script_value { return script_value(caught.deref()); });
    }
    for (unsigned kind = 0; kind < k_error_kind_count; ++kind) {
        const char* name = error_kind_name(static_cast<error_kind>(kind));
        add_global(std::string("error_kind::") + name, std::string(name), false);
    }

    // Parallel builtins (parallel_transform v0). thread_count()
    // reports the worker count a region uses without constructing the pool.
    add_function("thread_count", [this]() -> script_int {
        return static_cast<script_int>(parallel_thread_count());
    });
    add_function("parallel_spinup", [this]() { parallel_spinup(); });
    // sleep(seconds): a call the backends see binding this function runs engine::sleep_builtin in place (VM op_sleep)
    register_overload_impl("sleep", 1, [this](const std::vector<script_value>& args) -> checked_result<script_value> {
        return sleep_builtin(args.size() == 1 ? args[0] : script_value(std::monostate{}, this));   // the overload set admits one argument
    }, {param_type_info(script_value_type::jai_float_type)}, false, {});
    if (auto bound = impl->global_environment_->get(impl->string_symbolizer_.intern("sleep")); bound && bound.value().is_function()) {
        impl->runs.sleep_function = bound.value();
        impl->runs.sleep_identity = &impl->runs.sleep_function.unchecked_as_function();
    }
    add_variadic_function("parallel_transform", [this](const std::vector<script_value>& args) -> checked_result<script_value> {
        return detail::run_parallel_transform(*this, args);
    });
    add_function_with_arity("parallel_reduce", [this](const std::vector<script_value>& args) -> checked_result<script_value> {
        return detail::run_parallel_reduce(*this, args);
    }, 4);
    add_function_with_arity(std::string(parallel_for_stmt::k_counted_range), [this](const std::vector<script_value>& args) -> checked_result<script_value> {
        return detail::parallel_counted_range(*this, args);
    }, 5);

    // binary::reader / writer / layout and the width tokens (detail/binary_data.hpp): string's reader() builtin
    // returns a binary::reader, so the library exists on every engine
    binary::register_library(*this);
    // regex, regex::match and regex::escape (detail/regex_library.hpp): engine-core, so a constant pattern compiles once at load
    detail::regex_library::register_library(*this);
    detail::template_library::register_library(*this);
    // reflect::type, the value a type argument passes (detail/type_value.hpp)
    detail::register_type_library(*this);
    // profile::scoped, profile::count and profile::section (detail/profile_markers.hpp): on every engine, so a script that places
    // markers loads whether or not its host profiles
    detail::register_profile_markers(*this);
    // the library's builtins that touch what other threads share: scheduling, a nested region, an object's class; every other one is
    // parallel (a namespace form's callback runs on the calling chunk's backend, as its method form's does; print on a region's chunk
    // writes into the chunk, deferred_output)
    for (const char* name : {"sleep", "extend", "parallel_transform", "parallel_reduce"}) {
        serial_function(name);
    }
    serial_function(std::string(parallel_for_stmt::k_counted_range));
}


held_value::held_value(script_value value, engine* holder) : script_value(std::move(value)), engine_(holder) {
    if (engine_) {
        engine_->register_held(this);
        if (engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_created(this); }
    }
}

held_value::held_value(script_value value, engine* holder, bool callback) : script_value(std::move(value)), engine_(holder), callback_(callback) {
    if (engine_) {
        engine_->register_held(this);
        if (engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_created(this); }
    }
}

held_value::held_value(const held_value& other) : script_value(static_cast<const script_value&>(other)), engine_(other.engine_), outlived_(other.outlived_), callback_(other.callback_) {
    if (engine_) {
        engine_->register_held(this);
        if (engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_copied(&other, this); }
    }
}

// A moved hold keeps its place among the engine's: the holds are released in the order they were made, wherever they moved since
held_value::held_value(held_value&& other) noexcept : script_value(static_cast<script_value&&>(other)), engine_(other.engine_), outlived_(other.outlived_), callback_(other.callback_) {
    if (engine_) {
        engine_->move_held(&other, this);
        if (engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_moved(&other, this); }
    }
    other.engine_ = nullptr;   // the moved-from value is a plain null: it names no engine
    other.outlived_ = 0;
}

void held_value::rebind(engine* holder, uint8_t outlived) {
    if (engine_ != holder) {
        if (engine_) {
            if (engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_destroyed(this); }
            engine_->unregister_held(this);
        }
        engine_ = holder;
        if (engine_) { engine_->register_held(this); }
    }
    outlived_ = outlived;
}

held_value& held_value::operator=(const held_value& other) {
    if (this != &other) {
        static_cast<script_value&>(*this) = static_cast<const script_value&>(other);
        rebind(other.engine_, other.outlived_);
        if (engine_ && engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_copied(&other, this); }
    }
    return *this;
}

held_value& held_value::operator=(held_value&& other) noexcept {
    if (this != &other) {
        engine* holder = other.engine_;
        const uint8_t outlived = other.outlived_;
        static_cast<script_value&>(*this) = static_cast<script_value&&>(other);
        rebind(holder, outlived);
        if (holder && holder->in_sandbox()) [[unlikely]] { holder->sandbox_note_held_moved(&other, this); }
        other.rebind(nullptr, 0);
    }
    return *this;
}

held_value& held_value::operator=(script_value value) {
    const uint8_t outlived = value.is_outlived() ? 1 : 0;
    engine* holder = outlived ? nullptr : value.payload_engine() ? value.payload_engine() : engine_;
    static_cast<script_value&>(*this) = std::move(value);
    rebind(holder, outlived);
    if (holder && holder->in_sandbox()) [[unlikely]] { holder->sandbox_note_held_created(this); }
    return *this;
}

held_value::~held_value() {
    if (engine_) {
        if (engine_->in_sandbox()) [[unlikely]] { engine_->sandbox_note_held_destroyed(this); }
        engine_->unregister_held(this);
    }
}

void held_value::throw_outlived(uint8_t reason) {
    if (reason == 2) { throw runtime_error("Value outlived its snapshot."); }
    throw runtime_error("Value outlived its engine.");
}

void string_symbolizer::throw_frozen_miss(std::string_view name) {
    throw runtime_error("parallel_transform: name '" + std::string(name) + "' was not pre-warmed at the region barrier (internal) - please report this body shape");
}

void engine::register_held(held_value* held) {
    std::scoped_lock lock(impl->held_lock);
    held_value*& head = impl->held_head[held->callback_];
    held->previous_ = nullptr;
    held->next_ = head;
    if (head) { head->previous_ = held; }
    head = held;
}

void engine::unregister_held(held_value* held) noexcept {
    std::scoped_lock lock(impl->held_lock);
    held_value*& head = impl->held_head[held->callback_];
    if (held->previous_) { held->previous_->next_ = held->next_; } else if (head == held) { head = held->next_; }
    if (held->next_) { held->next_->previous_ = held->previous_; }
    held->previous_ = held->next_ = nullptr;
}

void engine::move_held(held_value* from, held_value* to) noexcept {
    std::scoped_lock lock(impl->held_lock);
    held_value*& head = impl->held_head[from->callback_];
    to->previous_ = from->previous_;
    to->next_ = from->next_;
    if (to->previous_) { to->previous_->next_ = to; } else if (head == from) { head = to; }
    if (to->next_) { to->next_->previous_ = to; }
    from->previous_ = from->next_ = nullptr;
}

// A callback's hold released here leaves its receiver connected and its std::function callable: from then on the engine's
// script receivers stay quiet (engine_quiet) and a kept callback throws
void engine::release_held_values(bool callbacks) noexcept {
    if (callbacks) { callbacks_released_ = true; }
    for (;;) {
        script_value doomed(std::monostate{}, nullptr);
        held_value* released = nullptr;
        {
            std::scoped_lock lock(impl->held_lock);
            held_value*& head = impl->held_head[callbacks];
            held_value* held = head;
            if (!held) { return; }
            head = held->next_;
            if (held->next_) { held->next_->previous_ = nullptr; }
            held->previous_ = held->next_ = nullptr;
            held->engine_ = nullptr;
            held->outlived_ = 1;
            released = held;
            doomed = std::move(static_cast<script_value&>(*held));
            static_cast<script_value&>(*held) = script_value::outlived();
        }
        if (sandbox_depth_ != 0) [[unlikely]] { sandbox_note_held_destroyed(released); }
        // released outside the lock: a destructor it runs may hold or drop values of its own
    }
}

void engine::register_coroutine(coroutine_handle* a_coroutine) noexcept {
    a_coroutine->previous_ = nullptr;
    a_coroutine->next_ = impl->coroutine_head;
    if (impl->coroutine_head) { impl->coroutine_head->previous_ = a_coroutine; }
    impl->coroutine_head = a_coroutine;
    if (sandbox_depth_ != 0) [[unlikely]] { sandbox_note_coroutine_created(a_coroutine); }
}

checked_result<void> engine::refuse_retype(uint64_t id, uint8_t origin, std::string_view shown, const type_info* before, const type_info* after, std::string_view after_shown,
                                           std::string_view before_shown) {
    std::string running;
    const auto& programs = impl->running_declarations_;   // the innermost is the program declaring it, checked against its new type
    for (size_t i = 0; running.empty() && i + 1 < programs.size(); ++i) {
        if (detail::program_relies(*programs[i].declarations, id, origin, before, after)) { running = "<script>"; }
    }
    for (coroutine_handle* c = impl->coroutine_head; running.empty() && c; c = c->next_) {
        const auto& fn = c->function_;
        if (c->status_ != coroutine_handle::status::suspended || !fn) { continue; }
        const detail::declared_parameters parameters = detail::object_parameters(fn->parameters);
        if (detail::body_relies(fn->body.get(), id, origin, before, after, &parameters)) { running = fn->shown_name(); }
    }
    if (running.empty()) {
        if (execution_backend* be = backend()) { running = be->frame_where([&](const block_stmt* b, const frame_parameters* p) { return detail::body_relies(b, id, origin, before, after, p); }); }
    }
    if (running.empty()) { return {}; }
    return detail::retype_refusal(impl->string_symbolizer_, shown, before_shown.empty() ? before->canonical_name() : std::string(before_shown),
                                  !after_shown.empty() ? std::string(after_shown) : after && after->base_type != script_value_type::jai_any_type ? after->canonical_name() : "var", running);
}

void engine::note_retyped(uint64_t id, uint8_t origin, const type_info* before, const type_info* after) {
    ++impl->class_definition_epoch_;   // a constructor's chunk compiles again at its next construction
    if (execution_backend* be = backend()) { be->retyped(id, origin, before, after); }
}

checked_result<void> engine::change_const(uint64_t id, std::string_view shown, const script_value* cell, bool is_const) {
    struct held_root { std::string name; const block_stmt* body = nullptr; detail::const_verdicts verdicts; };
    std::vector<held_root> held;
    const auto& programs = impl->running_declarations_;   // the innermost is the program declaring it, checked against its new declarations
    for (size_t i = 0; i + 1 < programs.size(); ++i) {
        held.push_back({"<script>", nullptr, {}});
        detail::collect_const_verdicts(*programs[i].declarations, held.back().verdicts);
    }
    for (coroutine_handle* c = impl->coroutine_head; c; c = c->next_) {
        const auto& fn = c->function_;
        if (c->status_ == coroutine_handle::status::suspended && fn && fn->body) {
            held.push_back({std::string(fn->shown_name()), nullptr, {}});
            detail::collect_const_verdicts(fn->body->declarations, held.back().verdicts);
        }
    }
    execution_backend* be = backend();
    if (be) {
        be->frame_where([&](const block_stmt* b, const frame_parameters*) {
            if (b && std::none_of(held.begin(), held.end(), [&](const held_root& h) { return h.body == b; })) {
                held.push_back({std::string(), b, {}});
                detail::collect_const_verdicts(b->declarations, held.back().verdicts);
            }
            return false;
        });
    }
    mark_const_cell(cell, is_const);
    const_undo_log undo;
    impl->restamp_loaded(*this, &undo);
    std::string running;
    for (const held_root& h : held) {
        if (!h.body && detail::const_verdicts_moved(h.verdicts, const_writers_possible_)) { running = h.name; break; }
    }
    if (running.empty() && be) {
        running = be->frame_where([&](const block_stmt* b, const frame_parameters*) {
            for (const held_root& h : held) { if (h.body && h.body == b) { return detail::const_verdicts_moved(h.verdicts, const_writers_possible_); } }
            return false;
        });
    }
    if (!running.empty()) {   // every stamp the judgment moved goes back, whatever the pools now read
        mark_const_cell(cell, !is_const);
        for (auto it = undo.sites.rbegin(); it != undo.sites.rend(); ++it) { *it->first = it->second; }
        for (auto it = undo.uses.rbegin(); it != undo.uses.rend(); ++it) {
            const auto& [node, use, arg, argument] = *it;
            node->const_use = use; node->const_use_arg = arg; node->const_argument = argument;
        }
        return detail::const_change_refusal(impl->string_symbolizer_, shown, running);
    }
    impl->drop_compiled_programs();
    if (be) { be->const_changed(id); }
    return {};
}

bool engine::suspended_coroutine_where(const std::function<bool(const coroutine_handle&)>& a_picks) const {
    for (const coroutine_handle* c = impl->coroutine_head; c; c = c->next_) {
        if (c->status_ == coroutine_handle::status::suspended && a_picks(*c)) { return true; }
    }
    return false;
}

void engine::unregister_coroutine(coroutine_handle* a_coroutine) noexcept {
    if (sandbox_depth_ != 0) [[unlikely]] { sandbox_note_coroutine_destroyed(a_coroutine); }
    if (a_coroutine->previous_) { a_coroutine->previous_->next_ = a_coroutine->next_; } else if (impl->coroutine_head == a_coroutine) { impl->coroutine_head = a_coroutine->next_; }
    if (a_coroutine->next_) { a_coroutine->next_->previous_ = a_coroutine->previous_; }
    a_coroutine->previous_ = a_coroutine->next_ = nullptr;
}

// A coroutine still alive here is one the host owns or one a cycle keeps (a field of its own receiver): its frame, receiver and
// arguments die now, the last made first, and the handle names no engine afterwards. A destructor this runs may make or drop others
void engine::retire_coroutines() noexcept {
    while (coroutine_handle* coroutine = impl->coroutine_head) {
        unregister_coroutine(coroutine);
        // what it lets go may hold the last reference to it
        const std::shared_ptr<coroutine_handle> alive = coroutine->weak_from_this().lock();
        coroutine->retire();
    }
}

held_value engine::hold(script_value result) const {
    return held_value(std::move(result), const_cast<engine*>(this));
}

held_value engine::hold_callback(script_value value) const {
    return held_value(std::move(value), const_cast<engine*>(this), true);
}

namespace {
[[noreturn]] JAI_NOINLINE void throw_foreign_value(const char* what) {
    throw runtime_error(std::string("Cannot pass ") + what + " from another engine: values cross engines by copy (numbers, strings, math values and arrays and maps of them).");
}

// a foreign builtin type as this engine's: the scalars by name, arrays and maps by their translated parameters; nullptr for any type
// this engine cannot name without the other engine (a class, a function, a pointer)
type_info* translate_foreign_type(engine& self, const type_info* foreign, size_t depth = 0) {
    if (!foreign || depth > 64) { return nullptr; }
    switch (foreign->base_type) {
        case script_value_type::jai_int_type:
        case script_value_type::jai_float_type:
        case script_value_type::jai_bool_type:
        case script_value_type::jai_char_type:
        case script_value_type::jai_string_type: {
            type_info* result = detail::engine_access::get_type_info_by_name(self, foreign->type_name);
            return result && result->base_type == foreign->base_type ? result : nullptr;
        }
        case script_value_type::jai_array_type: {
            if (!foreign->element_type()) { return detail::engine_access::get_type_info_array(self, nullptr); }
            type_info* element = translate_foreign_type(self, foreign->element_type(), depth + 1);
            return element ? detail::engine_access::get_type_info_array(self, element) : nullptr;
        }
        case script_value_type::jai_map_type: {
            type_info* key = foreign->key_type() ? translate_foreign_type(self, foreign->key_type(), depth + 1) : nullptr;
            type_info* value = foreign->value_type() ? translate_foreign_type(self, foreign->value_type(), depth + 1) : nullptr;
            if ((foreign->key_type() && !key) || (foreign->value_type() && !value)) { return nullptr; }
            return detail::engine_access::get_type_info_map(self, key, value);
        }
        default:
            if (script_array::vec_kind_of(foreign->base_type) != script_array::kind_t::hetero) { return detail::engine_access::get_type_info_math(self, foreign->base_type); }
            return nullptr;
    }
}
}

script_value engine::import_value(const script_value& value) {
    if (value.is_outlived()) { held_value::throw_outlived(); }
    struct import_step { const script_value* from; script_value* to; };
    script_value result(std::monostate{}, nullptr);
    std::vector<import_step> pending{{&value, &result}};
    while (!pending.empty()) {
        const import_step step = pending.back();
        pending.pop_back();
        const script_value& from = *step.from;
        script_value& to = *step.to;
        switch (from.raw_storage_index()) {
            case script_value::TYPEID_NULL: to = script_value(std::monostate{}, this); break;
            case script_value::TYPEID_INT: to = script_value(from.unchecked_as_int(), this); break;
            case script_value::TYPEID_FLOAT: to = script_value(from.unchecked_as_float(), this); break;
            case script_value::TYPEID_BOOL: to = script_value(from.unchecked_as_bool(), this); break;
            case script_value::TYPEID_CHAR: to = script_value(from.unchecked_as_char(), this); break;
            case script_value::TYPEID_STRING: to = script_value(from.unchecked_as_string(), this); break;
            case script_value::TYPEID_UTF8_STRING: to = script_value::make_utf8(from.unchecked_as_utf8().bytes, this); break;
            case script_value::TYPEID_ARRAY: {
                const script_array& items = *from.unchecked_get_array_storage();
                const type_info* declared = from.get_type_info();
                type_info* element = declared && declared->element_type() ? translate_foreign_type(*this, declared->element_type()) : nullptr;
                if (items.kind() == script_array::kind_t::obj && !items.empty()) { throw_foreign_value("an object"); }
                const bool typed_copy = items.is_typed() && element && items.kind() != script_array::kind_t::obj;
                to = script_value::make_array(typed_copy ? element : nullptr, this);
                script_array& copy = *to.get_array_storage();
                if (typed_copy) {
                    copy.assign_buffer(items);
                    if (copy.kind() == script_array::kind_t::str) {
                        for (auto& text : copy.strs()) { text = script_value::acquire_string_box(this, script_string(*text)); }
                    }
                } else if (items.is_typed()) {
                    for (size_t i = 0; i < items.size(); ++i) { copy.push(import_value(items.get(i, this))); }
                } else {
                    copy.values().resize(items.size(), script_value(std::monostate{}, this));
                    for (size_t i = items.size(); i-- > 0;) { pending.push_back({&items.values()[i], &copy.values()[i]}); }
                }
                break;
            }
            case script_value::TYPEID_MAP: {
                const script_map& entries = from.unchecked_as_map();
                const type_info* declared = from.get_type_info();
                type_info* key_type = declared && declared->key_type() ? translate_foreign_type(*this, declared->key_type()) : nullptr;
                type_info* value_type = declared && declared->value_type() ? translate_foreign_type(*this, declared->value_type()) : nullptr;
                to = script_value::make_map(key_type, value_type, this);
                script_map& copy = to.as_map();
                std::vector<std::pair<script_value, const script_value*>> keyed;
                keyed.reserve(entries.size());
                for (const auto& [key, item] : entries) {
                    keyed.emplace_back(import_value(key), &item);
                    copy[keyed.back().first] = script_value(std::monostate{}, this);
                }
                for (auto& [key, item] : keyed) { pending.push_back({item, &copy[key]}); }
                break;
            }
            case script_value::TYPEID_OBJECT:
            case script_value::TYPEID_WEAK_PTR:
                throw_foreign_value("an object");
            case script_value::TYPEID_FUNCTION:
                throw_foreign_value("a function");
            case script_value::TYPEID_PROFILE_SECTION:
                throw_foreign_value("a profile::section");
            case script_value::TYPEID_REFERENCE:
            case script_value::TYPEID_CPP_BOUND:
            case script_value::TYPEID_PARALLEL_BORROW:
                throw_foreign_value("a reference");
            default:
                if (script_value::is_math_index(from.raw_storage_index())) {
                    uint32_t words[4] = {};
                    from.math_words_as(from.type(), words);
                    to = script_value::make_vec(from.type(), words, this);
                    break;
                }
                throw_foreign_value("a value");
        }
    }
    return result;
}

bool engine::owns_value(const script_value& value) const noexcept {
    if (value.is_outlived()) { return false; }
    if (const engine* owner = value.payload_engine()) { return owner == this; }
    const type_info* stamp = value.type_info_raw();
    if (!stamp || stamp == impl->type_info_int_ || stamp == impl->type_info_float_ || stamp == impl->type_info_string_ ||
        stamp == impl->type_info_bool_ || stamp == impl->type_info_char_) {
        return true;
    }
    return impl->interned_here(stamp);
}

held_value engine::execute(const std::string& scriptContent) {
    return execute(scriptContent, instance_variables{});
}

held_value engine::execute(const std::string& scriptContent, const instance_variables& instanceVars) {
    if (auto entry = impl->text_run_last(scriptContent)) { return hold(impl->execute_cache_hit(*this, std::move(entry), instanceVars, scriptContent)); }
    return hold(execute_source(scriptContent, instanceVars, "<script>"));
}

const instance_variables* engine::debug_evaluation_scope() const noexcept { return impl->evaluation_scope_; }

script_value engine::debug_evaluate(const std::string& text, instance_variables& scope) {
    const instance_variables names = scope;
    struct scope_guard { instance_variables*& slot; instance_variables* saved; ~scope_guard() { slot = saved; } } guard{impl->evaluation_scope_, impl->evaluation_scope_};
    impl->evaluation_scope_ = &scope;
    return execute_source(text, names, std::string(debug::evaluation_source));
}

script_value engine::execute_file_source(const std::string& resolvedPath, const std::string& content) {
    detail::load_phase_scope reporting(impl->collector(), detail::load_collector::k_no_file, load_phase::other);
    std::error_code ec;
    const std::filesystem::path canonical = is_enabled(permissions::filesystem) ? std::filesystem::weakly_canonical(resolvedPath, ec) : std::filesystem::path();
    const std::string running = canonical.empty() || ec ? resolvedPath : canonical.string();
    implementation::running_root_scope running_root(impl->running_roots_, running);
    const std::string& attributed = impl->import_cache.count(running) ? running : resolvedPath;   // a module's path: that module's unit
    return impl->run_as_module(attributed, nullptr, [&] { return execute_source(content, instance_variables{}, attributed); });
}

detail::loaded_source engine::read_include_file(const std::string& resolvedPath) {
    detail::loaded_source loaded = impl->load_source(resolvedPath, detail::source_mode::text);
    if (loaded.status != detail::loaded_source::state::missing) {
        impl->note_closure_file(resolvedPath, loaded.status == detail::loaded_source::state::loaded && loaded.stamp.stamped, loaded.stamp.mtime, loaded.stamp.size);
    }
    return loaded;
}

detail::loaded_source engine::load_source(const std::string& path, detail::source_mode mode) {
    return impl->load_source(path, mode);
}

bool engine::stamp_source(const std::string& path, uint64_t& mtime, uint64_t& size) const {
    return impl->stat_mtime_size(path, mtime, size);
}

bool engine::stamps_stand(const std::vector<detail::source_stamp>& stamps) const {
    return impl->stamps_stand(stamps);
}

script_value engine::execute_include_source(const std::string& resolvedPath, const detail::loaded_source& content, std::string_view scope,
                                            environment& in, std::string_view written, const include_names& around) {
    struct open_include {
        implementation::block_include*& innermost;
        implementation::block_include* outer;
        ~open_include() { innermost = outer; }
    } open{ impl->block_include_, impl->block_include_ };
    implementation::block_include here{ std::string(written), &in, around.declared, around };
    if (open.outer && open.outer->in == &in) { here.names.insert(here.names.end(), open.outer->names.begin(), open.outer->names.end()); }
    impl->block_include_ = in.program_top() ? nullptr : &here;
    return execute_source(content.text, instance_variables{}, resolvedPath, true, scope, &content.stamp);
}

held_value engine::execute(script_source source) { return hold(execute_unheld(source)); }

script_value engine::execute_unheld(script_source source) {
    if (source.literal()) {
        auto it = impl->literal_script_cache.find({source.data(), source.size()});
        if (it != impl->literal_script_cache.end()) {
            if (it->second->epoch == impl->script_cache_epoch && !impl->parse_moved(*it->second)) {   // a spliced include's change re-parses on this tier too
                auto entry = it->second;
                return impl->execute_cache_hit(*this, std::move(entry), instance_variables{},
                                               std::string_view(source.data(), source.size()));
            }
            impl->literal_script_cache.erase(it);
        }
    }
    std::string content(source.data(), source.size());
    script_value result = execute_source(content, instance_variables{}, "<script>");
    if (source.literal()) {
        if (auto entry = impl->find_cached_script("<script>", content)) {
            if (impl->literal_script_cache.size() >= implementation::script_cache_max) {
                impl->literal_script_cache.clear();   // simple bound; repopulates on use
            }
            impl->literal_script_cache.emplace(
                implementation::literal_key{source.data(), source.size()}, std::move(entry));
        }
    }
    return result;
}

script_value engine::execute_source(const std::string& scriptContent, const instance_variables& instanceVars, const std::string& sourcePath, bool textual, std::string_view include_scope, const detail::text_stamp* loaded_under) {
    detail::load_collector* report = impl->collector();
    detail::load_phase_scope reporting(report, sourcePath, load_phase::other);
    impl->binding_gate(*this);
    impl->has_executed_ = true;
    implementation::load_scope loading(*impl);
    impl->note_root_source(sourcePath);
    try {
        // Prepare backend for new execution
        backend()->prepare_for_execution();

        // Identical source re-executes through its cached parse (and, on the vm, its
        // cached compiled chunk) — same semantics as re-executing a jaibite. Keyed on
        // (sourcePath, content): the same text under two paths gets two ASTs, each
        // stamped with its own filename (breakpoints/traces stay distinct). The jaibite
        // cache is real-file-path only ("<script>" is the raw-content sentinel; string
        // roots have no cache; dependencies can still load files — engine.hpp doc).
        // Disabling filesystem skips both cache probes and writes. A parse failure surfaces as
        // parse_error carrying the interned detail (file:line:col + message per error).
        std::filesystem::path cacheFile;
        bool cacheFresh = false;
        implementation::block_include* const block = textual ? impl->block_include_ : nullptr;
        detail::include_place place;
        if (const auto here = textual ? backend()->get_current_environment() : nullptr; here && here != impl->global_environment_) { place = impl->place_at(here); }
        if (block) { place.around = impl->names_held(*block); }
        auto cached = impl->acquire_entry(*this, scriptContent, sourcePath, cacheFile, cacheFresh, block ? block->written : std::string(), place);
        impl->note_text_stamp(*cached, loaded_under, scriptContent);
        for (const auto& s : cached->spliced_stamps) { impl->note_closure_file(s.path, true, s.mtime, s.size); }
        if (block) { impl->refuse_redeclared(*cached, scriptContent, *block); }
        implementation::rerun_pools rerun{*impl, impl->pools_before_rerun(*cached, scriptContent, textual)};

        // Static-check hook: one place, at the parse-cache entry — covers execute(),
        // hot-reload re-parses (new source = new entry) and registration-epoch changes.
        const auto parsed = cached;
        const size_t parsed_declarations = cached->declarations.size();
        const check_report& rep = impl->checked_report(*this, cached, scriptContent);
        // the check made the generic instances the unit names: their bodies' lines are statements a breakpoint binds to
        if (impl->debugger_ && (cached != parsed || cached->declarations.size() != parsed_declarations)) { impl->debugger_->note_source(sourcePath, &cached->declarations); }
        if (cached != parsed && !cacheFile.empty()) { cacheFresh = impl->cache_holds(*this, *cached, cacheFile, scriptContent); }   // the gather parsed the root again
        for (const auto& s : cached->spliced_stamps) { impl->note_closure_file(s.path, true, s.mtime, s.size); }   // the generics its instances were made from
        // a unit from a file (the root file, an include, an import) lists under its path
        const std::string_view listing_name = sourcePath.empty() ? std::string_view("<script>") : std::string_view(sourcePath);
        if (instanceVars.empty()) {
            impl->gate_checked(rep, scriptContent, listing_name);
        } else {
            // the text checked with the host's instance variables defined: its verdict depends on their names
            impl->gate_checked(impl->check_with_instance_vars(*this, *cached, instanceVars), scriptContent, listing_name);
        }
        if (!include_scope.empty()) { impl->warn_scoped_enums(*this, *cached, sourcePath, include_scope); }
        if (!textual) {
            impl->check_rerun_dependents(*this, cached, scriptContent);
            // a unit the program's pools hold (a module, a closure's unit) is checked against from here on as this run declares it
            if (impl->pooled_unit_keys_.count(sourcePath)) { impl->pool_unit(cached->declarations, sourcePath, impl->unit_key(*cached, scriptContent)); }
        }
        rerun.accept();   // checked: what runs from here is no rejected reload

        // Rewrite a missing/stale/rejected cache AFTER the check hook so a clean check
        // stamps checked_clean, and BEFORE execution on purpose: a runtime error doesn't
        // invalidate a good parse.
        const bool cacheWanted = !cacheFile.empty() && (!cacheFresh || cached->restamp);
        if (cacheWanted) { cached->foreign_cache_replaced = true; }
        if (cacheWanted && !impl->uncacheable(*cached)) {
            detail::load_phase_scope writing(report, load_phase::cache_write);
            impl->write_jaibite_cache(*this, cacheFile, *cached, sourcePath, scriptContent);
        }
        if (report && !cacheFile.empty()) { impl->note_cache_write(*report, *cached, sourcePath, cacheFile, cacheWanted); }

        // a textual include runs under the including unit and compiles once per such unit: the VM's chunk caches belong to one unit
        std::shared_ptr<void>& compiled_slot = textual ? cached->textual_compiled[backend()->current_unit().id] : cached->compiled;
        script_value result = impl->run_unit(*this, cached, compiled_slot, instanceVars.empty() ? nullptr : &instanceVars, scriptContent, textual);
        for (size_t i = 0; block && i < cached->declarations.size(); ++i) {   // the block's code spells the file's enum as the file does
            if (!cached->declarations[i] || cached->declarations[i]->get_type() != node_type::enum_decl) { continue; }
            const auto& declared = static_cast<const enum_decl&>(*cached->declarations[i]);
            if (const script_value* table = block->in->get_own_value_ptr(declared.name_id)) { block->in->define(impl->string_symbolizer_.intern(declared.written()), script_value(*table)); }
        }
        return result;

    } catch (const parse_error&) {
        // Parse errors should propagate as-is (don't wrap compilation errors)
        backend()->prepare_for_execution();
        throw;
    }
}

script_value engine::execute_parsed(const std::vector<declaration_ptr>& declarations,
                                    std::shared_ptr<void>& compiled_slot,
                                    const instance_variables* instanceVars, uint32_t unit, bool textual) {
    if (instanceVars || implementation::declares_names(declarations)) { ++impl->definition_epoch_; }   // such a run may (re)define anything a cached cross-function proof relied on
    impl->close_stamp_window();
    impl->register_generics(declarations, impl->unit_file(declarations));   // a later unit instantiates what this one declares
    // after a nested run the ambient re-aligns with the frame that resumes (the run may have made the first shadow under it)
    struct unit_scope { string_symbolizer& s; unit_stamp prev; execution_backend* be; ~unit_scope() { s.set_current_unit(prev); if (be) { be->sync_unit(); } } } unitScope{ impl->string_symbolizer_, impl->string_symbolizer_.current_unit(), backend() };
    if (!textual) {   // an include runs under the including unit
        const unit_stamp stamp{ unit, impl->string_symbolizer_.next_execution() };
        impl->unit_runs_.try_emplace(stamp.id, implementation::unit_runs{stamp.seq}).first->second.last = stamp.seq;
        impl->string_symbolizer_.set_current_unit(stamp);
    }
    struct running_scope {
        std::vector<implementation::running_unit>& running;
        ~running_scope() { running.pop_back(); }
    } running{impl->running_declarations_};
    impl->running_declarations_.push_back({&declarations, impl->string_symbolizer_.current_unit()});
    try {
        execution_backend* be = backend();
        const bool nested = be->is_executing();
        if (!nested) { note_host_entry(); }
        debug_execution_scope executing(*this);
        run_pin pin(nested ? this : nullptr);   // an include, an import or a host's execute inside running script

        // Push scope for instance variables if any
        bool hasInstanceVars = instanceVars && !instanceVars->empty();
        struct instance_scope_guard { execution_backend* be; ~instance_scope_guard() { if (be) { be->pop_instance_scope(); } } } instanceScope{ hasInstanceVars ? be : nullptr };
        instance_variables* const evaluated = hasInstanceVars ? std::exchange(impl->evaluation_scope_, nullptr) : nullptr;   // not a host's run inside the evaluation
        if (hasInstanceVars) {
            be->push_instance_scope();
            be->get_current_environment()->set_program_top(true);
            for (const auto& [name, value] : *instanceVars) {
                be->define_variable(name, evaluated ? value : make_value(value));   // a stopped frame's value stands as in its slot: a var takes any kind
            }
        }

        script_value result = textual ? be->execute_textual(declarations, compiled_slot) : be->execute(declarations, compiled_slot);
        if (evaluated && !be->is_unwinding()) {
            if (const auto scope = be->get_current_environment()) {
                for (auto& [name, value] : *evaluated) {
                    if (const script_value* now = scope->get_own_value_ptr(impl->string_symbolizer_.intern(name))) { value = *now; }
                }
            }
        }

        if (be->is_unwinding()) {
            if (be->is_executing()) { be->park_nested_failure(); }
            if (nested && be->get_current_exception().thrown) { be->throw_unwind_to_host(); }   // the host code that ran it may hand it back to script
            throw without_category_suffix(be->get_current_exception());
        }
        if (!nested && be->budget_overrun_at_return()) [[unlikely]] { throw script_exception(std::string(detail::raise_execution_budget(impl->limits_).static_msg)); }

        // No need to sync globals - they're already in the shared environment!


        return result;

    } catch (const script_exception&) {
        // Script exceptions bubble up to C++
        backend()->prepare_for_execution();
        throw;
    } catch (const std::runtime_error& e) {
        // Wrap runtime C++ exceptions as script exceptions for consistency
        backend()->prepare_for_execution();
        throw script_exception(std::string("C++ exception: ") + e.what());
    } catch (const std::exception& e) {
        // Wrap other C++ exceptions with their actual message
        backend()->prepare_for_execution();
        throw script_exception(std::string("C++ exception: ") + e.what());
    }
}

jai::jaibite engine::jaibite(const std::string& scriptContent) {
    impl->binding_gate(*this);
    lexer lexer(scriptContent, &impl->string_symbolizer_);
    auto tokens = lexer.tokenize();
    parser parser(tokens, &impl->string_symbolizer_, this, impl->registeredTemplateTypes);
    parser.source_text(scriptContent);
    auto parse_result = parser.parse();
    if (!parse_result) {
        throw parse_error(format_error(parse_result));
    }
    auto declarations = std::move(parse_result.value());
    // a text whose import or include lines name files is checked as execute(text) checks it, over the program those files make with
    // it: one text has one verdict on both entry points, and the bite's own check then sees what the files declare
    std::vector<std::string> roots;
    implementation::literal_unit_paths(declarations, roots);
    if (!roots.empty()) {
        implementation::load_scope loading(*impl);
        std::filesystem::path cache_file;
        bool cache_fresh = false;
        auto entry = impl->acquire_entry(*this, scriptContent, "<script>", cache_file, cache_fresh);
        impl->gate_checked(impl->checked_report(*this, entry, scriptContent), scriptContent);
    }
    auto hook = impl->take_reload_hook(declarations);
    jai::jaibite bite(weak_from_this(), std::move(declarations));
    bite.reload_hook_ = std::move(hook);
    bite.context_.namespace_queries = parser.namespace_queries();
    std::erase_if(bite.context_.namespace_queries, [](const std::string& q) { return q.starts_with("::"); });   // which names some class nests elsewhere is no part of what it was read by
    bite.context_.namespace_answers = impl->namespace_answers(bite.context_.namespace_queries);
    bite.context_.less_queries = parser.less_queries();
    bite.context_.less_answers = parser.less_answers();
    bite.context_.less_settled = parser.less_settled();
    check_bite(bite, &scriptContent);
    return bite;
}

// Static-check a bite once (diagnostics never re-trigger) and gate it; the proof pass re-stamps
// whenever the switch or the surface epoch moved. Source is only available at creation time (loaded
// bites format their listing without snippets).
void engine::check_bite(jai::jaibite& bite, const std::string* source) {
    // a bite outlives the parses a change of the program's generics makes again: the instances it carries follow that change here
    const bool stale = impl->withdraw_stale_instances(bite.declarations_);
    if (stale) { bite.compiled_.reset(); }
    const bool remakes = impl->remakes_instances(*this, bite.declarations_) || stale;   // as for a unit's entry (check_entry)
    if (bite.stamp_loaded_ && !remakes && impl->outside_key(*this, bite.context_.outside) == bite.context_.outside_key) {
        bite.check_state_ = jaibite::check_state::clean;   // the names the stamp resolved resolve here as where it was checked
        std::vector<implementation::closure_stamp> generic_files;
        impl->expand_generics(*this, bite.declarations_, generic_files);   // a loaded bite holds its instances: the engine learns what each was made from
    }
    bite.stamp_loaded_ = false;
    if (!bite.lowering_) { bite.lowering_ = std::make_shared<detail::aggregate_lowering_state>(); }
    auto& lowering = *std::static_pointer_cast<detail::aggregate_lowering_state>(bite.lowering_);
    const uint64_t want_proof_epoch = impl->type_proofs_ ? impl->check_surface_epoch_ : UINT64_MAX;
    const bool need_check = bite.check_state_ == jaibite::check_state::unchecked || remakes;
    const bool need_proofs = bite.proof_epoch_ != want_proof_epoch || !bite.autos_typed_ ||
                             (impl->lowering_on() && !lowering.built) || lowering.lowered_view != impl->lowering_on();
    if (need_check) { detail::set_aggregate_view(lowering, false); }   // diagnostics read the parsed bodies
    if (need_check || need_proofs) {
        detail::check_options o;
        o.diagnostics = need_check;
        o.proofs = need_check ? detail::check_options::proofs_t::leave : impl->type_proofs_ ? detail::check_options::proofs_t::stamp : detail::check_options::proofs_t::clear;
        o.stats = &impl->last_proof_stats_;
        o.program_names = &impl->program_names_;
        o.program_classes = &impl->program_classes_;
        o.program_enums = &impl->program_enums_;
        o.program_functions = &impl->program_functions_;
        o.program_globals = &impl->program_globals_;
        if (!need_check) { impl->lowering_view(*this, bite.declarations_, lowering); }   // this walk is the proof pass
        impl->gather_constant_texts(bite.declarations_);
        std::vector<std::string> outside;
        const bool record = need_check && !bite.context_recorded_;
        if (record) { o.outside = &outside; }
        check_report r;
        if (need_check) {   // the bite declares the instances its text needs (detail/generics.hpp)
            std::vector<implementation::closure_stamp> generic_files;
            bool expanded = false;
            r = impl->check_expanding(*this, bite.declarations_, [&]() -> const std::vector<declaration_ptr>& { return bite.declarations_; }, o, generic_files, expanded);
            if (expanded) { bite.compiled_.reset(); }
        } else {
            r = detail::run_static_check(*this, bite.declarations_, nullptr, o);
        }
        if (need_check) {
            bite.check_report_ = std::move(r);
            bite.check_state_ = bite.check_report_.has_errors()
                ? jaibite::check_state::flagged : jaibite::check_state::clean;
            if (record && bite.check_state_ == jaibite::check_state::clean) {
                bite.context_.outside_key = impl->outside_key(*this, outside);
                bite.context_.outside = std::move(outside);
                bite.context_recorded_ = true;
            }
            detail::check_options p = o;   // the proof pass alone reads the program's globals and types the auto slots
            p.outside = nullptr;
            p.diagnostics = false;
            p.proofs = impl->type_proofs_ ? detail::check_options::proofs_t::stamp : detail::check_options::proofs_t::clear;
            impl->lowering_view(*this, bite.declarations_, lowering);
            detail::run_static_check(*this, bite.declarations_, nullptr, p);
        }
        bite.proof_epoch_ = want_proof_epoch;
        bite.autos_typed_ = true;
    }
    impl->last_check_ = bite.check_report_;
    if (bite.check_report_.has_errors()) {
        throw static_check_error("static check failed:\n" +
                                 bite.check_report_.format(source ? std::string_view(*source) : std::string_view{}));
    }
}

held_value engine::execute(jai::jaibite& bite) { return hold(execute_unheld(bite)); }

void engine::refuse_foreign_bite(const jai::jaibite& bite) const {
    const std::weak_ptr<engine> none;
    const bool bound = bite.engine_.owner_before(none) || none.owner_before(bite.engine_);   // an engine no shared_ptr holds binds none
    if (bound && bite.engine_.lock().get() != this) {
        throw script_exception("jaibite: a bite runs in the engine that made it; carry it to another engine with save_bytes() and jaibite_load_bytes()");
    }
}

script_value engine::execute_unheld(jai::jaibite& bite) {
    refuse_foreign_bite(bite);
    impl->binding_gate(*this);
    impl->has_executed_ = true;
    check_bite(bite, nullptr);   // diagnostics once; proofs re-stamp on surface moves
    backend()->prepare_for_execution();
    if (bite.unit_ == 0) {
        bite.unit_ = ++impl->unit_count_;
        std::vector<std::string> roots;
        implementation::literal_unit_paths(bite.declarations_, roots);
        bite.names_files_ = !roots.empty();
    }
    // the program's pools take the bite's declarations where a run of its text puts them: a text that names files is a gather's
    // root, and a unit the pools hold is checked against from here on as this run declares it
    const std::string path = implementation::unit_file(bite.declarations_);
    const uint64_t key = implementation::mix_key(0xB17Eu, bite.unit_);
    const auto pooled = impl->pooled_unit_keys_.find(path);
    if ((bite.names_files_ || pooled != impl->pooled_unit_keys_.end()) && (pooled == impl->pooled_unit_keys_.end() || pooled->second != key)) {
        impl->pool_unit(bite.declarations_, path, key);
    }
    // the run is a loaded unit as a text's run is (run_unit): a later reload judges its code and stamps its proofs again
    if (!bite.loaded_unit_) {
        auto unit = std::make_shared<implementation::script_cache_entry>();
        unit->from_bite = true;
        unit->checked = true;   // a bite that runs checked clean: its own check raised no error a reload's could repeat
        unit->unit = bite.unit_;
        unit->source_path = path.empty() ? std::string("<script>") : path;
        if (bite.lowering_) { unit->lowering = std::move(*std::static_pointer_cast<detail::aggregate_lowering_state>(bite.lowering_)); }
        bite.lowering_ = std::shared_ptr<void>(unit, &unit->lowering);
        bite.loaded_unit_ = std::move(unit);
    }
    const auto unit = std::static_pointer_cast<implementation::script_cache_entry>(bite.loaded_unit_);
    if (unit->declarations != bite.declarations_) { unit->declarations = bite.declarations_; }
    if (!unit->loaded_noted) { impl->note_loaded_unit(unit, {}); }
    if (impl->static_locals_used_) { detail::place_static_locals(unit->declarations, *this, bite.unit_); }
    script_value result = impl->run_declaring(*this, *unit, bite.unit_, false, [&] { return execute_parsed(unit->declarations, bite.compiled_, nullptr, bite.unit_); });   // the unit's own: its run is the declaring one
    impl->claim_unit_declarations(*unit);
    return result;
}

script_value jaibite::execute() {
    auto owner = engine_.lock();
    if (!owner) {
        throw script_exception("jaibite: owning engine no longer exists");
    }
    return owner->execute(*this);
}

std::vector<uint8_t> jaibite::save_bytes() const {
    auto owner = engine_.lock();
    if (!owner) {
        throw script_exception("jaibite: owning engine no longer exists");
    }
    uint32_t flags = (check_state_ == check_state::clean) ? detail::jaibite_checked_clean_flags() : 0;
    detail::aggregate_source_view source(lowering_ ? std::static_pointer_cast<detail::aggregate_lowering_state>(lowering_).get() : nullptr);
    std::vector<declaration_ptr> carried = detail::engine_access::carried_declarations(*owner, declarations_);   // no instance the unit only made again
    if (reload_hook_) { carried.push_back(reload_hook_); }
    return detail::serialize_jaibite(carried, *detail::engine_access::get_symbolizer(*owner), owner->registration_fingerprint(), flags, {}, {}, &context_);
}

void jaibite::save(const std::string& path) const {
    auto owner = engine_.lock();
    if (!owner) { throw script_exception("jaibite: owning engine no longer exists"); }
    auto allowed = owner->require_permission(permissions::filesystem);
    if (!allowed) { throw runtime_error(owner->format_error(allowed)); }
    auto bytes = save_bytes();
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        throw runtime_error("jaibite: failed to open file for writing: " + path);
    }
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file.good()) {
        throw runtime_error("jaibite: failed to write file: " + path);
    }
}

jai::jaibite engine::jaibite_load(const std::string& path) {
    auto allowed = require_permission(permissions::filesystem);
    if (!allowed) { throw runtime_error(format_error(allowed)); }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        throw runtime_error("jaibite: failed to open file: " + path);
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return jaibite_load_bytes(bytes.data(), bytes.size(), path);
}

jai::jaibite engine::jaibite_load_bytes(const uint8_t* data, size_t size, const std::string& own_path) {
    impl->binding_gate(*this);
    uint64_t saved_fingerprint = 0;
    uint32_t flags = 0;
    detail::jaibite_context context;
    auto declarations = detail::deserialize_jaibite(data, size, this, saved_fingerprint, &flags, nullptr, own_path, &context);
    // jaibite carries structure, not the parser-pass flags — re-derive them (see
    // try_load_jaibite_entry's twin)
    if (detail::run_ast_marking_passes(declarations, get_symbolizer(), this)) { note_execute_elapsed_use(); }
    if (const std::string answers = impl->namespace_answers(context.namespace_queries); answers != context.namespace_answers) {
        impl->refuse_namespace_answers(context, answers);
    }
    impl->refuse_less_answers(context, declarations);
    auto hook = impl->take_reload_hook(declarations);
    jai::jaibite bite(weak_from_this(), std::move(declarations));
    bite.reload_hook_ = std::move(hook);
    bite.registration_mismatch_ = (saved_fingerprint != registration_fingerprint());
    // The checked-clean stamp stands in for the check under the saving engine's registration surface while the names it resolved
    // resolve alike (check_bite); otherwise the bite is checked here (relocated AST, this engine's surface).
    bite.stamp_loaded_ = detail::jaibite_stamped_clean(flags) && !bite.registration_mismatch_;
    bite.context_recorded_ = detail::jaibite_stamped_clean(flags);
    bite.context_ = std::move(context);
    // a bite whose import or include lines name files is judged over the program those files make, as execute(text) judges its text
    implementation::load_scope loading(*impl);
    implementation::bite_closure closure = impl->gather_bite_closure(*this, bite.declarations_);
    try {
        check_bite(bite, nullptr);
    } catch (const static_check_error& e) {
        impl->settle_bite_closure(closure);
        if (closure.listing.empty()) { throw; }
        throw static_check_error(std::string(e.what()) + closure.listing);
    } catch (...) {
        impl->settle_bite_closure(closure);
        throw;
    }
    impl->settle_bite_closure(closure);
    if (!closure.listing.empty()) { throw static_check_error("static check failed:\n" + closure.listing); }
    return bite;
}

void engine::record_field_migration(std::string_view class_name, uint64_t field_id, field_migration_outcome outcome,
                                    const script_value* before, const script_value* after) {
    if (!hot_reload_reporting_) { return; }
    auto type_name = [this](const script_value* stored) -> std::string {
        if (!stored) { return "<absent>"; }
        const auto& value = stored->deref();
        if (value.is_null()) { return "null"; }
        if (auto type = value.get_type_info(); type && type->base_type != script_value_type::jai_any_type && type->type_name != "auto") {
            return type->spelling();
        }
        return detail::slot_source_type_name(value, this);
    };
    const std::string old_type = type_name(before);
    const std::string new_type = type_name(after);
    if (outcome == field_migration_outcome::converted && old_type == new_type) { outcome = field_migration_outcome::preserved; }
    const std::string_view field_name = get_symbolizer()->get_string(field_id);
    for (auto& report : hot_reload_reports_) {
        if (report.class_name == class_name && report.field_name == field_name &&
            report.old_type == old_type && report.new_type == new_type && report.outcome == outcome) {
            ++report.count;
            return;
        }
    }
    hot_reload_reports_.push_back(field_migration_report{std::string(class_name), std::string(field_name), old_type, new_type, outcome, 1});
}

void engine::type_proofs(bool on) {
    impl->type_proofs_set_ = on;
    impl->apply_vm_reference();   // the next checked_report/check_bite re-runs with stamp or clear
}

bool engine::type_proofs() const {
    return impl->type_proofs_;
}

void engine::aggregate_lowering(bool on) {
    if (impl->aggregate_lowering_ == (on ? 1 : 0)) { return; }
    if (impl->has_executed_) {
        throw runtime_error("aggregate_lowering after execute() is unsupported: defined functions capture the body they were declared with");
    }
    impl->aggregate_lowering_ = on ? 1 : 0;
}

bool engine::aggregate_lowering() const {
    return impl->lowering_on();
}

uint64_t engine::aggregate_lowered_locals() const {
    return impl->aggregate_lowered_locals_;
}

uint64_t engine::aggregate_lowered_sites() const {
    return impl->aggregate_lowered_sites_;
}

void engine::normalize(bool on) {
    impl->normalize_ = on;
}

bool engine::normalize() const {
    return impl->normalize_;
}

std::string engine::vm_layout() const {
    return vm_layout_line(get_execution_backend());
}

std::string engine::leaf_exits() const {
    return vm_leaf_exit_line(get_execution_backend());
}

void engine::vm_reference_mode(bool on) {
    if (impl->vm_reference_ == on) { return; }
    if (impl->has_executed_) {
        throw runtime_error("vm_reference_mode after execute() is unsupported: defined functions and classes capture the executing backend");
    }
    impl->vm_reference_ = on;
    impl->apply_vm_reference();
    register_vm_ = !on;   // the reference mode is the general form; a test may still ask for its registers after this
    impl->backend.reset();   // built lazily by engine::backend() in the mode
}

void engine::register_vm(bool on) {
    if (register_vm_ == on) { return; }
    if (impl->has_executed_) {
        throw runtime_error("register_vm after execute() is unsupported: defined functions and classes capture the executing backend");
    }
    register_vm_ = on;
    impl->backend.reset();   // built lazily by engine::backend(), and by a library registered before this
}

void engine::register_loops(uint8_t tier) {
    if (loop_tier_ == tier) { return; }
    if (impl->has_executed_) {
        throw runtime_error("register_loops after execute() is unsupported: the executing backend keeps the setting it was built with");
    }
    loop_tier_ = tier;
    impl->backend.reset();
}

bool engine::vm_reference_mode() const {
    return impl->vm_reference_;
}

void engine::cells_miss_every(uint32_t n) {
#ifdef JAISCRIPT_MISS_INJECTION
    impl->cells_miss_every_ = n;   // the next run follows it
#else
    if (n != 0) { throw std::logic_error("engine::cells_miss_every: this build carries no miss injection (define JAISCRIPT_MISS_INJECTION)"); }
    impl->cells_miss_every_ = 0;
#endif
}

uint32_t engine::cells_miss_every() const {
    return impl->cells_miss_every_;
}

bool engine::miss_injection_available() {
#ifdef JAISCRIPT_MISS_INJECTION
    return true;
#else
    return false;
#endif
}

cell_counters engine::cells_counters() const {
    cell_counters result = impl && impl->backend ? impl->backend->cells_counters() : cell_counters{};
    if (impl && impl->parallel_) {
        const cell_counters& w = impl->parallel_->worker_cells;
        result.function_plans += w.function_plans;
        result.planned_entries += w.planned_entries;
        result.plain_exits += w.plain_exits;
        result.kind_exits += w.kind_exits;
        result.general_named_calls += w.general_named_calls;
        result.observed_leaves += w.observed_leaves;
        result.leaf_exits += w.leaf_exits;
        result.leaves_given_back += w.leaves_given_back;
    }
    return result;
}

void engine::disassembly_sink(disassembly_sink_fn sink) {
    impl->disassembly_sink_ = std::move(sink);
}

const engine::disassembly_sink_fn& engine::disassembly_sink() const {
    return impl->disassembly_sink_;
}

bool engine::vm_coverage_available() {
#ifdef JAISCRIPT_VM_COVERAGE
    return true;
#else
    return false;
#endif
}

void engine::vm_coverage_reset() {
#ifdef JAISCRIPT_VM_COVERAGE
    std::lock_guard<std::mutex> lock(impl->coverage_mutex_);
    for (const auto& t : impl->coverage_tables_) { t->reset(); }
#else
    throw std::logic_error("engine::vm_coverage_reset: this build carries no coverage counters (define JAISCRIPT_VM_COVERAGE)");
#endif
}

std::string engine::vm_coverage_report(size_t top) const {
#ifdef JAISCRIPT_VM_COVERAGE
    std::lock_guard<std::mutex> lock(impl->coverage_mutex_);
    return vm::coverage_report(impl->coverage_tables_, top);
#else
    (void)top;
    throw std::logic_error("engine::vm_coverage_report: this build carries no coverage counters (define JAISCRIPT_VM_COVERAGE)");
#endif
}

vm_coverage_totals engine::vm_coverage_summary() const {
#ifdef JAISCRIPT_VM_COVERAGE
    std::lock_guard<std::mutex> lock(impl->coverage_mutex_);
    vm_coverage_totals out;
    vm::coverage_summary(impl->coverage_tables_, out);
    return out;
#else
    throw std::logic_error("engine::vm_coverage_summary: this build carries no coverage counters (define JAISCRIPT_VM_COVERAGE)");
#endif
}

#ifdef JAISCRIPT_VM_COVERAGE
void engine::vm_coverage_adopt(std::shared_ptr<vm::coverage_tables> tables) {
    std::lock_guard<std::mutex> lock(impl->coverage_mutex_);
    for (const auto& t : impl->coverage_tables_) { if (t == tables) return; }
    impl->coverage_tables_.push_back(std::move(tables));
}

std::string engine::vm_coverage_rows() const {
    std::lock_guard<std::mutex> lock(impl->coverage_mutex_);
    return vm::coverage_lines_text(impl->coverage_tables_);
}
#endif

const proof_stats& engine::last_proof_stats() const {
    return impl->last_proof_stats_;
}

const check_report& engine::last_check_diagnostics() const {
    return impl->last_check_;
}

check_report engine::check(const std::string& scriptContent) {
    impl->binding_gate(*this);
    auto cached = impl->find_cached_script("<script>", scriptContent);
    if (!cached) {
        lexer lexer(scriptContent, &impl->string_symbolizer_);
        auto tokens = lexer.tokenize();
        parser parser(tokens, &impl->string_symbolizer_, this, impl->registeredTemplateTypes);
        parser.source_text(scriptContent);
        parser.less_provisional(true);
        auto parse_result = parser.parse();
        if (!parse_result) {
            implementation::refuse_unsettled(parser);
            throw parse_error(format_error(parse_result));
        }
        cached = impl->store_cached_script("<script>", scriptContent, std::move(parse_result.value()));
        impl->stamp_spliced(*cached, parser.spliced_files());
        impl->note_parse_context(*cached, parser);
    }
    // a check runs nothing: what it pools to judge the source and its imports leaves with it, so no later run meets its definitions
    struct pools_restored {
        implementation& impl;
        implementation::script_cache_entry& entry;
        implementation::program_pools before;
        ~pools_restored() {
            impl.restore_program_pools(std::move(before));
            entry.closure_epoch = UINT64_MAX;
        }
    } restored{*impl, *cached, impl->save_program_pools()};
    return impl->program_report(impl->checked_report(*this, cached, scriptContent));
}

bool engine::host_function_signatures(const std::string& name, std::vector<host_overload_signature>& out) const {
    auto it = impl->overloadedFunctions.find(name);
    if (it != impl->overloadedFunctions.end()) {
        out.reserve(out.size() + it->second.overloads.size());
        for (const auto& o : it->second.overloads) {
            out.push_back({o.argCount, o.paramTypes});
        }
        return true;
    }
    auto arityIt = impl->functionArities.find(name);
    if (arityIt != impl->functionArities.end()) {
        out.push_back({arityIt->second, {}});
        return true;
    }
    return false;
}

uint64_t engine::registration_fingerprint() const {
    implementation::fingerprint_memo& memo = impl->fingerprint_memo_;
    const implementation::fingerprint_memo key{impl->check_surface_epoch_, impl->overloadedFunctions.size(), impl->functionArities.size(),
                                               impl->class_registry_.cpp_classes_.size(), impl->registeredTemplateTypes.size(), 0};
    if (memo.same_surface(key)) {
        assert(memo.value == impl->registration_fingerprint_now() && "a registration moved the fingerprint without moving the check surface epoch");
        return memo.value;
    }
    const uint64_t result = impl->registration_fingerprint_now();
    if (!parallel_region_active()) {
        memo = key;
        memo.value = result;
    }
    return result;
}

uint64_t engine::implementation::registration_fingerprint_now() const {
    std::vector<std::string_view> names;
    names.reserve(overloadedFunctions.size() + class_registry_.cpp_classes_.size() +
                  registeredTemplateTypes.size());
    for (const auto& [name, _] : overloadedFunctions) names.push_back(name);
    for (const auto& [name, _] : class_registry_.cpp_classes_) names.push_back(name);
    for (const auto& name : registeredTemplateTypes) names.push_back(name);
    std::sort(names.begin(), names.end());
    uint64_t hash = 1469598103934665603ull;
    for (auto name : names) {
        for (unsigned char c : name) { hash ^= c; hash *= 1099511628211ull; }
        hash ^= 0xFFu; hash *= 1099511628211ull;  // name separator
    }
    // Plain-global function registrations (zero-arg add_function, add_variadic_function,
    // single untyped bindings) never enter overloadedFunctions, so they are included
    // here — otherwise a .jaibite saved against them loads with registration_mismatch()==false and
    // dies at execute. Folded in AFTER
    // the sorted overload surface with an arity-class marker, so engines registering
    // none of these hash exactly as before; engines that do get a CHANGED fingerprint
    // (old .jaibites then report the advisory mismatch — correct, loads never hard-fail).
    std::vector<std::pair<std::string_view, char>> plain;
    plain.reserve(functionArities.size());
    for (const auto& [name, arity] : functionArities) {
        plain.emplace_back(name, arity == SIZE_MAX ? 'v' : (arity == 0 ? 'z' : 'n'));
    }
    std::sort(plain.begin(), plain.end());
    for (const auto& [name, kind] : plain) {
        for (unsigned char c : name) { hash ^= c; hash *= 1099511628211ull; }
        hash ^= 0xFEu; hash *= 1099511628211ull;  // plain-function separator
        hash ^= static_cast<unsigned char>(kind); hash *= 1099511628211ull;
    }
    // The classes bound final, whose derivations a bite checked clean before they were marked never met: folded in after the rest
    // under their own separator, so engines that mark none hash as before
    for (const auto& [name, def] : class_registry_.cpp_classes_) {
        if (!def || !def->is_final()) { continue; }
        for (unsigned char c : name) { hash ^= c; hash *= 1099511628211ull; }
        hash ^= 0xFDu; hash *= 1099511628211ull;   // final-class separator
    }
    return hash;
}

held_value engine::execute_file(const std::string& scriptPath) {
    return execute_file(scriptPath, instance_variables{});
}

held_value engine::execute_file(const std::string& scriptPath, const instance_variables& instanceVars) {
    return hold(execute_file_unheld(scriptPath, instanceVars));
}

script_value engine::execute_file_unheld(const std::string& scriptPath, const instance_variables& instanceVars) {
    auto allowed = require_permission(permissions::filesystem);
    if (!allowed) { throw runtime_error(format_error(allowed)); }
    detail::load_phase_scope reporting(impl->collector(), detail::load_collector::k_no_file, load_phase::other);
    // File fast lane (parse-avoidance ladder): canonical-path key + one-stat gate. A
    // stamp-valid re-execute touches zero file bytes. Any stamp change, epoch bump or a
    // failed verify falls through to the read below. The unit is attributed to the
    // canonical path, the spelling import uses and source breakpoints normalize to.
    uint64_t mtime = 0, size = 0;
    bool statOk = impl->stat_mtime_size(scriptPath, mtime, size);
    std::string canon;   // by value: a script can re-enter execute_file and rehash the maps
    if (statOk) {
        std::string& canonSlot = impl->canonical_path_cache[scriptPath];
        if (canonSlot.empty()) {
            std::error_code canonEc;
            auto resolved = std::filesystem::weakly_canonical(scriptPath, canonEc);
            canonSlot = canonEc ? scriptPath : resolved.string();
        }
        canon = canonSlot;
    }
    const std::string& attributed = canon.empty() ? scriptPath : canon;
    impl->note_root_source(attributed);
    implementation::running_root_scope running_root(impl->running_roots_, attributed);
    detail::loaded_source loaded;
    bool reloaded = false;
    if (statOk) {
        auto it = impl->file_script_cache.find(canon);
        if (it != impl->file_script_cache.end()) {
            auto& node = it->second;
            bool stampValid = node.entry && node.entry->epoch == impl->script_cache_epoch &&
                              node.attributed_path == attributed &&
                              node.size == size && mtime == node.mtime &&
                              !impl->parse_moved(*node.entry);   // the spliced includes' stamps, as find_cached_script checks them: a changed dependency is a miss on every tier
            if (stampValid && !node.verified) {
                // One-shot equal-stamp verify: an edit in the same filesystem tick as
                // the original read is invisible to the stat, so compare bytes once.
                loaded = impl->load_source(scriptPath, detail::source_mode::text);
                reloaded = true;
                if (loaded.status == detail::loaded_source::state::loaded && loaded.stamp.stamped && loaded.stamp.mtime == node.mtime &&
                    loaded.stamp.size == node.size && loaded.text == node.source) {
                    node.verified = true;
                } else {
                    stampValid = false;
                }
            }
            if (stampValid) {
                return impl->execute_cache_hit(*this, node.entry, instanceVars, node.source);
            }
            impl->file_script_cache.erase(it);
        }
    }

    // the text and its stamp come from the loader together; a file that never read whole runs nothing and is not remembered
    if (!reloaded) { loaded = impl->load_source(scriptPath, detail::source_mode::text); }
    if (loaded.status == detail::loaded_source::state::missing) {
        throw runtime_error("Failed to open script file: " + scriptPath);
    }
    if (loaded.status == detail::loaded_source::state::unsettled) {
        throw detail::source_unsettled(scriptPath);
    }
    std::string& content = loaded.text;
    mtime = loaded.stamp.mtime;
    size = loaded.stamp.size;
    script_value result = impl->run_as_module(attributed, &loaded.stamp, [&] { return execute_source(content, instanceVars, attributed, false, {}, &loaded.stamp); });

    // Stamp AFTER a successful execute, with the stamp the text was loaded with
    if (loaded.stamp.stamped && !canon.empty()) {
        if (auto entry = impl->find_cached_script(attributed, content)) {
            if (impl->file_script_cache.size() >= implementation::script_cache_max &&
                impl->file_script_cache.find(canon) == impl->file_script_cache.end()) {
                auto victim = impl->file_script_cache.begin();
                for (auto it = impl->file_script_cache.begin(); it != impl->file_script_cache.end(); ++it) {
                    if (it->second.entry->last_used < victim->second.entry->last_used) {
                        victim = it;
                    }
                }
                impl->file_script_cache.erase(victim);
            }
            implementation::file_cache_node node;
            node.mtime = mtime;
            node.size = size;
            node.verified = false;
            node.attributed_path = attributed;
            node.source = std::move(content);
            node.entry = std::move(entry);
            impl->file_script_cache[canon] = std::move(node);
        }
    }
    return result;
}

void engine::jaibite_cache(bool enabled) {
    impl->jaibite_cache_enabled = enabled;
}

bool engine::jaibite_cache() const {
    return impl->jaibite_cache_enabled;
}

void engine::load_report(bool enabled) {
    if (impl->load_collector_ && impl->load_collector_->active()) { impl->retired_load_collectors_.push_back(std::move(impl->load_collector_)); }
    impl->load_collector_ = enabled ? std::make_unique<detail::load_collector>() : nullptr;
}

bool engine::load_report() const {
    return impl->load_collector_ != nullptr;
}

void engine::load_report_setup_time(double seconds) {
    if (impl->load_collector_) { impl->load_collector_->setup_nanoseconds = static_cast<uint64_t>(seconds * 1e9); }
}

load_report_summary engine::load_report_snapshot() const {
    if (!impl->load_collector_) { return {}; }
    load_report_summary result = impl->load_report_snapshot();
    result.vm = get_backend_type() == backend_type::vm;
    return result;
}

detail::load_collector* engine::load_report_collector() const noexcept {
    return impl->collector();
}

size_t engine::jaibite_cache_write_failures() const {
    return impl->jaibite_cache_write_failures_;
}

void engine::jaibite_cache_directory(const std::string& directory, const std::string& sourceRoot) {
    // both resolve against the working directory once, here, so a cache path depends only on the source path afterwards
    const auto settled = [](const std::string& path) {
        if (path.empty()) { return std::filesystem::path(); }
        std::error_code ec;
        std::filesystem::path result = std::filesystem::absolute(path, ec);
        result = (ec ? std::filesystem::path(path) : result).lexically_normal();
        if (!result.has_filename() && result.has_relative_path()) { result = result.parent_path(); }
        return result;
    };
    impl->jaibite_cache_directory_ = settled(directory);
    impl->jaibite_cache_source_root_ = directory.empty() ? std::filesystem::path() : settled(sourceRoot);
}

std::string engine::jaibite_cache_directory() const {
    return impl->jaibite_cache_directory_.string();
}

std::string engine::jaibite_cache_path(const std::string& sourcePath) const {
    return impl->jaibite_cache_file(sourcePath).string();
}

// C++'s rule: a global operator takes an operand of a class or bound type, so builtin operands keep their builtin operators
static bool host_operator_operand_is_custom(const param_type_info& a_param) {
    switch (a_param.base_type) {
        case script_value_type::jai_object_type: case script_value_type::jai_cpp_bound_type:
        case script_value_type::jai_shared_ptr_type: case script_value_type::jai_weak_ptr_type: return true;
        default: return false;
    }
}

// a '#' name is a desugaring's builtin, the engine's own (detail::k_splice_formatter, the template library's): no host binds one
static void refuse_host_hash_name(std::string_view a_name, bool a_library) {
    if (!a_library && a_name.find('#') != std::string_view::npos) [[unlikely]] {
        throw runtime_error("cannot register '" + std::string(a_name) + "': a name containing '#' is the engine's own");
    }
}

[[noreturn]] JAI_NOINLINE static void refuse_global_operator_over_builtin_operands(std::string_view a_name, const std::vector<param_type_info>& a_params) {
    std::string operands = a_params.empty() ? "untyped operands" : "(";
    for (size_t i = 0; i < a_params.size(); ++i) {
        const script_value_type type = a_params[i].base_type;
        operands += i ? ", " : "";
        operands += type == script_value_type::jai_null_type || type == script_value_type::jai_any_type ? std::string_view("var") : base_type_spelling(type);
    }
    if (!a_params.empty()) { operands += ")"; }
    throw runtime_error("cannot register operator '" + std::string(a_name) + "' over " + operands +
                        ": a host operator takes an operand of a class or bound type; operators on builtin operands are never replaced");
}

// The binary operator a compound's name stands for ("+=": "+"), empty for any other name
static std::string_view compound_base_name(std::string_view a_name) {
    const std::string_view base = a_name.ends_with('=') && detail::op_slot_for_name(a_name) == detail::op_slot::none ? a_name.substr(0, a_name.size() - 1) : std::string_view{};
    return detail::op_slot_for_name(base) == detail::op_slot::none ? std::string_view{} : base;
}
// A script asks only a class for these: a global function of the name would never run
static bool class_only_operator(std::string_view a_name) {
    return a_name == "++" || a_name == "--" || a_name == "~" || a_name == "=" || a_name == "()" || !compound_base_name(a_name).empty();
}
[[noreturn]] JAI_NOINLINE static void refuse_class_only_operator(const std::string& a_name) {
    const std::string base(compound_base_name(a_name));
    throw runtime_error("cannot register operator '" + a_name + "' as a global function: " +
                        (base.empty() ? "bind it on the class" : "register '" + base + "', which answers 'a " + a_name + " b' too, or bind '" + a_name + "' on the class"));
}

void engine::add_global(const std::string& name, script_value value, bool is_serializable) {
    refuse_host_hash_name(name, impl->library_names_open_);
    if (class_only_operator(name)) [[unlikely]] { refuse_class_only_operator(name); }
    if (!owns_value(value)) { value = import_value(value); }
    if (is_const_global(name)) { throw runtime_error("Cannot assign to '" + name + "': it is read-only"); }
    if (value.is_function() && detail::op_slot_for_name(name) != detail::op_slot::none) { refuse_global_operator_over_builtin_operands(name, {}); }
    ++impl->check_surface_epoch_;   // the static checker can see globals
    // Intern the name and get a stable string_view for tracking
    uint64_t id = impl->string_symbolizer_.intern(name);
    // a script's program variable the host defines anew with a value of another kind is a retype (detail/redeclaration.hpp)
    const type_info* after = value.deref().type_info_raw();
    const script_value* cell = impl->host_global_names_.count(name) ? nullptr : impl->global_environment_->get_own_value_ptr(id);
    if (const script_value* held = impl->global_environment_->get_own_value_ptr(id); held && (held->is_function() || held->deref().type_info_raw() != after)) { impl->host_declares(id); }
    const type_info* retyped = detail::retyped_from(cell, after);
    if (retyped) {
        if (auto refused = refuse_retype(id, name_binding::origin_program, name, retyped, after); !refused) { throw runtime_error(std::string(impl->string_symbolizer_.get_string(refused.symbol_id()))); }
    }
    if (value.is_function()) {
        impl->host_function_names_.insert(name);
        settle_function_mark(name, settled_mark(parallel_mark::unmarked));
    }
    impl->host_global_names_.insert(name);
    const bool is_function = value.is_function();
    impl->global_environment_->define(id, std::move(value));
    mark_function_cell(impl->global_environment_->get_value_ptr(id), is_function);
    ++impl->definition_epoch_;
    if (retyped) { note_retyped(id, name_binding::origin_program, retyped, after); }
    impl->refresh_operator_entry(name);

    // Track if this global should NOT be serialized (using string_view from symbolizer)
    std::string_view name_view = impl->string_symbolizer_.get_string(id);
    if (!is_serializable) {
        impl->nonSerializableGlobals.insert(name_view);
    } else {
        // In case it was previously marked as non-serializable
        impl->nonSerializableGlobals.erase(name_view);
    }
    publish_namespace_entry(name);
}

// Script reaches the entry as ns::member (and the namespace's own code by its bare name), read-only as every host entry; the
// qualified global stays what the host API (get_variable, has_function, a later overload) reads
void engine::publish_namespace_entry(const std::string& name) {
    const size_t cut = name.rfind("::");
    if (cut == std::string::npos || cut == 0 || cut + 2 >= name.size()) { return; }
    auto value = impl->global_environment_->get(name);
    if (!value) { return; }
    set_namespace_entry(symbolize(std::string_view(name).substr(0, cut)), symbolize(std::string_view(name).substr(cut + 2)), std::move(value.value()));
    ++impl->check_surface_epoch_;
}

// The namespace's entry takes the value in place, and the code of the namespace and of the ones it encloses reads it by bare name
void engine::set_namespace_entry(uint64_t space_id, uint64_t member_id, script_value value) {
    auto& space = impl->script_namespaces_[space_id];
    if (!space) { space = std::make_shared<script_namespace_data>(); }
    space->variables.map_[member_id] = std::move(value);
    detail::refill_namespace_views(*this, space_id);
}

// A variadic callable takes its arguments by value: an element reference an argument site minted (`f(a[i])`) reaches it
// as the element's value, as a typed parameter's conversion already reads it
static checked_result<void> variadic_values(const std::vector<script_value>& args, std::vector<script_value>& values) {
    values.reserve(args.size());
    for (const script_value& arg : args) {
        if (!arg.is_reference()) { values.push_back(arg); continue; }
        auto value = detail::ref_checked_deref(arg);
        if (!value) { return value.error_value(); }
        values.push_back(std::move(value.value()));
    }
    return {};
}

static bool holds_reference(const std::vector<script_value>& args) {
    return std::any_of(args.begin(), args.end(), [](const script_value& arg) { return arg.is_reference(); });
}

checked_result<script_value> detail::call_variadic_by_value(const std::vector<script_value>& args,
                                                            checked_result<script_value> (*invoke)(const void*, const script_value*, size_t), const void* self) {
    if (!holds_reference(args)) [[likely]] { return invoke(self, args.data(), args.size()); }
    std::vector<script_value> values;
    if (auto read = variadic_values(args, values); !read) { return read.error_value(); }
    return invoke(self, values.data(), values.size());
}

static script_function variadic_by_value(script_function func) {
    return [inner = std::move(func)](const std::vector<script_value>& args) -> checked_result<script_value> {
        if (!holds_reference(args)) [[likely]] { return inner(args); }
        std::vector<script_value> values;
        if (auto read = variadic_values(args, values); !read) { return read.error_value(); }
        return inner(values);
    };
}

// Registered with SIZE_MAX, the arity that accepts any count
void engine::register_variadic(const std::string& name, script_function func, const host_registration& says) {
    register_overload_impl(name, SIZE_MAX, variadic_by_value(std::move(func)), {}, /*createSetOnFirst=*/false, says);
}

void engine::add_variadic_function(const std::string& name, script_function func) {
    register_variadic(name, std::move(func), {});
}

// The engine-first callable reads its arguments by value itself; a guard around it takes them by value first, as the vector
// form's does, and leaves the name no direct entry
void engine::add_engine_variadic_function(const std::string& name, script_function func, const host_registration& says) {
    const host_direct_entry& direct = says.direct;
    if (!direct.locate(func)) { func = variadic_by_value(std::move(func)); }
    register_overload_impl(name, SIZE_MAX, std::move(func), {}, /*createSetOnFirst=*/false, {says.result, says.mark, {}});
    const script_value* bound = impl->global_environment_->get_value_ptr(impl->string_symbolizer_.intern(name));
    if (!bound || bound->raw_storage_index() != script_value::TYPEID_FUNCTION) { return; }
    if (const void* target = direct.locate(bound->unchecked_as_function())) { add_host_direct(*bound, host_direct_any_arity, direct.invoke, target); }
}

parallel_mark engine::settled_mark(parallel_mark mark) const {
    return mark != parallel_mark::unmarked || (strict_parallel_ && !impl->library_names_open_) ? mark : parallel_mark::parallel;
}

void engine::settle_function_mark(const std::string& name, parallel_mark mark) {
    const auto cls = impl->classes.find(name);   // a host class's constructors register under its name
    const bool constructs = cls != impl->classes.end() && cls->second && !cls->second->is_script_class();
    if (mark == host_function_mark(name) && (!constructs || mark == cls->second->construction_mark())) { return; }
    if (mark == parallel_mark::parallel) { impl->refused_functions_.erase(name); } else { impl->refused_functions_[name] = mark; }
    if (constructs) { cls->second->construction_mark(mark); }
    forget_parallel_admissions();
}

void engine::forget_parallel_admissions() {
    if (!impl->parallel_) { return; }
    impl->parallel_->statements.clear();
    bump_class_definition_epoch();
}

void engine::refuse_in_strict_region(std::string_view callback) const {
    if (strict_parallel_ && parallel_region_active_) [[unlikely]] {
        throw runtime_error(std::string(callback) + " cannot run in a parallel body of a strict_parallel engine");
    }
}

void engine::constant_argument(const std::string& callable, size_t index, std::string refusal) {
    for (auto& existing : impl->constant_arguments_) {
        if (existing.callable == callable && existing.rule.index == index) {
            existing.rule.refusal = std::move(refusal);
            return;
        }
    }
    impl->constant_arguments_.push_back({callable, {}});
    auto& entry = impl->constant_arguments_.back();
    entry.rule.index = index;
    entry.rule.refusal = std::move(refusal);
    const size_t dot = callable.rfind('.');
    impl->constant_rule_index_[dot == std::string::npos ? callable : callable.substr(dot)].push_back(&entry.rule);
}

bool engine::constant_argument_admits(const std::string& callable, size_t index, std::string_view text) const {
    for (const auto& entry : impl->constant_arguments_) {
        if (entry.callable == callable && entry.rule.index == index) { return entry.rule.texts.count(std::string(text)) != 0; }
    }
    return false;
}

std::vector<std::pair<size_t, const std::string*>> engine::constant_argument_indexes(const std::string& callable) const {
    std::vector<std::pair<size_t, const std::string*>> result;
    for (const auto& entry : impl->constant_arguments_) {
        if (entry.callable == callable) { result.emplace_back(entry.rule.index, &entry.rule.refusal); }
    }
    return result;
}

bool engine::has_constant_arguments() const { return !impl->constant_arguments_.empty(); }

const std::unordered_map<std::string, std::vector<std::string>>& engine::constant_texts_by_name() const { return impl->program_constants_; }

bool engine::host_function_result(const std::string& name, script_value_type& out, const type_info** object, size_t arity) const {
    auto it = impl->host_results_.find(name);
    if (it == impl->host_results_.end()) { return false; }
    const implementation::host_result& found = it->second;
    if (object && found.object && (arity == SIZE_MAX ? found.kind == script_value_type::jai_object_type : arity == found.object_arity)) {
        out = script_value_type::jai_object_type;
        *object = found.object.get();
        return true;
    }
    if (found.kind == script_value_type::jai_null_type) { return false; }
    out = found.kind;
    return true;
}

void engine::register_host_object_result(const std::string& name, size_t arity, type_info_ptr ti) {
    if (ti) {
        impl->host_results_[name] = {script_value_type::jai_object_type, ti, arity};
        ++impl->check_surface_epoch_;
    }
}

void engine::note_rollback_hook(std::string_view name, uint64_t name_id) noexcept {
    if (name == "on_rollback_destroy") { impl->rb_destroy_id_ = name_id; has_rollback_hooks_ = true; }
    else if (name == "on_rollback_create") { impl->rb_create_id_ = name_id; has_rollback_hooks_ = true; }
    else if (name == "on_rollback_update") { impl->rb_update_id_ = name_id; has_rollback_hooks_ = true; }
}

void engine::rollback_hook_ids(uint64_t& destroy_id, uint64_t& create_id, uint64_t& update_id) const noexcept {
    destroy_id = impl->rb_destroy_id_;
    create_id = impl->rb_create_id_;
    update_id = impl->rb_update_id_;
}

bool engine::is_rollback_hook_id(uint64_t id) const noexcept {
    if (id == UINT64_MAX) { return false; }
    if (has_rollback_hooks_) {
        if (id == impl->rb_destroy_id_ || id == impl->rb_create_id_ || id == impl->rb_update_id_) { return true; }
    }
    if (auto found = impl->string_symbolizer_.find("on_rollback_destroy"); found && *found == id) { return true; }
    if (auto found = impl->string_symbolizer_.find("on_rollback_create"); found && *found == id) { return true; }
    if (auto found = impl->string_symbolizer_.find("on_rollback_update"); found && *found == id) { return true; }
    return false;
}

void engine::set_class_clone_function(class_definition* cls, std::function<std::shared_ptr<void>(const void*, engine*)> fn) {
    if (!cls) { return; }
    cls->clone_function_registered_ = static_cast<bool>(fn);
    if (fn) {
        impl->class_clone_functions_[cls] = std::move(fn);
    } else {
        impl->class_clone_functions_.erase(cls);
    }
}

bool engine::has_class_clone_function(const class_definition* cls) const noexcept {
    if (!cls || impl->class_clone_functions_.empty()) [[likely]] { return false; }
    return impl->class_clone_functions_.find(cls) != impl->class_clone_functions_.end();
}

std::shared_ptr<void> engine::invoke_class_clone_function(const class_definition* cls, const void* original, engine* target_eng) const {
    if (!cls || impl->class_clone_functions_.empty()) { return nullptr; }
    auto it = impl->class_clone_functions_.find(cls);
    return it != impl->class_clone_functions_.end() && it->second ? it->second(original, target_eng) : nullptr;
}

void engine::erase_class_clone_function(const class_definition* cls) noexcept {
    if (!cls || !impl || impl->class_clone_functions_.empty()) [[likely]] { return; }
    impl->class_clone_functions_.erase(cls);
}

void engine::serial_function(const std::string& name) {
    if (auto set = impl->overloadedFunctions.find(name); set != impl->overloadedFunctions.end()) {
        for (auto& overload : set->second.overloads) { overload.mark = parallel_mark::serial; }
    }
    settle_function_mark(name, parallel_mark::serial);
}

void engine::nodiscard_function(const std::string& callable) { impl->nodiscard_callables_.insert(callable); }

bool engine::is_nodiscard_function(const std::string& callable) const { return impl->nodiscard_callables_.count(callable) != 0; }

void engine::type_result_function(const std::string& callable, uint8_t shape) { impl->type_result_callables_[callable] = shape; }

uint8_t engine::type_argument_result(const std::string& callable) const {
    auto found = impl->type_result_callables_.find(callable);
    return found != impl->type_result_callables_.end() ? found->second : 0;
}

std::shared_ptr<void> engine::instance_owner(const class_decl* a_declaration) const {
    const std::function<bool(const declaration&)> holds = [&](const declaration& d) {
        if (&d == a_declaration) { return true; }
        if (d.get_type() != node_type::namespace_decl) { return false; }
        for (const auto& member : static_cast<const namespace_decl&>(d).declarations) { if (member && holds(*member)) { return true; } }
        return false;
    };
    for (size_t i = impl->running_declarations_.size(); i-- > 0;) {
        for (const auto& d : *impl->running_declarations_[i].declarations) { if (d && holds(*d)) { return d; } }
    }
    return nullptr;
}

std::vector<const std::vector<declaration_ptr>*> engine::running_declarations_of(unit_stamp unit) const {
    std::vector<const std::vector<declaration_ptr>*> result;
    for (const auto& running : impl->running_declarations_) {
        if (running.unit.id == unit.id && running.unit.seq == unit.seq) { result.push_back(running.declarations); }
    }
    return result;
}

const std::vector<detail::generic_definition_ptr>* engine::find_generics(const std::string& qualified) const {
    const auto held = impl->generics_.find(qualified);
    return held != impl->generics_.end() && !held->second.empty() ? &held->second : nullptr;
}

bool engine::generic_instance(const std::string& name, std::string& generic, std::vector<type_info_ptr>& arguments) const {
    auto made = impl->generic_instances_.find(name);
    if (made == impl->generic_instances_.end() && name.find_first_of("<, \t\r\n") != std::string::npos) {   // a name that arrived as text: the instance of its key
        const std::string key = detail::type_name_key(name);
        made = std::find_if(impl->generic_instances_.begin(), impl->generic_instances_.end(), [&](const auto& held) { return detail::type_name_key(held.first) == key; });
    }
    if (made == impl->generic_instances_.end()) { return false; }
    generic = made->second.generic;
    arguments = made->second.arguments;
    return true;
}

std::vector<declaration_ptr> engine::carried_declarations(const std::vector<declaration_ptr>& declarations) const { return implementation::carried_declarations(declarations); }

bool engine::declares_generics() const { return !impl->generics_.empty(); }

bool engine::names_generic_method(const std::string& name) const { return impl->generic_method_names_.count(name) != 0; }

check_report engine::check_expanding(std::vector<declaration_ptr>& declarations, detail::check_options options, const std::vector<std::string>* extra_globals) {
    std::vector<implementation::closure_stamp> files;
    bool expanded = false;
    return impl->check_expanding(*this, declarations, [&]() -> const std::vector<declaration_ptr>& { return declarations; }, std::move(options), files, expanded, extra_globals);
}

void engine::register_generics(const std::vector<declaration_ptr>& declarations, const std::string& file) { impl->register_generics(declarations, file); }

void engine::forget_generics() { impl->forget_generics(); }

std::string engine::less_than_answers(const std::vector<declaration_ptr>& declarations, const std::vector<std::string>& queries) {
    return impl->less_answers_now(declarations, queries);
}

bool engine::type_argument_method(const std::string& name) const {
    for (const auto& [callable, shape] : impl->type_result_callables_) {
        const size_t dot = callable.rfind('.');
        if (dot != std::string::npos && callable.compare(dot + 1, std::string::npos, name) == 0) { return true; }
    }
    const auto id = impl->string_symbolizer_.find(name);
    if (!id) { return false; }
    for (const auto& [class_name, cls] : impl->classes) {
        if (!cls || !cls->is_cpp_class()) { continue; }
        const auto& table = cls->cpp_method_overload_table();
        const auto held = table.find(*id);
        if (held == table.end()) { continue; }
        for (const auto& [arity, entries] : held->second) {
            for (const auto& entry : entries) {
                for (const auto& parameter : entry.param_types) { if (parameter.cpp_type == std::type_index(typeid(script_type))) { return true; } }
            }
        }
    }
    return false;
}

void engine::serial_namespace(const std::string& space) { impl->serial_namespaces_.insert(space); }
void engine::library_class(const std::string& name) { impl->library_classes_.insert(name); }
bool engine::is_library_class(const std::string& name) const { return impl->library_classes_.count(name) != 0; }

parallel_mark engine::host_function_mark(const std::string& name) const {
    if (const auto refused = impl->refused_functions_.find(name); refused != impl->refused_functions_.end()) { return refused->second; }
    const size_t cut = name.rfind("::");
    return cut != std::string::npos && impl->serial_namespaces_.count(name.substr(0, cut)) != 0 ? parallel_mark::serial : parallel_mark::parallel;
}

bool engine::host_function_registered(const std::string& name) const { return impl->host_function_names_.count(name) != 0; }

std::vector<std::string> engine::host_function_names() const { return {impl->host_function_names_.begin(), impl->host_function_names_.end()}; }
bool engine::host_global_registered(const std::string& name) const { return impl->host_global_names_.count(name) != 0; }

uint64_t engine::host_function_writeback(const std::string& name) const {
    auto mask_of = [](const script_value& fn) -> uint64_t {
        if (!fn.is_function()) { return 0; }
        const auto* w = fn.as_function().target<host_writeback_function>();
        return w ? w->mask : 0;
    };
    uint64_t result = 0;
    if (auto it = impl->overloadedFunctions.find(name); it != impl->overloadedFunctions.end()) {
        for (const auto& o : it->second.overloads) { result |= mask_of(o.function); }
        return result;
    }
    if (auto global = impl->global_environment_->get(name); global) { result |= mask_of(global.value()); }
    return result;
}

uint64_t engine::host_written_arguments(const std::vector<host_written_overload>& overloads, const std::vector<script_value_type>& kinds) const {
    const auto by_class = [](script_value_type kind) {
        return kind == script_value_type::jai_object_type || kind == script_value_type::jai_shared_ptr_type || kind == script_value_type::jai_weak_ptr_type;
    };
    const bool settled = std::none_of(kinds.begin(), kinds.end(), [&](script_value_type kind) { return kind == script_value_type::jai_null_type || by_class(kind); });
    uint64_t result = 0;
    int least = std::numeric_limits<int>::max();
    for (const host_written_overload& o : overloads) {
        uint64_t writes = o.params->empty() ? o.mask : 0;
        int cost = o.params->empty() ? 1000 : 0;
        for (size_t i = 0; cost >= 0 && i < o.params->size() && i < 64; ++i) {
            const param_type_info& param = (*o.params)[i];
            if (param.written && param.base_type != script_value_type::jai_object_type) { writes |= uint64_t(1) << i; }
            if (i >= kinds.size() || kinds[i] == script_value_type::jai_null_type || (by_class(kinds[i]) && by_class(param.base_type))) { continue; }
            const int step = kind_match_cost(kinds[i], param, impl->conversions.get());
            cost = step < 0 ? step : cost + step;
        }
        if (overloads.size() > 1 && (cost < 0 || (settled && cost > least))) { continue; }   // a lone one is called whatever it is given
        if (settled && cost < least) {
            least = cost;
            result = 0;
        }
        result |= writes;
    }
    return result;
}

// One overloaded-function registration algorithm shared by every entry point. State:
//   hasExisting = a function is already bound to `name` in the global env
//   setExists   = an overload set already exists for `name` (so that global IS its dispatcher)
// The invariant that prevents the dispatcher-self-recursion crash: migrate the existing global into
// a fresh set ONLY when no set exists yet (!setExists) — never migrate a dispatcher into its own set
// (the empty-signature dedup would overwrite the real overload, and a call would dispatch to itself).
// createSetOnFirst is the only policy difference between entry points: add_overloaded_function and a
// class's constructors always build a set (even for a lone untyped overload); the others defer (a single
// untyped function stays a plain global until a second one of the same name arrives).
void engine::register_overload_impl(const std::string& name, size_t arity, script_function func,
                                    const std::vector<param_type_info>& paramTypes, bool createSetOnFirst, const host_registration& says) {
    const parallel_mark mark = settled_mark(says.mark);
    refuse_host_hash_name(name, impl->library_names_open_);
    if (class_only_operator(name)) [[unlikely]] { refuse_class_only_operator(name); }
    if (detail::op_slot_for_name(name) != detail::op_slot::none && std::none_of(paramTypes.begin(), paramTypes.end(), host_operator_operand_is_custom)) [[unlikely]] {
        refuse_global_operator_over_builtin_operands(name, paramTypes);
    }
    impl->host_function_names_.insert(name);
    ++impl->check_surface_epoch_;   // the static checker can see registered functions
    if (auto [it, fresh] = impl->host_results_.try_emplace(name, implementation::host_result{says.result}); !fresh && it->second.kind != says.result) {
        it->second.kind = script_value_type::jai_null_type;   // the overloads disagree; an object result keeps its own overload's arity
        if (it->second.object_arity == arity) { it->second.object = nullptr; }
    }
    auto existing_result = impl->global_environment_->get(name);
    bool hasExisting = existing_result && existing_result.value().is_function();
    const auto* writeback = func.target<host_writeback_function>();
    if (hasExisting && (detail::script_callable_of(existing_result.value(), this) || (impl->has_executed_ && writeback && (writeback->mask & ~host_function_writeback(name)) != 0))) { impl->host_declares(impl->string_symbolizer_.intern(name)); }
    if (writeback && (writeback->mask & 2) && detail::op_slot_for_name(name) != detail::op_slot::none) { detail::note_host_operand_writer(*this, name); }
    bool setExists = impl->overloadedFunctions.find(name) != impl->overloadedFunctions.end();

    if (hasExisting && !setExists) {
        // Migrate the existing plain global into a new set. getOrCreateOverloadSet wires the
        // conversion registry + class lookup on creation, so no explicit set_conversion_registry.
        auto arityIt = impl->functionArities.find(name);
        size_t existingArity = (arityIt != impl->functionArities.end()) ? arityIt->second : 0;
        const auto refused = impl->refused_functions_.find(name);
        impl->getOrCreateOverloadSet(name).add_overload_with_types(existingArity, std::move(existing_result.value()), {}, {},
                                                                   refused != impl->refused_functions_.end() ? refused->second : parallel_mark::parallel);
        if (arityIt != impl->functionArities.end()) {
            impl->functionArities.erase(arityIt);
        }
        setExists = true;
    }

    if (setExists || createSetOnFirst || !paramTypes.empty()) {
        // A set exists (or we want one now): add this overload and (re)install the dispatcher.
        auto& set = impl->getOrCreateOverloadSet(name);
        set.add_overload_with_types(arity, script_value::make_function(std::move(func), this), paramTypes, says.direct, mark);
        impl->updateOverloadedFunction(name, this);
        settle_function_mark(name, set.mark());
    } else {
        // First registration of a single untyped function: keep it a plain global. A set is built
        // only if/when a second function of this name is registered.
        const script_value plain = script_value::make_function(std::move(func), this);
        impl->global_environment_->define(name, plain);
        if (const void* target = says.direct.locate && arity == 0 ? says.direct.locate(plain.unchecked_as_function()) : nullptr) { add_host_direct(plain, 0, says.direct.invoke, target); }
        ++impl->definition_epoch_;
        impl->functionArities[name] = arity;
        settle_function_mark(name, mark);
    }
    impl->refresh_operator_entry(name);
    const uint64_t symbol = impl->string_symbolizer_.intern(name);
    script_value* cell = impl->global_environment_->get_value_ptr(symbol);
    mark_function_cell(cell, true);
    if (cell && cell->raw_storage_index() == script_value::TYPEID_FUNCTION) {
        implementation::host_result_row& row = impl->host_result_rows_[symbol];
        row.value = *cell;
        row.identity = &row.value.unchecked_as_function();
        row.result = impl->host_results_[name].kind;
    }
    publish_namespace_entry(name);
}

void engine::add_function_with_arity(const std::string& name, script_function func, size_t arity) {
    register_overload_impl(name, arity, std::move(func), {}, /*createSetOnFirst=*/false, {});
}

void engine::add_overloaded_function(const std::string& name, size_t argCount, script_function func) {
    register_overload_impl(name, argCount, std::move(func), {}, /*createSetOnFirst=*/true, {});
}

string_symbolizer* engine::get_symbolizer() {
    return &impl->string_symbolizer_;
}

uint64_t engine::symbolize(std::string_view str) const {
    return impl->string_symbolizer_.intern(str);
}

uint64_t engine::park_error_text(std::string_view text) const {
    return impl->string_symbolizer_.park(text);   // a parallel region's worker parks in the region's store
}

// A parallel region's parked texts: every thread of the region parks and reads them under the lock; a text's id names the region
// (its generation) and its place, so it reads its text for the whole region and k_parked_expired once a later region began
struct string_symbolizer::region_parking {
    std::mutex lock;
    std::deque<std::string> texts;
    uint64_t generation = 0;
    std::deque<std::string> names;   // every region's type names, where the table's views of them point
    std::vector<std::string_view> region_names;   // this region's, in id order from name_base
    std::unordered_map<std::string_view, string_symbolizer::id_type> region_ids;
    string_symbolizer::id_type name_base = 0;
};

string_symbolizer::~string_symbolizer() { delete region_parking_; }

void string_symbolizer::open_region_parking() noexcept {
    try {
        if (!region_parking_) { region_parking_ = new region_parking(); }
        std::lock_guard<std::mutex> held(region_parking_->lock);
        region_parking_->texts.clear();
        region_parking_->generation = (region_parking_->generation + 1) & 0x3FFFFFFFu;
        region_parking_->name_base = ids_.size();
    } catch (...) {
    }
}

void string_symbolizer::close_region_parking() noexcept {
    if (!region_parking_) { return; }
    std::lock_guard<std::mutex> held(region_parking_->lock);
    for (const std::string_view name : region_parking_->region_names) {
        index_.emplace(name, static_cast<id_type>(ids_.size()));
        ids_.push_back(name);
    }
    region_parking_->region_names.clear();
    region_parking_->region_ids.clear();
}

string_symbolizer::id_type string_symbolizer::intern_type_name_in_region(std::string_view name) const {
    if (auto it = index_.find(name); it != index_.end()) { return it->second; }
    if (!frozen_ || !region_parking_) { return intern(name); }
    std::lock_guard<std::mutex> held(region_parking_->lock);
    if (auto found = region_parking_->region_ids.find(name); found != region_parking_->region_ids.end()) { return found->second; }
    const std::string_view kept = region_parking_->names.emplace_back(name);
    const id_type id = region_parking_->name_base + region_parking_->region_names.size();
    region_parking_->region_names.push_back(kept);
    region_parking_->region_ids.emplace(kept, id);
    return id;
}

std::optional<string_symbolizer::id_type> string_symbolizer::region_name(std::string_view name) const noexcept {
    if (!region_parking_) { return std::nullopt; }
    std::lock_guard<std::mutex> held(region_parking_->lock);
    if (auto found = region_parking_->region_ids.find(name); found != region_parking_->region_ids.end()) { return found->second; }
    return std::nullopt;
}

std::pair<string_symbolizer::id_type, std::string_view> string_symbolizer::region_name_or_throw(std::string_view name) const {
    if (const auto id = region_name(name)) { return { *id, region_name_text(*id) }; }
    throw_frozen_miss(name);
}

std::string_view string_symbolizer::region_name_text(id_type id) const noexcept {
    if (!region_parking_ || !frozen_) { return {}; }
    std::lock_guard<std::mutex> held(region_parking_->lock);
    const id_type place = id - region_parking_->name_base;
    return id >= region_parking_->name_base && place < region_parking_->region_names.size() ? region_parking_->region_names[place] : std::string_view{};
}

string_symbolizer::id_type string_symbolizer::park_in_region(std::string_view text) const {
    if (!region_parking_) { return 0; }
    std::lock_guard<std::mutex> held(region_parking_->lock);
    if (region_parking_->texts.size() >= 0xFFFFFFFFu) { return 0; }
    region_parking_->texts.emplace_back(text);
    return k_parked_bit | k_region_parked_bit | (region_parking_->generation << 32) | static_cast<id_type>(region_parking_->texts.size() - 1);
}

std::string_view string_symbolizer::region_parked_text(id_type id) const noexcept {
    if (!region_parking_) { return k_parked_expired; }
    std::lock_guard<std::mutex> held(region_parking_->lock);
    const uint64_t place = id & 0xFFFFFFFFu;
    if (((id >> 32) & 0x3FFFFFFFu) != region_parking_->generation || place >= region_parking_->texts.size()) { return k_parked_expired; }
    return region_parking_->texts[place];   // a deque's element stays where it is while the region appends
}

// A script class keeps its name: its objects and the units that declared it hold that class
void engine::refuse_script_class_name(const std::string& name) const {
    if (impl->class_registry_.find_script_class(name)) {
        throw runtime_error("the script name '" + name + "' already names a script class, so a C++ type cannot bind under it");
    }
}

void engine::add_class_impl(const std::string& name, std::shared_ptr<class_definition> classDef) {
    refuse_script_class_name(name);
    ++impl->script_cache_epoch;   // class registration can change how source parses
    ++impl->check_surface_epoch_;
    impl->classes[name] = classDef;
    impl->classesByTypeId[classDef->get_type_id()] = classDef;  // Fast lookup by interned type_id
    if (!classDef->is_script_class()) { classDef->construction_mark(impl->host_function_names_.count(name) ? host_function_mark(name) : settled_mark(parallel_mark::unmarked)); }
    if (!classDef->handle_type()) {
        // a host shared_ptr of the class arrives as this handle, and a var holding it takes the rebindable twin: both exist
        // before any parallel region can meet one
        type_info* object_type = get_type_info_object(name);
        type_info* handle_type = get_type_info_shared_ptr(object_type);
        type_info* var_handle_type = get_type_info_var(handle_type);
        get_type_info_reference(handle_type);
        get_type_info_reference(var_handle_type);
        classDef->set_handle_type(handle_type);
    }
    // Also register with the unified class_registry for both C++ and script classes
    auto reg_result = impl->class_registry_.register_cpp_class(classDef);
    if (!reg_result) {
        throw runtime_error("Failed to register C++ class: " + name);
    }

    // Store the class definition in the global environment with __class_ prefix
    // This allows static member access (ClassName::static_field) to work for C++ classes
    // Use optimized make_object with cached type_id for fast type checking
    uint64_t name_id = impl->string_symbolizer_.intern(name);
    auto [class_var_id, class_var_name] = impl->string_symbolizer_.get_class_var_id_with_view(name_id);
    impl->global_environment_->define(class_var_id, script_value::make_object("class_definition", impl->class_definition_type_id_, classDef, this));   // the definition itself, no class_instance
}

std::vector<std::string> engine::registered_class_names() const {
    std::set<std::string> names;
    for (const auto& [name, def] : impl->classes) {
        names.insert(name);
    }
    for (const auto& [name, def] : impl->class_registry_.script_classes_) {
        names.insert(name);
    }
    return std::vector<std::string>(names.begin(), names.end());
}

std::shared_ptr<class_definition> engine::get_class_definition(const std::string& name) const {
    JAI_CENSUS(class_by_name);
    // First check C++ classes
    auto it = impl->classes.find(name);
    if (it != impl->classes.end()) {
        return it->second;
    }

    // Also check script classes (script_class_definition inherits from class_definition)
    auto script_class = impl->class_registry_.find_script_class(name);
    if (script_class) {
        return std::static_pointer_cast<class_definition>(script_class);
    }
    return nullptr;
}

std::shared_ptr<class_definition> engine::get_class_definition(uint64_t type_id) const {
    JAI_CENSUS(class_by_id);
    // First check C++ classes by type_id
    auto it = impl->classesByTypeId.find(type_id);
    if (it != impl->classesByTypeId.end()) {
        return it->second;
    }

    return impl->class_registry_.find_script_class(type_id);
}

class_definition* engine::registered_class(uint64_t type_id) const {
    JAI_CENSUS(class_by_id);
    if (const auto it = impl->classesByTypeId.find(type_id); it != impl->classesByTypeId.end()) { return it->second.get(); }
    const auto& scripts = impl->class_registry_.script_classes_by_type_id_;
    const auto it = scripts.find(type_id);
    return it != scripts.end() ? it->second.get() : nullptr;
}

held_value engine::get_variable(const std::string& name) const { return hold(get_variable_unheld(name)); }

script_value engine::get_variable_unheld(const std::string& name) const {
    // Use backend to properly handle references
    try {
        return backend()->get_variable(name);
    } catch (...) {
        // Not in global environment, check overloaded functions
    }
    
    // Check overloaded functions
    auto overloadIt = impl->overloadedFunctions.find(name);
    if (overloadIt != impl->overloadedFunctions.end()) {
        // Create a dispatch function that selects the right overload
        // Make a copy of the name to ensure it survives the lambda lifetime
        std::string functionName = name;
        uint64_t name_id = symbolize(name);
        script_function dispatcher = [this, functionName, name_id](const std::vector<script_value>& args) -> checked_result<script_value> {
            auto it = impl->overloadedFunctions.find(functionName);
            if (it == impl->overloadedFunctions.end()) {
                return checked_result<script_value>(make_error_code(runtime_error_code::not_a_function),
                    "Overloaded function '{0}' not found", name_id);
            }

            script_value bestMatch = it->second.findBestMatch(args);
            if (bestMatch.is_null()) {
                return detail::overload_miss(make_error_code(runtime_error_code::argument_count_mismatch),
                    name_id, args.data(), args.size(), const_cast<engine*>(this));
            }

            // Call the selected overload
            const script_function& func = bestMatch.as_function();
            return func(args);
        };

        return script_value::make_function(dispatcher, const_cast<engine*>(this));
    }
    
    throw runtime_error("Variable '" + name + "' not found");
}

bool engine::has_variable(const std::string& name) const {
    // Delegate to backend to ensure consistency
    return backend()->has_variable(name);
}

void engine::mark_const_cell(const script_value* cell, bool is_const) {
    if (!cell) { return; }
    ++impl->const_epoch_;
    if (is_const) { impl->const_cells_.insert(cell); } else { impl->const_cells_.erase(cell); }
    impl->function_cells_.erase(cell);   // a variable's declaration: the cell is a variable's now
}

void engine::mark_function_cell(const script_value* cell, bool is_function) {
    if (!cell) { return; }
    if (is_function) { impl->function_cells_.insert(cell); } else { impl->function_cells_.erase(cell); }
}

bool engine::function_cell(const script_value* cell) const {
    return cell && !impl->function_cells_.empty() && impl->function_cells_.count(cell) != 0;
}

bool engine::const_cell(const script_value* cell) const {
    return cell && !impl->const_cells_.empty() && impl->const_cells_.count(cell) != 0;
}

bool engine::is_const_global(const std::string& name) const {
    if (impl->const_cells_.empty()) { return false; }
    if (const size_t cut = name.rfind("::"); cut != std::string::npos) {
        const auto ns = impl->script_namespaces_.find(symbolize(std::string_view(name).substr(0, cut)));
        return ns != impl->script_namespaces_.end() && ns->second && ns->second->scope && const_cell(ns->second->scope->get_own_value_ptr(symbolize(std::string_view(name).substr(cut + 2))));
    }
    auto env = get_global_environment();
    return env && const_cell(env->get_value_ptr(symbolize(name)));
}

bool engine::has_function(const std::string& name) const {
    // Check overloaded functions first (fast hashmap lookup)
    if (impl->overloadedFunctions.find(name) != impl->overloadedFunctions.end()) {
        return true;
    }

    // Check if there's a function in global environment
    // Use contains() first to avoid string allocation on "not found" path
    if (!impl->global_environment_->contains(name)) {
        return false;
    }

    // Name exists - get it and check if it's a function
    auto val_result = impl->global_environment_->get(name);
    return val_result && val_result.value().is_function();
}

bool engine::is_type_name(const std::string& name) const {
    // Check if it's a registered class
    return impl->classes.find(name) != impl->classes.end();
}

std::shared_ptr<environment> engine::get_global_environment() const {
    return impl->global_environment_;
}

void engine::register_template_type(const std::string& baseTemplateName) {
    if (impl->registeredTemplateTypes.insert(baseTemplateName).second) {
        ++impl->script_cache_epoch;   // parses depend on the template-name set
        ++impl->check_surface_epoch_;
    }
}

std::unordered_set<std::string> engine::get_registered_template_types() const {
    return impl->registeredTemplateTypes;
}

bool engine::is_template_type(const std::string& baseTemplateName) const { return impl->registeredTemplateTypes.count(baseTemplateName) != 0; }

// Single source of backend configuration: every backend, however installed (construction,
// set_backend by type, or injected instance), gets the full engine wiring.
void engine::wire_backend() {
    impl->backend->set_engine_reference(this);

    impl->backend->set_class_lookup_callback([this](const std::string& name) -> std::shared_ptr<class_definition> {
        auto it = impl->classes.find(name);
        return it != impl->classes.end() ? it->second : nullptr;
    });

    impl->backend->set_has_custom_binary_ops(impl->custom_binary_ops_flag_);
    impl->backend->set_operator_table(&impl->operator_table_);

    auto budget = impl->execution_budget_seconds_ > 0
        ? std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(impl->execution_budget_seconds_))
        : std::chrono::nanoseconds(0);
    impl->backend->set_execution_budget(budget);
    impl->limits_.budget_ticks = std::chrono::duration_cast<std::chrono::steady_clock::duration>(budget).count();

    // Re-wire the step-debugger across backend swaps/reconstruction: engine::debugger()
    // may have been called before set_backend picked the final backend.
    if (impl->debugger_) {
        impl->backend->set_debug_controller(impl->debugger_.get());
    }
    if (impl->profiling_ && !impl->profile_states_.empty()) { impl->backend->profile_attach(impl->profile_states_.front()); }
}

namespace {
    std::shared_ptr<detail::profile_state> fresh_profile_state(int64_t a_interval_ns, bool a_every_poll) {
        auto result = std::make_shared<detail::profile_state>();
        result->interval_ns = a_interval_ns > 0 ? a_interval_ns : detail::k_profile_interval_ns;
        result->every_poll = a_every_poll;
        result->last_tick = detail::profile_clock_now();
        return result;
    }
}

void engine::profile(bool on) {
    for (const auto& state : impl->profile_states_) { state->end_sections(); }   // a section open across the switch is inert from here
    if (on) {
        auto state = fresh_profile_state(impl->profile_interval_ns_, impl->profile_every_poll_);
        impl->profile_states_.clear();
        impl->profile_states_.push_back(state);
        impl->profiling_ = true;
        ++impl->profile_generation_;
        impl->profile_started_ = state->last_tick;
        impl->profile_wall_ns_ = 0;
        if (impl->backend) { impl->backend->profile_attach(std::move(state)); }
        return;
    }
    if (!impl->profiling_) { return; }
    impl->profiling_ = false;
    ++impl->profile_generation_;
    impl->profile_wall_ns_ = static_cast<uint64_t>(detail::profile_ticks_to_ns(detail::profile_clock_now() - impl->profile_started_));
    if (impl->backend) { impl->backend->profile_attach(nullptr); }
}

bool engine::profile() const {
    return impl->profiling_;
}

jai::profile_report engine::profile_report() const {
    const int64_t now = impl->profiling_ ? detail::profile_clock_now() : 0;
    const uint64_t wall = impl->profiling_ ? static_cast<uint64_t>(detail::profile_ticks_to_ns(now - impl->profile_started_)) : impl->profile_wall_ns_;
    return detail::build_profile_report(impl->profile_states_, wall, impl->current_backend_type == backend_type::interpreter ? "interpreter" : "vm", now);
}

const script_value& engine::profile_inert_section() const {
    return impl->profile_inert_section_;
}

void engine::profile_inert_section(script_value section) {
    impl->profile_inert_section_ = std::move(section);
}

detail::profile_section_methods& engine::profile_section_methods() const {
    return impl->profile_section_methods_;
}

void engine::profile_every_poll(bool on) {
    impl->profile_every_poll_ = on;
}

void engine::profile_interval_ns(int64_t nanoseconds) {
    impl->profile_interval_ns_ = nanoseconds;
}

uint64_t engine::profile_generation() const {
    return impl->profile_generation_;
}

void engine::profile_worker(execution_backend& worker, std::shared_ptr<detail::profile_state>& state, uint64_t& generation,
                            const std::vector<detail::profile_frame_key>& path) {
    if (!impl->profiling_ || impl->profile_states_.empty()) {
        if (state) {
            worker.profile_attach(nullptr);
            state.reset();
        }
        generation = impl->profile_generation_;
        return;
    }
    if (!state || generation != impl->profile_generation_) {
        const detail::profile_state& main = *impl->profile_states_.front();
        state = fresh_profile_state(main.interval_ns, main.every_poll);
        impl->profile_states_.push_back(state);
        worker.profile_attach(state);
        generation = impl->profile_generation_;
    }
    state->root = state->child(state->path(0, path), state->intern("[parallel worker]", {}, 0, profile_kind::marker));
}

void engine::profile_region_done(int64_t region_ns, int64_t join_ns, const std::vector<detail::profile_frame_key>& path) {
    if (!impl->profiling_ || impl->profile_states_.empty()) { return; }
    // a section a worker's body left open (a handle it returned) ends with the region: the worker's state is its thread's alone
    for (size_t i = 1; i < impl->profile_states_.size(); ++i) { impl->profile_states_[i]->end_sections(); }
    detail::profile_state& state = *impl->profile_states_.front();
    state.debt_ns += region_ns;   // the workers sampled the region; the calling backend's next poll gap still holds it
    if (join_ns > 0 && !state.every_poll) {
        const uint32_t node = state.child(state.path(state.root, path), state.intern("[parallel join]", {}, 0, profile_kind::marker));
        state.charge_host(node, UINT32_MAX, 0, static_cast<uint64_t>(join_ns));
    }
}

namespace {
[[noreturn]] JAI_NOINLINE void throw_interpreter_not_compiled() {
    throw runtime_error("set_backend(interpreter) is unsupported: this build has no interpreter (link jaiscript_interpreter)");
}
}

void engine::set_backend(backend_type type) {
    if (type == backend_type::auto_select) {
        type = backend_type::vm;
    }
    if (type == impl->current_backend_type) {
        return;
    }
    if (type == backend_type::interpreter && !detail::interpreter_compiled()) {
        throw_interpreter_not_compiled();
    }
    if (impl->has_executed_) {
        throw runtime_error("set_backend after execute() is unsupported: defined functions and classes capture the executing backend");
    }
    impl->current_backend_type = type;

    // Constructed lazily by engine::backend() with the new type
    impl->backend.reset();
}

backend_type engine::get_backend_type() const {
    return impl->current_backend_type;
}

std::string engine::get_backend_name() const {
    execution_backend* be = backend();
    return be ? be->get_backend_name() : std::string();
}

execution_backend* engine::get_execution_backend() const {
    return impl ? backend() : nullptr;
}

// a host function a parallel worker calls speaks to the worker's backend
bool& engine::library_names_open() {
    return impl->library_names_open_;
}

bool engine::backend_unwinding() const {
    auto* be = region_chunk_backend();
    return be && be->is_unwinding();
}

void engine::throw_backend_unwind() const {
    region_chunk_backend()->throw_unwind_to_host();
}

checked_result<std::string> engine::text_of(const script_value& v) const {
    auto* be = region_chunk_backend();
    return be ? be->text_of(v) : checked_result<std::string>(v.deref().to_string());
}

std::unordered_map<uint64_t, std::shared_ptr<script_namespace_data>>& engine::script_namespaces() {
    return impl->script_namespaces_;
}

bool engine::namespace_class_known(std::string_view query) const {
    return impl->namespace_class_known(query);
}

std::string engine::class_member(std::string_view cls, std::string_view name) const {
    return impl->class_member(cls, name);
}

void engine::pool_program_classes(const detail::program_class_map& classes, const detail::program_enum_map& enums, const std::unordered_set<std::string>& names,
                                  const detail::program_function_map& functions, const detail::program_global_map& globals) {
    impl->program_functions_ = functions;
    impl->program_globals_ = globals;
    impl->program_classes_ = classes;
    impl->program_enums_ = enums;
    impl->program_names_ = names;
    impl->index_pooled_namespace_paths();
    impl->index_pooled_namespace_classes();
    ++impl->program_union_epoch_;
}

type_info* engine::note_enum(uint64_t name_id, std::string_view name, const std::vector<int64_t>& numbers, const std::vector<std::string>& names, bool flags) {
    impl->enum_names_.insert(name_id);
    type_info* slot = get_type_info_object(std::string(name));
    const implementation::type_key key{script_value_type::jai_int_type, slot->id, 0};
    type_info* value = impl->find_type(key);
    if (!value) {
        type_info made(script_value_type::jai_int_type, name);
        made.id = slot->id;
        value = impl->intern_type(key, made);
    }
    type_info* twin = value->var_type;   // a var's twin of an earlier run
    int64_t mask = 0;
    for (const int64_t number : numbers) { mask |= number; }
    for (type_info* type : {slot, value, twin}) {
        if (!type) { continue; }
        type->is_enum = true;
        type->enum_flags = flags;
        type->enum_mask = flags ? mask : 0;
        type->enum_value_type = value;
        type->enum_numbers = numbers;
        type->enum_names = names;
    }
    if (!twin) { twin = get_type_info_var(value); }
    for (type_info* type : {slot, value, twin}) { type->var_type = twin; }
    get_type_info_array(slot);   // interned here: a walk of the enum inside a parallel body makes an array of it, and no worker interns a type
    if (!impl->class_registry_.script_classes_.empty()) {
        // An enum definition or hot-reload redefinition can change an enum field's default or constant value.
        bool invalidated = false;
        for (auto& [cls_name, sc] : impl->class_registry_.script_classes_) {
            if (!sc) { continue; }
            bool has_non_literal = false;
            for (const auto& [fid, init_ast] : sc->get_field_initializer_asts()) {
                if (init_ast && init_ast->get_type() != node_type::literal_expr) { has_non_literal = true; break; }
            }
            if (has_non_literal) {
                sc->invalidate_instance_plan();
                sc->bump_method_epoch();
                invalidated = true;
            }
        }
        if (invalidated) { ++impl->definition_epoch_; }
    }
    return value;
}

bool engine::is_enum_name(uint64_t name_id) const {
    return impl->enum_names_.count(name_id) != 0;
}

void engine::declare_host_enum(std::type_index type, const detail::host_enum& host) {
    if (host_enum_type(type)) { return; }
    const uint64_t id = impl->string_symbolizer_.intern(host.name);
    if (impl->enum_names_.count(id) != 0) { throw std::runtime_error("enum_registrar '" + host.name + "': the program already declares an enum of that name"); }
    type_info* value = note_enum(id, host.name, host.numbers, host.names, host.flags);
    impl->host_enum_types_.emplace_back(type, value);
    impl->host_enum_names_.insert(id);
    impl->host_global_names_.insert(host.name);
    ++impl->check_surface_epoch_;
    impl->global_environment_->define(id, detail::enum_table(value, host.names, host.numbers, this));
    mark_const_cell(impl->global_environment_->get_env_var_ptr(id), true);
    ++impl->definition_epoch_;
}

type_info* engine::host_enum_type(std::type_index type) const noexcept {
    for (const auto& [declared, value] : impl->host_enum_types_) {
        if (declared == type) { return value; }
    }
    return nullptr;
}

bool engine::is_host_enum_name(uint64_t name_id) const {
    return impl->host_enum_names_.count(name_id) != 0;
}

namespace detail {

void declare_host_enum(engine& a_engine, std::type_index a_type) {
    const host_enum& host = *find_host_enum(a_type);
    const auto is_name = [](std::string_view text) {
        const auto letter = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
        return !text.empty() && letter(text.front()) && std::all_of(text.begin(), text.end(), [&](char c) { return letter(c) || std::isdigit(static_cast<unsigned char>(c)); });
    };
    const auto refuse = [&](const std::string& why) { throw std::runtime_error("enum_registrar '" + host.name + "': " + why); };
    if (!is_name(host.name)) { throw std::runtime_error("enum_registrar: '" + host.name + "' is not a name"); }
    for (size_t i = 0; i < host.names.size(); ++i) {
        const std::string& name = host.names[i];
        if (!is_name(name)) { refuse("'" + name + "' is not a name"); }
        if (std::find(host.names.begin(), host.names.begin() + static_cast<std::ptrdiff_t>(i), name) != host.names.begin() + static_cast<std::ptrdiff_t>(i)) {
            refuse("'" + name + "' is listed twice");
        }
        if (!host.flags) { continue; }
        const int64_t bit = host.numbers[i];
        if (bit <= 0 || (bit & (bit - 1)) != 0) { refuse("'" + name + "' is " + std::to_string(bit) + ", not a single bit (bits 0 to 62)"); }
        for (size_t earlier = 0; earlier < i; ++earlier) {
            if (host.numbers[earlier] == bit) { refuse("'" + name + "' takes the bit of '" + host.names[earlier] + "'"); }
        }
    }
    engine_access::declare_host_enum(a_engine, a_type, host);
}

script_value host_enum_value(int64_t a_number, engine* a_engine, std::type_index a_type) {
    script_value result(static_cast<script_int>(a_number), a_engine);
    if (type_info* type = engine_access::host_enum_type(*a_engine, a_type)) { result.set_type_info(type); }
    return result;
}

int64_t host_enum_argument(const script_value& a_value, engine* a_engine, std::type_index a_type) {
    const type_info* type = a_engine ? engine_access::host_enum_type(*a_engine, a_type) : nullptr;
    if (!type) { return a_value.as<script_int>(); }
    const script_value& v = a_value.deref();
    if (v.raw_storage_index() == script_value::TYPEID_INT && type->enum_owns(v.type_info_raw())) { return v.unchecked_as_int(); }
    throw runtime_error("Cannot convert " + container_value_type_name(v) + " to " + type->type_name);
}

} // namespace detail


void engine::register_class_by_type(std::type_index type, std::shared_ptr<class_definition> classDef) {
    impl->classesByType[type] = classDef;
    auto pending = impl->pendingBaseLinks.find(type);
    if (pending != impl->pendingBaseLinks.end()) {
        auto derivedDefs = std::move(pending->second);
        impl->pendingBaseLinks.erase(pending);
        for (auto&& derived : derivedDefs) {
            if (!derived->add_parent(classDef)) {
                throw std::runtime_error("Diamond inheritance detected while resolving a deferred base-class link");
            }
            // the link may complete a diamond below it, in a class already derived from the one it linked
            std::vector<std::shared_ptr<class_definition>> below{derived};
            for (size_t i = 0; i < below.size(); ++i) {
                for (auto& descendant : below[i]->derived_classes()) {
                    if (std::find(below.begin(), below.end(), descendant) != below.end()) { continue; }
                    if (descendant->has_diamond_inheritance()) {
                        throw std::runtime_error("Diamond inheritance detected while resolving a deferred base-class link: class '" + descendant->get_name() + "'");
                    }
                    below.push_back(std::move(descendant));
                }
            }
        }
    }
}

namespace detail {

// The spelling a host writes: MSVC names carry class keys, the Itanium ABI names are mangled
std::string readable_cpp_type_name(const std::type_index& type) {
    std::string result;
#if defined(__GNUC__)
    int status = 0;
    char* demangled = abi::__cxa_demangle(type.name(), nullptr, nullptr, &status);
    result = status == 0 && demangled ? demangled : type.name();
    std::free(demangled);
#else
    result = type.name();
#endif
    for (std::string_view noise : {"struct ", "class ", "union ", "enum ", "`anonymous namespace'::", "`anonymous-namespace'::", "(anonymous namespace)::"}) {
        for (size_t at = result.find(noise); at != std::string::npos; at = result.find(noise, at)) {
            const bool starts_a_name = at == 0 || !(std::isalnum(static_cast<unsigned char>(result[at - 1])) || result[at - 1] == '_');
            if (starts_a_name) { result.erase(at, noise.size()); } else { at += noise.size(); }
        }
    }
    return result;
}

std::string unbound_instantiation_text(const engine& eng, std::string_view type_name) {
    const size_t arguments = type_name.find('<');
    if (arguments == std::string_view::npos || eng.is_type_registered(std::string(type_name))) { return {}; }
    const std::string_view base = type_name.substr(0, arguments);
    if (!engine_access::get_registered_template_types(eng).contains(std::string(base))) { return {}; }
    std::vector<std::string> bound;
    for (std::string& name : eng.registered_class_names()) {
        if (name.size() > arguments && name[arguments] == '<' && std::string_view(name).substr(0, arguments) == base) { bound.push_back(std::move(name)); }
    }
    // the plainest spellings lead, so a long list keeps the ones a script most likely meant
    std::sort(bound.begin(), bound.end(), [](const std::string& a_left, const std::string& a_right) {
        return a_left.size() != a_right.size() ? a_left.size() < a_right.size() : a_left < a_right;
    });
    constexpr size_t k_listed_instantiations = 8;
    std::string result = "'" + std::string(type_name) + "' is not bound: the host binds ";
    if (bound.empty()) { return result + "no instantiation of " + std::string(base); }
    for (size_t i = 0; i < bound.size() && i < k_listed_instantiations; ++i) {
        if (i) { result += ", "; }
        result += bound[i];
    }
    if (bound.size() > k_listed_instantiations) { result += " and " + std::to_string(bound.size() - k_listed_instantiations) + " more"; }
    return result;
}

const script_value* enum_initializer(const type_info& type, const std::vector<script_value>& args) noexcept {
    if (!type.is_enum || args.size() != 1) { return nullptr; }
    const script_value& given = args[0].deref();
    const type_info* const stamp = given.type_info_raw();
    return given.raw_storage_index() == script_value::TYPEID_INT && stamp && stamp->is_enum && stamp->id == type.id ? &given : nullptr;
}

error_text no_constructor_text(const engine* eng, const type_info& type) {
    if (eng && !type.type_params.empty()) {
        if (const std::string unbound = unbound_instantiation_text(*eng, type.type_name); !unbound.empty()) {
            if (const uint64_t id = engine_access::park_error_text(*eng, unbound)) { return {"{0}", id}; }
        }
    }
    // a generic's instance that still waits says what for (environment::undefined_text)
    if (const auto global = engine_access::get_global_environment(eng)) {
        if (const std::string_view reason = global->undefined_text(type.id, {}); !reason.empty()) { return {reason, type.id}; }
    }
    return {"No constructor found for class '{0}'", type.id};
}

}

namespace {

std::string unqualified_cpp_type_name(const std::string& readable) {
    const size_t arguments = readable.find('<');
    const size_t scope = readable.rfind("::", arguments);
    const size_t start = scope == std::string::npos ? 0 : scope + 2;
    return readable.substr(start, arguments == std::string::npos ? std::string::npos : arguments - start);
}

}

void engine::require_bound_type(const std::string& class_name, const std::string& member, const std::type_info& type) {
    const std::type_index index(type);
    if (impl->classesByType.count(index) != 0) { return; }
    impl->unresolved_binding_types_.push_back({class_name, member, index});
    impl->bindings_unsettled_ = true;
}

size_t engine::binding_settle_count() const {
    return impl->binding_settle_count_;
}

void engine::settle_bindings() {
    ++impl->binding_settle_count_;
    while (detail::pending_binder* binder = impl->first_pending_binder_) {
        binder->commit_or_record();
    }
    std::erase_if(impl->unresolved_binding_types_, [this](const implementation::unresolved_binding_type& unresolved) {
        return impl->classesByType.count(unresolved.type) != 0;
    });
    impl->bindings_unsettled_ = !impl->unresolved_binding_types_.empty();
    if (impl->unresolved_binding_types_.empty() && impl->binding_commit_failures_.empty()) { return; }

    std::string message = "Bindings are incomplete:";
    for (const auto& unresolved : impl->unresolved_binding_types_) {
        const std::string type_name = detail::readable_cpp_type_name(unresolved.type);
        message += "\n  '" + unresolved.class_name + "." + unresolved.member + "' uses the C++ type '" + type_name +
                   "', which is not registered. Register it: jai::dynamic_binder<" + type_name + ">(engine, \"" + unqualified_cpp_type_name(type_name) + "\");";
    }
    for (const std::string& failure : impl->binding_commit_failures_) {
        message += "\n  " + failure;
    }
    impl->binding_commit_failures_.clear();
    throw runtime_error(message);
}

namespace detail {

pending_binder::pending_binder(engine& owner, const std::string& class_name, commit_function commit) :
    class_name_(class_name),
    owner_(&owner),
    previous_(owner.impl->last_pending_binder_),
    commit_(commit) {

    owner.refuse_script_class_name(class_name);   // before the binder registers a constructor under the name
    (previous_ ? previous_->next_ : owner.impl->first_pending_binder_) = this;
    owner.impl->last_pending_binder_ = this;
    owner.impl->bindings_unsettled_ = true;
}

pending_binder::pending_binder(pending_binder&& other) noexcept :
    class_name_(std::move(other.class_name_)),
    owner_(other.owner_),
    previous_(other.previous_),
    next_(other.next_),
    commit_(other.commit_) {

    if (owner_) {
        (previous_ ? previous_->next_ : owner_->impl->first_pending_binder_) = this;
        (next_ ? next_->previous_ : owner_->impl->last_pending_binder_) = this;
    }
    other.owner_ = nullptr;
    other.previous_ = nullptr;
    other.next_ = nullptr;
}

pending_binder::~pending_binder() {
    leave();
}

void pending_binder::leave() noexcept {
    if (!owner_) { return; }
    (previous_ ? previous_->next_ : owner_->impl->first_pending_binder_) = next_;
    (next_ ? next_->previous_ : owner_->impl->last_pending_binder_) = previous_;
    auto& state = *owner_->impl;
    state.bindings_unsettled_ = state.first_pending_binder_ || !state.unresolved_binding_types_.empty() || !state.binding_commit_failures_.empty();
    owner_ = nullptr;
    previous_ = nullptr;
    next_ = nullptr;
}

void pending_binder::commit_or_record() noexcept {
    engine* owner = owner_;
    if (!owner) { return; }
    const char* failure = nullptr;
    std::string text;
    try {
        commit_(*this);
    } catch (const std::exception& e) {
        text = e.what();
        failure = text.c_str();
    } catch (...) {
        failure = "unknown exception";
    }
    leave();
    if (failure) {
        owner->impl->binding_commit_failures_.push_back("class '" + class_name_ + "' failed to register: " + failure);
        owner->impl->bindings_unsettled_ = true;
    }
}

}

void engine::defer_base_link(std::type_index base, std::shared_ptr<class_definition> derived) {
    impl->pendingBaseLinks[base].push_back(std::move(derived));
}

std::vector<std::string> engine::classes_awaiting_base(std::type_index base) const {
    std::vector<std::string> result;
    if (auto pending = impl->pendingBaseLinks.find(base); pending != impl->pendingBaseLinks.end()) {
        for (const auto& derived : pending->second) { result.push_back(derived->get_name()); }
    }
    return result;
}

std::shared_ptr<class_definition> engine::get_class_definition_by_type(const std::type_index& type) const {
    auto it = impl->classesByType.find(type);
    if (it != impl->classesByType.end()) {
        return it->second;
    }
    return nullptr;
}

void engine::add_standard_conversions() {
    conversions::register_all_standard_conversions(impl->conversions);
}

std::shared_ptr<conversions::conversion_registry> engine::get_conversion_registry() const {
    return impl->conversions;
}

// === TYPE INFO INTERNING METHODS ===

type_info* engine::get_type_info_int() {
    return impl->type_info_int_;
}

type_info* engine::get_type_info_float() {
    return impl->type_info_float_;
}

type_info* engine::get_type_info_string() {
    return impl->type_info_string_;
}

type_info* engine::get_type_info_math(script_value_type kind) {
    switch (kind) {
        case script_value_type::jai_vec2_type: return impl->type_info_math_[0];
        case script_value_type::jai_vec3_type: return impl->type_info_math_[1];
        case script_value_type::jai_ivec2_type: return impl->type_info_math_[2];
        case script_value_type::jai_ivec3_type: return impl->type_info_math_[3];
        case script_value_type::jai_vec4_type: return impl->type_info_math_[4];
        case script_value_type::jai_color_type: return impl->type_info_math_[5];
        default: return nullptr;
    }
}

type_info* engine::get_type_info_profile_section() {
    return impl->type_info_profile_section_;
}

type_info* engine::get_type_info_utf8_string() {
    return impl->type_info_utf8_string_;
}

type_info* engine::get_type_info_bool() {
    return impl->type_info_bool_;
}

type_info* engine::get_type_info_char() {
    return impl->type_info_char_;
}

type_info* engine::get_type_info_uint8() {
    return impl->type_info_uint8_;
}

type_info* engine::get_type_info_int8() {
    return impl->type_info_int8_;
}

type_info* engine::get_type_info_void() {
    return impl->type_info_void_;
}

type_info* engine::get_type_info_invalid() {
    return impl->type_info_invalid_;
}

type_info* engine::get_type_info_any() {
    return impl->type_info_any_;
}

size_t engine::interned_type_count() const {
    return impl->type_infos_.size();
}

type_info* engine::get_type_info_array(type_info* element_type) {
    // Use composite key for fast lookup - no string construction needed on cache hit
    implementation::type_key key{script_value_type::jai_array_type, element_type ? element_type->id : 0, 0};

    if (auto* found = impl->find_type(key)) { return found; }
    return impl->intern_type(key, type_info::make_array(impl->string_symbolizer_, element_type));
}

type_info* engine::get_type_info_map(type_info* key_type, type_info* value_type) {
    // Use composite key for fast lookup - no string construction needed on cache hit
    implementation::type_key key{script_value_type::jai_map_type,
                              key_type ? key_type->id : 0,
                              value_type ? value_type->id : 0};

    if (auto* found = impl->find_type(key)) { return found; }
    return impl->intern_type(key, type_info::make_map(impl->string_symbolizer_, key_type, value_type));
}

type_info* engine::get_type_info_object(const std::string& class_name) {
    // Use composite key for fast lookup
    const auto known = impl->string_symbolizer_.find(class_name);
    const uint64_t class_name_id = known ? *known : impl->string_symbolizer_.intern_type_name_in_region(class_name);
    implementation::type_key key{script_value_type::jai_object_type, class_name_id, 0};

    if (auto* found = impl->find_type(key)) { return found; }
    return impl->intern_type(key, type_info::make_object(impl->string_symbolizer_, class_name));
}

type_info* engine::get_type_info_object(uint64_t type_id) {
    // Use composite key for fast lookup
    implementation::type_key key{script_value_type::jai_object_type, type_id, 0};

    if (auto* found = impl->find_type(key)) { return found; }

    // If not found, we need to look up the class name from the type_id
    // This should only happen if the type_id was created but the type_info wasn't interned yet
    std::string_view class_name = impl->string_symbolizer_.get_string(type_id);
    if (class_name.empty()) {
        return nullptr; // Invalid type_id
    }
    return impl->intern_type(key, type_info::make_object(impl->string_symbolizer_, class_name));
}

type_info* engine::get_type_info_weak_ptr(type_info* pointee_type) {
    // Use composite key for fast lookup - no string construction needed on cache hit
    implementation::type_key key{script_value_type::jai_weak_ptr_type, pointee_type ? pointee_type->id : 0, 0};

    if (auto* found = impl->find_type(key)) { return found; }
    return impl->intern_type(key, type_info::make_weak_ptr(impl->string_symbolizer_, pointee_type));
}

script_value engine::marked_shared_handle(script_value object) {
    const detail::object_borrow_record* borrowed = object.parallel_object_borrow();
    if (object.raw_storage_index() != script_value::TYPEID_OBJECT && !borrowed) {
        return object;
    }
    const auto* holder = borrowed ? nullptr : object.unchecked_object_handle().get();
    class_definition* def = nullptr;
    if (borrowed) {
        def = borrowed->source->get_class_definition();
    } else if (holder->is_instance()) {
        def = holder->unchecked_instance()->get_class_definition();
    }
    type_info* handle_type = def ? def->handle_type() : nullptr;
    if (!handle_type) {
        handle_type = get_type_info_shared_ptr(get_type_info_object(holder ? holder->type_id() : def->get_type_id()));
        if (def && !parallel_region_active_) { def->set_handle_type(handle_type); }   // a worker reads the memo, never fills it
    }
    object.set_type_info(type_info_ptr{handle_type});
    return object;
}

void engine::prewarm_handle_type(const class_definition& def) {
    (void)get_type_info_var(get_type_info_shared_ptr(get_type_info_object(def.get_type_id())));   // the handle and what a var holds it as
}

type_info* engine::get_type_info_shared_ptr(type_info* pointee_type) {
    // Use composite key for fast lookup - no string construction needed on cache hit
    implementation::type_key key{script_value_type::jai_shared_ptr_type, pointee_type ? pointee_type->id : 0, 0};

    if (auto* found = impl->find_type(key)) { return found; }
    return impl->intern_type(key, type_info::make_shared_ptr(impl->string_symbolizer_, pointee_type));
}

type_info* engine::get_type_info_var(type_info* type) {
    if (!type || type->dynamic_slot || type->dynamic_pointee) { return type; }
    if (type->var_type) { return type->var_type; }
    // keyed as the plain spelling is, an enum by its id and the others by their parts, with the mark that keeps the two apart
    const type_info_ptr first = type->element_type(), second = type->value_type();
    const implementation::type_key key{type->base_type, type->is_enum ? type->id : first ? first->id : 0, second ? second->id : 0, true};
    type_info* twin = impl->find_type(key);
    if (!twin) {
        type_info temp = *type;
        (type->base_type == script_value_type::jai_shared_ptr_type ? temp.dynamic_pointee : temp.dynamic_slot) = true;
        temp.cached_reference_type = nullptr;
        temp.cached_declared_reference_type = nullptr;
        twin = impl->intern_type(key, temp, true);
    }
    if (!parallel_region_active() && impl->interned_here(type)) { type->var_type = twin; }
    return twin;
}

type_info* engine::get_type_info_declared_reference(type_info* referenced_type) {
    if (!referenced_type) { return nullptr; }
    if (referenced_type->cached_declared_reference_type) { return referenced_type->cached_declared_reference_type; }
    implementation::type_key key{script_value_type::jai_reference_type, referenced_type->id, 1};
    type_info* ptr = impl->find_type(key);
    if (!ptr) {
        type_info temp = *get_type_info_reference(referenced_type);
        temp.declared_reference = true;
        temp.declared_referent = referenced_type;
        temp.declared_kind = detail::declared_ref_kind(referenced_type) ? detail::declared_ref_kind(referenced_type) : uint8_t{0xFF};
        temp.cached_reference_type = nullptr;
        temp.cached_declared_reference_type = nullptr;
        ptr = impl->intern_type(key, temp, true);
    }
    if (!parallel_region_active() && impl->interned_here(referenced_type)) { referenced_type->cached_declared_reference_type = ptr; }
    return ptr;
}

type_info* engine::get_type_info_reference(type_info* referenced_type) {
    // Hot mint path: the interned "T&" twin is cached on the referenced type itself
    // (and on the engine for T == null), so repeat mints skip the intern-map lookup
    if (referenced_type && referenced_type->cached_reference_type) {
        return referenced_type->cached_reference_type;
    }
    if (!referenced_type && impl->type_info_reference_null_) {
        return impl->type_info_reference_null_;
    }

    // Use composite key for fast lookup - no string construction needed on cache hit
    implementation::type_key key{script_value_type::jai_reference_type, referenced_type ? referenced_type->id : 0, 0};

    type_info* ptr = impl->find_type(key);
    if (!ptr) { ptr = impl->intern_type(key, type_info::make_reference(impl->string_symbolizer_, referenced_type)); }

    // Fill the twin cache only on the region-free path: workers may reach here for a
    // shape that was interned but never prewarmed, and must not race the cache write.
    // Stamp only type_infos THIS engine interned (pointer identity via type_id_index_) -
    // a value minted by another engine must not carry our twin pointer, which would
    // dangle in ITS engine if we are destroyed first.
    if (!parallel_region_active()) {
        if (!referenced_type) {
            impl->type_info_reference_null_ = ptr;
        } else if (impl->interned_here(referenced_type)) {
            referenced_type->cached_reference_type = ptr;
        }
    }
    return ptr;
}

type_info* engine::get_type_info_function(type_info* return_type, const std::vector<type_info*>& arg_types) {
    // Convert raw pointers to type_info_ptr
    std::vector<type_info_ptr> arg_type_ptrs;
    arg_type_ptrs.reserve(arg_types.size());
    for (auto* arg : arg_types) {
        arg_type_ptrs.push_back(type_info_ptr(arg));
    }

    // Create type_info and use generic get_type_info which handles composite keys
    type_info temp = type_info::make_function(impl->string_symbolizer_, return_type, arg_type_ptrs);
    return get_type_info(temp);
}

// A function value's stamp: the `function` spelling, which names no signature (function<void()> is a signature of its own)
type_info* engine::get_type_info_untyped_function() {
    if (impl->type_info_untyped_function_) { return impl->type_info_untyped_function_; }
    type_info* ptr = get_type_info(type_info::make_callable(impl->string_symbolizer_));
    if (!parallel_region_active()) { impl->type_info_untyped_function_ = ptr; }
    return ptr;
}

type_info* engine::get_type_info_coroutine(type_info* yield_type) {
    return get_type_info(type_info::make_coroutine(impl->string_symbolizer_, type_info_ptr(yield_type)));
}

type_info* engine::get_type_info(const type_info& temp) {
    JAI_CENSUS(type_info_intern);
    // Build composite key from temp's fields
    uint64_t param1_id = 0, param2_id = 0;

    switch (temp.base_type) {
        case script_value_type::jai_array_type:
        case script_value_type::jai_weak_ptr_type:
        case script_value_type::jai_reference_type:
        // shared_ptr MUST key on its pointee: it fell into the parameterless default
        // before, so every parsed shared_ptr<T> collapsed onto the first-interned T
        // engine-wide - new Bar() silently constructed Foo
        case script_value_type::jai_shared_ptr_type:
            // Single type parameter
            param1_id = temp.type_params.empty() ? 0 : (temp.type_params[0] ? temp.type_params[0]->id : 0);
            break;
        case script_value_type::jai_map_type:
            // Two type parameters
            param1_id = temp.type_params.empty() ? 0 : (temp.type_params[0] ? temp.type_params[0]->id : 0);
            param2_id = temp.type_params.size() < 2 ? 0 : (temp.type_params[1] ? temp.type_params[1]->id : 0);
            break;
        case script_value_type::jai_object_type:
        case script_value_type::jai_function_type:
            // Object and function types: use temp.id which encodes full signature
            param1_id = temp.id;
            break;
        case script_value_type::jai_int_type:
            if (temp.is_byte_element()) { param1_id = temp.id; }
            break;
        default:
            // Primitive types have no parameters
            break;
    }

    implementation::type_key key{temp.base_type, param1_id, param2_id};

    if (auto* found = impl->find_type(key)) { return found; }

    return impl->intern_type(key, temp);
}

type_info* engine::get_type_info_by_id(uint64_t type_id) {
    // O(1) lookup via secondary index
    auto it = impl->type_id_index_.find(type_id);
    if (it != impl->type_id_index_.end()) {
        return it->second;
    }
    return impl->region_type_by_id(type_id);
}

type_info* engine::get_type_info_by_name(const std::string& canonical_name) {
    JAI_CENSUS(type_info_by_name);
    // Intern the name to get the ID, then do ID-based lookup
    uint64_t type_id = impl->string_symbolizer_.intern(canonical_name);
    return get_type_info_by_id(type_id);
}

type_info* engine::type_named(std::string_view canonical_name) {
    if (canonical_name.empty()) { return nullptr; }
    if (canonical_name == "any" || canonical_name == "var") { return get_type_info_any(); }
    if (canonical_name == "function") { return get_type_info_untyped_function(); }
    if (const auto known = impl->string_symbolizer_.find(canonical_name)) {   // a type the engine already holds by this name
        if (type_info* held = get_type_info_by_id(*known)) { return held; }
    }
    std::string_view base;
    std::vector<std::string_view> arguments;
    if (template_name_arguments(canonical_name, base, arguments)) {
        const bool handle = base == "shared_ptr", observer = base == "weak_ptr";
        if (base == "function") { return nullptr; }
        if (base == "array" || base == "map" || handle || observer) {
            if (arguments.size() != (base == "map" ? 2u : 1u)) { return nullptr; }
            type_info* first = type_named(arguments[0]);
            type_info* second = base == "map" ? type_named(arguments[1]) : nullptr;
            if (!first || (base == "map" && !second)) { return nullptr; }
            return base == "array" ? get_type_info_array(first) : base == "map" ? get_type_info_map(first, second)
                 : handle ? get_type_info_shared_ptr(first) : get_type_info_weak_ptr(first);
        }
    }
    return get_type_info_object(std::string(canonical_name));
}

void engine::set_conversion_registry(std::shared_ptr<conversions::conversion_registry> registry) {
    impl->conversions = registry;
}

serialization::serialization_registry& engine::get_serialization_registry() {
    return impl->serialization_registry;
}

class_registry& engine::get_class_registry() {
    return impl->class_registry_;
}

uint64_t engine::class_definition_epoch() const {
    return impl->class_definition_epoch_;
}

const uint64_t* engine::layout_generation() const noexcept { return &impl->layout_generation_; }
void engine::bump_layout_generation() noexcept {
    assert(!parallel_region_active_ && "a class changed while a parallel region runs: its lanes read their receivers' fields by the layouts it started with");
    ++impl->layout_generation_;
    if (!impl->tearing_down && !parallel_region_active_ && impl->backend) { impl->backend->note_layout_move(); }   // a region's end compares the generation
}

void engine::note_parallel_region(bool active) noexcept {
    if (active && !parallel_region_active_) {
        impl->region_layout_generation_ = impl->layout_generation_;
        if (impl->backend) { impl->backend->parallel_region_starts(); }
    }
    parallel_region_active_ = active;
    detail::memory_fold(impl->limits_);   // a region starts from a folded count; what its bodies made and let go of joins the count at its end
    detail::memory_account_region(impl->limits_.account, active);
    if (!active && impl->layout_generation_ != impl->region_layout_generation_ && !impl->tearing_down && impl->backend) { impl->backend->note_layout_move(); }
    if (!active) { impl->close_region_types(); }
}

void engine::note_program_binding(const environment* scope, uint64_t id) {
    if (!impl->tearing_down && !parallel_region_active_ && impl->backend && scope == impl->global_environment_.get()) { impl->backend->note_program_binding(id); }
}

void detail::note_class_layout_change(engine* eng) noexcept {
    if (eng) { detail::engine_access::bump_layout_generation(*eng); }
}

void detail::throw_undeclared_field(engine* eng, uint64_t id, std::string_view class_name) {
    const std::string member = eng ? std::string(detail::engine_access::get_symbolizer(*eng)->get_string(id)) : std::to_string(id);
    throw runtime_error(no_such_member_store_text(member, class_name));
}

void engine::bump_class_definition_epoch() {
    ++impl->class_definition_epoch_;
    ++impl->definition_epoch_;
}

void engine::note_const_writer() {
    if (const_writers_possible_) { return; }
    const_writers_possible_ = true;
    if (impl->backend) { impl->backend->drop_outdated_code(); }
}

const detail::declared_names& engine::declared_names() const noexcept { return impl->declared_names_; }

void engine::note_names_moved(const std::vector<uint64_t>& ids) {
    impl->declared_names_.move(ids);
    if (impl->backend) { impl->backend->drop_outdated_code(); }
}

unit_stamp engine::current_unit() const {
    if (auto* be = backend()) { return be->current_unit(); }
    return impl->string_symbolizer_.current_unit();
}

uint64_t engine::definition_epoch() const {
    return impl->definition_epoch_;
}

std::string engine::unit_label(uint32_t unit) const {
    for (const auto& [key, id] : impl->unit_index_) {
        if (id == unit) { return key.empty() || key.front() == '\n' ? std::string("<script>") : key; }
    }
    return "<host>";
}

uint64_t engine::fold_epoch() const {
    return impl->fold_epoch_;
}

void engine::bump_fold_epoch() {
    ++impl->fold_epoch_;
}

const uint64_t* engine::const_epoch_counter() const {
    return &impl->const_epoch_;
}

const uint64_t* engine::definition_epoch_counter() const {
    return &impl->definition_epoch_;
}

const uint64_t* engine::class_definition_epoch_counter() const {
    return &impl->class_definition_epoch_;
}

void engine::bump_definition_epoch() {
    ++impl->definition_epoch_;
}

uint64_t engine::parameter_alias_binds() const {
    return impl->parameter_alias_binds_;
}

void engine::note_parameter_alias_bind() {
    ++impl->parameter_alias_binds_;
}

void engine::parameter_alias(bool on) {
    impl->parameter_alias_set_ = on;
    impl->apply_vm_reference();
    bump_definition_epoch();   // the verdicts the plans keep are an epoch's
}

bool engine::parameter_alias() const {
    return impl->parameter_alias_;
}

detail::release_machine& engine::release_machine() { return impl->release_; }

detail::release_machine* engine::release_machine_here() {
    const auto* region = impl->parallel_ ? impl->parallel_->active_region : nullptr;
    if (!region) [[likely]] { return &impl->release_; }
    if (!detail::native_stack_release_low()) [[likely]] { return nullptr; }
    const auto* chunk = region->find_entry(std::this_thread::get_id());
    return chunk ? chunk->release : nullptr;
}

void engine::release_recursion_limit(uint32_t levels) { impl->release_.depth_limit = levels; }

uint32_t engine::release_recursion_limit() const { return impl->release_.depth_limit; }


uint64_t engine::local_alias_binds() const {
    return impl->local_alias_binds_;
}

void engine::note_local_alias_bind() {
    ++impl->local_alias_binds_;
}

void engine::local_alias(bool on) {
    impl->local_alias_set_ = on;
    impl->apply_vm_reference();
}

bool engine::local_alias() const {
    return impl->local_alias_;
}

void engine::note_class_shape_change() {
    ++impl->check_surface_epoch_;
}

void engine::note_class_defined(const std::string& name, const class_decl* declaration) {
    const auto modeled = impl->program_classes_.find(name);
    if (declaration && modeled != impl->program_classes_.end() && modeled->second.get() == declaration) { return; }   // every check that read the pools knew it
    ++impl->check_surface_epoch_;
}

bool engine::throw_on_overflow() const {
    return kCheckedOverflow;  // compile-time policy (integer_ops.hpp)
}

void engine::execution_budget(double seconds) {
    impl->execution_budget_seconds_ = seconds;
    if (impl->backend) {
        auto budget = seconds > 0
            ? std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(seconds))
            : std::chrono::nanoseconds(0);
        impl->backend->set_execution_budget(budget);
        impl->limits_.budget_ticks = std::chrono::duration_cast<std::chrono::steady_clock::duration>(budget).count();
    }
    // Not yet constructed: wire_backend applies the stored value at first use
}

void engine_time::extend_execution_deadline(std::chrono::nanoseconds by) {
    if (owner_->impl->backend) { owner_->impl->backend->extend_execution_deadline(by); }
}

void engine::execution_step_budget(uint64_t checks) {
    execution_limits().step_budget = checks;
}

uint64_t engine::execution_step_budget() const {
    return const_cast<engine*>(this)->execution_limits().step_budget;
}

void engine::cleanup_budget_fraction(double fraction) {
    if (!(fraction >= 0.0 && fraction <= 1.0)) { throw runtime_error("cleanup_budget_fraction must be between 0 and 1"); }
    execution_limits().cleanup_fraction = fraction;
}

double engine::cleanup_budget_fraction() const {
    return const_cast<engine*>(this)->execution_limits().cleanup_fraction;
}

double engine::execution_budget() const {
    return impl->execution_budget_seconds_;
}

permission_set& permission_set::merge(const permission_set& a_other) {
    for (std::size_t i = 0; i < words.size(); ++i) { words[i] |= a_other.words[i]; }
    for (std::int32_t id : a_other.spill) { add_spilled(id); }
    return *this;
}

permission_set& permission_set::remove(const permission_set& a_other) {
    for (std::size_t i = 0; i < words.size(); ++i) { words[i] &= ~a_other.words[i]; }
    std::erase_if(spill, [&](std::int32_t a_id) { return std::binary_search(a_other.spill.begin(), a_other.spill.end(), a_id); });
    return *this;
}

void permission_set::add_spilled(std::int32_t a_id) {
    if (auto at = std::lower_bound(spill.begin(), spill.end(), a_id); at == spill.end() || *at != a_id) { spill.insert(at, a_id); }
}

bool permission_set::contains(std::int32_t a_id) const noexcept {
    if (a_id >= 0 && a_id < inline_ids) { return ((words[static_cast<std::size_t>(a_id) / 64] >> (static_cast<std::size_t>(a_id) % 64)) & 1) != 0; }
    return std::binary_search(spill.begin(), spill.end(), a_id);
}

bool permission_set::covers_spilled(const permission_set& a_required) const noexcept {
    return std::includes(spill.begin(), spill.end(), a_required.spill.begin(), a_required.spill.end());
}

std::optional<std::int32_t> permission_set::first_missing(const permission_set& a_required) const {
    // negative ids sort before the ids in place, the large ones after them
    for (std::int32_t id : a_required.spill) {
        if (id >= 0) { break; }
        if (!std::binary_search(spill.begin(), spill.end(), id)) { return id; }
    }
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (const std::uint64_t missing = a_required.words[i] & ~words[i]; missing != 0) {
            return static_cast<std::int32_t>(i * 64 + static_cast<std::size_t>(std::countr_zero(missing)));
        }
    }
    for (std::int32_t id : a_required.spill) {
        if (id >= 0 && !std::binary_search(spill.begin(), spill.end(), id)) { return id; }
    }
    return std::nullopt;
}

void engine::set_permissions(const permission_set& permissions, bool enabled) {
    check_permission_mutation();
    if (enabled) { impl->permissions_.merge(permissions); }
    else { impl->permissions_.remove(permissions); }
}

void engine::set_strict() {
    check_permission_mutation();
    impl->permissions_ = permission_set{};
}

void engine::check_permission_mutation() const {
    if (impl->parallel_ && impl->parallel_->active_region) {
        throw runtime_error("Cannot change permissions during a parallel region");
    }
}

void engine::name_permission(std::int32_t id, std::string_view name) {
    check_permission_mutation();
    if (id >= 0 && id < permissions::count) { throw runtime_error("A built-in permission keeps its name"); }
    if (name.empty()) { throw runtime_error("Permission name must not be empty"); }
    impl->permission_names_[id] = impl->string_symbolizer_.intern(name);
}

bool engine::permissions_enabled(const permission_set& permissions) const noexcept {
    return impl->permissions_.covers(permissions);
}

checked_result<void> engine::require_permissions(const permission_set& required) const noexcept {
    if (impl->permissions_.covers(required)) { return {}; }
    const std::int32_t missing = *impl->permissions_.first_missing(required);
    static constexpr const char* built_in_denials[] = {
        "Insufficient permission: filesystem.", "Insufficient permission: untrusted_template.", "Insufficient permission: network.",
        "Insufficient permission: debug.", "Insufficient permission: trusted.", "Insufficient permission: untrusted.",
        "Insufficient permission: source_receivers.",
    };
    static_assert(std::size(built_in_denials) == permissions::count);
    if (missing >= 0 && missing < permissions::count) {
        return checked_result<void>(make_error_code(runtime_error_code::insufficient_permission), built_in_denials[missing]);
    }
    const auto named = impl->permission_names_.find(missing);
    const uint64_t name_id = named != impl->permission_names_.end() ? named->second : park_error_text(std::to_string(missing));
    return checked_result<void>(make_error_code(runtime_error_code::insufficient_permission), "Insufficient permission: {0}.", name_id);
}

script_function engine::guard_function(script_function function, const permission_set& required) {
    if (required.empty()) { return function; }
    // a permission nothing names shows its id; parking it here keeps a denial inside a parallel region (frozen symbols) able to name it
    for (permission_set missing_names = required; auto id = permission_set{}.first_missing(missing_names);) {
        if (*id < 0 || *id >= permissions::count) { impl->permission_names_.try_emplace(*id, park_error_text(std::to_string(*id))); }
        missing_names.remove(permission_set{}.add(*id));
    }
    return [this, function = std::move(function), required](const std::vector<script_value>& args) -> checked_result<script_value> {
        auto allowed = require_permissions(required);
        if (!allowed) { return allowed.error_value(); }
        return function(args);
    };
}

void engine::register_permission_builtins() {
    set_namespace_entry(symbolize("jai"), symbolize("force"), script_value(std::string("jai::force"), this));   // the import directive (import("m.jai", jai::force)), visible as a value
    // jai::permissions mirrors the C++ namespace: the built-in ids, count, and is_enabled
    const uint64_t permissions_id = symbolize("jai::permissions");
    const std::pair<const char*, permission> built_ins[] = {
        {"filesystem", permissions::filesystem}, {"untrusted_template", permissions::untrusted_template}, {"network", permissions::network},
        {"debug", permissions::debug}, {"trusted", permissions::trusted}, {"untrusted", permissions::untrusted},
        {"source_receivers", permissions::source_receivers},
    };
    for (const auto& [name, id] : built_ins) {
        set_namespace_entry(permissions_id, symbolize(name), script_value(static_cast<script_int>(detail::permission_id(id)), this));
    }
    set_namespace_entry(permissions_id, symbolize("count"), script_value(static_cast<script_int>(permissions::count), this));
    set_namespace_entry(permissions_id, symbolize("is_enabled"), script_value::make_function(
        [this](const std::vector<script_value>& args) -> checked_result<script_value> {
            if (args.empty()) {
                return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch),
                    "jai::permissions::is_enabled expects at least 1 argument");
            }
            permission_set asked;
            for (const auto& arg : args) {
                const auto& value = arg.deref();
                if (!value.is_int() || value.unchecked_as_int() < std::numeric_limits<std::int32_t>::min() ||
                    value.unchecked_as_int() > std::numeric_limits<std::int32_t>::max()) {
                    return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch),
                        "jai::permissions::is_enabled expects permission ids");
                }
                asked.add(static_cast<std::int32_t>(value.unchecked_as_int()));
            }
            return script_value(permissions_enabled(asked), this);
        }, this));
    // the template output limits a host set (engine::template_output_limit): scripts read them, 0 = no limit
    auto limit_reader = [this](const char* a_name, size_t detail::execution_limits::* a_limit) {
        return script_value::make_function([this, a_name, a_limit](const std::vector<script_value>& args) -> checked_result<script_value> {
            if (!args.empty()) {
                return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "{0}", park_error_text(std::string("reflect::") + a_name + " takes no arguments"));
            }
            const size_t bytes = impl->limits_.*a_limit;
            return script_value(static_cast<script_int>(std::min<size_t>(bytes, static_cast<size_t>(std::numeric_limits<script_int>::max()))), this);
        }, this);
    };
    const uint64_t reflect_id = symbolize("reflect");
    set_namespace_entry(reflect_id, symbolize("template_output_limit"), limit_reader("template_output_limit", &detail::execution_limits::template_output_limit));
    set_namespace_entry(reflect_id, symbolize("untrusted_template_output_limit"), limit_reader("untrusted_template_output_limit", &detail::execution_limits::untrusted_template_output_limit));
    set_namespace_entry(reflect_id, symbolize("untrusted_template_step_limit"), limit_reader("untrusted_template_step_limit", &detail::execution_limits::untrusted_template_step_limit));
}

void engine::max_call_depth(backend_type type, size_t depth) {
    if (type != backend_type::interpreter && type != backend_type::vm) {
        throw runtime_error("max_call_depth requires a built-in backend type");
    }
    if (depth == 0 || depth > static_cast<size_t>(std::numeric_limits<int>::max())) {
        throw runtime_error("max_call_depth must be between 1 and INT_MAX");
    }
    if ((impl->parallel_ && impl->parallel_->active_region) ||
        (impl->backend && impl->backend->is_executing())) {
        throw runtime_error("Cannot change max_call_depth during execution");
    }
    int& result = type == backend_type::vm
        ? impl->limits_.vm_call_depth_limit : impl->limits_.interpreter_call_depth_limit;
    result = static_cast<int>(depth);
    impl->limits_.vm_depth_gate = 0;
}

size_t engine::max_call_depth(backend_type type) const {
    if (type != backend_type::interpreter && type != backend_type::vm) {
        throw runtime_error("max_call_depth requires a built-in backend type");
    }
    return static_cast<size_t>(type == backend_type::vm
        ? impl->limits_.vm_call_depth_limit : impl->limits_.interpreter_call_depth_limit);
}

debug::controller& engine::debugger() {
    if (!impl->debugger_) {
        impl->debugger_ = std::make_unique<debug::controller>(this);
        for (const auto& node : impl->script_cache) { impl->debugger_->note_source(node.entry ? node.entry->source_path : node.path, node.entry ? &node.entry->declarations : nullptr); }
        // Wire the active backend's statement hook (backend() constructs it lazily).
        backend()->set_debug_controller(impl->debugger_.get());
    }
    return *impl->debugger_;
}

void engine::set_debug_connector(std::shared_ptr<debug::transport> connector) {
    if (impl->debug_transport_ == connector) return;
    if (impl->debug_transport_) impl->debug_transport_->stop();
    impl->debug_transport_ = std::move(connector);
    if (impl->debug_transport_) impl->debug_transport_->start(this);
}

void engine::memory_cap(size_t bytes) {
    impl->limits_.memory_cap = bytes;
    impl->limits_.memory_limit = bytes ? bytes : SIZE_MAX;
    memory_cap_armed_ = bytes != 0;
    // Interned once here so the raise path stays allocation-free ({0} in the static
    // error message resolves to this symbol)
    impl->limits_.memory_cap_symbol_id = bytes ? impl->string_symbolizer_.intern(std::to_string(bytes)) : 0;
    if (impl->backend) { impl->backend->call_gates_changed(); }
}

size_t engine::memory_cap() const {
    return impl->limits_.memory_cap;
}

void engine::binary_scan_limit(size_t bytes) {
    impl->limits_.binary_scan_limit = bytes;
}

size_t engine::binary_scan_limit() const {
    return impl->limits_.binary_scan_limit;
}

void engine::template_output_limit(size_t bytes) {
    check_permission_mutation();
    impl->limits_.template_output_limit = bytes;
}

size_t engine::template_output_limit() const {
    return impl->limits_.template_output_limit;
}

void engine::add_untrusted_template_dir(const std::string& dir) {
    check_permission_mutation();
    auto& dirs = impl->untrusted_template_dirs_;
    if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) { dirs.push_back(dir); }
}

void engine::remove_untrusted_template_dir(const std::string& dir) {
    check_permission_mutation();
    auto& dirs = impl->untrusted_template_dirs_;
    dirs.erase(std::remove(dirs.begin(), dirs.end(), dir), dirs.end());
}

void engine::set_untrusted_template_dirs(std::vector<std::string> dirs) {
    check_permission_mutation();
    impl->untrusted_template_dirs_ = std::move(dirs);
}

const std::vector<std::string>& engine::untrusted_template_dirs() const {
    return impl->untrusted_template_dirs_;
}

void engine::untrusted_template_output_limit(size_t bytes) {
    check_permission_mutation();
    impl->limits_.untrusted_template_output_limit = bytes;
}

size_t engine::untrusted_template_output_limit() const {
    return impl->limits_.untrusted_template_output_limit;
}

void engine::untrusted_template_step_limit(size_t steps) {
    check_permission_mutation();
    impl->limits_.untrusted_template_step_limit = steps;
}

size_t engine::untrusted_template_step_limit() const {
    return impl->limits_.untrusted_template_step_limit;
}

checked_result<script_value> engine::run_template_unit(const std::string& unit, const std::string& source, std::vector<detail::source_stamp>& read, bool& unsettled) {
    std::string failure;
    read.clear();
    unsettled = false;
    // the files the unit's load reads are noted in a frame of its own, then join the import that is running (its closure)
    impl->import_frames_.emplace_back();
    const auto end_frame = [&](bool failed, bool never_settled) {
        implementation::import_frame frame = impl->end_import_frame();
        for (const auto& s : frame.files) { impl->note_closure_file(s.path, s.mtime != 0 || s.size != 0, s.mtime, s.size); }
        for (const auto& c : frame.children) { impl->note_import_child(c); }
        unsettled = never_settled;
        if (failed && !never_settled) { read = std::move(frame.files); }
    };
    try {
        script_value result = execute_source(source, instance_variables{}, unit);
        end_frame(false, false);
        return result;
    } catch (const parse_error& e) {
        failure = e.what();
        end_frame(true, false);
    } catch (const static_check_error& e) {
        failure = e.what();
        end_frame(true, false);
    } catch (const detail::source_unsettled& e) {
        failure = e.what();
        end_frame(true, true);
    } catch (...) {
        end_frame(false, false);
        throw;
    }
    return checked_result<script_value>(make_error_code(runtime_error_code::evaluation_failed), "{0}", park_error_text(failure));
}

bool engine::template_unit_current(const std::string& unit, const std::string& source) {
    return impl->find_cached_script(unit, source) != nullptr;   // a stale entry is a miss
}

detail::execution_limits& engine::execution_limits() noexcept {
    // While a parallel region's workers run, every charge site resolves to the calling
    // worker's own accounting through this ONE chokepoint.
    // Outside a region: a single never-taken null test on an allocation-path accessor.
    if (detail::parallel_engine_state* p = impl->parallel_.get()) [[unlikely]] {
        if (detail::parallel_region_table* region = p->active_region) {
            if (auto* worker_limits = region->find(std::this_thread::get_id())) {
                return *worker_limits;
            }
        }
    }
    return impl->limits_;
}

namespace {
    // engine::memory_cap's look at each hand-over of a builtin's work: a builtin that builds past the cap stops within a grain of work
    JAI_NOINLINE bool work_finds_memory_over(engine& a_engine, detail::execution_limits& a_limits) {
        execution_backend* backend = detail::engine_access::calling_backend(a_engine);
        return backend && backend->is_executing() && a_limits.memory_tripped();
    }
}

bool detail::charge_work(engine& a_engine, size_t a_units) {
    detail::execution_limits& limits = engine_access::execution_limits(a_engine);
    if (a_units < k_work_chunk - limits.work_units) [[likely]] {
        limits.work_units += static_cast<uint32_t>(a_units);
        return limits.memory_used > limits.memory_limit && work_finds_memory_over(a_engine, limits);
    }
    limits.work_units = 0;
    execution_backend* backend = engine_access::calling_backend(a_engine);
    return backend && backend->is_executing() && (limits.memory_tripped() || backend->budget_spent_now());
}

void detail::credit_host_ticks(execution_backend& a_backend, execution_limits& a_limits, uint64_t a_ticks) noexcept {
    a_limits.host_ticks_credited += a_ticks;
    a_backend.extend_execution_deadline(host_ticks_span(a_ticks));
}

detail::execution_limits* detail::host_call_limits(engine& a_engine, execution_backend*& a_backend) noexcept {
    a_backend = engine_access::calling_backend(a_engine);
    if (!a_backend || a_backend->execution_deadline() == std::chrono::steady_clock::time_point{}) { return nullptr; }
    return &engine_access::execution_limits(a_engine);
}

namespace {
    // Every binding marked jai::exclude_execution_time stores this one callable around its own
    struct time_excluded_call {
        script_function call;
        engine* eng;
        checked_result<script_value> operator()(const std::vector<script_value>& args) const {
            detail::host_call_time timed(*eng);
            return call(args);
        }
    };
}

script_function engine::time_excluded_function(script_function function) {
    return time_excluded_call{ std::move(function), this };
}

error_propagator detail::work_budget_error(engine& a_engine) noexcept {
    detail::execution_limits& limits = engine_access::execution_limits(a_engine);
    if (limits.memory_used > limits.memory_limit) { return raise_memory_cap(limits); }
    return raise_execution_budget(limits);
}

void detail::throw_work_budget(engine& a_engine) {
    detail::execution_limits& limits = engine_access::execution_limits(a_engine);
    if (limits.memory_used > limits.memory_limit) { throw_memory_cap(limits); }
    throw script_exception(std::string(raise_execution_budget(limits).static_msg));
}

detail::parallel_engine_state& engine::parallel_state() {
    if (!impl->parallel_) {
        impl->parallel_ = std::make_unique<detail::parallel_engine_state>();
    }
    return *impl->parallel_;
}

void engine::parallel_thread_count(size_t workers) {
    impl->parallel_thread_count_ = workers ? workers : automatic_parallel_thread_count();
}

void engine::parallel_spindown_us(size_t microseconds) {
    auto& state = parallel_state();
    state.spindown_us = microseconds;
    if (state.pool) { state.pool->spin_budget_ns(static_cast<int64_t>(microseconds) * 1000); }
}

size_t engine::parallel_spindown_us() const {
    return impl->parallel_ ? impl->parallel_->spindown_us : size_t(1000);
}

void engine::parallel_spinup_us(size_t microseconds) {
    parallel_state().spinup_us = microseconds;
}

size_t engine::parallel_spinup_us() const {
    return impl->parallel_ ? impl->parallel_->spinup_us : size_t(17000);
}

void engine::parallel_spinup() {
    if (parallel_region_active() || !impl->parallel_ || !impl->parallel_->pool || parallel_thread_count() < 2) { return; }
    detail::thread_pool_access::spinup(*impl->parallel_->pool, static_cast<int64_t>(impl->parallel_->spinup_us) * 1000);
}

size_t engine::parallel_thread_count() const {
    return impl->parallel_thread_count_;
}

const std::vector<size_t>& engine::last_parallel_chunk_bounds() const {
    static const std::vector<size_t> empty;
    return impl->parallel_ ? impl->parallel_->last_chunk_bounds : empty;
}

const std::vector<std::pair<uint64_t, detail::parallel_capture_kind>>& engine::last_parallel_captures() const {
    static const std::vector<std::pair<uint64_t, detail::parallel_capture_kind>> empty;
    return impl->parallel_ ? impl->parallel_->last_captures : empty;
}

// Per-worker copy of a registered callable: invoking the copy must bump no refcount the
// engine's stored values share, so the inner std::function is copied into fresh function
// values, and overload sets dispatch over a per-copy snapshot (findBestMatch returns a
// copy of the stored overload value — the snapshot makes those copies worker-private).
bool engine::host_result_binding(uint64_t symbol, const void* function, script_value_type& out) const {
    const auto it = impl->host_result_rows_.find(symbol);
    if (it == impl->host_result_rows_.end() || it->second.identity != function || it->second.result == script_value_type::jai_null_type) { return false; }
    out = it->second.result;
    return true;
}

void engine::add_host_direct(std::string_view name, size_t arity, host_direct_invoke invoke, const void* target) {
    if (!invoke || (arity > 8 && arity != host_direct_any_arity)) { return; }
    script_value* global = impl->global_environment_->get_value_ptr(impl->string_symbolizer_.intern(name));
    if (!global) { return; }
    add_host_direct(*global, arity, invoke, target);
}

void engine::add_host_direct(const script_value& function, size_t arity, host_direct_invoke invoke, const void* target) {
    if (!invoke || (arity > 8 && arity != host_direct_any_arity) || function.raw_storage_index() != script_value::TYPEID_FUNCTION) { return; }
    const void* identity = &function.unchecked_as_function();
    for (auto& row : impl->host_direct_rows_) {
        if (row.identity == identity) { row.invoke = invoke; row.target = target; row.arity = arity; return; }
    }
    host_direct_row& row = impl->host_direct_rows_.emplace_back();
    row.value = function;
    row.identity = &row.value.unchecked_as_function();
    row.invoke = invoke;
    row.target = target;
    row.arity = arity;
}

const engine::host_direct_row* engine::host_direct_for(const void* identity) const {
    for (const auto& row : impl->host_direct_rows_) {
        if (row.identity == identity) { return &row; }
    }
    return nullptr;
}

const uint64_t* engine::host_direct_generation() const {
    return &impl->host_direct_generation_;
}

script_value engine::make_parallel_host_function_copy(const std::string& name) {
    auto setIt = impl->overloadedFunctions.find(name);
    if (setIt != impl->overloadedFunctions.end()) {
        auto snapshot = std::make_shared<implementation::OverloadSet>();
        snapshot->set_conversion_registry(impl->conversions);
        snapshot->set_class_lookup(setIt->second.classes_by_type, setIt->second.classes_by_name);
        snapshot->overloads.reserve(setIt->second.overloads.size());
        for (auto overload : setIt->second.overloads) {   // copy, then re-mint the value
            script_function inner = overload.function.as_function();
            overload.function = script_value::make_function(std::move(inner), this);
            snapshot->overloads.push_back(std::move(overload));
        }
        uint64_t name_id = impl->string_symbolizer_.intern(name);
        script_function dispatcher = [snapshot, name_id, this](const std::vector<script_value>& given) -> checked_result<script_value> {
            // a worker's copy: a shared object passes as the worker's view of its C++ object
            std::vector<script_value> viewed;
            const bool borrowed = std::any_of(given.begin(), given.end(), [](const script_value& a) { return a.deref().parallel_object_borrow() != nullptr; });
            if (borrowed) {
                viewed = given;
                if (!detail::parallel_host_arguments(viewed)) { return detail::parallel_shared_host_refusal(name_id); }
            }
            const std::vector<script_value>& args = borrowed ? viewed : given;
            script_value bestMatch = snapshot->findBestMatch(args);
            if (bestMatch.is_null()) {
                return detail::overload_miss(make_error_code(runtime_error_code::argument_count_mismatch),
                    name_id, args.data(), args.size(), const_cast<engine*>(this));
            }
            const script_function& func = bestMatch.as_function();
            return func(args);
        };
        return script_value::make_function(std::move(dispatcher), this);
    }
    auto existing = impl->global_environment_->get(name);
    if (existing && existing.value().is_function()) {
        script_function inner = existing.value().as_function();
        return script_value::make_function(std::move(inner), this);
    }
    return script_value(std::monostate{}, this);
}

std::vector<engine::stack_frame> engine::last_stack_trace() const {
    return impl->backend ? impl->backend->last_stack_trace() : std::vector<stack_frame>{};
}

std::string engine::current_source_file() const {
    execution_backend* backend = calling_backend();   // a parallel region's chunk answers from its own frames
    return backend ? backend->current_source_file() : std::string();
}

std::string engine::root_source_file() const { return impl->root_source_file_; }

namespace {
    // Absolute, forward-slash, no trailing separator: the one spelling every location
    // builtin answers with
    std::string location_spelling(std::filesystem::path p) {
        std::error_code ec;
        std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        if (!ec && !canon.empty()) p = canon;
        std::string s = p.lexically_normal().generic_string();
        while (s.size() > 1 && s.back() == '/' && !(s.size() == 3 && s[1] == ':')) s.pop_back();
        return s;
    }
    std::string env_value(const char* name) {
#ifdef _MSC_VER
        char* v = nullptr;
        size_t n = 0;
        if (_dupenv_s(&v, &n, name) != 0 || !v) { return std::string(); }
        std::string out(v);
        std::free(v);
        return out;
#else
        const char* v = std::getenv(name);
        return v && *v ? std::string(v) : std::string();
#endif
    }
    std::string home_directory() {
        std::string h = env_value("HOME");
#ifdef _WIN32
        if (h.empty()) h = env_value("USERPROFILE");
#endif
        return h;
    }
    std::string default_app_data_dir(const std::string& app) {
        namespace fs = std::filesystem;
#ifdef _WIN32
        std::string local = env_value("LOCALAPPDATA");
        if (local.empty()) local = env_value("APPDATA");
        return location_spelling((local.empty() ? fs::path(home_directory()) : fs::path(local)) / app);
#elif defined(__APPLE__)
        return location_spelling(fs::path(home_directory()) / "Library" / "Application Support" / app);
#else
        std::string xdg = env_value("XDG_DATA_HOME");
        return location_spelling((xdg.empty() ? fs::path(home_directory()) / ".local" / "share" : fs::path(xdg)) / app);
#endif
    }
    std::string default_app_cache_dir(const std::string& app) {
        namespace fs = std::filesystem;
#ifdef _WIN32
        return location_spelling(fs::path(default_app_data_dir(app)) / "cache");
#elif defined(__APPLE__)
        return location_spelling(fs::path(home_directory()) / "Library" / "Caches" / app);
#else
        std::string xdg = env_value("XDG_CACHE_HOME");
        return location_spelling((xdg.empty() ? fs::path(home_directory()) / ".cache" : fs::path(xdg)) / app);
#endif
    }
    std::string working_directory() {
        std::error_code ec;
        return location_spelling(std::filesystem::current_path(ec));
    }
}

std::string engine::executable_path() {
#ifdef _WIN32
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) { buf.resize(n); break; }
        buf.resize(buf.size() * 2);
    }
    return std::filesystem::path(buf).generic_string();
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    buf.resize(std::char_traits<char>::length(buf.c_str()));
    return buf;
#else
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    return std::string(buf);
#endif
}

void engine::app_directory_resolvers(std::function<std::string(const std::string&)> data,
                                     std::function<std::string(const std::string&)> cache) {
    impl->app_data_resolver = std::move(data);
    impl->app_cache_resolver = std::move(cache);
}

std::string engine::app_data_dir(const std::string& app) const {
    auto allowed = require_permission(permissions::filesystem);
    if (!allowed) { throw runtime_error(std::string(allowed.message())); }
    if (!impl->app_data_resolver) { return default_app_data_dir(app); }
    if (!parallel_region_active()) { return impl->app_data_resolver(app); }
    refuse_in_strict_region("the host's app directory resolver");
    std::lock_guard<std::mutex> held(impl->app_resolver_lock);
    return impl->app_data_resolver(app);
}

std::string engine::app_cache_dir(const std::string& app) const {
    auto allowed = require_permission(permissions::filesystem);
    if (!allowed) { throw runtime_error(std::string(allowed.message())); }
    if (!impl->app_cache_resolver) { return default_app_cache_dir(app); }
    if (!parallel_region_active()) { return impl->app_cache_resolver(app); }
    refuse_in_strict_region("the host's app directory resolver");
    std::lock_guard<std::mutex> held(impl->app_resolver_lock);
    return impl->app_cache_resolver(app);
}

void engine::file_stamp_source(file_stamp_reading source) {
    impl->file_stamp_source = std::move(source);
}

void engine::source_file_observer(source_file_observing observer) {
    impl->source_file_observer = std::move(observer);
}

void engine::http_transport(std::shared_ptr<jai::http_transport> transport) {
    impl->http_transport = std::move(transport);
}

const std::shared_ptr<jai::http_transport>& engine::http_transport() const noexcept {
    return impl->http_transport;
}

engine_time engine::time() {
    return engine_time(*this);
}

void engine_time::source(clock_reading monotonic, clock_reading wall, clock_sleep sleep) {
    auto& impl = owner_->impl;
    impl->monotonic_clock = std::move(monotonic);
    impl->wall_clock = std::move(wall);
    impl->sleep_clock = std::move(sleep);
    impl->stamped_generation = UINT64_MAX;   // an entry stamp from the previous source means nothing on this one
}

std::chrono::nanoseconds engine_time::monotonic_now() {
    auto& impl = owner_->impl;
    if (impl->monotonic_clock) { return impl->monotonic_clock(); }
    const auto now = std::chrono::steady_clock::now();
    if (!owner_->parallel_region_active()) { impl->limits_.note_clock_sample(now); }
    return now.time_since_epoch();
}

std::chrono::nanoseconds engine_time::wall_now() {
    auto& impl = owner_->impl;
    return impl->wall_clock ? impl->wall_clock()
                            : std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch());
}

void engine_time::sleep_for(std::chrono::nanoseconds duration) {
    auto& impl = owner_->impl;
    if (impl->sleep_clock) { impl->sleep_clock(duration); }
    // with a debugger, the sleep is a debug sync point: a frame loop paced by sleeps takes an attach, breakpoints and a pause at once
    else if (impl->debugger_ && !owner_->parallel_region_active()) { impl->debugger_->sleep_for(duration); }
    else if (duration.count() > 0) { std::this_thread::sleep_for(duration); }
    if (!impl->monotonic_clock && !owner_->parallel_region_active()) { impl->limits_.note_clock_sample(std::chrono::steady_clock::now()); }
}

double engine::engine_elapsed() {
    const auto origin = impl->monotonic_clock ? std::chrono::nanoseconds{} : impl->system_origin;
    return std::chrono::duration<double>(time().monotonic_now() - origin).count();
}

double engine::execute_elapsed() {
    const auto now = time().monotonic_now();
    if (impl->stamped_generation != impl->entry_generation) {   // an entry that began before any loaded program named execute_elapsed counts from here
        impl->entry_stamps = true;
        impl->entry_start = now;
        impl->stamped_generation = impl->entry_generation;
    }
    return std::chrono::duration<double>(now - impl->entry_start).count();
}

uint64_t engine::host_entry_generation() const noexcept { return impl->entry_generation; }

bool engine::unit_rerun(unit_stamp unit) const {
    auto it = impl->unit_runs_.find(unit.id);
    return it != impl->unit_runs_.end() && it->second.first != unit.seq;
}

checked_result<script_value> engine::checked_host_entry(host_entry_body run, void* context, bool host_call) {
    execution_backend* backend = calling_backend();
    if (!backend) {
        return checked_result<script_value>(make_error_code(runtime_error_code::engine_destroyed), "Engine backend unavailable");
    }
    // A conversion, copy or destructor can run script while an archive is restoring its fields.
    std::optional<load_callout> callout;
    if (restoring_data() && !parallel_region_active_) [[unlikely]] { callout.emplace(this); }
    // Mid-script host callbacks keep the latched unwinding flag: the calling script's catch must still see the thrown VALUE
    if (backend->is_executing() || backend->is_unwinding()) {
        run_pin pin(host_call ? this : nullptr);
        return run(*backend, context);
    }
    if (impl->bindings_unsettled_) [[unlikely]] {
        try {
            settle_bindings();
        } catch (const std::exception& e) {
            return checked_result<script_value>(make_error_code(runtime_error_code::evaluation_failed), "{0}", park_error_text(e.what()));
        }
    }
    note_host_entry();
    debug_execution_scope executing(*this);
    backend->begin_host_call();
    const auto failure = [&](const char* text) {
        backend->prepare_for_execution();
        return checked_result<script_value>(make_error_code(runtime_error_code::evaluation_failed), "{0}", park_error_text(text));
    };
    try {
        auto result = run(*backend, context);
        if (result.has_value() && backend->is_unwinding()) [[unlikely]] {   // an uncaught script throw: its text, as execute() throws it
            return failure(without_category_suffix(backend->get_current_exception()).what());
        }
        if (result.has_value() && backend->budget_overrun_at_return()) [[unlikely]] { return detail::raise_execution_budget(impl->limits_); }
        backend->end_host_entry();
        return result;
    } catch (const std::exception& e) {   // a nested run's failure (an import that is missing or fails its check) leaves as an exception
        return failure(e.what());
    }
}

void engine::note_host_entry() {
    enter_on_this_thread();
    impl->entry_generation = ++impl->entry_generations_issued;
    if (impl->entry_stamps) {
        impl->entry_start = time().monotonic_now();
        impl->stamped_generation = impl->entry_generation;
    }
}

bool engine::debug_enter_execution() noexcept {
#ifndef NDEBUG
    std::thread::id idle{};
    if (impl->debug_execution_thread_.compare_exchange_strong(idle, std::this_thread::get_id())) { return true; }
    assert(debug_releases_here() && "an engine runs on one thread at a time: it is executing on another thread");
#endif
    return false;
}

void engine::debug_leave_execution() noexcept {
#ifndef NDEBUG
    impl->debug_execution_thread_.store(std::thread::id{});
#endif
}

bool engine::debug_releases_here() const noexcept {
#ifndef NDEBUG
    const std::thread::id running = impl->debug_execution_thread_.load();
    const std::thread::id here = std::this_thread::get_id();
    if (running == std::thread::id{} || running == here) { return true; }
    const detail::parallel_region_table* region = impl->parallel_ ? impl->parallel_->active_region : nullptr;
    return region && region->find_entry(here);
#else
    return true;
#endif
}

void engine::note_execute_elapsed_use() {
    impl->entry_stamps = true;
}

detail::run_registry& engine::run_registry() { return impl->runs; }

void engine::debug_sync_point() {
    if (impl->debugger_ && !parallel_region_active()) [[unlikely]] { impl->debugger_->service(); }
}

const debug::controller* engine::constructed_debugger() const noexcept {
    return impl->debugger_.get();
}

bool engine::sleep_callee(const void* function) const noexcept {
    return function && function == impl->runs.sleep_identity;
}

void engine::add_format_literal(std::string_view name, script_function literal, host_direct_invoke invoke, const void* target) {
    const script_value* global = impl->global_environment_->get_value_ptr(impl->string_symbolizer_.intern(name));
    if (!global || global->raw_storage_index() != script_value::TYPEID_FUNCTION) { return; }
    const void* identity = &global->unchecked_as_function();
    format_literal_row* row = nullptr;
    for (auto& existing : impl->format_literal_rows_) {
        if (existing.identity == identity) { row = &existing; }
    }
    if (!row) {
        row = &impl->format_literal_rows_.emplace_back();
        row->function = *global;
        row->identity = &row->function.unchecked_as_function();
    }
    row->literal = script_value::make_function(variadic_by_value(std::move(literal)), this);
    row->invoke = invoke;
    row->target = target;
}

const engine::format_literal_row* engine::format_literal_for(const void* function) const noexcept {
    for (const auto& row : impl->format_literal_rows_) {
        if (row.identity == function) { return &row; }
    }
    const detail::parallel_region_table* region = parallel_region_active_ && impl->parallel_ ? impl->parallel_->active_region : nullptr;
    const detail::parallel_region_table::entry* here = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
    if (here && here->format_aliases) {
        for (const auto& alias : *here->format_aliases) {
            if (alias.copy == function) { return static_cast<const format_literal_row*>(alias.row); }
        }
    }
    return nullptr;
}

void engine::swap_run_entry_state(detail::run_entry_state& s) noexcept {
    using std::swap;
    auto& m = *impl;
    swap(m.entry_generation, s.entry_generation);
    swap(m.entry_start, s.entry_start);
    swap(m.stamped_generation, s.stamped_generation);
    const unit_stamp unit = m.string_symbolizer_.current_unit();
    m.string_symbolizer_.set_current_unit(s.unit);
    s.unit = unit;
    swap(load_depth_, s.load_depth);
    swap(load_boundary_, s.load_boundary);
    swap(typed_load_who_, s.typed_load_who);
    swap(deferred_post_loads_, s.deferred_post_loads);
    detail::execution_limits& l = m.limits_;
    swap(l.terminal_error, s.terminal_error);
    swap(l.cleanup_armed, s.cleanup_armed);
    swap(l.cleanup_spent, s.cleanup_spent);
    swap(l.steps_taken, s.steps_taken);
    swap(l.vm_depth_gate, s.vm_depth_gate);
    l.memory_used = l.memory_used - std::min(l.memory_used, l.vm_frame_bytes) + s.vm_frame_bytes;   // the count is the engine's: only the frames are the run's
    swap(l.vm_frame_bytes, s.vm_frame_bytes);
    swap(l.memory_raises, s.memory_raises);
    swap(l.import_pass_open, s.import_pass_open);
    if (m.debugger_) { m.debugger_->swap_step_state(s.step_mode, s.step_base_depth, s.stop_depth); }
}

void engine::register_location_builtins() {
    add_function("root_script_path", [this]() -> std::string {
        std::string root = root_source_file();
        if (root.empty() || root == "<script>") return {};
        std::error_code ec;
        return location_spelling(std::filesystem::absolute(root, ec));
    }, permissions::filesystem);
    add_function("root_script_dir", [this]() -> std::string {
        std::string root = root_source_file();
        if (root.empty() || root == "<script>") return working_directory();
        std::error_code ec;
        return location_spelling(std::filesystem::absolute(root, ec).parent_path());
    }, permissions::filesystem);
    add_function("current_script_path", [this]() -> std::string {
        std::string cur = current_source_file();
        if (cur.empty() || cur == "<script>") cur = root_source_file();
        if (cur.empty() || cur == "<script>") return {};
        std::error_code ec;
        return location_spelling(std::filesystem::absolute(cur, ec));
    }, permissions::filesystem);
    add_function("current_script_dir", [this]() -> std::string {
        std::string cur = current_source_file();
        if (cur.empty() || cur == "<script>") cur = root_source_file();
        if (cur.empty() || cur == "<script>") return working_directory();
        std::error_code ec;
        return location_spelling(std::filesystem::absolute(cur, ec).parent_path());
    }, permissions::filesystem);
    // resolve_path(name): the file import would load for `name` asked from the calling file,
    // "" when no rung of the ladder has it (the calling file's folder, the include paths in
    // order, the working directory; an absolute name stands or falls as given)
    register_overload_impl("resolve_path", 1, guard_function(
        [this](const std::vector<script_value>& args) -> checked_result<script_value> {
            if (args.size() != 1) {
                return detail::bound_arity_error(this, 1, args.size());
            }
            auto name = args[0].checked_as<std::string>();
            if (!name) { return name.error_value(); }
            auto result = resolve_include_path(name.value(), this);
            if (!result) {
                if (result.error() == make_error_code(runtime_error_code::file_not_found)) {
                    return script_value(std::string(), this);
                }
                return result.error_value();
            }
            return script_value(location_spelling(result.value()), this);
        }, permissions::filesystem), {param_type_info(script_value_type::jai_string_type)}, false, {});
    add_function("executable_path", []() -> std::string { return location_spelling(executable_path()); }, permissions::filesystem);
    auto executable_dir = []() -> std::string {
        std::string exe = executable_path();
        return exe.empty() ? working_directory() : location_spelling(std::filesystem::path(exe).parent_path());
    };
    add_function("executable_dir", executable_dir, permissions::filesystem);
    add_function("bin_dir", executable_dir, permissions::filesystem);
    add_function("working_dir", []() -> std::string { return working_directory(); }, permissions::filesystem);
    add_function("parent_dir", [](const std::string& path) -> std::string {
        std::filesystem::path p = std::filesystem::path(path).lexically_normal();
        if (p.filename().empty()) p = p.parent_path();
        return location_spelling(p.parent_path());
    }, permissions::filesystem);
    add_function("file_name", [](const std::string& path) -> std::string {
        return std::filesystem::path(path).filename().generic_string();
    }, permissions::filesystem);
    // file::data(path): a file's or folder's metadata, found by the resolve_path ladder; null when nothing is there
    register_overload_impl("file::data", 1, guard_function(
        [this](const std::vector<script_value>& args) -> checked_result<script_value> {
            if (args.size() != 1) {
                return detail::bound_arity_error(this, 1, args.size());
            }
            auto name = args[0].checked_as<std::string>();
            if (!name) { return name.error_value(); }
            auto resolved = resolve_include_path(name.value(), this);
            if (!resolved) {
                if (resolved.error() == make_error_code(runtime_error_code::file_not_found)) { return script_value(std::monostate{}, this); }
                return resolved.error_value();
            }
            implementation::entry_stat st;
            if (!implementation::stat_entry(resolved.value(), st)) { return script_value(std::monostate{}, this); }
            const std::filesystem::path p(resolved.value());
            auto data = script_value::make_map(get_type_info_string(), nullptr, this);
            auto& m = const_cast<script_map&>(data.as_map());
            m[script_value(std::string("path"), this)] = script_value(location_spelling(p), this);
            m[script_value(std::string("filename"), this)] = script_value(p.filename().generic_string(), this);
            m[script_value(std::string("extension"), this)] = script_value(st.is_directory ? std::string() : p.extension().generic_string(), this);
            m[script_value(std::string("created"), this)] = st.has_created ? script_value(static_cast<script_int>(st.created_ms), this) : script_value(std::monostate{}, this);
            m[script_value(std::string("modified"), this)] = script_value(static_cast<script_int>(st.modified_ms), this);
            m[script_value(std::string("size"), this)] = script_value(static_cast<script_int>(st.size), this);
            m[script_value(std::string("is_directory"), this)] = script_value(st.is_directory, this);
            return data;
        }, permissions::filesystem), {param_type_info(script_value_type::jai_string_type)}, false, {});
    // import_recheck_interval(seconds) sets the import re-check window, import_recheck_interval() reads it (not a file operation)
    add_variadic_function("import_recheck_interval", [this](const std::vector<script_value>& args) -> checked_result<script_value> {
        if (args.empty()) { return script_value(import_recheck_interval(), this); }
        const script_value& v = args[0].deref();
        if (args.size() != 1 || !(v.is_int() || v.is_float())) {
            return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "import_recheck_interval() takes no argument or one number of seconds");
        }
        const double seconds = v.is_int() ? static_cast<double>(v.unchecked_as_int()) : v.unchecked_as_float();
        if (!(seconds >= 0.0) || seconds > 1.0e9) {
            return checked_result<script_value>(make_error_code(runtime_error_code::invalid_operation), "import_recheck_interval() takes 0 to 1e9 seconds");
        }
        import_recheck_interval(seconds);
        return script_value(std::monostate{}, this);
    });
    add_function("app_data_dir", [this](const std::string& app) -> std::string { return app_data_dir(app); }, permissions::filesystem);
    add_function("app_cache_dir", [this](const std::string& app) -> std::string { return app_cache_dir(app); }, permissions::filesystem);
    // the import settings are the engine's; resolve_path, file::data and the app folders read (a region's threads call a host resolver one at a time)
    serial_function("import_recheck_interval");
}

std::string engine::format_stack_trace() const {
    return impl->backend ? impl->backend->format_stack_trace() : std::string();
}

void engine::set_script_error_handler(std::function<void(const std::string&)> a_handler) {
    impl->script_error_handler = std::move(a_handler);
}

void engine::report_script_error(const std::string& a_message, std::error_code a_code) {
    std::string message = a_message;
    if (message.empty()) {
        message = a_code
            ? std::string("script error (") + a_code.category().name() + ": " + a_code.message() + ", no message)"
            : std::string("script error (no message)");
    }
    if (detail::engine_access::parallel_region_active(*this)) [[unlikely]] {
        // a parallel chunk's report waits for the join, which gives the host every chunk's in element order on its own thread
        const detail::parallel_region_table* region = detail::engine_access::parallel_state(*this).active_region;
        const detail::parallel_region_table::entry* chunk = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
        if (chunk && chunk->deferred_reports) {
            chunk->deferred_reports->push_back(detail::deferred_report{ chunk->element(), a_code, std::move(message) });
            return;
        }
    }
    std::string trace = format_stack_trace();
    if (!trace.empty()) {
        message += "\n" + trace;
    }
    if (impl->script_error_handler) {
        impl->script_error_handler(message);
    } else {
        std::cerr << "[jaiscript] " << message << std::endl;
    }
}

void class_definition::run_migrate_hook(script_value instance_value, const script_value& hook, engine* engine_ref,
                                         const std::function<void()>& discard_unwinding) {
    std::string failure;
    std::error_code code;
    try {
        std::vector<script_value> args{std::move(instance_value)};
        auto ran = hook.as_function()(args);
        execution_backend* backend = engine_ref ? detail::engine_access::get_execution_backend(*engine_ref) : nullptr;
        if (backend && backend->is_unwinding()) {   // a script throw latches on the running backend: it belongs to this hook alone
            failure = backend->get_current_exception().what();
            if (discard_unwinding) { discard_unwinding(); }
        } else if (ran) {
            return;
        } else {
            code = ran.error();
            if (engine_ref) { failure = format_error(ran, *detail::engine_access::get_symbolizer(*engine_ref)); }
        }
    } catch (const std::exception& e) {
        failure = e.what();
    } catch (...) {
        failure = "unknown error";
    }
    if (engine_ref) { detail::engine_access::report_script_error(*engine_ref, name_ + "::hot_reload_migrate failed: " + failure, code); }
}

std::type_index engine_context_type_index() noexcept {
    return std::type_index(typeid(engine));
}

void engine::set_script_warning_handler(std::function<void(const std::string&)> a_handler) {
    impl->script_warning_handler = std::move(a_handler);
}

void engine::report_script_warning(const std::string& a_message) {
    if (impl->script_warning_handler) {
        impl->script_warning_handler(a_message);
    } else {
        std::cerr << "[jaiscript] warning: " << a_message << std::endl;
    }
}

detail::kept_function_call::kept_function_call(const held_value& a_function) : engine_(a_function.valid() ? a_function.get_engine() : nullptr) {
    // the engine's teardown released the function: a callback the host kept past it never reaches the dead engine
    if (!engine_) { throw runtime_error("Cannot call a script function after its engine was destroyed"); }
    function_ = &a_function.deref();
    if (!engine_access::parallel_region_active(*engine_)) {   // a region's threads count nothing they share, and the region holds it
        hold_ = *function_;
        function_ = &hold_;
    }
    engine_access::pin_run(*engine_);
    execution_backend* const backend = engine_access::calling_backend(*engine_);
    // no script runs: nothing to shelve, and a script function's own entry arms the budget
    if (backend && (backend->is_executing() || !function_->unchecked_function_node().script)) {
        backend->push_external_call_scope();
        shelved_ = true;
    }
}

detail::kept_function_call::~kept_function_call() {
    if (shelved_) { engine_access::calling_backend(*engine_)->pop_external_call_scope(); }
    engine_access::unpin_run(*engine_);
}

script_value detail::kept_function_call::operator()(script_value* args, size_t count) const {
    const auto* const script = function_->unchecked_function_node().script;
    struct call { const script_callable* payload; script_value* args; size_t count; } c{script ? &script->payload : nullptr, args, count};
    auto result = script && script->eng && script->payload.kind != script_callable::kind_type::bound_method
        ? engine_access::checked_host_entry(*script->eng, [](execution_backend& be, void* ctx) {
              auto* cc = static_cast<call*>(ctx);
              return be.call_from_host(*cc->payload, cc->args, cc->count);
          }, &c)
        : function_->unchecked_as_function()(std::vector<script_value>(args, args + count));
    throw_script_callback_failure(engine_, result);
    return std::move(result.value());
}

void engine::push_external_call_scope() {
    pin_run();
    calling_backend()->push_external_call_scope();   // a callback a parallel chunk's host call runs shelves on the chunk's backend
}

void engine::pop_external_call_scope() {
    calling_backend()->pop_external_call_scope();
    unpin_run();
}

conversions::conversion_manager engine::get_conversion_manager() {
    return conversions::conversion_manager(impl->conversions, this);
}

// Include/Import path management
void engine::include_paths(const std::vector<std::string>& paths) {
    impl->include_paths = paths;
    impl->resolution_memo_.clear();
    ++impl->import_generation_;
}

void engine::add_include_path(const std::string& path) {
    impl->include_paths.push_back(path);
    impl->resolution_memo_.clear();
    ++impl->import_generation_;
}

void engine::clear_include_paths() {
    impl->include_paths.clear();
    impl->resolution_memo_.clear();
    ++impl->import_generation_;
}

void engine::import_recheck_interval(double seconds) {
    if (!(seconds >= 0.0) || seconds > 1.0e9) { throw runtime_error("import_recheck_interval must be between 0 and 1e9 seconds"); }
    impl->import_recheck_seconds_ = seconds;
    impl->import_recheck_ticks_ = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds)).count();
    impl->limits_.import_pass_open = false;   // the next import reached opens a pass under the new window
    impl->limits_.import_window_until = 0;
}

double engine::import_recheck_interval() const {
    return impl->import_recheck_seconds_;
}

namespace {
    uint64_t import_path_hash(const std::string& path) noexcept {
        uint64_t h = 1469598103934665603ull;
        for (const unsigned char c : path) { h = (h ^ c) * 1099511628211ull; }
        return h;
    }
    bool import_hash_seen(const std::vector<uint64_t>& seen, uint64_t h) noexcept {
        for (const uint64_t s : seen) { if (s == h) { return true; } }
        return false;
    }
}

bool engine::import_skips(const import_site& site) noexcept {
    const detail::execution_limits& limits = impl->limits_;
    return !limits.import_pass_open && site.seen_generation == impl->import_generation_ && limits.sampled_now < limits.import_window_until &&
           impl->import_behavior != import_behavior::always && impl->permissions_.contains(detail::permission_id(permissions::filesystem)) &&
           impl->import_frames_.empty();   // a module's run records every import it reaches (its tree)
}

bool engine::import_skips(const import_site& site, const script_value* const* args, size_t count) {
    const detail::execution_limits& limits = impl->limits_;
    if (limits.import_pass_open || site.seen_paths_generation != impl->import_generation_ || limits.sampled_now >= limits.import_window_until ||
        impl->import_behavior == import_behavior::always || !impl->permissions_.contains(detail::permission_id(permissions::filesystem)) ||
        !impl->import_frames_.empty()) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {   // the paths hash straight off the argument values: a skip copies nothing
        const script_value& v = args[i]->deref();
        if (const std::string* text = v.text_bytes()) {
            if (!import_hash_seen(site.seen_paths, import_path_hash(*text))) { return false; }
            continue;
        }
        if (!v.is_array()) { return false; }
        bool seen = true;
        v.unchecked_array_node()->for_each(this, [&](const script_value& element) {
            const std::string* text = seen ? element.deref().text_bytes() : nullptr;
            seen = text && import_hash_seen(site.seen_paths, import_path_hash(*text));
        });
        if (!seen) { return false; }
    }
    return true;
}

uint64_t engine::import_stat_count() const noexcept {
    return impl->import_stats_;
}

uint64_t engine::source_read_count() const noexcept {
    return impl->source_reads_;
}

uint64_t engine::check_walk_count() const noexcept {
    return impl->check_walks_;
}

uint64_t engine::clock_sample_count() const noexcept {
    return impl->limits_.clock_samples;
}

script_value engine::make_caught_error(const script_value& thrown_in, bool by_throw, const source_location* throw_site,
                                       const std::vector<stack_frame>& trace, const char* thrown_text, error_kind kind) {
    return make_caught_error(thrown_in, by_throw, throw_site, std::vector<stack_frame>(trace), thrown_text, kind);
}

namespace {
    // the node a caught value's place and stack are keyed on (null: a value with none, which carries no place)
    const void* caught_node(const script_value& v) noexcept {
        switch (v.raw_storage_index()) {
            case script_value::TYPEID_STRING: return &v.unchecked_as_string();
            case script_value::TYPEID_ARRAY: return v.unchecked_get_array_storage().get();
            case script_value::TYPEID_MAP: return v.unchecked_get_map_storage().get();
            case script_value::TYPEID_OBJECT: {
                const auto* holder = v.peek_object_holder();
                return holder && holder->is_instance() ? static_cast<const void*>(&*holder->unchecked_instance()) : nullptr;
            }
            default: return nullptr;
        }
    }
}

script_value engine::make_caught_error(const script_value& thrown_in, bool by_throw, const source_location* throw_site,
                                       std::vector<stack_frame>&& trace, const char* thrown_text, error_kind kind) {
    const script_value& thrown = thrown_in.deref();
    const bool text = !by_throw || thrown.raw_storage_index() == script_value::TYPEID_STRING;
    // a throw binds the thrown value; a string and a run-time error bind a string of their own, the node the entry keys on
    script_value caught = text ? script_value(thrown.raw_storage_index() == script_value::TYPEID_STRING ? thrown.unchecked_as_string()
                                                  : thrown_text ? std::string(thrown_text) : thrown.to_string(), this)
                               : script_value(thrown);
    const size_t held = caught.raw_storage_index();
    if (!by_throw) {
        caught.set_type_info(type_info_ptr{impl->type_info_error_[static_cast<unsigned>(kind)]});   // dynamic, and an error of its kind
    } else if (text || held == script_value::TYPEID_NULL || held == script_value::TYPEID_INT || held == script_value::TYPEID_FLOAT ||
               held == script_value::TYPEID_BOOL || held == script_value::TYPEID_CHAR) {
        // the catch variable is a dynamic local: its value takes the stamp a var declaration gives it (an enum's value stays its enum's,
        // which a typed clause tests)
        detail::var_stamp(caught, type_info_ptr{get_type_info_any()}, this);
    }
    if (parallel_region_active()) { return caught; }
    const void* node = caught_node(caught);
    if (!node) { return caught; }
    auto& table = impl->caught_errors_;
    if (table.size() >= impl->caught_errors_sweep_at_) {
        for (auto it = table.begin(); it != table.end();) {
            it = !it->second.text.is_null() && it->second.text.unchecked_string_handle().unique() ? table.erase(it) : std::next(it);
        }
        impl->caught_errors_sweep_at_ = std::max<size_t>(32, table.size() * 2);
    }
    implementation::caught_error info{text ? caught : script_value(std::monostate{}, this), {}, 1, !by_throw, kind, false, {}, 0, 0, std::move(trace),
                                      script_value(std::monostate{}, this)};
    if (throw_site && throw_site->line > 0) {
        info.has_site = true;
        info.site_file = throw_site->filename;
        info.site_line = throw_site->line;
        info.site_column = throw_site->column;
    }
    if (by_throw) { info.value = thrown; }
    if (!text) {
        info.message = thrown_text ? std::string(thrown_text) : thrown.to_string();
        if (auto held = table.find(node); held != table.end()) { info.handlers = held->second.handlers + 1; }
    }
    table.erase(node);
    table.emplace(node, std::move(info));
    return caught;
}

std::vector<stack_frame> engine::caught_error_trace(const script_value& caught) const {
    const void* node = impl->caught_errors_.empty() ? nullptr : caught_node(caught.deref());
    const auto it = node ? impl->caught_errors_.find(node) : impl->caught_errors_.end();
    return it == impl->caught_errors_.end() ? std::vector<stack_frame>{} : it->second.trace;
}

void engine::end_caught_error(const script_value& caught) noexcept {
    try {
        auto& table = impl->caught_errors_;
        if (table.empty()) { return; }
        const void* node = caught_node(caught);
        auto it = node ? table.find(node) : table.end();
        if (it == table.end()) { return; }
        if (it->second.text.is_null()) {
            if (it->second.handlers > 1) { --it->second.handlers; return; }
        } else if (it->second.text.unchecked_string_handle().use_count() > 2) {
            return;   // a copy outlives the handler: it keeps the value
        }
        script_value dying = std::move(it->second.value);
        table.erase(it);
    } catch (...) {}
}

void engine::release_suspended_values(script_value* values, size_t count) noexcept {
    for (size_t i = count; i-- > 0;) {
        script_value dying = std::move(values[i]);
        if (!impl->caught_errors_.empty()) { end_caught_error(dying); }
    }
}

// the kind a caught run-time error's own type names (-1: the value carries none)
int engine::caught_error_tag(const script_value& v) const noexcept {
    const type_info* declared = v.get_type_info().get();
    for (unsigned k = 0; k < k_error_kind_count; ++k) {
        if (declared == impl->type_info_error_[k]) { return static_cast<int>(k); }
    }
    return -1;
}

bool engine::is_caught_runtime_error(const script_value& value) const noexcept {
    const script_value& v = value.deref();
    if (v.raw_storage_index() != script_value::TYPEID_STRING) { return false; }
    if (caught_error_tag(v) >= 0) { return true; }
    // a copy in another dynamic variable is the error still; in a string variable it is its message
    const auto declared = v.get_type_info();
    if (impl->caught_errors_.empty() || (declared && declared->base_type != script_value_type::jai_any_type)) { return false; }
    auto it = impl->caught_errors_.find(&v.unchecked_as_string());
    return it != impl->caught_errors_.end() && it->second.runtime;
}

bool engine::catch_admits(const std::vector<std::string>& clause_types, const script_value* thrown) const {
    for (const std::string& type_name : clause_types) {
        if (thrown ? clause_takes_thrown(thrown->deref(), type_name) : type_name == "error") { return true; }
    }
    return false;
}

bool engine::catch_clause_takes(const script_value& value, const std::string& type_name) const {
    const script_value& v = value.deref();
    const bool runtime = is_caught_runtime_error(v);
    return type_name == "error" ? runtime : !runtime && clause_takes_thrown(v, type_name);
}

// Whether a slot of this type takes the value and all it holds, as deep as the type goes, asked with nothing converted: a catch clause
// passes over what its variable would refuse
static bool slot_takes_contents(const script_value& held, const type_info_ptr& declared, engine* eng) {
    const script_value& value = held.deref();
    if (!declared || declared->base_type == script_value_type::jai_any_type || value.type_info_raw() == declared.get()) { return true; }
    if (declared->base_type == script_value_type::jai_array_type && value.raw_storage_index() == script_value::TYPEID_ARRAY) {
        const script_array& elements = *value.unchecked_get_array_storage();
        for (size_t i = 0; i < elements.size(); ++i) {
            if (!slot_takes_contents(elements.get(i, eng), declared->element_type(), eng)) { return false; }
        }
        return true;
    }
    if (declared->base_type == script_value_type::jai_map_type && value.raw_storage_index() == script_value::TYPEID_MAP) {
        const type_info_ptr key_type = declared->key_type();
        const bool key_open = !key_type || key_type->base_type == script_value_type::jai_any_type;
        for (const auto& entry : value.unchecked_as_map()) {
            if ((!key_open && !detail::map_key_admits(entry.first.deref(), *key_type, eng)) || !slot_takes_contents(entry.second, declared->value_type(), eng)) { return false; }
        }
        return true;
    }
    return detail::container_element_compatible(value, declared, eng) &&
           (declared->base_type != script_value_type::jai_shared_ptr_type || detail::value_for_handle_slot(value).empty());
}

// a clause's type against a value a script threw
bool engine::clause_takes_thrown(const script_value& v, const std::string& type_name) const {
    const auto container = [&](std::string_view kind) {
        return type_name.size() >= kind.size() && type_name.compare(0, kind.size(), kind) == 0 &&
               (type_name.size() == kind.size() || type_name[kind.size()] == '<');
    };
    auto* self = const_cast<engine*>(this);
    const auto clause_type = [&]() {
        const auto id = impl->string_symbolizer_.find(type_name);
        return id ? self->get_type_info_by_id(*id) : nullptr;
    };
    const auto held_as_declared = [&]() {   // a variable of the clause's type holds the value as it is
        type_info* wanted = clause_type();
        if (!wanted || wanted->base_type != v.type()) { return false; }
        if (v.type_info_raw() == wanted) { return true; }
        const auto taken = detail::convert_for_typed_slot_core(v, wanted, self);
        return taken && (taken.value().v == detail::slot_conversion::identity || taken.value().v == detail::slot_conversion::identity_exact);
    };
    switch (v.type()) {
        case script_value_type::jai_null_type: return type_name == "null";
        case script_value_type::jai_bool_type: return type_name == "bool";
        case script_value_type::jai_int_type: {
            const type_info* tag = v.type_info_raw();   // an enum's value is caught as its enum, as C++ catches by exact type
            return tag && tag->is_enum ? type_name == tag->type_name : type_name == "int";
        }
        case script_value_type::jai_float_type: return type_name == "float";
        case script_value_type::jai_char_type: return type_name == "char";
        case script_value_type::jai_string_type: return type_name == "string";
        case script_value_type::jai_utf8_string_type: return type_name == "utf8_string";
        case script_value_type::jai_array_type: return container("array") && slot_takes_contents(v, type_info_ptr{clause_type()}, self);
        case script_value_type::jai_map_type: return container("map") && slot_takes_contents(v, type_info_ptr{clause_type()}, self);
        case script_value_type::jai_object_type:
        case script_value_type::jai_shared_ptr_type:
        case script_value_type::jai_weak_ptr_type: {
            // a handle is caught by its object's class, and one that names no object by the class it was declared to
            const bool shared = container("shared_ptr"), weak = container("weak_ptr");
            if ((shared && !v.is_shared_ptr_type()) || weak != (v.type() == script_value_type::jai_weak_ptr_type)) { return false; }
            const script_value object = weak ? detail::weak_handle_target(v, self) : v;
            const auto* holder = object.raw_storage_index() == script_value::TYPEID_OBJECT ? object.peek_object_holder() : nullptr;
            if (holder && !holder->is_instance()) { return held_as_declared(); }
            const size_t opens = shared || weak ? type_name.find('<') + 1 : 0;
            const auto wanted = get_class_definition(type_name.substr(opens, type_name.size() - opens - (opens ? 1 : 0)));
            if (holder) {
                const auto held = holder->unchecked_instance()->get_class_definition();
                return held && wanted && held->derives_from(wanted.get());
            }
            const type_info* pointee = opens && v.type_info_raw() ? v.type_info_raw()->element_type().get() : nullptr;
            const auto declared = pointee ? get_class_definition(pointee->type_name) : nullptr;
            return declared && wanted && declared->derives_from(wanted.get());
        }
        case script_value_type::jai_function_type: return type_name == "function" || held_as_declared();
        default: return held_as_declared();
    }
}

std::optional<script_value> engine::caught_error_member(const script_value& receiver, uint64_t member_id, bool catch_variable) {
    const script_value& r = receiver.deref();
    const void* node = impl->caught_errors_.empty() ? nullptr : caught_node(r);
    auto it = node ? impl->caught_errors_.find(node) : impl->caught_errors_.end();
    const std::string_view name = get_symbolizer()->get_string(member_id);
    if (it == impl->caught_errors_.end()) {
        // an error caught in a parallel body has no entry: its own type holds its kind
        const int kind = r.raw_storage_index() == script_value::TYPEID_STRING ? caught_error_tag(r) : -1;
        if (kind >= 0 && name == "kind") { return script_value(std::string(error_kind_name(static_cast<error_kind>(kind))), this); }
        if (kind >= 0 && name == "message") { return script_value(r.unchecked_as_string(), this); }
        // a thrown value with no node (a number, a bool, null), or one caught in a parallel body
        if (catch_variable && kind < 0 && name == "value") { return script_value(r); }
        if (catch_variable && kind < 0 && name == "message") { return script_value(r.to_string(), this); }
        return std::nullopt;
    }
    const implementation::caught_error& info = it->second;
    const auto spell = [](const std::string& file) { return file.empty() ? std::string("<script>") : file; };
    const stack_frame* innermost = info.trace.empty() ? nullptr : &info.trace.front();
    if (name == "message") { return info.text.is_null() ? script_value(info.message, this) : script_value(r.unchecked_as_string(), this); }
    if (name == "kind" && info.runtime) { return script_value(std::string(error_kind_name(info.kind)), this); }
    if (name == "file") {
        return script_value(info.has_site ? spell(info.site_file) : innermost ? spell(innermost->file) : std::string(), this);
    }
    if (name == "line") {
        return script_value(static_cast<script_int>(info.has_site ? info.site_line : innermost ? innermost->line : 0), this);
    }
    if (name == "column") {
        return script_value(static_cast<script_int>(info.has_site ? info.site_column : innermost ? innermost->column : 0), this);
    }
    if (name == "value") { return info.value; }
    if (name == "stack") {
        script_value frames = script_value::make_array(get_type_info_string(), this);
        for (const auto& frame : info.trace) {
            frames.unchecked_get_array_storage()->push(script_value(
                frame.elided ? elided_frames_text(frame.elided) : spell(frame.file) + ":" + std::to_string(frame.line), this));
        }
        return frames;
    }
    return std::nullopt;
}

// The reach the pass lets through. A pass opens here when forced or when none is open and the window expired; a site that
// reaches a path it already checked in the open pass (the frame loop came around) closes it, and a new one opens only once
// the window expired. Outside a pass only modules that never ran load. Inside one every module is stat'd once per pass; the
// changed ones (a module whose current stamp failed its check holds the whole list back) are read, parsed and checked
// before any of them runs, then run in order.
checked_result<bool> engine::import_modules(import_site& site, const std::vector<std::string>& paths, bool force) {
    auto allowed = require_permission(permissions::filesystem);
    if (!allowed) { return allowed.error_value(); }
    implementation& I = *impl;
    implementation::load_scope loading(I);
    detail::load_phase_scope reporting(I.collector(), detail::load_collector::k_no_file, load_phase::import_bookkeeping);
    detail::execution_limits& limits = I.limits_;
    const bool always = I.import_behavior == import_behavior::always;
    const bool once = I.import_behavior == import_behavior::once;
    const auto open_pass = [&] {
        limits.import_pass_open = true;
        limits.import_window_until = limits.sampled_now + I.import_recheck_ticks_;
        ++I.import_pass_id_;
        I.cwd_.clear();
    };
    const bool nested = !I.importing_.empty();
    const bool fresh = force || I.import_recheck_ticks_ == 0;   // interval 0: every reach checks, whichever site reaches it
    if (!parallel_region_active()) {
        if (fresh) { open_pass(); }
        else if (!limits.import_pass_open && limits.sampled_now >= limits.import_window_until) { open_pass(); }
    }

    // an answer the ladder remembers from the asking folder itself stands unverified until the module's stamp query, which
    // verifies it (the file is gone: the full ladder); anything else takes the ladder now
    // a module that loaded before and whose file the ladder no longer finds is missing: it raises once, then waits quietly
    struct import_unit { const std::string* path = nullptr; std::string resolved; uint64_t hash = 0; uint64_t mtime = 0, size = 0, runs = 0; bool stamped = false, remembered = false, missing = false; };
    std::vector<import_unit> mods;
    mods.reserve(paths.size());
    const std::string from = current_source_file();
    const auto lost_module = [&](const std::string& key, const std::string& last) -> std::string {
        if (!last.empty() && I.import_cache.count(last)) { I.import_vanished_[key] = last; return last; }
        auto it = I.import_vanished_.find(key);
        return it != I.import_vanished_.end() && I.import_cache.count(it->second) ? it->second : std::string();
    };
    for (const auto& path : paths) {
        import_unit m;
        m.path = &path;
        m.hash = import_path_hash(path);
        const std::string key = resolution_key(path, from);
        auto memo = I.resolution_memo_.find(key);
        if (memo != I.resolution_memo_.end() && memo->second.misses.empty()) {
            m.resolved = memo->second.resolved;
            m.remembered = true;
        } else {
            const std::string last = memo != I.resolution_memo_.end() ? memo->second.resolved : std::string();
            ++I.import_stats_;
            auto resolved = resolve_include_path(path, this, from, true);
            if (!resolved) {
                m.resolved = lost_module(key, last);
                if (m.resolved.empty()) { return resolved.error_value(); }
                m.missing = true;
            } else {
                m.resolved = std::move(resolved.value());
                if (!I.import_vanished_.empty()) { I.import_vanished_.erase(key); }
            }
        }
        mods.push_back(std::move(m));
    }
    const auto stamp = [&](import_unit& m) -> checked_result<void> {
        ++I.import_stats_;
        m.stamped = impl->stat_mtime_size(m.resolved, m.mtime, m.size);
        if (m.stamped || !m.remembered) { return {}; }
        m.remembered = false;
        ++I.import_stats_;
        auto resolved = resolve_include_path(*m.path, this, from, true);
        if (!resolved) { return resolved.error_value(); }
        m.resolved = std::move(resolved.value());
        m.stamped = impl->stat_mtime_size(m.resolved, m.mtime, m.size);
        return {};
    };

    if (limits.import_pass_open && !nested && !fresh) {
        if (site.pass_id != I.import_pass_id_) { site.pass_id = I.import_pass_id_; site.pass_paths.clear(); }
        bool wrapped = false;
        for (const auto& m : mods) { wrapped = wrapped || import_hash_seen(site.pass_paths, m.hash); }
        if (wrapped) {
            limits.import_pass_open = false;
            if (limits.sampled_now >= limits.import_window_until) { open_pass(); site.pass_id = I.import_pass_id_; }
            site.pass_paths.clear();
        }
    }
    const bool checking = limits.import_pass_open || always;
    if (limits.import_pass_open && !nested) {
        if (site.pass_id != I.import_pass_id_) { site.pass_id = I.import_pass_id_; site.pass_paths.clear(); }
        for (const auto& m : mods) { if (!import_hash_seen(site.pass_paths, m.hash)) { site.pass_paths.push_back(m.hash); } }
    }

    std::vector<size_t> changed;
    bool held = false;
    std::string missing_now;   // the first module found gone in this reach: raised once, before anything runs
    // a module checked unchanged walks the modules it imported, each once per pass: a changed one re-runs on its own (its
    // importer does not), an unchanged one walks its own; a changed module's re-run reaches its imports itself
    std::vector<import_unit> nested_changed;
    std::vector<std::string> walking;
    const auto walk = [&](const implementation::import_record& from_record) {
        walking.assign(from_record.children.rbegin(), from_record.children.rend());
        while (!walking.empty()) {
            const std::string child = std::move(walking.back());
            walking.pop_back();
            if (I.import_in_progress(child)) { continue; }
            auto crec = I.import_cache.find(child);
            if (crec == I.import_cache.end() || crec->second.checked_pass == I.import_pass_id_) { continue; }
            crec->second.checked_pass = I.import_pass_id_;
            import_unit u;
            u.resolved = child;
            u.runs = crec->second.runs;
            ++I.import_stats_;
            u.stamped = impl->stat_mtime_size(child, u.mtime, u.size);
            if (!u.stamped) {
                if (!crec->second.missing && missing_now.empty()) { missing_now = child; }
                crec->second.missing = true;
                continue;
            }
            if (crec->second.missing) { nested_changed.push_back(std::move(u)); continue; }
            const bool same = u.mtime == crec->second.mtime && u.size == crec->second.size;
            if (same && !I.closure_moved(crec->second)) {
                walking.insert(walking.end(), crec->second.children.rbegin(), crec->second.children.rend());
                continue;
            }
            if (I.held_failure(crec->second, u.mtime, u.size)) { continue; }
            nested_changed.push_back(std::move(u));
        }
    };
    for (size_t i = 0; i < mods.size(); ++i) {
        import_unit& m = mods[i];
        bool dup = false;
        for (const size_t c : changed) { dup = dup || mods[c].resolved == m.resolved; }
        if (dup || I.import_in_progress(m.resolved)) { continue; }
        auto rec = I.import_cache.find(m.resolved);
        if (rec == I.import_cache.end()) {
            auto stamped = stamp(m);
            if (!stamped) { return stamped.error_value(); }
            changed.push_back(i);
            continue;
        }
        if (always && !m.missing) { changed.push_back(i); continue; }
        if (once || !checking || rec->second.checked_pass == I.import_pass_id_) { continue; }
        rec->second.checked_pass = I.import_pass_id_;
        const std::string before = m.resolved;
        const auto gone = [&] {
            if (!rec->second.missing && missing_now.empty()) { missing_now = before; }
            rec->second.missing = true;
        };
        if (m.missing) { gone(); continue; }
        auto stamped = stamp(m);
        if (!stamped) {
            if (lost_module(resolution_key(*m.path, from), before).empty()) { return stamped.error_value(); }
            m.resolved = before;
            gone();
            continue;
        }
        if (m.resolved != before) {   // the remembered answer moved: the module the ladder finds now
            rec = I.import_cache.find(m.resolved);
            if (rec == I.import_cache.end()) { changed.push_back(i); continue; }
        }
        if (!m.stamped) { changed.push_back(i); continue; }
        if (rec->second.missing) { changed.push_back(i); continue; }
        const bool same = m.mtime == rec->second.mtime && m.size == rec->second.size;
        if (same && !I.closure_moved(rec->second)) { walk(rec->second); continue; }
        if (I.held_failure(rec->second, m.mtime, m.size)) { held = true; continue; }
        changed.push_back(i);
    }
    for (const auto& m : mods) { I.note_import_child(m.resolved); }

    const auto mark_seen = [&] {
        bool all = true;
        for (const auto& m : mods) { all = all && I.import_cache.count(m.resolved) != 0; }
        if (all) { site.seen_generation = I.import_generation_; }
        if (site.seen_paths_generation != I.import_generation_) { site.seen_paths.clear(); site.seen_paths_generation = I.import_generation_; }
        for (size_t i = 0; i < mods.size() && i < paths.size(); ++i) {
            if (I.import_cache.count(mods[i].resolved) && !import_hash_seen(site.seen_paths, mods[i].hash)) { site.seen_paths.push_back(mods[i].hash); }
        }
    };

    if (!missing_now.empty()) { mark_seen(); throw runtime_error("Failed to open import file: " + missing_now); }

    const auto record_failure = [&](const import_unit& m) {
        auto rec = I.import_cache.find(m.resolved);
        if (rec == I.import_cache.end()) { return; }
        rec->second.failed = true;
        rec->second.failed_mtime = m.mtime;
        rec->second.failed_size = m.size;
        rec->second.failed_closure.clear();
        rec->second.failed_units.clear();
    };
    // a failure of the run itself waits on the files that run read, each under the stamp of the text it read (the module's
    // closure, the failed run's reads merged in)
    const auto record_run_failure = [&](const import_unit& m) {
        record_failure(m);
        if (auto rec = I.import_cache.find(m.resolved); rec != I.import_cache.end()) { rec->second.failed_closure = rec->second.closure; }
    };
    // a failure before the run waits on every file it involved, each under the stamp of the text the failing check judged:
    // what its load read (as the loader stamped it), the dependents it broke (a module under the stamp it last ran from; a
    // unit whose text the host supplied was never loaded here, so its file is stamped as it stands now), and the rest of the
    // module's closure where it still stands as the module last loaded it (the check read none of those). It waits on the
    // dependents themselves too: one that is loaded again is other code than the check judged, whatever its file's stamp.
    const auto involve_in_failure = [&](const import_unit& m, const std::vector<implementation::closure_stamp>& files, const std::vector<implementation::judged_unit>& units) {
        auto rec = I.import_cache.find(m.resolved);
        if (rec == I.import_cache.end() || !rec->second.failed) { return; }
        rec->second.failed_units = units;
        auto& involved = rec->second.failed_closure;
        const auto known = [&](const std::string& path) {
            return std::any_of(involved.begin(), involved.end(), [&](const implementation::closure_stamp& s) { return s.path == path; });
        };
        for (const auto& s : files) {
            if (known(s.path)) { continue; }
            if (s.mtime != 0 || s.size != 0) { involved.push_back(s); continue; }
            implementation::closure_stamp stamp{s.path, 0, 0};
            ++I.import_stats_;
            if (const auto loaded = I.import_cache.find(s.path); loaded != I.import_cache.end() && !loaded->second.missing) {
                stamp.mtime = loaded->second.mtime;
                stamp.size = loaded->second.size;
                involved.push_back(std::move(stamp));
            } else if (impl->stat_mtime_size(s.path, stamp.mtime, stamp.size)) {
                involved.push_back(std::move(stamp));
            }
        }
        for (const auto& s : rec->second.closure) {
            if (known(s.path)) { continue; }
            ++I.import_stats_;
            if (I.stamps_stand({s})) { involved.push_back(s); }
        }
    };
    // a module runs only from text the loader read whole, under that text's stamp: a file that never settles holds a module
    // that ran before until the next pass (its record keeps the stamp it ran from), and is a first load's error; false = held
    const auto read_module = [&](import_unit& m, std::string& content) -> bool {
        const bool loaded_before = I.import_cache.count(m.resolved) != 0;
        detail::loaded_source loaded = impl->load_source(m.resolved, detail::source_mode::text);
        if (loaded.status == detail::loaded_source::state::missing) { throw runtime_error("Failed to open import file: " + m.resolved); }
        if (loaded.status == detail::loaded_source::state::unsettled) {
            if (loaded_before) { return false; }
            throw detail::source_unsettled(m.resolved);
        }
        m.stamped = loaded.stamp.stamped;
        m.mtime = loaded.stamp.mtime;
        m.size = loaded.stamp.size;
        content = std::move(loaded.text);
        return true;
    };
    // parses and checks a group (the names its modules declare known to each other), then, for a re-run, its dependents: every
    // loaded unit outside the group, against the new declarations. The group's first `originals` modules are the ones reached:
    // a failure is recorded on them and puts the program pools back (the files it involved come back with it); a pass leaves
    // only their declarations pooled.
    struct group_verdict {
        size_t failed = 0;
        std::exception_ptr first;
        std::exception_ptr unsettled;   // a file the check needed never read whole: no verdict, nothing recorded
        std::string failures;
        std::vector<implementation::closure_stamp> involved;
        std::vector<implementation::judged_unit> units;   // the loaded units the reload would break
        std::shared_ptr<implementation::program_pools> before;   // a re-run's pools as its check found them: a run that fails puts them back
    };
    const auto check_group = [&](std::vector<import_unit>& group, const std::vector<std::string>& contents, size_t originals, bool rerun) {
        group_verdict v;
        std::vector<std::shared_ptr<implementation::script_cache_entry>> entries(group.size());
        const auto fail = [&](size_t k, const std::exception& e) {
            if (k < originals) { record_failure(group[k]); }
            v.failures += std::string(v.failures.empty() ? "" : "\n") + e.what();
            if (!v.failed++) { v.first = std::current_exception(); }
        };
        auto pools = I.save_program_pools();
        if (rerun) { v.before = std::make_shared<implementation::program_pools>(pools); }
        struct deciding_scope {
            implementation& impl;
            std::unordered_set<std::string> outer;
            ~deciding_scope() { impl.reload_group_ = std::move(outer); }
        } deciding{I, I.reload_group_};
        for (const auto& m : group) { I.reload_group_.insert(m.resolved); }
        I.import_frames_.emplace_back();   // what the parses read: a failure waits on those files too
        struct frame_scope {
            implementation& impl;
            bool open = true;
            ~frame_scope() { if (open) { impl.end_import_frame(); } }
        } parse_frame{I};
        const auto unsettle = [&] {
            if (!v.unsettled) { v.unsettled = std::current_exception(); }
            ++v.failed;
        };
        for (size_t k = 0; k < group.size(); ++k) {
            std::filesystem::path cacheFile;
            bool fresh = false;
            try {
                entries[k] = I.acquire_entry(*this, contents[k], group[k].resolved, cacheFile, fresh);
                const detail::text_stamp loaded_under{group[k].mtime, group[k].size, group[k].stamped};
                I.note_text_stamp(*entries[k], &loaded_under, contents[k]);
            } catch (const detail::source_unsettled&) {
                unsettle();
            } catch (const std::exception& e) {
                fail(k, e);
            }
        }
        for (size_t k = 0; k < group.size(); ++k) {
            if (entries[k]) { I.pool_unit(entries[k]->declarations, group[k].resolved, I.unit_key(*entries[k], contents[k])); }
        }
        for (size_t k = 0; k < group.size(); ++k) {
            try {
                if (entries[k]) { I.reparse_if_moved(*this, entries[k], contents[k]); }
            } catch (const detail::source_unsettled&) {
                entries[k] = nullptr;
                unsettle();
            } catch (const std::exception& e) {
                entries[k] = nullptr;
                fail(k, e);
            }
        }
        for (size_t k = 0; k < group.size(); ++k) {
            if (!entries[k]) { continue; }
            const std::string& path = group[k].resolved;
            I.importing_.insert(path);
            if (originals < group.size()) { entries[k]->checked = false; }   // a cached verdict never knew the pending modules' text
            try {
                I.gate_checked(I.checked_report(*this, entries[k], contents[k]), contents[k], path);
            } catch (const detail::source_unsettled&) {
                unsettle();
            } catch (const std::exception& e) {
                fail(k, e);
            }
            I.importing_.erase(path);
        }
        if (!v.failed && rerun) {
            std::unordered_set<uint32_t> rerunning;
            std::unordered_set<std::string> reads;   // the group's files and what their checks gathered: what each declares now is pooled
            for (size_t k = 0; k < group.size(); ++k) {
                rerunning.insert(I.loaded_unit_of(group[k].resolved));
                reads.insert(group[k].resolved);
                if (entries[k]) { for (const auto& gathered : entries[k]->closure_stamps) { reads.insert(gathered.path); } }
            }
            const std::string listing = I.reload_dependents_listing(*this, rerunning, reads, v.involved, v.units);
            if (!listing.empty()) {
                for (size_t k = 0; k < originals; ++k) { record_failure(group[k]); }
                v.failures = "static check failed:\n" + listing;
                v.failed = 2;
            } else {
                I.move_proofs(rerunning);
            }
        }
        parse_frame.open = false;
        const auto reads = I.end_import_frame();
        if (originals < group.size()) {   // a verdict that knew pending text is checked again where it is next needed
            for (size_t k = v.failed ? 0 : originals; k < group.size(); ++k) { if (entries[k]) { entries[k]->checked = false; } }
        }
        if (v.failed) {
            I.restore_program_pools(std::move(pools));
            v.involved.insert(v.involved.end(), reads.files.begin(), reads.files.end());
            for (const auto& e : entries) {
                if (!e) { continue; }
                v.involved.insert(v.involved.end(), e->spliced_stamps.begin(), e->spliced_stamps.end());
                v.involved.insert(v.involved.end(), e->closure_stamps.begin(), e->closure_stamps.end());   // what its gather loaded
            }
        } else if (originals < group.size()) {
            I.restore_program_pools(std::move(pools));
            for (size_t k = 0; k < originals; ++k) { I.pool_unit(entries[k]->declarations, group[k].resolved, I.unit_key(*entries[k], contents[k])); }
        }
        return v;
    };
    // the loaded modules outside the group whose files changed and have not re-run yet, by path
    const auto pending_modules = [&](const std::vector<import_unit>& group) {
        std::vector<import_unit> result;
        for (const auto& [path, record] : I.import_cache) {
            if (I.importing_.count(path) || record.missing) { continue; }
            bool grouped = false;
            for (const auto& m : group) { grouped = grouped || m.resolved == path; }
            if (grouped) { continue; }
            import_unit u;
            u.resolved = path;
            u.runs = record.runs;
            ++I.import_stats_;
            u.stamped = impl->stat_mtime_size(path, u.mtime, u.size);
            if (!u.stamped || (u.mtime == record.mtime && u.size == record.size)) { continue; }
            result.push_back(std::move(u));
        }
        std::sort(result.begin(), result.end(), [](const import_unit& a, const import_unit& b) { return a.resolved < b.resolved; });
        return result;
    };
    // reads, checks and runs units[idx...] as one decision; false = nothing ran (a module that ran before was saved mid-read). A
    // re-run that fails its checks is checked again knowing every pending module's new text (a loaded module whose file changed
    // and whose import has not been reached yet): when that passes, the reached modules run now and each pending one still runs
    // at its own import.
    const auto apply = [&](std::vector<import_unit>& units, const std::vector<size_t>& idx) -> bool {
        std::vector<import_unit> group;
        for (const size_t i : idx) { group.push_back(units[i]); }
        std::vector<std::string> contents(group.size());
        for (size_t k = 0; k < group.size(); ++k) {
            if (!read_module(group[k], contents[k])) { return false; }
        }

        bool rerun = false;
        for (const auto& m : group) { rerun = rerun || I.import_cache.count(m.resolved) != 0; }
        std::shared_ptr<implementation::program_pools> pools_before;
        if (group.size() > 1 || rerun) {
            const size_t originals = group.size();
            group_verdict verdict = check_group(group, contents, originals, rerun);
            if (verdict.failed && rerun && !verdict.unsettled) {
                std::vector<import_unit> pending = pending_modules(group);
                std::vector<import_unit> widened = group;
                std::vector<std::string> widened_contents = contents;
                for (auto& m : pending) {
                    std::string content;
                    if (!read_module(m, content)) { continue; }
                    widened.push_back(m);
                    widened_contents.push_back(std::move(content));
                }
                if (widened.size() > originals) {
                    group_verdict together = check_group(widened, widened_contents, originals, true);
                    for (size_t k = originals; k < widened.size(); ++k) { together.involved.push_back({widened[k].resolved, widened[k].mtime, widened[k].size}); }   // as read for this check
                    together.involved.insert(together.involved.end(), verdict.involved.begin(), verdict.involved.end());
                    together.units.insert(together.units.end(), verdict.units.begin(), verdict.units.end());
                    verdict = std::move(together);
                }
            }
            if (verdict.unsettled) {   // a reload keeps the code it had and tries again on the next pass; a first load raises
                if (rerun) {
                    for (size_t k = 0; k < originals; ++k) {
                        if (auto rec = I.import_cache.find(group[k].resolved); rec != I.import_cache.end()) { rec->second.failed = false; }
                    }
                    return false;
                }
                std::rethrow_exception(verdict.unsettled);
            }
            if (verdict.failed) {
                for (size_t k = 0; k < originals; ++k) { involve_in_failure(group[k], verdict.involved, verdict.units); }
                if (verdict.failed == 1) { std::rethrow_exception(verdict.first); }
                throw static_check_error(verdict.failures);
            }
            pools_before = std::move(verdict.before);
        }
        // a re-run's module that fails as it runs leaves the pools as they were but for the group's modules that ran before it, so no check
        // reads a declaration that never ran (execute_file's rerun_pools does the same for its file)
        const auto pools_as_run = [&](size_t a_failed) {
            if (!pools_before) { return; }
            I.restore_program_pools(std::move(*pools_before));
            pools_before.reset();
            for (size_t j = 0; j < a_failed; ++j) {
                const auto loaded = I.loaded_units_.find(I.loaded_unit_of(group[j].resolved));
                if (loaded != I.loaded_units_.end() && loaded->second.entry) {
                    I.pool_unit(loaded->second.entry->declarations, group[j].resolved, I.unit_key(*loaded->second.entry, loaded->second.source));
                }
            }
        };

        for (size_t k = 0; k < group.size(); ++k) {
            const import_unit& m = group[k];
            auto rec = I.import_cache.find(m.resolved);
            if (rec != I.import_cache.end()) {   // stamped before it runs: a module that fails waits for its next change
                rec->second.mtime = m.mtime;
                rec->second.size = m.size;
                rec->second.checked_pass = I.import_pass_id_;
                rec->second.missing = false;
                ++rec->second.runs;
                ++I.import_runs_;
            }
            if (!I.importing_.insert(m.resolved).second) { continue; }
            struct importing_scope {
                std::unordered_set<std::string>& set;
                const std::string& path;
                ~importing_scope() { set.erase(path); }
            } scope{I.importing_, m.resolved};
            I.import_frames_.emplace_back();
            try {
                const detail::text_stamp loaded_under{m.mtime, m.size, m.stamped};
                execute_source(contents[k], instance_variables{}, m.resolved, false, {}, &loaded_under);
            } catch (const static_check_error&) {
                I.merge_import_frame(m.resolved, I.end_import_frame());
                record_run_failure(m);
                pools_as_run(k);
                throw;
            } catch (const parse_error&) {
                I.merge_import_frame(m.resolved, I.end_import_frame());
                record_run_failure(m);
                pools_as_run(k);
                throw;
            } catch (...) {
                I.merge_import_frame(m.resolved, I.end_import_frame());
                pools_as_run(k);
                throw;
            }
            auto frame = I.end_import_frame();
            I.restamp_deferred(*this, I.importing_.size() == 1);
            if (rec == I.import_cache.end()) {
                implementation::import_record record;
                record.resolved_path = m.resolved;
                record.mtime = m.mtime;
                record.size = m.size;
                record.checked_pass = I.import_pass_id_;
                record.runs = 1;
                ++I.import_runs_;
                record.closure = std::move(frame.files);
                record.children = std::move(frame.children);
                I.import_cache[m.resolved] = std::move(record);
            } else {
                rec = I.import_cache.find(m.resolved);
                if (rec != I.import_cache.end()) {
                    rec->second.failed = false;
                    rec->second.closure = std::move(frame.files);
                    rec->second.children = std::move(frame.children);
                }
            }
        }
        return true;
    };

    bool ran = false;
    if (!changed.empty() && !(held && mods.size() > 1)) {
        if (!apply(mods, changed)) { mark_seen(); return false; }
        ran = true;
    }
    for (size_t k = 0; k < nested_changed.size(); ++k) {
        auto rec = I.import_cache.find(nested_changed[k].resolved);
        if (rec != I.import_cache.end() && rec->second.runs != nested_changed[k].runs) { continue; }
        ran = apply(nested_changed, {k}) || ran;
    }
    mark_seen();
    return ran;
}

// The one file-resolution ladder: include, import, the static checker's closure gather and
// the resolve_path builtin all walk it. An absolute path stands as given; a relative one is
// tried against the folder of the file doing the asking (from_file), then each include path
// in order, then the working directory. The answer is the canonical spelling, which is the
// key the unit caches and executes under.
namespace {
checked_result<std::string> resolve_on_ladder(const std::string& path, engine* engine_ptr, const std::string& from_file, bool for_import);
}

checked_result<std::string> resolve_include_path(const std::string& path, engine* engine_ptr, const std::string& from_file, bool for_import) {
    if (engine_ptr) {
        auto allowed = engine_ptr->require_permission(permissions::filesystem);
        if (!allowed) { return allowed.error_value(); }
    }
    return resolve_on_ladder(path, engine_ptr, from_file, for_import);
}

checked_result<std::string> detail::resolve_on_import_ladder(const std::string& path, engine* engine_ptr, const std::string& from_file) {
    return resolve_on_ladder(path, engine_ptr, from_file, true);
}

namespace {
checked_result<std::string> resolve_on_ladder(const std::string& path, engine* engine_ptr, const std::string& from_file, bool for_import) {
    namespace fs = std::filesystem;
    auto found = [](const fs::path& candidate, std::string& out) {
        std::error_code ec;
        if (!fs::exists(candidate, ec) || ec) return false;
        fs::path canon = fs::canonical(candidate, ec);
        if (ec) { ec.clear(); canon = fs::absolute(candidate, ec); }
        out = (ec ? candidate : canon).string();
        return true;
    };
    std::string out;
    fs::path p(path);
    std::string key;
    if (engine_ptr) {
        key = detail::engine_access::resolution_key(*engine_ptr, path, from_file);
        if (const std::string* remembered = detail::engine_access::remembered_resolution(*engine_ptr, key)) { return *remembered; }
    }
    std::vector<std::string> misses;
    bool confined_out = false;   // a rung found the file outside confine_paths: skipped, and the error if no rung finds one inside
    auto rung = [&](const fs::path& candidate) {
        if (found(candidate, out)) {
            if (engine_ptr && detail::engine_access::outside_confined_paths(*engine_ptr, out)) {
                confined_out = true;
                return false;
            }
            if (engine_ptr) { detail::engine_access::remember_resolution(*engine_ptr, key, std::move(misses), candidate.string(), out); }
            return true;
        }
        misses.push_back(candidate.string());
        return false;
    };
    if (p.is_absolute()) {
        if (rung(p)) return out;
    } else {
        if (!from_file.empty() && from_file != "<script>" && rung(fs::path(from_file).parent_path() / p)) return out;
        if (engine_ptr) {
            for (const auto& include_path : detail::engine_access::get_include_paths(*engine_ptr)) {
                if (rung(fs::path(include_path) / p)) return out;
            }
        }
        if (rung(p)) return out;
    }
    if (confined_out) {
        return checked_result<std::string>(make_error_code(runtime_error_code::insufficient_permission), "Path outside the confined roots: {0}",
            detail::engine_access::park_error_text(*engine_ptr, path));
    }
    return checked_result<std::string>(make_error_code(runtime_error_code::file_not_found),
        for_import ? "Failed to open import file: {0}" : "Failed to open include file: {0}",
        engine_ptr ? detail::engine_access::park_error_text(*engine_ptr, path) : 0);
}
}

// The statement forms ask from the file whose code is executing
checked_result<std::string> resolve_include_path(const std::string& path, engine* engine_ptr) {
    return resolve_include_path(path, engine_ptr, engine_ptr ? detail::engine_access::current_source_file(*engine_ptr) : std::string());
}

const std::string* engine::remembered_resolution(const std::string& key) {
    if (parallel_region_active()) { return nullptr; }
    auto it = impl->resolution_memo_.find(key);
    if (it == impl->resolution_memo_.end()) { return nullptr; }
    implementation::entry_stat st;
    bool valid = implementation::stat_entry(it->second.candidate, st);
    for (size_t i = 0; valid && i < it->second.misses.size(); ++i) { valid = !implementation::stat_entry(it->second.misses[i], st); }
    if (!valid) { impl->resolution_memo_.erase(it); return nullptr; }
    return &it->second.resolved;
}

const std::unordered_set<uint64_t>& engine::builtin_method_ids(int kind) {
    if (!impl->builtin_method_ids_) {
        builtin_method_registries registries;
        init_builtin_method_registries(&impl->string_symbolizer_, registries);
        auto& ids = impl->builtin_method_ids_.emplace();
        for (const auto& [id, fn] : registries.array_methods) { ids[0].insert(id); }
        for (const auto& [id, fn] : registries.map_methods) { ids[1].insert(id); }
        for (const auto& [id, fn] : registries.string_methods) { ids[2].insert(id); }
        for (const auto& [id, fn] : registries.utf8_methods) { ids[3].insert(id); }
    }
    return (*impl->builtin_method_ids_)[kind >= 0 && kind < 4 ? kind : 0];
}

std::string engine::resolution_key(const std::string& path, const std::string& from_file) {
    std::string cwd = impl->cwd_;
    if (cwd.empty()) {
        std::error_code ec;
        cwd = std::filesystem::current_path(ec).string();
        if (!parallel_region_active()) { impl->cwd_ = cwd; }   // a region's threads read the engine, never fill it
    }
    const std::filesystem::path p(path);
    return path + '\n' + (p.is_absolute() || from_file == "<script>" ? std::string() : std::filesystem::path(from_file).parent_path().string()) +
           '\n' + cwd;
}

void engine::remember_resolution(const std::string& key, std::vector<std::string> misses, std::string candidate, std::string resolved) {
    if (parallel_region_active()) { return; }
    if (impl->resolution_memo_.size() >= 1024) { impl->resolution_memo_.clear(); }
    impl->resolution_memo_[key] = implementation::resolution_entry{std::move(misses), std::move(candidate), std::move(resolved)};
}

std::vector<std::string> engine::get_include_paths() const {
    return impl->include_paths;
}

void engine::confine_paths(const std::vector<std::string>& roots) {
    namespace fs = std::filesystem;
    std::vector<fs::path> settled;
    for (const auto& root : roots) {
        std::error_code ec;
        fs::path canonical = fs::weakly_canonical(root, ec);
        if (ec) { canonical = fs::absolute(root, ec).lexically_normal(); }
        if (!canonical.has_filename() && canonical.has_relative_path()) { canonical = canonical.parent_path(); }
        settled.push_back(std::move(canonical));
    }
    impl->confined_roots_ = std::move(settled);
    impl->resolution_memo_.clear();
    ++impl->import_generation_;
}

std::vector<std::string> engine::confine_paths() const {
    std::vector<std::string> result;
    for (const auto& root : impl->confined_roots_) { result.push_back(root.string()); }
    return result;
}

bool engine::outside_confined_paths(const std::string& canonicalPath) const {
    return impl->outside_confined_roots(canonicalPath);
}

// Import behavior configuration
void engine::set_import_behavior(import_behavior behavior) {
    impl->import_behavior = behavior;
    ++impl->import_generation_;
}

engine::import_behavior engine::get_import_behavior() const {
    return impl->import_behavior;
}

namespace {
// while a region runs, each thread's bound calls nest on its own entry: workers call bound C++ at once
JAI_NOINLINE detail::parameter_storage** region_parameter_storage_slot(detail::parallel_engine_state* state) noexcept {
    const detail::parallel_region_table* region = state ? state->active_region : nullptr;
    const auto* entry = region ? region->find_entry(std::this_thread::get_id()) : nullptr;
    return entry ? &entry->call_storage : nullptr;
}
}

detail::parameter_storage* engine::get_current_parameter_storage() const {
    if (parallel_region_active_) [[unlikely]] {
        if (auto** slot = region_parameter_storage_slot(impl->parallel_.get())) { return *slot; }
    }
    return impl->current_parameter_storage;
}

void engine::set_current_parameter_storage(detail::parameter_storage* storage) {
    if (parallel_region_active_) [[unlikely]] {
        if (auto** slot = region_parameter_storage_slot(impl->parallel_.get())) { *slot = storage; return; }
    }
    impl->current_parameter_storage = storage;
}

// Output stream redirection for print()
void engine::set_output_stream(std::shared_ptr<std::ostream> stream) {
    impl->output_stream = stream;
}

std::ostream& engine::get_output_stream() {
    if (impl->output_stream) {
        return *impl->output_stream;
    }
    return std::cout;
}

// Non-member accessor for parameter_storage - breaks circular dependency
namespace detail {
    parameter_storage* get_engine_parameter_storage(engine* eng) {
        return eng ? engine_access::get_current_parameter_storage(*eng) : nullptr;
    }
}

// Import management
void engine::reset_imports() {
    impl->import_cache.clear();
    ++impl->import_generation_;
}

void engine::reset_import(const std::string& path) {
    impl->import_cache.erase(path);
    ++impl->import_generation_;
}

bool engine::is_imported(const std::string& path) const {
    return impl->import_cache.find(path) != impl->import_cache.end();
}

std::vector<std::string> engine::get_imported_files() const {
    std::vector<std::string> result;
    result.reserve(impl->import_cache.size());
    for (const auto& [path, record] : impl->import_cache) {
        result.push_back(path);
    }
    return result;
}

std::string detail::unsettled_source_text(const std::string& path) {
    return "Failed to read source file: " + path + " (it kept changing while it was read)";
}

script_value engine::execute_import(const std::string& resolved_path) {
    auto allowed = require_permission(permissions::filesystem);
    if (!allowed) { throw runtime_error(format_error(allowed)); }
    detail::load_phase_scope reporting(impl->collector(), detail::load_collector::k_no_file, load_phase::import_bookkeeping);
    // Check import behavior
    bool should_import = false;
    
    switch (impl->import_behavior) {
        case import_behavior::always:
            should_import = true;
            break;
            
        case import_behavior::once: {
            auto it = impl->import_cache.find(resolved_path);
            should_import = (it == impl->import_cache.end());
            break;
        }
        
        case import_behavior::file_timestamp: {
            auto it = impl->import_cache.find(resolved_path);
            if (it == impl->import_cache.end()) {
                should_import = true;
            } else {
                // Check if file has been modified
                uint64_t current_mtime = 0, current_size = 0;
                if (impl->stat_mtime_size(resolved_path, current_mtime, current_size)) {
                    should_import = current_mtime != it->second.mtime || current_size != it->second.size || impl->closure_moved(it->second);
                } else {
                    // If we can't stat the file, import it
                    should_import = true;
                }
            }
            break;
        }
    }
    
    if (should_import) {
        if (impl->import_in_progress(resolved_path) || !impl->importing_.insert(resolved_path).second) {
            return make_null();
        }
        struct importing_scope {
            std::unordered_set<std::string>& set;
            const std::string& path;
            ~importing_scope() { set.erase(path); }
        } scope{impl->importing_, resolved_path};

        // the record keeps the stamp the text was loaded with; a zero stamp (a file the stamp source cannot stamp) makes
        // the next file_timestamp check import again
        implementation::import_record record;
        record.resolved_path = resolved_path;
        const detail::loaded_source loaded = impl->load_source(resolved_path, detail::source_mode::text);
        if (loaded.status == detail::loaded_source::state::missing) {
            throw runtime_error("Failed to open import file: " + resolved_path);
        }
        if (loaded.status == detail::loaded_source::state::unsettled) {
            throw detail::source_unsettled(resolved_path);
        }
        record.mtime = loaded.stamp.mtime;
        record.size = loaded.stamp.size;
        const std::string& content = loaded.text;

        // Attribute the imported unit to its resolved path (stack traces / debugger).
        impl->import_frames_.emplace_back();
        script_value result = [&] {
            try {
                return execute_source(content, instance_variables{}, resolved_path, false, {}, &loaded.stamp);
            } catch (...) {
                impl->merge_import_frame(resolved_path, impl->end_import_frame());
                throw;
            }
        }();
        auto frame = impl->end_import_frame();
        record.closure = std::move(frame.files);
        record.children = std::move(frame.children);
        impl->restamp_deferred(*this, impl->importing_.size() == 1);   // the unit's classes exist now: the proofs that waited for them
        impl->import_cache[resolved_path] = std::move(record);
        
        return result;
    } else {
        // File already imported and doesn't need re-import
        return make_null();
    }
}


void engine::note_script_layer(const void* cpp_object, const weaker_ptr<class_instance>& owner) {
    if (!cpp_object) { return; }
    if (parallel_region_active_ && impl->parallel_ && impl->parallel_->active_region) [[unlikely]] {   // a region's chunk: the join records it
        if (const auto* chunk = impl->parallel_->active_region->find_entry(std::this_thread::get_id()); chunk && chunk->pending_script_layers) {
            chunk->pending_script_layers->emplace_back(cpp_object, owner);
            return;
        }
    }
    auto& layers = impl->script_layers_;
    if (layers.size() >= impl->script_layer_sweep_watermark_) {
        for (auto it = layers.begin(); it != layers.end();) {
            it = it->second.expired() ? layers.erase(it) : std::next(it);
        }
        impl->script_layer_sweep_watermark_ = std::max<size_t>(64, layers.size() * 2);
    }
    layers[cpp_object] = owner;
}

void engine::forget_script_layer(const void* cpp_object, const weaker_ptr<class_instance>& owner) {
    if (parallel_region_active_) [[unlikely]] {   // the join finds the owner over another object
        note_script_layer(cpp_object, owner);
        return;
    }
    auto it = impl->script_layers_.find(cpp_object);
    if (it != impl->script_layers_.end() && it->second.peek() == owner.peek()) { impl->script_layers_.erase(it); }
}

bool engine::host_owns_object_of(const class_instance& layer) const {
    const auto* holder = layer.native() ? layer.native()->peek_object_holder() : nullptr;
    return holder && (!holder->holds_object() || impl->owned_script_layers_.count(holder->object()) != 0);
}

strong_ptr<class_instance> engine::object_instance_of(const void* cpp_object) const {
    auto& layers = impl->script_layers_;
    if (layers.empty()) { return nullptr; }
    auto it = layers.find(cpp_object);
    return it == layers.end() ? nullptr : it->second.lock();
}

const class_instance* engine::object_instance_peek(const void* cpp_object) const {
    auto& layers = impl->script_layers_;
    if (layers.empty()) { return nullptr; }
    auto it = layers.find(cpp_object);
    return it == layers.end() ? nullptr : it->second.peek();
}

script_value engine::parallel_borrow_of(const class_instance& source, type_info_ptr tag) {
    return detail::parallel_object_borrow(source, std::move(tag), *this);
}

strong_ptr<class_instance> engine::script_layer_of(const void* cpp_object) const {
    auto instance = object_instance_of(cpp_object);
    const class_definition* def = instance ? instance->get_class_definition() : nullptr;
    return def && def->is_script_class() ? instance : nullptr;
}

bool engine::script_layer_save(const strong_ptr<class_instance>& layer, std::string& script_class_name, std::string& fields_json) {
    if (!layer || layer->get_engine() != this) { return false; }
    auto class_def = layer->get_class_definition();
    if (!class_def || !class_def->find_cpp_base_class()) { return false; }
    script_class_name = class_def->get_name();
    script_value fields = script_value::make_map(get_type_info_string(), nullptr, this);
    auto& fieldMap = const_cast<script_map&>(fields.as_map());
    // the layer's own state: instance fields the script classes of the chain declare (a C++ property is the object's)
    std::unordered_set<uint64_t> script_fields;
    std::function<void(const class_definition&)> collect = [&](const class_definition& def) {
        if (!def.is_script_class()) { return; }
        for (const auto& parent : def.get_parent_classes()) { if (parent) { collect(*parent); } }
        for (uint64_t id : def.field_order()) { if (!def.has_static_field(id)) { script_fields.insert(id); } }
    };
    collect(*class_def);
    layer->for_each_field([&](uint64_t id, const script_value& value) {
        if (!script_fields.count(id)) { return; }
        fieldMap.emplace(script_value(std::string(get_symbolizer()->get_string(id)), this), value);
    });
    serialization::json_archive_writer writer(-1, this);
    writer.write_value(fields);
    fields_json = writer.str();
    return true;
}

std::string engine::script_layer_base_name(const std::string& script_class_name) {
    auto script_def = get_class_registry().find_script_class(script_class_name);
    if (!script_def) { return {}; }
    auto base = script_def->find_cpp_base_class();
    return base ? base->get_name() : std::string();
}

bool engine::script_layer_object_owned(const strong_ptr<class_instance>& layer) const {
    auto class_def = layer ? layer->get_class_definition() : nullptr;
    auto base = class_def ? class_def->find_cpp_base_class() : nullptr;
    return base && base->slot_hooks();
}

bool engine::script_class_default_constructible(const class_definition& cls) const {
    if (!cls.is_script_class()) { return true; }
    const auto& script = static_cast<const script_class_definition&>(cls);
    if (!script.get_constructor_asts().empty()) {
        for (const auto& ctor : script.get_constructor_asts()) {
            if (arity_accepts(ctor->parameters, 0)) { return true; }
        }
        return false;
    }
    // no declared constructor: the implicit one default-constructs the base
    const class_definition* parent = script.parent_ptr();
    if (!parent) { return true; }
    if (parent->is_script_class()) { return script_class_default_constructible(*parent); }
    std::vector<host_overload_signature> signatures;
    if (!host_function_signatures(parent->get_name(), signatures)) { return false; }
    for (const auto& signature : signatures) {
        if (signature.arity == 0 || signature.arity == SIZE_MAX) { return true; }
    }
    return false;
}

strong_ptr<class_instance> engine::construct_script_layer_for_load(const std::string& script_class_name, std::shared_ptr<void>& cpp_object) {
    auto script_def = get_class_registry().find_script_class(script_class_name);
    if (!script_def || !script_class_default_constructible(*script_def)) { return nullptr; }
    script_value ctor = get_variable(script_class_name);
    if (!ctor.is_function()) { return nullptr; }
    checked_result<script_value> constructed = [&]() {
        construction_access_waiver waiver(this);
        load_callout callout(this);
        return ctor.as_function()({});
    }();
    if (!constructed) { throw runtime_error(format_error(constructed)); }
    if (backend_unwinding()) { throw_backend_unwind(); }
    auto instance = constructed.value().is_object() ? constructed.value().get_class_instance() : nullptr;
    cpp_object = instance ? instance->get_cpp_object() : nullptr;
    if (!cpp_object) {
        throw runtime_error("Failed to reconstruct hybrid script class '" + script_class_name + "'");
    }
    return instance;
}

checked_result<void> engine::hydrate_script_layer(const strong_ptr<class_instance>& instance, const std::string& fields_json) {
    if (!instance) { return {}; }
    auto* script_def = instance->get_class_definition();
    if (!script_def) { return {}; }
    script_value self_value = script_value::make_object(script_def->get_name(), instance, this);
    if (!fields_json.empty()) {
        serialization::json_archive_reader reader(fields_json, this);
        script_value fields = reader.read_value();
        if (fields.is_map()) {
            stdlib::archive_handles handles;
            handles.root = &fields;
            stdlib::load_saved_fields(this, self_value, fields.as_map(), [this, &handles](const script_value& value) {
                return stdlib::reconstruct_archive_value(this, value, true, handles);
            });
        }
    }
    defer_post_load(self_value, 1);
    return {};
}

strong_ptr<class_instance> engine::extend_loaded(const std::string& script_class_name,
        const std::shared_ptr<void>& cpp_object, const std::string& fields_json) {
    auto script_def = get_class_registry().find_script_class(script_class_name);
    if (!script_def) { return nullptr; }
    auto base = script_def->find_cpp_base_class();
    if (!base || !cpp_object) { return nullptr; }
    auto layer = build_script_layer(script_def, base, cpp_object, false, nullptr, fields_json);
    return layer ? layer.value() : nullptr;
}

checked_result<std::shared_ptr<class_definition>> engine::resolve_script_class(const script_value& script_class) {
    using result = checked_result<std::shared_ptr<class_definition>>;
    std::string name;
    if (script_class.is_string()) {
        name = script_class.as_string();
    } else if (script_class.is_function()) {
        auto* thunk = script_class.as_function().target<script_callable_thunk>();
        if (!thunk || thunk->payload.kind != script_callable::kind_type::constructor || !thunk->payload.cls()) {
            return result(make_error_code(runtime_error_code::extend_rejected),
                "extend: the second argument must name a script class (a class name or a string), not a function");
        }
        if (thunk->payload.cls()->is_script_class()) { return result(thunk->payload.cls()); }
        name = thunk->payload.cls()->get_name();
    } else {
        return result(make_error_code(runtime_error_code::extend_rejected),
            "extend: the second argument must name a script class (a class name or a string)");
    }
    auto script_def = get_class_registry().find_script_class(name);
    if (!script_def && script_class.is_string()) { script_def = get_class_registry().find_script_class(detail::registered_type_spelling(this, name)); }
    if (!script_def) {
        return result(make_error_code(runtime_error_code::extend_rejected),
            "extend: '{0}' is not a script class defined in this engine", symbolize(name));
    }
    return result(std::shared_ptr<class_definition>(script_def));
}

checked_result<strong_ptr<class_instance>> engine::build_script_layer(const std::shared_ptr<class_definition>& script_def,
        const std::shared_ptr<class_definition>& base_def, const std::shared_ptr<void>& object, bool engine_owned,
        const strong_ptr<class_instance>& carry_from, const std::string& fields_json) {
    using result = checked_result<strong_ptr<class_instance>>;
    if (!script_def->abstract_text().empty()) {
        return result(make_error_code(runtime_error_code::extend_rejected), "{0}", park_error_text(script_def->abstract_text()));
    }
    auto instance = script_def->create_instance();
    if (!instance) {
        return result(make_error_code(runtime_error_code::extend_rejected),
            "extend: could not instantiate script class '{0}'", script_def->get_type_id());
    }
    if (auto hooks = base_def->slot_hooks()) {
        // the object owns its layer: the layer only references the object (weakly for ownership)
        instance->set_native(script_value::make_cpp_reference(base_def->get_name(), base_def->get_type_id(), object.get(), object, this));
        hooks->own(object.get(), instance);
        base_def->note_extended();
    } else {
        instance->set_native(script_value::make_cpp_object(base_def->get_name(), base_def->get_type_id(), object, this));
        if (engine_owned) { impl->owned_script_layers_[object.get()] = instance; }
    }
    backend()->apply_field_initializers(instance, script_def);
    if (carry_from) {
        carry_from->for_each_field([&](uint64_t id, const script_value& value) {
            if (instance->has_field(id)) { instance->set_field(id, value.clone()); }
        });
    }
    if (!fields_json.empty()) {
        auto hydrated = hydrate_script_layer(instance, fields_json);
        if (!hydrated) { return hydrated.error_value(); }
    }
    return result(std::move(instance));
}

script_value engine::extend(const script_value& object, const script_value& script_class) {
    return extend(object, script_class, std::string());
}

script_value engine::extend(const script_value& object, const script_value& script_class, const std::string& fields_json) {
    auto layer = extend_checked(object, script_class, fields_json);
    if (!layer) {
        throw runtime_error(jai::format_error(layer, *get_symbolizer()));
    }
    return std::move(layer.value());
}

namespace {
// extend's in-place re-class: remember the fields the instance already carries, adopt the
// new class (a downcast or a host object's first class: it declares every one of them), seed
// and initialize every declared field, then put the carried values back.
void reclass_in_place(engine& eng, const strong_ptr<class_instance>& instance,
                      const std::shared_ptr<class_definition>& script_def) {
    std::vector<std::pair<uint64_t, script_value>> carried;
    // a C++ property's placeholder is no script state: the object holds the property, and a script field the new class declares
    // under its name keeps its initializer
    const class_definition* old_def = instance->get_class_definition();
    instance->for_each_field([&](uint64_t id, const script_value& value) {
        if (old_def && old_def->is_cpp_class()) { return; }
        if (old_def) {
            const uint32_t slot = old_def->field_slot(id);
            if (slot != class_definition::k_no_field_slot && old_def->slot_is_cpp_property(slot)) { return; }
        }
        carried.emplace_back(id, value);
    });
    const bool fresh = old_def && old_def->is_cpp_class();   // a plain wrapper holds no script state
    instance->reclass(script_def);
    // a script class exists, so the backend that defined it does
    auto* backend = detail::engine_access::get_execution_backend(eng);
    if (!(fresh && backend && backend->seed_fresh_layer_fields(instance, script_def))) {
        for (const auto& [id, default_value] : script_def->get_all_field_defaults()) {
            if (!instance->has_field_value(id)) { instance->set_field(id, default_value); }
        }
        if (backend) {
            backend->apply_field_initializers(instance, script_def);
            if (fresh) { backend->note_fresh_layer_fields(instance, script_def); }
        }
    }
    for (auto& [id, value] : carried) {
        if (instance->has_field(id)) { instance->set_field(id, value); }
    }
}
}

checked_result<script_value> engine::extend_checked(const script_value& object, const script_value& script_class, const std::string& fields_json) {
    using result = checked_result<script_value>;
    auto resolved = resolve_script_class(script_class);
    if (!resolved) { return resolved.error_value(); }
    const std::shared_ptr<class_definition>& script_def = resolved.value();
    const uint64_t class_id = script_def->get_type_id();
    auto holder = object.deref().get_object_holder();
    if (!holder || !holder->is_instance()) {
        return result(make_error_code(runtime_error_code::extend_rejected), "extend: '{0}' needs an object to extend", class_id);
    }
    auto instance = holder->instance_handle();
    auto instance_def = instance->get_class_definition();
    if (!instance_def) {
        return result(make_error_code(runtime_error_code::extend_rejected), "extend: the object has no class", class_id);
    }
    auto as_layer = [&]() { return result(script_value::make_object(script_def->get_name(), instance, this)); };

    // A pure script instance: re-derive in place (Class must derive its class)
    if (!instance->has_cpp_object()) {
        if (instance_def == script_def.get()) { return result(object); }
        if (!script_def->derives_from(instance_def)) {
            return result(make_error_code(runtime_error_code::extend_rejected),
                "extend: '{0}' does not derive '{1}'", class_id, instance_def->get_type_id());
        }
        reclass_in_place(*this, instance, script_def);
        return as_layer();
    }

    // A C++ wrapper or a layer: Class's C++ base must be the object's C++ class or one of its bases
    auto base = instance_def->is_script_class() ? instance_def->find_cpp_base_class()
                                                : get_class_definition(instance_def->get_type_id());
    if (!base) {
        return result(make_error_code(runtime_error_code::extend_rejected),
            "extend: the object's class '{0}' has no bound C++ base", instance_def->get_type_id());
    }
    if (instance->script_layer_retired()) {
        return result(make_error_code(runtime_error_code::script_layer_retired),
            "Script layer '{0}' was detached (script_layer_detach, or a move to another engine): this handle no longer reaches its object",
            instance_def->get_type_id());
    }
    script_value cpp_value = instance->native_or_throw();
    auto cpp_holder = cpp_value.get_object_holder();
    std::shared_ptr<void> cpp_object = cpp_holder->holds_object() ? cpp_holder->host_object() : cpp_holder->lock_weak_data();
    if (!cpp_object) {
        return result(make_error_code(runtime_error_code::extend_rejected),
            "extend: the C++ object behind '{0}' no longer exists", instance_def->get_type_id());
    }
    // the class's C++ base is the object's C++ class or one of its bases, asked of the object's own stored type; the layer then
    // speaks for the object as that type, so objects of different C++ types share one script class
    if (cpp_holder->type_id() != UINT64_MAX && cpp_holder->type_id() != base->get_type_id()) {
        if (auto stored_def = get_class_definition(cpp_holder->type_id())) { base = std::move(stored_def); }
    }
    void* key = cpp_object.get();
    auto existing = base->slot_hooks() ? base->slot_hooks()->read(key) : script_layer_of(key);
    // an object that has a script class already (its layer here, or the class the script holds it as) only goes down: that class or
    // one deriving it; a host object takes its first class by the C++ base
    const class_definition* current = existing && existing->get_engine() == this ? existing->get_class_definition() : instance_def;
    if (current->is_script_class()) {
        if (!script_def->derives_from(current)) {
            return result(make_error_code(runtime_error_code::extend_rejected), "extend: '{0}' does not derive '{1}'", class_id, current->get_type_id());
        }
    } else {
        auto script_base = script_def->find_cpp_base_class();
        if (!script_base) {
            return result(make_error_code(runtime_error_code::extend_rejected),
                "extend: '{0}' does not derive '{1}' (the object's C++ class)", class_id, base->get_type_id());
        }
        if (!base->derives_from(script_base.get())) {
            const std::string text = "extend: '" + script_def->get_name() + "' derives the C++ class '" + script_base->get_name() +
                "', which is not the object's C++ class '" + base->get_name() + "' or one of its bases";
            return result(make_error_code(runtime_error_code::extend_rejected), "{0}", park_error_text(text));
        }
    }

    if (existing && existing->get_engine() != this) {
        // another engine's layer: move it here as a fresh instance (symbols are engine-local)
        std::string carried = fields_json;
        engine* owner = existing->get_engine();
        std::string moved_class, moved_fields;
        if (owner && owner->script_layer_save(existing, moved_class, moved_fields) && carried.empty()) { carried = moved_fields; }
        if (owner) { owner->detach_object(existing); }
        auto layer = build_script_layer(script_def, base, cpp_object, true, nullptr, carried);
        if (!layer) { return layer.error_value(); }
        return result(script_value::make_object(script_def->get_name(), layer.value(), this));
    }
    if (existing && existing != instance) {
        // a stale wrapper of an object that already carries a layer: the layer is the identity
        instance = existing;
        instance_def = instance->get_class_definition();
    }
    if (instance_def != script_def.get()) {
        const bool was_wrapper = !instance_def->is_script_class();
        reclass_in_place(*this, instance, script_def);
        if (was_wrapper) {
            // an object only the script owns at this moment stays the script's: the layer keeps owning it, as a constructed hybrid's does
            const bool script_owns_alone = cpp_holder->holds_object() && cpp_object.use_count() <= 2;   // the wrapper's holder and cpp_object
            if (auto hooks = base->slot_hooks(); hooks && script_owns_alone) {
                hooks->attach(key, instance);
            } else if (hooks) {
                // the host owns the object too: the object owns its layer, which must not own it back (S2)
                instance->set_native(script_value::make_cpp_reference(base->get_name(), base->get_type_id(), key, cpp_object, this));
                hooks->own(key, instance);
                base->note_extended();
            } else {
                impl->owned_script_layers_[key] = instance;
                note_script_layer(key, instance);
            }
        }
    }
    if (!fields_json.empty()) {
        serialization::json_archive_reader reader(fields_json, this);
        script_value fields = reader.read_value();
        if (fields.is_map()) {
            stdlib::archive_handles handles;
            handles.root = &fields;
            for (const auto& [name, value] : fields.as_map()) {
                if (!name.is_string()) { continue; }
                uint64_t field_id = symbolize(name.as_string());
                if (instance->has_field(field_id)) {
                    instance->set_field(field_id, stdlib::reconstruct_archive_value(this, value, true, handles));
                }
            }
        }
        script_value post_load = script_def->get_method(impl->post_load_id_, false);
        if (post_load.type() == script_value_type::jai_function_type) {
            std::vector<script_value> args = { script_value::make_object(script_def->get_name(), instance, this),
                                               script_value(static_cast<script_int>(1), this) };
            auto ran = post_load.as_function()(args);
            if (!ran) { return ran.error_value(); }
        }
    }
    return as_layer();
}

std::string engine::detach_object(const strong_ptr<class_instance>& layer) {
    std::string class_name, fields;
    script_layer_save(layer, class_name, fields);
    if (!layer->native_lookup_enabled() || !layer->native()) { return fields; }
    script_value owning = *layer->native();
    auto holder = owning.get_object_holder();
    if (!holder) { return fields; }
    void* object = holder->holds_object() ? holder->object() : holder->bound_object();
    if (!object) { return fields; }
    auto class_def = layer->get_class_definition();
    auto base = class_def ? class_def->find_cpp_base_class() : nullptr;
    // Retire first: an object-owned layer may die the moment the slot lets go
    layer->retire_script_layer();
    if (base && base->slot_hooks()) {
        base->slot_hooks()->detach(object);
    } else {
        impl->script_layers_.erase(object);
        impl->owned_script_layers_.erase(object);
    }
    return fields;
}

void detail::retire_script_layer(const weaker_ptr<class_instance>& layer) {
    if (auto live = layer.lock()) { live->retire_script_layer(); }
}

std::string detail::script_layer_to_json(const strong_ptr<class_instance>& layer) {
    engine* eng = layer ? layer->get_engine() : nullptr;
    std::string class_name, fields;
    if (!eng || !detail::engine_access::script_layer_save(*eng, layer, class_name, fields)) { return {}; }
    script_value envelope = script_value::make_map(detail::engine_access::get_type_info_string(*eng), nullptr, eng);
    auto& map = const_cast<script_map&>(envelope.as_map());
    map.emplace(script_value(std::string("$type"), eng), script_value(class_name, eng));
    serialization::json_archive_reader fields_reader(fields, eng);
    map.emplace(script_value(std::string("$script"), eng), fields_reader.read_value());
    serialization::json_archive_writer writer(-1, eng);
    writer.write_value(envelope);
    return writer.str();
}

bool detail::script_layer_from_json(const strong_ptr<class_instance>& layer, const std::string& json) {
    engine* eng = layer ? layer->get_engine() : nullptr;
    if (!eng || json.empty()) { return false; }
    serialization::json_archive_reader reader(json, eng);
    script_value envelope = reader.read_value();
    if (!envelope.is_map()) { return false; }
    const auto& map = envelope.as_map();
    auto type_it = map.find(script_value(std::string("$type"), eng));
    auto fields_it = map.find(script_value(std::string("$script"), eng));
    if (type_it == map.end() || !type_it->second.is_string() || fields_it == map.end()) { return false; }
    serialization::json_archive_writer fields_writer(-1, eng);
    fields_writer.write_value(fields_it->second);
    // a different $type re-derives (fields carried), the same class hydrates in place
    strong_ptr<class_instance> target = layer;
    if (layer->get_class_definition()->get_name() != type_it->second.as_string()) {
        auto rederived = eng->extend_checked(script_value::make_object(layer->get_class_definition()->get_name(), layer, eng),
                                             type_it->second, fields_writer.str());
        return rederived.has_value();
    }
    serialization::json_archive_reader fields_reader(fields_writer.str(), eng);
    script_value fields = fields_reader.read_value();
    if (!fields.is_map()) { return false; }
    stdlib::archive_handles handles;
    handles.root = &fields;
    for (const auto& [key, value] : fields.as_map()) {
        if (!key.is_string()) { continue; }
        uint64_t field_id = detail::engine_access::symbolize(*eng, key.as_string());
        if (target->has_field(field_id)) {
            target->set_field(field_id, stdlib::reconstruct_archive_value(eng, value, true, handles));
        }
    }
    return true;
}

std::shared_ptr<void> engine_lock_instance_cpp_object(engine* eng, const detail::object_ref& instance_data) {
    auto* instance = static_cast<class_instance*>(instance_data.instance_pointer());
    if (!eng || !instance) { return nullptr; }
    if (!instance->native_lookup_enabled() || !instance->native()) { return nullptr; }
    const script_value& cppObjValue = *instance->native();
    if (cppObjValue.is_null() || cppObjValue.type() != script_value_type::jai_object_type) { return nullptr; }
    auto objHolder = cppObjValue.get_object_holder();
    if (!objHolder) { return nullptr; }
    return objHolder->holds_object() ? objHolder->host_object() : objHolder->lock_weak_data();
}

std::shared_ptr<conversions::conversion_registry> get_engine_conversion_registry(engine* eng) {
    if (eng) { return detail::engine_access::get_conversion_registry(*eng); }
    return nullptr;
}

type_info* get_engine_class_type_info_for(engine* eng, const std::type_info& cpp_type) {
    if (!eng) { return nullptr; }
    auto def = detail::engine_access::get_class_definition_by_type(*eng, std::type_index(cpp_type));
    return def ? def->get_type_info() : nullptr;
}

// Subclass admission: does class `derived_id` equal or derive from
// `base_id`? Exact ids answer without a lookup; otherwise one registry lookup and a
// depth-capped walk over the parent chain (script parents and bound C++ bases alike).
namespace detail {
bool class_derives_from(engine* eng, uint64_t derived_id, uint64_t base_id) {
    if (derived_id == base_id) { return true; }
    if (!eng) { return false; }
    auto def = engine_access::get_class_definition(*eng, derived_id);
    if (!def) { return false; }
    if (def->get_type_id() == base_id) { return true; }
    std::vector<const class_definition*> stack;
    stack.push_back(def.get());
    int budget = 64;
    while (!stack.empty() && budget-- > 0) {
        const class_definition* cur = stack.back();
        stack.pop_back();
        for (const auto& parent : cur->get_parent_classes()) {
            if (!parent) { continue; }
            if (parent->get_type_id() == base_id) { return true; }
            stack.push_back(parent.get());
        }
    }
    return false;
}

bool object_element_admits(const script_value& v, const type_info& element_type, engine* eng) {
    return class_slot_admits(resolve_slot_class(v, eng), v, element_type, eng);
}

bool shared_element_admits(const script_value& v, const type_info_ptr& element_type, engine* eng) {
    return shared_handle_admits(v, element_type, eng);
}

bool weak_element_takes_shared(const script_value& v, const type_info_ptr& element_type, engine* eng) {
    return weak_slot_takes_handle(v, element_type, eng);
}

bool weak_element_admits(const script_value& v, const type_info_ptr& element_type, engine* eng) {
    return v.raw_storage_index() != script_value::TYPEID_WEAK_PTR || weak_handle_admits(v, element_type, eng);
}

checked_result<script_value> weak_element_from_shared(const script_value& v, engine* eng) {
    return script_value::make_weak_ptr(v, eng);
}

checked_result<void> store_through_held_reference(script_value& held, const script_value& value, engine* eng) {
    script_value source = value;
    return ref_store_through_storage(held, source, eng, engine_access::get_symbolizer(*eng));
}
} // namespace detail

// ============================================================================
// Private structural bridge for source/implementation/engine_sandbox.cpp
// ============================================================================
namespace sandbox_bridge_detail {

struct ns_watermark {
    std::shared_ptr<script_namespace_data> ns;
    environment::sandbox_structure scope_struct;
    std::unordered_map<uint64_t, size_t> fn_counts;
    std::unordered_set<uint64_t> class_keys;
    std::unordered_set<uint64_t> enum_keys;
    std::unordered_set<unsigned int> view_keys;
};

struct structural_baseline {
    uint64_t class_definition_epoch = 0;
    uint64_t const_epoch = 0;
    uint64_t program_union_epoch = 0;
    uint64_t script_cache_epoch = 0;
    size_t global_storage_size = 0;
    size_t ns_count = 0;
    size_t ns_total_storage_size = 0;
    size_t ns_total_fn_count = 0;
    size_t class_count = 0;
    size_t script_class_count = 0;
    size_t enum_count = 0;
    size_t import_count = 0;
    uint64_t import_runs = 0;
    size_t loaded_unit_count = 0;
    size_t const_cells_count = 0;
    size_t function_cells_count = 0;
    size_t owned_layers_count = 0;
    size_t script_layers_count = 0;
    size_t static_locals_count = 0;
    size_t static_local_sites_size = 0;
    uint64_t static_local_epoch = 0;
    uint64_t unplaced_static_locals = 0;
    bool static_locals_used = false;
    std::unordered_map<std::string, uint64_t> static_local_generations;
    std::vector<uint64_t> static_local_site_generations;

    environment::sandbox_structure global_env_struct;
    std::unordered_map<uint64_t, ns_watermark> ns_watermarks;
    std::unordered_set<std::string> script_class_names;
    std::unordered_set<std::string> class_names;
    std::unordered_set<uint64_t> enum_names;
    std::unordered_set<const script_value*> const_cells;
    std::unordered_set<const script_value*> function_cells;
    std::shared_ptr<const void> import_records;   // engine::implementation::import_cache, whole: a reload's stamps go back with its code
    std::unordered_set<uint32_t> loaded_unit_keys;
    uint32_t unit_count = 0;
    detail::declared_names declared_names;
    std::unordered_set<std::string> program_names;
    std::unordered_set<std::string> program_class_keys;
    std::unordered_set<std::string> program_enum_keys;
    std::unordered_set<std::string> program_function_keys;
    std::unordered_set<std::string> program_global_keys;
    std::unordered_set<std::string> pooled_unit_keys;
    std::unordered_set<std::string> file_script_cache_keys;
    std::unordered_set<const void*> owned_script_layer_keys;
    std::unordered_set<const void*> script_layer_keys;
};

template<typename Map, typename Set>
inline void capture_keys(const Map& m, Set& out) {
    out.reserve(m.size());
    for (const auto& [k, v] : m) { out.insert(k); }
}

template<typename Map, typename Set>
inline void prune_to_keys(Map& m, const Set& keep) {
    for (auto it = m.begin(); it != m.end();) {
        if (!keep.count(it->first)) { it = m.erase(it); } else { ++it; }
    }
}

inline size_t count_ns_storage(const std::unordered_map<uint64_t, std::shared_ptr<script_namespace_data>>& nss) noexcept {
    size_t total = 0;
    for (const auto& [id, ns] : nss) { if (ns && ns->scope) { total += ns->scope->storage_size(); } }
    return total;
}

inline size_t count_ns_fns(const std::unordered_map<uint64_t, std::shared_ptr<script_namespace_data>>& nss) noexcept {
    size_t total = 0;
    for (const auto& [id, ns] : nss) {
        if (!ns) { continue; }
        for (const auto& [fid, vec] : ns->functions) { total += vec.size(); }
    }
    return total;
}

} // namespace sandbox_bridge_detail

bool engine::is_script_executing() const noexcept {
    return impl && impl->backend && impl->backend->is_executing();
}

std::shared_ptr<void>& engine::sandbox_state_slot() const noexcept {
    return impl->sandbox_state_;
}

std::shared_ptr<const void> engine::sandbox_capture_baseline(bool& cache_hit) const {
    using sb = sandbox_bridge_detail::structural_baseline;
    const size_t global_sz = impl->global_environment_ ? impl->global_environment_->storage_size() : 0;
    const size_t ns_total_sz = sandbox_bridge_detail::count_ns_storage(impl->script_namespaces_);
    const size_t ns_fn_total = sandbox_bridge_detail::count_ns_fns(impl->script_namespaces_);

    if (impl->cached_sandbox_baseline_) {
        const auto cached = std::static_pointer_cast<const sb>(impl->cached_sandbox_baseline_);
        if (cached->class_definition_epoch == impl->class_definition_epoch_ &&
            cached->const_epoch == impl->const_epoch_ &&
            cached->program_union_epoch == impl->program_union_epoch_ &&
            cached->script_cache_epoch == impl->script_cache_epoch &&
            cached->global_storage_size == global_sz &&
            cached->ns_count == impl->script_namespaces_.size() &&
            cached->ns_total_storage_size == ns_total_sz &&
            cached->ns_total_fn_count == ns_fn_total &&
            cached->class_count == impl->classes.size() &&
            cached->script_class_count == impl->class_registry_.script_classes_.size() &&
            cached->enum_count == impl->enum_names_.size() &&
            cached->import_count == impl->import_cache.size() &&
            cached->import_runs == impl->import_runs_ &&
            cached->loaded_unit_count == impl->loaded_units_.size() &&
            cached->declared_names.moves() == impl->declared_names_.moves() &&
            cached->const_cells_count == impl->const_cells_.size() &&
            cached->function_cells_count == impl->function_cells_.size() &&
            cached->owned_layers_count == impl->owned_script_layers_.size() &&
            cached->script_layers_count == impl->script_layers_.size() &&
            cached->static_locals_count == impl->static_locals_.size() &&
            cached->static_local_sites_size == impl->static_local_sites_.size() &&
            cached->static_local_epoch == impl->static_local_epoch_ &&
            cached->static_locals_used == impl->static_locals_used_) {
            cache_hit = true;
            return impl->cached_sandbox_baseline_;
        }
    }

    cache_hit = false;
    auto b = std::make_shared<sb>();
    b->class_definition_epoch = impl->class_definition_epoch_;
    b->const_epoch = impl->const_epoch_;
    b->program_union_epoch = impl->program_union_epoch_;
    b->script_cache_epoch = impl->script_cache_epoch;
    b->global_storage_size = global_sz;
    b->ns_count = impl->script_namespaces_.size();
    b->ns_total_storage_size = ns_total_sz;
    b->ns_total_fn_count = ns_fn_total;
    b->class_count = impl->classes.size();
    b->script_class_count = impl->class_registry_.script_classes_.size();
    b->enum_count = impl->enum_names_.size();
    b->import_count = impl->import_cache.size();
    b->import_runs = impl->import_runs_;
    b->loaded_unit_count = impl->loaded_units_.size();
    b->const_cells_count = impl->const_cells_.size();
    b->function_cells_count = impl->function_cells_.size();
    b->owned_layers_count = impl->owned_script_layers_.size();
    b->script_layers_count = impl->script_layers_.size();
    b->static_locals_count = impl->static_locals_.size();
    b->static_local_sites_size = impl->static_local_sites_.size();
    b->static_local_epoch = impl->static_local_epoch_;
    b->unplaced_static_locals = impl->unplaced_static_locals_;
    b->static_locals_used = impl->static_locals_used_;
    for (const auto& [place, storage] : impl->static_locals_) {
        b->static_local_generations.emplace(place, storage ? storage->generation : 0);
    }
    b->static_local_site_generations.reserve(impl->static_local_sites_.size());
    for (const auto& site : impl->static_local_sites_) {
        b->static_local_site_generations.push_back(site.generation);
    }

    if (impl->global_environment_) { b->global_env_struct = impl->global_environment_->capture_sandbox_structure(); }
    for (const auto& [ns_id, ns] : impl->script_namespaces_) {
        if (!ns) { continue; }
        sandbox_bridge_detail::ns_watermark wm;
        wm.ns = ns;
        if (ns->scope) { wm.scope_struct = ns->scope->capture_sandbox_structure(); }
        for (const auto& [fid, vec] : ns->functions) { wm.fn_counts.emplace(fid, vec.size()); }
        for (const auto& [cid, cdef] : ns->classes) { wm.class_keys.insert(cid); }
        wm.enum_keys = ns->enums;
        for (const auto& [vid, vscope] : ns->views) { wm.view_keys.insert(vid); }
        b->ns_watermarks.emplace(ns_id, std::move(wm));
    }
    sandbox_bridge_detail::capture_keys(impl->class_registry_.script_classes_, b->script_class_names);
    sandbox_bridge_detail::capture_keys(impl->classes, b->class_names);
    b->enum_names = impl->enum_names_;
    b->const_cells = impl->const_cells_;
    b->function_cells = impl->function_cells_;
    b->import_records = std::make_shared<const decltype(impl->import_cache)>(impl->import_cache);
    sandbox_bridge_detail::capture_keys(impl->loaded_units_, b->loaded_unit_keys);
    b->unit_count = impl->unit_count_;
    b->declared_names = impl->declared_names_;
    b->program_names = impl->program_names_;
    sandbox_bridge_detail::capture_keys(impl->program_classes_, b->program_class_keys);
    sandbox_bridge_detail::capture_keys(impl->program_enums_, b->program_enum_keys);
    sandbox_bridge_detail::capture_keys(impl->program_functions_, b->program_function_keys);
    sandbox_bridge_detail::capture_keys(impl->program_globals_, b->program_global_keys);
    sandbox_bridge_detail::capture_keys(impl->pooled_unit_keys_, b->pooled_unit_keys);
    sandbox_bridge_detail::capture_keys(impl->file_script_cache, b->file_script_cache_keys);
    sandbox_bridge_detail::capture_keys(impl->owned_script_layers_, b->owned_script_layer_keys);
    sandbox_bridge_detail::capture_keys(impl->script_layers_, b->script_layer_keys);

    impl->cached_sandbox_baseline_ = b;
    return b;
}

uint32_t engine::sandbox_structural_mask(const std::shared_ptr<const void>& baseline) const noexcept {
    if (!impl || !baseline) { return 0; }
    const auto& b = *static_cast<const sandbox_bridge_detail::structural_baseline*>(baseline.get());
    const size_t global_sz = impl->global_environment_ ? impl->global_environment_->storage_size() : 0;
    const size_t ns_total_sz = sandbox_bridge_detail::count_ns_storage(impl->script_namespaces_);
    const size_t ns_fn_total = sandbox_bridge_detail::count_ns_fns(impl->script_namespaces_);
    uint32_t mask = 0;
    if (b.class_definition_epoch != impl->class_definition_epoch_) { mask |= (1u << 1); }
    if (b.const_epoch != impl->const_epoch_) { mask |= (1u << 2); }
    if (b.program_union_epoch != impl->program_union_epoch_) { mask |= (1u << 3); }
    if (b.script_cache_epoch != impl->script_cache_epoch) { mask |= (1u << 4); }
    if (b.global_storage_size != global_sz) { mask |= (1u << 5); }
    if (b.ns_count != impl->script_namespaces_.size()) { mask |= (1u << 6); }
    if (b.ns_total_storage_size != ns_total_sz) { mask |= (1u << 7); }
    if (b.class_count != impl->classes.size()) { mask |= (1u << 8); }
    if (b.script_class_count != impl->class_registry_.script_classes_.size()) { mask |= (1u << 9); }
    if (b.enum_count != impl->enum_names_.size()) { mask |= (1u << 10); }
    if (b.import_count != impl->import_cache.size() || b.import_runs != impl->import_runs_) { mask |= (1u << 11); }
    if (b.loaded_unit_count != impl->loaded_units_.size()) { mask |= (1u << 12); }
    if (b.const_cells_count != impl->const_cells_.size()) { mask |= (1u << 13); }
    if (b.function_cells_count != impl->function_cells_.size()) { mask |= (1u << 14); }
    if (b.static_locals_count != impl->static_locals_.size() ||
        b.static_local_sites_size != impl->static_local_sites_.size() ||
        b.static_local_epoch != impl->static_local_epoch_ ||
        b.static_locals_used != impl->static_locals_used_) { mask |= (1u << 17); }
    if (b.ns_total_fn_count != ns_fn_total) { mask |= (1u << 18); }
    return mask;
}

void engine::sandbox_prune_layers(const std::shared_ptr<const void>& baseline) noexcept {
    if (!impl || !baseline) { return; }
    const auto& b = *static_cast<const sandbox_bridge_detail::structural_baseline*>(baseline.get());
    if (impl->owned_script_layers_.size() > b.owned_layers_count) {
        sandbox_bridge_detail::prune_to_keys(impl->owned_script_layers_, b.owned_script_layer_keys);
    }
    if (impl->script_layers_.size() > b.script_layers_count) {
        sandbox_bridge_detail::prune_to_keys(impl->script_layers_, b.script_layer_keys);
    }
}

void engine::sandbox_restore_structural(const std::shared_ptr<const void>& baseline, std::string* out_error) noexcept {
    if (!impl || !baseline) { return; }
    const auto& b = *static_cast<const sandbox_bridge_detail::structural_baseline*>(baseline.get());
    try {
        if (impl->global_environment_) { impl->global_environment_->restore_sandbox_structure(b.global_env_struct); }
        for (auto it = impl->script_namespaces_.begin(); it != impl->script_namespaces_.end();) {
            auto wm_it = b.ns_watermarks.find(it->first);
            if (wm_it == b.ns_watermarks.end()) {
                if (it->second && it->second->scope) { it->second->scope->clear_values(); }
                it = impl->script_namespaces_.erase(it);
            } else {
                const auto& wm = wm_it->second;
                auto& ns = *it->second;
                if (ns.scope) { ns.scope->restore_sandbox_structure(wm.scope_struct); }
                for (auto fit = ns.functions.begin(); fit != ns.functions.end();) {
                    auto c_it = wm.fn_counts.find(fit->first);
                    if (c_it == wm.fn_counts.end()) {
                        fit = ns.functions.erase(fit);
                    } else {
                        if (fit->second.size() > c_it->second) { fit->second.resize(c_it->second); }
                        ++fit;
                    }
                }
                for (auto cit = ns.classes.begin(); cit != ns.classes.end();) {
                    if (!wm.class_keys.count(cit->first)) { cit = ns.classes.erase(cit); } else { ++cit; }
                }
                ns.enums = wm.enum_keys;
                for (auto vit = ns.views.begin(); vit != ns.views.end();) {
                    if (!wm.view_keys.count(vit->first)) { vit = ns.views.erase(vit); } else { ++vit; }
                }
                ++it;
            }
        }
        for (auto it = impl->class_registry_.script_classes_.begin(); it != impl->class_registry_.script_classes_.end();) {
            if (!b.script_class_names.count(it->first)) {
                if (it->second) {
                    impl->class_registry_.script_classes_by_type_id_.erase(it->second->get_type_id());
                    it->second->detach_for_teardown();
                    it->second->release_values_for_teardown();
                }
                it = impl->class_registry_.script_classes_.erase(it);
            } else { ++it; }
        }
        for (auto it = impl->classes.begin(); it != impl->classes.end();) {
            if (!b.class_names.count(it->first)) {
                if (it->second) {
                    impl->classesByTypeId.erase(it->second->get_type_id());
                    it->second->detach_for_teardown();
                    it->second->release_values_for_teardown();
                }
                it = impl->classes.erase(it);
            } else { ++it; }
        }
        impl->enum_names_ = b.enum_names;
        impl->const_cells_ = b.const_cells;
        impl->function_cells_ = b.function_cells;
        impl->import_cache = *static_cast<const decltype(impl->import_cache)*>(b.import_records.get());
        sandbox_bridge_detail::prune_to_keys(impl->loaded_units_, b.loaded_unit_keys);
        for (auto it = impl->unit_index_.begin(); it != impl->unit_index_.end();) {
            if (it->second > b.unit_count) { it = impl->unit_index_.erase(it); } else { ++it; }
        }
        impl->unit_count_ = b.unit_count;
        for (auto it = impl->unit_runs_.begin(); it != impl->unit_runs_.end();) {
            if (it->first > b.unit_count) { it = impl->unit_runs_.erase(it); } else { ++it; }
        }
        impl->program_names_ = b.program_names;
        sandbox_bridge_detail::prune_to_keys(impl->program_classes_, b.program_class_keys);
        sandbox_bridge_detail::prune_to_keys(impl->program_enums_, b.program_enum_keys);
        sandbox_bridge_detail::prune_to_keys(impl->program_functions_, b.program_function_keys);
        sandbox_bridge_detail::prune_to_keys(impl->program_globals_, b.program_global_keys);
        for (auto it = impl->pooled_unit_keys_.begin(); it != impl->pooled_unit_keys_.end();) {
            if (!b.pooled_unit_keys.count(it->first)) {
                impl->pooled_unit_declarations_.erase(it->first);
                it = impl->pooled_unit_keys_.erase(it);
            } else { ++it; }
        }
        sandbox_bridge_detail::prune_to_keys(impl->file_script_cache, b.file_script_cache_keys);
        for (auto it = impl->static_locals_.begin(); it != impl->static_locals_.end();) {
            auto git = b.static_local_generations.find(it->first);
            if (git == b.static_local_generations.end()) {
                it = impl->static_locals_.erase(it);
            } else {
                if (it->second) { it->second->generation = git->second; }
                ++it;
            }
        }
        if (impl->static_local_sites_.size() > b.static_local_sites_size) {
            impl->static_local_sites_.resize(b.static_local_sites_size);
        }
        const size_t restore_sites = (std::min)(impl->static_local_sites_.size(), b.static_local_site_generations.size());
        for (size_t i = 0; i < restore_sites; ++i) {
            impl->static_local_sites_[i].generation = b.static_local_site_generations[i];
        }
        impl->unplaced_static_locals_ = b.unplaced_static_locals;
        impl->static_locals_used_ = b.static_locals_used;
        impl->static_local_epoch_ = b.static_local_epoch;
        impl->index_pooled_namespace_classes();
        impl->index_pooled_namespace_paths();

        ++impl->definition_epoch_;
        ++impl->class_definition_epoch_;
        ++impl->const_epoch_;
        ++impl->program_union_epoch_;
        ++impl->script_cache_epoch;
        ++impl->layout_generation_;
        impl->string_symbolizer_.bump_env_epoch();
        impl->declared_names_.restore(b.declared_names);
        if (impl->backend) {
            impl->backend->invalidate_sandbox_caches();
            impl->backend->drop_outdated_code();
        }
    } catch (const std::exception& e) {
        if (out_error) { try { *out_error = std::string("restore structural: ") + e.what(); } catch (...) {} }
    } catch (...) {
        if (out_error) { try { *out_error = "restore structural: unknown exception"; } catch (...) {} }
    }
}

detail::sandbox_root_lists engine::sandbox_collect_roots() const {
    detail::sandbox_root_lists out;
    auto collect_env = [&](environment* env) {
        if (!env) { return; }
        const size_t n = env->storage_size();
        for (size_t i = 0; i < n; ++i) {
            if (script_value* cell = env->mutable_cell(i)) { out.root_cells.push_back(cell); }
        }
    };
    collect_env(impl->global_environment_.get());
    for (const auto& [ns_id, ns] : impl->script_namespaces_) {
        if (ns && ns->scope) { collect_env(ns->scope.get()); }
    }
    std::unordered_set<class_definition*> seen_cls;
    auto collect_statics = [&](class_definition* def) {
        if (!def || !seen_cls.insert(def).second) { return; }
        for (auto& [fid, val] : def->static_field_values_) {
            out.static_roots.push_back({def, fid, &val});
        }
    };
    for (const auto& [name, def] : impl->classes) { collect_statics(def.get()); }
    for (const auto& [name, def] : impl->class_registry_.script_classes_) {
        collect_statics(def.get());
    }
    for (const auto& [place, storage] : impl->static_locals_) {
        if (storage) {
            out.root_cells.push_back(&storage->cell);
            out.static_local_applied.emplace_back(&storage->applied, storage->applied);
        }
    }
    // Host-held values (plain held_value and hold_callback) are graph-only roots:
    // we snapshot the heap objects/containers reachable from them, without ever storing raw pointers
    // back to the C++ held_value structs themselves (which the host may destroy or move at any time).
    {
        std::scoped_lock lock(impl->held_lock);
        for (int kind = 0; kind < 2; ++kind) {
            for (held_value* cur = impl->held_head[kind]; cur; cur = cur->next_) {
                out.held_roots.push_back(&static_cast<script_value&>(*cur));
            }
        }
    }
    return out;
}

// The classes whose objects a rollback un-creates: a destroy hook, or a script destructor it disarms
std::vector<class_definition*> engine::sandbox_uncreatable_classes() const {
    std::vector<class_definition*> out;
    engine& self = const_cast<engine&>(*this);
    for (const auto& [name, def] : impl->class_registry_.script_classes_) {
        if (def && ((def->rollback_hook_mask() & class_definition::k_rollback_destroy_hook) || def->chain_declares_destructor(self))) {
            out.push_back(def.get());
        }
    }
    for (const auto& [name, def] : impl->classes) {
        if (def && !def->is_script_class() &&
            (def->rollback_hook_mask() & class_definition::k_rollback_destroy_hook)) {
            out.push_back(def.get());
        }
    }
    return out;
}

void engine::sandbox_invalidate_held_list(const std::vector<held_value*>& targets) noexcept {
    if (targets.empty()) { return; }
    std::unordered_set<held_value*> doomed(targets.begin(), targets.end());
    for (int kind = 0; kind < 2; ++kind) {
        std::vector<script_value> dropped_payloads;
        {
            std::scoped_lock lock(impl->held_lock);
            held_value*& head = impl->held_head[kind];
            held_value* cur = head;
            while (cur) {
                held_value* next = cur->next_;
                if (doomed.count(cur)) {
                    if (cur->previous_) { cur->previous_->next_ = cur->next_; } else if (head == cur) { head = cur->next_; }
                    if (cur->next_) { cur->next_->previous_ = cur->previous_; }
                    cur->previous_ = cur->next_ = nullptr;
                    cur->engine_ = nullptr;
                    cur->outlived_ = 2;
                    dropped_payloads.push_back(std::move(static_cast<script_value&>(*cur)));
                    static_cast<script_value&>(*cur) = script_value::outlived();
                }
                cur = next;
            }
        }
        dropped_payloads.clear();
    }
}

const std::unordered_set<std::string>* engine::sandbox_script_class_names(const std::shared_ptr<const void>& baseline) const noexcept {
    if (!baseline) { return nullptr; }
    return &static_cast<const sandbox_bridge_detail::structural_baseline*>(baseline.get())->script_class_names;
}

bool engine::sandbox_is_scope_holder(const script_value::object_holder* holder) const noexcept {
    if (!holder || !impl) { return false; }
    if (impl->sandbox_scope_type_id_ == UINT64_MAX) {
        if (auto id = impl->string_symbolizer_.find("snapshot_scope")) {
            impl->sandbox_scope_type_id_ = *id;
        } else {
            return false;
        }
    }
    return holder->type_id() == impl->sandbox_scope_type_id_;
}

std::pair<size_t, size_t> engine::sandbox_hot_reload_marks() const noexcept {
    return {hot_reload_field_migrations_, hot_reload_reports_.size()};
}

void engine::sandbox_restore_hot_reload_marks(size_t migrations, size_t reports_size) noexcept {
    hot_reload_field_migrations_ = migrations;
    if (hot_reload_reports_.size() > reports_size) { hot_reload_reports_.resize(reports_size); }
}

size_t engine::sandbox_program_scope_births_size() const noexcept {
    return impl ? impl->program_scope_births_.size() : 0;
}

void engine::sandbox_restore_program_scope_births(size_t births_size) noexcept {
    if (impl && impl->program_scope_births_.size() > births_size) {
        impl->program_scope_births_.resize(births_size);
    }
}

// ============================================================================
// Private clone bridge for engine_clone.cpp
// ============================================================================

void engine::on_clone(std::function<void(engine&)> initializer) {
    impl->on_clone_hook_ = std::move(initializer);
}

void engine::set_clone_function(std::string_view class_name,
                                std::function<std::shared_ptr<void>(const void*, engine*)> fn) {
    auto cls = get_class_definition(std::string(class_name));
    if (!cls) {
        throw runtime_error("engine::set_clone_function(): class '" + std::string(class_name) + "' is not registered");
    }
    set_class_clone_function(cls.get(), std::move(fn));
}

std::shared_ptr<engine> engine::clone() const {
    return clone(impl ? impl->on_clone_hook_ : std::function<void(engine&)>());
}

void engine::clone_setup_target(engine& target, const std::function<void(engine&)>& host_initializer) const {
    target.set_backend(impl->current_backend_type);
    target.impl->permissions_ = impl->permissions_;
    target.impl->untrusted_template_dirs_ = impl->untrusted_template_dirs_;
    target.impl->execution_budget_seconds_ = impl->execution_budget_seconds_;
    target.impl->limits_.copy_config_from(impl->limits_);
    target.memory_cap(memory_cap());
    target.release_recursion_limit(release_recursion_limit());
    target.impl->parallel_thread_count_ = impl->parallel_thread_count_;
    target.impl->output_stream = impl->output_stream;
    target.impl->script_error_handler = impl->script_error_handler;
    target.impl->script_warning_handler = impl->script_warning_handler;
    target.impl->include_paths = impl->include_paths;
    target.impl->confined_roots_ = impl->confined_roots_;
    target.impl->import_behavior = impl->import_behavior;
    target.impl->import_recheck_ticks_ = impl->import_recheck_ticks_;
    target.impl->import_recheck_seconds_ = impl->import_recheck_seconds_;
    target.impl->jaibite_cache_enabled = impl->jaibite_cache_enabled;
    target.impl->jaibite_cache_directory_ = impl->jaibite_cache_directory_;
    target.impl->jaibite_cache_source_root_ = impl->jaibite_cache_source_root_;
    target.strict_parallel_ = strict_parallel_;
    target.impl->root_source_file_ = impl->root_source_file_;
    target.impl->app_data_resolver = impl->app_data_resolver;
    target.impl->app_cache_resolver = impl->app_cache_resolver;
    target.impl->type_proofs_set_ = impl->type_proofs_set_;
    target.impl->parameter_alias_set_ = impl->parameter_alias_set_;
    target.impl->local_alias_set_ = impl->local_alias_set_;
    target.impl->vm_reference_ = impl->vm_reference_;
    target.impl->apply_vm_reference();
    target.register_vm(register_vm_);
    target.register_loops(loop_tier_);
    target.const_writers_possible_ = const_writers_possible_;
    target.inline_word_cutoff_ = inline_word_cutoff_;
    target.leaf_exit_every_ = leaf_exit_every_;
    target.register_slot_limit_ = register_slot_limit_;
    target.inline_forms_ = inline_forms_;
    target.impl->normalize_ = impl->normalize_;
    target.impl->aggregate_lowering_ = impl->aggregate_lowering_;
    target.inline_elements_ = inline_elements_;
    target.impl->static_locals_used_ = impl->static_locals_used_;
    target.impl->unplaced_static_locals_ = impl->unplaced_static_locals_;
    target.impl->static_local_epoch_ = impl->static_local_epoch_;
    target.impl->on_clone_hook_ = host_initializer ? host_initializer : impl->on_clone_hook_;

    if (host_initializer) {
        host_initializer(target);
    } else if (impl->on_clone_hook_) {
        impl->on_clone_hook_(target);
    }
    target.settle_bindings();
}

type_info* engine::clone_remap_type(engine& target, detail::clone_context& ctx, const type_info* src) const {
    if (!src) { return nullptr; }
    auto it = ctx.type_map.find(src);
    if (it != ctx.type_map.end()) { return it->second; }

    type_info* dst = nullptr;
    switch (src->base_type) {
        case script_value_type::jai_int_type:
            if (src->is_enum && !src->type_name.empty()) {
                const uint64_t ename_id = target.impl->string_symbolizer_.intern(src->type_name);
                type_info* val_t = target.note_enum(ename_id, src->type_name, src->enum_numbers, src->enum_names, src->enum_flags);
                dst = src->dynamic_slot ? target.get_type_info_var(val_t) : val_t;
            } else if (src == impl->type_info_uint8_) {
                dst = target.impl->type_info_uint8_;
            } else if (src == impl->type_info_int8_) {
                dst = target.impl->type_info_int8_;
            } else {
                dst = target.impl->type_info_int_;
            }
            break;
        case script_value_type::jai_float_type: dst = target.impl->type_info_float_; break;
        case script_value_type::jai_string_type: dst = target.impl->type_info_string_; break;
        case script_value_type::jai_utf8_string_type: dst = target.impl->type_info_utf8_string_; break;
        case script_value_type::jai_bool_type: dst = target.impl->type_info_bool_; break;
        case script_value_type::jai_char_type: dst = target.impl->type_info_char_; break;
        case script_value_type::jai_null_type: dst = target.impl->type_info_void_; break;
        case script_value_type::jai_any_type: dst = target.impl->type_info_any_; break;
        case script_value_type::jai_invalid_type: dst = target.impl->type_info_invalid_; break;
        case script_value_type::jai_vec2_type: dst = target.impl->type_info_math_[0]; break;
        case script_value_type::jai_vec3_type: dst = target.impl->type_info_math_[1]; break;
        case script_value_type::jai_ivec2_type: dst = target.impl->type_info_math_[2]; break;
        case script_value_type::jai_ivec3_type: dst = target.impl->type_info_math_[3]; break;
        case script_value_type::jai_vec4_type: dst = target.impl->type_info_math_[4]; break;
        case script_value_type::jai_color_type: dst = target.impl->type_info_math_[5]; break;
        case script_value_type::jai_profile_section_type: dst = target.impl->type_info_profile_section_; break;
        case script_value_type::jai_array_type: {
            type_info* elem = src->type_params.empty() ? nullptr : clone_remap_type(target, ctx, src->type_params[0].get());
            dst = target.get_type_info_array(elem);
            if (src->dynamic_slot) { dst = target.get_type_info_var(dst); }
            break;
        }
        case script_value_type::jai_map_type: {
            type_info* kt = src->type_params.size() >= 1 ? clone_remap_type(target, ctx, src->type_params[0].get()) : nullptr;
            type_info* vt = src->type_params.size() >= 2 ? clone_remap_type(target, ctx, src->type_params[1].get()) : nullptr;
            dst = target.get_type_info_map(kt, vt);
            if (src->dynamic_slot) { dst = target.get_type_info_var(dst); }
            break;
        }
        case script_value_type::jai_object_type: {
            if (src->is_coroutine) {
                type_info* yt = src->type_params.empty() ? nullptr : clone_remap_type(target, ctx, src->type_params[0].get());
                dst = target.get_type_info_coroutine(yt);
            } else {
                dst = target.get_type_info_object(src->type_name);
                if (dst && src->local_only) { dst->local_only = true; }
            }
            break;
        }
        case script_value_type::jai_shared_ptr_type: {
            type_info* inner = src->type_params.empty() ? nullptr : clone_remap_type(target, ctx, src->type_params[0].get());
            dst = target.get_type_info_shared_ptr(inner);
            if (src->dynamic_pointee) { dst = target.get_type_info_var(dst); }
            break;
        }
        case script_value_type::jai_weak_ptr_type: {
            type_info* inner = src->type_params.empty() ? nullptr : clone_remap_type(target, ctx, src->type_params[0].get());
            dst = target.get_type_info_weak_ptr(inner);
            break;
        }
        case script_value_type::jai_reference_type: {
            type_info* inner = src->type_params.empty() ? nullptr : clone_remap_type(target, ctx, src->type_params[0].get());
            dst = src->declared_reference ? target.get_type_info_declared_reference(inner)
                                          : target.get_type_info_reference(inner);
            break;
        }
        case script_value_type::jai_function_type: {
            if (src->type_params.empty()) {
                dst = target.impl->type_info_untyped_function_;
            } else {
                type_info* ret = clone_remap_type(target, ctx, src->type_params[0].get());
                std::vector<type_info*> params;
                for (size_t i = 1; i < src->type_params.size(); ++i) {
                    params.push_back(clone_remap_type(target, ctx, src->type_params[i].get()));
                }
                dst = target.get_type_info_function(ret, params);
            }
            break;
        }
        default:
            dst = target.impl->type_info_any_;
            break;
    }
    ctx.type_map.emplace(src, dst);
    return dst;
}

void engine::clone_remap_types_and_asts(engine& target, detail::clone_context& ctx) const {
    const size_t sym_count = impl->string_symbolizer_.size();
    ctx.sym_map.assign(sym_count, UINT64_MAX);
    for (size_t i = 0; i < sym_count; ++i) {
        ctx.sym_map[i] = target.impl->string_symbolizer_.intern(impl->string_symbolizer_.get_string(i));
    }
    auto remap_sym = [&](uint64_t sid) -> uint64_t {
        if (sid == UINT64_MAX) { return UINT64_MAX; }
        if (sid < ctx.sym_map.size()) { return ctx.sym_map[sid]; }
        return target.impl->string_symbolizer_.intern(impl->string_symbolizer_.get_string(sid));
    };

    ctx.type_map.reserve(impl->type_infos_.size() * 2);
    for (const auto& [k, ti] : impl->type_infos_) {
        if (ti && ti->is_enum && ti->base_type == script_value_type::jai_int_type && !ti->dynamic_slot && !ti->type_name.empty()) {
            const uint64_t ename_id = target.impl->string_symbolizer_.intern(ti->type_name);
            target.note_enum(ename_id, ti->type_name, ti->enum_numbers, ti->enum_names, ti->enum_flags);
        }
    }
    for (const auto& [k, ti] : impl->type_infos_) {
        if (ti) { clone_remap_type(target, ctx, ti); }
    }
    for (uint64_t eid : impl->enum_names_) {
        target.impl->enum_names_.insert(remap_sym(eid));
    }

    struct cloned_unit_pair {
        const implementation::script_cache_entry* src = nullptr;
        std::shared_ptr<implementation::script_cache_entry> dst;
        std::vector<const ast_node*> originals;
        std::vector<ast_node*> copies;
    };
    std::unordered_map<const implementation::script_cache_entry*, std::shared_ptr<implementation::script_cache_entry>> entry_map;
    std::vector<cloned_unit_pair> unit_pairs;

    auto index_decl_shared_ptrs = [&](const std::vector<declaration_ptr>& orig_decls,
                                      const std::vector<declaration_ptr>& copy_decls) {
        auto walk = [&](auto&& self, const std::vector<declaration_ptr>& a, const std::vector<declaration_ptr>& b) -> void {
            const size_t n = (std::min)(a.size(), b.size());
            for (size_t i = 0; i < n; ++i) {
                if (!a[i] || !b[i]) { continue; }
                ctx.ast_shared_map.emplace(a[i].get(), b[i]);
                if (a[i]->get_type() == node_type::function_decl && b[i]->get_type() == node_type::function_decl) {
                    const auto* fa = static_cast<const function_decl*>(a[i].get());
                    const auto* fb = static_cast<const function_decl*>(b[i].get());
                    if (fa->body && fb->body) {
                        ctx.ast_shared_map.emplace(fa->body.get(), fb->body);
                        self(self, fa->body->declarations, fb->body->declarations);
                    }
                } else if (a[i]->get_type() == node_type::namespace_decl && b[i]->get_type() == node_type::namespace_decl) {
                    self(self, static_cast<const namespace_decl*>(a[i].get())->declarations,
                         static_cast<const namespace_decl*>(b[i].get())->declarations);
                } else if (a[i]->get_type() == node_type::class_decl && b[i]->get_type() == node_type::class_decl) {
                    const auto* ca = static_cast<const class_decl*>(a[i].get());
                    const auto* cb = static_cast<const class_decl*>(b[i].get());
                    const size_t m = (std::min)(ca->members.size(), cb->members.size());
                    for (size_t j = 0; j < m; ++j) {
                        const auto& ma = ca->members[j].declaration;
                        const auto& mb = cb->members[j].declaration;
                        if (!ma || !mb) { continue; }
                        ctx.ast_shared_map.emplace(ma.get(), mb);
                        if (ma->get_type() == node_type::function_decl && mb->get_type() == node_type::function_decl) {
                            const auto* fa = static_cast<const function_decl*>(ma.get());
                            const auto* fb = static_cast<const function_decl*>(mb.get());
                            if (fa->body && fb->body) {
                                ctx.ast_shared_map.emplace(fa->body.get(), fb->body);
                                self(self, fa->body->declarations, fb->body->declarations);
                            }
                        } else if (ma->get_type() == node_type::variable_decl && mb->get_type() == node_type::variable_decl) {
                            const auto* va = static_cast<const variable_decl*>(ma.get());
                            const auto* vb = static_cast<const variable_decl*>(mb.get());
                            if (va->initializer && vb->initializer) {
                                ctx.ast_shared_map.emplace(va->initializer.get(), vb->initializer);
                            }
                        }
                    }
                }
            }
        };
        walk(walk, orig_decls, copy_decls);
    };

    auto clone_cache_entry = [&](const std::shared_ptr<implementation::script_cache_entry>& src_entry)
        -> std::shared_ptr<implementation::script_cache_entry> {
        if (!src_entry) { return nullptr; }
        auto existing = entry_map.find(src_entry.get());
        if (existing != entry_map.end()) { return existing->second; }

        auto dst_entry = std::make_shared<implementation::script_cache_entry>();
        entry_map.emplace(src_entry.get(), dst_entry);

        detail::aggregate_source_view src_view(&src_entry->lowering);

        cloned_unit_pair pair;
        pair.src = src_entry.get();
        pair.dst = dst_entry;

        const std::vector<uint8_t> bytes =
            detail::ast_writer(impl->string_symbolizer_, true, src_entry->source_path)
                .recording(pair.originals)
                .serialize(src_entry->declarations, 0);
        detail::ast_reader reader(bytes.data(), bytes.size(), &target, nullptr, src_entry->source_path);
        reader.trusted();
        reader.recording(pair.copies);
        uint64_t fp = 0;
        dst_entry->declarations = reader.deserialize(fp);

        const size_t n = (std::min)(pair.originals.size(), pair.copies.size());
        for (size_t i = 0; i < n; ++i) {
            if (pair.originals[i] && pair.copies[i]) {
                ctx.ast_raw_map.emplace(pair.originals[i], pair.copies[i]);
                if (pair.originals[i]->get_type() == node_type::lambda_expr &&
                    pair.copies[i]->get_type() == node_type::lambda_expr) {
                    const auto* la = static_cast<const lambda_expr*>(pair.originals[i]);
                    const auto* lb = static_cast<const lambda_expr*>(pair.copies[i]);
                    if (la->body && lb->body) { ctx.ast_shared_map.emplace(la->body.get(), lb->body); }
                }
            }
        }
        index_decl_shared_ptrs(src_entry->declarations, dst_entry->declarations);

        dst_entry->source_path = src_entry->source_path;
        dst_entry->included_as = src_entry->included_as;
        dst_entry->epoch = target.impl->script_cache_epoch;
        dst_entry->last_used = src_entry->last_used;
        dst_entry->unit = src_entry->unit;
        dst_entry->names_text = src_entry->names_text;
        dst_entry->loaded_noted = src_entry->loaded_noted;
        dst_entry->keeps_statics = src_entry->keeps_statics;
        dst_entry->from_bite = src_entry->from_bite;
        dst_entry->constants_gathered = false;
        dst_entry->checked = src_entry->checked;
        dst_entry->checked_epoch = target.impl->check_surface_epoch_;
        dst_entry->checked_union = target.impl->program_union_epoch_;
        dst_entry->check_result = src_entry->check_result;
        dst_entry->old_shape_reads = src_entry->old_shape_reads;
        dst_entry->proof_epoch = src_entry->proof_epoch == UINT64_MAX ? UINT64_MAX : target.impl->check_surface_epoch_;
        dst_entry->autos_typed = src_entry->autos_typed;
        dst_entry->proofs_deferred = src_entry->proofs_deferred;
        dst_entry->proofs_moved = src_entry->proofs_moved;
        dst_entry->deferred_classes = src_entry->deferred_classes;
        dst_entry->closure_epoch = src_entry->closure_epoch == UINT64_MAX ? UINT64_MAX : target.impl->check_surface_epoch_;
        dst_entry->closure_root = src_entry->closure_root;
        dst_entry->closure_filesystem = src_entry->closure_filesystem;
        dst_entry->closure_stamps = src_entry->closure_stamps;
        dst_entry->spliced_stamps = src_entry->spliced_stamps;
        dst_entry->loaded_under = src_entry->loaded_under;
        dst_entry->check_declarations = dst_entry->declarations;
        dst_entry->cache_file = src_entry->cache_file;
        dst_entry->cache_mtime = src_entry->cache_mtime;
        dst_entry->cache_size = src_entry->cache_size;
        dst_entry->cache_stamped = src_entry->cache_stamped;
        dst_entry->identity_known = src_entry->identity_known;
        dst_entry->identity = src_entry->identity;
        dst_entry->context = src_entry->context;
        dst_entry->outside_keyed = src_entry->outside_keyed;
        dst_entry->context_recorded = src_entry->context_recorded;
        dst_entry->stamp_loaded = src_entry->stamp_loaded;
        dst_entry->outside_generics = src_entry->outside_generics;
        dst_entry->asked = src_entry->asked;
        dst_entry->place.names = src_entry->place.names;
        dst_entry->place.around = src_entry->place.around;

        unit_pairs.push_back(std::move(pair));
        return dst_entry;
    };

    for (const auto& [u, lu] : impl->loaded_units_) {
        auto dst_lu = lu;
        dst_lu.entry = clone_cache_entry(lu.entry);
        target.impl->loaded_units_.emplace(u, std::move(dst_lu));
    }
    for (const auto& node : impl->script_cache) {
        auto dst_node = node;
        dst_node.entry = clone_cache_entry(node.entry);
        target.impl->script_cache.push_back(std::move(dst_node));
    }
    for (const auto& [path, node] : impl->file_script_cache) {
        auto dst_node = node;
        dst_node.entry = clone_cache_entry(node.entry);
        target.impl->file_script_cache.emplace(path, std::move(dst_node));
    }
    for (const auto& [key, entry] : impl->literal_script_cache) {
        target.impl->literal_script_cache.emplace(key, clone_cache_entry(entry));
    }
    target.impl->canonical_path_cache = impl->canonical_path_cache;

    struct stamp_remap_ctx {
        const engine* src;
        engine* dst;
        detail::clone_context* ctx;
    };
    stamp_remap_ctx sctx{this, &target, &ctx};
    detail::checker_stamp_remap stamp_remap{
        &sctx,
        [](void* raw, const type_info* p) -> type_info* {
            auto* c = static_cast<stamp_remap_ctx*>(raw);
            return c->src->clone_remap_type(*c->dst, *c->ctx, p);
        },
        [](void* raw, const std::shared_ptr<const function_decl>& orig) -> std::shared_ptr<const function_decl> {
            if (!orig) { return nullptr; }
            auto* c = static_cast<stamp_remap_ctx*>(raw);
            auto it = c->ctx->ast_shared_map.find(orig.get());
            if (it != c->ctx->ast_shared_map.end()) {
                return std::static_pointer_cast<const function_decl>(it->second);
            }
            return nullptr;
        }
    };
    for (auto& pair : unit_pairs) {
        detail::copy_checker_stamps_remapped(pair.originals, pair.copies, stamp_remap);
        if (pair.src->lowering.built) {
            detail::build_aggregate_lowering(target, pair.dst->declarations, pair.dst->lowering);
            if (pair.src->lowering.lowered_view) {
                detail::set_aggregate_view(pair.dst->lowering, true);
            }
            const size_t nsites = (std::min)(pair.src->lowering.sites.size(), pair.dst->lowering.sites.size());
            for (size_t s = 0; s < nsites; ++s) {
                const auto& sa = pair.src->lowering.sites[s];
                const auto& sb = pair.dst->lowering.sites[s];
                if (sa.lowered_body && sb.lowered_body) {
                    ctx.ast_shared_map.emplace(sa.lowered_body.get(), sb.lowered_body);
                }
            }
        }
        target.impl->gather_entry_constants(*pair.dst);
    }

    target.impl->import_cache = impl->import_cache;
    target.impl->declared_names_ = impl->declared_names_;
    target.impl->declared_names_.remap_functions([&](const std::shared_ptr<const function_decl>& held) { return stamp_remap.remap_decl(&sctx, held); });
    target.impl->unit_index_ = impl->unit_index_;
    target.impl->unit_count_ = impl->unit_count_;
    target.impl->unit_runs_ = impl->unit_runs_;
    target.impl->registeredTemplateTypes = impl->registeredTemplateTypes;
    if (!impl->static_locals_.empty() || !impl->static_local_sites_.empty()) {
        std::unordered_map<const detail::static_local_storage*, std::shared_ptr<detail::static_local_storage>> storage_map;
        storage_map.reserve(impl->static_locals_.size() * 2);
        for (const auto& [place, src_storage] : impl->static_locals_) {
            if (!src_storage) { continue; }
            auto dst_storage = std::make_shared<detail::static_local_storage>();
            dst_storage->generation = src_storage->generation;
            dst_storage->applied = src_storage->applied;
            storage_map.emplace(src_storage.get(), dst_storage);
            ctx.static_local_cells.emplace_back(&src_storage->cell, &dst_storage->cell);
            target.impl->static_locals_.emplace(place, std::move(dst_storage));
        }
        target.impl->static_local_sites_.resize(impl->static_local_sites_.size());
        for (size_t i = 0; i < impl->static_local_sites_.size(); ++i) {
            const auto& src_site = impl->static_local_sites_[i];
            auto& dst_site = target.impl->static_local_sites_[i];
            dst_site.generation = src_site.generation;
            if (src_site.storage) {
                auto sit = storage_map.find(src_site.storage.get());
                if (sit != storage_map.end()) {
                    dst_site.storage = sit->second;
                } else {
                    auto dst_storage = std::make_shared<detail::static_local_storage>();
                    dst_storage->generation = src_site.storage->generation;
                    dst_storage->applied = src_site.storage->applied;
                    storage_map.emplace(src_site.storage.get(), dst_storage);
                    ctx.static_local_cells.emplace_back(&src_site.storage->cell, &dst_storage->cell);
                    dst_site.storage = std::move(dst_storage);
                }
            }
        }
        for (const auto& birth : impl->program_scope_births_) {
            if (const auto* src_local = birth.local()) {
                auto sit = storage_map.find(src_local);
                if (sit != storage_map.end() && sit->second) {
                    target.impl->program_scope_births_.push_back(
                        implementation::program_scope_birth::of_local(*sit->second));
                }
            }
        }
    }
    for (const auto& [path, key] : impl->pooled_unit_keys_) {
        auto f_it = target.impl->file_script_cache.find(path);
        if (f_it != target.impl->file_script_cache.end() && f_it->second.entry) {
            target.impl->pool_unit(f_it->second.entry->declarations, path, key);
        } else {
            for (const auto& [u, lu] : target.impl->loaded_units_) {
                if (lu.entry && lu.entry->source_path == path) {
                    target.impl->pool_unit(lu.entry->declarations, path, key);
                    break;
                }
            }
        }
    }
}

uint64_t engine::clone_class_definition_type_id() const noexcept {
    return impl->class_definition_type_id_;
}

std::vector<std::pair<std::string, std::shared_ptr<class_definition>>> engine::clone_host_classes() const {
    std::vector<std::pair<std::string, std::shared_ptr<class_definition>>> out;
    for (const auto& [name, cls] : impl->classes) {
        if (cls && !cls->is_script_class()) { out.emplace_back(name, cls); }
    }
    return out;
}

std::vector<std::pair<std::string, std::shared_ptr<script_class_definition>>> engine::clone_script_classes() const {
    std::vector<std::pair<std::string, std::shared_ptr<script_class_definition>>> out;
    for (const auto& [name, sc] : impl->class_registry_.script_classes_) {
        if (sc) { out.emplace_back(name, sc); }
    }
    return out;
}

void engine::clone_register_script_class(const std::string& name, uint64_t tid, std::shared_ptr<script_class_definition> cls) {
    impl->class_registry_.script_classes_[name] = cls;
    impl->class_registry_.script_classes_by_type_id_[tid] = cls;
    impl->classes[name] = cls;
    impl->classesByTypeId[tid] = cls;
}

bool engine::clone_is_host_function(std::string_view name) const {
    return impl->host_function_names_.count(std::string(name)) != 0;
}

bool engine::clone_is_host_global(std::string_view name) const {
    return impl->host_global_names_.count(std::string(name)) != 0;
}

bool engine::clone_is_const_cell(const script_value* cell) const noexcept {
    return impl->const_cells_.count(cell) != 0;
}

bool engine::clone_is_function_cell(const script_value* cell) const noexcept {
    return impl->function_cells_.count(cell) != 0;
}

void engine::clone_mark_const_cell(const script_value* cell) {
    impl->const_cells_.insert(cell);
}

void engine::clone_mark_function_cell(const script_value* cell) {
    impl->function_cells_.insert(cell);
}

void engine::clone_finish_target(engine& target) const {
    for (const auto& [op_id, ref_id] : target.impl->reflected_operator_ids_) {
        target.impl->refresh_operator_entry(target.impl->string_symbolizer_.get_string(op_id));
    }
    target.impl->string_symbolizer_.bump_env_epoch();
    ++target.impl->definition_epoch_;
    ++target.impl->class_definition_epoch_;
}

} // namespace jai
