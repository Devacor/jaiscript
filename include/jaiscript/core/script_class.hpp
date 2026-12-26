#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <iostream>
#include <climits>

// Include class_definition (extracted from dynamic_binder.hpp for faster compilation)
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/core/overload_resolution.hpp>

// Needed for the inline thunk implementations at the end (execute_callable seam)
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/detail/ast.hpp>

namespace jai {

namespace detail {
    // Every method dispatches dynamically, so redefining a base class method says so with 'override' (the run time's text;
    // the checker reports it at load with a lowercase first letter)
    inline std::string missing_override_text(std::string_view name, std::string_view owner) {
        return "Method '" + std::string(name) + "' redefines '" + std::string(owner) + "::" + std::string(name) + "': mark it 'override'";
    }
    // A constructor's initializer list against the class's bases (C++ [class.base.init]); both backends and the strict checker
    inline constexpr std::string_view k_base_needs_naming = "Class '{0}' must construct base '{1}': it has no default constructor";
    inline constexpr std::string_view k_not_a_base = "Class '{0}' has no base or field '{1}' to initialize";
    inline constexpr std::string_view k_base_named_twice = "Class '{0}' constructs base '{1}' twice";
    inline constexpr std::string_view k_field_named_twice = "Class '{0}' initializes field '{1}' twice";
    inline constexpr std::string_view k_static_in_initializer_list = "Class '{0}' cannot initialize static member '{1}' in a constructor's initializer list";
    inline constexpr std::string_view k_delegation_alone = "A constructor of '{0}' that delegates names nothing else in its initializer list: remove '{1}'";
    // An initializer naming a base: its class name, or the name after the namespace a base declared in one carries
    inline bool initializer_names(std::string_view target, std::string_view base_name) {
        if (target == base_name) { return true; }
        return base_name.size() > target.size() + 2 && base_name.substr(base_name.size() - target.size()) == target &&
               base_name.substr(base_name.size() - target.size() - 2, 2) == "::";
    }
    // `path`: the links that lead from the class back to it, a value field (A.b) or a base (B : A) each
    inline std::string holds_itself_text(std::string_view cls, std::string_view path) {
        return "class '" + std::string(cls) + "' holds itself by value (" + std::string(path) + "): a class value is never null; make one link a 'shared_ptr<" +
               std::string(cls) + ">' (an array or a map of them starts empty)";
    }
    inline std::string diamond_inheritance_text(std::string_view cls, std::string_view shared, std::string_view first, std::string_view second) {
        return "Class '" + std::string(cls) + "' inherits '" + std::string(shared) + "' through both '" + std::string(first) + "' and '" +
               std::string(second) + "' (diamond inheritance is not supported)";
    }
    // A class the host binds keeps its name: the redefinition path is a script class's alone (the declaration and the strict checker)
    inline constexpr std::string_view k_host_class_name_taken =
        "cannot declare class '{0}': the host binds a C++ class of that name; give the script class another name, or derive from it (class Other : {1})";
    inline std::string override_without_base_text(std::string_view name) {
        return "Method '" + std::string(name) + "' marked as override but no base class method found";
    }
    // A parameter's passing mode: by value or by reference (const is no part of a signature: f(const T&) and f(T&) are one function)
    inline bool parameter_by_reference(const parameter& p) {
        return p.is_reference || (p.type && p.type->base_type == script_value_type::jai_reference_type);
    }
    inline std::string parameter_type_spelling(const parameter& p) {
        const type_info* t = p.type && p.type->base_type == script_value_type::jai_reference_type && !p.type->type_params.empty() ? p.type->type_params[0].get() : p.type.get();
        return t ? t->canonical_name() : std::string("auto");
    }
    inline std::string override_signature_spelling(const function_decl& fn) {
        std::string out = (fn.return_type ? fn.return_type->canonical_name() : std::string("auto")) + " " + std::string(fn.name) + "(";
        for (size_t i = 0; i < fn.parameters.size(); ++i) {
            const parameter& p = fn.parameters[i];
            const bool reference = parameter_by_reference(p);
            out += (i ? ", " : "") + std::string(p.is_const ? "const " : "") + parameter_type_spelling(p) + (reference ? "& " : " ") + p.name;
        }
        return out + ")";
    }
    // An override whose parameters are a base overload's but for a passing mode (C++ would not take it as an override): the text,
    // empty when it keeps every mode or no base overload has its parameters
    template <class BaseOverloads>
    std::string override_passing_change_text(const function_decl& fn, std::string_view owner, const BaseOverloads& base) {
        const function_decl* changed = nullptr;
        size_t at = 0;
        for (const auto& candidate : base) {
            const function_decl& b = *candidate;
            if (b.parameters.size() != fn.parameters.size()) { continue; }
            bool same_types = true, same_modes = true;
            size_t first = 0;
            for (size_t i = 0; i < fn.parameters.size() && same_types; ++i) {
                same_types = parameter_type_spelling(fn.parameters[i]) == parameter_type_spelling(b.parameters[i]);
                if (same_types && same_modes && parameter_by_reference(fn.parameters[i]) != parameter_by_reference(b.parameters[i])) { same_modes = false; first = i; }
            }
            if (!same_types) { continue; }
            if (same_modes) { return {}; }
            if (!changed) { changed = &b; at = first; }
        }
        if (!changed) { return {}; }
        return "Override '" + override_signature_spelling(fn) + "' changes how '" + fn.parameters[at].name + "' is passed: '" + std::string(owner) +
               "' declares '" + override_signature_spelling(*changed) + "'; an override keeps each parameter's passing mode";
    }
    // A class bound final (dynamic_binder::final) has no derived class: the class declaration's text and the checker's
    inline std::string final_base_text(std::string_view cls, std::string_view base) {
        return "Class '" + std::string(cls) + "' cannot derive from '" + std::string(base) + "': '" + std::string(base) + "' is final; give '" +
               std::string(cls) + "' a field of type '" + std::string(base) + "' instead";
    }
}

// Forward declarations - class_definition is available since we're included after it's defined
class function_decl;

// Script class definition - now inherits from class_definition!
class script_class_definition : public class_definition {
public:
    // Constructor - takes pre-interned type_id from parser or runtime
    script_class_definition(std::string_view name, uint64_t type_id, engine* eng)
        : class_definition(name, type_id, class_type::script_class, eng) {
        declare_implicit_default_constructor();
    }

    void add_method_from_ast(std::string_view name,
                            std::shared_ptr<function_decl> ast,
                            std::shared_ptr<environment> definition_env,
                            bool is_hot_reload = false) {
        auto eng = get_engine();
        if (!eng) return;
        uint64_t name_id = detail::engine_access::symbolize(*eng, name);
        ast->unit = detail::engine_access::current_unit(*eng);

        // Constructors and destructors don't need override validation
        bool is_constructor = (name == get_name());
        bool is_destructor = (name.size() > 1 && name[0] == '~');   // "~" alone is operator~

        // Find if this method exists in parent classes
        auto method_info = find_method(name);
        if (ast->is_override && method_info.owner_class.get() == this) { method_info = find_inherited_method(name_id, name); }   // past this class's own overload of the name
        
        // Validate override usage (skip for constructors/destructors)
        if (!is_constructor && !is_destructor && ast->is_override && !method_info.owner_class) {
            if (!base_declares_accessor_field(name)) { throw runtime_error(detail::override_without_base_text(name)); }
        } else if (!is_constructor && !is_destructor && ast->is_override) {
            
            if (const auto overloads = method_info.owner_class->script_method_overloads().find(name_id); overloads != method_info.owner_class->script_method_overloads().end()) {
                if (std::string text = detail::override_passing_change_text(*ast, method_info.owner_class->get_name(), overloads->second); !text.empty()) { throw runtime_error(text); }
            }
            // Promote the entire hierarchy to virtual
            // Walk up from the method owner to promote all instances
            auto current = method_info.owner_class;
            while (current) {
                auto* metadata = current->get_method_metadata_mutable(name);
                if (metadata) {
                    if (metadata->is_virtual) {
                        // Already virtual, we're done
                        break;
                    }
                    metadata->is_virtual = true;
                }
                // Check parent for the same method
                current = current->get_parent();
                if (current && !current->has_method(name_id)) {
                    break; // Method doesn't exist higher up
                }
            }
        } else if (!is_constructor && !is_destructor && !is_hot_reload) {
            // Not marked as override (skip check for constructors/destructors, rollback lifecycle hooks, and hot reload)
            if (method_info.owner_class && method_info.owner_class.get() != this &&
                !detail::engine_access::is_rollback_hook_id(*eng, name_id)) {
                throw runtime_error(detail::missing_override_text(name, method_info.owner_class->get_name()));
            }
        }
        
        method_asts_[name_id] = ast;
        add_script_method(name, ast, definition_env);
        method_metadata metadata;
        metadata.is_virtual = ast->is_override || is_destructor;  // Override methods and destructors are virtual
        
        set_method_metadata(name, metadata);
    }
    
    // `override` on _get_x or _set_x over a field x a base declares: the field's access is the base member it takes over
    bool base_declares_accessor_field(std::string_view name) const {
        if (!name.starts_with("_get_") && !name.starts_with("_set_")) { return false; }
        const uint64_t field = detail::engine_access::symbolize(*get_engine(), std::string(name.substr(5)));
        for (const auto& parent : get_parent_classes()) {
            if (parent && parent->chain_declares_field(field)) { return true; }
        }
        return false;
    }

    // Add constructor from AST
    void add_constructor_from_ast(std::shared_ptr<function_decl> ctor_ast) {
        // Store for later reference
        if (auto eng = get_engine()) {
            ctor_ast->unit = detail::engine_access::current_unit(*eng);
            const auto& taken = ctor_ast->parameters;
            if (taken.size() == 1 && taken[0].is_reference && !taken[0].is_const && !ctor_ast->is_explicit) { detail::engine_access::get_type_info_object(*eng, get_name())->converts_places = true; }
        }
        for (const auto& earlier : constructor_asts_) {
            if (detail::differs_only_by_reference(ctor_ast->parameters, earlier->parameters)) [[unlikely]] {
                throw runtime_error(detail::reference_only_overload_text(get_name(), ctor_ast->parameters, earlier->parameters, earlier->location.line));
            }
        }
        constructor_asts_.push_back(ctor_ast);

        // The constructor is already added to the environment by visit_class_decl
        // We just need to store it for potential VM compilation
    }

    // Add destructor from AST
    void add_destructor_from_ast(std::shared_ptr<function_decl> dtor_ast,
                                std::shared_ptr<environment> definition_env) {
        destructor_ast_ = dtor_ast;

        // Add as a special method (will be marked virtual automatically)
        add_method_from_ast("~" + get_name(), dtor_ast, definition_env);
    }
    
    // Get ASTs for VM compilation
    // a reload's method, which add_method_from_ast's declaration checks leave to the reload's own verification
    void keep_method_ast(uint64_t name_id, std::shared_ptr<function_decl> ast) { method_asts_[name_id] = std::move(ast); }
    const std::map<uint64_t, std::shared_ptr<function_decl>>& get_method_asts() const {
        return method_asts_;
    }
    
    const std::vector<std::shared_ptr<function_decl>>& get_constructor_asts() const {
        return constructor_asts_;
    }

    // The class declares the constructor now: one of its overloads or its implicit default (a reload replaces both)
    bool declares_constructor(const function_decl* ctor) const noexcept {
        if (ctor->shortens) { ctor = ctor->shortens; }
        if (ctor == implicit_default_ctor_.get()) { return true; }
        for (const auto& declared : constructor_asts_) {
            if (declared.get() == ctor) { return true; }
        }
        return false;
    }

    // The constructor overloads declared under private: (or protected:), set with the class's access labels
    void set_private_constructors(std::vector<const function_decl*> ctors) { private_ctors_ = std::move(ctors); }
    bool constructor_is_private(const function_decl* ctor) const noexcept {
        for (const function_decl* p : private_ctors_) {
            if (p == ctor) { return true; }
        }
        return false;
    }
    
    std::shared_ptr<function_decl> get_destructor_ast() const {
        return destructor_ast_;
    }

    // The scope of the namespace that declares the class, where its implicit construction reads names; null at program scope
    void set_namespace_scope(std::shared_ptr<environment> scope) { namespace_scope_ = std::move(scope); }
    const std::shared_ptr<environment>& namespace_scope() const noexcept { return namespace_scope_; }

    // C++ implicit construction: a base chain that runs code (a declared constructor or a C++ class above) must be
    // constructed by a class that declares no constructor of its own
    // Some base runs code when the class is constructed: a C++ base, or a script base with a constructor or such a base of its own
    bool base_needs_construction() const {
        for (const auto& parent : get_parent_classes()) {
            if (!parent) { continue; }
            if (!parent->is_script_class()) { return true; }
            const auto& script_parent = static_cast<const script_class_definition&>(*parent);
            if (!script_parent.get_constructor_asts().empty() || script_parent.base_needs_construction()) { return true; }
        }
        return false;
    }

    // A constructor's initializer list as it runs: one naming none over a base that needs construction is `: super()`
    const std::vector<constructor_initializer>& effective_initializers(const function_decl& ctor) const {
        if (ctor.initializers.empty() && base_needs_construction()) { return implicit_default_ctor_->initializers; }
        return ctor.initializers;
    }

    // The implicitly-declared default constructor: no parameters, an empty body, `: super()` over a base. Built with the
    // declaration and never by a construction, so the workers of a parallel region constructing at once only read it. By value:
    // a construction holds the one it runs through a reload that declares the class again
    std::shared_ptr<function_decl> implicit_default_constructor() const { return implicit_default_ctor_; }

    // (Re)declares it from the class's name, unit and bases: at birth, when a reload clears the old one (a fresh identity, so
    // the old one stops being declared) and once the declaration has set the bases and unit
    void declare_implicit_default_constructor() {
        auto eng = get_engine();
        if (!eng) { return; }
        auto [name_id, name_view] = detail::engine_access::get_symbolizer(*eng)->intern_with_view(get_name());
        auto ctor = std::make_shared<function_decl>(source_location{}, name_view, name_id);
        ctor->body = std::make_shared<block_stmt>(source_location{}, std::vector<declaration_ptr>{});
        if (!get_parent_classes().empty()) { ctor->initializers.emplace_back("super", std::vector<expression_ptr>{}); }
        ctor->unit = unit();
        ctor->shared_params_cache = std::make_shared<const std::vector<parameter>>();
        implicit_default_ctor_ = std::move(ctor);
        auto copy = std::make_shared<function_decl>(source_location{}, name_view, name_id);
        copy->parameters.emplace_back(get_type_info(), "other", true, true);
        copy->unit = unit();
        implicit_copy_ctor_ = std::move(copy);
    }

    // The implicitly-declared copy constructor's signature, T(const T&): the candidate a one-argument construction from an object
    // of the class scores against the declared constructors (detail::implicit_copy_construction); it has no body, the copy is the value's
    const std::shared_ptr<function_decl>& implicit_copy_constructor() const { return implicit_copy_ctor_; }

    // A construction from one object of exactly this class, held as a value, takes the implicit copy: no declared constructor is from the class
    // itself, and nothing the object holds by value refuses a copy (the general construction raises that). Whether the copy runs code is
    // value_tree_runs_copy_constructor's to say. False in a parallel region the barrier did not prime it for
    bool picks_implicit_copy() const;
    
    // A field initializer, run at construction in source declaration order: an initializer may read a sibling field
    void add_field_initializer_ast(uint64_t field_id, expression_ptr initializer) {
        for (auto& [id, ast] : field_initializer_asts_) {
            if (id == field_id) { ast = initializer; return; }
        }
        field_initializer_asts_.emplace_back(field_id, initializer);
    }

    // Get field initializer AST (for instance construction)
    expression_ptr get_field_initializer_ast(uint64_t field_id) const {
        for (const auto& [id, ast] : field_initializer_asts_) {
            if (id == field_id) return ast;
        }
        return nullptr;
    }

    // Get all field initializer ASTs (in declaration order)
    const std::vector<std::pair<uint64_t, expression_ptr>>& get_field_initializer_asts() const {
        return field_initializer_asts_;
    }

    // Construction fast path: every field initializer in the script chain is a scalar
    // literal (the shape evaluate_field_initializers stamps without evaluating), so a
    // construction with no initializer list never consults its init env. A literal into a class value field
    // runs that class's converting constructor and a float literal into an int field is refused, so neither is such a shape. Memo under
    // method_epoch (a reload re-adds the ASTs after clear_asts and bumps it)
    // Instance-plan hooks (class_definition::instance_plan): the plan is valid only for a
    // constant-only chain, and each initializer's value is what the stamp pass would store
    bool chain_literal_plan_ok() const override { return chain_initializers_all_literal(); }
    std::optional<script_value> enum_constant_initializer(uint64_t field_id, const expression* ast, engine* eng) const;
    std::optional<script_value> constant_initializer_value(uint64_t field_id, const expression* ast, engine* eng) const;
    std::optional<script_value> constant_initializer_for(uint64_t id, engine* eng) const override {
        for (const auto& [fid, ast] : field_initializer_asts_) {
            if (fid == id) { return ast ? constant_initializer_value(id, ast.get(), eng) : std::nullopt; }
        }
        return std::nullopt;
    }
    // A null initializer the stamp passes may store untouched: the field's slot holds null (an int's refuses it, a bool's reads it false)
    bool null_initializer_stored_as_is(uint64_t field_id) const {
        const type_info_ptr declared = get_field_declared_type(field_id);
        if (!declared) { return true; }
        switch (declared->base_type) {
            case script_value_type::jai_any_type: case script_value_type::jai_shared_ptr_type:
            case script_value_type::jai_weak_ptr_type: case script_value_type::jai_function_type: return true;
            default: return false;
        }
    }
    // A string literal the stamp passes may store sharing its node: the field is untyped, var or string (the write gate unshares it)
    bool string_literal_stored_as_is(uint64_t field_id) const {
        const type_info_ptr declared = get_field_declared_type(field_id);
        return !declared || declared->base_type == script_value_type::jai_any_type || declared->base_type == script_value_type::jai_string_type;
    }
    bool literal_takes_the_declaration_rows(uint64_t field_id, size_t literal_kind) const {
        const type_info_ptr declared = get_field_declared_type(field_id);
        if (!declared) { return false; }
        if (declared->base_type == script_value_type::jai_object_type && !declared->is_enum) { return true; }
        return literal_kind == script_value::TYPEID_FLOAT && declared->base_type == script_value_type::jai_int_type;
    }
    // a field initializer the constant stamp stores without evaluating it (scalar/string/null literal, enum default, or enum constant)
    bool literal_initializer_stamps(uint64_t field_id, const expression* ast) const {
        if (!ast) { return false; }
        if (ast->get_type() == node_type::literal_expr) {
            const size_t li = static_cast<const literal_expr*>(ast)->value.raw_storage_index();
            return ((li == script_value::TYPEID_INT || li == script_value::TYPEID_FLOAT || li == script_value::TYPEID_BOOL || li == script_value::TYPEID_CHAR) &&
                    !literal_takes_the_declaration_rows(field_id, li)) ||
                   (li == script_value::TYPEID_NULL && null_initializer_stored_as_is(field_id)) ||
                   (li == script_value::TYPEID_STRING && string_literal_stored_as_is(field_id));
        }
        return enum_constant_initializer(field_id, ast, get_engine()).has_value();
    }
    // The chain's field initializers in the order they run (the bases' first, this class's from `own` on), each as the native step that leaves what
    // it does, or none where it runs code. Filled per definition epoch and layout (detail::default_plan_of)
    struct default_step {
        enum class kind : uint8_t { none, constant, program_const, math, array, map, object };
        kind makes = kind::none;
        uint32_t slot = UINT32_MAX;                      // in this class's layout
        uint64_t field = 0;
        uint64_t symbol = 0;                             // program_const: the name read
        script_value value{std::monostate{}, nullptr};   // constant: as the field holds it
        type_info_ptr declared;
        script_class_definition* value_class = nullptr;  // object
    };
    struct default_plan {
        uint64_t epoch = UINT64_MAX;
        uint64_t version = 0;
        size_t own = 0;
        uint32_t depth = 0;                              // how deep its class values nest
        bool native = false;                             // every initializer has a step and no base a constructor: a default construction runs no code
        std::vector<default_step> steps;
    };
    default_plan& default_plan_memo() const noexcept { return default_plan_; }
    void release_values_for_teardown() noexcept override {
        class_definition::release_values_for_teardown();
        default_plan_ = default_plan{};
    }
    bool chain_initializers_all_literal() const {
        if (literal_memo_epoch_ != method_epoch() || literal_memo_count_ != field_initializer_asts_.size()) {
            assert(!(get_engine() && detail::engine_access::parallel_region_active(*get_engine())) && "a parallel worker writes the class's literal-chain memo (prime it at region start)");
            bool all = true;
            for (const auto& parent : get_parent_classes()) {
                if (parent && parent->is_script_class() &&
                    !std::static_pointer_cast<script_class_definition>(parent)->chain_initializers_all_literal()) {
                    all = false;
                    break;
                }
            }
            for (size_t i = 0; all && i < field_initializer_asts_.size(); ++i) {
                const auto& ast = field_initializer_asts_[i].second;
                all = !ast || literal_initializer_stamps(field_initializer_asts_[i].first, ast.get());
            }
            assert(memo_fill_outside_region() && "the literal-chain verdict filled inside a parallel region: the barrier primes it (prime_construction_memos)");
            literal_memo_ = all;
            literal_memo_epoch_ = method_epoch();
            literal_memo_count_ = field_initializer_asts_.size();
        }
        return literal_memo_;
    }

    // A redefinition that can fail after it began editing the class is undone from a copy taken first (class_registry.cpp
    // define_script_class): the copy holds the definition as it stood and registers no instance. reject_redefinition puts it
    // back, keeping what the edit may not take away: the live instances, the derived classes, the field slots, the statics'
    // current values and the generic method instances; every epoch moves past both states.
    std::unique_ptr<script_class_definition> redefinition_snapshot() const;
    void reject_redefinition(const script_class_definition& before);

    // Clear all stored ASTs (for hot reload)
    void clear_asts() {
        // Both backend reload builders enter here before mutating the old class.
        // Recover surviving worker copies before a fallible retry can leave mixed ASTs.
        if (auto eng = get_engine()) { detail::engine_access::recover_parallel_registrations(*eng); }
        method_asts_.clear();
        constructor_asts_.clear();
        destructor_ast_.reset();
        declare_implicit_default_constructor();
        field_initializer_asts_.clear();
    }

protected:
    script_class_definition(const script_class_definition&);
    script_class_definition& operator=(const script_class_definition&);

private:
    friend class engine;
    // Store ASTs for potential VM compilation (keyed by name_id for efficiency)
    std::map<uint64_t, std::shared_ptr<function_decl>> method_asts_;
    std::vector<std::shared_ptr<function_decl>> constructor_asts_;
    std::vector<const function_decl*> private_ctors_;
    std::shared_ptr<function_decl> destructor_ast_;
    std::shared_ptr<function_decl> implicit_default_ctor_;
    std::shared_ptr<function_decl> implicit_copy_ctor_;
    std::shared_ptr<environment> namespace_scope_;
    // Vector (not map) to preserve source declaration order for field initializers.
    std::vector<std::pair<uint64_t, expression_ptr>> field_initializer_asts_;
    mutable uint64_t literal_memo_epoch_ = UINT64_MAX;
    mutable size_t literal_memo_count_ = SIZE_MAX;
    mutable bool literal_memo_ = false;
    mutable default_plan default_plan_;
    mutable uint64_t picks_copy_epoch_ = UINT64_MAX;   // picks_implicit_copy's answer, per class definitions
    mutable bool picks_copy_ = false;
};

// Instance-method dispatcher body (declared in execution_backend.hpp). Resolves the
// overload against the live class every call (hot reload) and executes through the
// current backend; args[0] is the 'this' receiver.
inline checked_result<script_value> script_method_dispatch::operator()(const std::vector<script_value>& args) const {
    if (args.empty()) {
        return checked_result<script_value>(make_error_code(runtime_error_code::this_outside_method), "Method called without 'this' object");
    }
    return invoke(args[0], args, 1);
}

inline checked_result<const std::shared_ptr<function_decl>*> script_method_dispatch::resolve(const std::vector<script_value>& args,
                                                                                              size_t first) const {
    const size_t argc = args.size() - first;
    if (resolved_memo && resolved_memo_epoch == cls->method_epoch() && resolved_memo_argc == argc) { return resolved_memo; }
    const bool region = eng && detail::engine_access::parallel_region_active(*eng);
    auto resolved = region ? cls->resolve_method_overload_shared(name_id, args.data() + first, argc)
                           : cls->resolve_method_overload_ref(name_id, args.data() + first, argc);
    if (resolved && !region && cls->method_arity_decides(name_id, argc)) {
        resolved_memo = resolved.value();
        resolved_memo_epoch = cls->method_epoch();
        resolved_memo_argc = argc;
    }
    return resolved;
}

inline checked_result<script_value> script_method_dispatch::invoke(const script_value& this_obj, const std::vector<script_value>& args,
                                                                   size_t first, bool host_call) const {
    auto resolved = resolve(args, first);
    if (!resolved) {
        return resolved.error_value();
    }

    execution_backend* backend = eng ? detail::engine_access::calling_backend(*eng) : nullptr;
    if (!backend) {
        return checked_result<script_value>(make_error_code(runtime_error_code::engine_destroyed), "Engine backend unavailable");
    }

    const std::shared_ptr<function_decl>& ast = *resolved.value();
    if ((backend->is_executing() || backend->is_unwinding()) && !detail::engine_access::restoring_data(*eng)) {
        detail::engine_access::run_pin pin(host_call ? eng : nullptr);
        return backend->execute_method_from(*this, ast, this_obj, args, first);
    }
    struct call {
        const script_method_dispatch& dispatch; const std::shared_ptr<function_decl>& ast; const script_value& this_obj;
        const std::vector<script_value>& args; size_t first;
    } c{*this, ast, this_obj, args, first};
    return detail::engine_access::checked_host_entry(*eng, [](execution_backend& be, void* ctx) {
        auto* cc = static_cast<call*>(ctx);
        return be.execute_method_from(cc->dispatch, cc->ast, cc->this_obj, cc->args, cc->first);
    }, &c, host_call);
}

// Implementation of add_script_method. The stored dispatcher captures only
// (engine*, backend-neutral payload) and resolves the live backend at call time.
inline void class_definition::add_script_method(std::string_view name, std::shared_ptr<function_decl> ast, std::shared_ptr<environment> definition_env) {
    engine* eng = get_engine();
    if (!eng) return;
    if (ast && ast->is_coroutine) { coroutine_methods_ = true; }

    // Track if this is a property getter for fast-path optimization
    if (name.size() > 5 && name.substr(0, 5) == "_get_") {
        has_property_getters_ = true;
    }

    uint64_t name_id = detail::engine_access::symbolize(*eng, name);
    const bool accessor_added = (name.starts_with("_get_") || name.starts_with("_set_")) && methods_.find(name_id) == methods_.end();

    // Store the AST in method_overloads_ for type-based resolution
    if (auto stamping = get_engine()) { ast->unit = detail::engine_access::current_unit(*stamping); }
    for (const auto& earlier : method_overloads_[name_id]) {
        if (detail::same_run_redefinition(*earlier, *ast)) [[unlikely]] {
            throw runtime_error(detail::duplicate_definition_text(name, ast->parameters, earlier->location.line));
        }
        if (detail::differs_only_by_reference(ast->parameters, earlier->parameters)) [[unlikely]] {
            throw runtime_error(detail::reference_only_overload_text(name, ast->parameters, earlier->parameters, earlier->location.line));
        }
    }
    method_overloads_[name_id].push_back(ast);

    // Invalidate overload resolution cache for this method name (new overload may change resolution)
    for (auto it = overload_resolution_cache_.begin(); it != overload_resolution_cache_.end(); ) {
        if (it->first.name_id == name_id) {
            it = overload_resolution_cache_.erase(it);
        } else {
            ++it;
        }
    }

    // Capture shared_ptr to this class definition for overload resolution
    // (intentional lifetime cycle: methods_ -> thunk -> class_def keeps the class alive
    // for bound-method copies)
    std::shared_ptr<class_definition> class_def = shared_from_this();

    methods_.insert_or_assign(name_id, script_value::make_function(
        script_method_dispatch{eng, class_def, name_id, definition_env}, eng));
    if (name.size() >= 18 && name[0] == 'o') [[unlikely]] {
        detail::engine_access::note_rollback_hook(*eng, name, name_id);
    }
    if (accessor_added) {
        // the property's own name: reflection asks for it without interning what it is asked for, and a setter alone never mentions it
        if (name.size() > 5) { detail::engine_access::symbolize(*eng, name.substr(5)); }
        bump_field_shape_epoch();
    }
    bump_method_epoch();
}

inline checked_result<script_value> script_static_method_dispatch::call(const std::vector<script_value>& args, bool host_call) const {
    execution_backend* backend = eng ? detail::engine_access::get_execution_backend(*eng) : nullptr;
    if (!backend) {
        return checked_result<script_value>(make_error_code(runtime_error_code::engine_destroyed), "Engine backend unavailable");
    }
    script_callable payload;
    payload.kind = script_callable::kind_type::static_method;
    payload.more().ast = fallback;
    payload.more().cls = cls;
    payload.more().definition_env = definition_env;
    const auto& table = cls->script_static_method_overloads();
    const auto it = table.find(name_id);
    if (it != table.end() && it->second.size() > 1) {
        const auto verdict = score_declarations(it->second, args.data(), args.size(), eng);
        if (verdict.rival) [[unlikely]] { return detail::ambiguous_call(name_id, (*verdict.best)->parameters, (*verdict.rival)->parameters, args.data(), args.size(), eng); }
        if (verdict.best) { payload.more().ast = *verdict.best; }
    }
    if ((backend->is_executing() || backend->is_unwinding()) && !detail::engine_access::restoring_data(*eng)) {
        detail::engine_access::run_pin pin(host_call ? eng : nullptr);
        return backend->execute_callable(payload, args);
    }
    struct call { const script_callable& payload; const std::vector<script_value>& args; } c{payload, args};
    return detail::engine_access::checked_host_entry(*eng, [](execution_backend& be, void* ctx) {
        auto* cc = static_cast<call*>(ctx);
        return be.execute_callable(cc->payload, cc->args);
    }, &c, host_call);
}

// Implementation of add_static_script_method. Same engine*+payload pattern; overloads
// are resolved over static_method_overloads_ with the shared resolver, falling back to
// the mint-time AST when nothing matches (preserving the old last-registered behavior).
inline void class_definition::add_static_script_method(std::string_view name, std::shared_ptr<function_decl> ast, std::shared_ptr<environment> definition_env) {
    engine* eng = get_engine();
    if (!eng) return;

    // Track if this is a property getter for fast-path optimization
    if (name.size() > 5 && name.substr(0, 5) == "_get_") {
        has_property_getters_ = true;
    }

    uint64_t name_id = detail::engine_access::symbolize(*eng, name);

    // Capture shared_ptr to this class definition (C++ scope rules for static methods)
    std::shared_ptr<class_definition> class_def = shared_from_this();

    // Store in overloads map for arity-aware lookup
    uint64_t method_name_id = ast->name_id;
    if (method_name_id == UINT64_MAX) {
        method_name_id = name_id;
    }
    if (auto stamping = get_engine()) { ast->unit = detail::engine_access::current_unit(*stamping); }
    for (const auto& earlier : static_method_overloads_[method_name_id]) {
        if (detail::same_run_redefinition(*earlier, *ast)) [[unlikely]] {
            throw runtime_error(detail::duplicate_definition_text(name, ast->parameters, earlier->location.line));
        }
        if (detail::differs_only_by_reference(ast->parameters, earlier->parameters)) [[unlikely]] {
            throw runtime_error(detail::reference_only_overload_text(name, ast->parameters, earlier->parameters, earlier->location.line));
        }
    }
    static_method_overloads_[method_name_id].push_back(ast);

    static_methods_.insert_or_assign(name_id, script_value::make_function(
        script_static_method_dispatch{eng, class_def, method_name_id, definition_env, ast}, eng));
    bump_method_epoch();
}

// Implementation of has_static_method_with_arity (needs full function_decl definition)
inline bool class_definition::has_static_method_with_arity(uint64_t name_id, size_t arity) const {
    // Check script method overloads (have full AST)
    auto it = static_method_overloads_.find(name_id);
    if (it != static_method_overloads_.end()) {
        for (const auto& func_decl : it->second) {
            if (arity_accepts(func_decl->parameters, arity)) {   // trailing defaults widen
                return true;
            }
        }
    }

    return arity != SIZE_MAX && static_method_arity(name_id) == arity;
}

// A defaulted-parameter constructor is NOT a converting
// constructor (deliberate C++ divergence) - implicit conversion requires a TRUE
// one-parameter constructor; opt in with a delegating overload
// (Money(int a) : this(a, 0) {}). Explicit construction keeps the arity window.
// Host-registered classes are unaffected (their ctor overloads are exact-arity).
inline bool has_true_single_param_conversion_ctor(const std::shared_ptr<class_definition>& def) {
    auto script_def = std::dynamic_pointer_cast<script_class_definition>(def);
    if (!script_def) { return true; }   // host classes: the dispatcher stays authoritative
    for (const auto& ctor_ast : script_def->get_constructor_asts()) {
        if (ctor_ast->parameters.size() == 1) { return true; }
    }
    return false;
}

// Collect a class declaration's private:/protected: labels into the runtime access map
// (both backends call this from their class-decl execution — parity by construction).
// A labeled constructor is recorded by overload: enforce_constructor_access checks the one overload resolution picks.
template<typename Symbolizer>
inline void apply_member_access_labels(class_definition& def, const class_decl& decl, Symbolizer& symbols) {
    std::unordered_map<uint64_t, access_level> nonpublic;
    std::vector<const function_decl*> private_ctors;
    for (const auto& member : decl.members) {
        if (member.visibility == class_decl::Public || !member.declaration) continue;
        uint64_t id = UINT64_MAX;
        if (member.declaration->get_type() == node_type::variable_decl) {
            auto* vd = static_cast<variable_decl*>(member.declaration.get());
            id = vd->name_id != UINT64_MAX ? vd->name_id : symbols.intern(std::string(vd->name));
        } else if (member.declaration->get_type() == node_type::function_decl) {
            auto* fd = static_cast<function_decl*>(member.declaration.get());
            if (fd->name == decl.name) {
                private_ctors.push_back(fd);
                continue;
            }
            id = fd->name_id != UINT64_MAX ? fd->name_id : symbols.intern(std::string(fd->name));
        }
        if (id != UINT64_MAX) {
            nonpublic.emplace(id, member.visibility == class_decl::Private
                                      ? access_level::private_access
                                      : access_level::protected_access);
        }
    }
    def.set_nonpublic_members(std::move(nonpublic));
    class_definition::nested_type_map nested;
    for (const auto& type : decl.nested_types) { nested.emplace(type.name, type.visibility != class_decl::Public); }
    def.set_nested_types(std::move(nested));
    if (def.is_script_class()) {
        static_cast<script_class_definition&>(def).set_private_constructors(std::move(private_ctors));
    }
}

// Constructor access, enforce_member_access's rule applied to the overload resolution picked (both backends call it
// verbatim before an instance exists): a private constructor is callable from its class, every class derived from it and the classes declared in these.
// caller_context() answers the calling code's class, asked only when the overload is private
template<typename CallerContext>
inline checked_result<void> enforce_constructor_access(const script_class_definition& cls, const function_decl* ctor,
                                                       CallerContext&& caller_context) {
    if (!cls.constructor_is_private(ctor)) {
        return {};
    }
    const class_definition* ctx = caller_context();
    if (ctx && ctx->reaches_private_of(&cls)) {
        return {};
    }
    return checked_result<void>(make_error_code(runtime_error_code::access_violation),
        "Cannot access private constructor of class '{0}'", cls.get_type_id());
}

inline bool converting_constructor_takes(const script_value& arg, const type_info& target, engine* eng) {
    auto cls = detail::engine_access::get_class_definition(eng, target.type_name);
    if (!cls || !cls->is_script_class()) { return false; }
    for (const auto& ctor : static_cast<const script_class_definition&>(*cls).get_constructor_asts()) {
        if (ctor->parameters.size() == 1 && !ctor->is_explicit && parameter_admits(ctor->parameters[0], arg)) { return true; }
    }
    return false;
}

} // namespace jai

namespace jai::detail {

// the body a class's static method value runs where the class declares one overload of the name: that declaration's; null for any other value
inline const block_stmt* static_method_body(const script_value& method) {
    if (!method.is_function()) { return nullptr; }
    const auto* dispatch = method.as_function().target<script_static_method_dispatch>();
    if (!dispatch || !dispatch->cls) { return nullptr; }
    const auto& table = dispatch->cls->script_static_method_overloads();
    const auto it = table.find(dispatch->name_id);
    return it != table.end() && it->second.size() == 1 && it->second[0] ? it->second[0]->body.get() : nullptr;
}

} // namespace jai::detail
