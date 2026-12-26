#pragma once

#ifndef __JAISCRIPT_DETAIL_AST_HPP__
#define __JAISCRIPT_DETAIL_AST_HPP__

#include <jaiscript/core/types.hpp>
#include <jaiscript/core/type_info.hpp>
#include <jaiscript/core/value.hpp>
#include <jaiscript/core/checked_result.hpp>
#include "lexer.hpp"
#include "generics.hpp"
#include "conversion_operator.hpp"
#include <initializer_list>
#include <memory>
#include <vector>
#include <string>
#include <tuple>
#include <cstdint>
#include <map>
#include <unordered_map>

namespace jai {

    // Forward declarations
    class ast_node;
    class expression;
    class statement;
    class declaration;
    struct script_defined_function;   // environment.hpp; node mint caches hold it opaquely
    class class_definition;           // class_definition.hpp; node caches hold it by raw pointer
    namespace detail::regex { class compiled; }   // detail/regex.hpp; a constant pattern's compile, engine-independent

    using ast_node_ptr = std::shared_ptr<ast_node>;
    using expression_ptr = std::shared_ptr<expression>;
    using statement_ptr = std::shared_ptr<statement>;
    using declaration_ptr = std::shared_ptr<declaration>;
    
    // Forward declarations for switch statement components
    class switch_stmt;
    class case_stmt;
    class default_stmt;
    class fallthrough_stmt;
    class block_stmt;

    using switch_stmt_ptr = std::shared_ptr<switch_stmt>;
    using case_stmt_ptr = std::shared_ptr<case_stmt>;
    using default_stmt_ptr = std::shared_ptr<default_stmt>;
    using fallthrough_stmt_ptr = std::shared_ptr<fallthrough_stmt>;
    
    // Node type enum for switch-based dispatch (faster than virtual calls)
    enum class node_type : uint8_t {
        // Expressions (0-19)
        literal_expr = 0,
        identifier_expr,
        binary_expr,
        unary_expr,
        assignment_expr,
        call_expr,
        member_expr,
        lambda_expr,
        new_expr,
        ternary_expr,
        array_literal_expr,
        map_literal_expr,
        this_expr,
        super_expr,
        throw_expr,
        yield_expr,
        include_expr,   // include in expression position: evaluates to the file's result
        cast_expr,      // cast<T>(e) / cast<T&>(e) / cast<shared_ptr<T>>(e)
        import_expr,    // import(...): the call form, true when a module (re)ran

        // Statements (20-39)
        expression_stmt = 20,
        block_stmt,
        if_stmt,
        while_stmt,
        for_stmt,
        range_for_stmt,
        return_stmt,
        break_stmt,
        continue_stmt,
        try_stmt,
        switch_stmt,
        case_stmt,
        default_stmt,
        fallthrough_stmt,
        parallel_for_stmt,   // parallel_for (auto& x : arr) { ... } - in-place fork-join

        // Declarations (40-59)
        variable_decl = 40,
        function_decl,
        class_decl,
        namespace_decl,
        expression_decl,
        statement_decl,
        include_decl,
        import_decl,
        enum_decl,
        destructuring_decl,
        extern_decl,      // extern [type | function] name; - a name defined outside the program
        generic_decl,           // class Name<T> / T name<T>(...): a generic's declaration, kept as its tokens
        generic_instance_decl,  // the instance a unit asks for: its declarations follow it
    };

    // The checker's const verdict at a write or a binding, stamped by every walk: const_raises makes the node
    // raise `text` (an assignment after its right side runs, everything else when reached); const_runtime leaves the decision
    // to the run time (a path through a var: detail/const_rules.hpp); const_key_runtime: the path's root may be a map's key (a range-for
    // over a container the checker cannot type), and the run time raises when it is one; const_unresolved: a store whose root names
    // nothing the checker found (a name a dynamic import or another unit declares later), where the run time reads the name's const
    // mark and, on a const, decides as const_runtime does. A later check of the node keeps it: the code compiled from it reads the mark.
    // const_bound: an auto& over a path its writes may find elsewhere; whether it names a const is found where it binds, for its writes to ask
    inline constexpr uint8_t const_none = 0, const_raises = 1, const_runtime = 2, const_key_runtime = 3, const_unresolved = 4, const_bound = 5;
    struct const_site {
        uint8_t verdict = const_none;
        uint16_t argument = UINT16_MAX;   // a call's site about its argument at this position, not its receiver
        bool key = false;                 // the write goes through a map's key: a call names what the dispatched method does
        bool by_arguments = false;        // the call's arguments pick between overloads that write and ones that do not: judged behind them
        std::shared_ptr<const std::string> text;
        uint64_t text_id = 0;   // the text interned at stamp time
        uint64_t host_text_id = 0;   // a call's text when its receiver resolves the method to a C++ one bound non-const
        // What the run time asks beside the path, in the frame the node runs in. const_key_runtime: what makes the root a key, a structured
        // binding's loop variable holding a map cursor, or a pair's first holding a key's view (detail::const_origin_names_key). Else the
        // declaration or range-for of the auto& the path starts from (detail::const_alias_const); its own site has the one before it. Where
        // another frame bound the auto&: the name itself, whose reference or cell carries a mark (detail::const_name_marked)
        const ast_node* origin = nullptr;
        explicit operator bool() const noexcept { return verdict != const_none; }
    };
    class ast_node;
    // What a frame's const guards leave for the ones after them (detail::const_frame): the value a key gave, whether an auto& names a const
    struct const_note {
        size_t depth = 0;
        const ast_node* of = nullptr;
        script_value value;
    };
    // The program's and the namespaces' variables a verdict read a function from, each with the code it held (detail::function_code)
    using function_reads = std::vector<std::pair<const script_value*, std::shared_ptr<const void>>>;
    class expression;
    // What stands in a slot no declaration types (detail::const_value_kind): an object of a class, or a value of a type; neither: nothing told
    struct value_kind {
        const class_definition* cls = nullptr;
        const type_info* type = nullptr;
        explicit operator bool() const noexcept { return cls || type; }
        bool operator==(const value_kind&) const = default;
    };
    // Those a verdict read in the object it was asked for, each by the steps to it from there (null: a loop's element)
    using value_reads = std::vector<std::pair<std::vector<const expression*>, value_kind>>;
    // What the analysis said of a class's method, or of the overload a call's arguments picked (the line of its write, npos: it certainly writes nothing or cannot tell), kept by each
    // backend while no definition moves, no variable it read holds another function and the receiver's slots hold what they held
    struct const_call_memo {
        struct verdict { size_t line = std::string::npos; function_reads read; value_reads held; };
        uint64_t epoch = 0;
        std::unordered_map<const void*, std::map<std::pair<uint64_t, size_t>, verdict>> lines;   // of a class: a method and the arguments a call gives it
    };
    // what a walk stamped, each as it stood before: a refused const change puts every one back (engine::change_const)
    struct const_undo_log {
        std::vector<std::pair<const_site*, const_site>> sites;
        std::vector<std::tuple<const ast_node*, uint8_t, uint8_t, uint8_t>> uses;   // a node, its const_use, its const_use_arg and its const_argument
    };

    // parameter information for functions and lambdas
    struct parameter {
        type_info_ptr type;
        std::string name;
        bool is_reference = false;
        bool is_const = false;
        // Parser escape analysis: the parameter may be bound by reference downstream
        // (bare-identifier ref argument / ref-decl source), so value binding boxes its
        // storage into a cell (see reference_holder cell mode)
        bool ref_escaping = false;
        // a checker stamp: the body stores a float through this reference parameter, which an int variable bound to it
        // refuses under the parameter's name (the vm binds such a call instead of grafting it)
        bool ref_store_unproven = false;
        // a checker stamp: a by-value `auto` its body may store to, a var where its argument has no static type (execution_backend::
        // auto_argument_is_var), so its call takes the general binding (what that costs)
        bool follows_argument = false;
        // Parser escape analysis for a `T& p` parameter: its reference reaches another binding (a call argument), so the call
        // marks it with T (detail::ref_declare) for the bindings that cannot see the name
        bool declared_ref_escapes = false;
        // A converted closure's captured name (never parsed): its slot binds the closure's cell when the frame enters
        bool binds_capture = false;
        // written as a bare name (`x`, where `var x` spells the dynamic parameter out): a lambda's takes the type the signature
        // it is checked against declares for it (contextual, the checker's stamp; the serializer writes the name as parsed)
        bool untyped = false;
        bool contextual = false;
        mutable uint64_t symbol_id = UINT64_MAX;  // Cached symbol ID for optimization
        mutable size_t slot_index = SIZE_MAX;     // Slot index for fast local access (SIZE_MAX = not assigned)
        // A reference parameter the body never writes through takes a temporary
        // (detail/ref_param_writes.hpp): the verdict and the definition epoch it was derived at
        mutable uint64_t temporary_epoch = 0;
        mutable bool takes_temporary = false;
        // What the body writes of a const of one type bound to it (detail::const_argument_guard: 0 nothing, 1 perhaps, 2 certainly), kept
        // while no definition moves and the const's slots hold what they held
        mutable uint8_t const_writes = 0;
        mutable uint64_t const_epoch = 0;
        mutable const void* const_type = nullptr;
        mutable value_reads const_held;
        expression_ptr default_value;

        parameter(type_info_ptr t, const std::string& n, bool ref = false, bool c = false)
            : type(t), name(n), is_reference(ref), is_const(c), symbol_id(UINT64_MAX), slot_index(SIZE_MAX) {}

        // `var` or untyped (an `auto` parameter has no type): a by-value binding takes the var tag, as a var declaration does
        bool declared_var() const noexcept { return type && type->base_type == script_value_type::jai_any_type; }
        // its argument can be the parameter as it stands on the stack
        bool binds_in_place() const noexcept { return !ref_escaping && !follows_argument; }
    };
    
    // The one scalar kind every check of an expression predicts of its value (static_kind_*); static_kind_mixed once two checks disagreed
    // or one predicted none. A prediction: the register translator's reads test it before a typed op relies on it. static_kind_enum: a value
    // of some enum, which is an int under a stamp and is tested as that: by its storage, whatever the stamp. static_kind_other: a value of a type
    // that holds no number (text, an object, a handle, a container), or one nothing reads: no op tests it, and a watch learns nothing from it.
    // static_kind_math: one of those, a value of some math type.
    // static_kind_by_reference, over a scalar kind: a call's that hands back a T&, whose reader meets the reference to a value of that kind
    inline constexpr uint8_t static_kind_none = 0, static_kind_int = 1, static_kind_float = 2, static_kind_bool = 3, static_kind_char = 4,
        static_kind_enum = 5, static_kind_other = 6, static_kind_math = 7, static_kind_mixed = 0x0F, static_kind_by_reference = 0x10;

    // Base AST node
    class ast_node {
    public:
        source_location location;
        node_type type_;  // For switch-based dispatch
        // a const operand's use the run time judges, and its argument (detail::const_use_kind: the checker's stamp, never serialized)
        mutable uint8_t const_use = 0;
        mutable uint8_t const_use_arg = 0;
        // an argument that starts from a const, of a call whose T& parameter the load does not settle: const_raises (every step of its path
        // typed), const_runtime, const_unresolved or const_bound (from an auto& over a const's path: identifier_expr::const_alias); the arms
        // of its conditional each by their own path. The binding of the T& asks (detail::const_argument_guard; the checker's stamp, never serialized)
        mutable uint8_t const_argument = 0;
        mutable uint8_t static_kind = static_kind_none;   // an expression's predicted kind; never serialized, a copy takes it with the stamps
        // an expression whose value the checker knows no type for: an auto parameter given it is a var, as an auto local is. Decided once, by
        // the first proof pass (static_decided); never serialized, a copy takes it with the stamps
        mutable bool static_unknown = false;
        mutable bool static_decided = false;
        // The type the checker predicts of an expression's value (a script_value_type; 0: none, noted_mixed: two walks told two), with noted_place where the
        // value is a variable's, a field's or an element's and reading it runs no code, or a call hands back a T&. The diagnostics walk's, since the aggregate lowering runs ahead of the
        // proofs, and serialized for a unit whose check is trusted; what stands there is tested where it is read
        static constexpr uint8_t noted_mixed = 0x7F, noted_place = 0x80;
        mutable uint8_t noted = 0;
        // A temporary (detail::gives_temporary) a member, an element or a method is read from: it lives to the end of its full expression
        // (transient_read_marker::keep_result)
        bool result_kept = false;
        // A member or an element read from a kept temporary and taken by a value (a declaration, a by-value argument, a return, a store): an
        // array or a map leaves the temporary where nothing could tell (detail::take_part)
        bool part_taken = false;
        // the checker's: the kept value is of a kind that holds no instance, so when it ends never shows; a member's or an element's is no
        // array and no map (part_taken)
        mutable bool result_holds_none = false;

        ast_node(const source_location& loc, node_type t) : location(loc), type_(t) {}
        virtual ~ast_node() = default;

        // Fast type check for switch dispatch
        [[nodiscard]] node_type get_type() const noexcept { return type_; }
    };
    
    namespace detail {
        // A chain the parser builds without recursing (a + b + c, a.b.c, f()(), a[0][0], a = b = c) is released without recursing:
        // a dying operator node hands its operands to one work list (parser.cpp)
        void release_operands(std::initializer_list<expression_ptr*> operands, std::vector<expression_ptr>* more = nullptr) noexcept;
    }

    // Base expression node
    class expression : public ast_node {
    public:
        expression(const source_location& loc, node_type t) : ast_node(loc, t) {}
    };
    
    // Literal expression
    class literal_expr : public expression {
    public:
        script_value value;

        literal_expr(const source_location& loc, const script_value& val)
            : expression(loc, node_type::literal_expr), value(val) {
#ifdef JAISCRIPT_DIAG_XTHREAD_RC
            value.diag_tag_single_thread();
#endif
        }    };
    
    // Parse-time type proofs. Stamped by the static checker's proof
    // pass, never serialized (jaibite re-derives them at load), read by the VM's compiler for lanes
    // that keep total runtime guards. Default = no proof.
    inline constexpr uint8_t proof_none = 0;
    inline constexpr uint8_t proof_same_type = 1;
    inline constexpr uint8_t operand_class_unknown = 0, operand_class_int_int = 1, operand_class_float_float = 2,
        operand_class_int_float = 3, operand_class_float_int = 4, operand_class_string_string = 5, operand_class_bool_bool = 6,
        operand_class_object_element = 7,   // a subscript whose container the checker proved an array of class instances
        operand_class_vec_element = 8;      // a subscript whose container the checker proved a math vector buffer (array<math::vec3>)

    // What one name occurrence binds. The parser's resolution writes the slot, the spelling and the declaration facts (a pass that moves
    // the name to another slot writes the slot); the checker's stamping walk writes its verdict on a name with no slot
    struct name_binding {
        enum kind : uint8_t {
            dynamic,    // the written spelling's lookup at run time: the environment chain, or the program scope alone for ::name
            slot,       // the frame slot slot_index
            field,      // a method's bare name: a field of its class chain (declared, no user accessor), the method graft's `recv.name`
            program,    // a method's bare name past every member of its class chain: the program scope's
            constant,   // a free function's bare name: a const of the program scope (this unit's or another's), which the VM may read as a constant
        };
        size_t slot_index = SIZE_MAX;    // of the frame the name is read in, whatever the name's other uses in the body are
        bool enclosing = false;          // read by name: a local of a function or lambda around this one, from its closure (lambda_expr::outer_slots), or
                                         // a local named behind a computed include of a block it stands outside of (variable_decl::names_outside)
        bool region_read = false;        // a parallel_for body's read, by name, of a local of the frame its statement runs in
        bool past_block = false;         // the parse only: a named function of a program's block names it and nothing around the function has declared it
        bool global_qualified = false;   // written ::name: locals, captures and members are skipped; never a slot
        bool reference_declaration = false;   // a ref param, auto& decl or auto& loop var: a store into a cell its storage holds goes through unconstrained
        bool var_declaration = false;   // a by-value var (a local, a var or untyped parameter, a loop variable): a store rebinds a handle it holds
        bool known_value = false;   // a value declaration the unit sees (a local, a parameter, its program-level one): a reference to it reads a cell
        uint8_t declared_ref_kind = 0;
        mutable kind verdict = dynamic;   // the checker's, on a name with no slot
        // the concrete T of the slot-resident `T& name = e;` or `T& p` it names (a store through it runs T's table), and the storage
        // index a value of T's kind has, 0xFF when every store runs the table (detail::declared_ref_kind)
        type_info* declared_ref = nullptr;
        // the checker's: the declared type every read of the name holds (a typed local, parameter or loop variable, an auto local deduced
        // from a typed name or a literal; a program variable or a bare field), null for anything else; what transient_read_marker::callout_free
        // asks of an operator's operand. declared_origin says which a program variable's or a field's is (stamped with the proofs off too): a
        // redeclaration or a class reload may change that type, so the vm checks it against the binding when it compiles, and a retype
        // recompiles what trusted it or, while such code runs, is refused (detail/redeclaration.hpp)
        static constexpr uint8_t origin_program = 1, origin_field = 2;
        static constexpr uint8_t origin_enum = 3;   // a retype's origin with no name binding: an enum declared again as the other kind
        const type_info* declared_value = nullptr;
        const type_info* declared_fact = nullptr;   // the checker's type for declared_origin, which no compile clears: what a refusal reads
        uint8_t declared_origin = 0;
        uint8_t declared_depth = 0;   // an auto local's fact: element reads below the name it was deduced from
        uint64_t declared_symbol = UINT64_MAX;   // that name (UINT64_MAX: the name itself)
        uint64_t fact_symbol(uint64_t own) const noexcept { return declared_symbol != UINT64_MAX ? declared_symbol : own; }
        mutable bool plain_local = false;   // the checker's read found a local no const roots (its operand checks need no const walk)
        bool is_local() const noexcept { return slot_index != SIZE_MAX || enclosing; }
        kind where() const noexcept { return slot_index != SIZE_MAX ? slot : verdict; }
        bool is(kind k) const noexcept { return where() == k; }
    };

    // identifier expression
    class identifier_expr : public expression {
    public:
        std::string_view name;  // Points to symbolizer storage (permanent)
        uint64_t symbol_id;     // Interned symbol ID - must be set by parser
        name_binding binding;
        bool less_compared = false;   // the head of a '<' site that compares (detail/less_than.hpp): a diagnostic at it says no generic has the name
        // a clone the VM's graft compiles where the program wrote another expression (a call's result temp, a spilled operand's temp,
        // a reference parameter's variable): that expression, which a text naming this operand reads (detail::written_operand)
        const expression* stands_for = nullptr;
        mutable const ast_node* const_alias = nullptr;   // the auto& it names, as const_site::origin has it: for a const_bound argument or a const use that starts from it

        identifier_expr(const source_location& loc, std::string_view n, uint64_t sym_id)
            : expression(loc, node_type::identifier_expr), name(n), symbol_id(sym_id) {}
    };

    namespace detail {
        // The operand as the program wrote it: what an error text names, whatever a compiler put in its place
        inline const expression* written_operand(const expression* e) {
            while (e && e->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(e)->stands_for) {
                e = static_cast<const identifier_expr*>(e)->stands_for;
            }
            return e;
        }
    }
    
    // Binary expression
    class binary_expr : public expression {
    public:
        expression_ptr left;
        token op;
        expression_ptr right;
        // Subscript reads (op == left_bracket) whose result is provably consumed as a
        // transient value: both backends elide the element-reference mint and push a
        // shallow copy instead (runtime-gated on operator overrides). Stamped by the
        // parser's transient_read_marker pass (detail/transient_read.hpp).
        bool transient_element_read = false;
        // Static operand kinds (operand_class_*): annotation only in v1, no consumer.
        mutable uint8_t static_operand_class = operand_class_unknown;
        // the enum whose kind this operation's meaning rests on (| & ^ ~ on its values: an enum_flags type's keep the type, a plain enum's give
        // the int) and the kind the checker read, stamped with the proofs off too: a compile against another kind takes no proof, and a
        // declaration of the other kind recompiles the body or, while it runs, is refused (detail/redeclaration.hpp)
        mutable const type_info* enum_kind = nullptr;
        mutable bool enum_kind_flags = false;
        // a subscript's container the checker proved: 1 string, 2 array, 3 map (0 unproven)
        mutable uint8_t subscript_receiver = 0;
        // the subscript's container type the checker proved, read or store (null: not known): what admits the element rows
        mutable const type_info* subscript_container = nullptr;
        // the operator of the class the left operand's declarations give it, as the checker resolved it (a settled script class, one overload
        // taking the right operand, no free function of the operator's name): no proof of the object, whose class the VM's call asks
        // (op_class_operator, the general form behind it). A subscript's is its class's operator[]
        mutable std::weak_ptr<const class function_decl> proven_operator;
        mutable bool operator_settled = false;   // the class has others that take one operand: the right operand's type picks this one (call_expr::settled_overload)
        // the checker settled the left operand's type as a number's, a string's or another value's no operator is called on: it is read where it
        // stands. Any other left operand is the receiver of its operator's call, a subscript's container always: one ahead of a right operand
        // with a call written in it (left_receiver, the parse's answer) is taken as a method call's is, unless it reads as a number or a text
        mutable bool left_value = false;
        bool left_receiver = false;
        // a T& function returns this element: the variable its chain starts at lives as long as the reference (keep_returned_variable)
        bool returned_element = false;
        // the subscript's key the checker typed a string: with a text-keyed map container, what admits the map store row
        mutable bool subscript_text_key = false;

        binary_expr(const source_location& loc, expression_ptr l, const token& o, expression_ptr r)
            : expression(loc, node_type::binary_expr), left(l), op(o), right(r) {}
        ~binary_expr() override { detail::release_operands({&left, &right}); }
        // Returns true if this binary expression ALWAYS produces a boolean result
        // (comparison or logical operators)
        [[nodiscard]] inline bool returns_bool() const noexcept {
            switch (op.type) {
                // Comparison operators - always return bool
                case token_type::less:
                case token_type::greater:
                case token_type::less_equal:
                case token_type::greater_equal:
                case token_type::equal_equal:
                case token_type::bang_equal:
                // Logical operators - always return bool
                case token_type::ampersand_ampersand:
                case token_type::pipe_pipe:
                    return true;
                default:
                    return false;
            }
        }
    };
    
    // Unary expression
    class unary_expr : public expression {
    public:
        token op;
        expression_ptr operand;
        bool is_postfix;
        mutable const_site const_check;   // ++/-- of a const name
        // the enum whose kind this operation's meaning rests on (| & ^ ~ on its values: an enum_flags type's keep the type, a plain enum's give
        // the int) and the kind the checker read, stamped with the proofs off too: a compile against another kind takes no proof, and a
        // declaration of the other kind recompiles the body or, while it runs, is refused (detail/redeclaration.hpp)
        mutable const type_info* enum_kind = nullptr;
        mutable bool enum_kind_flags = false;
        mutable std::weak_ptr<const class function_decl> proven_operator;   // - + ~ on a class value: its class's operator taking no argument, as binary_expr::proven_operator

        unary_expr(const source_location& loc, const token& o, expression_ptr expr, bool postfix = false)
            : expression(loc, node_type::unary_expr), op(o), operand(expr), is_postfix(postfix) {}
        ~unary_expr() override { detail::release_operands({&operand}); }
        // Returns true if this unary expression ALWAYS produces a boolean result
        [[nodiscard]] inline bool returns_bool() const noexcept {
            return op.type == token_type::bang;  // Logical NOT always returns bool
        }
    };

    // Assignment expression
    class assignment_expr : public expression {
    public:
        expression_ptr target;
        token op;
        expression_ptr value;
        // proof_same_type: the RHS static type IS the target's declared type (identity conversion)
        mutable uint8_t static_store_proof = proof_none;
        // a compound op on a local: the class of the target's declared kind against the value's (operand_class_*), the
        // typed row the compiler picks for the fused compound (unknown: the int row speculated; mixed: no typed row)
        mutable uint8_t static_operand_class = operand_class_unknown;
        // a compound's operator of the class the target's declarations give it (binary_expr::proven_operator): its op= that takes the value, or,
        // where the class has none, its binary operator returning that class by value
        mutable std::weak_ptr<const class function_decl> proven_operator;
        mutable bool operator_settled = false;   // binary_expr::operator_settled
        // the enum whose kind this operation's meaning rests on (| & ^ ~ on its values: an enum_flags type's keep the type, a plain enum's give
        // the int) and the kind the checker read, stamped with the proofs off too: a compile against another kind takes no proof, and a
        // declaration of the other kind recompiles the body or, while it runs, is refused (detail/redeclaration.hpp)
        mutable const type_info* enum_kind = nullptr;
        mutable bool enum_kind_flags = false;
        // Postfix ++/-- on a non-identifier target desugars to this node with `+= 1`;
        // the expression result is then the OLD value (the parser sets this)
        bool postfix_old_result = false;
        // Set on every ++/-- desugar (prefix and postfix): the target must be numeric, exactly
        // like the identifier path's gate (a string element must not concatenate "1")
        bool incdec_desugar = false;
        // In an assignment target (`(a = b) = c`, `++x = v`) the parser makes the inner assignment yield the reference it
        // stored through (its target is then an implicit cast<&>), the C++ lvalue an assignment is
        bool yields_reference = false;
        // a plain `=` that is the whole condition of an if, while, do-while or for, with no parentheses of its own
        bool bare_condition = false;
        // a store to an auto declared without a value, of a value the checker knows no type for: an auto still unset becomes a var by it
        mutable bool first_is_var = false;
        mutable bool left_value = false;   // binary_expr::left_value, of the target
        mutable const_site const_check;

        assignment_expr(const source_location& loc, expression_ptr t, const token& o, expression_ptr v)
            : expression(loc, node_type::assignment_expr), target(t), op(o), value(v) {}
        ~assignment_expr() override { detail::release_operands({&target, &value}); }    };

    // a program-scope name a proof read and what the proof took of it (call_expr::receiver_global): a graft re-checks it once a run
    // moved the definition epoch (the declaring unit may have run again with another type). kind: a scalar's base type, an array of scalars
    // as jai_array_type | element base type << 8, k_type for any other declared type (type, compared by identity); k_function marks a
    // function name whose declared return the proof took (a call's result)
    struct proof_global {
        static constexpr uint16_t k_function = 0x8000;
        static constexpr uint16_t k_type = 0x4000;
        static constexpr uint16_t k_host = 0x2000;   // with k_function: the name binds the host's registration, of the result kind in the low byte
        uint64_t symbol = UINT64_MAX;
        uint16_t kind = 0;
        const type_info* type = nullptr;
        bool operator==(const proof_global& o) const noexcept { return symbol == o.symbol && kind == o.kind && type == o.type; }
    };

    // Function call expression
    class call_expr : public expression {
    public:
        expression_ptr callee;
        std::vector<expression_ptr> arguments;
        // super::m(args) of a pure method (the class registry's stamp, never serialized): its arguments run, and it yields pure_default, null for none
        mutable bool pure_super = false;
        mutable expression_ptr pure_default;
        // a builtin method's receiver that is a certain program-scope typed global: a graft in its arguments re-checks it, since the graft
        // runs ahead of the receiver's read
        mutable proof_global receiver_global;
        // weak: the resolved declaration may belong to a program that dies before this site compiles (a dropped jaibite, an evicted parse-cache entry, a redefinition)
        mutable std::weak_ptr<const class function_decl> proven_callee_decl;
        mutable std::weak_ptr<const class function_decl> settled_overload;   // f(args) where f has overloads: the one the run time takes for arguments of the types the checker read
        mutable std::weak_ptr<const class function_decl> proven_method_decl;   // `recv.m(...)` on an object receiver in a frame slot: the one overload of the receiver's class the checker resolved (the inliner's method graft)
        mutable std::weak_ptr<const class function_decl> referent_method_decl;   // `ref.m(...)` through a reference local, parameter or loop variable: the one overload of its referent's declared class (the raw member lane's, which checks the receiver's class at entry; never a graft's)
        mutable std::weak_ptr<const class function_decl> proven_constructor_decl;   // `T(args)`: the one declared constructor of a script class T the arguments' certain kinds select (exact arity)
        mutable std::weak_ptr<const class function_decl> proven_operator;   // `f(args)` on a class value: its class's operator() for that many arguments, as binary_expr::proven_operator
        mutable uint8_t builtin_receiver = 0;   // the checker proved the method receiver: 1 string, 2 array, 3 map, 4 a profile::section named by a variable (0 unproven)   // the one free script function a plain identifier callee resolves to (exact arity, a body, not a coroutine; reference parameters allowed): the inliner's identity
        mutable uint8_t builtin_receiver_open = 0;   // unproven, yet no class: the receiver may be a string, array or map (the vm picks the builtin by its kind)
        mutable bool gives_value = false;   // the checker proved a method call's one method, which no derived class overrides, to return by value
        // a method's receiver type the checker proved, a container's or an object's (a typed reference's referent too), and whether it typed the
        // first argument a string: what admits the map get row
        mutable const type_info* builtin_container = nullptr;
        mutable bool first_argument_text = false;
        // a map method's key whose kind the checker proved the declared key type's own: the vm's inline has and get ask it nothing
        mutable bool first_argument_admitted = false;
        // a math:: intrinsic over arguments of certain kinds: the storage index of the int or float its result is (0: none); the checker's
        // table of the intrinsics' results (math_intrinsic_result), read by the vm's compiler where a result lands in a compiler value
        mutable uint8_t math_result = 0;
        std::vector<uint8_t> arg_captures;   // per argument, the capture its value needs before a later argument runs (detail::arg_capture_kind); empty = none
        // a method that writes its receiver called on a const, or a const passed to a writing reference parameter
        mutable const_site const_check;
        // regex(pattern[, flags]) with literal texts while `regex` names the engine's constructor: the pattern compiled at load
        // (the checker's stamp, never serialized); both backends make the value from it while the name still binds the constructor
        mutable std::shared_ptr<const detail::regex::compiled> regex_constant;
        // callee<T, ...>(args): the leading arguments that are type values (cast_expr::type_value), which only a host takes
        uint8_t type_argument_count = 0;
        uint8_t split_local = 0;   // an argument the aggregate lowering wrote, math::vec2(p$x, p$y) for a local in components: 1 the vector, 2 + k its component k alone
        // the call stands where its result is discarded (mark_result_discarded): a callee that returns nothing is called here and
        // used nowhere else
        bool result_discarded = false;
        // the K(e) the checker makes of e in `k = e`: the run stores e itself where K, as it then stands, has an operator= that takes it (detail::stored_by_place)
        bool stores_argument = false;
        bool first_string_literal = false;   // as written, literals joined with + included: a backend may fold more into a literal later

        call_expr(const source_location& loc, expression_ptr c, std::vector<expression_ptr> args)
            : expression(loc, node_type::call_expr), callee(c), arguments(std::move(args)) {}
        ~call_expr() override { detail::release_operands({&callee}, &arguments); }

        // print(...) or format(...) by name whose first argument is a string literal: the literal is its format string (C++20's
        // constant format string), so both backends run the builtin's literal entry while the name binds it
        bool literal_format_call() const {
            if (!first_string_literal || arguments.empty() || callee->get_type() != node_type::identifier_expr || arguments[0]->get_type() != node_type::literal_expr) {
                return false;
            }
            const std::string_view name = static_cast<const identifier_expr*>(callee.get())->name;
            return (name == "print" || name == "format") && static_cast<const literal_expr*>(arguments[0].get())->value.is_string();
        }
    };

    // member access expression
    // What a reference bind found at a member step for one script class (detail::ref_plain_script_field): the member is a plain script field of it (no C++
    // property, no user accessor, public chain) while both epochs hold; declared is its declared type, slot the slot the class assigned it
    struct plain_field_note {
        const class_definition* cls = nullptr;
        uint64_t member = 0;
        uint64_t shape = 0;
        uint64_t methods = 0;
        type_info* declared = nullptr;
        uint32_t slot = UINT32_MAX;
    };

    class member_expr : public expression {
    public:
        expression_ptr object;
        std::string_view member;  // Points to symbolizer storage (permanent)
        uint64_t member_id = UINT64_MAX;  // Cached interned ID for the member name
        mutable uint64_t getter_id = UINT64_MAX;  // Cached interned ID for "_get_" + member (computed on first use)
        bool is_arrow;  // true for ->, false for .
        bool is_static; // true for ::, false for . or ->
        bool null_safe = false;  // true for ?. null-safe member access
        bool less_compared = false;   // as identifier_expr::less_compared

        // math:: intrinsic resolution cache (static access `math::<fn>`): 255 = not yet
        // resolved, 254 = resolved-not-an-intrinsic, else detail::math_fn. Name-based,
        // engine-independent - safe to share across engines like the other AST caches.
        mutable uint8_t math_intrinsic_cache = 255;
        // A member a reference binds or a component is stored into over an evaluated base (`f(a[i+1].x)`, `return m[k + s].hp`, `a[i+1].at.x = v`): when the base evaluates
        // to a reference or a handle the read hands back a reference, a math component's COMPONENT reference, else a field's (transient_read_marker
        // stamps it; detail/math_component_store.hpp, detail/ref_lvalue.hpp evaluated_member_reference)
        static constexpr uint8_t place_read_field = 2;
        static constexpr uint8_t place_read_argument = 3;   // a call's or a component store's: its reference keeps the handle it was reached through
        static constexpr uint8_t place_read_bound = 4;      // beside either: a T& names the member itself, which a setter refuses
        static constexpr uint8_t place_read_written = 8;    // beside an argument's: a method or a store writes the string or the handle the member holds, where it stands
        static constexpr uint8_t place_read_container = 16; // beside either: the container of a subscript in what a call gave, whose value tells a place (is_lvalue_shaped_container)
        static constexpr uint8_t place_read_returned = 32;  // beside a field's: a T& function returns it, so the variable its chain starts at lives as long (keep_returned_variable)
        mutable uint8_t place_read = 0;
        // A method call's callee whose receiver names a container element or a part of one while an argument may run user code
        // (transient_read_marker::stamp_taken_receiver): the call takes the receiver where it is evaluated, a view of its element
        // while the arguments run, and reads it again at the call. So for a receiver that is a variable, a field, a static or a call,
        // where it holds a string, an array or a map
        mutable bool receiver_taken = false;
        // the checker proved an enum's value read by name (the name holds a map<string,int>, whose member read runs no user code): a
        // capture ahead of it is never needed (transient_read_marker::callout_free)
        mutable bool enum_constant = false;
        mutable uint64_t setter_id = UINT64_MAX;  // "_set_" + member, cached like getter_id
        // What a parallel body does with the value read, which only the read of a shared object's field asks (detail::parallel_borrow_field): it writes
        // the value or through it, or a part of it that may be an object with rules of its own, or runs one of part_methods on a part of it.
        // A text method or a handle's reset() writes the member itself, which the read of a C++ property asks (detail::parallel_property_place)
        static constexpr uint8_t k_written = 1, k_part_written = 2, k_text_written = 4, k_handle_reset = 8;
        mutable uint8_t written_through = 0;
        mutable std::vector<uint64_t> part_methods;
        mutable std::weak_ptr<const class function_decl> proven_getter;   // a read of a property: its class's _get_ + member, as binary_expr::proven_operator
        // A structured range-for binding's read of its entry (detail::stamp_map_entry_bindings): 1 the key, 2 the value
        uint8_t entry_half = 0;
        // The checker predicts the binding's range a map, whose half owns no temporary: its name outlives a pass (vm_backend::iter_end_pass tests it)
        mutable bool names_map_entry = false;
        // the object names a handler's catch variable: a thrown value with no member of its own answers .value and .message
        // (set by the escape-mark pass; engine::caught_error_member)
        bool on_caught = false;
        mutable plain_field_note plain_field;
        // the call this member is the callee of stands where its result is discarded (a statement, a for's update; mark_result_discarded):
        // an in-place builtin's nothing may go unused there and nowhere else (detail/in_place_result.hpp)
        bool call_result_discarded = false;
        bool read_for_call = false;   // the field is read apart for the call of its operator(): a null receiver's text is the call's (vm_compiler::compile_call)
        mutable bool var_field = false;   // the checker read a field or a static declared var, the proofs off too: another object may be stored into it (detail::operand_is_argument)

        member_expr(const source_location& loc, expression_ptr obj, std::string_view mem, bool arrow, bool static_access = false)
            : expression(loc, node_type::member_expr), object(obj), member(mem), is_arrow(arrow), is_static(static_access) {}
        ~member_expr() override { detail::release_operands({&object}); }

        member_expr(const source_location& loc, expression_ptr obj, std::string_view mem, uint64_t mem_id, bool arrow, bool static_access = false)
            : expression(loc, node_type::member_expr), object(obj), member(mem), member_id(mem_id), is_arrow(arrow), is_static(static_access) {}    };
    
    // Lambda expression
    class lambda_expr : public expression {
    public:
        enum class capture_default {
            none,           // No default capture (explicit captures only)
            by_value,       // [=] - capture all by value
            by_reference    // [&] - capture all by reference
        };
        
        struct capture {
            std::string_view name;      // Variable name - points to symbolizer storage (permanent)
            bool by_reference;          // True if this specific variable is captured by reference
            mutable uint64_t symbol_id = UINT64_MAX;  // Cached symbol ID for optimization
            size_t outer_slot = SIZE_MAX;  // Enclosing-frame slot the parser resolved the name to
            expression_ptr initializer;    // an init-capture `[x = e]`: e, evaluated at creation into the lambda's own x
            bool past_block = false;       // name_binding::past_block, of the name it takes

            // Constructor for explicit variable captures
            capture(std::string_view n, bool by_ref)
                : name(n), by_reference(by_ref), symbol_id(UINT64_MAX) {}
        };
        
        capture_default default_capture = capture_default::none;

        std::vector<capture> captures;
        // `name` in the body is the lambda's own copy of the variable outside it, or its init-capture
        bool copies(std::string_view name) const {
            for (const capture& c : captures) { if (c.name == name) { return !c.by_reference; } }
            return default_capture == capture_default::by_value;
        }
        std::vector<parameter> parameters;
        type_info_ptr return_type;
        // return_type is the signature's the lambda is checked against, not one it spells (the checker's stamp, as parameter::contextual)
        bool contextual_return = false;
        // the parser's rewrite of a `?.` chain over a base that runs code (parser::null_chain_rest): no frame of it in a trace
        bool null_chain = false;
        statement_ptr body;
        size_t local_count = 0;  // Total slots needed (params + locals) for stack allocation

        // The locals of the frame the lambda is created in that its body reads, or a lambda in it does: (symbol id, that frame's slot)
        std::vector<std::pair<uint64_t, size_t>> outer_slots;
        // a static local is declared in the body, or in a lambda or function inside it (the marking passes): a copy of the body
        // would declare other statics
        mutable bool declares_static_local = false;
        // The auto&s of the creating frame over a const's path that the body takes by reference (their declarations or range-fors): the creation
        // marks the reference of each that names a const (detail::const_guard, const_bound)
        std::vector<const ast_node*> const_aliases;
        const_site const_check;

        // the interpreter's free names of the body (this_id for this/super), the vm proto's used_variables
        mutable std::vector<uint64_t> free_names;
        mutable bool free_names_built = false;
        mutable bool uses_instance = false;
        // the capture list was checked against the creating scope once (both backends); later creations skip it
        mutable bool capture_list_verified = false;
        // its check met a class static named bare: every creation shares the static's cell, which no capture list names (capture_ladder.hpp)
        mutable bool names_class_static = false;
        // a check that read a receiver's members holds for that class, at the class and layout epochs it ran under (capture_ladder.hpp)
        mutable const class_definition* capture_list_receiver = nullptr;
        mutable uint64_t capture_list_class_epoch = 0;
        mutable uint64_t capture_list_layout_epoch = 0;

        // the lambda as a declaration for a call of the local it initializes (the checker's proofs, the inliner's leaf graft)
        mutable std::shared_ptr<class function_decl> graft_decl;
        mutable std::vector<const class function_decl*> graft_overloads;
        mutable uint8_t inferred_return_kind = 0;   // no declared return type, every return the same certain kind: 1 int, 2 float, 3 bool (the checker's)

        // Shared immutable parameter storage, minted once per node (see function_decl):
        // every closure created from this lambda shares it instead of deep-copying.
        // Capture-free lambdas (closure_env = nullptr) additionally reuse the ONE
        // script_defined_function across creations under one unit (a file two units include
        // mints one per includer).
        mutable std::shared_ptr<const std::vector<parameter>> shared_params_cache;
        mutable std::shared_ptr<script_defined_function> mint_cache;
        // the function value last made over mint_cache: the vm hands it out again once nothing else holds it
        mutable script_value minted_value{std::monostate{}, nullptr};
        void keep_mint(std::shared_ptr<script_defined_function> made) const {
            minted_value = script_value(std::monostate{}, nullptr);
            mint_cache = std::move(made);
        }
        // A [value captures](parameters) { body } lambda's body block as written (symbolizer storage): what connect_source saves.
        // Empty for every other lambda.
        std::string_view saved_source;

        lambda_expr(const source_location& loc) : expression(loc, node_type::lambda_expr), local_count(0) {}
    };

    // Node-cached shared parameter storage (function_decl / lambda_expr): built on the
    // first mint, shared by every later function value from the same node. A parallel region
    // never fills it: its admission pre-mints every body a worker can call, a class's implicit
    // default constructor mints with the class, and parallel bodies reject nested declarations.
    template<typename NodeT>
    inline const std::shared_ptr<const std::vector<parameter>>& shared_parameters_for(const NodeT* node) {
        if (!node->shared_params_cache) {
            node->shared_params_cache = std::make_shared<const std::vector<parameter>>(node->parameters);
        }
        return node->shared_params_cache;
    }

    // New expression
    class new_expr : public expression {
    public:
        type_info_ptr type;
        std::vector<expression_ptr> arguments;
        std::vector<uint8_t> arg_captures;
        mutable std::weak_ptr<const class function_decl> proven_constructor_decl;   // as call_expr's: the one declared constructor the arguments select

        new_expr(const source_location& loc, type_info_ptr t, std::vector<expression_ptr> args)
            : expression(loc, node_type::new_expr), type(t), arguments(std::move(args)) {}    };

    // What stands around an include: its file is parsed and checked as text written there
    struct include_names {
        // what keeps a name from the code at the include: a named function captures nothing, a capture list does not name it, a default
        // capture takes what the lambda's own code names
        enum class barrier : uint8_t { none, named_function, capture_list, default_capture };
        enum class kind_t : uint8_t { variable, function, enumeration, namespace_member };
        struct name {
            std::string spelled;
            kind_t kind = kind_t::variable;
            bool constant = false;
            barrier held_out = barrier::none;
            std::string of;   // an enum's type, or the named function that captures nothing
            bool operator==(const name&) const = default;
        };
        std::vector<uint64_t> declared;   // the variables and the enums (each and its place) the block it stands in declares: its file declares none of them there (the parser's escape-mark pass)
        std::vector<name> seen;           // what the functions and the blocks around it declare ahead of it, the nearest last (the checker, as the rest)
        std::string enclosing_class;      // the class whose code it stands in
        bool static_code = false;
        barrier object = barrier::none;   // what keeps that class's object from it
        bool empty() const { return declared.empty() && seen.empty() && enclosing_class.empty(); }
        bool operator==(const include_names&) const = default;
    };

    // include in expression position — always runs the file, evaluates to its result
    // (exactly what engine::execute returns for that source). Statement-position include
    // stays include_decl (value discarded).
    class include_expr : public expression {
    public:
        std::string path;          // literal syntax: include "file.jai" / include <file>
        expression_ptr path_expr;  // computed syntax: include(expr)
        include_names around;

        include_expr(const source_location& loc, const std::string& p)
            : expression(loc, node_type::include_expr), path(p), path_expr(nullptr) {}

        include_expr(const source_location& loc, expression_ptr expr)
            : expression(loc, node_type::include_expr), path(), path_expr(expr) {}    };

    // An import site's memory for the engine-wide check pass (engine::import_skips): the sites that loaded their modules
    // under the engine's import generation skip while no pass is open; a computed site remembers the paths it loaded
    struct import_site {
        uint64_t seen_generation = 0;
        uint64_t seen_paths_generation = 0;
        std::vector<uint64_t> seen_paths;
        uint64_t pass_id = 0;               // the check pass this site last reached in
        std::vector<uint64_t> pass_paths;   // the paths it checked in that pass: one reached again means the loop wrapped
    };

    // import(...): the call form. Each argument is a path or an array of paths (every argument a string literal: `paths`
    // holds them, else `path_exprs` the arguments), an optional trailing jai::force. One throttle decision for the whole
    // list, every changed module parsed and checked before any runs (engine::import_modules); true when a module (re)ran.
    class import_expr : public expression {
    public:
        std::vector<std::string> paths;
        std::vector<expression_ptr> path_exprs;
        bool force = false;
        mutable import_site site;

        explicit import_expr(const source_location& loc) : expression(loc, node_type::import_expr) {}
    };

    // Ternary expression
    class ternary_expr : public expression {
    public:
        expression_ptr condition;
        expression_ptr then_expression;
        expression_ptr else_expression;
        // the parser's rewrite of a `?.` chain (parser::null_chain_rest), whose texts name the chain: chain_test, or chain_lambda_test
        // as the one statement of the lambda an impure base binds through
        static constexpr uint8_t chain_test = 1, chain_lambda_test = 2;
        uint8_t null_chain = 0;
        mutable bool class_values = false;   // the checker proved each arm a value of a class: a store into a variable it names is its object's own
        mutable bool names_place = false;   // each arm is a place whichever the condition picks, a call's by the T& it returns: the conditional is one (C++)

        ternary_expr(const source_location& loc, expression_ptr c, expression_ptr t, expression_ptr e)
            : expression(loc, node_type::ternary_expr), condition(c), then_expression(t), else_expression(e) {}    };

    // Array literal expression
    class array_literal_expr : public expression {
    public:
        std::vector<expression_ptr> elements;

        array_literal_expr(const source_location& loc, std::vector<expression_ptr> elems)
            : expression(loc, node_type::array_literal_expr), elements(std::move(elems)) {}    };

    // Map literal expression
    class map_literal_expr : public expression {
    public:
        std::vector<std::pair<expression_ptr, expression_ptr>> entries;

        map_literal_expr(const source_location& loc, std::vector<std::pair<expression_ptr, expression_ptr>> e)
            : expression(loc, node_type::map_literal_expr), entries(std::move(e)) {}    };

    // This expression
    class this_expr : public expression {
    public:
        // the checker saw it stored into a handle slot: on a class value the run raises (a handle never aliases a value slot)
        bool into_handle = false;
        // a side of a conditional whose sides are all places, in a call whose callee the load does not know: a T& parameter binds the
        // object (detail::bind_picked_this)
        bool picked_place = false;
        this_expr(const source_location& loc) : expression(loc, node_type::this_expr) {}    };

    // Super expression
    class super_expr : public expression {
    public:
        super_expr(const source_location& loc) : expression(loc, node_type::super_expr) {}    };

    // Throw expression
    class throw_expr : public expression {
    public:
        expression_ptr value;  // Optional - null for re-throw

        throw_expr(const source_location& loc, expression_ptr val = nullptr)
            : expression(loc, node_type::throw_expr), value(val) {}    };

    class yield_expr : public expression {
    public:
        expression_ptr value;  // Optional - null for void yield

        yield_expr(const source_location& loc, expression_ptr val = nullptr)
            : expression(loc, node_type::yield_expr), value(std::move(val)) {}    };

    // cast<T>(e) (value copy tagged T), cast<T&>(e) (reference, by_reference), and
    // cast<shared_ptr<T>>(e) (target IS the shared_ptr<T> spelling) - detail/cast_kernel.hpp
    class cast_expr : public expression {
    public:
        type_info_ptr target;
        bool by_reference;
        // A piece of an assignment target the parser made read as a reference (a conditional's arm, an inner assignment's
        // target): no type verdict, and a value that is no reference is no lvalue
        bool implicit_ref = false;
        // An implicit arm where a reference may bind (an argument, a T& declaration, default or return): the arm is read as a
        // value, and its storage, when it names one, replaces the value. Beside no implicit_ref: `this` where an lvalue is taken (detail::this_by_reference)
        bool binding_ref = false;
        // The bare names called in the conditional a binding arm stands in whose function the load does not know: where one finds a
        // function that returns by value the conditional is a value, and so is the arm (type_checker::infer_ternary)
        std::vector<expression_ptr> called_beside;
        // a parallel body's rewritten `return e;` (parallel_transform.cpp): e converts as that function's return does, with its text
        std::string_view return_of;
        // dynamic_cast: the handle form (dynamic_cast<T>(e), its target the shared_ptr<T>) answers null where
        // cast<shared_ptr<T>>(e) raises for an operand that holds no T; the reference form is cast<T&>(e) with a checked operand
        bool dynamic = false;
        // a type argument (db.query<User>(...)): no operand read, the reflect::type value naming target (detail/type_value.hpp)
        bool type_value = false;
        // read only for its truth (a condition, !, && and ||, == null and != null): a handle form is the test and makes no handle
        bool truth_read = false;
        // the checker put it round a conditional's arm, after the parser's passes walked the arm bare: a tree loaded with it in place
        // is walked to the same marks (transient_read_marker)
        bool arm_conversion = false;
        bool hands_over = false;   // cast<T&>(e) as a call's argument, or of a member or an element a reference binds whole: an e that came by value is handed on as that value, for the binder to judge
        // the right operand as written of an operation a class's operator may take by its T& (detail::operand_place): the read holds its value and its
        // place, and the operator's call binds one of them (detail::hold_operand)
        expression_ptr placed;
        expression_ptr operand;
        mutable const_site const_check;   // cast<T&>(c) / cast<shared_ptr<T>>(c) of a const

        cast_expr(const source_location& loc, type_info_ptr t, bool by_ref, expression_ptr e)
            : expression(loc, node_type::cast_expr), target(std::move(t)), by_reference(by_ref), operand(std::move(e)) {}    };

    // Base statement node
    // [[warn_mode]] / [[strict_mode]] led the statement (docs/site/embedding/06-static-checking.html "Escape hatches").
    // Checker-only: on a block's first statement it covers the block, elsewhere the statement's
    // own subtree; both backends ignore it.
    inline constexpr uint8_t check_mode_attr_none = 0, check_mode_attr_warn = 1, check_mode_attr_strict = 2;

    class statement : public ast_node {
    public:
        uint8_t check_mode_attr = check_mode_attr_none;

        statement(const source_location& loc, node_type t) : ast_node(loc, t) {}
    };
    
    // expression statement
    // An expression whose value its place discards: a call's member callee learns so, through a conditional's arms and the body of
    // an immediately called arrow function (the rewrite of a?.b()), so a builtin that returns nothing may stand there
    inline void mark_result_discarded(expression* e);

    class expression_stmt : public statement {
    public:
        expression_ptr expression;

        expression_stmt(const source_location& loc, expression_ptr expr)
            : statement(loc, node_type::expression_stmt), expression(expr) { mark_result_discarded(expression.get()); }    };

    // Block statement
    class block_stmt : public statement {
    public:
        std::vector<declaration_ptr> declarations;
        // A function body whose locals a lambda captures by reference: a local whose cell something still holds at its turn is
        // decided there (script_value::end_shared_slot); set by the escape-mark pass
        bool shares_cells = false;
        bool lowers_late = false;   // a call in it takes a vector local: its compile, which knows the callee, puts its vectors into components (aggregate_lowering.hpp)
        bool captures_in_slots = false;   // a lambda's body that reads no captured name by name: it captures none, or each has a slot (vm_backend::converted_form_of)
        // A function's or a lambda's body the checker read: its names stamped name_binding::declared_origin, which a compile settles
        // with no walk of the body (vm_compiler::settle_body_facts); null for a body no check listed, which the compile walks
        std::shared_ptr<std::vector<identifier_expr*>> declared_facts;
        std::shared_ptr<std::vector<expression*>> enum_facts;   // its operations that rest on an enum's kind (enum_kind), listed alike
        // the program-scope names the body's own code writes (a store, a method call, a reference or a non-const reference argument), as
        // its last check read them: a re-run that changes one's const-ness compiles what the VM built from the body again
        std::vector<uint64_t> program_writes;
        std::vector<uint64_t> program_uses;   // the names an operator, a conversion or a call the const guard judges starts from, alike
        // A function's or a lambda's body written in a namespace ("a::b"): its bare callees resolve there first when a call judges whether it
        // writes through a T& parameter (detail/ref_param_writes.hpp); empty at program scope. Set by the parser's escape-mark pass
        std::string_view space;

        block_stmt(const source_location& loc, std::vector<declaration_ptr> decls)
            : statement(loc, node_type::block_stmt), declarations(std::move(decls)) {}    };

    // If statement
    class if_stmt : public statement {
    public:
        expression_ptr condition;
        statement_ptr then_statement;
        statement_ptr else_statement;  // Can be null

        if_stmt(const source_location& loc, expression_ptr c, statement_ptr t, statement_ptr e = nullptr)
            : statement(loc, node_type::if_stmt), condition(c), then_statement(t), else_statement(e) {}    };

    // While statement
    class while_stmt : public statement {
    public:
        expression_ptr condition;
        statement_ptr body;

        while_stmt(const source_location& loc, expression_ptr c, statement_ptr b)
            : statement(loc, node_type::while_stmt), condition(c), body(b) {}    };

    // For statement
    class for_stmt : public statement {
    public:
        declaration_ptr initializer;     // Can be null
        expression_ptr condition;  // Can be null
        expression_ptr update;     // Can be null
        statement_ptr body;
        // a lambda in the loop captures the initializer's variable by reference: each iteration has its own, the value copied
        // forward ahead of the update (set by the escape-mark pass)
        bool fresh_binding = false;

        for_stmt(const source_location& loc, declaration_ptr i, expression_ptr c, expression_ptr u, statement_ptr b)
            : statement(loc, node_type::for_stmt), initializer(i), condition(c), update(u), body(b) { mark_result_discarded(update.get()); }    };

    // Range-based for statement (C++11 style)
    struct local_alias_home;
    class range_for_stmt : public statement {
    public:
        type_info_ptr element_type;      // Type of loop variable (auto, int, etc.)
        std::string_view variable_name;  // Name of loop variable - points to symbolizer storage (permanent)
        uint64_t variable_name_id = UINT64_MAX;  // Interned ID for fast lookup (UINT64_MAX = not interned)
        size_t variable_slot_index = SIZE_MAX;   // Slot index for fast local access (SIZE_MAX = use environment)
        bool is_reference;             // true for auto&, false for auto
        bool is_const;                 // true for const auto&
        // Parser escape analysis (value-mode loop vars): per-iteration values are stored
        // through a cell so the variable can be bound by reference
        bool var_ref_escaping = false;
        // Declared auto: the checker's first proof pass makes the variable a var when the container's elements have no static
        // type; the spelling stays auto for re-checks and .jaibite
        bool auto_spelled = false;
        bool auto_typed = false;
        // The checker saw the container's elements already hold the declared type: the binding converts nothing (a cell head
        // may land the element as it is)
        bool element_conversion_free = false;
        // The checker's stamp: the container's proven element type, an auto variable's included (null: unproven)
        const type_info* element_proof = nullptr;
        // The checker's stamp: an auto variable whose elements are certainly no class values (variable_decl's)
        bool auto_class_value_free = false;
        // for (auto [k, v] : m): the body's first two declarations bind the entry's halves (detail::stamp_map_entry_bindings)
        bool binds_map_entry = false;
        uint64_t binding_text_id = UINT64_MAX;   // the binding as written, "[k, v]", interned for its run-time text
        mutable const_site const_check;   // T& / var& over the elements of a const
        // A by-reference map binding whose body the local proof shows reads its two names only while nothing writes the map binds the
        // entry's key and value (detail::range_for_binds_values; runtime caches, never serialized): its home and its slot in the home's
        // verdicts
        mutable std::shared_ptr<const local_alias_home> alias_home;
        mutable uint32_t alias_index = 0;
        expression_ptr container;      // The container to iterate over
        statement_ptr body;            // Loop body

        range_for_stmt(const source_location& loc, type_info_ptr type, std::string_view varName,
                     bool ref, bool constRef, expression_ptr cont, statement_ptr b)
            : statement(loc, node_type::range_for_stmt), element_type(type), variable_name(varName),
              is_reference(ref), is_const(constRef), container(cont), body(b) {}

        range_for_stmt(const source_location& loc, type_info_ptr type, std::string_view varName, uint64_t varNameId,
                     bool ref, bool constRef, expression_ptr cont, statement_ptr b)
            : statement(loc, node_type::range_for_stmt), element_type(type), variable_name(varName), variable_name_id(varNameId),
              is_reference(ref), is_const(constRef), container(cont), body(b) {}    };

    // parallel_for (auto& x : arr) { ... } — the in-place fork-join loop. The body is parsed as a
    // ONE-PARAMETER FUNCTION BODY (own slot numbering: the loop variable is slot 0,
    // own local_count) so both backends execute it through the parallel region
    // machinery: workers bind the loop variable by reference to each owned element of
    // the evaluated container and mutate it in place. No output array, no merge.
    class parallel_for_stmt : public statement {
    public:
        parameter loop_param;            // declarator: name/type; is_reference must be true (admission errors otherwise)
        expression_ptr container;
        // The zip form `parallel_for (auto& x, auto& o : xs, outs)`: further loop variables (body
        // slots 1..m-1, declared in this order) walking further arrays of the SAME length in
        // lockstep - the emitter pattern's pre-allocated output written in place. Empty = plain.
        std::vector<parameter> extra_params;
        std::vector<expression_ptr> extra_containers;
        size_t arity() const noexcept { return 1 + extra_params.size(); }
        statement_ptr body;              // block_stmt, parsed inside the body's own function scope
        size_t local_count = 0;          // body frame size (loop variable = slot 0)
        // Locals of the frame the statement runs in that the body names (symbol, slot): the
        // barrier provisions them from that frame's slots, which no environment chain can see
        std::vector<std::pair<uint64_t, size_t>> frame_captures;
        // Beside each loop variable that is a reference to write through, the range-for whose const rules are its own (the checker's, never
        // serialized): the backends run its guard ahead of the containers. Null beside another
        mutable std::vector<std::shared_ptr<range_for_stmt>> const_loops;
        std::shared_ptr<range_for_stmt> const_loop_over(size_t j) const {
            const parameter& p = j == 0 ? loop_param : extra_params[j - 1];
            auto result = std::make_shared<range_for_stmt>(location, p.type, p.name, p.symbol_id, true, false, j == 0 ? container : extra_containers[j - 1], nullptr);
            result->auto_spelled = !p.type;
            return result;
        }
        // The lazily-synthesized body function both backends share. Its body pointer
        // keys the engine's record of the statement (detail::parallel_statement); hot reload
        // reparses the file and mints a fresh node, so the cache can never go stale.
        mutable std::shared_ptr<script_defined_function> body_fn_cache;
        // How the workers' chunk loop runs the body (parallel_transform.cpp build_chunk_wrapper):
        // grafted into a counter loop (1), or a call per element when the body
        // returns from inside a nested loop (2). 0 = not decided yet.
        mutable uint8_t chunk_mode = 0;

        parallel_for_stmt(const source_location& loc, parameter p, expression_ptr cont, statement_ptr b)
            : statement(loc, node_type::parallel_for_stmt), loop_param(std::move(p)),
              container(std::move(cont)), body(std::move(b)) {}

        // The counted form `parallel_for (int i = a; i < b; i++)`: the parser's range call (parser::counted_parallel_range)
        static constexpr std::string_view k_counted_range = "__jai_parallel_range";
        bool counted() const noexcept {
            if (!container || container->get_type() != node_type::call_expr) { return false; }
            const auto& callee = static_cast<const call_expr*>(container.get())->callee;
            return callee && callee->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(callee.get())->name == k_counted_range;
        }
        // One array's elements, in turn: a worker runs the statement's own range-for over its blocks
        bool walks() const noexcept { return extra_params.empty() && !counted(); }
    };

    // Return statement
    class return_stmt : public statement {
    public:
        expression_ptr value;  // Can be null
        // Enclosing function declares a reference return (int& f() / -> auto&): the
        // value binds as a reference instead of evaluating to a copy. Stamped by the
        // parser's ref_escape_marker pass (innermost function, coroutines excluded).
        bool binds_reference = false;
        // The enclosing function or lambda declares no value to return (void, auto, or no type spelled; an arrow's expression
        // is such a return): a call here that returns nothing is a return of nothing, never a use of its result (mark_result_discarded)
        bool value_discarded = false;
        mutable uint8_t static_return_proof = proof_none;
        mutable const_site const_check;   // a const returned by reference
        // Interpreter memo of detail::classify_return_operand (by-value return
        // materialization); derived at first visit, never serialized
        mutable uint8_t return_operand_class = 0;

        return_stmt(const source_location& loc, expression_ptr v = nullptr)
            : statement(loc, node_type::return_stmt), value(v) {}    };

    // Break statement
    class break_stmt : public statement {
    public:
        break_stmt(const source_location& loc) : statement(loc, node_type::break_stmt) {}    };

    // Continue statement
    class continue_stmt : public statement {
    public:
        continue_stmt(const source_location& loc) : statement(loc, node_type::continue_stmt) {}    };

    // Try-catch statement
    class try_stmt : public statement {
    public:
        statement_ptr try_block;
        std::string catch_var;  // Optional - variable name for exception message
        uint64_t catch_var_id = UINT64_MAX;    // Interned catch variable (UINT64_MAX = unnamed catch)
        size_t catch_slot_index = SIZE_MAX;    // Frame slot of the catch variable (SIZE_MAX = scope env)
        statement_ptr catch_block;
        // typed clauses with none that takes everything: the types the handler takes (engine::catch_admits). An error none of
        // them takes passes the try as if it had no handler
        std::vector<std::string> clause_types;

        try_stmt(const source_location& loc, statement_ptr try_blk, statement_ptr catch_blk, const std::string& var = "")
            : statement(loc, node_type::try_stmt), try_block(try_blk), catch_var(var), catch_block(catch_blk) {}    };

    // Switch statement
    class switch_stmt : public statement {
    public:
        expression_ptr condition;
        std::vector<case_stmt_ptr> cases;
        default_stmt_ptr default_case;  // Can be null
        size_t default_at = 0;          // how many cases are written above default
        // the frame slot the subject holds for the switch's scope (C++17's): taken after the condition, before the body, so every local of
        // the body has a later one; the parser's in a function, detail::program_slot_pass's in a slotted top-level statement
        size_t subject_slot = SIZE_MAX;

        switch_stmt(const source_location& loc, expression_ptr cond)
            : statement(loc, node_type::switch_stmt), condition(cond), default_case(nullptr) {}

        // the bodies in the order written, default's among the cases': what a fallthrough goes on into
        size_t body_count() const { return cases.size() + (default_case ? 1 : 0); }
        bool is_default(size_t body) const { return default_case && body == default_at; }
        size_t case_of_body(size_t body) const { return default_case && body > default_at ? body - 1 : body; }
        size_t body_of_case(size_t index) const { return default_case && index >= default_at ? index + 1 : index; }
        const std::vector<statement_ptr>& body_at(size_t body) const;
    };

    // Case statement (part of switch)
    class case_stmt : public statement {
    public:
        expression_ptr value;  // The case value to match
        std::vector<statement_ptr> body;
        bool has_fallthrough = false;  // Set if last statement is fallthrough
        // the checker's operand class of `condition == value` (a proof like binary_expr's, never serialized): the VM's case test
        mutable uint8_t static_operand_class = operand_class_unknown;

        case_stmt(const source_location& loc, expression_ptr val)
            : statement(loc, node_type::case_stmt), value(val) {}    };

    // Default statement (part of switch)
    class default_stmt : public statement {
    public:
        std::vector<statement_ptr> body;

        default_stmt(const source_location& loc)
            : statement(loc, node_type::default_stmt) {}    };

    inline const std::vector<statement_ptr>& switch_stmt::body_at(size_t body) const { return is_default(body) ? default_case->body : cases[case_of_body(body)]->body; }

    // Fallthrough statement (only valid inside switch cases)
    class fallthrough_stmt : public statement {
    public:
        fallthrough_stmt(const source_location& loc)
            : statement(loc, node_type::fallthrough_stmt) {}    };
    
    // Base declaration node
    class declaration : public statement {
    public:
        declaration(const source_location& loc, node_type t) : statement(loc, t) {}
    };
    
    // The function a read-only by-value local declaration or a value-taking map binding belongs to, as the local proofs need it
    // (detail::prove_local_aliases): stamped on every candidate of a plain function's body when the function is minted, and on a
    // slotted top-level statement's map bindings when the program compiles (no parameters, the statement its body); the proofs re-run
    // when engine::definition_epoch() moved
    struct local_alias_home {
        std::shared_ptr<const std::vector<parameter>> params;
        type_info_ptr return_type;
        std::weak_ptr<statement> body;
        mutable uint64_t epoch = 0;
        mutable std::vector<uint8_t> verdicts;   // by alias_index (variable_decl, range_for_stmt); a graft's copy reads its original's
    };

    // Variable declaration
    class variable_decl : public declaration {
    public:
        type_info_ptr type;
        std::string_view name;  // Points to symbolizer storage (permanent)
        uint64_t name_id = UINT64_MAX;  // Interned name for fast lookup (UINT64_MAX = not interned)
        expression_ptr initializer;  // Can be null
        bool is_static = false;      // a class's static member; with a slot, a function's static local
        // Declared with the `function` keyword (`function f = expr;`). The slot itself stays
        // auto (parse_type maps `function` to auto, the same as a function-typed parameter);
        // the checker reads this to hold the slot to callables and null
        bool function_spelling = false;
        // Declared without an initializer (`T x;`, `var x;`): the parser supplies the type's default, and a same-unit re-run
        // of a program-scope declaration keeps the existing value (detail::redeclaration_keeps_value)
        bool default_initialized = false;
        // `inline T x;` (program scope or a namespace): one variable every declaring unit shares - an existing one is
        // adopted and its initializer never runs, else the declaration creates it (environment::share; a plain declaration
        // of the name then raises, detail::inline_redefinition)
        bool is_inline = false;
        // `const T x = e;`: set once by its initializer, then only read; in a class body a class-level constant
        bool is_const = false;
        // A const T& holds the temporary it bound (C++ lifetime extension), so its death may destroy an instance
        bool owning_reference() const noexcept { return is_const && type && type->base_type == script_value_type::jai_reference_type; }
        mutable const_site const_check;   // T& / var& / shared_ptr<T> bound to a const
        // Declared `auto`: the unit's first proof pass types the slot by its initializer's
        // STATIC type, once - a known type keeps auto (the runtime locks to the value, which has that type), a var
        // or unknown static type makes `type` the var marker; the spelling stays auto for re-checks and .jaibite
        bool auto_spelled = false;
        bool auto_typed = false;
        // Declared `auto` over an initializer whose static type is certainly int, float, bool, char or string: that type, set with
        // auto_typed and never serialized. The runtime locks the slot to its value; a paused coroutine's load holds the slot
        // to this (detail/coroutine_snapshot.hpp)
        type_info_ptr inferred_type;
        // Declared `auto` over an initializer whose certain static type is no class value (a scalar, a string, a handle, a container, a
        // function, a math value, a section): set with auto_typed and never serialized. The slot, locked to its first value, never holds a
        // class value, so it is no value local (vm chunk::value_local_slots)
        bool auto_class_value_free = false;
        // Declared `auto` over an initializer of a certain static type (a scalar, a string, a class value, a handle of a known class): that type,
        // set with auto_typed and never serialized. The runtime locks the slot to its first value, which has that type, so what reads the
        // declaration for a proof (the inliner's admission) reads this where `type` stays null
        type_info_ptr auto_static_type;
        // Declared `auto` over a container literal whose every leaf has a certain static type: the type the run deduces for it
        // (detail::deduce_auto_container), set by the checker and never serialized. Where no later unit can bind a leaf again it is the
        // declaration's `type`; else no proof reads it, and a parallel region's barrier interns its shapes
        type_info_ptr auto_literal_type;
        // The run takes auto_literal_type and deduces nothing: a literal holding a container declared with a type, which keeps it. An
        // initializer that is no literal is exact too, with the container type the checker knows for it, var (a library call's array: the
        // run deduces it, values of more than one type staying var), or null: taken as it is
        bool auto_literal_exact = false;
        // Parser escape analysis: the variable may be bound by reference, so its
        // declaration boxes the value into a cell (storage IS the cell from birth)
        bool ref_escaping = false;
        // Parser resolution: `T& name = x;` over a value declared T already (int& r = n with int n): the storage applies T's
        // table itself, so the declared type adds nothing at the stores or the binding
        bool declared_ref_storage_enforced = false;
        // Checker proof (`T& name = e;`): e's static type is certain and a T (detail::reference_binding_admits cannot refuse it),
        // so the binding skips the run-time admission
        mutable bool reference_admission_proven = false;
        // Checker (`const T& name = e;`): e's static type is no T, so the name binds a T made of e's value
        mutable bool reference_converts = false;
        size_t slot_index = SIZE_MAX; // Slot index for fast local access (SIZE_MAX = global/class member)
        // Read-only by-value local elision (runtime caches, never serialized): the declaration's function and its slot in
        // the home's verdicts (true = the declaration may bind the source's object instead of a clone)
        mutable std::shared_ptr<const local_alias_home> alias_home;
        mutable uint32_t alias_index = 0;
        // A static local (is_static with a slot): its site among the engine's (0: none yet), which names the storage its unit's
        // run found for its place in the program; runtime state, never serialized. It sits in alias_index's padding
        mutable uint32_t static_site = 0;

        // Construction-time classification for both backends' decl fast path
        // (exec_decl_var / visit_variable_decl): a decl carrying BOTH bits stores a
        // scalar, string or math payload whose storage index already matches the declared type
        // straight into its slot - conversion/clone/homogeneity are provably identity there
        // (a string or a math value copies as its shared node, exactly what clone_for_assignment does).
        // 0 = always the full path (weak_ptr/shared_ptr/reference declared types).
        static constexpr uint8_t decl_fast_plain = 1 << 0;  // no weak_ptr/shared_ptr/reference init rules apply
        static constexpr uint8_t decl_fast_scalar = 1 << 1; // auto/var/int/float/bool/char/string/math types: matching payloads need no conversion
        static constexpr uint8_t decl_fast_slot_store = decl_fast_plain | decl_fast_scalar;
        // The `auto& n = n;` by which the file of a computed include sees a function's variable (parser::name_variables): it has no slot, the
        // variable it names has one
        bool names_outside() const noexcept {
            return slot_index == SIZE_MAX && initializer && initializer->get_type() == node_type::identifier_expr &&
                   static_cast<const identifier_expr&>(*initializer).binding.slot_index != SIZE_MAX;
        }

        uint8_t decl_fast_flags = 0;
        // the VM's synthesized declarations: the typed-slot rejection spells the site the declaration stands for; the
        // parser leaves the declaration site. site_held: a switch's subject the
        // scope the switch pushed holds as it stands (vm_compiler::compile_switch)
        static constexpr uint8_t site_declaration = 0, site_parameter = 1, site_held = 2;
        uint8_t site_kind = site_declaration;
        uint8_t default_source_class = 0;   // a left-out parameter's default: its C++ category (detail::classify_source; 0 none), which decides the elision
        std::string_view site_owner;
        bool left_out_parameter() const noexcept { return !site_owner.empty(); }   // of a body's own declarations (function_decl::shorter)
        static uint8_t classify_decl_fast(const type_info_ptr& t) {
            if (!t) {
                return decl_fast_slot_store;   // auto: infer-then-enforce, matching payloads pass untouched
            }
            switch (t->base_type) {
                case script_value_type::jai_weak_ptr_type:
                case script_value_type::jai_shared_ptr_type:
                case script_value_type::jai_reference_type:
                    return 0;
                case script_value_type::jai_any_type:
                case script_value_type::jai_int_type:
                case script_value_type::jai_float_type:
                case script_value_type::jai_bool_type:
                case script_value_type::jai_char_type:
                case script_value_type::jai_string_type:
                case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_ivec2_type:
                case script_value_type::jai_ivec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
                    return decl_fast_slot_store;
                default:
                    return decl_fast_plain;   // container/object: payload needs full enforcement
            }
        }

        // The fast path's admission, shared by every decl landing on both backends: a raw
        // int/float/bool/char/string/math payload (never a bound or reference storage index) lands
        // as-is when the declared type is var/auto or names that payload's type
        static bool identity_payload(size_t storage_index, const type_info* declared) noexcept {
            const script_value_type bt = declared ? declared->base_type : script_value_type::jai_any_type;
            switch (storage_index) {
                case script_value::TYPEID_INT: return bt == script_value_type::jai_any_type || bt == script_value_type::jai_int_type;
                case script_value::TYPEID_FLOAT: return bt == script_value_type::jai_any_type || bt == script_value_type::jai_float_type;
                case script_value::TYPEID_BOOL: return bt == script_value_type::jai_any_type || bt == script_value_type::jai_bool_type;
                case script_value::TYPEID_CHAR: return bt == script_value_type::jai_any_type || bt == script_value_type::jai_char_type;
                case script_value::TYPEID_STRING: return bt == script_value_type::jai_any_type || bt == script_value_type::jai_string_type;
                default: return script_value::is_math_index(storage_index) && (bt == script_value_type::jai_any_type || script_value::math_index_of(bt) == storage_index);
            }
        }
        // identity_payload for a value in hand: an enum's value bound for a var keeps its enum, which only var_stamp gives it
        static bool lands_as_is(const script_value& value, size_t storage_index, const type_info* declared) noexcept {
            if (!identity_payload(storage_index, declared)) return false;
            if (storage_index != script_value::TYPEID_INT || !declared || declared->base_type != script_value_type::jai_any_type) return true;
            const type_info* stamp = value.type_info_raw();
            return !stamp || stamp == declared || !stamp->is_enum;   // a value a var already stamped is no enum's
        }
        // The one implicit scalar conversion a declaration performs with no user code and no
        // failure mode: a raw int into a float slot widens (the conversion table's int -> float
        // row); both fast paths land it as the widened value stamped with the declared type
        static bool widening_payload(size_t storage_index, const type_info* declared) noexcept {
            return storage_index == script_value::TYPEID_INT && declared && declared->base_type == script_value_type::jai_float_type;
        }

        variable_decl(const source_location& loc, type_info_ptr t, std::string_view n, expression_ptr init = nullptr)
            : declaration(loc, node_type::variable_decl), type(t), name(n), initializer(init), is_static(false), slot_index(SIZE_MAX), decl_fast_flags(classify_decl_fast(t)) {}

        variable_decl(const source_location& loc, type_info_ptr t, std::string_view n, uint64_t nid, expression_ptr init = nullptr)
            : declaration(loc, node_type::variable_decl), type(t), name(n), name_id(nid), initializer(init), is_static(false), slot_index(SIZE_MAX), decl_fast_flags(classify_decl_fast(t)) {}
    };
    
    // One entry of a constructor's initializer list (C++ [class.base.init]): a base, a delegation or one of the class's own fields
    struct constructor_initializer {
        // unresolved: a name the list wrote that is neither (the load reports it)
        enum class kind_t : uint8_t { base, delegation, field, unresolved };

        std::string target; // "super", "this" (a delegation, the class's own name included), a base's name or a field's
        std::vector<expression_ptr> arguments;   // a base's or a delegation target's; a field's ride in `value`
        std::vector<uint8_t> arg_captures;
        kind_t kind = kind_t::base;
        // a field's initializer: what the declaration `T name(arguments);` would initialize it with (the parser builds it once the
        // class's fields are known)
        expression_ptr value;
        source_location location;   // the name as written

        constructor_initializer(const std::string& t, std::vector<expression_ptr> args)
            : target(t), arguments(std::move(args)) {}
        constructor_initializer(const std::string& t, std::vector<expression_ptr> args, kind_t k, const source_location& at)
            : target(t), arguments(std::move(args)), kind(k), location(at) {}
    };

    // Function declaration
    class function_decl : public declaration, public std::enable_shared_from_this<function_decl> {
    public:
        std::string_view name;  // Points to symbolizer storage (permanent)
        uint64_t name_id = UINT64_MAX;  // Interned ID for the function name
        std::vector<parameter> parameters;
        type_info_ptr return_type;
        std::shared_ptr<block_stmt> body;
        std::vector<constructor_initializer> initializers; // For constructor initialization lists
        bool is_override = false; // For override keyword in derived classes
        bool is_static = false;   // For static methods
        bool is_coroutine = false;
        bool is_nodiscard = false;   // [[nodiscard]]: a call whose result an expression statement drops fails the load
        bool is_pure = false;   // R name(params) = 0;: its class is abstract until an override; its body is the raise a call reaching it makes
        expression_ptr pure_default;   // a pure method's R x; value, which a super:: call of it yields (null: void, or no default)
        size_t local_count = 0;   // Total slots needed (params + locals) for stack allocation
        // A generic's instance (detail/generics.hpp): the stamp of the definition it was made from and the instance's qualified
        // name ("wire::decode<Cart>", "Request::json<Cart>"); 0 for a function written by hand. Defining an instance that is
        // already defined under the same stamp does nothing.
        uint64_t instance_stamp = 0;
        std::string_view instance_name;
        bool method_instance = false;   // the instance of a generic method: a member its class takes after its own declaration
        // a conversion declared as C++ declares it (operator int()): stored under its to_* name, shown as declared
        uint8_t conversion_spelling = detail::conversion_none;
        bool is_explicit = false;   // an explicit constructor or conversion operator: no implicit conversion runs it
        // The name a text about a call gives the function: a conversion operator as declared, a generic method's instance as its
        // class lists it
        std::string_view shown_name() const {
            if (conversion_spelling != detail::conversion_none) { return detail::conversion_operator_text(conversion_spelling); }
            return method_instance ? detail::member_display_name(name) : std::string_view(name);
        }
        bool instance_remade = false;   // class_decl::instance_remade

        // Shared immutable parameter storage, minted once per node: every function value
        // created from this declaration shares it instead of deep-copying the vector
        // (built lazily on the first mint - single-threaded; parallel bodies reject
        // nested declarations). Coroutine declarations additionally cache their owning
        // function_decl copy (the factory needs shared ownership of an AST the visitor
        // only sees by raw pointer).
        mutable std::shared_ptr<const std::vector<parameter>> shared_params_cache;
        mutable std::shared_ptr<function_decl> coroutine_mint_cache;
        // Non-coroutine declarations always mint with closure_env = nullptr, so the ONE
        // script_defined_function can be reused for every execution of this node under one
        // unit (the cached mint's unit id is the reuse condition; the coroutine copy's too)
        mutable std::shared_ptr<script_defined_function> mint_cache;
        // The unit whose code ran this declaration (methods, constructors, coroutines and namespace
        // functions run under it)
        mutable unit_stamp unit{};
        mutable uint64_t context = 0;   // a namespace function's declaring host entry (engine::host_entry_generation)
        // Return-epilogue classification memo (vm method frames; classify_return_conv
        // derives it from return_type alone, engine-independent). 0 = uncomputed. Same
        // benign-idempotent write pattern as script_defined_function::backend_return_conv.
        mutable uint8_t backend_return_conv = 0;
        // the vm backend that keeps this declaration alive until its retire point (vm_backend::retain_method_decl): its frames name it raw
        mutable const void* vm_retainer = nullptr;
        // vm: the declaration as the calls that leave its last parameters out enter it (vm_backend::entered_declaration), one form a count, each
        // holding the next and naming the declaration it shortens
        mutable std::shared_ptr<function_decl> shorter;
        const function_decl* shortens = nullptr;   // compared, never followed: a form its plan or a frame keeps may outlive it
        mutable uint8_t vm_lean_bind = 0;   // vm: 1 = every parameter a by-value slot in order an in-place argument may already be, 3 = those with T& parameters beside them, 2 = neither
        mutable uint64_t vm_lean_kinds = 0;   // vm: the lean bind as storage kinds (vm_backend.cpp lean_kinds_of; 0 = not yet computed)
        // a lambda's graft declaration or a function without a declared return type (`auto f()`): the kind its returns certainly yield (1 int,
        // 2 float, 3 bool), and for a function the program-scope names that kind rests on (the graft's guard checks them, as a call's proofs)
        mutable uint8_t graft_return_kind = 0;
        mutable std::vector<proof_global> graft_return_records;

        function_decl(const source_location& loc, std::string_view n, uint64_t id = UINT64_MAX)
            : declaration(loc, node_type::function_decl), name(n), name_id(id), is_override(false), is_static(false), is_coroutine(false), local_count(0) {}
    };

    // Class declaration
    class class_decl : public declaration {
    public:
        enum member_visibility {
            Public,
            Private,
            Protected
        };

        struct member {
            member_visibility visibility;
            declaration_ptr declaration;
        };

        std::string_view name;  // Points to symbolizer storage (permanent)
        uint64_t name_id = UINT64_MAX;  // Interned name for fast comparison (UINT64_MAX = not interned)
        std::vector<std::string_view> base_classes;  // Points to symbolizer storage (permanent)
        std::vector<member> members;
        bool nocopy = false;  // 'nocopy class': by-value copies of instances are errors (a deleted C++ copy constructor)
        bool nested = false;  // declared in a class, Q::Z in Q, and standing ahead of it
        struct nested_type {
            std::string_view name;
            source_location location;
            member_visibility visibility;
        };
        std::vector<nested_type> nested_types;   // the classes and enums its body declares, by bare name
        uint64_t instance_stamp = 0;   // a generic's instance (function_decl::instance_stamp); its name is the class's
        // the instances of generic methods a unit adds to a class another declaration defines: this node declares no class, its
        // members join the class named
        bool method_instances = false;
        // An instance is declared the moment everything it is built on is declared (class_registry's linker): the generic it
        // was made from (empty for a method's instance), the classes and enums its type arguments name, its bases and, for a
        // method's instance, the class it joins. The checker's order rule reads the same names from the request.
        std::string_view instance_generic;
        std::vector<std::string_view> instance_needs;
        // An instance its unit makes again because the unit declares its generic again (generic_instance_decl::remade): it is
        // declared as that declaration runs, not at an earlier declaration of the name. Never serialized.
        bool instance_remade = false;
        bool generic_marker = false;   // no class: a generic class's declaration ran (generic_decl::marker), `name` its qualified name
        uint64_t marker_stamp = 0;     // a marker's: the stamp of the definition whose declaration it is
        std::shared_ptr<const detail::generic_definition> marker_definition;   // a marker's: that definition. Never serialized.

        class_decl(const source_location& loc, std::string_view n, uint64_t nid = UINT64_MAX)
            : declaration(loc, node_type::class_decl), name(n), name_id(nid) {}    };

    // Namespace declaration
    class namespace_decl : public declaration {
    public:
        std::string_view name;  // Points to symbolizer storage (permanent)
        uint64_t name_id = UINT64_MAX;  // Interned name for fast comparison (UINT64_MAX = not interned)
        std::vector<declaration_ptr> declarations;  // Can hold functions, classes, variables

        namespace_decl(const source_location& loc, std::string_view n, uint64_t nid = UINT64_MAX)
            : declaration(loc, node_type::namespace_decl), name(n), name_id(nid) {}    };

    // expression as declaration (for top-level expressions)
    class expression_decl : public declaration {
    public:
        expression_ptr expression;
        bool implicit_return;  // True if this expression should implicitly return its value

        expression_decl(const source_location& loc, expression_ptr expr, bool implicit_ret = false)
            : declaration(loc, node_type::expression_decl), expression(expr), implicit_return(implicit_ret) { mark_result_discarded(expression.get()); }    };

    // statement as declaration (for top-level statements in scripting context)
    class statement_decl : public declaration {
    public:
        statement_ptr statement;

        statement_decl(const source_location& loc, statement_ptr stmt)
            : declaration(loc, node_type::statement_decl), statement(stmt) {}    };

    // include declaration - always parses the file
    class include_decl : public declaration {
    public:
        std::string path;  // The file path to include (for literal syntax)
        expression_ptr path_expr;  // The expression that evaluates to path (for function syntax)
        include_names around;

        // Constructor for literal syntax: include "file.jai"
        include_decl(const source_location& loc, const std::string& p)
            : declaration(loc, node_type::include_decl), path(p), path_expr(nullptr) {}

        // Constructor for expression syntax: include(expr)
        include_decl(const source_location& loc, expression_ptr expr)
            : declaration(loc, node_type::include_decl), path(), path_expr(expr) {}    };

    // import declaration - intelligently manages file parsing
    class import_decl : public declaration {
    public:
        std::string path;  // The file path to import (for literal syntax)
        expression_ptr path_expr;  // The expression that evaluates to path (for function syntax)

        // Constructor for literal syntax: import "file.jai"
        import_decl(const source_location& loc, const std::string& p)
            : declaration(loc, node_type::import_decl), path(p), path_expr(nullptr) {}

        // Constructor for expression syntax: import(expr)
        import_decl(const source_location& loc, expression_ptr expr)
            : declaration(loc, node_type::import_decl), path(), path_expr(expr) {}

        mutable import_site site;
    };

    // Enum declaration
    class enum_decl : public declaration {
    public:
        std::string_view name;
        uint64_t name_id;
        std::vector<std::pair<std::string_view, uint64_t>> values;  // name, symbol_id pairs
        std::vector<int64_t> numbers;   // each value's integer: its initializer, else the one before it plus one (the first 0); enum_flags: 1 << its place
        bool is_flags = false;          // enum_flags

        enum_decl(const source_location& loc, std::string_view n, uint64_t nid)
            : declaration(loc, node_type::enum_decl), name(n), name_id(nid) {}

        // The name as the program wrote it: a function's or a block's own enum is named for its function or its file (f().Kind,
        // f().Kind#2, {menu.jai}.Kind, {}.Kind), and no other name holds a dot
        static std::string_view written_name(std::string_view type) noexcept {
            const size_t dot = type.rfind('.');
            if (dot == std::string_view::npos) { return type; }
            type.remove_prefix(dot + 1);
            return type.substr(0, type.find('#'));
        }
        std::string_view written() const noexcept { return written_name(name); }
    };

    // Destructuring declaration: auto [x, y, z] = [1, 2, 3];
    class destructuring_decl : public declaration {
    public:
        std::vector<std::pair<std::string_view, uint64_t>> names;
        std::vector<size_t> slot_indices;
        // Parser escape analysis, per name (empty = no name escapes)
        std::vector<bool> ref_escaping;
        expression_ptr initializer;
        bool is_const = false;   // const auto [a, b] = e;
        bool is_var = false;     // var [a, b] = e;: each name a var
        bool auto_var = false;   // the checker: an auto over elements without a static type declares vars, as an auto over a var does

        bool declares_vars() const { return is_var || auto_var; }

        destructuring_decl(const source_location& loc, expression_ptr init)
            : declaration(loc, node_type::destructuring_decl), initializer(std::move(init)) {}
    };

    // extern declaration: a name defined outside the program (host-registered, another unit, a later dynamic
    // definition). The checker treats it as a declared global; both backends only record the name, so a use that
    // finds nothing defined says the extern was never defined (environment::undefined_text).
    class extern_decl : public declaration {
    public:
        type_info_ptr type;   // null for `extern name;` (var) and the function form
        bool is_function;     // extern function name; - a callable of unknown signature
        bool is_const = false;   // extern const T name;: this unit never writes it
        std::string_view name;   // qualified by the enclosing namespaces: `namespace game { extern a::b; }` names "game::a::b"
        uint64_t name_id;
        uint32_t written_at = 0;   // where the spelling the declaration wrote begins in name ("a::b" above)

        std::string_view written() const { return name.substr(written_at); }
        bool qualified() const { return name.find("::") != std::string_view::npos; }

        extern_decl(const source_location& loc, type_info_ptr t, bool fn, std::string_view n, uint64_t nid)
            : declaration(loc, node_type::extern_decl), type(std::move(t)), is_function(fn), name(n), name_id(nid) {}
    };

    // A generic's declaration (docs/site/guide/21-generics.html): nothing runs here but the engine learning the definition, which
    // every unit that names the generic instantiates from
    class generic_decl : public declaration {
    public:
        std::shared_ptr<const detail::generic_definition> definition;
        // What a generic class's declaration runs, in both backends, by the path a class declaration takes: a class_decl
        // flagged generic_marker, which tells the linker the generic is declared (detail::generic_marker makes it; null for
        // a function's or a method's)
        mutable std::shared_ptr<class_decl> marker;
        mutable bool marker_made = false;

        generic_decl(const source_location& loc, std::shared_ptr<const detail::generic_definition> d)
            : declaration(loc, node_type::generic_decl), definition(std::move(d)) {}
    };

    // An instance a unit asks for; `location` is where its text first names it. The unit's requests stand ahead of its own
    // declarations, each followed by the instance's declarations once made (they carry instance_stamp), so a unit offers its
    // instances as it starts; a request that could not be made keeps why.
    class generic_instance_decl : public declaration {
    public:
        struct failure {
            source_location at;
            std::string message;
        };
        struct bound {
            std::string parameter;   // T
            std::string argument;    // the argument's canonical spelling
            std::string requires_;   // the bound, with the arguments in place
        };

        std::string_view name;      // the instance's qualified name: Stack<int>, shop::Stack<shop::Product>, wire::decode<Cart>
        uint64_t name_id = UINT64_MAX;
        std::string_view generic;   // the generic's qualified name
        // What identifies the instance beside its name (detail::generic_instance_id): the stamp of the definition a function's
        // or a method's is made from, two overloads that take the same type arguments being two instances of one name; 0 for a class's
        uint64_t stamp = 0;
        std::vector<type_info_ptr> arguments;
        std::string_view within;    // the instance whose text asked for this one; empty for the unit's own text
        uint64_t within_stamp = 0;  // and its stamp
        std::vector<std::string_view> needs;   // what the instance waits for (class_decl::instance_needs)
        bool expanded = false;
        bool unresolved = false;    // no generic of that name was declared when it was asked for: asked again at the next check
        bool as_value = false;      // the text names it where a value stands (extend(obj, More<int>)), as a class's name can stand
        std::vector<bound> bounds;
        std::vector<failure> failures;
        std::string file;           // the generic's file (the unit's own text when empty or equal to it)
        // the definition a checker's request resolved (a function's overload, a method): never serialized, read once
        std::shared_ptr<const detail::generic_definition> definition;
        // The unit did not name this instance: it lived in the engine when the unit declared its generic again, and is made
        // again from that declaration (engine.cpp note_remade_instances). One the declaration cannot make is dropped with a
        // warning; one the unit's own text comes to name is the unit's from then on. Never serialized.
        bool remade = false;
        // What a request of the unit's own text has set off (engine.cpp instantiate_generic): the instances made for it, those
        // its instances' text names counted, and that one of them passed a limit (detail::k_generic_depth_limit, its name's,
        // this count's), after which nothing more is made for it. Never serialized.
        uint32_t set_off = 0;
        bool overgrown = false;

        generic_instance_decl(const source_location& loc, std::string_view n, uint64_t nid)
            : declaration(loc, node_type::generic_instance_decl), name(n), name_id(nid) {}
        detail::generic_instance_id id() const { return {name, stamp}; }
        detail::generic_instance_id asker() const { return {within, within_stamp}; }
    };

    inline void mark_result_discarded(expression* e) {
        while (e) {
            if (e->get_type() == node_type::ternary_expr) {
                auto* t = static_cast<ternary_expr*>(e);
                mark_result_discarded(t->then_expression.get());
                e = t->else_expression.get();
                continue;
            }
            if (e->get_type() != node_type::call_expr) { return; }
            static_cast<call_expr*>(e)->result_discarded = true;
            expression* callee = static_cast<call_expr*>(e)->callee.get();
            if (callee && callee->get_type() == node_type::member_expr) {
                static_cast<member_expr*>(callee)->call_result_discarded = true;
                return;
            }
            if (!callee || callee->get_type() != node_type::lambda_expr) { return; }
            const auto* body = static_cast<const lambda_expr*>(callee)->body.get();
            if (!body || body->get_type() != node_type::block_stmt) { return; }
            const auto& decls = static_cast<const block_stmt*>(body)->declarations;
            if (decls.size() != 1 || decls[0]->get_type() != node_type::statement_decl) { return; }
            const statement* only = static_cast<const statement_decl*>(decls[0].get())->statement.get();
            if (!only || only->get_type() != node_type::return_stmt) { return; }
            e = static_cast<const return_stmt*>(only)->value.get();
        }
    }

    namespace detail {
        // A frame of a `?.` chain's lambda (parser::null_chain_rest), standing at its one statement: a trace names no frame of it
        // (KEEP the one test for both backends' traces)
        inline bool null_chain_frame(const ast_node* statement) noexcept {
            if (statement && statement->get_type() == node_type::statement_decl) { statement = static_cast<const statement_decl*>(statement)->statement.get(); }
            if (!statement || statement->get_type() != node_type::return_stmt) { return false; }
            const expression* value = static_cast<const return_stmt*>(statement)->value.get();
            return value && value->get_type() == node_type::ternary_expr && static_cast<const ternary_expr*>(value)->null_chain == ternary_expr::chain_lambda_test;
        }

        // Where a frame standing ahead of every statement (a constructor's prologue, a binding that raised there) is placed: at its
        // body's first statement, as a function's frame stands there from its entry
        inline const source_location* body_entry_location(const block_stmt* body) noexcept {
            if (!body) { return nullptr; }
            return body->declarations.empty() || !body->declarations.front() ? &body->location : &body->declarations.front()->location;
        }

        // The const verdict a write or binding site holds, whatever it is (detail::const_site_of names the stamped ones); null for a node that
        // holds none
        inline const const_site* const_site_at(const ast_node* node) noexcept {
            if (!node) { return nullptr; }
            switch (node->get_type()) {
                case node_type::assignment_expr: return &static_cast<const assignment_expr*>(node)->const_check;
                case node_type::unary_expr: return &static_cast<const unary_expr*>(node)->const_check;
                case node_type::call_expr: return &static_cast<const call_expr*>(node)->const_check;
                case node_type::cast_expr: return &static_cast<const cast_expr*>(node)->const_check;
                case node_type::variable_decl: return &static_cast<const variable_decl*>(node)->const_check;
                case node_type::return_stmt: return &static_cast<const return_stmt*>(node)->const_check;
                case node_type::range_for_stmt: return &static_cast<const range_for_stmt*>(node)->const_check;
                case node_type::lambda_expr: return &static_cast<const lambda_expr*>(node)->const_check;
                default: return nullptr;
            }
        }

        // A switch condition that can make the temporary its switch's scope holds (switch_stmt::subject_slot): a name's object or a literal is
        // no temporary
        inline bool switch_subject_temporary(const expression& condition) noexcept {
            return condition.get_type() != node_type::identifier_expr && condition.get_type() != node_type::literal_expr;
        }
    }

} // namespace jai

#endif // __JAISCRIPT_DETAIL_AST_HPP__
