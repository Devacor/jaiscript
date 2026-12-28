#pragma once

#ifndef __JAISCRIPT_VM_VM_COMPILER_HPP__
#define __JAISCRIPT_VM_VM_COMPILER_HPP__

#include "chunk.hpp"
#include "normal_form.hpp"
#include <jaiscript/detail/native_stack.hpp>
#include <functional>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jai {
    struct builtin_method_registries;
    class engine;
    class script_class_definition;
}

namespace jai::detail { enum class math_fn : uint8_t; struct body_walker; }

namespace jai::vm {
    // a class's static method whose frame needs no static scope: 0 for a body that needs it (it names a static field of the
    // chain bare and a_fields is not set, or a static method other than to call it, holds a lambda, a nested declaration, `this`, an include
    // or a parallel loop, or takes a default), else a hash of the statics it names bare, which its own compile binds (chunk::static_body)
    uint64_t static_free_of_scope(class_definition& a_class, const function_decl& a_method, string_symbolizer& a_symbols, bool a_fields = false);
    // a class below top answers member with another body than body
    bool overridden_below(const class_definition& top, uint64_t member, const block_stmt* body);

    class vm_compiler {
    public:
        explicit vm_compiler(string_symbolizer* symbolizer,
                             const builtin_method_registries* builtins = nullptr)
            : symbolizer_(symbolizer), builtins_(builtins) {}

        void register_source(bool on) { register_source_ = on; }
        // hangs a body's register form on its general-form chunk (vm_backend::translate_body); the lambdas this compiler meets ask
        void register_bodies(std::function<bool(chunk&, std::string_view, const std::vector<parameter>&)> translate) { translate_body_ = std::move(translate); }
        // the engine whose names, types and stamps a compile reads
        void bind_engine(const engine* e) { engine_ = e; stamp_engine_ = e; }
        // the declaring class of the next method body compile_callable compiles (null: not a method body)
        void member_class(const class_definition* cls) { member_class_ = cls; }
        const chunk::static_body& statics() const noexcept { return statics_; }
        // the next compile is a namespace's top-level declaration: the closures it makes close over the running unit's view
        void namespace_top_level(bool on) { namespace_top_level_ = on; }
        // A constructor's prologue (C++ [class.base.init]), compiled ahead of its body in the constructor's own frame: a delegation's
        // target, else each base in declaration order, then the level's own field initializers; its initializer-list arguments read
        // the constructor's parameters by name (name_slots), its field initializers never do (C++ [class.mem])
        struct constructor_prologue {
            const class_definition* level = nullptr;
            const constructor_initializer* delegation = nullptr;
            std::vector<chunk::ctor_step> steps;                        // one per base in declaration order (or the delegation's level)
            std::vector<const constructor_initializer*> initializers;   // each step's initializer (null: default-constructed)
            // listed: a member initializer, which reads the parameters; own: a field left to its initializer that needs no code, its place among the level's
            struct field_step { uint64_t field_id; expression_ptr value; bool listed; uint32_t own = k_invalid_u32; };
            std::vector<field_step> fields;                             // the level's own fields the prologue evaluates, in declaration order
            bool literal_fields = false;                                // the level's chain has only literals: one op_ctor_literals makes the level's
            uint64_t definitions = 0;                                   // the class definitions `own` was read under
            std::unordered_map<uint64_t, uint32_t> name_slots;
            std::shared_ptr<ast_node> origin;                           // the constructor: where a step without arguments stands
            bool evaluates = false;                                     // an argument or a field's value runs code: the prologue needs a scope of its own
        };
        // the prologue the next compile_callable compiles ahead of its body (null: none)
        void constructor_prologue_for(const constructor_prologue* prologue) { prologue_ = prologue; }
        // the class a scope's compiles read (and a constructor's prologue): the compiler names neither past the scope, a throw included
        struct member_scope {
            vm_compiler& compiler;
            member_scope(vm_compiler& a_compiler, const class_definition* cls, const constructor_prologue* prologue = nullptr, const chunk::static_body& a_statics = {}) : compiler(a_compiler) {
                compiler.member_class(cls);
                compiler.constructor_prologue_for(prologue);
                compiler.statics_ = a_statics;
            }
            ~member_scope() { compiler.constructor_prologue_for(nullptr); compiler.member_class(nullptr); compiler.statics_ = {}; }
            member_scope(const member_scope&) = delete;
            member_scope& operator=(const member_scope&) = delete;
        };
        // The next body is a function's written in the code of that class alone (chunk::access_sole)
        struct written_scope {
            vm_compiler& compiler;
            written_scope(vm_compiler& a_compiler, const class_definition* cls) noexcept : compiler(a_compiler) { compiler.written_in_ = cls; }
            ~written_scope() { compiler.written_in_ = nullptr; }
            written_scope(const written_scope&) = delete;
            written_scope& operator=(const written_scope&) = delete;
        };
        const class_definition* written_in() const noexcept { return written_in_; }
        // The scope the next body runs in, where its bare names and its calls' leaves are found: a namespace's view (detail/namespace_scope.hpp),
        // a lambda's own, a parallel worker's. Null: the program's, and on a worker a body that takes no leaf
        struct code_scope {
            vm_compiler& compiler;
            environment* const outer;
            code_scope(vm_compiler& a_compiler, environment* a_scope) noexcept : compiler(a_compiler), outer(std::exchange(a_compiler.runs_in_, a_scope)) {}
            ~code_scope() { compiler.runs_in_ = outer; }
            code_scope(const code_scope&) = delete;
            code_scope& operator=(const code_scope&) = delete;
        };
        environment* runs_in() const noexcept { return runs_in_; }
        // Save and reset all body-scoped compiler state while compiling a separate callee body (e.g. for register inlining)
        struct clean_body_scope {
            vm_compiler& compiler;
            const class_definition* prev_member;
            chunk::static_body prev_statics;
            const constructor_prologue* prev_prologue;
            environment* prev_runs_in;
            const class_definition* prev_written;
            bool prev_ns_top;
            clean_body_scope(vm_compiler& a_compiler, const class_definition* cls = nullptr, const chunk::static_body& a_statics = {})
                : compiler(a_compiler), prev_member(a_compiler.member_class_), prev_statics(a_compiler.statics_), prev_prologue(a_compiler.prologue_),
                  prev_runs_in(a_compiler.runs_in_), prev_written(a_compiler.written_in_), prev_ns_top(a_compiler.namespace_top_level_) {
                compiler.member_class_ = cls;
                compiler.statics_ = a_statics;
                compiler.prologue_ = nullptr;
                compiler.runs_in_ = nullptr;
                compiler.written_in_ = nullptr;
                compiler.namespace_top_level_ = false;
            }
            ~clean_body_scope() {
                compiler.member_class_ = prev_member;
                compiler.statics_ = prev_statics;
                compiler.prologue_ = prev_prologue;
                compiler.runs_in_ = prev_runs_in;
                compiler.written_in_ = prev_written;
                compiler.namespace_top_level_ = prev_ns_top;
            }
            clean_body_scope(const clean_body_scope&) = delete;
            clean_body_scope& operator=(const clean_body_scope&) = delete;
        };

        // A body whose code relies on a program variable's or a field's declared type (chunk::trusted_names), and what compiles it again
        // after a retype (vm_backend::retyped); a constructor's compiles again at the class definition epoch instead
        struct trusting_body {
            std::weak_ptr<chunk> code;
            std::string name;
            std::vector<parameter> parameters;
            std::weak_ptr<block_stmt> body;   // weak: the chunk holds it (chunk::owner_body), and a record keeps no reloaded version's code alive
            size_t local_count = 0;
            const class_definition* member_class = nullptr;
            bool lambda = false;   // compiled by a lambda's own compiler
            chunk::static_body statics;
        };
        std::vector<trusting_body> take_trusting() { return std::exchange(trusting_, {}); }
        // the body compiled again as it was compiled first, from the bindings as they stand now (registering nothing); null once the body died
        std::shared_ptr<chunk> recompile_trusting(const trusting_body& a_body);

        // program_frame: the chunk runs in a program frame with a window (vm_backend::run_program), so its block-scoped declarations take slots
        std::shared_ptr<chunk> compile_program(const std::vector<declaration_ptr>& declarations, bool program_frame = false);
        static bool holds_loop(const statement& s);
        // A class's operator[] that m[i] enters as a method: its index is given as a value, which a copy of a class's object would show
        static bool subscript_is_call(const function_decl& fn);
        std::shared_ptr<chunk> compile_callable(std::string_view name,
                                                const std::vector<parameter>& parameters,
                                                const std::shared_ptr<block_stmt>& body,
                                                size_t local_count);
        // Env-only lookups; safe to invoke mid-run (class decls, field initializers)
        std::shared_ptr<chunk> compile_standalone_expression(const expression_ptr& expr);
        std::shared_ptr<chunk> compile_standalone_declaration(const declaration_ptr& decl);
    private:
        const std::unordered_map<uint64_t, uint32_t>* name_slots_ = nullptr;   // a constructor prologue's parameter names
    public:
        // A class level's field initializers outside a constructor (an aggregate's, a reload's): one body over the initializer
        // environment, each value stored into this's field
        std::shared_ptr<chunk> compile_level_initializers(std::string_view name, const std::vector<std::pair<uint64_t, expression_ptr>>& initializers);
        // a bare name of a member-class body that no class its receiver can have takes as a member: the body's class and bases and every
        // class now deriving from it (a const fold of the name asks it again at every layout move)
        static bool program_read_proven(const class_definition* cls, uint64_t id, const engine* eng, string_symbolizer* names);
        // the program scope's one cell of the name while it holds an int, a float or a bool under its canonical stamp as a const (a_marked
        // false: a binding ahead of its declaration's const mark is taken on trust)
        static const script_value* program_const_cell(const engine& eng, uint64_t id, bool a_marked = true);
        // The int, float, bool or char of the const a read names through a namespace, a class or an enum: `ns::x`, `C::K`, `E::v`, `ns::E::v` and
        // an enum's E.v; none where it names a function or a member out of a stranger's reach. from: the scope the read runs in, where one of its
        // own may hold another enum of the name
        static std::optional<script_value> scoped_const(const engine& eng, const member_expr& read, environment* from);

    private:
        enum class region_kind : uint8_t {
            loop,        // while / C-style for: break + continue target
            range_for,   // break + continue target; iteration state popped at the exit label
            switch_ctx,  // consumes break; continue passes through (the stack form pops its [value, ft] pair)
            try_block,   // pass-through: op_try_pop before jumps that exit it
            catch_block, // pass-through: op_catch_end before jumps that exit it
        };

        struct loop_context {
            region_kind kind = region_kind::loop;
            std::vector<size_t> break_patches;
            std::vector<size_t> continue_patches;
            size_t continue_target = k_invalid_u32;   // known target (while/range-for); patches used otherwise
            bool continue_is_loop_back = false;       // while: continue re-checks budget via loop_back
            size_t scope_depth = 0;
            size_t kill_depth = 0;                     // kill scopes open outside the region: a jump out of it destroys the ones above
            const ast_node* stmt = nullptr;            // a loop's statement, for its back edge
            bool switch_stack_pair = false;            // a switch on the stack form: its [value, ft] pair sits on the value stack
            uint32_t switch_subject = k_invalid_u32;   // a switch's subject temp that may own an instance: a jump out of the switch kills it
        };

        struct callable_context {
            size_t frame_slots = SIZE_MAX;   // the callable's own slot count as its declaration gives it (a closure body's names below it are its frame's)
            bool coroutine_body = false;   // the body yields: it runs on a fiber frame
            // Symbols this callable itself declares (params + locals): identifiers outside
            // this set compile to env lookups, never to baked (possibly outer-frame) slots.
            std::unordered_set<uint64_t> declared;
            // reference declarations bound to a value the unit declares (a value slot, a program-level value
            // declaration, an alias already plain), slot -> symbol: their dereference is a cell, never a getter
            std::unordered_map<uint32_t, uint64_t> plain_refs;
            // slots a reference or a capture may reach (declarations and parameters the parser marked escaping, reference
            // parameters): user code run by a hoisted read may rebind them, so they never stay in place ahead of such a read
            std::unordered_set<uint32_t> escaping;
            // slots something outside the body may hold a reference to (lent_locals_walker), over the whole body: read_ahead_of
            std::unordered_set<uint32_t> lent;
            // value slots declared int, float or bool: they hold that kind at every point, so a unary or an intrinsic over
            // one runs no user operator or conversion
            std::unordered_set<uint32_t> primitive_slots;
            // the declared type of each value slot as its declaration compiled (null: untyped): what a store of the variable enforces
            std::unordered_map<uint32_t, const type_info*> slot_types;
            std::unordered_map<uint32_t, const type_info*> loop_references;   // a by-reference range-for variable's declared type while its body compiles
            std::unordered_set<uint32_t> class_value_free_autos;   // untyped slots of autos the checker proved never hold a class value
            std::unordered_map<uint32_t, bool> level_slots;   // parameters and declared locals: the type (a reference's referent's) may hold an object
            std::unordered_map<uint32_t, const type_info*> auto_types;   // untyped slots of autos: the initializer's static type (variable_decl::auto_static_type)
            std::unordered_set<uint32_t> parameter_slots;   // the callable's by-value parameters: a return of one copies when a user copy constructor would run
            std::unordered_set<uint32_t> reference_parameter_slots;   // the callable's reference parameters: each names storage its caller passed, never a value of this frame
            std::unordered_set<uint32_t> reference_declarations;   // the slots of its reference declarations (an escaping one passes its reference on, it boxes nothing)
            std::unordered_set<uint32_t> property_references;   // those that may name a host's property (may_name_a_property)
            std::unordered_set<uint32_t> holding_references;   // those that hold a cell until their slot dies (reference_holds_object)
            const std::vector<parameter>* parameters = nullptr;
            size_t compound_element = SIZE_MAX;   // the slot that holds a class compound's target element, a reference the body's compounds share
            bool active = false;
            // back to a fresh context in place: an empty table stays as it is and a held one keeps its storage (a compile's exit runs this)
            void reset() noexcept {
                const auto clear = [](auto& c) { if (!c.empty()) { c.clear(); } };
                frame_slots = SIZE_MAX;
                coroutine_body = false;
                clear(declared);
                clear(plain_refs);
                clear(escaping);
                clear(lent);
                clear(primitive_slots);
                clear(slot_types);
                clear(loop_references);
                clear(class_value_free_autos);
                clear(level_slots);
                clear(auto_types);
                clear(parameter_slots);
                clear(reference_parameter_slots);
                clear(reference_declarations);
                clear(property_references);
                clear(holding_references);
                parameters = nullptr;
                compound_element = SIZE_MAX;
                active = false;
            }
        };

        string_symbolizer* symbolizer_;
        const builtin_method_registries* builtins_ = nullptr;   // compile-time bi_* fill
        const engine* engine_ = nullptr;
        const engine* stamp_engine_ = nullptr;   // the engine whose types the chunk's scalar constants carry (a lambda's body compiler has no engine_)
        const class_definition* member_class_ = nullptr;
        chunk::static_body statics_;   // the next body's, a static method's (chunk::statics)
        const class_definition* written_in_ = nullptr;   // of a lambda, or a worker's copy of a function: the class whose code it is written in (chunk::access_sole)
        environment* runs_in_ = nullptr;   // code_scope
        bool namespace_top_level_ = false;
        const constructor_prologue* prologue_ = nullptr;
        std::vector<trusting_body> trusting_;
        using trusted_names = std::vector<std::pair<uint64_t, uint8_t>>;
        bool declared_holds(const identifier_expr* ident) const;
        void settle_declared(const statement_ptr& root, trusted_names* trusted);
        void settle_enum_kind(const expression* e, trusted_names* trusted);
        void settle_body_facts(const std::shared_ptr<block_stmt>& listed, trusted_names& trusted);
        void settle_declared_expr(const expression_ptr& root);
        void compile_constructor_prologue(const constructor_prologue& prologue);
        uint32_t this_field_slot_of(const identifier_expr* ident, bool note = true);   // note: list the name for the frame's layout verdict
        uint32_t this_member_field_slot(uint64_t id, bool note = true);
        uint64_t name_past_fields(const identifier_expr* ident) const;
        bool this_global_of(const identifier_expr* ident, bool note = true);
        bool this_static_of(const identifier_expr* ident);
        void note_this_field(size_t ip, const identifier_expr* ident);
        void note_this_slot(size_t ip, uint32_t slot);
        void note_bare_name(size_t ip, const identifier_expr* ident, uint32_t symbol);
        // Scope exits destroy the frame-slot locals that may own an instance (C++ lifetimes): one scope per block,
        // case body, for initializer and range-for iteration, its slots killed in reverse at its close and by the jumps that
        // leave it; a catch entry kills what its try block declared
        std::vector<std::vector<uint32_t>> kill_scopes_;
        std::vector<std::vector<uint32_t>> try_kills_;
        bool slot_kill_wanted(const type_info_ptr& t, size_t slot, uint64_t symbol) const;
        void note_kill_slot(uint32_t slot);
        bool writes_in_place(const member_expr& field) const;
        bool names_into_a_temporary(const expression* e) const;
        bool binds_into_temporary(const variable_decl& v) const;
        bool reference_holds_object(const variable_decl& v) const;
        bool stands_in_cell(const expression* chain) const;
        bool note_reference(const variable_decl& v);   // whether it holds a cell, kept in callable_.holding_references
        void note_kill_decl(const statement* decl);
        void close_kill_scope();
        void emit_kills_to(size_t depth, size_t from = SIZE_MAX);
        void push_region(region_kind kind);
        std::function<bool(chunk&, std::string_view, const std::vector<parameter>&)> translate_body_;
        bool register_source_ = false;   // the register translator's source: the reference form's plain ops, with what the compiler resolves ahead of them
        // The reference form as the parity oracle runs it: every frame builds its environment, every builtin is looked up at its call,
        // every element read is minted and no switch has a table
        bool oracle_form() const { return !register_source_; }
        uint32_t chunk_serial_ = 0;   // in the padding ahead of chunk_: the compiler's size, and so the backend's run state, stays put
        const expression* member_path(const expression* e, member_path_proto& out);
        bool pinned_scalar_slot(const chunk& c, uint32_t s) const;
        void list_counted_slots(chunk& result);
        script_value stamped_constant(const script_value& v) const;
        // vm_instruction::lean for the finished code: the last pass, after which no instruction changes (callable: the function body's
        // declarations, when the chunk is one)
        void finalize_chunk_rows(chunk& c);
        void note_component_base(uint32_t node, const member_expr* m);   // chunk::component_base_slots for a math component store
        bool private_local(const expression* e);       // a frame slot the body's own code cannot rebind through a reference: a value declaration, not escaping
        bool stays_in_place(const expression* e, const expression* later);   // a private local its op may read after `later`
        bool unlent_local(const expression* e);   // a private local no code outside the body may write
        uint32_t referenced_slot(const expression* e);   // of the variable a reference to the expression reaches
        void lend(const expression* source);
        bool rests_on(const expression* read) const;
        bool rests_on_name(const identifier_expr& name, uint64_t overloaded = UINT64_MAX) const;
        bool rests_on_function(const function_decl& taker, const expression& callee, bool overloaded = false) const;
        bool type_rests_on(const expression* argument) const;
        std::shared_ptr<const function_decl> settled_overload(const call_expr& call) const;
        std::shared_ptr<const function_decl> operator_taken(const binary_expr& b) const;
        bool overload_declared(const function_decl& overload) const;
        const class_definition* class_of(const expression* object, std::shared_ptr<class_definition>& held) const;   // that declares the members read from it
        bool answers_as(const class_definition& cls, const function_decl& method, bool overloaded = false) const;
        bool keeps(const std::vector<uint64_t>& names, uint64_t overloaded = UINT64_MAX) const;   // each has one declaration (overloaded: one text's), and the code rests on them from here on
        void keep(uint64_t name) const;
        std::optional<script_value> held_const(const expression& read) const;
        void note_held_read(size_t ip, const expression& read);
        std::shared_ptr<const function_decl> argument_taker(const expression& e) const;
        std::shared_ptr<const function_decl> find_argument_taker(const expression& e) const;
        // argument_taker's and operator_taken's answers, by the callee and by the left operand, while one is worked out or a call or an operator
        // compiles: a link of a chain a().b().c() or a + b + c asks the one before it for its class and again for whether that stands, and the
        // compile asks at every link. An answer holds the operands it was given for, since a node the compile makes may go and another take its
        // address, and is one chunk's, which rests on what it read
        struct taker_answer {
            expression_ptr base, right;
            const chunk* code = nullptr;
            std::shared_ptr<const function_decl> proven, taker;
        };
        struct takers_open {
            const vm_compiler& of;
            explicit takers_open(const vm_compiler& compiler) : of(compiler) { ++of.takers_asked_; }
            ~takers_open() { if (--of.takers_asked_ == 0) { of.takers_.clear(); } }
        };
        template <typename Find>
        std::shared_ptr<const function_decl> known_taker(const expression_ptr& base, const expression_ptr& right, std::shared_ptr<const function_decl> proven, Find&& find) const;
        mutable std::unordered_map<const expression*, taker_answer> takers_;
        mutable size_t takers_asked_ = 0;
        uint64_t arguments_a_host_writes(const expression& e) const;
        bool builtin_takes_values(const call_expr& call) const;
        bool takes_value(const expression& call, size_t argument) const;
        JAI_NOINLINE std::shared_ptr<block_stmt> lowered_late(std::string_view name, const std::vector<parameter>& parameters, const std::shared_ptr<block_stmt>& body, size_t& local_count, std::vector<uint64_t>& rests);
        detail::body_walker lent_locals_walker();
        bool slot_argument_in(const expression* e, uint32_t slot);   // a call in the subtree takes the slot as a direct argument or receiver (a reference parameter reaches it)
        bool read_ahead_of(const expression* operand, const expression* later);   // an identifier operand read in its op must be taken before `later` runs
        bool temp_value(const expression* e) const;   // a compiler temp's name (temp_name): an rvalue to a reference parameter
        bool primitive_local(const expression* e);     // a private local declared int, float or bool
        bool quiet_index(const expression* e);         // a literal, a private local or a builtin operation over primitives
        bool quiet_builtin_operation(const expression* e, int a_depth);   // a literal, a primitive local or a binary over such operands (builtin operands keep their builtin operators)
        void deref_ahead_of(const expression* pushed, const expression* later);
        bool leaves_reference(const expression* e);
        bool copy_ahead_of(const expression* pushed, const expression* later);
        bool compile_storage_reference(const expression_ptr& value);
        bool chain_starts_off_frame_values(const expression* chain);
        bool chain_variable(const expression* chain, uint32_t& slot);
        bool returned_element_keeps(const binary_expr& element);
        uint32_t compile_literal_operands(const std::vector<expression_ptr>& operands);
        void note_value_argument(const expression& call, const std::vector<expression_ptr>& args, size_t k);
        void read_for_value(const expression* argument);
        std::vector<uint8_t> argument_captures(const expression& call, const std::vector<expression_ptr>& args);
        size_t emit_arg_capture(const std::vector<uint8_t>& captures, size_t k, const expression_ptr& arg, uint32_t where, uint32_t form);
        bool reference_slot_operand(const expression* e);
        chunk* chunk_ = nullptr;
        std::shared_ptr<chunk> new_chunk() { auto result = std::make_shared<chunk>(); result->serial = ++chunk_serial_; return result; }
        std::vector<loop_context> loops_;
        callable_context callable_;
        size_t scope_depth_ = 0;
        // a coroutine body: its yields' numbers, and what the constructs open around the code being compiled keep on the
        // frame's stacks (chunk::yield_site)
        std::unordered_map<const yield_expr*, uint32_t> yield_numbers_;
        std::vector<chunk::resume_step> resume_steps_;
        void open_resume_step(chunk::resume_step::kind a_kind, size_t a_ip = 0, uint32_t a_subject_slot = k_invalid_u32) {
            if (!yield_numbers_.empty()) { resume_steps_.push_back({a_kind, static_cast<uint32_t>(a_ip), a_subject_slot}); }
        }
        void close_resume_step() {
            if (!yield_numbers_.empty()) { resume_steps_.pop_back(); }
        }
        const ast_node* current_stmt_ = nullptr;
        // Register-file temps: expression temporaries are frame slots above the parser's
        // local_count (LIFO within one expression tree); compile_callable raises the
        // chunk's local_count to the watermark so the window covers them. Only the main
        // function-body chunk allocates (default-arg/standalone chunks share or lack the
        // callee window — chunk_->is_function_body is the gate).
        size_t temp_next_ = 0;
        size_t temp_high_ = 0;
        bool temps_active_ = false;
        bool program_region_ = false;   // compiling a program statement whose block-scoped declarations hold slots (compile_program)
        // A compiler temp gives up what it holds once its consumer has read it, unless its value is proven to own no instance
        struct temp_release {
            size_t stmt_ip = 0;                       // the statement compiling begins here: its temps' landings are found from here
            std::vector<uint32_t> pending;            // temps whose consumer ran: killed ahead of the next instruction (a peephole may still fold the consumer)
            std::unordered_set<size_t> owning_nothing;    // landings that need no kill: the value owns no instance, or its consumer gives it up
            uint32_t kept = 0;                        // the temporaries the full expression compiling keeps to its end (keep_result)
            uint32_t kept_most = 0;                   // the most of them at once in the chunk
            bool framed = false;                      // the chunk runs in a frame of its own slots, else over the values its frame pushes
            void reset() noexcept {
                stmt_ip = 0;
                kept = kept_most = 0;
                framed = false;
                if (!pending.empty()) { pending.clear(); }
                if (!owning_nothing.empty()) { owning_nothing.clear(); }
            }
        };
        temp_release release_;
        void note_landing(const expression* e);
        const type_info* declared_type_of(const expression* e);   // a frame slot's or a bare field's declared type (null: unknown)
        bool value_owns_nothing(const expression* e);
        const type_info* slot_declared_type(const expression* e);   // a frame slot's declared type (a reference's referent)
        uint32_t temp_landed(size_t ip, bool& owns);
        std::vector<uint32_t> take_owning_temps(size_t from_ip, size_t floor, bool whole = false);
        bool operands_rest_on(const expression* made) const;
        void keep_result(const expression& made);
        void take_part(const expression_ptr& read);
        const type_info* made_type(const expression& made) const;
        bool names_place(const expression* container) const;
        void release_kept();
        void place_kept_slots(chunk& code);
        bool consumer_releases(uint32_t t);
        void free_temps(size_t mark);
        void drop_relanded_kill();
        void flush_kills();
        void release_temps(size_t from_ip, size_t floor);
        void kill_slots(const std::vector<uint32_t>& slots);
        void kill_on_both_edges(const std::vector<uint32_t>& owned, std::vector<size_t>& jumps, size_t first);
        void compile_condition_leaf(const expression_ptr& cond, std::vector<size_t>& jumps, bool true_sense);
        uint32_t temp_symbol_index_ = k_invalid_u32;   // shared "\x01tmp" symbols entry
        uint32_t temp_symbol_index();
        // Tail-position hint for `return f(args)` with clean region exits: consumed by
        // compile_call so nested arg calls never inherit it; stamped as c=1 on
        // op_call_from_scratch (a pure hint — every correctness gate lives at runtime)
        bool pending_tail_call_ = false;
        const block_stmt* callable_body_ = nullptr;
        // the normal form's state for what an entry compiles (normal_form.hpp), on that entry's stack: the body as written, which
        // identity asks (a recursion, a frame program's self) and the chunk's owner is; the statements the form dropped, each with the
        // statements whose start is its stop. Held by pointer: the compiler sits in the backend ahead of its run state
        struct normal_state {
            std::shared_ptr<const block_stmt> written;
            std::vector<normal_form::dropped_stop> stops;
        };
        struct normal_scope {
            normal_state*& slot;
            normal_state* prev;
            normal_scope(normal_state*& a_slot, normal_state* a_state) : slot(a_slot), prev(std::exchange(a_slot, a_state)) {}
            ~normal_scope() { slot = prev; }
        };
        normal_state* normal_ = nullptr;
        bool normalizing() const;
        normal_form::rules normal_rules();
        template <class Root> Root normal_root(const Root& root);
        template <class Root> Root walked(const Root& root);   // the walk, timed as the normalize phase; a Debug build checks its fixed point
        void open_dropped_stops(const ast_node* node, size_t start);
        void close_dropped_stops(const ast_node* node);
        uint32_t entry_proto_ = k_invalid_u32;   // the structured range-for whose body compiles: its iter proto
        void mark_loop(const ast_node* stmt) { loops_.back().stmt = stmt; }
        std::shared_ptr<chunk> compile_callable_body(std::string_view name, const std::vector<parameter>& parameters, const std::shared_ptr<block_stmt>& body, size_t local_count);
        std::shared_ptr<chunk> compile_program_code(const std::vector<declaration_ptr>& declarations, bool program_frame);
        std::shared_ptr<chunk> compile_callable_code(std::string_view name, const std::vector<parameter>& parameters, const std::shared_ptr<block_stmt>& body, size_t local_count);
        std::shared_ptr<chunk> compile_standalone_expression_code(const expression_ptr& expr);
        std::shared_ptr<chunk> compile_standalone_declaration_code(const declaration_ptr& decl);
        std::shared_ptr<chunk> compile_level_initializers_code(std::string_view name, const std::vector<std::pair<uint64_t, expression_ptr>>& initializers);
        template<class Compile>
        std::shared_ptr<chunk> within_native_stack(std::string_view name, size_t local_count, bool function_body, Compile&& compile);
        detail::native_stack_mark stack_;
        int compile_entries_ = 0;   // compile entries open: the outermost arms the mark and answers a nesting failure
        void forget_compile_nodes();
        bool compile_nodes_forgotten() const;
        uint64_t temp_name_id_ = 0;
        bool push_handle_result(const call_expr* call);
        std::unordered_map<const call_expr*, uint32_t> handle_results_;   // a call that stands for the value a temp holds (its slot), which moves out where the call's value would be pushed
        static bool map_key_plain_type(const type_info* t);
        std::unordered_map<size_t, std::vector<size_t>> capture_sites_;   // capture instruction patches owned by an emitted callee probe
        void forget_call_nodes();   // the tables above name a chunk's nodes by address: none outlives its chunk
        void check_probed_calls_taken(const chunk& c) const;   // Debug: a closing chunk holds no probe its call did not take
        bool names_slot(const expression* e, uint32_t slot);
        type_info_ptr any_reference_type();
        const type_info* slot_static_type(uint32_t slot) const;
        std::shared_ptr<identifier_expr> temp_name(const source_location& loc, uint32_t slot);
        std::shared_ptr<identifier_expr> fresh_temp(const source_location& loc);
        void compile_ternary_condition(const expression_ptr& cond, std::vector<size_t>& false_jumps);

        size_t emit(opcode op, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0);
        void emit_compound_store(uint32_t symbol_index, uint32_t slot, uint32_t kind_flags, const identifier_expr* target);
        void patch_jump(size_t at, size_t target);
        uint32_t add_constant(const script_value& v);
        uint32_t add_symbol(uint64_t id);
        uint32_t add_message(std::string_view msg);
        uint32_t add_node(std::shared_ptr<ast_node> node);
        void emit_const_guard(const std::shared_ptr<ast_node>& node);
        void emit_guard(const std::shared_ptr<ast_node>& node, uint32_t on_values, uint32_t key = 0);
        uint32_t read_only_receiver(const ast_node& node, const const_site& site);
        // the computed keys of the paths a const guard waits for (detail::const_site_keys), until compile_expression reaches each
        struct awaited_key { const expression* key = nullptr; std::shared_ptr<ast_node> node; bool last = false; };
        std::vector<awaited_key> awaited_keys_;
        void guard_awaited_key(const expression_ptr& key);
        [[noreturn]] void unreachable_construct(const char* construct);

        void compile_declaration(const declaration_ptr& decl, bool top_level);
        void compile_statement(const statement_ptr& stmt);
        void compile_declaration_code(const declaration_ptr& decl, bool top_level);
        void compile_statement_code(const statement_ptr& stmt);
        void note_debug_span(const ast_node* node, size_t start);
        void note_debug_local(size_t slot, std::string_view name);
        void note_debug_locals(const statement* decl);
        void close_debug_locals(size_t mark);
        void drop_debug_span(const ast_node* node);
        void compile_block(block_stmt* block);
        void compile_expression(const expression_ptr& expr, bool as_statement = false);
        void compile_expression_value(const expression_ptr& expr, bool as_statement);   // the expression without its const use's guard
        void compile_expression_value_form(const expression_ptr& expr, bool as_statement);
        void note_static_kind(size_t first_ip, const expression* expr, bool drops = false);   // drops: nothing reads what expr leaves
        uint8_t const_use_here(const ast_node* node) const;   // the node's honored stamp, its stamp noted on the chunk (chunk::holds_const_uses)
        bool uses_honored() const;   // this compile guards a const use stamp: some class can write, or the body compiles again in place
        // each construct of compile_expression and compile_statement_code compiles in its own frame: a level of nesting holds only the
        // frames of the constructs it nests through
        void compile_ternary(const ternary_expr* t);
        void compile_array_literal(const expression_ptr& expr);
        void compile_map_literal(const expression_ptr& expr);
        void compile_include_expression(const expression_ptr& expr);
        void compile_import_expression(const expression_ptr& expr);
        void compile_throw(const expression_ptr& expr);
        void compile_yield(const yield_expr* ye);
        void compile_return(const statement_ptr& stmt);
        void compile_destructuring(const destructuring_decl* dd);
        void compile_include_declaration(const declaration_ptr& decl);
        void compile_import_declaration(const declaration_ptr& decl);
        closure_proto closure_proto_of(const std::shared_ptr<lambda_expr>& expr);
        std::shared_ptr<chunk> open_callable(std::string_view name, const std::vector<parameter>& parameters, const std::shared_ptr<block_stmt>& body, size_t local_count);
        void close_callable(chunk& result, const block_stmt& body);
        std::shared_ptr<chunk> nesting_exhausted_chunk(std::string_view name, size_t local_count, bool function_body, const source_location& at);
        // A call site whose arguments are still compiling lives here, not in a frame of the walk (a call_site is several hundred bytes)
        std::vector<call_site> pending_sites_;
        struct site_lease {
            std::vector<call_site>& sites;
            size_t at;
            explicit site_lease(std::vector<call_site>& a_sites) : sites(a_sites), at(a_sites.size()) { sites.emplace_back(); }
            ~site_lease() { sites.resize(at); }
            site_lease(const site_lease&) = delete;
            site_lease& operator=(const site_lease&) = delete;
            call_site& operator*() const { return sites[at]; }
            call_site* operator->() const { return &sites[at]; }
        };
        // Statement-position stores/incdecs whose result is discarded compile to a
        // no-result form (no push, no op_pop). Returns false if the shape doesn't apply.
        bool compile_no_result_expression(const expression_ptr& expr);
        void compile_dropped(const expression_ptr& e);   // its value read by nothing
        void type_array_literal(type_info* declared);
        bool try_emit_text_append(identifier_expr* ident, assignment_expr* assign);
        // a template splice's spec as the lexer writes it, `::format#splice(v, "spec")` (null for anything else); its chunk::splice_formats
        // row + 1, the operand a formatted piece carries
        static const call_expr* splice_format_call(const expression* e);
        uint32_t add_splice_format(const call_expr* c);
        bool quiet_text_piece(const expression* e, const call_expr* formatted);
        bool try_emit_text_builder_store(identifier_expr* ident, assignment_expr* assign);
        bool try_emit_text_builder_member(const std::shared_ptr<member_expr>& member, assignment_expr* assign);
        bool try_emit_text_builder_index(binary_expr* sub, assignment_expr* assign, uint32_t string_site);
        const expression* text_builder_chain(assignment_expr* assign, std::vector<const binary_expr*>& chain);
        void emit_text_builder_chain(const std::vector<const binary_expr*>& chain);
        bool same_receiver(const expression* a, const expression* b);
        // The chunk::string_target_sites entry of a subscript store target (k_invalid_u32 when
        // its base can only be a temporary or arrives as its own reference)
        uint32_t string_target_site_for(const expression_ptr& target);
        uint32_t namespace_cell_row(const expression_ptr& callee);
        bool namespace_callee(const call_expr* call) const;
        uint32_t qualified_name(const member_expr* member);
        const class_definition* bare_static_class(const identifier_expr* ident) const;
        bool calls_own_method(const call_expr& call) const;
        // Branch-position condition: &&/|| thread straight to conditional jumps (no bool
        // materialization). Falsy control lands
        // on the collected jumps — the caller patches them to the else/exit target.
        void compile_branch_condition(const expression_ptr& cond, std::vector<size_t>& false_jumps);
        void compile_branch_condition_true(const expression_ptr& cond, std::vector<size_t>& true_jumps);

        void compile_identifier_load(const expression_ptr& expr);
        void compile_binary(const std::shared_ptr<binary_expr>& expr);
        bool compile_binary_shaped(const std::shared_ptr<binary_expr>& expr, const binary_expr* a_not_append_chain);   // false: the stack form, nothing emitted
        bool class_operator_proven(const binary_expr* expr) const;   // op_class_operator compiles it (binary_expr::proven_operator)
        bool call_operator_proven(const call_expr& call);            // and f(args) on a class value (call_expr::proven_operator)
        void compile_class_operator(const std::shared_ptr<binary_expr>& expr);
        std::shared_ptr<call_expr> operator_call(const binary_expr& b) const;
        const binary_expr* settled_compound_ = nullptr;   // the operation of a compound whose settled operator is asked for already, over what stands for its operands
        bool operand_taken(const binary_expr& b);
        bool runs_nothing(const expression* e);
        bool leaves_receiver(const expression* argument);
        bool leaves_receiver(const call_expr& call, const expression* argument);
        bool may_name_a_property(const expression* bound);
        bool names_program_value(const identifier_expr& name) const;
        bool reads_a_getter(const expression* e, bool parameters = true);
        bool calls_alone_run(const expression* e, bool container = false);
        bool reads_again(const expression* container, const expression* index);
        bool arguments_leave_receiver(const call_expr& call);
        static bool gives_value(const call_expr* c);
        // a subscript's: its flags' index_flag_index_first over a container read behind its index, and how many instructions stand between the
        // container's last and the subscript where none runs code (a register body's source; else 0)
        struct operand_order { uint32_t flags = 0, behind_container = 0; };
        operand_order compile_operands(const binary_expr& b);
        bool read_behind(const expression* container);
        bool compile_class_compound(const std::shared_ptr<assignment_expr>& a);
        // the assignment being compiled and the temporary its target's chain starts at, until compile_expression reaches that (detail::held_chain_root)
        struct stored_chain { const expression* root = nullptr; const std::shared_ptr<assignment_expr>* store = nullptr; };
        struct stored_scope;
        stored_chain stored_;
        void guard_stored_root();
        void compile_unary(const std::shared_ptr<unary_expr>& expr);
        call_site& emit_operator_call(const expression& e, const expression_ptr& object, const function_decl& fn, token_type operation);
        void compile_assignment(const std::shared_ptr<assignment_expr>& expr, bool as_statement);
        void record_argument_source(call_site& site, const expression_ptr& arg, size_t argc);
        void compile_call(const std::shared_ptr<call_expr>& expr);
        void compile_member(const std::shared_ptr<member_expr>& expr);
        bool getter_proven(const member_expr& m) const;   // op_class_operator reads the property (member_expr::proven_getter)
        void compile_new(const std::shared_ptr<new_expr>& expr);
        void compile_cast(const std::shared_ptr<cast_expr>& expr);
        void compile_lambda(const std::shared_ptr<lambda_expr>& expr);
        std::unique_ptr<vm_compiler> lambda_compiler() const;
        static bool compound_rhs_inert(const expression* e);
        uint32_t declared_ref_at_bind(const variable_decl* decl) const;
        const expression* path_of_members(const expression* e) const;
        void note_slot_declared_ref(size_t slot, const type_info* referent);
        void note_level_slot(size_t slot, const type_info* type);
        void compile_variable_decl(const std::shared_ptr<variable_decl>& decl);
        void compile_variable_decl_value(const std::shared_ptr<variable_decl>& decl);
        void compile_decl_value(const std::shared_ptr<variable_decl>& decl, const expression_ptr& init);
        void compile_function_decl(const std::shared_ptr<function_decl>& decl);
        void compile_if(if_stmt* stmt);
        void compile_while(while_stmt* stmt);
        void compile_for(for_stmt* stmt);
        void compile_update(const expression_ptr& update);
        void compile_range_for(const statement_ptr& node);
        bool compile_entry_half(const expression_ptr& init);
        void compile_try(try_stmt* stmt, const statement_ptr& node);
        void compile_switch(switch_stmt* stmt);
        bool compile_switch_branches(switch_stmt* stmt);
        bool switch_subject_owns(const switch_stmt& stmt);
        uint32_t switch_subject_slot(const switch_stmt& stmt);
        void compile_case_body(const std::vector<statement_ptr>& body);
        void compile_break();
        void compile_continue();
        void note_back_edge(size_t ip, const ast_node* loop);   // a while's back edge stands at the while (update_spans)
        // Emits op_try_pop/op_catch_end/switch stack pops for every region between the current point and target_region (SIZE_MAX = all
        // regions, for return), then kills the scopes down to kill_depth; a handler's own locals die ahead of the thrown object it holds
        size_t emit_region_exits(size_t target_region, size_t kill_depth = SIZE_MAX);   // returns the scope depth the exits left

        uint32_t identifier_slot_operand(identifier_expr* ident) const;
        bool symbol_is_env_only(uint64_t symbol_id) const;
        bool call_args_need_probe(const call_expr& call) const;
        bool proven_builtin_receiver(const call_expr& call) const;
        // when a method call's receiver is read, whose arguments may assign what it names
        enum class receiver_read : uint8_t {
            ahead,       // before them: a handle, `this`, a value nothing names, an object an assignment writes in place
            kept,        // a variable's, a member's or plain fields' of one or of `this`: whole before them, and what that names once they ran (receiver_keep)
            path,        // members read from any other value, or two and more with an accessor among them: by detail::receiver_path from what they are read from
            after,       // known to have the method: after them alone
            over_handle  // so too, over the last handle of its members, which is read ahead of them and held
        };
        struct receiver_form {
            receiver_read read = receiver_read::ahead;
            size_t over_handle = 0;                  // the members read over that handle
            bool reference = false;                  // read through a T&, which raises ahead of the arguments where it names nothing
            std::shared_ptr<class_definition> cls;   // after, over_handle: the class whose method takes the arguments (null: a built-in one)
        };
        // what the declarations say of a receiver that is a variable, a static or members read from one, whatever the program does while the
        // code compiled here lives
        struct receiver_route {
            const type_info* type = nullptr;   // null: not known
            bool reference = false;
            bool plain = false;                // each member a plain field, whose read runs no code
            bool rests = false;                // on a declaration a reload may change
            size_t over_handle = 0;
        };
        receiver_form receiver_form_of(const call_expr& call);
        receiver_route receiver_route_of(const expression* receiver) const;
        const type_info* static_receiver_type(const expression* e) const;
        void compile_taken_receiver(const call_expr& call);
        bool written_place(const expression* member, const type_info* held, bool handle_written) const;
        void emit_receiver_step(uint32_t step, uint32_t above, uint32_t place = 0);
        void emit_receiver_keep(uint32_t place, uint32_t any, const std::vector<expression_ptr>& arguments);
        void emit_receiver_liveness(const call_expr& call, const receiver_form& form);
        void emit_receiver_ahead(const call_expr& call, const receiver_form& form);
        void emit_receiver_after(const call_expr& call, const receiver_form& form);
        bool answers_builtin(const type_info* declared, const call_expr& call) const;
        template <class Test>
        bool whole_line(const class_definition& cls, Test&& test) const;
        bool answers_method(const class_definition& cls, const call_expr& call) const;
        bool plain_field(const class_definition& cls, uint64_t id, const type_info*& declared) const;
        void note_this_field_arguments(const call_expr& call, bool tail_site = false);
        uint32_t arguments_stay(const call_expr& call);
        fused_operand make_fused_operand(const expression* e);
        // Node-owning spelling: an env-resolved plain identifier also pins its node
        // (fused_operand::ident_node) so field proofs stay live across re-stamps
        fused_operand make_fused_operand(const expression_ptr& e);
        // chunk::ident_nodes[ip] = the identifier's node when it resolves through the env
        // (fields are never slotted); slotted identifiers leave no entry
        void note_ident_node(size_t ip, const expression_ptr& ident);

    public:
        // one store of a constructor into a field's slot: the parameter's argument, or (param k_invalid_u32) the literal, under the
        // field's declared type
        struct ctor_field_store {
            uint32_t slot = 0;
            uint32_t param = 0;
            script_value literal{std::monostate{}, nullptr};
            type_info_ptr declared;
            const class_definition* value_class = nullptr;   // a class value's field: its class, whose copy no code sees
            uint32_t step = 0;                               // the field's place among its class's defaults (vm_backend::frameless_constructor)
            bool listed = false;                             // by the initializer list, so the field's own default does not run
            bool moves = false;                              // an argument nothing else holds becomes the field's value: no other store reads it, and it holds no object of its own
        };
        static bool ctor_field_stores(const function_decl& a_ctor, const script_class_definition& a_class, std::vector<ctor_field_store>& a_out);
    private:
        void mark_value_local_kills(chunk& result);
    };

    // The storage a scalar field of this type holds its value in; TYPEID_NULL for any other type
    inline size_t scalar_storage_of(script_value_type type) noexcept {
        switch (type) {
            case script_value_type::jai_int_type: return script_value::TYPEID_INT;
            case script_value_type::jai_float_type: return script_value::TYPEID_FLOAT;
            case script_value_type::jai_bool_type: return script_value::TYPEID_BOOL;
            case script_value_type::jai_char_type: return script_value::TYPEID_CHAR;
            default: return script_value::TYPEID_NULL;
        }
    }

} // namespace jai::vm

#endif // __JAISCRIPT_VM_VM_COMPILER_HPP__
