#pragma once

#ifndef __JAISCRIPT_VM_NORMAL_FORM_HPP__
#define __JAISCRIPT_VM_NORMAL_FORM_HPP__

// The VM's normal form: the one tree of a meaning the compiler and the inliner compile, made ahead of any
// emission and decided on nodes and the checker's facts, never on how the program spelled them. The interpreter walks the program as
// written, so it is the form's oracle. Only the VM's own .cpp files include this.

#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/native_stack.hpp>

namespace jai {
    struct builtin_method_registries;
    class engine;
    class string_symbolizer;
}

namespace jai::vm::normal_form {

    // a statement the form dropped whose line still stops: where the statements that took its place begin (first), enclosing them
    // to the last; start is the compiler's, where it emitted first
    struct dropped_stop {
        const ast_node* first = nullptr;
        const ast_node* last = nullptr;
        std::shared_ptr<ast_node> dropped;
        size_t start = 0;
    };

    struct rules {
        engine* eng = nullptr;
        engine* operators = nullptr;   // that keeps the class operators' names, a worker's too
        bool folds = true;                   // the reference mode takes the places of operands alone
        const builtin_method_registries* builtins = nullptr;
        string_symbolizer* symbolizer = nullptr;
        const detail::native_stack_mark* stack = nullptr;
        mutable bool cut_short = false;   // a nest past the stack kept its spelling: another walk may get further
        std::vector<dropped_stop>* stops = nullptr;
        std::vector<std::shared_ptr<const ast_node>>* kept = nullptr;   // an inlined body's: the clones a rule left out, alive for what names them
        std::vector<std::shared_ptr<ast_node>>* seen = nullptr;   // nodes_of's: the walk lists each node it reaches and rewrites none
        mutable std::vector<const expression*> awaited;   // the keys a const guard waits for (detail::const_site_keys) keep their spelling: it stands behind them as written
    };

    // One node whose parts are already in normal form, in normal form: an operator, a negation or a pure builtin over literals is
    // its literal (an operation the run would raise at keeps its node), a ternary over a literal condition its chosen arm, an operand a class's
    // operator may write through its T& the place it names (detail::operand_place, as the interpreter evaluates it); else null,
    // the node as it is (an unchanged node costs no count)
    expression_ptr rewritten(const expression_ptr& e, const rules& r);
    // An if over a literal condition is its live arm (its line a stop where the arm begins); a dead statement with nothing live is a
    // stop alone (an if with no condition and no arm); a while over a literal true is a for with no parts; a block whose only
    // statement is a block is that block, and a block in a block that declares nothing of its own is its statements; else null.
    // Every rewrite leaves fewer nodes
    statement_ptr rewritten(const statement_ptr& s, const rules& r);

    // The kinds a rule can rewrite; rewritten returns null for any other
    inline bool may_rewrite(node_type k) noexcept {
        switch (k) {
        case node_type::unary_expr: case node_type::binary_expr: case node_type::call_expr: case node_type::ternary_expr: case node_type::assignment_expr:
        case node_type::if_stmt: case node_type::while_stmt: case node_type::block_stmt:
            return true;
        default:
            return false;
        }
    }

    // Whether running the node can define a name into the scope it runs in, so the block holding it keeps a scope of its own
    bool declares_in_current_scope(const ast_node* node, bool slot_decls_env_free);
    // the same for the scope a for loop's initializer, condition, step and unbraced body share
    bool loop_declares(const for_stmt& s, bool slot_decls_env_free);

    // Every node of a body, a declaration or an expression in normal form. A node on no rewritten path is the program's own; one on
    // a path is a copy that keeps every stamp of its original. A lambda's body, a nested function and a parallel_for's body keep
    // their nodes: each compiles as its own chunk, normalized there
    std::shared_ptr<block_stmt> walk(const std::shared_ptr<block_stmt>& body, const rules& r);
    declaration_ptr walk(const declaration_ptr& d, const rules& r);
    expression_ptr walk(const expression_ptr& e, const rules& r);

    // Every node of a tree the walk reaches, in its order (a declaration reached as a statement is listed twice)
    std::vector<std::shared_ptr<ast_node>> nodes_of(const expression_ptr& e);
    std::vector<std::shared_ptr<ast_node>> nodes_of(const statement_ptr& s);

} // namespace jai::vm::normal_form

#endif // __JAISCRIPT_VM_NORMAL_FORM_HPP__
