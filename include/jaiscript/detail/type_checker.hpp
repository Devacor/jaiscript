#pragma once

#ifndef __JAISCRIPT_DETAIL_TYPE_CHECKER_HPP__
#define __JAISCRIPT_DETAIL_TYPE_CHECKER_HPP__

// Static type checking (docs/site/embedding/06-static-checking.html), strict by default. Backend-neutral: walks the
// parsed AST both backends share, once per unique source (amortized like parsing).
// This header stays light — engine.hpp includes it for the mode/diagnostics API; the
// walker lives in source/implementation/type_checker.cpp.

#include <jaiscript/detail/source_loading.hpp>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jai {

    class engine;
    class environment;
    class ast_node;
    class declaration;
    class expression;
    class class_decl;
    class function_decl;
        class variable_decl;
    class enum_decl;
    class type_info;
    struct const_site;
    struct const_undo_log;
    struct include_names;
    using declaration_ptr = std::shared_ptr<declaration>;

    struct check_diagnostic {
        enum class level : uint8_t { warning, error };
        level severity = level::error;
        size_t line = 0;
        size_t column = 0;
        std::string message;
        // Related source point (e.g. the declaration a bad assignment violates); 0 = none.
        size_t related_line = 0;
        size_t related_column = 0;
        // A diagnostic in a template a call expanded (template(...)) or in a generic another file declares: that file's path,
        // its line and column; empty = the unit's
        std::string file;
        // A diagnostic inside a generic's instance: "in Stack<int>, instantiated at app.jai:12:5", outermost instance last
        std::vector<std::string> notes;
        // The related point's file when it is not the diagnostic's own (an instance of a generic another file declares)
        std::string related_file;
    };

    struct check_report {
        std::vector<check_diagnostic> diagnostics;
        // True when the diagnostic cap (detail::k_check_diagnostic_cap) was hit.
        bool capped = false;

        bool has_errors() const {
            for (const auto& d : diagnostics) {
                if (d.severity == check_diagnostic::level::error) { return true; }
            }
            return false;
        }
        size_t error_count() const {
            size_t n = 0;
            for (const auto& d : diagnostics) {
                if (d.severity == check_diagnostic::level::error) { ++n; }
            }
            return n;
        }

        // Compiler-style listing, one diagnostic per entry:
        //   script:12:5: error: cannot assign 'string' to 'x' declared 'int' (declared at 8:3)
        //       int x = "hello";
        //           ^
        // The offending source line + caret are included when `source` is provided
        // (a jaibite loaded from bytes has no source; the location prefix still prints).
        std::string format(std::string_view source = {}, std::string_view script_name = "<script>") const;
    };

    // Static-check failure: thrown by execute()/jaibite creation/load before any code
    // runs. what() carries the full accumulated, location-sorted, deduplicated listing.
    class static_check_error : public std::runtime_error {
    public:
        explicit static_check_error(const std::string& message) : std::runtime_error(message) {}
    };

    // Stamp counters from one proof pass (engine::last_proof_stats): nodes that received a
    // proof, by kind. Independent of diagnostics; all zero after a clearing pass.
    struct proof_stats {
        uint32_t stores = 0;    // assignment_expr::static_store_proof
        uint32_t returns = 0;   // return_stmt::static_return_proof
        uint32_t deferred = 0;  // program-table classes the walk met before the engine defined them: the unit's proofs re-stamp after the next import
    };

    // A tool's view of the walk (tools/lsp): every expression's inferred static type, in the
    // checker's own lattice and spelling.
    struct check_expression_type {
        enum class kind_t : uint8_t {
            unknown, null_k, int_k, float_k, string_k, char_k, bool_k,
            array_k, map_k, function_k, object_k, weak_k, class_ref_k, enum_ref_k, utf8_k
        };
        kind_t kind = kind_t::unknown;
        std::string_view cls{};            // object_k / class_ref_k / enum_ref_k
        const type_info* ti = nullptr;     // the declared type it came from, when there is one
        bool tentative = false;
        bool narrowed = false;             // a flow test narrowed the name read here (its declaration says less)
        std::string name;
    };

    class check_observer {
    public:
        virtual ~check_observer() = default;
        virtual void expression_type(const expression* e, const check_expression_type& t) = 0;
    };

    namespace detail {

        struct generic_request;      // detail/generics.hpp
        struct generic_kept_instance;
        struct generic_definition;

        inline constexpr size_t k_check_diagnostic_cap = 100;
        // a scope's second declaration of `name`; `included_again`: the file whose one declaration of it a second include read again
        std::string redeclaration_text(std::string_view name, std::string_view included_again = {});
        // the outside name a walk records when it reads the program's constant texts (never an identifier)
        inline constexpr std::string_view k_outside_constants = "#constants";

        // Program closure classes (engine.cpp): every
        // top-level class of every closure unit by name, the declaring node kept alive here so
        // the checker can model it exactly as it models the unit's own classes. A re-gather
        // replaces an entry (newest declaration wins); a unit's own declaration always wins
        // over the table.
        using program_class_map = std::unordered_map<std::string, std::shared_ptr<class_decl>>;
        // Program closure functions: name -> unit path -> the unit's declarations of it, a namespace's function under its qualified
        // name ("shop::tax": what a call of it checks against in another unit). A re-gather of a unit replaces its own; the
        // declarations stay alive with the table, so a stamped decl never dangles and no address is reused. A call whose name the
        // unit does not declare, and exactly one other unit declares once, resolves to that decl for the inliner and the argument
        // proofs, and the diagnostics check the call against it (its count, its arguments, the use of its result).
        using program_function_map = std::unordered_map<std::string, std::unordered_map<std::string, std::vector<std::shared_ptr<const function_decl>>>>;
        // Program closure globals: name -> unit path -> the unit's top-level variable declarations of it, a namespace's variable
        // under its qualified name (kept alive like the functions). A name the unit does not declare, and exactly one other unit
        // declares once with a spelled non-reference type,
        // is typed by that declaration in the proof pass; a class-typed one is typed once its class is defined, and a unit whose
        // proofs waited re-stamps after each import completes (proof_stats::deferred). The diagnostics read a scalar, text, container
        // or math one by it (tentative), and check a store against it.
        using program_global_map = std::unordered_map<std::string, std::unordered_map<std::string, std::vector<std::shared_ptr<const variable_decl>>>>;
        // Program closure enums: name -> unit path -> the unit's top-level enum of that name. An enum exactly one unit declares names a
        // map<string,int> cell; a read of one of its values runs no user code (member_expr::enum_constant)
        using program_enum_map = std::unordered_map<std::string, std::unordered_map<std::string, std::shared_ptr<const enum_decl>>>;

    // What a bite's parse and its checked-clean stamp rest on beyond its own text, so a load asks the loading engine the same
    // questions: the namespace classes the parse asked about (parser::namespace_queries) with the engine's answer to each ('1':
    // the class exists), and the names the check resolved outside the unit (check_options::outside) under the key of what
    // they resolved to.
    struct jaibite_context {
        std::vector<std::string> namespace_queries;
        std::string namespace_answers;
        std::vector<std::string> outside;
        uint64_t outside_key = 0;
        // '<' after a name (detail/less_than.hpp): each query the parse's sites asked, what answered it, and whether the parse
        // was settled (made with the files the unit names pooled, or naming none)
        std::vector<std::string> less_queries;
        std::string less_answers;
        bool less_settled = true;
        // the files the parse spliced (templates, function-body includes) and the units' files its generic instances were made
        // from, by path and identity, and the unit's path when its cache was written: a cache file stands for the unit only at
        // that path, while every spliced file holds those bytes and every such unit's file that text
        std::vector<source_stamp> spliced;
        std::string spliced_into;
        uint64_t spliced_ladder = 0;   // the include paths and working directory a spliced path resolved against
        bool empty() const { return namespace_queries.empty() && outside.empty() && less_queries.empty() && spliced.empty(); }
    };
        // Where an include runs its file: in a block, a function's body or beside a host's instance variables. The variables that stand
        // there answer a name ahead of the program's
        struct include_place {
            std::weak_ptr<environment> in;
            const std::unordered_set<std::string>* program = nullptr;   // beside a host's instance variables: the program's own names, no place's
            std::shared_ptr<const include_names> around;   // the include's, in a block or a function's body
            struct found {
                bool held = false, constant = false;
                bool declared = false;   // by a function or a block there: no member of its class or its namespace
                bool operator==(const found&) const = default;
            };
            std::unordered_map<std::string, found> names;   // those of its variables the file asks for
            found holds(engine& eng, const std::string& name) const;
            bool given() const { return around || !names.empty() || !in.expired(); }
        };
        // One checker walk does two independent jobs: diagnostics (off -> the report stays
        // empty) and the proof pass (stamp = derive and write proofs onto the AST, clear =
        // reset every proof field, leave = never touch them, e.g. the per-call instance-
        // variable check that must not disturb the cached entry's stamps).
        struct check_options {
            bool diagnostics = true;
            enum class proofs_t : uint8_t { leave, stamp, clear };
            proofs_t proofs = proofs_t::stamp;
            proof_stats* stats = nullptr;   // filled by stamp/clear passes when given
            // Program closure names (engine.cpp): every
            // top-level name of every unit reachable through literal import/include, treated
            // exactly like extra_globals.
            const std::unordered_set<std::string>* program_names = nullptr;
            // Program closure classes: consulted when the unit's own class table misses, ahead
            // of the engine's registrations. Diagnostics only until the class is registered -
            // a member typed through the table alone never seeds a proof.
            const program_class_map* program_classes = nullptr;
            const program_function_map* program_functions = nullptr;
            const program_global_map* program_globals = nullptr;
            const program_enum_map* program_enums = nullptr;
            std::vector<std::string>* deferred_classes = nullptr;   // out: the program-table classes the walk met before the engine defined them
            // a loaded unit re-checked against a reload's declarations: it runs again only after the reload has migrated every live
            // instance, so a class the engine holds under another shape is read in its new one (no receiver is old-shaped); it stamps
            // nothing on the unit (a const verdict, a proof), which is judged again once the reload applies (engine::change_const, the
            // proofs' restamp)
            bool reload_dependent = false;
            // the unit ran, and is judged again (not checked for a run to come): a namespace's variable is const as its cell's mark says now,
            // whatever the unit's own declaration of it says
            bool unit_ran = false;
            // out: what a check that sees no old shape raises for the reads this one allows a migration (a field the unit's
            // redefinition drops): a later reload's check of the unit finds them known
            std::vector<check_diagnostic>* old_shape_reads = nullptr;
            // out: each const site and const use the walk stamps, with what it held before (engine::change_const takes a refused change back)
            const_undo_log* const_undo = nullptr;
            // out, sorted: every name the walk asked the engine or the program tables about, the outside declarations its verdict
            // rests on (engine.cpp keys a checked-clean stamp by what they resolve to)
            std::vector<std::string>* outside = nullptr;
            check_observer* observer = nullptr;
            // out: the generic instances the walk needs that the unit does not declare yet (a call's, by its given or deduced type
            // arguments). The engine declares them and checks again; null leaves such a call untyped.
            std::vector<generic_request>* generic_requests = nullptr;
            // A unit that declares a generic again makes the instances the engine holds again (generic_instance_decl::remade).
            // out: each one an error of the walk lies in, with that error. in: those the engine gave up on, which keep their
            // earlier declaration: the walk warns of each.
            std::vector<generic_kept_instance>* remade_failures = nullptr;
            const std::vector<generic_kept_instance>* kept_instances = nullptr;
            // The load that gathered this unit (engine.cpp), asked only where two units define one function: a unit's place in the run,
            // the (line, column) of every top-level literal import or include from the root down to it (the root's empty; null for a
            // unit the load does not order), and this unit's path. Of two units' definitions of one function the one whose place, its
            // own appended, comes later runs later: only its unit's check warns of the pair
            const std::vector<std::pair<size_t, size_t>>* (*unit_run_chain)(void* a_load, const std::string& a_unit) = nullptr;
            void* load = nullptr;
            const std::string* unit_path = nullptr;
            // the file of the unit's own text, given where its first declaration may be another file's: a file an include runs in a block
            // starts with the text of one it includes
            const std::string* unit_file = nullptr;
            include_place* place = nullptr;   // where the include that runs this unit stands; its names are filled in
        };

        // Every top-level name `decls` declares (functions, variables, externs, destructured
        // names, classes, enums and their values, namespaces with every `::` prefix, namespace
        // members flattened) - the unit's contribution to a program closure.
        void collect_unit_names(const std::vector<declaration_ptr>& decls, std::unordered_set<std::string>& out);
        // Every top-level class `decls` declares (namespace members flattened), newest wins; true when an entry changed.
        bool collect_unit_classes(const std::vector<declaration_ptr>& decls, program_class_map& out);
        // The member `name` of the class `cls`, else of its nearest base: 'c' a class, 'C' one that is not public, 's' a static, 'f' a
        // field or 'm' a method, then the class that declares it; empty for none. A name ":Q" is answered by itself where the class
        // is Q or derives from it. A class `classes` does not hold is asked of `beyond`.
        std::string class_member(const program_class_map& classes, std::string_view cls, std::string_view name,
                                 const std::function<std::string(const std::string&)>& beyond);
        // Every free function `decls` declares at the top level or in a namespace (qualified), under the unit's path (its earlier
        // entry replaced); collect_unit_globals does the same for variables.
        void collect_unit_functions(const std::vector<declaration_ptr>& decls, const std::string& unit_path, program_function_map& out);
        void collect_unit_globals(const std::vector<declaration_ptr>& decls, const std::string& unit_path, program_global_map& out);
        void collect_unit_enums(const std::vector<declaration_ptr>& decls, const std::string& unit_path, program_enum_map& out);
        // The enums of its blocks and lambdas outside every function, which are typed by their file's base name ({menu.jai}.Kind);
        // false where it declares none and declared none
        bool collect_block_enums(const std::vector<declaration_ptr>& decls, const std::string& unit_path, program_enum_map& out);
        // Every literal import path below the unit's top level (an import runs at program scope wherever it is written)
        void collect_unit_imports(const std::vector<declaration_ptr>& decls, std::vector<std::string>& out);

        // AST-level static check against `eng`'s current registration surface.
        // extra_globals: names the host defines for this execution (instance variables).
        // Diagnostics come back location-sorted and deduplicated, capped at
        // k_check_diagnostic_cap. Callers decide what to do with it.
        check_report run_static_check(engine& eng, const std::vector<declaration_ptr>& decls,
                                      const std::vector<std::string>* extra_globals = nullptr,
                                      check_options opts = {});
        // What each '<' query's head names by the checker's own lookup over `decls`, the program's pools in `opts` and the engine:
        // one answer per query (detail/less_than.hpp)
        std::string less_than_answers(engine& eng, const std::vector<declaration_ptr>& decls, const std::vector<std::string>& queries, check_options opts);

        // Cross-engine AST stamp transfer for engine::clone(): copies every checker-written
        // proof/type stamp from originals to deserialized copies, remapping type_info* and
        // function_decl pointers into the target engine.
        struct checker_stamp_remap {
            void* ctx = nullptr;
            type_info* (*remap_type)(void*, const type_info*) = nullptr;
            std::shared_ptr<const function_decl> (*remap_decl)(void*, const std::shared_ptr<const function_decl>&) = nullptr;
        };
        void copy_checker_stamps_remapped(
            const std::vector<const ast_node*>& originals,
            const std::vector<ast_node*>& copies,
            const checker_stamp_remap& remap);

    } // namespace detail

} // namespace jai

#endif // __JAISCRIPT_DETAIL_TYPE_CHECKER_HPP__
