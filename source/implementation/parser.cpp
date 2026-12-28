#include "../../include/jaiscript/detail/parser.hpp"
#include "../../include/jaiscript/core/engine.hpp"
#include "../../include/jaiscript/detail/load_collector.hpp"
#include "../../include/jaiscript/core/script_namespace.hpp"
#include "../../include/jaiscript/detail/integer_ops.hpp"  // checked constant folding
#include "../../include/jaiscript/detail/scalar_ops.hpp"  // an enumerator initializer's arithmetic
#include "../../include/jaiscript/detail/transient_read.hpp"
#include "../../include/jaiscript/detail/lexer.hpp"  // a spliced include is lexed here
#include "../../include/jaiscript/detail/map_entry_binding.hpp"
#include "../../include/jaiscript/detail/operator_ids.hpp"
#include "../../include/jaiscript/detail/expr_children.hpp"
#include "../../include/jaiscript/detail/program_slots.hpp"
#include "../../include/jaiscript/detail/template_library.hpp"
#include "../../include/jaiscript/detail/less_than.hpp"
#include "../../include/jaiscript/detail/type_checker.hpp"
#include "../../include/jaiscript/detail/method_value.hpp"
#include "../../include/jaiscript/detail/namespace_scope.hpp"   // static_path_of
#include <algorithm>
#include <iterator>
#include <map>
#include <sstream>
#include <optional>

namespace jai {

namespace {
    constexpr uint32_t k_paren_unknown = 0xFFFFFFFFu;
    constexpr uint32_t k_paren_unclosed = 0xFFFFFFFEu;
}


namespace {

    // Escape-mark pass (cell reference model). A variable "ref-escapes" when it may be bound by reference at runtime: it appears
    // as a bare-identifier call argument (callee ref-ness is unknowable statically), as
    // the identifier source of a reference declaration (auto& x = y), or as an explicit
    // by-reference lambda capture. Marked declarations box their storage into a cell
    // (reference_holder cell mode), so reference binding is a handle share and an escaped
    // reference keeps its target alive. Conservative by design: function-level granularity
    // (all same-named decls in a function mark together) and unresolved symbols bubble
    // outward through enclosing functions to the program scope; symbols unresolved even
    // there (cross-execute globals, C++ defines) are handled at bind time instead. Class
    // FIELDS are never registered: field refs use the instance-pinned identity mode.
    struct ref_escape_marker {
        struct scope {
            std::unordered_multimap<uint64_t, variable_decl*> vars;
            std::unordered_multimap<uint64_t, parameter*> params;
            std::unordered_multimap<uint64_t, range_for_stmt*> range_vars;
            std::unordered_multimap<uint64_t, std::pair<destructuring_decl*, size_t>> destructures;
            block_stmt* body = nullptr;   // the function body this scope's frame runs
        };
        std::vector<scope> scopes;
        // the for loops being walked and the names declared inside them that hide a loop's variable (loop null), innermost last
        struct loop_variable { for_stmt* loop; uint64_t symbol; };
        std::vector<loop_variable> loop_variables;
        std::vector<uint64_t> catch_variables;   // the handlers being walked: their variables, and a typed chain's names for one
        std::vector<std::vector<uint64_t>*> includes;   // the includes that stand in the scope being walked itself: the names around them it declares
        detail::native_stack_mark stack;
        // class bodies being walked: inside one, an unqualified name resolves to a member (a script field or a
        // native property) before a same-named program global, and fields are never registered here
        size_t class_depth = 0;
        string_symbolizer* symbolizer = nullptr;
        bool names_execute_elapsed = false;   // the engine stamps host entries once a loaded program can read them
        bool declares_static_locals = false;
        struct enclosing_lambda { lambda_expr* lambda; size_t created_in; };   // created_in: the scopes around its creation
        std::vector<enclosing_lambda> lambdas;   // the lambdas around the node being walked, outermost first

        // What the named functions of a program's blocks name past the blocks. A variable the block declares below the function is not what
        // the function means: the name is the program's (::name), as in a function's body, whose later locals its functions never see
        struct past_block_name { size_t position; identifier_expr* use; lambda_expr* taker; };
        std::unordered_map<uint64_t, std::vector<past_block_name>> past_blocks;
        size_t past_block_names = 0;
        size_t block_start = 0;   // the position the block being walked starts at
        void name_past_block(uint64_t symbol, identifier_expr* use, lambda_expr* taker) { past_blocks[symbol].push_back({past_block_names++, use, taker}); }
        void declare_below(uint64_t symbol) {
            const auto named = scopes.size() == 1 ? past_blocks.find(symbol) : past_blocks.end();
            if (named == past_blocks.end()) { return; }
            for (auto& names = named->second; !names.empty() && names.back().position >= block_start; names.pop_back()) {
                if (names.back().use) { name_the_programs(*names.back().use); } else { take_the_programs(*names.back().taker, symbol); }
            }
        }
        static void name_the_programs(identifier_expr& use) {
            use.binding.global_qualified = true;
            use.binding.var_declaration = false;
            use.binding.declared_ref = nullptr;
            use.binding.declared_ref_kind = 0;
        }
        // [n] is [n = ::n]; [&n] of a program's variable takes nothing, for the body reads it by name
        static void take_the_programs(lambda_expr& taker, uint64_t symbol) {
            const auto cap = std::find_if(taker.captures.begin(), taker.captures.end(), [symbol](const auto& c) { return c.symbol_id == symbol; });
            if (cap->by_reference) { taker.captures.erase(cap); return; }
            auto name = std::make_shared<identifier_expr>(taker.location, cap->name, symbol);
            name->binding.global_qualified = true;
            cap->initializer = std::move(name);
        }

        // How many of the scopes, the program's first, may declare what a name names: a function's own variable has a slot in its body,
        // so a same-named local of a closed block there is another one, and a lambda takes a name from the frame it is created in
        size_t scopes_naming(const identifier_expr& id) const {
            const uint64_t name = id.symbol_id;
            if (scopes.size() == 1 || id.binding.slot_index != SIZE_MAX || scopes.back().params.count(name)) { return scopes.size(); }
            for (auto l = lambdas.rbegin(); l != lambdas.rend(); ++l) {
                for (const auto& taken : l->lambda->outer_slots) { if (taken.first == name) { return l->created_in; } }
                for (const auto& cap : l->lambda->captures) { if (cap.symbol_id == name && cap.outer_slot != SIZE_MAX) { return l->created_in; } }
            }
            return id.binding.enclosing ? scopes.size() : scopes.size() - 1;   // enclosing in no lambda's list: named behind an include
        }
        auto innermost(size_t of) const { return scopes.rbegin() + (of < scopes.size() ? scopes.size() - of : 0); }

        void escape(const identifier_expr& id) { escape(id.symbol_id, false, scopes_naming(id)); }
        void escape(uint64_t symbol, bool lambda_capture, size_t of = SIZE_MAX) {
            if (symbol == UINT64_MAX) {
                return;
            }
            if (lambda_capture) {
                for (auto it = loop_variables.rbegin(); it != loop_variables.rend(); ++it) {
                    if (it->symbol != symbol) { continue; }
                    if (it->loop) { it->loop->fresh_binding = true; }
                    break;
                }
            }
            for (auto it = innermost(of); it != scopes.rend(); ++it) {
                bool found = false;
                // a lambda never captures a program variable: it reads the variable when it runs, so its storage stays as declared
                const bool keeps_program_variables = lambda_capture && std::next(it) == scopes.rend();
                auto vr = it->vars.equal_range(symbol);
                for (auto v = vr.first; v != vr.second; ++v) {
                    found = true;
                    if (!keeps_program_variables || !program_variables.count(v->second)) { v->second->ref_escaping = true; }
                }
                auto pr = it->params.equal_range(symbol);
                for (auto p = pr.first; p != pr.second; ++p) { p->second->ref_escaping = true; found = true; }
                auto rr = it->range_vars.equal_range(symbol);
                for (auto r = rr.first; r != rr.second; ++r) { r->second->var_ref_escaping = true; found = true; }
                auto dr = it->destructures.equal_range(symbol);
                for (auto d = dr.first; d != dr.second; ++d) {
                    destructuring_decl* decl = d->second.first;
                    found = true;
                    if (keeps_program_variables && program_variables.count(decl)) { continue; }
                    if (decl->ref_escaping.size() < decl->names.size()) {
                        decl->ref_escaping.resize(decl->names.size(), false);
                    }
                    decl->ref_escaping[d->second.second] = true;
                }
                if (found) {
                    if (lambda_capture && it->body) { it->body->shares_cells = true; }
                    return;
                }
            }
        }

        // Ref-return producers only: walk_args never calls this for call arguments, since both backends' ref-param binds
        // box the caller's storage in place on demand (share_env_ref / share_boxed_env_storage).
        void escape_arg(const expression* arg) {
            if (arg && arg->get_type() == node_type::identifier_expr) {
                escape(*static_cast<const identifier_expr*>(arg));
            }
        }
        // A returned chain (local[0], local.h.x, either arm of a conditional) keeps alive the local it starts from: the local
        // boxes, and the reference the chain mints holds its cell
        void escape_returned_chain(const expression* e) {
            while (e) {
                switch (e->get_type()) {
                    case node_type::member_expr: e = static_cast<const member_expr*>(e)->object.get(); break;
                    case node_type::binary_expr: {
                        const auto* b = static_cast<const binary_expr*>(e);
                        if (b->op.type != token_type::left_bracket) { return; }
                        e = b->left.get();
                        break;
                    }
                    case node_type::cast_expr: e = static_cast<const cast_expr*>(e)->operand.get(); break;
                    case node_type::ternary_expr: {
                        const auto* t = static_cast<const ternary_expr*>(e);
                        escape_returned_chain(t->then_expression.get());
                        e = t->else_expression.get();
                        break;
                    }
                    case node_type::identifier_expr: escape_arg(e); return;
                    default: return;
                }
            }
        }

        // A [&] lambda takes by reference what its body reads from outside it, so each such declaration must cell-box (C++ lambda
        // semantics are the contract): the locals of the frame it is created in (lambda_expr::outer_slots), and in these bodies a name
        // no function around it holds, which is a program-scope block's variable
        size_t by_reference_lambdas = 0;

        // The innermost scope that declares `symbol`: whether a declaration there is a reference (ref param / auto& decl /
        // auto& loop var; destructured names are always value decls) and whether that scope is the program's
        struct declaration_hit {
            bool found = false;
            bool is_ref = false;
            bool program_scope = false;
        };
        declaration_hit innermost_declaration(uint64_t symbol, size_t of) const {
            declaration_hit result;
            if (symbol == UINT64_MAX) {
                return result;
            }
            for (auto it = innermost(of); it != scopes.rend(); ++it) {
                auto vr = it->vars.equal_range(symbol);
                for (auto v = vr.first; v != vr.second; ++v) {
                    result.found = true;
                    if (v->second->type && v->second->type->base_type == script_value_type::jai_reference_type) {
                        result.is_ref = true;
                    }
                }
                auto pr = it->params.equal_range(symbol);
                for (auto q = pr.first; q != pr.second; ++q) {
                    result.found = true;
                    if (q->second->is_reference) {
                        result.is_ref = true;
                    }
                }
                auto rr = it->range_vars.equal_range(symbol);
                for (auto r = rr.first; r != rr.second; ++r) {
                    result.found = true;
                    if (r->second->is_reference) {
                        result.is_ref = true;
                    }
                }
                if (it->destructures.count(symbol)) {
                    result.found = true;
                }
                if (result.found) {
                    result.program_scope = std::next(it) == scopes.rend();
                    return result;
                }
            }
            return result;
        }

        // True when the innermost scope that declares `symbol` declares it as a reference (unresolved symbols answer
        // false: value-decl semantics is the safe default for stores)
        bool names_reference_decl(uint64_t symbol, size_t of) const {
            return innermost_declaration(symbol, of).is_ref;
        }

        // True when the innermost scope that declares `symbol` declares it a by-value var (a var local, a var or untyped
        // parameter, a var loop variable): a store to it rebinds whatever handle it holds (detail::slot_value_assign)
        bool names_var_decl(uint64_t symbol, size_t of) const {
            if (symbol == UINT64_MAX) {
                return false;
            }
            for (auto it = innermost(of); it != scopes.rend(); ++it) {
                auto vr = it->vars.equal_range(symbol);
                auto pr = it->params.equal_range(symbol);
                auto rr = it->range_vars.equal_range(symbol);
                if (vr.first == vr.second && pr.first == pr.second && rr.first == rr.second) {
                    if (it->destructures.count(symbol)) { return false; }
                    continue;
                }
                bool result = true;
                for (auto v = vr.first; v != vr.second; ++v) {
                    if (!v->second->type || v->second->type->base_type != script_value_type::jai_any_type) { result = false; }
                }
                for (auto q = pr.first; q != pr.second; ++q) {
                    if (q->second->is_reference || !q->second->declared_var()) { result = false; }
                }
                for (auto r = rr.first; r != rr.second; ++r) {
                    if (r->second->is_reference || !r->second->element_type || r->second->element_type->base_type != script_value_type::jai_any_type) { result = false; }
                }
                return result;
            }
            return false;
        }

        // The T of the `T& name` declaration or `T& p` parameter a name resolves to, slot-resident with a concrete T (the store
        // decides by T)
        type_info* names_declared_reference(uint64_t symbol, size_t of) const {
            if (symbol == UINT64_MAX) {
                return nullptr;
            }
            for (auto it = innermost(of); it != scopes.rend(); ++it) {
                auto vr = it->vars.equal_range(symbol);
                const bool declared_here = vr.first != vr.second || it->params.count(symbol) || it->range_vars.count(symbol) ||
                                           it->destructures.count(symbol);
                if (!declared_here) {
                    continue;
                }
                if (it->range_vars.count(symbol) || it->destructures.count(symbol)) {
                    return nullptr;
                }
                type_info* found = nullptr;
                auto pr = it->params.equal_range(symbol);
                for (auto q = pr.first; q != pr.second; ++q) {
                    const type_info* t = q->second->slot_index != SIZE_MAX ? detail::parameter_declared_ref(*q->second) : nullptr;
                    if (!t || (found && found != t) || vr.first != vr.second) { return nullptr; }
                    found = const_cast<type_info*>(t);
                }
                for (auto v = vr.first; v != vr.second; ++v) {
                    const variable_decl* d = v->second;
                    if (!d->type || d->type->base_type != script_value_type::jai_reference_type || d->slot_index == SIZE_MAX ||
                        d->declared_ref_storage_enforced || !detail::declared_ref_kind(d->type->element_type().get())) {
                        return nullptr;
                    }
                    if (found && found != d->type->element_type().get()) { return nullptr; }
                    found = d->type->element_type().get();
                }
                return found;
            }
            return nullptr;
        }

        // The declared type of the value declaration a name resolves to (a typed local, a by-value parameter), else null
        const type_info* resolved_value_type(uint64_t symbol, size_t of) const {
            if (symbol == UINT64_MAX) {
                return nullptr;
            }
            for (auto it = innermost(of); it != scopes.rend(); ++it) {
                auto vr = it->vars.equal_range(symbol);
                auto pr = it->params.equal_range(symbol);
                if (vr.first == vr.second && pr.first == pr.second && !it->range_vars.count(symbol) && !it->destructures.count(symbol)) {
                    continue;
                }
                const type_info* found = nullptr;
                int count = 0;
                for (auto v = vr.first; v != vr.second; ++v, ++count) {
                    if (!v->second->type || v->second->type->base_type == script_value_type::jai_reference_type) { return nullptr; }
                    found = v->second->type.get();
                }
                for (auto q = pr.first; q != pr.second; ++q, ++count) {
                    if (q->second->is_reference || !q->second->type) { return nullptr; }
                    found = q->second->type.get();
                }
                return count == 1 ? found : nullptr;
            }
            return nullptr;
        }

        // A reference declaration whose reference value reaches another binding (a call argument may bind a reference
        // parameter): it carries its declared type with it (the runtime stamp, detail::ref_declare)
        void escape_reference_decl(uint64_t symbol, size_t of) {
            if (symbol == UINT64_MAX) {
                return;
            }
            for (auto it = innermost(of); it != scopes.rend(); ++it) {
                auto vr = it->vars.equal_range(symbol);
                bool found = it->range_vars.count(symbol) || it->destructures.count(symbol);
                for (auto v = vr.first; v != vr.second; ++v) {
                    found = true;
                    if (v->second->type && v->second->type->base_type == script_value_type::jai_reference_type) { v->second->ref_escaping = true; }
                }
                auto pr = it->params.equal_range(symbol);
                for (auto q = pr.first; q != pr.second; ++q) {
                    found = true;
                    if (q->second->is_reference) { q->second->declared_ref_escapes = true; }
                }
                if (found) {
                    return;
                }
            }
        }

        // Whether the name resolves to a VALUE declaration at all (false for a reference declaration and for a name the
        // unit does not declare: another unit's global, a host name); a program-scope hit inside a class body may be
        // shadowed by a member at runtime
        bool names_known_value_decl(uint64_t symbol, size_t of) const {
            const declaration_hit hit = innermost_declaration(symbol, of);
            return hit.found && !hit.is_ref && !(hit.program_scope && class_depth > 0);
        }

        void walk_args(const std::vector<expression_ptr>& args) {
            for (const auto& a : args) {
                if (a && a->get_type() == node_type::identifier_expr) {
                    const auto& id = static_cast<const identifier_expr&>(*a);
                    escape_reference_decl(id.symbol_id, scopes_naming(id));
                }
                walk_expr(a.get());
            }
        }

        // The variables and the enums a block declares, wherever in it, and a function's body its parameters: C++'s one scope, for the includes that stand there
        void name_block(const block_stmt& block) {
            if (includes.empty()) { return; }
            std::vector<uint64_t> names;
            if (scopes.back().body == &block) {
                for (const auto& p : scopes.back().params) { names.push_back(p.first); }
            }
            for (const auto& d : block.declarations) {
                if (!d) { continue; }
                if (d->get_type() == node_type::variable_decl) { names.push_back(static_cast<const variable_decl&>(*d).name_id); }
                if (d->get_type() == node_type::enum_decl) {
                    const auto& e = static_cast<const enum_decl&>(*d);
                    names.insert(names.end(), {symbolizer->intern(e.written()), symbolizer->intern(e.location.to_string())});
                }
                if (d->get_type() == node_type::destructuring_decl) {
                    for (const auto& name : static_cast<const destructuring_decl&>(*d).names) { names.push_back(name.second); }
                }
            }
            for (auto* names_of : includes) { *names_of = names; }
        }

        std::string_view space;   // the namespace whose code is being walked
        // Innermost function's ref-return-ness: return statements inside a reference-
        // returning function bind their operand as a reference (return_stmt stamping)
        std::vector<char> ref_return_stack;

        void walk_function(std::vector<parameter>& params, statement* body,
                           const std::vector<constructor_initializer>* inits = nullptr,
                           bool returns_reference = false) {
            scopes.emplace_back();
            if (body && body->get_type() == node_type::block_stmt) {
                scopes.back().body = static_cast<block_stmt*>(body);
                scopes.back().body->space = space;
            }
            ref_return_stack.push_back(returns_reference ? 1 : 0);
            for (auto& p : params) { p.declared_ref_escapes = false; }
            for (auto& p : params) {
                if (p.symbol_id == UINT64_MAX && symbolizer) {
                    p.symbol_id = symbolizer->intern(p.name);
                }
                scopes.back().params.emplace(p.symbol_id, &p);
                if (p.default_value) {
                    walk_expr(p.default_value.get());
                }
            }
            if (inits) {
                for (const auto& ci : *inits) {
                    walk_args(ci.arguments);
                    if (ci.value) { walk_expr(ci.value.get()); }
                }
            }
            walk_stmt(body);
            ref_return_stack.pop_back();
            scopes.pop_back();
        }

        void walk_expr(expression* e) {
            if (!e) {
                return;
            }
            stack.guard(e->location);
            switch (e->get_type()) {
                case node_type::identifier_expr: {
                    auto* id = static_cast<identifier_expr*>(e);
                    const size_t of = scopes_naming(*id);
                    id->binding.reference_declaration = names_reference_decl(id->symbol_id, of);
                    id->binding.var_declaration = !id->binding.global_qualified && names_var_decl(id->symbol_id, of);
                    id->binding.known_value = names_known_value_decl(id->symbol_id, of);
                    id->binding.declared_ref = id->binding.global_qualified ? nullptr : names_declared_reference(id->symbol_id, of);
                    id->binding.declared_ref_kind = detail::declared_ref_kind(id->binding.declared_ref);
                    if (by_reference_lambdas && !id->binding.is_local() && !id->binding.region_read) { escape(id->symbol_id, true, 1); }
                    if (id->binding.past_block) { name_past_block(id->symbol_id, id, nullptr); }
                    break;
                }
                case node_type::binary_expr: {
                    auto* b = static_cast<binary_expr*>(e);
                    walk_expr(b->left.get());
                    walk_expr(b->right.get());
                    break;
                }
                case node_type::unary_expr:
                    walk_expr(static_cast<unary_expr*>(e)->operand.get());
                    break;
                case node_type::assignment_expr: {
                    auto* a = static_cast<assignment_expr*>(e);
                    walk_expr(a->target.get());
                    walk_expr(a->value.get());
                    break;
                }
                case node_type::call_expr: {
                    auto* c = static_cast<call_expr*>(e);
                    walk_expr(c->callee.get());
                    walk_args(c->arguments);
                    break;
                }
                case node_type::member_expr: {
                    auto* m = static_cast<member_expr*>(e);
                    if (m->is_static && m->member == "execute_elapsed" && m->object && m->object->get_type() == node_type::identifier_expr &&
                        static_cast<identifier_expr*>(m->object.get())->name == "time") {
                        names_execute_elapsed = true;
                    }
                    m->on_caught = m->object && m->object->get_type() == node_type::identifier_expr &&
                                   std::find(catch_variables.begin(), catch_variables.end(), static_cast<identifier_expr*>(m->object.get())->symbol_id) != catch_variables.end();
                    walk_expr(m->object.get());
                    break;
                }
                case node_type::lambda_expr: {
                    auto* l = static_cast<lambda_expr*>(e);
                    for (const auto& cap : l->captures) {
                        walk_expr(cap.initializer.get());   // init-captures evaluate in this scope
                        if (cap.past_block) { name_past_block(cap.symbol_id, nullptr, l); }
                    }
                    // Explicit by-ref captures escape the captured variable
                    for (const auto& cap : l->captures) {
                        if (cap.by_reference) {
                            if (cap.symbol_id == UINT64_MAX && symbolizer) {
                                cap.symbol_id = symbolizer->intern(std::string(cap.name));
                            }
                            escape(cap.symbol_id, true);
                        }
                    }
                    const bool default_by_ref = l->default_capture == lambda_expr::capture_default::by_reference;
                    if (default_by_ref) {
                        for (const auto& [symbol, slot] : l->outer_slots) { escape(symbol, true); }
                        ++by_reference_lambdas;
                    }
                    lambdas.push_back({l, scopes.size()});
                    walk_function(l->parameters, l->body.get(), nullptr,
                                  l->return_type && l->return_type->base_type == script_value_type::jai_reference_type);
                    lambdas.pop_back();
                    if (default_by_ref) { --by_reference_lambdas; }
                    break;
                }
                case node_type::new_expr:
                    walk_args(static_cast<new_expr*>(e)->arguments);
                    break;
                case node_type::include_expr:
                    includes.push_back(&static_cast<include_expr*>(e)->around.declared);
                    walk_expr(static_cast<include_expr*>(e)->path_expr.get());
                    break;
                case node_type::import_expr:
                    walk_args(static_cast<import_expr*>(e)->path_exprs);
                    break;
                case node_type::ternary_expr: {
                    auto* t = static_cast<ternary_expr*>(e);
                    walk_expr(t->condition.get());
                    walk_expr(t->then_expression.get());
                    walk_expr(t->else_expression.get());
                    break;
                }
                case node_type::array_literal_expr:
                    for (const auto& el : static_cast<array_literal_expr*>(e)->elements) {
                        walk_expr(el.get());
                    }
                    break;
                case node_type::map_literal_expr:
                    for (const auto& [k, v] : static_cast<map_literal_expr*>(e)->entries) {
                        walk_expr(k.get());
                        walk_expr(v.get());
                    }
                    break;
                case node_type::throw_expr:
                    walk_expr(static_cast<throw_expr*>(e)->value.get());
                    break;
                case node_type::yield_expr:
                    walk_expr(static_cast<yield_expr*>(e)->value.get());
                    break;
                case node_type::cast_expr: {
                    auto* c = static_cast<cast_expr*>(e);
                    // cast<T&>(x) shares x's cell exactly like auto& r = x
                    if (c->by_reference && c->operand->get_type() == node_type::identifier_expr) {
                        escape(*static_cast<identifier_expr*>(c->operand.get()));
                    }
                    walk_expr(c->operand.get());
                    break;
                }
                default:
                    break;   // literal/identifier/this/super: leaves
            }
        }

        void walk_stmt(statement* s) {
            if (!s) {
                return;
            }
            stack.guard(s->location);
            switch (s->get_type()) {
                case node_type::expression_stmt:
                    walk_expr(static_cast<expression_stmt*>(s)->expression.get());
                    break;
                case node_type::block_stmt: {
                    const size_t hidden = loop_variables.size();
                    const size_t handlers = catch_variables.size();
                    auto outer = std::exchange(includes, {});
                    const size_t start_around = std::exchange(block_start, past_block_names);
                    for (const auto& d : static_cast<block_stmt*>(s)->declarations) {
                        walk_stmt(d.get());
                    }
                    name_block(static_cast<const block_stmt&>(*s));
                    includes = std::move(outer);
                    block_start = start_around;
                    loop_variables.resize(hidden);
                    catch_variables.resize(handlers);
                    break;
                }
                case node_type::if_stmt: {
                    auto* i = static_cast<if_stmt*>(s);
                    walk_expr(i->condition.get());
                    walk_stmt(i->then_statement.get());
                    walk_stmt(i->else_statement.get());
                    break;
                }
                case node_type::while_stmt: {
                    auto* w = static_cast<while_stmt*>(s);
                    walk_expr(w->condition.get());
                    walk_stmt(w->body.get());
                    break;
                }
                case node_type::for_stmt: {
                    auto* f = static_cast<for_stmt*>(s);
                    auto around = std::exchange(includes, {});   // its header is a scope of its own
                    const size_t start_around = std::exchange(block_start, past_block_names);
                    const size_t outer = loop_variables.size();
                    f->fresh_binding = false;
                    walk_stmt(f->initializer.get());
                    if (f->initializer && f->initializer->get_type() == node_type::variable_decl) {
                        auto* d = static_cast<variable_decl*>(f->initializer.get());
                        const bool reference = d->type && d->type->base_type == script_value_type::jai_reference_type;
                        if (d->name_id != UINT64_MAX) { loop_variables.back() = {reference ? nullptr : f, d->name_id}; }
                    }
                    walk_expr(f->condition.get());
                    walk_expr(f->update.get());
                    walk_stmt(f->body.get());
                    includes = std::move(around);
                    block_start = start_around;
                    loop_variables.resize(outer);
                    break;
                }
                case node_type::range_for_stmt: {
                    auto* r = static_cast<range_for_stmt*>(s);
                    if (!scopes.empty() && r->variable_name_id != UINT64_MAX) {
                        scopes.back().range_vars.emplace(r->variable_name_id, r);
                    }
                    walk_expr(r->container.get());
                    walk_stmt(r->body.get());
                    break;
                }
                case node_type::parallel_for_stmt: {
                    // The body is a synthesized worker function whose one (by-ref)
                    // parameter is the loop variable — walk it as a function body so
                    // its own ref-decl/escape analysis applies; nothing in it can
                    // escape-mark ENCLOSING locals (worker capture is env-resident by
                    // symbol, never by slot).
                    auto* pf = static_cast<parallel_for_stmt*>(s);
                    walk_expr(pf->container.get());
                    scopes.emplace_back();
                    ref_return_stack.push_back(0);
                    if (pf->loop_param.symbol_id == UINT64_MAX && symbolizer) {
                        pf->loop_param.symbol_id = symbolizer->intern(pf->loop_param.name);
                    }
                    scopes.back().params.emplace(pf->loop_param.symbol_id, &pf->loop_param);
                    walk_stmt(pf->body.get());
                    ref_return_stack.pop_back();
                    scopes.pop_back();
                    break;
                }
                case node_type::return_stmt: {
                    auto* r = static_cast<return_stmt*>(s);
                    if (!ref_return_stack.empty() && ref_return_stack.back()) {
                        // Ref-return producer: the operand binds as a reference; a
                        // bare-identifier operand escapes (its decl boxes from the start)
                        r->binds_reference = true;
                        escape_returned_chain(r->value.get());
                    }
                    walk_expr(r->value.get());
                    break;
                }
                case node_type::try_stmt: {
                    auto* t = static_cast<try_stmt*>(s);
                    walk_stmt(t->try_block.get());
                    const size_t handlers = catch_variables.size();
                    if (t->catch_var_id != UINT64_MAX) { catch_variables.push_back(t->catch_var_id); }
                    walk_stmt(t->catch_block.get());
                    catch_variables.resize(handlers);
                    break;
                }
                case node_type::switch_stmt: {
                    auto* sw = static_cast<switch_stmt*>(s);
                    walk_expr(sw->condition.get());
                    auto around = std::exchange(includes, {});
                    for (const auto& c : sw->cases) {
                        walk_stmt(c.get());
                    }
                    walk_stmt(sw->default_case.get());
                    includes = std::move(around);
                    break;
                }
                case node_type::case_stmt: {
                    auto* c = static_cast<case_stmt*>(s);
                    walk_expr(c->value.get());
                    for (const auto& b : c->body) {
                        walk_stmt(b.get());
                    }
                    break;
                }
                case node_type::default_stmt:
                    for (const auto& b : static_cast<default_stmt*>(s)->body) {
                        walk_stmt(b.get());
                    }
                    break;
                case node_type::statement_decl:
                    walk_stmt(static_cast<statement_decl*>(s)->statement.get());
                    break;
                case node_type::variable_decl: {
                    auto* d = static_cast<variable_decl*>(s);
                    if (d->names_outside()) {   // a lambda in the block may take the cell
                        const auto& outside = static_cast<const identifier_expr&>(*d->initializer);
                        escape(outside.symbol_id, true, scopes_naming(outside));
                        break;
                    }
                    // Ref decl: the identifier source escapes (auto& x = y shares y's cell)
                    if (d->type && d->type->base_type == script_value_type::jai_reference_type &&
                        d->initializer && d->initializer->get_type() == node_type::identifier_expr) {
                        escape(*static_cast<identifier_expr*>(d->initializer.get()));
                    }
                    walk_expr(d->initializer.get());
                    d->declared_ref_storage_enforced = false;
                    if (d->type && d->type->base_type == script_value_type::jai_reference_type && d->initializer &&
                        d->initializer->get_type() == node_type::identifier_expr && !static_cast<identifier_expr*>(d->initializer.get())->binding.global_qualified) {
                        const type_info* referent = d->type->element_type().get();
                        const auto& named = static_cast<const identifier_expr&>(*d->initializer);
                        const type_info* source = resolved_value_type(named.symbol_id, scopes_naming(named));
                        const uint8_t kind = detail::declared_ref_kind(referent);
                        d->declared_ref_storage_enforced = source && kind && kind != 0xFF && detail::declared_ref_kind(source) == kind;
                    }
                    if (!scopes.empty() && d->name_id != UINT64_MAX) {
                        scopes.back().vars.emplace(d->name_id, d);
                        declare_below(d->name_id);
                    }
                    if (d->is_static && d->slot_index != SIZE_MAX) {   // a static local: its slot holds the engine storage's cell
                        d->ref_escaping = true;
                        declares_static_locals = true;
                        for (const auto& around : lambdas) { around.lambda->declares_static_local = true; }
                    }
                    if (d->name_id != UINT64_MAX) { loop_variables.push_back({nullptr, d->name_id}); }
                    // a typed chain's `var& name = <caught>`
                    if (d->type && d->type->base_type == script_value_type::jai_reference_type && d->initializer &&
                        d->initializer->get_type() == node_type::identifier_expr && d->name_id != UINT64_MAX &&
                        std::find(catch_variables.begin(), catch_variables.end(), static_cast<identifier_expr*>(d->initializer.get())->symbol_id) != catch_variables.end()) {
                        catch_variables.push_back(d->name_id);
                    }
                    break;
                }
                case node_type::function_decl: {
                    auto* fd = static_cast<function_decl*>(s);
                    walk_function(fd->parameters, fd->body.get(), &fd->initializers,
                                  fd->return_type && fd->return_type->base_type == script_value_type::jai_reference_type &&
                                  !fd->is_coroutine);
                    break;
                }
                case node_type::class_decl: {
                    auto* cd = static_cast<class_decl*>(s);
                    struct class_body_scope { size_t& depth; class_body_scope(size_t& d) : depth(d) { ++depth; } ~class_body_scope() { --depth; } } body_scope{class_depth};
                    for (const auto& m : cd->members) {
                        if (!m.declaration) {
                            continue;
                        }
                        if (m.declaration->get_type() == node_type::function_decl) {
                            walk_stmt(m.declaration.get());
                        } else if (m.declaration->get_type() == node_type::variable_decl) {
                            // Fields never become cells (identity-mode refs); only their
                            // initializer expressions can produce escapes
                            walk_expr(static_cast<variable_decl*>(m.declaration.get())->initializer.get());
                        }
                    }
                    break;
                }
                case node_type::namespace_decl: {
                    const std::string_view outer = std::exchange(space, static_cast<namespace_decl*>(s)->name);   // a nested block's name is its full path
                    for (const auto& d : static_cast<namespace_decl*>(s)->declarations) {
                        walk_stmt(d.get());
                    }
                    space = outer;
                    break;
                }
                case node_type::expression_decl:
                    walk_expr(static_cast<expression_decl*>(s)->expression.get());
                    break;
                case node_type::destructuring_decl: {
                    auto* d = static_cast<destructuring_decl*>(s);
                    walk_expr(d->initializer.get());
                    if (!scopes.empty()) {
                        for (size_t i = 0; i < d->names.size(); ++i) {
                            if (d->names[i].second != UINT64_MAX) {
                                scopes.back().destructures.emplace(d->names[i].second, std::make_pair(d, i));
                                declare_below(d->names[i].second);
                            }
                        }
                    }
                    break;
                }
                case node_type::include_decl:
                    includes.push_back(&static_cast<include_decl*>(s)->around.declared);
                    walk_expr(static_cast<include_decl*>(s)->path_expr.get());
                    break;
                case node_type::import_decl:
                    walk_expr(static_cast<import_decl*>(s)->path_expr.get());
                    break;
                default:
                    break;   // break/continue/fallthrough/enum: leaves
            }
        }

        // the program's own variables: its top-level declarations and its namespaces' (a top-level block's or loop's locals are not)
        std::unordered_set<const statement*> program_variables;
        void note_program_variables(const std::vector<declaration_ptr>& declarations) {
            for (const auto& d : declarations) {
                const statement* s = d.get();
                if (s && s->get_type() == node_type::statement_decl) { s = static_cast<const statement_decl*>(s)->statement.get(); }
                if (!s) { continue; }
                if (s->get_type() == node_type::variable_decl || s->get_type() == node_type::destructuring_decl) { program_variables.insert(s); }
                if (s->get_type() == node_type::namespace_decl) { note_program_variables(static_cast<const namespace_decl*>(s)->declarations); }
            }
        }

        void run(const std::vector<declaration_ptr>& program) {
            note_program_variables(program);
            scopes.emplace_back();   // program scope: top-level decls = globals
            for (const auto& d : program) {
                walk_stmt(d.get());
            }
            scopes.pop_back();
        }
    };

    // Each static local's place in the program, which names its storage (engine::note_static_local_site) across every run of
    // the code: its namespaces and class, its function (name and parameter types; a generic's instance is named with its type
    // arguments), the lambdas around it by position among their function's lambdas, its name and its position among that
    // function's statics of the name. A field's or a program-scope or namespace variable's initializer is a place named by the
    // variable; other code outside a function is its unit's (a file, or one unnamed text).
    struct static_local_places {
        struct frame {
            std::string name;
            size_t lambdas = 0;
            std::unordered_map<std::string_view, size_t> statics;
        };
        engine& eng;
        std::vector<frame> frames;
        frame outside;   // the unit's code outside every function, whose lambdas count on across its statements
        bool any = false;   // the unit declares a static local
        detail::native_stack_mark stack;

        static_local_places(engine& a_engine, uint32_t a_unit) : eng(a_engine), outside{"<" + std::to_string(a_unit) + ">"} {}

        static std::string signature(const std::string& a_path, const function_decl& a_function) {
            std::string result = a_path + std::string(a_function.name) + "(";
            for (size_t i = 0; i < a_function.parameters.size(); ++i) {
                const auto& type = a_function.parameters[i].type;
                result += (i ? "," : "") + (type ? type->canonical_name() : std::string("var"));
            }
            return result + ")";
        }

        // A function's body (its parameters' default values and its constructor initializers first), or the expression a variable's
        // initializer is
        void body(std::string a_name, const statement_ptr& a_body, const std::vector<parameter>* a_parameters = nullptr,
                  const std::vector<constructor_initializer>* a_initializers = nullptr, const expression_ptr& a_expression = nullptr) {
            stack.guard(a_body ? a_body->location : a_expression ? a_expression->location : source_location{});
            frames.push_back({std::move(a_name)});
            walk(a_body, a_parameters, a_initializers, a_expression);
            frames.pop_back();
        }

        // What runs in the innermost frame
        void walk(const statement_ptr& a_body, const std::vector<parameter>* a_parameters, const std::vector<constructor_initializer>* a_initializers,
                  const expression_ptr& a_expression) {
            detail::body_walker walker;
            walker.symbolizer = nullptr;
            walker.on_variable = [this](const variable_decl& v) {
                if (!v.is_static || v.slot_index == SIZE_MAX) { return; }
                frame& here = frames.back();
                const size_t position = here.statics[v.name]++;
                any = true;
                detail::engine_access::note_static_local_site(eng, const_cast<variable_decl&>(v), here.name + "#" + std::string(v.name) + "#" + std::to_string(position));
            };
            walker.on_lambda = [this](const lambda_expr& l) {
                frame& here = frames.back();
                body(here.name + "/lambda" + std::to_string(here.lambdas++), l.body, &l.parameters);
            };
            walker.on_statement = [this](statement* st) {
                if (st->get_type() == node_type::function_decl) {
                    const auto* nested = static_cast<const function_decl*>(st);
                    body(signature(frames.back().name + "/", *nested), nested->body, &nested->parameters);
                }
            };
            if (a_parameters) {
                for (const auto& parameter : *a_parameters) { walker.expr(parameter.default_value); }
            }
            if (a_initializers) {
                for (const auto& init : *a_initializers) {
                    for (const auto& argument : init.arguments) { walker.expr(argument); }
                    walker.expr(init.value);
                }
            }
            if (a_expression) { walker.expr(a_expression); }
            if (a_body) { walker.stmt(a_body); }
        }

        void declarations(const std::vector<declaration_ptr>& a_declarations, const std::string& a_path) {
            for (const auto& d : a_declarations) {
                if (!d) { continue; }
                switch (d->get_type()) {
                    case node_type::function_decl: {
                        const auto& function = static_cast<const function_decl&>(*d);
                        body(signature(a_path, function), function.body, &function.parameters, &function.initializers);
                        break;
                    }
                    case node_type::namespace_decl: {
                        const auto& space = static_cast<const namespace_decl&>(*d);
                        declarations(space.declarations, a_path + std::string(space.name) + "::");
                        break;
                    }
                    case node_type::class_decl: {
                        const auto& cls = static_cast<const class_decl&>(*d);
                        const std::string inside = a_path + std::string(cls.name) + "::";
                        std::vector<declaration_ptr> members;
                        for (const auto& member : cls.members) {
                            if (member.declaration && member.declaration->get_type() == node_type::function_decl) {
                                members.push_back(member.declaration);
                            } else if (member.declaration && member.declaration->get_type() == node_type::variable_decl) {
                                const auto& field = static_cast<const variable_decl&>(*member.declaration);
                                if (field.initializer) { body(inside + std::string(field.name) + "=", nullptr, nullptr, nullptr, field.initializer); }
                            }
                        }
                        declarations(members, inside);
                        break;
                    }
                    case node_type::generic_instance_decl:
                        break;
                    case node_type::variable_decl: {
                        const auto& variable = static_cast<const variable_decl&>(*d);
                        if (variable.initializer) { body(a_path + std::string(variable.name) + "=", nullptr, nullptr, nullptr, variable.initializer); }
                        break;
                    }
                    default: {
                        frames.push_back(std::move(outside));
                        walk(d, nullptr, nullptr, nullptr);
                        outside = std::move(frames.back());
                        frames.pop_back();
                        break;
                    }
                }
            }
        }

        void run(const std::vector<declaration_ptr>& a_program) { declarations(a_program, ""); }
    };

} // namespace

void detail::release_operands(std::initializer_list<expression_ptr*> operands, std::vector<expression_ptr>* more) noexcept {
    std::vector<expression_ptr> pending;
    auto take = [&pending](expression_ptr& e) {
        if (!e || e.use_count() != 1) { return; }
        switch (e->get_type()) {
            case node_type::binary_expr: case node_type::unary_expr: case node_type::assignment_expr: case node_type::call_expr: case node_type::member_expr:
                pending.push_back(std::move(e));
                return;
            default:
                return;
        }
    };
    try {
        for (expression_ptr* operand : operands) { take(*operand); }
        if (more) { for (expression_ptr& argument : *more) { take(argument); } }
        while (!pending.empty()) {
            expression_ptr node = std::move(pending.back());
            pending.pop_back();
            switch (node->get_type()) {
                case node_type::binary_expr: { auto* b = static_cast<binary_expr*>(node.get()); take(b->left); take(b->right); break; }
                case node_type::unary_expr: take(static_cast<unary_expr*>(node.get())->operand); break;
                case node_type::assignment_expr: { auto* a = static_cast<assignment_expr*>(node.get()); take(a->target); take(a->value); break; }
                case node_type::call_expr: {
                    auto* c = static_cast<call_expr*>(node.get());
                    take(c->callee);
                    for (expression_ptr& argument : c->arguments) { take(argument); }
                    break;
                }
                case node_type::member_expr: take(static_cast<member_expr*>(node.get())->object); break;
                default: break;
            }
        }
    } catch (...) {}   // out of memory: what is left dies recursively
}

bool detail::run_ast_marking_passes(const std::vector<declaration_ptr>& declarations,
                                    string_symbolizer* symbolizer, engine* eng) {
	bool names_execute_elapsed = false;
	detail::program_slot_pass(symbolizer).run(declarations);   // ahead of the escape marking, which reads the slots
	{
		ref_escape_marker marker;
		marker.symbolizer = symbolizer;
		marker.run(declarations);
		names_execute_elapsed = marker.names_execute_elapsed;
		if (marker.declares_static_locals && eng) { detail::engine_access::note_static_local_use(*eng); }
	}
	detail::mark_transient_reads(declarations);
	return names_execute_elapsed;
}

bool detail::place_static_locals(const std::vector<declaration_ptr>& declarations, engine& eng, uint32_t unit) {
	static_local_places places(eng, unit);
	places.run(declarations);
	return places.any;
}

parser::parser(const std::vector<token>& tokens, string_symbolizer* symbolizer, engine* eng, const std::unordered_set<std::string>& registeredTemplateTypes, const std::string& filename)
    : tokens_(&tokens), stream_(&tokens), filename_(filename), registered_template_types_(registeredTemplateTypes), symbolizer_(symbolizer), engine_(eng) {
    if (!symbolizer_) {
        throw std::invalid_argument("parser requires a valid string_symbolizer");
    }
    if (!engine_) {
        throw std::invalid_argument("parser requires a valid engine");
    }
}

type_info_ptr parser::store_type_info(type_info&& info) {
    return detail::engine_access::get_type_info(*engine_, info);
}

bool parser::apply_using_declarations(const std::vector<token>& in, std::vector<token>& out) {
    bool any = false;
    for (const token& t : in) { if (t.type == token_type::identifier && t.lexeme == "using") { any = true; break; } }
    if (!any) return false;
    struct alias { std::string_view name; std::vector<token> target; };
    std::vector<alias> aliases;
    out.clear();
    out.reserve(in.size());
    const size_t n = in.size();
    const std::unordered_set<size_t> nested = nested_class_uses(in);
    auto statement_start = [&]() {
        if (out.empty()) return true;
        const token_type k = out.back().type;
        return k == token_type::semicolon || k == token_type::left_brace || k == token_type::right_brace;
    };
    for (size_t i = 0; i < n; ++i) {
        const token& t = in[i];
        if (t.type == token_type::identifier && t.lexeme == "using" && statement_start() && i + 1 < n && in[i + 1].type == token_type::identifier) {
            std::vector<alias> items;
            size_t j = i + 1;
            bool ok = true;
            while (true) {
                if (j >= n || in[j].type != token_type::identifier) { report_error("expected a qualified name after 'using' (using ns::name;)", j < n ? in[j] : t); ok = false; break; }
                const size_t start = j++;
                while (j + 1 < n && in[j].type == token_type::colon_colon && in[j + 1].type == token_type::identifier) { j += 2; }
                std::vector<token> target(in.begin() + static_cast<std::ptrdiff_t>(start), in.begin() + static_cast<std::ptrdiff_t>(j));
                const std::string_view last = target.back().lexeme;
                const size_t cut = last.rfind("::");
                if (target.size() == 1 && cut == std::string_view::npos && j < n && in[j].type == token_type::equal) {
                    report_foreign(detail::foreign_word::using_alias, target.back());
                    ok = false;
                    break;
                }
                if (target.size() == 1 && cut == std::string_view::npos) {
                    report_error("'using" + std::string(" ") + std::string(last) + "' names no namespace: a using declaration takes a qualified name (using ns::name;)", in[start]);
                    ok = false;
                    break;
                }
                items.push_back({cut == std::string_view::npos ? last : last.substr(cut + 2), std::move(target)});
                if (j < n && in[j].type == token_type::comma) { ++j; continue; }
                break;
            }
            if (ok && (j >= n || in[j].type != token_type::semicolon)) { report_error("expected ';' after the using declaration", j < n ? in[j] : t); ok = false; }
            if (ok) {
                for (auto& a : items) {
                    const bool taken = std::any_of(aliases.begin(), aliases.end(), [&](const alias& x) { return x.name == a.name; });
                    if (taken) { report_error("'" + std::string(a.name) + "' is already named by a using declaration", a.target.back()); continue; }
                    aliases.push_back(std::move(a));
                }
            }
            while (j < n && in[j].type != token_type::semicolon && in[j].type != token_type::eof) { ++j; }
            i = j < n && in[j].type == token_type::semicolon ? j : j - 1;
            continue;
        }
        if (t.type == token_type::identifier && !aliases.empty() && !nested.count(i)) {
            const token_type before = out.empty() ? token_type::eof : out.back().type;
            // after '.', '?.' or '::' a name is a member; after '->' it is a member unless a body or a reference follows (a return type)
            const token_type after = i + 1 < n ? in[i + 1].type : token_type::eof;
            const bool return_type = before == token_type::arrow && (after == token_type::left_brace || after == token_type::ampersand || after == token_type::semicolon);
            if (before != token_type::dot && (before != token_type::arrow || return_type) && before != token_type::colon_colon && before != token_type::question_dot) {
                auto a = std::find_if(aliases.begin(), aliases.end(), [&](const alias& x) { return x.name == t.lexeme; });
                if (a != aliases.end()) {
                    for (size_t k = 0; k < a->target.size(); ++k) {
                        token copy = a->target[k];
                        copy.location = t.location;
                        if (k == 0) { copy.using_name = a->name; }
                        out.push_back(std::move(copy));
                    }
                    continue;
                }
            }
        }
        out.push_back(t);
    }
    return true;
}

namespace {
    // The block a token sits in: a namespace's (its own path and the index of the namespace around it), a class body's (its bare
    // name) or any other. A qualified name is built only when a lookup needs it, so nesting costs no more than its depth.
    struct name_scope {
        enum kind_t { other, space, klass, enumeration } kind;
        std::string name;
        size_t outer = SIZE_MAX;   // a class's: the class or the namespace whose body declares it
        std::vector<std::string_view> local_enums;   // the enums a function or a block declared so far: its own, whatever the namespace declares
    };

    // An answer of detail::class_member names a class
    bool names_a_class(const std::string& member) { return !member.empty() && (member[0] == 'c' || member[0] == 'C'); }

    struct name_scope_walk {
        std::vector<name_scope> scopes;
        name_scope pending{name_scope::other, {}};

        size_t innermost_namespace() const {
            for (size_t k = scopes.size(); k-- > 0;) { if (scopes[k].kind == name_scope::space) { return k; } }
            return SIZE_MAX;
        }
        bool local_enum(std::string_view name) const {
            for (size_t k = scopes.size(); k-- > 0 && scopes[k].kind != name_scope::space;) {
                if (std::find(scopes[k].local_enums.begin(), scopes[k].local_enums.end(), name) != scopes[k].local_enums.end()) { return true; }
            }
            return false;
        }
        std::string qualified(size_t k) const {
            std::vector<const std::string*> parts;
            for (; k != SIZE_MAX; k = scopes[k].outer) { parts.push_back(&scopes[k].name); }
            std::string result;
            for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
                if (!result.empty()) { result += "::"; }
                result += **it;
            }
            return result;
        }
        // the parser's namespace-name rule: any token but these
        static bool namespace_name_token(token_type k) {
            return k != token_type::eof && k != token_type::left_brace && k != token_type::right_brace && k != token_type::left_paren &&
                   k != token_type::right_paren && k != token_type::semicolon && k != token_type::colon_colon;
        }
        void step(const std::vector<token>& in, size_t i) {
            const token& t = in[i];
            switch (t.type) {
                case token_type::namespace_keyword: {
                    std::string path;
                    size_t j = i + 1;
                    while (j < in.size() && namespace_name_token(in[j].type)) {
                        path += in[j].lexeme;
                        if (j + 1 < in.size() && in[j + 1].type == token_type::colon_colon) { path += "::"; j += 2; } else { ++j; break; }
                    }
                    if (j < in.size() && in[j].type == token_type::left_brace && !path.empty()) {
                        pending = {name_scope::space, std::move(path), innermost_namespace()};
                    }
                    break;
                }
                case token_type::class_keyword:
                    if (i + 1 < in.size() && in[i + 1].type == token_type::identifier) {
                        const bool declared_there = !scopes.empty() && (scopes.back().kind == name_scope::klass || scopes.back().kind == name_scope::space);
                        pending = {name_scope::klass, std::string(in[i + 1].lexeme), declared_there ? scopes.size() - 1 : SIZE_MAX};
                    }
                    break;
                case token_type::enum_keyword:
                    if (i + 1 < in.size() && in[i + 1].type == token_type::identifier) { pending = {name_scope::enumeration, std::string(in[i + 1].lexeme)}; }
                    break;
                case token_type::semicolon:
                    pending = {name_scope::other, {}};
                    break;
                case token_type::left_brace:
                    scopes.push_back(std::move(pending));
                    pending = {name_scope::other, {}};
                    break;
                case token_type::right_brace:
                    if (!scopes.empty()) { scopes.pop_back(); }
                    break;
                default:
                    break;
            }
        }
    };
}

// The identifiers in a class's code that name a class it or a base declares, whatever a namespace or a using declaration calls so
std::unordered_set<size_t> parser::nested_class_uses(const std::vector<token>& in) {
    std::unordered_set<size_t> result;
    if (!unit_classes_) { return result; }
    name_scope_walk walk;
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i].type == token_type::identifier && !walk.scopes.empty() && nested_class_named(in[i].lexeme)) {
            for (size_t k = walk.scopes.size(); k-- > 0 && walk.scopes[k].kind != name_scope::space;) {
                if (walk.scopes[k].kind == name_scope::klass && names_a_class(class_member(walk.qualified(k), in[i].lexeme))) { result.insert(i); }
            }
        }
        walk.step(in, i);
    }
    return result;
}

bool parser::qualify_namespace_classes(const std::vector<token>& in, std::vector<token>& out) {
    if (std::none_of(in.begin(), in.end(), [](const token& t) { return t.type == token_type::namespace_keyword; })) return false;
    std::unordered_map<std::string, std::unordered_set<std::string_view>> declared;   // namespace -> the classes and enums this stream declares in it
    std::unordered_set<std::string_view> declared_anywhere;
    // the namespaces this stream opens, as a tree of their segments: no path is built to record one, so nesting costs its depth
    std::vector<size_t> space_parent{SIZE_MAX};
    std::map<std::pair<size_t, uint64_t>, size_t> space_children;
    std::unordered_set<uint64_t> nested_space_names;
    std::vector<size_t> scope_spaces;   // the tree node each open scope stands in
    auto follow_scopes = [&](const name_scope_walk& walk, token_type kind) {
        if (kind == token_type::right_brace) {
            if (scope_spaces.size() > walk.scopes.size()) { scope_spaces.pop_back(); }
            return;
        }
        if (kind != token_type::left_brace || walk.scopes.empty()) { return; }
        const name_scope& opened = walk.scopes.back();
        if (opened.kind != name_scope::space) {
            scope_spaces.push_back(scope_spaces.empty() ? 0 : scope_spaces.back());
            return;
        }
        size_t node = opened.outer == SIZE_MAX ? 0 : scope_spaces[opened.outer];
        for (size_t start = 0;;) {
            const size_t cut = opened.name.find("::", start);
            const uint64_t segment = symbolizer_->intern(std::string_view(opened.name).substr(start, cut == std::string::npos ? std::string::npos : cut - start));
            if (node != 0) { nested_space_names.insert(segment); }
            const auto [child, fresh] = space_children.try_emplace({node, segment}, space_parent.size());
            if (fresh) { space_parent.push_back(node); }
            node = child->second;
            if (cut == std::string::npos) { break; }
            start = cut + 2;
        }
        scope_spaces.push_back(node);
    };
    {
        name_scope_walk walk;
        for (size_t i = 0; i < in.size(); ++i) {
            if ((in[i].type == token_type::class_keyword || in[i].type == token_type::enum_keyword) && i + 1 < in.size() && in[i + 1].type == token_type::identifier &&
                !walk.scopes.empty() && walk.scopes.back().kind == name_scope::space) {
                declared[walk.qualified(walk.scopes.size() - 1)].insert(in[i + 1].lexeme);
                declared_anywhere.insert(in[i + 1].lexeme);
            }
            walk.step(in, i);
            follow_scopes(walk, in[i].type);
        }
    }
    scope_spaces.clear();
    // beyond this stream: a class or an enum a namespace holds from an earlier run, or one another unit of the program declares in it
    auto names_class = [&](const std::string& space, std::string_view name) {
        if (auto d = declared.find(space); d != declared.end() && d->second.count(name)) { return true; }
        return detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.insert(space + "::" + std::string(name)).first);
    };
    // a name no namespace declares as a class or an enum needs no qualified name built
    auto some_namespace_class = [&](std::string_view name) {
        if (declared_anywhere.count(name)) { return true; }
        return detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.emplace(name).first);
    };
    // "space::name" opens a namespace (the question's trailing :: tells it from a class of that name)
    auto names_namespace = [&](const std::string& space, size_t node, std::string_view name) {
        const auto id = symbolizer_->find(name);
        if (id && space_children.count({node, *id})) { return true; }
        return detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.insert(space + "::" + std::string(name) + "::").first);
    };
    // a name no nested namespace ends in needs no qualified name built
    std::unordered_map<std::string_view, bool> nested_name_answers;
    auto some_nested_namespace = [&](std::string_view name) {
        const auto [answer, fresh] = nested_name_answers.try_emplace(name, false);
        if (fresh) {
            const auto id = symbolizer_->find(name);
            answer->second = (id && nested_space_names.count(*id) != 0) ||
                             detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.insert(std::string(name) + "::").first);
        }
        return answer->second;
    };
    // the innermost namespace that declares the name, its enclosing ones after it (C++ lookup); empty when none does. The first
    // segment of a qualified name (path_head) also finds a namespace nested there: inner::k inside outer is outer::inner::k
    auto qualifier_for = [&](const name_scope_walk& walk, std::string_view name, bool path_head) -> std::string {
        const size_t innermost = walk.innermost_namespace();
        if (innermost == SIZE_MAX) { return {}; }
        const bool may_be_class = some_namespace_class(name);
        const bool may_be_namespace = path_head && some_nested_namespace(name);
        if (!may_be_class && !may_be_namespace) { return {}; }
        size_t node = scope_spaces[innermost];
        for (std::string space = walk.qualified(innermost);;) {   // every enclosing namespace's name is a prefix of the innermost's
            if ((may_be_class && names_class(space, name)) || (may_be_namespace && names_namespace(space, node, name))) { return space; }
            const size_t cut = space.rfind("::");
            if (cut == std::string::npos) { break; }
            space.resize(cut);
            node = space_parent[node];
        }
        return {};
    };
    out.clear();
    out.reserve(in.size());
    const std::unordered_set<size_t> nested = nested_class_uses(in);
    name_scope_walk walk;
    bool any = false;
    bool in_extern = false;   // an extern's own name is already relative to its namespace (namespace game { extern ai::depth; })
    for (size_t i = 0; i < in.size(); ++i) {
        const token& t = in[i];
        if (t.type == token_type::extern_keyword) { in_extern = true; }
        if (t.type == token_type::semicolon) { in_extern = false; }
        if (t.type == token_type::identifier && !walk.scopes.empty() && !t.argument) {
            const token_type before = out.empty() ? token_type::eof : out.back().type;
            if (before == token_type::enum_keyword && walk.scopes.back().kind != name_scope::space) { walk.scopes.back().local_enums.push_back(t.lexeme); }
            const token_type after = i + 1 < in.size() ? in[i + 1].type : token_type::eof;
            const bool return_type = before == token_type::arrow && (after == token_type::left_brace || after == token_type::ampersand || after == token_type::semicolon);
            const bool member_name = before == token_type::dot || before == token_type::question_dot || before == token_type::colon_colon ||
                                     (before == token_type::arrow && !return_type);
            // an enum's values are its own names, whatever the namespace declares under them
            const bool enum_value_name = walk.scopes.back().kind == name_scope::enumeration && (before == token_type::left_brace || before == token_type::comma);
            const bool declared_name = before == token_type::class_keyword || before == token_type::tilde || before == token_type::namespace_keyword ||
                                       before == token_type::enum_keyword || enum_value_name;
            // ClassName( at a member's start in its own body is the constructor, named by the class's own spelling
            const bool after_visibility = before == token_type::colon && out.size() >= 2 &&
                (out[out.size() - 2].type == token_type::public_keyword || out[out.size() - 2].type == token_type::private_keyword ||
                 out[out.size() - 2].type == token_type::protected_keyword);
            const bool constructor = walk.scopes.back().kind == name_scope::klass && walk.scopes.back().name == t.lexeme &&
                after == token_type::left_paren && (before == token_type::left_brace || before == token_type::semicolon ||
                                                    before == token_type::right_brace || after_visibility ||
                                                    (before == token_type::identifier && out.back().lexeme == "explicit"));
            if (!member_name && !declared_name && !constructor && !walk.local_enum(t.lexeme) && !nested.count(i)) {
                if (const std::string space = qualifier_for(walk, t.lexeme, after == token_type::colon_colon && !in_extern); !space.empty()) {
                    for (size_t start = 0;;) {
                        const size_t cut = space.find("::", start);
                        const std::string_view segment = std::string_view(space).substr(start, cut == std::string::npos ? std::string::npos : cut - start);
                        const auto [segment_id, segment_view] = symbolizer_->intern_with_view(segment);
                        out.emplace_back(token_type::identifier, segment_view, segment_id, t.location);
                        if (start == 0) { out.back().using_name = t.lexeme; }
                        out.emplace_back(token_type::colon_colon, "::", t.location);
                        if (cut == std::string::npos) { break; }
                        start = cut + 2;
                    }
                    out.push_back(t);
                    any = true;
                    continue;
                }
            }
        }
        out.push_back(t);
        walk.step(in, i);
        follow_scopes(walk, t.type);
    }
    return any;
}

// A declaration's name: never a using name (the name stands for its qualified spelling)
bool parser::reject_using_name(const token& t, const char* what) {
    if (t.type != token_type::identifier) return false;
    if (!t.using_name.empty()) {
        // the name expanded to its qualified spelling's tokens in place: t is the first, the rest follow it
        std::string qualified(t.lexeme);
        if (&t == &peek()) {
            for (size_t k = current_ + 1; k + 1 < stream_->size() && (*stream_)[k].type == token_type::colon_colon &&
                                          (*stream_)[k + 1].type == token_type::identifier; k += 2) {
                qualified += "::" + std::string((*stream_)[k + 1].lexeme);
            }
        }
        report_error("'" + std::string(t.using_name) + "' names " + qualified +
                     " here; a " + std::string(what) + " cannot be declared with that name", t);
        return true;
    }
    return false;
}

void parser::check_reload_hook(const jai::declaration& d, bool& seen) {
    static const char* const k_signature = "void hot_reload_migrate(map<string, var> previous)";
    if (d.get_type() == node_type::function_decl) {
        const auto& f = static_cast<const function_decl&>(d);
        if (f.name != "hot_reload_migrate") return;
        const type_info* previous = detail::engine_access::get_type_info_map(*engine_, detail::engine_access::get_type_info_string(*engine_), detail::engine_access::get_type_info_any(*engine_));
        const bool shaped = !f.is_coroutine && f.parameters.size() == 1 && f.parameters[0].type && f.parameters[0].type->id == previous->id &&
                            !f.parameters[0].is_reference && !f.parameters[0].default_value &&
                            (!f.return_type || f.return_type->id == detail::engine_access::get_type_info_void(*engine_)->id);
        if (!shaped) {
            report_error_at(std::string("hot_reload_migrate at a unit's top level is its reload hook, declared ") + k_signature, f.location);
        } else if (seen) {
            report_error_at("a unit declares its reload hook hot_reload_migrate once", f.location);
        }
        seen = true;
    } else if (d.get_type() == node_type::variable_decl && static_cast<const variable_decl&>(d).name == "hot_reload_migrate") {
        report_error_at(std::string("'hot_reload_migrate' at a unit's top level names its reload hook, declared ") + k_signature, d.location);
    }
}

static bool names_literal_unit(const std::vector<declaration_ptr>& a_declarations) {
    for (const auto& d : a_declarations) {
        if (!d) { continue; }
        if (d->get_type() == node_type::import_decl && !static_cast<const import_decl&>(*d).path_expr) { return true; }
        if (d->get_type() == node_type::include_decl && !static_cast<const include_decl&>(*d).path_expr) { return true; }
    }
    std::vector<std::string> nested;
    detail::collect_unit_imports(a_declarations, nested);
    return !nested.empty();
}

void parser::adopt_pass(parser& a_pass) {
    errors_ = std::move(a_pass.errors_);
    recovered_ = std::move(a_pass.recovered_);
    spliced_files_ = std::move(a_pass.spliced_files_);
    unsettled_file_ = std::move(a_pass.unsettled_file_);
    namespace_queries_ = std::move(a_pass.namespace_queries_);
    nested_names_ = std::move(a_pass.nested_names_);
    names_past_a_class_ = a_pass.names_past_a_class_;
    foreign_stop_ = a_pass.foreign_stop_;
    less_sites_ = std::move(a_pass.less_sites_);
    less_site_index_ = std::move(a_pass.less_site_index_);
    less_queries_ = std::move(a_pass.less_queries_);
}

// Whether the unit is parsed again to read its nested classes' names: it declares one, or names something past a class where the program
// has one, and no pass has read it with the bases this one found
bool parser::resolve_nested_classes(const std::vector<declaration_ptr>& unit) {
    if ((nested_names_.empty() && !names_past_a_class_) || reads_an_instance_) { return false; }
    program_nests_ = detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.insert("::").first);
    if (nested_names_.empty() && !program_nests_) { return false; }
    auto classes = std::make_shared<detail::program_class_map>();
    detail::collect_unit_classes(unit, *classes);
    if (unit_classes_ && std::all_of(classes->begin(), classes->end(), [&](const auto& c) {
            const auto held = unit_classes_->find(c.first);
            return held != unit_classes_->end() && held->second->base_classes == c.second->base_classes; })) { return false; }
    unit_classes_ = classes;
    std::vector<std::pair<class_decl*, std::vector<std::string_view>>> written;
    for (const auto& [name, cls] : *classes) { if (!cls->base_classes.empty()) { written.emplace_back(cls.get(), cls->base_classes); } }
    bool moved = true;
    for (size_t round = 0; moved && round <= written.size(); ++round) {   // a base may be named through a class whose own bases are not resolved yet
        moved = false;
        class_answers_.clear();
        for (const auto& [cls, bases] : written) {
            enclosing_class_ = symbolizer_->intern_with_view(class_around(std::string(cls->name))).second;
            for (size_t i = 0; i < bases.size(); ++i) {
                if (bases[i].find('<') != std::string_view::npos) { continue; }
                std::string named;
                for (size_t at = 0, cut; at != std::string_view::npos; at = cut == std::string_view::npos ? cut : cut + 2) {
                    cut = bases[i].find("::", at);
                    named = class_named(token(token_type::identifier, bases[i].substr(at, cut == std::string_view::npos ? cut : cut - at), cls->location), named);
                }
                moved = moved || named != cls->base_classes[i];
                cls->base_classes[i] = symbolizer_->intern_with_view(named).second;
            }
        }
    }
    enclosing_class_ = {};
    return true;
}

static void collect_nested_names(const std::vector<declaration_ptr>& a_declarations, std::unordered_set<std::string>& out) {
    for (const auto& d : a_declarations) {
        if (d && d->get_type() == node_type::class_decl) {
            for (const auto& type : static_cast<const class_decl&>(*d).nested_types) { out.emplace(type.name); }
        } else if (d && d->get_type() == node_type::namespace_decl) {
            collect_nested_names(static_cast<const namespace_decl&>(*d).declarations, out);
        }
    }
}

void parser::class_answers(const std::map<std::string, std::string>& answers, const std::vector<declaration_ptr>& unit, std::string_view enclosing) {
    program_nests_ = detail::engine_access::namespace_class_known(*engine_, "::");
    collect_nested_names(unit, nested_names_);
    if (answers.empty() && !program_nests_ && nested_names_.empty()) { return; }
    reads_an_instance_ = true;
    auto classes = std::make_shared<detail::program_class_map>();
    if (!nested_names_.empty()) { detail::collect_unit_classes(unit, *classes); }
    unit_classes_ = std::move(classes);
    class_answers_ = answers;
    enclosing_class_ = enclosing;
    for (const auto& [asked, answer] : answers) { if (names_a_class(answer)) { nested_names_.insert(asked.substr(asked.find('|') + 1)); } }
}

bool parser::nested_class_named(std::string_view name) {
    return type_parameter_generic(name).empty() && (nested_names_.count(std::string(name)) != 0 ||
           (program_nests_ && detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.insert("::" + std::string(name)).first)));
}

std::string parser::class_member(const std::string& cls, std::string_view name) {
    const auto [held, fresh] = class_answers_.try_emplace(cls + "|" + std::string(name));
    if (fresh) {
        held->second = detail::class_member(*unit_classes_, cls, name, [&](const std::string& beyond) {
            std::string answer = detail::engine_access::class_member(*engine_, beyond, name);
            namespace_queries_.insert(beyond + "|" + std::string(name) + "=" + answer);
            return answer;
        });
    }
    return held->second;
}

// The class whose body declares `cls`; empty for a class of a namespace or of the program
std::string parser::class_around(const std::string& cls) {
    const size_t cut = class_qualifier_cut(cls);
    if (cut == std::string::npos) { return {}; }
    const std::string around = cls.substr(0, cut);
    const std::string member = class_member(around, std::string_view(cls).substr(cut + 2));
    return names_a_class(member) && member.compare(1, std::string::npos, around) == 0 ? around : std::string();
}

// The full name of the class `member` (class_member's answer) names, reported where it is private and no class around the use reaches it
std::string parser::nested_class(const std::string& member, const token& name) {
    const std::string declarer = member.substr(1);
    if (member[0] == 'C' && !name.argument) {
        std::string cls(enclosing_class_);
        while (!cls.empty() && class_member(cls, ":" + declarer).empty()) { cls = class_around(cls); }
        if (cls.empty()) { report_error("Cannot access private member '" + std::string(name.lexeme) + "' of class '" + declarer + "'", name); }
    }
    return declarer + "::" + std::string(name.lexeme);
}

// The name, in full, of the type or the base `name` stands for, written after the one `past` names: a nested class goes by its bare
// name in the code of the classes around it and of those derived from them, and past the name of any of these
std::string parser::class_named(const token& name, const std::string& past) {
    if (const uint64_t type = past.empty() && !name.argument ? local_enum_named(get_symbol_id(name), true) : 0) { return std::string(symbolizer_->get_string(type)); }
    if (unit_classes_ && !name.argument && nested_class_named(name.lexeme)) {
        std::string member = past.empty() ? std::string() : class_member(past, name.lexeme);
        if (past.empty()) { for (std::string cls(enclosing_class_); !cls.empty() && member.empty(); cls = class_around(cls)) { member = class_member(cls, name.lexeme); } }
        if (names_a_class(member)) { return nested_class(member, name); }
    }
    return past.empty() ? std::string(name.lexeme) : past + "::" + std::string(name.lexeme);
}

// A bare name in a class's code, past the variables: what the class, then each class around it declares under it (C++). A nested class
// holds no object of the class around it, so only that one's classes and statics have a meaning there
checked_result<expression_ptr> parser::name_in_class(std::shared_ptr<identifier_expr> id, const token& name) {
    const bool declared_here = std::any_of(function_scope_stack_.begin(), function_scope_stack_.end(), [&](const function_scope& scope) { return scope.declares_function(id->symbol_id); }) ||
                               program_block_name(id->symbol_id) != nullptr;
    if (id->binding.global_qualified || names_variable(*id) || declared_here) { return expression_ptr(std::move(id)); }
    const bool past_lambda = around_ && around_->object != include_names::barrier::none;   // the lambda around the include runs in no scope of the class
    if (!past_lambda && !nested_class_named(id->name) && class_around(std::string(enclosing_class_)).empty()) { return expression_ptr(std::move(id)); }
    for (std::string cls(enclosing_class_); !cls.empty(); cls = class_around(cls)) {
        const std::string member = class_member(cls, id->name);
        if (member.empty()) { continue; }
        if (names_a_class(member)) {
            const auto [class_id, class_name] = symbolizer_->intern_with_view(nested_class(member, name));
            return expression_ptr(std::make_shared<identifier_expr>(id->location, class_name, class_id));
        }
        if (cls == enclosing_class_ && !(past_lambda && member[0] == 's')) {
            if (past_lambda) { check_object_around(name, id->name); }
            break;
        }
        if (member[0] == 's') {
            const auto [cls_id, cls_name] = symbolizer_->intern_with_view(cls);
            return expression_ptr(std::make_shared<member_expr>(id->location, std::make_shared<identifier_expr>(id->location, cls_name, cls_id), id->name, id->symbol_id, false, true));
        }
        report_error_at("'" + std::string(id->name) + "' is a " + (member[0] == 'f' ? "field" : "method") + " of class '" + cls + "': class '" + std::string(enclosing_class_) +
                        "' is declared in it but holds no " + cls + ", so name the object it belongs to", id->location);
        return make_error_code(parse_error_code::syntax_error);
    }
    return expression_ptr(std::move(id));
}

// What a class's body declared stands ahead of it, in the region it stands in
void parser::place_nested(std::vector<declaration_ptr>& nested, std::vector<declaration_ptr>& out, uint8_t check_mode) {
    for (auto& declared : nested) {
        declared->check_mode_attr = check_mode;
        out.push_back(std::move(declared));
    }
    nested.clear();
}

// a pass records each '<' site with the reading it took; the lookup answers every site over the
// pass's own declarations, and a reading that was not the answer's is fixed for a pass that parses the tokens again
checked_result<std::vector<declaration_ptr>> parser::parse() {
    using parsed = checked_result<std::vector<declaration_ptr>>;
    std::optional<parsed> result;
    result.emplace(parse_pass());
    const auto resolve = [&] { return resolve_nested_classes(*result ? result->value() : recovered_); };
    const auto parse_again = [&](const std::map<less_place, bool>& a_fixed) {
        bool moved = true;
        for (int pass = 0; moved && pass < 4; ++pass) {
            parser again(*tokens_, symbolizer_, engine_, registered_template_types_, filename_);
            again.source_ = source_;
            again.included_as_ = included_as_;
            again.around_ = around_;
            again.less_fixed_ = a_fixed;
            again.inherited_check_mode_ = inherited_check_mode_;
            again.namespace_queries_ = namespace_queries_;
            again.unit_classes_ = unit_classes_;
            again.nested_names_ = nested_names_;
            again.class_answers_ = class_answers_;
            again.program_nests_ = program_nests_;
            result.emplace(again.parse_pass());
            adopt_pass(again);
            moved = resolve();
        }
    };
    if (resolve()) { parse_again({}); }
    if (less_sites_.empty()) { return std::move(*result); }
    std::optional<parsed> first_failure;
    std::vector<parse_diagnostic> first_errors;
    std::vector<declaration_ptr> first_recovered;
    bool forced = false;   // a provisional parse failed: every site nothing declares compares
    for (int pass = 0; pass < 4; ++pass) {
        const bool parsed_whole = static_cast<bool>(*result);
        const std::vector<declaration_ptr>& unit = parsed_whole ? result->value() : recovered_;
        less_settled_ = forced || !less_may_be_provisional_ || (parsed_whole && !names_literal_unit(unit));
        less_answers_ = detail::engine_access::less_than_answers(*engine_, unit, less_queries_);
        const auto readings = [&](std::map<less_place, bool>& a_fixed) {
            bool moved = false;
            for (const less_site& site : less_sites_) {
                const bool want = detail::less_opens(less_answers_[site.query], less_settled_);
                a_fixed[site.at] = want;
                moved = moved || want != site.opens;
            }
            return moved;
        };
        std::map<less_place, bool> fixed;
        bool moved = readings(fixed);
        if (!moved && !parsed_whole && !less_settled_) {
            forced = true;
            less_settled_ = true;
            moved = readings(fixed);
        }
        if (!moved) { break; }
        if (!parsed_whole && !first_failure) {
            first_errors = errors_;
            first_recovered = recovered_;
            first_failure.emplace(std::move(*result));
        }
        parse_again(fixed);
    }
    if (!*result && forced && first_failure) {
        errors_ = std::move(first_errors);
        recovered_ = std::move(first_recovered);
        return std::move(*first_failure);
    }
    return std::move(*result);
}

checked_result<std::vector<declaration_ptr>> parser::parse_pass() {
    stack_.arm();
    less_in_pass_ = true;
    paren_close_.clear();
    std::vector<declaration_ptr> declarations;
    bool reload_hook_seen = false;
    if (around_) { stand_at_include(); }
    if (qualify_namespace_classes(*stream_, namespace_stream_)) { stream_ = &namespace_stream_; }
    if (apply_using_declarations(*stream_, using_stream_)) { stream_ = &using_stream_; }

    try {
        while (!is_at_end()) {
            const size_t errors_before = errors_.size();
            auto decl_result = declaration();

            if (!decl_result) {
                // an error that bypassed report_error still gets its diagnostic
                if (errors_.size() == errors_before && decl_result.error() != std::error_code()) {
                    report_error(format_error(decl_result, *symbolizer_), peek());
                }
                synchronize();
            } else {
                auto decl = std::move(decl_result.value());
                flush_generic_uses(declarations);
                if (decl && !splice_include(decl, declarations)) {
                    place_nested(nested_enums_, declarations, decl->check_mode_attr);
                    place_nested(nested_classes_, declarations, decl->check_mode_attr);
                    check_reload_hook(*decl, reload_hook_seen);
                    if (decl->get_type() == node_type::variable_decl) {
                        unit_variables_.insert(static_cast<const variable_decl&>(*decl).name_id);
                    } else if (decl->get_type() == node_type::destructuring_decl) {
                        for (const auto& name : static_cast<const destructuring_decl&>(*decl).names) { unit_variables_.insert(name.second); }
                    }
                    declarations.push_back(std::move(decl));
                }
            }
        }
    } catch (const detail::nesting_exhausted& e) {
        report_error_at(std::string(detail::k_nesting_too_deep_listing), e.location());
    }

    if (!errors_.empty()) {
        recovered_ = std::move(declarations);
        return failed_parse();
    }

    // a generic declared under the file's own [[warn_mode]] / [[strict_mode]] checks its instances under it, wherever they are made
    uint8_t file_mode = inherited_check_mode_;
    for (const auto& d : declarations) {
        if (!d || d->get_type() == node_type::generic_instance_decl) { continue; }
        if (d->check_mode_attr != check_mode_attr_none) { file_mode = d->check_mode_attr; }
        break;
    }
    if (file_mode != check_mode_attr_none) {
        for (detail::generic_definition* g : file_generics_) { if (g->check_mode == check_mode_attr_none) { g->check_mode = file_mode; } }
    }

    // Escape-mark + transient-read passes (shared with jaibite loads, which must
    // re-derive the parser-pass flags the serializer does not carry)
    try {
        if (detail::run_ast_marking_passes(declarations, symbolizer_, engine_)) { detail::engine_access::note_execute_elapsed_use(*engine_); }
    } catch (const detail::nesting_exhausted& e) {
        report_error_at(std::string(detail::k_nesting_too_deep_listing), e.location());
        return failed_parse();
    }

    // Mark the last expression declaration as an implicit return
    if (!declarations.empty()) {
        auto& last_decl = declarations.back();
        if (last_decl->get_type() == node_type::expression_decl) {
            static_cast<expression_decl*>(last_decl.get())->implicit_return = true;
        } else if (last_decl->get_type() == node_type::statement_decl) {
            auto* stmt_decl = static_cast<statement_decl*>(last_decl.get());
            // If the last declaration is a statement_decl containing a block,
            // mark the last expression in that block as implicit return
            if (stmt_decl->statement->get_type() == node_type::block_stmt) {
                auto* block = static_cast<block_stmt*>(stmt_decl->statement.get());
                if (!block->declarations.empty()) {
                    if (block->declarations.back()->get_type() == node_type::expression_decl) {
                        static_cast<expression_decl*>(block->declarations.back().get())->implicit_return = true;
                    }
                }
            }
            // If the last declaration is a statement_decl containing an expression_stmt,
            // mark it as implicit return by setting a flag on the statement_decl
            else if (stmt_decl->statement->get_type() == node_type::expression_stmt) {
                auto* expr_stmt = static_cast<expression_stmt*>(stmt_decl->statement.get());
                // We need to mark this expression statement as an implicit return
                // Since expression_stmt doesn't have implicit_return flag, we need to convert
                // this statement_decl to an expression_decl
                auto expr_decl = std::make_shared<expression_decl>(
                    expr_stmt->expression->location,
                    expr_stmt->expression
                );
                expr_decl->implicit_return = true;
                declarations.back() = expr_decl;
            }
        }
    }

    return declarations;
}

// Error handling - logs error to errors_ vector for later reporting
void parser::report_error(const std::string& message, const token& token) {
    report_error_at(message, token.location);
}

void parser::report_error_at(const std::string& message, const source_location& at) {
    if (errors_.size() >= foreign_stop_) { return; }   // what follows a foreign construct is the construct's own text, not more errors
    errors_.push_back({at, message});
}

std::vector<std::string> parser::get_errors() const {
    std::vector<std::string> result;
    result.reserve(errors_.size());
    for (const auto& e : errors_) { result.push_back(e.at.to_string() + ": " + e.message); }
    return result;
}

std::vector<parser::issue> parser::issues() const {
    std::vector<issue> result;
    result.reserve(errors_.size());
    for (const auto& e : errors_) { result.push_back({e.at, e.message}); }
    return result;
}

// The static listing's shape (check_report::format): each error at its file, line and column, then, for the parsed text's own
// file, the line with a caret under the column
checked_result<std::vector<declaration_ptr>> parser::failed_parse() {
    const std::string& own_file = stream_->empty() ? filename_ : stream_->front().location.filename;
    std::string listing = "parse failed:";
    for (const auto& e : errors_) {
        check_report one;
        one.diagnostics.push_back({check_diagnostic::level::error, e.at.line, e.at.column, e.message});
        listing += '\n';
        listing += one.format(e.at.filename == own_file ? source_ : std::string_view{}, e.at.filename);
        if (listing.back() == '\n') { listing.pop_back(); }
    }
    return checked_result<std::vector<declaration_ptr>>(make_error_code(parse_error_code::syntax_error), "{0}", symbolizer_->intern(listing));
}

void parser::synchronize() {
    advance();
    
    while (!is_at_end()) {
        if (previous().type == token_type::semicolon) return;
        
        switch (peek().type) {
            case token_type::class_keyword:
            case token_type::extern_keyword:
            case token_type::inline_keyword:
            case token_type::auto_keyword:
            case token_type::var_keyword:
            case token_type::int_keyword:
            case token_type::float_keyword:
            case token_type::string_keyword:
            case token_type::bool_keyword:
            case token_type::char_keyword:
            case token_type::void_keyword:
            case token_type::if_keyword:
            case token_type::while_keyword:
            case token_type::for_keyword:
            case token_type::return_keyword:
            case token_type::try_keyword:
                return;
            default:
                advance();
        }
    }
}

namespace {
    bool is_type_keyword_token(token_type type) {
        switch (type) {
            case token_type::auto_keyword:
            case token_type::var_keyword:
            case token_type::int_keyword:
            case token_type::float_keyword:
            case token_type::string_keyword:
            case token_type::bool_keyword:
            case token_type::char_keyword:
            case token_type::void_keyword:
            case token_type::function_keyword:
            case token_type::array_keyword:
            case token_type::map_keyword:
            case token_type::weak_ptr_keyword:
            case token_type::shared_ptr_keyword:
                return true;
            default:
                return false;
        }
    }

    // A reserved word is a name where a qualifier or a member declaration makes it one: after '.', '?.', '->' or '::', and as
    // the declared name of a class member, a namespace member or an enum value; bare, it stays the keyword
    bool is_keyword_word(token_type type) {
        return (type >= token_type::bool_keyword && type <= token_type::extern_keyword) || type == token_type::inline_keyword;
    }

    // this and super name the receiver and its base, so neither is declared as a member
    bool is_declarable_keyword_name(token_type type) {
        return is_keyword_word(type) && type != token_type::this_keyword && type != token_type::super_keyword;
    }

    // a keyword as a member declaration's name: followed by '(' (a method), '=' or ';' (a field)
    bool keyword_member_name_at(const std::vector<token>& stream, size_t index) {
        if (index + 1 >= stream.size() || !is_declarable_keyword_name(stream[index].type)) { return false; }
        const token_type next = stream[index + 1].type;
        return next == token_type::left_paren || next == token_type::equal || next == token_type::semicolon;
    }

    std::string type_keyword_name_message(std::string_view lexeme, const char* what) {
        std::string name(lexeme);
        return "'" + name + "' is a type keyword and cannot be used as a " + std::string(what) +
               " name - rename it (e.g. '" + name + "name')";
    }

    // The one-token keys a `{ key:` where a statement starts is recognized by (parser::json_map_ahead)
    bool is_json_map_key_token(token_type type) {
        switch (type) {
            case token_type::identifier:
            case token_type::string_literal:
            case token_type::integer_literal:
            case token_type::float_literal:
            case token_type::char_literal:
            case token_type::true_keyword:
            case token_type::false_keyword:
                return true;
            default:
                return false;
        }
    }
}

void parser::report_expected_name(const std::string& expected_message, const char* what) {
    if (std::string_view(what) == "member" && (check(token_type::this_keyword) || check(token_type::super_keyword))) {
        report_error("'" + std::string(check(token_type::this_keyword) ? "this" : "super") + "' is " +
                     (check(token_type::this_keyword) ? "the receiver" : "the base class") + " and cannot be used as a " + what + " name", peek());
    } else if (is_type_keyword_token(peek().type)) {
        report_error(type_keyword_name_message(peek().lexeme, what), peek());
    } else {
        report_error(expected_message, peek());
    }
}

checked_result<token> parser::consume_name(const std::string& expected_message, const char* what) {
    if (check(token_type::identifier) && reject_using_name(peek(), what)) {
        return make_error_code(parse_error_code::syntax_error);
    }
    if (!check(token_type::identifier) && is_type_keyword_token(peek().type)) {
        return consume(token_type::identifier, type_keyword_name_message(peek().lexeme, what));
    }
    return consume(token_type::identifier, expected_message);
}

void parser::synchronize_class_member(size_t class_open_index) {
    // Brace-aware recovery for the class-member loop: plain synchronize() stops at the
    // first ';' INSIDE an aborted method body, so the member loop resumed mid-body,
    // mistook the method's '}' for the class's, and leaked every later member to top
    // level (spurious errors miles downstream). Re-derive the brace depth from the token
    // array (immune to lookahead/pushback), then skip to the next member boundary at
    // class-body level - or stop AT the class's own '}' so the loop closes the class
    // where it really ends.
    int depth = 1;
    for (size_t i = class_open_index + 1; i < current_ && i < stream_->size(); ++i) {
        if ((*stream_)[i].type == token_type::left_brace) { ++depth; }
        else if ((*stream_)[i].type == token_type::right_brace) { --depth; }
    }
    if (depth <= 0) {   // the member read past the class's own '}': no member boundary is left, and a recovery reads on
        synchronize();
        return;
    }
    const size_t entry = current_;
    while (!is_at_end()) {
        if (depth == 1) {
            if (check(token_type::right_brace)) { return; }
            if (current_ > entry &&
                (previous().type == token_type::semicolon || previous().type == token_type::right_brace)) {
                return;
            }
        }
        const token& consumed = advance();
        if (consumed.type == token_type::left_brace) { ++depth; }
        else if (consumed.type == token_type::right_brace) { --depth; }
    }
}

// token access returns references: a token copy copies its strings
const token& parser::peek() const {
    if (pushed_back_token_.has_value()) {
        return pushed_back_token_.value();
    }
    return (*stream_)[current_];
}

const token& parser::previous() const {
    return (*stream_)[current_ - 1];
}

const token& parser::advance() {
    if (pushed_back_token_.has_value()) {
        // Move pushed_back token to last_advanced_ so we can return a reference
        last_advanced_ = std::move(pushed_back_token_.value());
        pushed_back_token_.reset();
        return last_advanced_;
    }
    if (!is_at_end()) current_++;
    return previous();
}

bool parser::is_at_end() const {
    return peek().type == token_type::eof;
}

bool parser::check(token_type type) const {
    if (is_at_end()) return false;
    return peek().type == type;
}

bool parser::match(token_type type) {
    if (check(type)) {
        advance();
        return true;
    }
    return false;
}

bool parser::match(std::initializer_list<token_type> types) {
    for (token_type type : types) {
        if (check(type)) {
            advance();
            return true;
        }
    }
    return false;
}

checked_result<token> parser::consume(token_type type, std::string_view message) {
    if (check(type)) return advance();
    return expected_token(message);
}

checked_result<void> parser::expect(token_type type, std::string_view message) {
    if (!check(type)) [[unlikely]] { return expected_token(message); }
    advance();
    return {};
}

JAI_NOINLINE error_propagator parser::expected_token(std::string_view message) {
    report_error(std::string(message), peek());
    return {make_error_code(parse_error_code::syntax_error), "expected token: {0}", symbolizer_->intern(message)};
}

// Primary expressions: the productions that nest first, each in its own frame, so a level of nesting holds none of the others' locals
checked_result<expression_ptr> parser::primary() {
    switch (peek().type) {
        case token_type::left_brace:
            if (looks_like_map_literal()) { return parse_map_literal(); }
            break;
        case token_type::left_paren:
            if (arrow_function_ahead()) { return arrow_function_expression(); }
            advance();
            return parenthesized();
        case token_type::left_bracket:
            advance();
            return bracket_expression();
        case token_type::cast_keyword:
            advance();
            return cast_expression();
        case token_type::identifier:
            if (arrow_function_ahead()) { return arrow_function_expression(); }
            break;
        case token_type::function_keyword:
            if (current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::left_paren) {
                advance();
                return anonymous_function_expression();
            }
            break;
        default:
            break;
    }
    return primary_rest();
}

JAI_NOINLINE checked_result<expression_ptr> parser::primary_rest() {
    // Lexer errors travel as error tokens carrying the message in the lexeme
    // (e.g. template-string format specs rejected at lex time). Surface that
    // message instead of a generic "expected expression".
    if (check(token_type::error)) {
        report_error(std::string(peek().lexeme), peek());
        advance();
        return make_error_code(parse_error_code::syntax_error);
    }

    if (check(token_type::left_brace) && current_ + 2 < stream_->size()) {
        const token& after_key = (*stream_)[current_ + 2];
        const bool listed = after_key.type == token_type::comma || after_key.type == token_type::right_brace;
        if (listed) {
            report_foreign(detail::foreign_word::brace_array, peek());
            return make_error_code(parse_error_code::syntax_error);
        }
        if ((*stream_)[current_ + 1].type == token_type::string_literal) {
            report_error("expected ':' after the map key", after_key);
            return make_error_code(parse_error_code::syntax_error);
        }
    }

    if (arrow_function_ahead()) {
        return arrow_function_expression();
    }
    if (std_qualifier_ahead()) {
        stop_at_foreign(detail::foreign_word::std_namespace, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (check(token_type::identifier) && peek().lexeme == "const_cast" && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::less) {
        report_foreign(detail::foreign_word::const_cast_call, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (check(token_type::const_keyword)) {
        report_foreign(detail::foreign_word::const_misplaced, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (check(token_type::function_keyword) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::star) {
        report_foreign(detail::foreign_word::generator_function, peek());
        return make_error_code(parse_error_code::syntax_error);
    }

    // Anonymous function expression: `function (params) {...}` (a [&] lambda, the JavaScript closure).
    // `function name...` never reaches here (declaration() routes it first).
    if (check(token_type::function_keyword) &&
        current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::left_paren) {
        advance(); // consume 'function'
        return anonymous_function_expression();
    }

    // Literals
    if (match(token_type::true_keyword)) {
        script_value val(script_value::ast_literal_tag{}, true);
        return std::make_shared<literal_expr>(previous().location, val);
    }

    if (match(token_type::false_keyword)) {
        script_value val(script_value::ast_literal_tag{}, false);
        return std::make_shared<literal_expr>(previous().location, val);
    }

    if (match(token_type::null_keyword)) {
        script_value val(script_value::ast_literal_tag{}, std::monostate{});
        return std::make_shared<literal_expr>(previous().location, val);
    }

    if (match(token_type::integer_literal)) {
        token token = previous();
        script_value val(script_value::ast_literal_tag{}, token.int_value);
        return std::make_shared<literal_expr>(token.location, val);
    }

    if (match(token_type::float_literal)) {
        token token = previous();
        script_value val(script_value::ast_literal_tag{}, token.float_value);
        return std::make_shared<literal_expr>(token.location, val);
    }

    if (match(token_type::string_literal)) {
        token token = previous();
        script_value val(script_value::ast_literal_tag{}, token.string_value);
        return std::make_shared<literal_expr>(token.location, val);
    }

    if (match(token_type::char_literal)) {
        token token = previous();
        script_value val(script_value::ast_literal_tag{}, token.char_value);
        return std::make_shared<literal_expr>(token.location, val);
    }

    // Keywords
    if (!template_barriers_.empty() && (check(token_type::this_keyword) || check(token_type::super_keyword))) {
        report_error("a template sees only the names passed to it and the program's names; '" + std::string(check(token_type::this_keyword) ? "this" : "super") +
                     "' is not one of them (pass a local instead)", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (match(token_type::this_keyword)) {
		check_instance_capture(previous());
        return std::make_shared<this_expr>(previous().location);
    }

    if (match(token_type::super_keyword)) {
		check_instance_capture(previous());
        // super:: must be followed by a method name
        token superToken = previous();
        if (superToken.lexeme != "super::") {
            report_error(check(token_type::left_paren)
                ? "super(...) constructs the base only in a constructor's initializer list (: super(args)); call a base method with super::name(args)"
                : "a base class method is called with super::name(args), not super.name", superToken);
            return make_error_code(parse_error_code::syntax_error);
        }
        JAISCRIPT_TRY_ASSIGN(token methodName, is_keyword_word(peek().type) ? checked_result<token>(advance())
                                                                            : consume(token_type::identifier, "expected method name after 'super::'"));

        // Create a member access on super
        auto superExpr = std::make_shared<super_expr>(superToken.location);
        uint64_t member_id = get_symbol_id(methodName);
        return std::make_shared<member_expr>(methodName.location, superExpr, methodName.lexeme, member_id, false);
    }

    // include in expression position: evaluates to the included file's result value
    // (var cfg = include "config.jai"). Statement-position include is claimed earlier
    // by declaration(), so statement semantics are unchanged. Same three path forms as
    // the directive: "path", <path>, (expr).
    if (match(token_type::include_keyword)) {
        ++includes_;
        token includeToken = previous();
        if (match(token_type::left_paren)) {
            JAISCRIPT_TRY_ASSIGN(expression_ptr path_expr, expression());
            JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after include expression"));
            return std::make_shared<include_expr>(includeToken.location, path_expr);
        }
        JAISCRIPT_TRY_ASSIGN(std::string path, include_literal_path());
        return std::make_shared<include_expr>(includeToken.location, path);
    }

    if (template_call_ahead()) {
        if (peek().lexeme == "template") { return template_call(); }
        return untrusted_template_call(peek().lexeme == "untrusted_template_text");
    }

    // import(...) in expression position: true when a module (re)ran (`if (import(MODULES)) { ... }`)
    if (check(token_type::import_keyword) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::left_paren) {
        advance();
        const source_location at = previous().location;
        advance();
        return import_call(at);
    }

    // new T(args) / new T{args}: pure sugar for shared_ptr<T>(args) construction —
    // the same new_expr the shared_ptr<T>(...) spelling produces (idempotent when T
    // is already shared_ptr<...>)
    // make_shared<T>(args) is the same expression as new T(args); bare make_shared stays an ordinary name
    const bool make_shared_spelling = check(token_type::identifier) && peek().lexeme == "make_shared" &&
        current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::less;
    if (make_shared_spelling || match(token_type::new_keyword)) { return new_expression(make_shared_spelling); }
    // dynamic_cast<T>(e) and dynamic_cast<T&>(e); the word alone stays an ordinary name, as C++'s dynamic_pointer_cast does
    if (check(token_type::identifier) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::less) {
        if (peek().lexeme == "dynamic_cast") { return dynamic_cast_expression(); }
        if (peek().lexeme == "dynamic_pointer_cast") {
            report_foreign(detail::foreign_word::dynamic_pointer_cast_call, peek());
            return make_error_code(parse_error_code::syntax_error);
        }
    }

    // A math type (one fused token, lexer.cpp) in expression position is the static member math::K the math::
    // intrinsics resolve, so math::vec3(1, 2, 3) calls the constructor intrinsic
    if (check(token_type::identifier) && math_type_from_name(peek().lexeme) != script_value_type::jai_null_type) {
        token typeToken = advance();
        auto [math_id, math_view] = symbolizer_->intern_with_view("math");
        auto math_ident = std::make_shared<identifier_expr>(typeToken.location, math_view, math_id);
        bind_name(*math_ident);
        auto [kind_id, kind_view] = symbolizer_->intern_with_view(typeToken.lexeme.substr(6));
        return std::make_shared<member_expr>(typeToken.location, math_ident, kind_view, kind_id, false, true);
    }

    // Global-qualified identifier (C++ ::name): reach a global deliberately shadowed by
    // a class member. The identifier resolves GLOBAL-ENV-ONLY; the ordinary postfix loop
    // then applies, so ::f(1), ::hp = 5, and ::arr[i] compose naturally. Only the
    // prefix form is consumed here - infix :: (Class::member, ns::fn) parses postfix.
    if (check(token_type::colon_colon) && current_ + 1 < stream_->size() &&
        (*stream_)[current_ + 1].type == token_type::identifier) {
        advance();   // '::'
        token identToken = advance();
        auto id_expr = std::make_shared<identifier_expr>(identToken.location, identToken.lexeme, get_symbol_id(identToken));
        id_expr->binding.global_qualified = true;
        return id_expr;
    }

    // Check if a keyword is being used as a namespace identifier (e.g., string::length)
    // This must come before identifier handling
    if (is_keyword_word(peek().type)) {
        // Check if this token is followed by ::
        size_t lookAhead = current_ + 1;
        if (lookAhead < stream_->size() && (*stream_)[lookAhead].type == token_type::colon_colon) {
            // This is a keyword being used as a namespace name
            token nameToken = advance();
            auto id_expr = std::make_shared<identifier_expr>(nameToken.location, nameToken.lexeme, get_symbol_id(nameToken));
            resolve_name(*id_expr);
            return id_expr;
        }
    }

    // Identifiers (including potential template constructors)
    if (match(token_type::identifier)) { return identifier_expression(); }

    // Check for type constructors (array<int>(), map<string, int>(), etc.)
    if (check(token_type::array_keyword) || check(token_type::map_keyword) ||
        check(token_type::weak_ptr_keyword) || check(token_type::shared_ptr_keyword) ||
        check(token_type::int_keyword) || check(token_type::float_keyword) ||
        check(token_type::string_keyword) || check(token_type::bool_keyword) || check(token_type::char_keyword)) {
        if (auto constructed = type_constructor_expression()) { return std::move(*constructed); }
    }
    
    // Super keyword
    if (match(token_type::super_keyword)) {
        return std::make_shared<super_expr>(previous().location);
    }

    // Regular identifier (variable name)
    if (match(token_type::identifier)) {
        token name = previous();
        auto id_expr = std::make_shared<identifier_expr>(name.location, name.lexeme, get_symbol_id(name));
        resolve_name(*id_expr);
        return id_expr;
    }

    if (check(token_type::template_text)) { return braceless_template_text(); }
    report_error("expected expression", peek());
    return make_error_code(parse_error_code::syntax_error);
}

bool parser::template_call_ahead() const {
    if (!check(token_type::identifier) || current_ + 1 >= stream_->size() || (*stream_)[current_ + 1].type != token_type::left_paren) { return false; }
    const std::string_view word = peek().lexeme;
    return word == "template" || word == "untrusted_template" || word == "untrusted_template_text";
}

// A name the innermost barriers do not admit: neither declared in the template's own scopes nor passed through every barrier
// between the use and its declaration. An untrusted barrier admits its own names and ends the walk.
bool parser::template_hides(uint64_t symbol_id) const {
    size_t top = function_scope_stack_.size();
    for (size_t b = template_barriers_.size(); b-- > 0;) {
        const template_barrier& barrier = template_barriers_[b];
        for (size_t i = barrier.scope_count; i < top; ++i) {
            if (function_scope_stack_[i].declares(symbol_id)) { return false; }
        }
        if (std::find(barrier.names.begin(), barrier.names.end(), symbol_id) == barrier.names.end()) { return true; }
        if (barrier.untrusted) { return false; }
        top = barrier.scope_count;
    }
    return false;
}

// A use of a name: its slot, or, in a template body that does not see the enclosing name, the program's name (::name). A
// trusted template's raw is its builtin.
void parser::resolve_name(identifier_expr& id) {
    if (!template_barriers_.empty() && template_hides(id.symbol_id)) {
        if (id.name == "raw" && !template_barriers_.back().untrusted) {
            auto [raw_id, raw_view] = symbolizer_->intern_with_view(detail::template_library::k_raw);
            id.name = raw_view;
            id.symbol_id = raw_id;
        }
        id.binding.global_qualified = true;
        id.binding.slot_index = SIZE_MAX;
        return;
    }
    if (!previous().argument) { read_local_enum(id, check(token_type::colon_colon)); }   // a type argument means what it did where it was written
    if (default_argument_ && !check(token_type::colon_colon)) { check_default_argument_name(id.symbol_id); }
    bind_name(id);
}

// C++ [dcl.fct.default]: a default argument names no parameter, no capture and no local of a function or a block around it. A static local
// has storage of its own, which the lambdas between hold by reference as they do for a body's use
void parser::check_default_argument_name(uint64_t symbol_id) {
    const auto refuse = [&](const std::string& kind, const char* rule) {
        report_error("default value of '" + default_argument_->parameters.back().name + "' names " + kind + " '" +
                     std::string(symbolizer_->get_string(symbol_id)) + "': a default cannot read " + rule, previous());
    };
    const auto named = [symbol_id](const auto& declared) { return declared.symbol_id == symbol_id; };
    std::vector<lambda_expr*> between;   // from the use out to the declaration; null: a function, which captures nothing
    size_t at = function_scope_stack_.size();
    for (const default_argument* from = default_argument_;; from = from->outer) {
        for (; at > (from ? from->scopes : 0); --at) {
            const function_scope& scope = function_scope_stack_[at - 1];
            const auto found = scope.symbol_to_slot.find(symbol_id);
            const bool function = scope.declares_function(symbol_id);
            if (found == scope.symbol_to_slot.end() && !function) { between.push_back(scope.owner); continue; }
            if (from == default_argument_) { return; }   // the default's own
            if (function) { return refuse("local function", "a local of the surrounding function"); }
            if (std::find(scope.static_slots.begin(), scope.static_slots.end(), found->second) == scope.static_slots.end() ||
                std::find(between.begin(), between.end(), nullptr) != between.end()) {
                return refuse("local", "a local of the surrounding function");
            }
            for (lambda_expr* lambda : between) {
                if (std::any_of(lambda->captures.begin(), lambda->captures.end(), named)) { continue; }
                lambda_expr::capture held(symbolizer_->get_string(symbol_id), true);
                held.symbol_id = symbol_id;
                held.outer_slot = lambda == between.back() ? found->second : SIZE_MAX;
                lambda->captures.push_back(std::move(held));
            }
            return;
        }
        if (!from) {
            if (const auto* declared = program_block_name(symbol_id)) { refuse(declared->variable ? "local" : "local function", "a local of the surrounding function"); }
            return;
        }
        if (std::any_of(from->parameters.begin(), from->parameters.end(), named)) { return refuse("parameter", "a parameter"); }
        if (from->owner && std::any_of(from->owner->captures.begin(), from->owner->captures.end(), [&](const auto& c) { return named(c) && c.initializer; })) {
            return refuse("capture", "a capture");
        }
        between.push_back(from->owner);
    }
}

expression_ptr parser::template_builtin(std::string_view name, const source_location& at, std::vector<expression_ptr> arguments) {
    auto [id, view] = symbolizer_->intern_with_view(name);
    auto callee = std::make_shared<identifier_expr>(at, view, id);
    callee->binding.global_qualified = true;
    return std::make_shared<call_expr>(at, std::move(callee), std::move(arguments));
}

// A template's text parsed here, under `barrier`: its tokens replace the stream until the body ends
checked_result<expression_ptr> parser::template_text_body(const std::string& content, const std::string& file, template_barrier barrier) {
    if (lexer::template_has_code_lines(content)) { return template_code_body(content, file, std::move(barrier)); }
    detail::load_phase_scope reporting(engine_ ? detail::engine_access::load_report_collector(*engine_) : nullptr, file, load_phase::template_compile);
    lexer lex(content, symbolizer_, file);
    const std::vector<token> tokens = lex.tokenize_template(symbolizer_->intern(detail::template_library::k_joiner), symbolizer_->intern(detail::template_library::k_splice));
    const std::vector<token>* saved_stream = stream_;
    const size_t saved_current = current_;
    const std::optional<token> saved_pushed_back = pushed_back_token_;
    stream_ = &tokens; current_ = 0; pushed_back_token_.reset();
    template_barriers_.push_back(std::move(barrier));
    const size_t errors_before = errors_.size();
    auto body = expression();
    if (body && !is_at_end()) {
        report_error("unexpected text after the template body", peek());
    }
    template_barriers_.pop_back();
    stream_ = saved_stream; current_ = saved_current; pushed_back_token_ = saved_pushed_back;
    paren_close_.erase(&tokens);
    if (!body) {
        if (errors_.size() == errors_before) { report_error_at(format_error(body, *symbolizer_), source_location{file, 1, 1}); }
        return body.error_value();
    }
    if (errors_.size() != errors_before) { return make_error_code(parse_error_code::syntax_error); }
    return body;
}

// A template with code lines: an immediately called [](const auto& name, ...) -> web::html, each passed name its parameter under
// its own spelling (the checker types it from its argument), whose body declares the text buffer, runs the template's statements
// and returns the buffer. An untrusted template's takes no parameter: args is its render's own.
JAI_NOINLINE checked_result<expression_ptr> parser::template_code_body(const std::string& content, const std::string& file, template_barrier barrier) {
    detail::load_phase_scope reporting(engine_ ? detail::engine_access::load_report_collector(*engine_) : nullptr, file, load_phase::template_compile);
    const auto [buffer_id, buffer_name] = hidden_name("template_text");
    const uint64_t finish_id = symbolizer_->intern(detail::template_library::k_raw);
    lexer lex(content, symbolizer_, file);
    std::vector<token> body = lex.tokenize_template_code({symbolizer_->intern(detail::template_library::k_splice),
                                                           symbolizer_->intern(detail::template_library::k_text), buffer_id, finish_id});
    const source_location at{file, 1, 1};
    std::vector<token> tokens;
    tokens.reserve(body.size() + 8 * barrier.names.size() + 24);
    auto synth = [&](token_type a_type, std::string_view a_text) { tokens.push_back(token(a_type, symbolizer_->intern_with_view(a_text).second, at)); };
    auto name = [&](uint64_t a_id) { tokens.push_back(token(token_type::identifier, symbolizer_->get_string(a_id), a_id, at)); };
    const std::vector<uint64_t> parameters = barrier.untrusted ? std::vector<uint64_t>{} : barrier.names;
    synth(token_type::left_bracket, "[");
    synth(token_type::right_bracket, "]");
    synth(token_type::left_paren, "(");
    for (size_t i = 0; i < parameters.size(); ++i) {
        if (i != 0) { synth(token_type::comma, ","); }
        synth(token_type::const_keyword, "const");
        synth(token_type::auto_keyword, "auto");
        synth(token_type::ampersand, "&");
        name(parameters[i]);
    }
    synth(token_type::right_paren, ")");
    synth(token_type::arrow, "->");
    tokens.push_back(token(token_type::identifier, symbolizer_->intern_with_view("web").second, symbolizer_->intern("web"), at));
    synth(token_type::colon_colon, "::");
    tokens.push_back(token(token_type::identifier, symbolizer_->intern_with_view("html").second, symbolizer_->intern("html"), at));
    synth(token_type::left_brace, "{");
    synth(token_type::string_keyword, "string");
    name(buffer_id);
    synth(token_type::equal, "=");
    tokens.push_back(token(token_type::string_literal, symbolizer_->intern_with_view("").second, at));
    synth(token_type::semicolon, ";");
    for (size_t i = 0; i + 1 < body.size(); ++i) { tokens.push_back(std::move(body[i])); }
    if (!body.empty() && body.back().type != token_type::eof) { tokens.push_back(std::move(body.back())); }
    synth(token_type::return_keyword, "return");
    name(finish_id);
    synth(token_type::left_paren, "(");
    name(buffer_id);
    synth(token_type::right_paren, ")");
    synth(token_type::semicolon, ";");
    synth(token_type::right_brace, "}");
    synth(token_type::left_paren, "(");
    for (size_t i = 0; i < parameters.size(); ++i) {
        if (i != 0) { synth(token_type::comma, ","); }
        name(parameters[i]);
    }
    synth(token_type::right_paren, ")");
    tokens.push_back(token(token_type::eof, std::string_view(), at));

    struct restore {   // a nesting error unwinds through here: the stream and the barriers are the caller's again
        parser& p;
        const std::vector<token>* stream;
        size_t current;
        std::optional<token> pushed_back;
        size_t barriers;
        ~restore() {
            p.stream_ = stream; p.current_ = current; p.pushed_back_token_ = pushed_back;
            p.template_barriers_.resize(barriers);
        }
    } restored{*this, stream_, current_, pushed_back_token_, template_barriers_.size()};
    stream_ = &tokens; current_ = 0; pushed_back_token_.reset();
    template_barriers_.push_back(std::move(barrier));
    const size_t errors_before = errors_.size();
    auto result = expression();
    if (result && !is_at_end()) { report_error("unexpected text after the template body", peek()); }
    paren_close_.erase(&tokens);
    if (!result) {
        if (errors_.size() == errors_before) { report_error_at(format_error(result, *symbolizer_), at); }
        return result.error_value();
    }
    if (errors_.size() != errors_before) { return make_error_code(parse_error_code::syntax_error); }
    return result;
}

// A run of a code template's text writes the buffer of the function it stands in: the template's own or a web::html function's
JAI_NOINLINE bool parser::template_text_owned() {
    const token marker = advance();
    const uint64_t buffer = peek().symbol_id;
    if (!function_scope_stack_.empty() && function_scope_stack_.back().symbol_to_slot.count(buffer)) { return true; }
    report_error("template text inside a function whose result is not web::html: declare it web::html name(...) to give it text", marker);
    return false;
}

JAI_NOINLINE checked_result<declaration_ptr> parser::template_text_declaration() {
    if (!template_text_owned()) { return make_error_code(parse_error_code::syntax_error); }
    return statement_declaration();
}

// A code template's text right after a braceless if, else, for or while: the statement a text run makes needs a block
JAI_NOINLINE checked_result<expression_ptr> parser::braceless_template_text() {
    report_error("template text after a $ line's if, else, for or while needs braces: write $ if (...) { and close it with $ }", peek());
    return make_error_code(parse_error_code::syntax_error);
}

// template(path, a, b, ...): a literal path renders here, in the caller, seeing a, b, ... by name and the program; any other
// path, or a file that is already being expanded (a template rendering itself), renders through template#dynamic
JAI_NOINLINE checked_result<expression_ptr> parser::template_call() {
    const token name = advance();
    advance();   // '('
    const source_location at = name.location;
    if (check(token_type::right_paren)) {
        report_error("template() takes a path, then the names the template sees", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(expression_ptr path, expression());
    std::vector<token> names;
    size_t position = 1;
    bool named = true;
    while (match(token_type::comma)) {
        ++position;
        const bool plain = check(token_type::identifier) && current_ + 1 < stream_->size() &&
            ((*stream_)[current_ + 1].type == token_type::comma || (*stream_)[current_ + 1].type == token_type::right_paren);
        if (plain) {
            const token& n = advance();
            for (const token& earlier : names) {
                if (earlier.lexeme == n.lexeme) { report_error("template() names '" + std::string(n.lexeme) + "' twice", n); named = false; }
            }
            names.push_back(n);
            continue;
        }
        const token bad = peek();
        JAISCRIPT_TRY(expression());
        report_error("template() argument " + std::to_string(position) +
                     " is not a plain variable name: the template sees each argument by its name, so name the value first (auto entry = rows[0];) and pass the name", bad);
        named = false;
    }
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after template arguments"));
    auto reported = [&]() -> checked_result<expression_ptr> {   // the error is listed; the parse goes on past the call
        return expression_ptr(std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, std::monostate{})));
    };
    if (!named) { return reported(); }

    std::vector<expression_ptr> passed;
    std::string spelled;
    template_barrier barrier;
    barrier.scope_count = function_scope_stack_.size();
    for (const token& n : names) {
        auto id = std::make_shared<identifier_expr>(n.location, n.lexeme, get_symbol_id(n));
        resolve_name(*id);
        barrier.names.push_back(symbolizer_->intern(enum_decl::written_name(id->name)));
        if (!spelled.empty()) { spelled += ','; }
        spelled += n.lexeme;
        passed.push_back(std::move(id));
    }
    auto literal_text = [&](const std::string& text) {
        return std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, text));
    };
    auto dynamic = [&](expression_ptr path_value) -> expression_ptr {
        std::vector<expression_ptr> load;
        load.push_back(std::move(path_value));
        load.push_back(literal_text(spelled));
        load.push_back(literal_text(at.filename));
        return std::make_shared<call_expr>(at, template_builtin(detail::template_library::k_dynamic, at, std::move(load)), std::move(passed));
    };
    const bool literal = path->get_type() == node_type::literal_expr &&
        static_cast<literal_expr*>(path.get())->value.raw_storage_index() == script_value::TYPEID_STRING;
    if (!literal) { return dynamic(std::move(path)); }
    const std::string spelled_path(static_cast<literal_expr*>(path.get())->value.unchecked_as_string());
    if (!engine_->is_enabled(permissions::filesystem)) { return dynamic(std::move(path)); }   // the render raises the permission error, as include does
    auto resolved = resolve_include_path(spelled_path, engine_, at.filename);
    if (!resolved) {
        report_error("template file '" + spelled_path + "' not found", name);
        return reported();
    }
    if (std::find(template_chain_.begin(), template_chain_.end(), resolved.value()) != template_chain_.end() || template_chain_.size() >= 32) {
        return dynamic(literal_text(resolved.value()));
    }
    std::string content;
    if (!load_spliced(resolved.value(), content)) {
        report_error(unsettled_file_ == resolved.value() ? detail::unsettled_source_text(resolved.value()) : "template file '" + spelled_path + "' cannot be read", name);
        return reported();
    }
    template_chain_.push_back(resolved.value());
    auto body = template_text_body(content, resolved.value(), std::move(barrier));
    template_chain_.pop_back();
    if (!body) { return reported(); }
    return body;
}

// untrusted_template(path, map) / untrusted_template_text(text, map): a literal source is checked here against the untrusted rules, and
// the call renders its text (kept in the call, so the program runs the version it loaded) through template#untrusted
JAI_NOINLINE checked_result<expression_ptr> parser::untrusted_template_call(bool text_form) {
    const token name = advance();
    advance();   // '('
    const source_location at = name.location;
    const std::string spelling = text_form ? "untrusted_template_text(text, map)" : "untrusted_template(path, map)";
    std::vector<expression_ptr> arguments;
    if (!check(token_type::right_paren)) {
        do {
            JAISCRIPT_TRY_ASSIGN(expression_ptr arg, expression());
            arguments.push_back(std::move(arg));
        } while (match(token_type::comma));
    }
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after " + spelling.substr(0, spelling.find('(')) + " arguments"));
    auto reported = [&]() -> checked_result<expression_ptr> {   // the error is listed; the parse goes on past the call
        return expression_ptr(std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, std::monostate{})));
    };
    if (arguments.size() != 2) {
        report_error(spelling + " takes 2 arguments, got " + std::to_string(arguments.size()), name);
        return reported();
    }
    auto literal_text = [&](const std::string& text) {
        return std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, text));
    };
    const bool literal = arguments[0]->get_type() == node_type::literal_expr &&
        static_cast<literal_expr*>(arguments[0].get())->value.raw_storage_index() == script_value::TYPEID_STRING;
    std::vector<expression_ptr> call;
    if (!literal) {
        call.push_back(std::move(arguments[0]));
        call.push_back(literal_text(text_form ? std::string(detail::template_library::k_text_label) : at.filename));
        call.push_back(std::move(arguments[1]));
        return template_builtin(text_form ? detail::template_library::k_untrusted : detail::template_library::k_untrusted_file, at, std::move(call));
    }
    const std::string source(static_cast<literal_expr*>(arguments[0].get())->value.unchecked_as_string());
    std::string content = source;
    std::string label(detail::template_library::k_text_label);
    if (!text_form) {
        if (!engine_->is_enabled(permissions::untrusted_template)) {   // the render raises the permission error, as include does
            call.push_back(std::move(arguments[0]));
            call.push_back(literal_text(at.filename));
            call.push_back(std::move(arguments[1]));
            return template_builtin(detail::template_library::k_untrusted_file, at, std::move(call));
        }
        const auto found = detail::template_library::resolve_untrusted_file(*engine_, source, at.filename);
        if (!found.error.empty()) {
            report_error(found.error, name);
            return reported();
        }
        const std::string& resolved_path = found.resolved;
        if (!load_spliced(resolved_path, content)) {
            report_error(unsettled_file_ == resolved_path ? detail::unsettled_source_text(resolved_path) : "template file '" + source + "' cannot be read", name);
            return reported();
        }
        spliced_files_.back().identity = {};   // judged against the engine's untrusted folders at each parse: its unit keeps no cache
        label = resolved_path;
    }
    template_barrier barrier;
    barrier.scope_count = function_scope_stack_.size();
    barrier.names.push_back(symbolizer_->intern("args"));
    barrier.untrusted = true;
    auto body = template_text_body(content, label, std::move(barrier));
    if (!body) { return reported(); }
    std::vector<detail::template_library::violation> violations;
    detail::template_library::untrusted_violations(*body.value(), *symbolizer_, violations);
    for (const auto& v : violations) { report_error_at(v.message, v.at); }
    if (!violations.empty()) { return reported(); }
    call.push_back(literal_text(content));
    call.push_back(literal_text(label));
    call.push_back(std::move(arguments[1]));
    return template_builtin(detail::template_library::k_untrusted, at, std::move(call));
}

checked_result<expression_ptr> parser::parse_untrusted_template_body() {
    template_barrier barrier;
    barrier.names.push_back(symbolizer_->intern("args"));
    barrier.untrusted = true;
    template_barriers_.push_back(std::move(barrier));
    auto body = expression();
    if (body && !is_at_end()) { report_error("unexpected text after the template body", peek()); }
    template_barriers_.pop_back();
    if (body && errors_.empty()) {
        std::vector<detail::template_library::violation> violations;
        detail::template_library::untrusted_violations(*body.value(), *symbolizer_, violations);
        for (const auto& v : violations) { report_error_at(v.message, v.at); }
    }
    if (!body && errors_.empty()) { report_error(format_error(body, *symbolizer_), peek()); }
    if (!errors_.empty()) {
        auto failed = failed_parse();
        return failed.error_value();
    }
    return body;
}

checked_result<expression_ptr> parser::parse_untrusted_template_code(const std::string& content, const std::string& label) {
    template_barrier barrier;
    barrier.names.push_back(symbolizer_->intern("args"));
    barrier.untrusted = true;
    auto body = template_code_body(content, label, std::move(barrier));
    if (body && errors_.empty()) {
        std::vector<detail::template_library::violation> violations;
        detail::template_library::untrusted_violations(*body.value(), *symbolizer_, violations);
        for (const auto& v : violations) { report_error_at(v.message, v.at); }
    }
    if (!body && errors_.empty()) { report_error_at(format_error(body, *symbolizer_), source_location{label, 1, 1}); }
    if (!errors_.empty()) {
        auto failed = failed_parse();
        return failed.error_value();
    }
    return body;
}

JAI_NOINLINE checked_result<expression_ptr> parser::new_expression(bool make_shared_spelling) {
    const token& newToken = make_shared_spelling ? advance() : previous();
    if (make_shared_spelling) { advance(); }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr pointee_type, parse_type());
    if (section_handle_refused(pointee_type, "make_shared")) { return make_error_code(parse_error_code::syntax_error); }
    if (make_shared_spelling) {
        consume_greater_in_generic("expected '>' after make_shared type");
        if (!check(token_type::left_paren)) {
            report_error("expected '(' after make_shared<T>", peek());
            return make_error_code(parse_error_code::syntax_error);
        }
    }

    type_info_ptr type = pointee_type;
    if (!pointee_type || pointee_type->base_type != script_value_type::jai_shared_ptr_type) { type = shared_ptr_type_of(pointee_type); }

    if (!check(token_type::left_paren) && !check(token_type::left_brace)) {
        report_foreign(check(token_type::left_bracket) ? detail::foreign_word::new_array : detail::foreign_word::new_without_arguments, newToken);
        return make_error_code(parse_error_code::syntax_error);
    }
    const bool is_brace = check(token_type::left_brace);
    advance(); // consume '(' or '{'
    JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(is_brace));
    return std::make_shared<new_expr>(newToken.location, type, std::move(arguments));
}

JAI_NOINLINE checked_result<expression_ptr> parser::identifier_expression() {
    token identToken = previous();
    
    // A host template's name followed by '<' may be a construction (Point<int>(1, 2)); a failed type parse is a comparison
    if (check(token_type::less) && is_registered_template_type(std::string(identToken.lexeme))) {
        size_t savedPos = current_ - 1; // Save position including the identifier
        current_--; // Back up to re-parse as type
        const size_t errors_before = errors_.size();
        const std::optional<token> pushed_before = pushed_back_token_;
        const size_t uses_before = generic_uses_.size();

        auto type_result = parse_type();
        if (type_result && errors_.size() == errors_before) {
            type_info_ptr type = std::move(type_result.value());
            if (type && check(token_type::left_brace)) {
                // This is a brace-initialized constructor like array<int>{}
                advance(); // consume '{'
                JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(true));
                return construction(type, std::move(arguments), true, identToken.location);
            } else if (type && check(token_type::left_paren)) {
                // Parentheses constructor for user-defined template types
                advance(); // consume '('
                JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(false));
                return construction(type, std::move(arguments), false, identToken.location);
            }
        }
        current_ = savedPos + 1;
        errors_.resize(errors_before);
        pushed_back_token_ = pushed_before;
        generic_uses_.resize(uses_before);
    }

    auto id_expr = std::make_shared<identifier_expr>(identToken.location, identToken.lexeme, get_symbol_id(identToken));
    resolve_name(*id_expr);
    if (unit_classes_ && !enclosing_class_.empty() && !identToken.argument) { return name_in_class(std::move(id_expr), identToken); }
    return id_expr;
}

JAI_NOINLINE std::optional<checked_result<expression_ptr>> parser::type_constructor_expression() {
    size_t savedPos = current_;
    auto type_result = parse_type();
    if (type_result) {
        type_info_ptr type = std::move(type_result.value());
        if (type) {
            // This is a type constructor - convert it to an identifier expression
            // that will be handled by postfix() for () or {} initialization
            current_ = savedPos;
            token typeToken = advance();
            std::string type_name(typeToken.lexeme);

            // int(x), string(), bool{}: a primitive's own construction, as a declaration spells it (int n(x);): no argument is
            // its zero, one is that value converted (cast<int>(x)). A generic's T(x) reads so when T is a primitive.
            if ((check(token_type::left_paren) || check(token_type::left_brace)) &&
                (typeToken.type == token_type::int_keyword || typeToken.type == token_type::float_keyword || typeToken.type == token_type::string_keyword ||
                 typeToken.type == token_type::bool_keyword || typeToken.type == token_type::char_keyword)) {
                const bool is_brace = check(token_type::left_brace);
                advance();
                JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(is_brace));
                if (arguments.empty()) { return checked_result<expression_ptr>(default_initializer(type, typeToken.location)); }
                if (arguments.size() == 1) {
                    return checked_result<expression_ptr>(std::make_shared<cast_expr>(typeToken.location, type, false, std::move(arguments[0])));
                }
                report_error("a '" + type->canonical_name() + "' is initialized by one value, not " + std::to_string(arguments.size()), previous());
                return checked_result<expression_ptr>(make_error_code(parse_error_code::syntax_error));
            }

            // For template types, we need to parse the full type
            if (check(token_type::less)) {
                // This is a template type, parse the full type
                current_ = savedPos;
                JAISCRIPT_TRY_ASSIGN(type, parse_type());

                // Check if this is followed by {} or () for constructor syntax
                if (check(token_type::left_brace) || check(token_type::left_paren)) {
                    const bool is_brace = check(token_type::left_brace);
                    advance(); // consume '{' or '('
                    JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(is_brace));
                    return construction(type, std::move(arguments), is_brace, typeToken.location);
                }

                // Otherwise return identifier with type name
                type_name = type->type_name;
            }

            auto [sym_id, stable_view] = symbolizer_->intern_with_view(type_name);
            return std::make_shared<identifier_expr>(typeToken.location, stable_view, sym_id);
        }
    }
    current_ = savedPos;
    return std::nullopt;
}


JAI_NOINLINE checked_result<expression_ptr> parser::parenthesized() {
    JAISCRIPT_TRY_ASSIGN(expression_ptr expr, expression());
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after expression"));
    return expr;
}

// Array literal with [] or Lambda expression
JAI_NOINLINE checked_result<expression_ptr> parser::bracket_expression() {
    const source_location& startLoc = previous().location;

    // A bracket group followed by '(' is a capture list (an array literal is never called): the lambda, read as one
    if (!pushed_back_token_) {
        size_t depth = 0;
        for (size_t i = current_ - 1; i < stream_->size(); ++i) {
            const token_type t = (*stream_)[i].type;
            if (t == token_type::left_bracket || t == token_type::left_paren || t == token_type::left_brace) {
                ++depth;
            } else if (t == token_type::right_bracket || t == token_type::right_paren || t == token_type::right_brace) {
                if (--depth == 0) {
                    if (t == token_type::right_bracket && i + 1 < stream_->size() && (*stream_)[i + 1].type == token_type::left_paren) {
                        current_ -= 1;
                        return lambda_expression();
                    }
                    if (t == token_type::right_bracket && i + 1 < stream_->size() && (*stream_)[i + 1].type == token_type::less) {
                        const size_t close = type_parameters_end(i + 1);
                        if (close != SIZE_MAX && close < stream_->size() && (*stream_)[close].type == token_type::left_paren) {
                            report_error("a lambda takes no type parameters: give it auto parameters ([](auto x) { ... }), which take any type", (*stream_)[i + 1]);
                            return make_error_code(parse_error_code::syntax_error);
                        }
                    }
                    break;
                }
            } else if (t == token_type::eof || (t == token_type::semicolon && depth == 1)) {
                break;
            }
        }
    }

    // Check for empty array OR empty capture list for lambda
    if (check(token_type::right_bracket)) {
        JAISCRIPT_TRY(expect(token_type::right_bracket, "expected ']'"));

        // Check if this is followed by '(' which would make it a lambda
        if (check(token_type::left_paren)) {
            // Put back the brackets so lambda_expression can parse them
            current_ -= 2; // Back up to before '['
            return lambda_expression();
        }

        return std::make_shared<array_literal_expr>(startLoc, std::vector<expression_ptr>());
    }

    // Save position for potential backtrack to lambda
    size_t savedPos = current_;

    // Try to parse as array literal first
    std::vector<expression_ptr> elements;

    // Check if this might be a lambda with default capture [= or [&
    // or explicit capture [this, [x, [&x
    if (check(token_type::equal) || check(token_type::ampersand)) {
        // This is definitely a lambda, not an array
        current_ = savedPos - 1;
        return lambda_expression();
    }

    // Check for [this]() or [identifier]() pattern which is definitely a lambda
    // We need to look ahead further to distinguish from single-element arrays like [x]
    if (check(token_type::this_keyword) || check(token_type::identifier)) {
        // Look ahead to see if this is followed by ] and then (
        size_t lookAhead = current_ + 1;
        if (lookAhead < stream_->size() && (*stream_)[lookAhead].type == token_type::right_bracket) {
            // Check if there's a ( after the ]
            size_t lookAhead2 = lookAhead + 1;
            if (lookAhead2 < stream_->size() && (*stream_)[lookAhead2].type == token_type::left_paren) {
                // Pattern is [this]() or [x]() - definitely a lambda
                current_ = savedPos - 1;
                return lambda_expression();
            }
        }
        // NOTE: We intentionally do NOT check for [identifier, here anymore
        // because [x, y, z] could be either an array literal OR a lambda capture list.
        // We'll distinguish them later by checking if there's a ( after the closing ].
    }

    // the elements; a comma makes it definitely an array
    bool listed = false;
    while (true) {
        JAISCRIPT_TRY_ASSIGN(auto elem, expression());
        elements.push_back(std::move(elem));
        if (!match(token_type::comma)) { break; }
        listed = true;
        if (check(token_type::right_bracket)) { break; }   // a comma after the last
    }

    if (listed) {
        JAISCRIPT_TRY(expect(token_type::right_bracket, "expected ']' after array elements"));
        // Check if this is followed by '(' which would make it a lambda
        if (check(token_type::left_paren)) {
            // Restore position and parse as lambda
            current_ = savedPos - 1;
            return lambda_expression();
        }
        return std::make_shared<array_literal_expr>(startLoc, std::move(elements));
    }
    // If we see ], it might be a single-element array or lambda capture
    else if (match(token_type::right_bracket)) {
        // Check if this is followed by '(' which would make it a lambda
        if (check(token_type::left_paren)) {
            // Restore position and parse as lambda
            current_ = savedPos - 1;
            return lambda_expression();
        }
        return std::make_shared<array_literal_expr>(startLoc, std::move(elements));
    }
    // Otherwise, it might be a lambda capture list
    else {
        // Restore position and parse as lambda
        current_ = savedPos - 1;
        return lambda_expression();
    }
}

// cast<T>(e) / cast<T&>(e) / cast<shared_ptr<T>>(e): the explicit typed-boundary
// spelling (detail/cast_kernel.hpp); the type is anything a declaration accepts
JAI_NOINLINE checked_result<expression_ptr> parser::cast_expression() {
    const token& castToken = previous();
    JAISCRIPT_TRY(expect(token_type::less, "expected '<' after 'cast'"));
    if (check(token_type::auto_keyword) || check(token_type::var_keyword) ||
        check(token_type::void_keyword) || (check(token_type::function_keyword) && !callable_type_ahead())) {
        report_error("cast needs a concrete type: cast<T>(e), cast<T&>(e) or cast<shared_ptr<T>>(e)", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr target, parse_type());
    if (!target || target->base_type == script_value_type::jai_any_type ||
        (target->base_type == script_value_type::jai_shared_ptr_type && !target->element_type())) {
        report_error("cast needs a concrete type: cast<T>(e), cast<T&>(e) or cast<shared_ptr<T>>(e)", castToken);
        return make_error_code(parse_error_code::syntax_error);
    }
    const bool by_reference = match(token_type::ampersand);
    consume_greater_in_generic("expected '>' after cast type");
    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after cast type"));
    JAISCRIPT_TRY_ASSIGN(auto operand, expression());
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after cast operand"));
    if (by_reference) { operand = bound_conditional(std::move(operand)); }
    return std::make_shared<cast_expr>(castToken.location, target, by_reference, std::move(operand));
}

// A cast whose result is read only for its truth: a handle form there is a test and makes no handle
static void note_read_for_truth(const expression_ptr& e) {
    if (e && e->get_type() == node_type::cast_expr) { static_cast<cast_expr*>(e.get())->truth_read = true; }
}
static bool is_null_literal(const expression_ptr& e) {
    return e && e->get_type() == node_type::literal_expr && static_cast<const literal_expr*>(e.get())->value.is_null();
}
static void note_operands_read_for_truth(token_type op, const expression_ptr& left, const expression_ptr& right) {
    if (op == token_type::ampersand_ampersand || op == token_type::pipe_pipe) {
        note_read_for_truth(left);
        note_read_for_truth(right);
    } else if (op == token_type::equal_equal || op == token_type::bang_equal) {
        if (is_null_literal(right)) { note_read_for_truth(left); }
        if (is_null_literal(left)) { note_read_for_truth(right); }
    }
}

// dynamic_cast<T>(e) for a class T is C++'s dynamic_cast<T*>: e's object as a shared_ptr<T> when it is a T and null when it is not
// (a T already spelled shared_ptr<U> is that handle). dynamic_cast<T&>(e) is cast<T&>(e): the reference, or the cast's error
JAI_NOINLINE checked_result<expression_ptr> parser::dynamic_cast_expression() {
    const token word = advance();
    const char* const forms = "dynamic_cast takes a class: dynamic_cast<T>(e) is e as a shared_ptr<T>, null when it is no T, and dynamic_cast<T&>(e) is the reference";
    advance();   // '<'
    if (!check(token_type::identifier) && !check(token_type::shared_ptr_keyword)) {
        report_error(forms, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr target, parse_type());
    const bool by_reference = match(token_type::ampersand);
    const bool handle = target && target->base_type == script_value_type::jai_shared_ptr_type;
    const type_info* named = handle ? target->element_type().get() : target.get();
    const bool class_named = named && named->base_type == script_value_type::jai_object_type && !named->type_name.empty();
    if (!class_named || (handle && by_reference)) {
        // shared_ptr<shared_ptr<T>>, as a generic's dynamic_cast<shared_ptr<T>> spells with a handle for T
        const type_info* inner = named;
        while (inner && inner->base_type == script_value_type::jai_shared_ptr_type) { inner = inner->element_type().get(); }
        if (handle && !by_reference && inner != named && inner && inner->base_type == script_value_type::jai_object_type && !inner->type_name.empty()) {
            report_error("dynamic_cast<" + target->canonical_name() + "> names a handle to a handle: dynamic_cast takes a class or one shared_ptr to it, dynamic_cast<" +
                         inner->canonical_name() + ">(e)", word);
        } else {
            report_error(forms, word);
        }
        return make_error_code(parse_error_code::syntax_error);
    }
    if (!handle && !by_reference) { target = shared_ptr_type_of(target); }
    consume_greater_in_generic("expected '>' after dynamic_cast type");
    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after dynamic_cast type"));
    JAISCRIPT_TRY_ASSIGN(auto operand, expression());
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after dynamic_cast operand"));
    if (by_reference) { operand = bound_conditional(std::move(operand)); }
    auto made = std::make_shared<cast_expr>(word.location, target, by_reference, std::move(operand));
    made->dynamic = true;
    return expression_ptr(made);
}

// Type parsing
checked_result<type_info_ptr> parser::parse_type() {
    auto type = parse_type_head();
    if (type && check(token_type::star) && !pushed_back_token_ && current_ + 1 < stream_->size()) {
        const token_type next = (*stream_)[current_ + 1].type;
        if (next == token_type::identifier || next == token_type::comma || next == token_type::right_paren || next == token_type::greater ||
            next == token_type::star || next == token_type::ampersand) {
            stop_at_foreign(detail::foreign_word::pointer_type, peek());
            return make_error_code(parse_error_code::syntax_error);
        }
    }
    return type;
}

checked_result<type_info_ptr> parser::parse_type_head() {
    stack_.guard(peek().location);
    switch (peek().type) {
        case token_type::array_keyword:
            advance();
            return array_type();
        case token_type::map_keyword:
            advance();
            return map_type();
        case token_type::weak_ptr_keyword:
            advance();
            return weak_ptr_type();
        case token_type::shared_ptr_keyword:
            advance();
            return shared_ptr_type();
        case token_type::function_keyword:
        case token_type::coroutine_keyword:
            if (callable_type_ahead()) {
                return advance().type == token_type::coroutine_keyword ? coroutine_type() : signature_type();
            }
            return named_type();
        default:
            return named_type();
    }
}

// function<R(A...)> or coroutine<Y> starts here: the keyword with '<' after it (`function name`, `function (` and the coroutine
// prefix never have one)
bool parser::callable_type_ahead() const { return !pushed_back_token_ && callable_type_at(current_); }

bool parser::callable_type_at(size_t at) const {
    const std::vector<token>& tokens = *stream_;
    return at + 1 < tokens.size() && (tokens[at].type == token_type::function_keyword || tokens[at].type == token_type::coroutine_keyword) &&
           tokens[at + 1].type == token_type::less;
}

// function<R(A, B&, ...)>: the result, then each parameter's type, by reference with '&'; a name after a type is read and dropped
JAI_NOINLINE checked_result<type_info_ptr> parser::signature_type() {
    advance();   // '<'
    if (check(token_type::auto_keyword)) {
        report_error("a function signature declares its result: function<R(A...)>, with void for none and var for any", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr result, parse_type());
    if (check(token_type::ampersand)) {
        report_error("a function signature returns by value: function<R(A...)>", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after the result type of a function signature: function<R(A...)>"));
    std::vector<type_info_ptr> arguments;
    if (!check(token_type::right_paren)) {
        do {
            if (check(token_type::auto_keyword)) {
                report_error("a function signature declares each parameter's type: function<R(A...)>, with var for any", peek());
                return make_error_code(parse_error_code::syntax_error);
            }
            JAISCRIPT_TRY_ASSIGN(type_info_ptr argument, parse_type());
            if (argument && argument->base_type == script_value_type::jai_null_type) {
                report_error("a function signature's parameter cannot be void: function<R()> takes none", previous());
                return make_error_code(parse_error_code::syntax_error);
            }
            if (match(token_type::ampersand)) { argument = type_info_ptr(detail::engine_access::get_type_info_reference(*engine_, argument.get())); }
            if (check(token_type::identifier)) { advance(); }
            arguments.push_back(argument);
        } while (match(token_type::comma));
    }
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after the parameters of a function signature"));
    consume_greater_in_generic("expected '>' after a function signature");
    return store_type_info(type_info::make_function(*symbolizer_, result, std::move(arguments)));
}

// coroutine<Y>: a handle whose yields and return are Y
JAI_NOINLINE checked_result<type_info_ptr> parser::coroutine_type() {
    advance();   // '<'
    if (check(token_type::auto_keyword) || check(token_type::void_keyword)) {
        report_error("a coroutine type declares what its coroutine yields: coroutine<T>, with var for any", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr yields, parse_type());
    consume_greater_in_generic("expected '>' after a coroutine's yield type");
    return store_type_info(type_info::make_coroutine(*symbolizer_, yields));
}

JAI_NOINLINE checked_result<type_info_ptr> parser::named_type() {
    if (check(token_type::const_keyword)) {   // array<const int>, cast<const T&>: const qualifies a declaration
        report_foreign(detail::foreign_word::const_type_argument, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    // Handle auto - type inference (nullptr = infer from initializer, or uninitialized)
    if (match(token_type::auto_keyword)) {
        return type_info_ptr(nullptr);
    }

    // Handle var - dynamic typing (any type allowed, never locks)
    if (match(token_type::var_keyword)) {
        return builtin_type("var", store_type_info(type_info::make_any(*symbolizer_)));
    }

    // `function`: a callable-or-null slot (a std::function's rule) at every boundary
    if (match(token_type::function_keyword)) {
        return store_type_info(type_info::make_callable(*symbolizer_));
    }

    // Primitive types
    if (match(token_type::int_keyword)) {
        return builtin_type("int", store_type_info(type_info::make_int(*symbolizer_)));
    }
    if (match(token_type::float_keyword)) {
        return builtin_type("float", store_type_info(type_info::make_float(*symbolizer_)));
    }
    if (match(token_type::string_keyword)) {
        return builtin_type("string", store_type_info(type_info::make_string(*symbolizer_)));
    }
    if (match(token_type::bool_keyword)) {
        return builtin_type("bool", store_type_info(type_info::make_bool(*symbolizer_)));
    }
    if (match(token_type::char_keyword)) {
        return builtin_type("char", store_type_info(type_info::make_char(*symbolizer_)));
    }
    if (match(token_type::void_keyword)) {
        return store_type_info(type_info::make_void(*symbolizer_));
    }

    if (check(token_type::identifier) && peek().lexeme == "utf8_string") {
        advance();
        return builtin_type("utf8_string", store_type_info(type_info::make_utf8_string(*symbolizer_)));
    }

    if (check(token_type::identifier) && (peek().lexeme == "uint8" || peek().lexeme == "int8")) {
        report_error(std::string("'") + std::string(peek().lexeme) + "' is an array element type only (array<" + std::string(peek().lexeme) +
                     ">, one byte per element); a single byte is an int", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (check(token_type::identifier)) {
        const script_value_type math_kind = math_type_from_name(peek().lexeme);
        if (math_kind != script_value_type::jai_null_type) {
            const std::string_view name = advance().lexeme;
            return builtin_type(name, store_type_info(type_info::make_math(*symbolizer_, math_kind)));
        }
    }

    // Handle "double" as an alias for float (since we only have float_keyword)
    if (check(token_type::identifier) && peek().lexeme == "double") {
        advance();  // consume "double"
        return builtin_type("double", store_type_info(type_info::make_float(*symbolizer_)));
    }

    if (check(token_type::identifier)) {
        if (const auto word = foreign_type_word(peek().lexeme)) {
            stop_at_foreign(*word, peek());
            return make_error_code(parse_error_code::syntax_error);
        }
        if (std_qualifier_ahead()) {
            stop_at_foreign(detail::foreign_word::std_namespace, peek());
            return make_error_code(parse_error_code::syntax_error);
        }
    }

    // User-defined type (potentially templated)
    if (match(token_type::identifier)) {
        std::string type_name = class_named(previous());
        // ns::Type names a class by its qualified name: a host's (time::date) or one a script namespace declares
        while (check(token_type::colon_colon) &&
               current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::identifier) {
            advance();
            type_name = class_named(advance(), type_name);
            names_past_a_class_ = true;
        }
        if (type_name == "profile::section") { return store_type_info(type_info::make_profile_section(*symbolizer_)); }

        // A name followed by type arguments is a template's instance: a host template's (Point<int>), which keeps precedence,
        // else a generic class's (Stack<int>), declared by the unit that names it; the bare name stays an ordinary identifier
        const bool host_template = check(token_type::less) && is_registered_template_type(type_name);
        bool split = false;
        if (host_template || (check(token_type::less) && !pushed_back_token_ && type_arguments_end(current_, split, true) != SIZE_MAX)) {
            // an instance would spell its argument there, and type arguments go on a generic's name only
            if (const std::string_view generic = type_parameter_generic(type_name); !generic.empty()) {
                report_error(detail::no_type_arguments_text(type_name, detail::plain_type_kind::type_parameter, generic), previous());
                return make_error_code(parse_error_code::syntax_error);
            }
            return instance_type(type_name, host_template);
        }

        return store_type_info(type_info::make_object(*symbolizer_, type_name));
    }

    report_error("expected type", peek());
    return make_error_code(parse_error_code::syntax_error);
}

// const and a reference are a variable's, never a type argument's
JAI_NOINLINE static std::string qualified_type_argument_text(const std::string& type, bool is_const) {
    if (is_const) { return "a type argument names a type: 'const " + type + "' is not one an instance can be made with; const goes on the variable, never in a type argument"; }
    return "a type argument names a type: '" + type + "&' is a reference, not one an instance can be made with; a generic writes T& in its own parameter list";
}

JAI_NOINLINE checked_result<type_info_ptr> parser::instance_type(const std::string& type_name, bool host_template) {
    const token open = advance();
    std::vector<type_info_ptr> templateParams;
    do {
        type_info_ptr param;
        const token argument_start = peek();
        const bool is_const = match(token_type::const_keyword);
        if (check(token_type::identifier) && (peek().lexeme == "uint8" || peek().lexeme == "int8")) {
            param = store_type_info(advance().lexeme == "uint8" ? type_info::make_uint8(*symbolizer_) : type_info::make_int8(*symbolizer_));
        } else {
            JAISCRIPT_TRY_ASSIGN(param, parse_type());
        }
        if (param && (is_const || check(token_type::ampersand))) {
            report_error(qualified_type_argument_text(param->canonical_name(), is_const), is_const ? argument_start : peek());
            return make_error_code(parse_error_code::syntax_error);
        }
        if (!param || (!host_template && param->base_type == script_value_type::jai_null_type)) {
            report_error(host_template ? "a template argument needs a concrete type"
                                       : "a type argument names a type: '" + std::string(param ? "void" : "auto") + "' is not one an instance can be made with", previous());
            return make_error_code(parse_error_code::syntax_error);
        }
        templateParams.push_back(param);
    } while (match(token_type::comma));

    consume_greater_in_generic(host_template ? "expected '>' after template parameters" : "expected '>' after type arguments");

    if (!host_template) { note_generic_use(type_name, templateParams, open.location); }
    type_info info = type_info::make_object(*symbolizer_, type_info::instance_name(type_name, templateParams));
    info.type_params = std::move(templateParams);
    return store_type_info(std::move(info));
}

JAI_NOINLINE checked_result<type_info_ptr> parser::builtin_type(std::string_view name, type_info_ptr type) {
    bool split = false;
    if (!check(token_type::less) || pushed_back_token_ || type_arguments_end(current_, split, true) == SIZE_MAX) { return type; }
    return instance_type(std::string(name), false);
}

JAI_NOINLINE checked_result<type_info_ptr> parser::array_type() {
    JAISCRIPT_TRY(expect(token_type::less,
        "expected '<' after 'array' - 'array' is the built-in array type keyword (array<T>); "
        "if this was meant as a variable, rename it"));
    type_info_ptr element_type;
    if (check(token_type::identifier) && (peek().lexeme == "uint8" || peek().lexeme == "int8")) {
        element_type = byte_element_type();
    } else {
        JAISCRIPT_TRY_ASSIGN(element_type, parse_type());
    }
    if (check(token_type::ampersand)) { return expected_token(reference_storage_text(element_type, "an element")); }
    consume_greater_in_generic("expected '>' after array element type");
    return array_type_of(element_type);
}

JAI_NOINLINE checked_result<type_info_ptr> parser::map_type() {
    JAISCRIPT_TRY(expect(token_type::less,
        "expected '<' after 'map' - 'map' is the built-in map type keyword (map<K, V>); "
        "if this was meant as a variable, rename it"));
    JAISCRIPT_TRY_ASSIGN(type_info_ptr keyType, parse_type());
    if (check(token_type::ampersand)) { return expected_token(reference_storage_text(keyType, "a map key")); }
    JAISCRIPT_TRY(expect(token_type::comma, "expected ',' after map key type"));
    JAISCRIPT_TRY_ASSIGN(type_info_ptr valueType, parse_type());
    if (check(token_type::ampersand)) { return expected_token(reference_storage_text(valueType, "an element")); }
    consume_greater_in_generic("expected '>' after map value type");
    return map_type_of(keyType, valueType);
}

JAI_NOINLINE checked_result<type_info_ptr> parser::weak_ptr_type() {
    JAISCRIPT_TRY(expect(token_type::less, "expected '<' after 'weak_ptr'"));
    if (check(token_type::const_keyword)) {
        report_foreign(detail::foreign_word::pointer_to_const, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr pointee_type, parse_type());
    if (section_handle_refused(pointee_type, "a weak_ptr")) { return make_error_code(parse_error_code::syntax_error); }
    consume_greater_in_generic("expected '>' after weak_ptr type");
    return weak_ptr_type_of(pointee_type);
}

JAI_NOINLINE checked_result<type_info_ptr> parser::shared_ptr_type() {
    JAISCRIPT_TRY(expect(token_type::less, "expected '<' after 'shared_ptr'"));
    if (check(token_type::const_keyword)) {
        report_foreign(detail::foreign_word::pointer_to_const, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    // A dynamic pointee adds nothing over plain var (which
    // already holds and rebinds any shared_ptr) - reject with the teaching pair
    if (check(token_type::var_keyword)) {
        report_error("shared_ptr<var> is not supported: use var (holds and rebinds any shared_ptr) or shared_ptr<auto> (infers then enforces the pointee)", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    JAISCRIPT_TRY_ASSIGN(type_info_ptr pointee_type, parse_type());
    if (section_handle_refused(pointee_type, "a shared_ptr")) { return make_error_code(parse_error_code::syntax_error); }
    consume_greater_in_generic("expected '>' after shared_ptr type");
    return shared_ptr_type_of(pointee_type);
}

// profile::section is a builtin kind whose copies are already one section: no handle holds it
JAI_NOINLINE bool parser::section_handle_refused(const type_info_ptr& a_pointee, std::string_view a_handle) {
    if (!a_pointee || a_pointee->base_type != script_value_type::jai_profile_section_type) { return false; }
    report_error("profile::section is no class for " + std::string(a_handle) + ": a section already shares, every copy of it is the same section", previous());
    return true;
}

JAI_NOINLINE type_info_ptr parser::byte_element_type() {
    return store_type_info(advance().lexeme == "uint8" ? type_info::make_uint8(*symbolizer_) : type_info::make_int8(*symbolizer_));
}

JAI_NOINLINE type_info_ptr parser::array_type_of(const type_info_ptr& element) {
    return store_type_info(type_info::make_array(*symbolizer_, element));
}

JAI_NOINLINE type_info_ptr parser::map_type_of(const type_info_ptr& key, const type_info_ptr& value) {
    return store_type_info(type_info::make_map(*symbolizer_, key, value));
}

JAI_NOINLINE type_info_ptr parser::weak_ptr_type_of(const type_info_ptr& pointee) {
    return store_type_info(type_info::make_weak_ptr(*symbolizer_, pointee));
}

// shared_ptr<T> has reference semantics (no clone on assign); its type_name is T's
JAI_NOINLINE type_info_ptr parser::shared_ptr_type_of(const type_info_ptr& pointee_type) {
    type_info info(script_value_type::jai_shared_ptr_type);
    info.type_params.push_back(pointee_type);
    if (pointee_type) {
        info.type_name = pointee_type->type_name;
    } else {
        info.type_name = "shared_ptr";
    }
    info.id = symbolizer_->intern(info.canonical_name());
    return store_type_info(std::move(info));
}

namespace {
    constexpr int k_no_operator = -1;
    constexpr int k_assignment_precedence = 0;   // right-associative: its value is a whole expression
    constexpr int k_ternary_precedence = 1;      // right-associative: the else arm is another conditional
    constexpr int k_coalesce_precedence = 2;     // right-associative, below || and above the conditional, as C#'s
    constexpr int k_equality_precedence = 8;
    constexpr int k_relational_precedence = 9;
    constexpr int k_shift_precedence = 10;
    constexpr int k_additive_precedence = 11;    // + - * / % fold their literal operands

    // The binding strength of the operator a token spells after an operand; || (3) through * / % (12) are left-associative
    int operator_precedence(token_type t) {
        switch (t) {
            case token_type::question_question_equal: case token_type::equal: case token_type::plus_equal: case token_type::minus_equal:
            case token_type::star_equal: case token_type::slash_equal: case token_type::percent_equal: case token_type::ampersand_equal:
            case token_type::pipe_equal: case token_type::caret_equal: case token_type::left_shift_equal: case token_type::right_shift_equal:
                return k_assignment_precedence;
            case token_type::question: return k_ternary_precedence;
            case token_type::question_question: return k_coalesce_precedence;
            case token_type::pipe_pipe: return 3;
            case token_type::ampersand_ampersand: return 4;
            case token_type::pipe: return 5;
            case token_type::caret: return 6;
            case token_type::ampersand: return 7;
            case token_type::equal_equal: case token_type::bang_equal: return k_equality_precedence;
            case token_type::less: case token_type::less_equal: case token_type::greater: case token_type::greater_equal:
            case token_type::spaceship: return k_relational_precedence;
            case token_type::left_shift: case token_type::right_shift: return k_shift_precedence;
            case token_type::plus: case token_type::minus: return k_additive_precedence;
            case token_type::star: case token_type::slash: case token_type::percent: return 12;
            default: return k_no_operator;
        }
    }

    JAI_NOINLINE expression_ptr subscript_node(expression_ptr object, expression_ptr index, const source_location& at) {
        token op(token_type::left_bracket, "[", at);
        return std::make_shared<binary_expr>(op.location, std::move(object), op, std::move(index));
    }

    // A target `??=` reads and then may store: evaluating it twice must do what evaluating it once does, so it names storage
    // through names, members and elements whose indices run no code
    bool coalesce_target_pure(const expression* e) {
        if (!e) return false;
        switch (e->get_type()) {
            case node_type::identifier_expr:
            case node_type::this_expr:
            case node_type::literal_expr:
                return true;
            case node_type::member_expr: {
                auto* m = static_cast<const member_expr*>(e);
                return !m->null_safe && coalesce_target_pure(m->object.get());
            }
            case node_type::binary_expr: {
                auto* b = static_cast<const binary_expr*>(e);
                switch (b->op.type) {
                    case token_type::left_bracket: case token_type::plus: case token_type::minus: case token_type::star:
                    case token_type::slash: case token_type::percent:
                        return coalesce_target_pure(b->left.get()) && coalesce_target_pure(b->right.get());
                    default:
                        return false;
                }
            }
            case node_type::unary_expr: {
                auto* u = static_cast<const unary_expr*>(e);
                return (u->op.type == token_type::minus || u->op.type == token_type::plus) && coalesce_target_pure(u->operand.get());
            }
            default:
                return false;
        }
    }
}

checked_result<expression_ptr> parser::expression() {
    return operator_expression(k_assignment_precedence);
}

// One frame per operand on the way down: what follows the operand climbs in operator_rest
int parser::infix_precedence() const {
    return operator_precedence(peek().type);
}

checked_result<expression_ptr> parser::operator_expression(int min_precedence) {
    stack_.guard(peek().location);
    const size_t operand_start = current_;
    auto left = unary();
    if (!left || infix_precedence() < min_precedence) { return left; }
    return operator_rest(std::move(left.value()), min_precedence, operand_start);
}

JAI_NOINLINE checked_result<expression_ptr> parser::operator_rest(expression_ptr left, int min_precedence, size_t operand_start) {
    for (int precedence = infix_precedence(); precedence >= min_precedence; precedence = infix_precedence()) {
        if (precedence == k_assignment_precedence) { return assignment_rest(std::move(left), operand_start); }
        if (precedence == k_ternary_precedence) {
            JAISCRIPT_TRY_ASSIGN(left, ternary_rest(std::move(left)));
            continue;
        }
        if (precedence == k_coalesce_precedence) {
            JAISCRIPT_TRY_ASSIGN(left, coalesce_rest(std::move(left)));
            continue;
        }
        advance();
        const token& op = previous();
        if (precedence == k_equality_precedence && check(token_type::equal)) {
            report_foreign(op.type == token_type::equal_equal ? detail::foreign_word::strict_equal : detail::foreign_word::strict_not_equal, op);
            return make_error_code(parse_error_code::syntax_error);
        }
        JAISCRIPT_TRY_ASSIGN(expression_ptr right, operator_expression(precedence + 1));
        if (precedence >= k_additive_precedence) {
            left = try_constant_fold(std::move(left), op, std::move(right));
        } else {
            note_operands_read_for_truth(op.type, left, right);
            left = std::make_shared<binary_expr>(op.location, std::move(left), op, std::move(right));
        }
    }
    return left;
}

JAI_NOINLINE checked_result<expression_ptr> parser::assignment_rest(expression_ptr expr, size_t target_start) {
    if (check(token_type::question_question_equal)) { return coalesce_assignment(std::move(expr), target_start); }
    advance();
    const token& op = previous();
    JAISCRIPT_TRY_ASSIGN(expression_ptr right, expression());
    return std::make_shared<assignment_expr>(op.location, lvalue_target(expr), op, right);
}

// a ??= b is a ?? (a = b): the target read once to test it, stored only when it held null
JAI_NOINLINE checked_result<expression_ptr> parser::coalesce_assignment(expression_ptr expr, size_t target_start) {
    advance();
    token op = previous();
    const node_type shape = expr->get_type();
    const bool storage = shape == node_type::identifier_expr || shape == node_type::member_expr ||
                         (shape == node_type::binary_expr && static_cast<const binary_expr*>(expr.get())->op.type == token_type::left_bracket);
    if (!storage || !coalesce_target_pure(expr.get())) {
        report_error("'??=' needs a variable, a member or an element whose index runs no code; store anything else in a local first", op);
        return make_error_code(parse_error_code::syntax_error);
    }
    const size_t resume = current_;
    const std::optional<token> pushed = pushed_back_token_;
    current_ = target_start;
    pushed_back_token_.reset();
    auto store_target = operator_expression(k_ternary_precedence);
    current_ = resume;
    pushed_back_token_ = pushed;
    if (!store_target) { return store_target.error_value(); }
    JAISCRIPT_TRY_ASSIGN(expression_ptr right, expression());
    token assign(token_type::equal, "=", op.location);
    auto store = std::make_shared<assignment_expr>(op.location, lvalue_target(store_target.value()), assign, right);
    token coalesce_op(token_type::question_question, "??", op.location);
    return std::make_shared<binary_expr>(op.location, expr, coalesce_op, store);
}

// `{ key:` from the token `offset` past the current one: a map literal's head, which no block begins with
bool parser::json_map_ahead(size_t offset) const {
    const size_t at = current_ + offset;
    return at + 1 < stream_->size() && is_json_map_key_token((*stream_)[at].type) && (*stream_)[at + 1].type == token_type::colon;
}

// A '{' where an expression starts opens a map or nothing: {}, {{key, value}, ...} or {key: value, ...}, the key any expression, so its ':'
// comes before the entry ends (a ternary's own ':' answers its '?', and a comma in f<int, int>(1) ends no entry)
bool parser::looks_like_map_literal() const {
    const token_type first = (*stream_)[current_ + 1].type;
    if (first == token_type::right_brace || first == token_type::left_brace) { return true; }
    int depth = 0, ternaries = 0, angles = 0;
    for (size_t i = current_ + 1; i < stream_->size(); ++i) {
        const token_type kind = (*stream_)[i].type;
        switch (kind) {
            case token_type::left_paren: case token_type::left_bracket: case token_type::left_brace: ++depth; break;
            case token_type::right_paren: case token_type::right_bracket: case token_type::right_brace:
                if (--depth < 0) { return false; }
                break;
            case token_type::less: if (depth == 0) { ++angles; } break;
            case token_type::greater: if (depth == 0) { --angles; } break;
            case token_type::question: if (depth == 0) { ++ternaries; } break;
            case token_type::colon:
                if (depth == 0 && ternaries-- == 0) { return true; }
                break;
            case token_type::comma:
                if (depth == 0 && angles <= 0) { return false; }
                break;
            case token_type::semicolon:
                if (depth == 0) { return false; }
                break;
            default: break;
        }
    }
    return false;
}

checked_result<expression_ptr> parser::parse_map_literal() {
    stack_.guard(peek().location);   // {{...}} recurses here without passing through expression()
    JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{'"));
    const source_location& startLoc = previous().location;

    // Empty map
    if (check(token_type::right_brace)) {
        JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}'"));
        return std::make_shared<map_literal_expr>(startLoc, std::vector<std::pair<expression_ptr, expression_ptr>>());
    }

    std::vector<std::pair<expression_ptr, expression_ptr>> entries;
    entries.reserve(8);

    if (!check(token_type::left_brace)) {
        // Parse JSON style: {key: value, key2: value2} or {"key": value}
        do {
            expression_ptr key;

            // a bare identifier key is its name as a string: {x: 10} is {"x": 10}; any other key is an expression's value
            if (check(token_type::identifier) && (*stream_)[current_ + 1].type == token_type::colon) {
                key = identifier_map_key();
            } else {
                JAISCRIPT_TRY_ASSIGN(key, expression());
            }

            JAISCRIPT_TRY(expect(token_type::colon, "expected ':' after key in JSON-style map"));
            JAISCRIPT_TRY_ASSIGN(expression_ptr value, expression());
            entries.emplace_back(std::move(key), std::move(value));
        } while (match(token_type::comma) && !check(token_type::right_brace));   // a comma after the last
    } else {
        // Parse C++ style: {{"key", value}, {"key2", value2}}
        do {
            JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' for map entry"));
            JAISCRIPT_TRY_ASSIGN(expression_ptr key, expression());
            JAISCRIPT_TRY(expect(token_type::comma, "expected ',' between key and value in map entry"));
            JAISCRIPT_TRY_ASSIGN(expression_ptr value, expression());
            JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after map entry"));

            entries.emplace_back(std::move(key), std::move(value));
        } while (match(token_type::comma) && !check(token_type::right_brace));
    }

    JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after map entries"));
    return std::make_shared<map_literal_expr>(startLoc, std::move(entries));
}

JAI_NOINLINE expression_ptr parser::identifier_map_key() {
    token keyToken = advance();
    script_string keyStr(keyToken.lexeme);
    script_value keyValue(script_value::ast_literal_tag{}, keyStr);
    return std::make_shared<literal_expr>(keyToken.location, keyValue);
}

JAI_NOINLINE checked_result<expression_ptr> parser::ternary_rest(expression_ptr condition) {
    note_read_for_truth(condition);
    advance();
    const token& question = previous();
    JAISCRIPT_TRY_ASSIGN(expression_ptr then_expression, expression());
    JAISCRIPT_TRY(expect(token_type::colon, "expected ':' after then expression in ternary"));
    JAISCRIPT_TRY_ASSIGN(expression_ptr else_expression, operator_expression(k_ternary_precedence));
    return std::make_shared<ternary_expr>(question.location, condition, then_expression, else_expression);
}

// a ?? b: a when it is not null, else b (b runs only then)
JAI_NOINLINE checked_result<expression_ptr> parser::coalesce_rest(expression_ptr left) {
    advance();
    const token& op = previous();
    JAISCRIPT_TRY_ASSIGN(expression_ptr right, operator_expression(k_coalesce_precedence));
    return std::make_shared<binary_expr>(op.location, left, op, right);
}

// `E`, or `a::b::E` for an enum a namespace declares: the enum's own name before one of its values
static bool spells_enum_name(const expression* e, std::string_view name) {
    if (e->get_type() == node_type::identifier_expr) { return static_cast<const identifier_expr*>(e)->name == name; }
    if (e->get_type() != node_type::member_expr) { return false; }
    const auto* m = static_cast<const member_expr*>(e);
    const size_t cut = name.rfind("::");
    return m->is_static && m->object && cut != std::string_view::npos && m->member == name.substr(cut + 2) &&
           spells_enum_name(m->object.get(), name.substr(0, cut));
}

// An enumerator's initializer, evaluated at parse time as C++ evaluates it: an integer or char literal, an earlier enumerator
// (bare or through the enum's name), and the integer operators over them, under the run time's overflow and shift rules.
// The failing case comes back as the error text's tail.
static bool enum_initializer_value(const expression* e, const enum_decl& d, std::vector<script_int>& known, script_int& out, std::string& why) {
    switch (e->get_type()) {
        case node_type::literal_expr: {
            const script_value& v = static_cast<const literal_expr*>(e)->value;
            if (v.is_int()) { out = v.unchecked_as_int(); return true; }
            if (v.raw_storage_index() == script_value::TYPEID_CHAR) { out = static_cast<script_int>(v.unchecked_as_char()); return true; }
            why = "needs a constant integer";
            return false;
        }
        case node_type::identifier_expr:
        case node_type::member_expr: {
            std::string_view name;
            if (e->get_type() == node_type::identifier_expr) {
                name = static_cast<const identifier_expr*>(e)->name;
            } else {
                const auto* m = static_cast<const member_expr*>(e);
                if (m->null_safe || !m->object || !spells_enum_name(m->object.get(), d.name)) {
                    why = "needs a constant integer";
                    return false;
                }
                name = m->member;
            }
            for (size_t i = 0; i < known.size(); ++i) {
                if (d.values[i].first == name) { out = known[i]; return true; }
            }
            why = "names '" + std::string(name) + "', which is not an earlier value of '" + std::string(d.name) + "'";
            return false;
        }
        case node_type::unary_expr: {
            const auto* u = static_cast<const unary_expr*>(e);
            script_int v = 0;
            if (u->is_postfix || !enum_initializer_value(u->operand.get(), d, known, v, why)) { if (why.empty()) { why = "needs a constant integer"; } return false; }
            switch (u->op.type) {
                case token_type::plus: out = v; return true;
                case token_type::tilde: out = ~v; return true;
                case token_type::minus:
                    if (!ints::try_neg(v, out)) { why = "overflows the int range"; return false; }
                    return true;
                default: why = "needs a constant integer"; return false;
            }
        }
        case node_type::binary_expr: {
            const auto* b = static_cast<const binary_expr*>(e);
            script_int l = 0, r = 0;
            if (!enum_initializer_value(b->left.get(), d, known, l, why) || !enum_initializer_value(b->right.get(), d, known, r, why)) { return false; }
            switch (b->op.type) {
                case token_type::plus: case token_type::minus: case token_type::star: case token_type::slash: case token_type::percent:
                    switch (detail::int_arith(b->op.type, l, r, out)) {
                        case detail::scalar_fault::none: return true;
                        case detail::scalar_fault::overflow: why = "overflows the int range"; return false;
                        default: why = "divides by zero"; return false;
                    }
                case token_type::ampersand: out = l & r; return true;
                case token_type::pipe: out = l | r; return true;
                case token_type::caret: out = l ^ r; return true;
                case token_type::left_shift: case token_type::right_shift:
                    if (r < 0 || r > 63) { why = "shifts by " + std::to_string(r) + ": the shift amount must be between 0 and 63"; return false; }
                    out = b->op.type == token_type::left_shift ? (l << r) : (l >> r);
                    return true;
                default: why = "needs a constant integer"; return false;
            }
        }
        default:
            why = "needs a constant integer";
            return false;
    }
}

// Constant folding optimization: evaluates literal operations at parse time
// If both operands are literals, compute the result now instead of at runtime
JAI_NOINLINE expression_ptr parser::try_constant_fold(expression_ptr left, const token& op, expression_ptr right) {
    if (left->get_type() != node_type::literal_expr || right->get_type() != node_type::literal_expr) {
        // Not both literals, return binary_expr
        return std::make_shared<binary_expr>(op.location, left, op, right);
    }

    auto* leftLit = static_cast<literal_expr*>(left.get());
    auto* rightLit = static_cast<literal_expr*>(right.get());

    const script_value& leftVal = leftLit->value;
    const script_value& rightVal = rightLit->value;

    // Integer folds go through the overflow policy: on overflow nothing folds, so the run raises with the operator's name
    // (a wrapping build folds, jai::ints wrapping without UB)
    if (leftVal.is_int() && rightVal.is_int()) {
        script_int leftInt = leftVal.as_int();
        script_int rightInt = rightVal.as_int();
        script_int result = 0;

        switch (op.type) {
            case token_type::plus:
                if (!ints::try_add(leftInt, rightInt, result)) {
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                break;
            case token_type::minus:
                if (!ints::try_sub(leftInt, rightInt, result)) {
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                break;
            case token_type::star:
                if (!ints::try_mul(leftInt, rightInt, result)) {
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                break;
            case token_type::slash:
                // Zero divisor and INT64_MIN/-1: let the runtime raise
                if (rightInt == 0 || !ints::try_div(leftInt, rightInt, result)) {
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                break;
            case token_type::percent:
                if (rightInt == 0) {
                    // Don't fold modulo by zero - let runtime handle it
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                result = ints::mod(leftInt, rightInt);   // -1 divisor: 0, no hardware trap
                break;
            default:
                // Unsupported operation for constant folding
                return std::make_shared<binary_expr>(op.location, left, op, right);
        }

        // Create a folded literal with the computed value
        return std::make_shared<literal_expr>(op.location, script_value(script_value::ast_literal_tag{}, result));
    }

    // Fold float arithmetic
    if ((leftVal.is_float() || leftVal.is_int()) && (rightVal.is_float() || rightVal.is_int())) {
        script_float leftFloat = leftVal.is_int() ? static_cast<script_float>(leftVal.as_int()) : leftVal.as_float();
        script_float rightFloat = rightVal.is_int() ? static_cast<script_float>(rightVal.as_int()) : rightVal.as_float();
        script_float result = 0.0;

        switch (op.type) {
            case token_type::plus:
                result = leftFloat + rightFloat;
                break;
            case token_type::minus:
                result = leftFloat - rightFloat;
                break;
            case token_type::star:
                result = leftFloat * rightFloat;
                break;
            case token_type::slash:
                if (rightFloat == 0.0) {
                    // Don't fold division by zero - let runtime handle it
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                result = leftFloat / rightFloat;
                break;
            case token_type::percent:
                if (rightFloat == 0.0) {
                    // Don't fold modulo by zero - let runtime handle it
                    return std::make_shared<binary_expr>(op.location, left, op, right);
                }
                result = std::fmod(leftFloat, rightFloat);
                break;
            default:
                // Unsupported operation for constant folding
                return std::make_shared<binary_expr>(op.location, left, op, right);
        }

        // Create a folded literal with the computed value
        return std::make_shared<literal_expr>(op.location, script_value(script_value::ast_literal_tag{}, result));
    }

    // Fold string concatenation
    if (op.type == token_type::plus && leftVal.is_string() && rightVal.is_string()) {
        script_string result = leftVal.as_string() + rightVal.as_string();
        return std::make_shared<literal_expr>(op.location, script_value(script_value::ast_literal_tag{}, result));
    }

    // Can't fold this operation
    return std::make_shared<binary_expr>(op.location, left, op, right);
}

checked_result<expression_ptr> parser::unary() {
    stack_.guard(peek().location);   // !!!x recurses here without passing through expression()
    switch (peek().type) {
        case token_type::ampersand: case token_type::dot: case token_type::bang: case token_type::minus: case token_type::plus:
        case token_type::plus_plus: case token_type::minus_minus: case token_type::tilde: case token_type::throw_keyword:
        case token_type::yield_keyword:
            return unary_operator();
        default:
            return postfix();
    }
}

JAI_NOINLINE checked_result<expression_ptr> parser::unary_operator() {
    if (check(token_type::ampersand)) {
        report_foreign(detail::foreign_word::address_of, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (check(token_type::dot) && current_ + 2 < stream_->size() && (*stream_)[current_ + 1].type == token_type::dot &&
        (*stream_)[current_ + 2].type == token_type::dot) {
        report_foreign(detail::foreign_word::spread, peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (match({token_type::bang, token_type::minus, token_type::plus, token_type::plus_plus,
               token_type::minus_minus, token_type::tilde})) {
        const token& op = previous();
        JAISCRIPT_TRY_ASSIGN(expression_ptr right, unary());
        if ((op.type == token_type::plus_plus || op.type == token_type::minus_minus) &&
            right->get_type() != node_type::identifier_expr) {
            return desugar_incdec(op, right, false);
        }
        // a negated numeric literal is a literal: the sign is part of the number as the language reads it, so -1 and
        // -1.5 are constants to every consumer (the fused compare, the move rows, the counted head); a folded INT64_MIN
        // stays a run-time negation (which raises under checked overflow), and -0.0 keeps IEEE's sign as the runtime negation would
        // +x on a number is the number (C++'s unary plus); a class's operator+() is the unary_expr's
        if (op.type == token_type::plus && right->get_type() == node_type::literal_expr) {
            const size_t k = static_cast<literal_expr*>(right.get())->value.raw_storage_index();
            if (k == script_value::TYPEID_INT || k == script_value::TYPEID_FLOAT) { return right; }
        }
        if (op.type == token_type::minus && right->get_type() == node_type::literal_expr) {
            const script_value& lv = static_cast<literal_expr*>(right.get())->value;
            script_int negated = 0;
            if (lv.raw_storage_index() == script_value::TYPEID_INT && ints::try_neg(lv.unchecked_as_int(), negated)) {
                return std::make_shared<literal_expr>(op.location, script_value(script_value::ast_literal_tag{}, negated));
            }
            if (lv.raw_storage_index() == script_value::TYPEID_FLOAT) {
                return std::make_shared<literal_expr>(op.location, script_value(script_value::ast_literal_tag{}, -lv.unchecked_as_float()));
            }
        }
        if (op.type == token_type::bang) { note_read_for_truth(right); }
        return std::make_shared<unary_expr>(op.location, op, right);
    }

    if (match(token_type::throw_keyword)) {
        const token& throw_token = previous();
        expression_ptr value = nullptr;

        // Check if there's an expression after throw (not a semicolon or end of statement)
        if (!check(token_type::semicolon) && !is_at_end()) {
            JAISCRIPT_TRY_ASSIGN(value, expression());
        }

        return std::make_shared<throw_expr>(throw_token.location, value);
    }

    if (match(token_type::yield_keyword)) {
        const token& yield_token = previous();
        if (!in_coroutine_) {
            report_error("yield can only be used inside a coroutine function", yield_token);
            return checked_result<expression_ptr>(
                make_error_code(parse_error_code::syntax_error),
                "yield can only be used inside a coroutine function");
        }
        expression_ptr value = nullptr;
        if (!check(token_type::semicolon) && !check(token_type::right_paren) &&
            !check(token_type::right_brace) && !check(token_type::comma) &&
            !is_at_end()) {
            JAISCRIPT_TRY_ASSIGN(value, expression());
        }
        return std::make_shared<yield_expr>(yield_token.location, std::move(value));
    }

    return postfix();
}

checked_result<expression_ptr> parser::postfix() {
    const size_t chain_start = current_;
    const bool chain_starts_clean = !pushed_back_token_.has_value();
    auto operand = primary();
    if (!operand || !postfix_operator_ahead(operand.value())) { return operand; }
    return postfix_rest(std::move(operand.value()), chain_start, chain_starts_clean);
}

bool parser::postfix_operator_ahead(const expression_ptr& expr) {
    switch (peek().type) {
        case token_type::left_paren: case token_type::left_brace: case token_type::dot: case token_type::question_dot:
        case token_type::arrow: case token_type::colon_colon: case token_type::left_bracket: case token_type::plus_plus:
        case token_type::minus_minus:
            return true;
        case token_type::less:   // f<T>(...), a.m<T>(...), ns::f<T>(...)
            return expr && (expr->get_type() == node_type::identifier_expr || expr->get_type() == node_type::member_expr) && type_arguments_ahead(*expr);
        default:
            return false;
    }
}

// '<' after a head can open type arguments only when the type-shaped run it starts closes on a
// '>' that a '(', a '{' or a '::' follows ('>>' closes two): a site. A run that holds a type's keyword (l<int>(2)) and a '>'
// before an empty '()' are spelled by no comparison and open them whatever the head; a '(...)' that '=>' follows is a lambda,
// which only a comparison takes. Otherwise the head decides: a variable the parse holds compares, and any other head is asked
// by name (less_site_reading). A '>' that nothing a comparison continues with follows names an instance as a value, which
// type_argument_call refuses.
bool parser::type_arguments_ahead(jai::expression& head) {
    if (pushed_back_token_ || peek().type != token_type::less) { return false; }
    bool split = false;
    const size_t end = type_arguments_end(current_, split);
    const std::vector<token>& tokens = *stream_;
    if (end == SIZE_MAX || split || end >= tokens.size()) { return false; }
    bool keyword = false;
    for (size_t i = current_ + 1; i + 1 < end && !keyword; ++i) {
        const token_type t = tokens[i].type;
        keyword = t != token_type::identifier && t != token_type::colon_colon && t != token_type::comma && t != token_type::less && t != token_type::greater &&
                  t != token_type::right_shift;
    }
    const bool held = names_variable(head);
    switch (tokens[end].type) {
        case token_type::left_paren: case token_type::left_brace: case token_type::colon_colon:
            break;
        case token_type::semicolon: case token_type::comma: case token_type::right_paren: case token_type::right_bracket: case token_type::eof:
            return !held || keyword;
        default:
            return false;
    }
    if (keyword) { return true; }
    if (tokens[end].type == token_type::left_paren) {
        const uint32_t close = paren_close(end);
        if (close != k_paren_unclosed && close + 1 < tokens.size() && tokens[close + 1].type == token_type::fat_arrow) { return false; }
        if (close == end + 1) { return true; }
    }
    const uint8_t carried = tokens[current_].less_reading;
    const bool opens = carried != 0 ? carried == 2 : !held && (names_type_parameter(head) || less_site_reading(head));
    if (!opens && !held) {
        if (head.get_type() == node_type::identifier_expr) { static_cast<identifier_expr&>(head).less_compared = true; }
        else { static_cast<member_expr&>(head).less_compared = true; }
    }
    if (carried != 0) { return opens; }
    if (generic_text_readings_) {
        const source_location& at = tokens[current_].location;
        generic_text_readings_->push_back({{{}, static_cast<uint32_t>(at.line), static_cast<uint32_t>(at.column)}, 0, opens});
    }
    return opens;
}

// the name a head begins with: x, the A of A::B::x
static const identifier_expr* less_head_root(const jai::expression& a_head) {
    const jai::expression* e = &a_head;
    while (e->get_type() == node_type::member_expr && static_cast<const member_expr*>(e)->is_static) { e = static_cast<const member_expr*>(e)->object.get(); }
    return e && e->get_type() == node_type::identifier_expr ? static_cast<const identifier_expr*>(e) : nullptr;
}

bool parser::names_type_parameter(const jai::expression& a_head) const {
    if (generic_type_parameters_.empty()) { return false; }
    const identifier_expr* root = less_head_root(a_head);
    return root && !type_parameter_generic(root->name).empty();
}

std::string_view parser::type_parameter_generic(std::string_view a_name) const {
    for (size_t i = generic_type_parameters_.size(); i-- > 0;) {   // a generic method's own parameter hides its class's
        if (generic_type_parameters_[i].name == a_name) { return generic_type_parameters_[i].generic; }
    }
    return {};
}

// The reading of the site at the current '<': the one this pass was given, else type arguments (every generic use parses under
// it) until the pass's declarations answer. The site is recorded once, with what it asks.
bool parser::less_site_reading(const jai::expression& a_head) {
    const source_location& at = (*stream_)[current_].location;
    less_place place{std::string(at.filename), static_cast<uint32_t>(at.line), static_cast<uint32_t>(at.column)};
    if (const auto seen = less_site_index_.find(place); seen != less_site_index_.end()) { return less_sites_[seen->second].opens; }
    detail::less_query query;
    query.cls = std::string(enclosing_class_);
    for (const std::string& part : current_namespace_path_) { query.space += (query.space.empty() ? "" : "::") + part; }
    const identifier_expr* root = less_head_root(a_head);
    if (a_head.get_type() == node_type::identifier_expr) {
        query.form = root->binding.global_qualified ? detail::less_head::global : detail::less_head::bare;
        query.head = std::string(root->name);
    } else if (root && static_cast<const member_expr&>(a_head).is_static) {
        query.form = detail::less_head::qualified;
        for (const jai::expression* e = &a_head; e != root; e = static_cast<const member_expr*>(e)->object.get()) {
            query.head.insert(0, "::" + std::string(static_cast<const member_expr*>(e)->member));
        }
        query.head.insert(0, root->name);
    } else {
        query.form = detail::less_head::member;
        query.head = std::string(static_cast<const member_expr&>(a_head).member);
    }
    const std::string text = query.text();
    size_t asked = static_cast<size_t>(std::find(less_queries_.begin(), less_queries_.end(), text) - less_queries_.begin());
    if (asked == less_queries_.size()) { less_queries_.push_back(text); }
    const auto fixed = less_fixed_.find(place);
    bool opens = fixed == less_fixed_.end() || fixed->second;
    if (!less_in_pass_) { opens = detail::less_opens(detail::engine_access::less_than_answers(*engine_, {}, {text})[0], true); }
    less_site_index_.emplace(place, less_sites_.size());
    less_sites_.push_back({std::move(place), static_cast<uint32_t>(asked), opens});
    return opens;
}

size_t parser::type_arguments_end(size_t open, bool& split, bool placeholders) const {
    split = false;
    const std::vector<token>& tokens = *stream_;
    int depth = 0;
    uint64_t signatures = 0;   // bit d: the '<' that opened depth d follows `function`, so one parameter list may stand there
    for (size_t i = open; i < tokens.size(); ++i) {
        switch (tokens[i].type) {
            case token_type::less:
                ++depth;
                if (depth < 64) {
                    const bool callable = i > open && tokens[i - 1].type == token_type::function_keyword && callable_type_at(i - 1);
                    signatures = callable ? signatures | (1ull << depth) : signatures & ~(1ull << depth);
                }
                break;
            case token_type::left_paren: {   // function<R(A, B&)>: a signature's parameter list, which only a type spells
                if (depth < 1 || depth >= 64 || !((signatures >> depth) & 1)) { return SIZE_MAX; }
                signatures &= ~(1ull << depth);
                int parens = 0;
                for (; i < tokens.size(); ++i) {
                    const token_type t = tokens[i].type;
                    if (t == token_type::left_paren) { ++parens; continue; }
                    if (t == token_type::right_paren) { if (--parens == 0) { break; } continue; }
                    if (t != token_type::identifier && t != token_type::colon_colon && t != token_type::comma && t != token_type::less &&
                        t != token_type::greater && t != token_type::right_shift && t != token_type::ampersand && !is_type_keyword_token(t) &&
                        t != token_type::function_keyword && t != token_type::coroutine_keyword && t != token_type::const_keyword) { return SIZE_MAX; }
                }
                if (i >= tokens.size()) { return SIZE_MAX; }
                break;
            }
            case token_type::coroutine_keyword:   // coroutine<Y>: a type only before '<'
                if (depth == 0 || !callable_type_at(i)) { return SIZE_MAX; }
                break;
            case token_type::greater:
                if (--depth == 0) { return i + 1; }
                break;
            case token_type::right_shift:
                if (depth == 1) { split = true; return i; }
                depth -= 2;
                if (depth == 0) { return i + 1; }
                break;
            case token_type::identifier: case token_type::colon_colon: case token_type::comma: case token_type::int_keyword:
            case token_type::float_keyword: case token_type::string_keyword: case token_type::bool_keyword: case token_type::char_keyword:
            case token_type::array_keyword: case token_type::map_keyword: case token_type::shared_ptr_keyword:
            case token_type::weak_ptr_keyword: case token_type::var_keyword: case token_type::function_keyword:
                if (depth == 0) { return SIZE_MAX; }
                break;
            case token_type::ampersand:   // Box<int&>: no expression has '&' before '>' or ','; the type parse says what is wrong
                if (depth == 0 || !placeholders || i + 1 >= tokens.size() ||
                    (tokens[i + 1].type != token_type::greater && tokens[i + 1].type != token_type::right_shift && tokens[i + 1].type != token_type::comma)) { return SIZE_MAX; }
                break;
            case token_type::const_keyword:   // Box<const int>: no expression starts with const
                if (depth == 0 || !placeholders || (tokens[i - 1].type != token_type::less && tokens[i - 1].type != token_type::comma)) { return SIZE_MAX; }
                break;
            case token_type::void_keyword:   // function<void(A...)>: a signature's result is a type's spelling wherever it stands
                if (depth < 64 && ((signatures >> depth) & 1) && tokens[i - 1].type == token_type::less) { break; }
                [[fallthrough]];
            case token_type::auto_keyword:
                if (depth == 0 || !placeholders) { return SIZE_MAX; }
                break;
            default:
                return SIZE_MAX;
        }
    }
    return SIZE_MAX;
}

size_t parser::type_run_end(size_t at) const {
    const std::vector<token>& tokens = *stream_;
    if (at >= tokens.size()) { return SIZE_MAX; }
    bool split = false;
    switch (tokens[at].type) {
        case token_type::int_keyword: case token_type::float_keyword: case token_type::string_keyword: case token_type::bool_keyword:
        case token_type::char_keyword: case token_type::void_keyword: case token_type::auto_keyword: case token_type::var_keyword:
            return at + 1;
        case token_type::array_keyword: case token_type::map_keyword: case token_type::shared_ptr_keyword: case token_type::weak_ptr_keyword: {
            if (at + 1 >= tokens.size() || tokens[at + 1].type != token_type::less) { return SIZE_MAX; }
            const size_t end = type_arguments_end(at + 1, split, true);
            return split ? SIZE_MAX : end;
        }
        case token_type::identifier: {
            size_t after = at + 1;
            while (after + 1 < tokens.size() && tokens[after].type == token_type::colon_colon && tokens[after + 1].type == token_type::identifier) { after += 2; }
            if (after < tokens.size() && tokens[after].type == token_type::less) {
                const size_t end = type_arguments_end(after, split, true);
                if (end != SIZE_MAX && !split) { return end; }
            }
            return after;
        }
        default:
            return SIZE_MAX;
    }
}

// A declaration's type parameters: names, bounds (T : Base<T>) and whatever else the declaration reports by name
size_t parser::type_parameters_end(size_t open) const {
    const std::vector<token>& tokens = *stream_;
    if (open >= tokens.size() || tokens[open].type != token_type::less) { return SIZE_MAX; }
    int depth = 0;
    for (size_t i = open; i < tokens.size(); ++i) {
        switch (tokens[i].type) {
            case token_type::less: ++depth; break;
            case token_type::greater:
                if (--depth == 0) { return i + 1; }
                break;
            case token_type::right_shift:
                depth -= 2;
                if (depth == 0) { return i + 1; }
                if (depth < 0) { return SIZE_MAX; }
                break;
            case token_type::identifier: case token_type::colon_colon: case token_type::comma: case token_type::colon: case token_type::equal:
            case token_type::dot: case token_type::int_keyword: case token_type::float_keyword: case token_type::string_keyword:
            case token_type::bool_keyword: case token_type::char_keyword: case token_type::array_keyword: case token_type::map_keyword:
            case token_type::shared_ptr_keyword: case token_type::weak_ptr_keyword: case token_type::var_keyword: case token_type::function_keyword:
            case token_type::auto_keyword: case token_type::void_keyword: case token_type::class_keyword: case token_type::integer_literal:
                break;
            default:
                return SIZE_MAX;
        }
    }
    return SIZE_MAX;
}

size_t parser::attributes_end(size_t at) const {
    const std::vector<token>& tokens = *stream_;
    while (at + 4 < tokens.size() && tokens[at].type == token_type::left_bracket && tokens[at + 1].type == token_type::left_bracket &&
           tokens[at + 2].type == token_type::identifier && tokens[at + 3].type == token_type::right_bracket &&
           tokens[at + 4].type == token_type::right_bracket) {
        at += 5;
    }
    return at;
}

size_t parser::generic_function_head(size_t at, bool member) const {
    if (pushed_back_token_) { return SIZE_MAX; }
    const std::vector<token>& tokens = *stream_;
    const auto names_list = [&](size_t name) {
        if (name + 1 >= tokens.size() || tokens[name].type != token_type::identifier || tokens[name + 1].type != token_type::less) { return false; }
        const size_t close = type_parameters_end(name + 1);
        return close != SIZE_MAX && close < tokens.size() && tokens[close].type == token_type::left_paren;
    };
    at = attributes_end(at);
    bool coroutine = false;
    for (; at < tokens.size(); ++at) {
        if (tokens[at].type == token_type::coroutine_keyword) { coroutine = true; continue; }
        if (!member || (tokens[at].type != token_type::static_keyword && tokens[at].type != token_type::override_keyword)) { break; }
    }
    if (at >= tokens.size()) { return SIZE_MAX; }
    if (tokens[at].type == token_type::function_keyword) { return names_list(at + 1) ? at + 1 : SIZE_MAX; }
    size_t name = type_run_end(at);
    if (name != SIZE_MAX && name < tokens.size() && tokens[name].type == token_type::ampersand) { ++name; }
    if (name != SIZE_MAX && names_list(name)) { return name; }
    return coroutine && names_list(at) ? at : SIZE_MAX;   // coroutine each<T>(...): the bare head
}

bool parser::generic_parameters(detail::generic_definition& definition, size_t open, size_t& list_end) {
    const std::vector<token>& tokens = *stream_;
    const std::string generic(definition.name);
    const auto fail = [&](const std::string& message, const token& at) {
        report_error(message, at);
        return false;
    };
    size_t i = open + 1;
    if (tokens[i].type == token_type::greater) {
        return fail("generic '" + generic + "' lists no type parameter: name at least one (" + generic + "<T>)", tokens[i]);
    }
    for (;;) {
        const token& t = tokens[i];
        const token& next = tokens[i + 1 < tokens.size() ? i + 1 : i];
        if (t.type == token_type::class_keyword || (t.type == token_type::identifier && t.lexeme == "typename" && next.type == token_type::identifier)) {
            return fail("a type parameter is its name alone: " + generic + "<T>, not <" + std::string(t.lexeme) + " T>", t);
        }
        if (t.type != token_type::identifier || next.type == token_type::less || next.type == token_type::colon_colon) {
            if (is_type_keyword_token(t.type) && next.type == token_type::identifier) {
                return fail("'" + generic + "' declares a non-type parameter ('" + std::string(t.lexeme) + " " + std::string(next.lexeme) +
                            "'): a generic's parameters are types (" + generic + "<T>)", t);
            }
            if (is_type_keyword_token(t.type) || t.type == token_type::identifier) {
                return fail("'" + generic + "' names a type where a type parameter belongs: specialization is not supported (declare " + generic +
                            "<T> once, for every T)", t);
            }
            return fail("expected a type parameter's name in the list of '" + generic + "'", t);
        }
        if (next.type == token_type::identifier) {
            return fail("'" + generic + "' declares a non-type parameter ('" + std::string(t.lexeme) + " " + std::string(next.lexeme) +
                        "'): a generic's parameters are types (" + generic + "<T>)", t);
        }
        if (next.type == token_type::equal) {
            return fail("default type arguments are not supported: declare '" + std::string(t.lexeme) + "' alone and name the argument at each use", next);
        }
        if (next.type == token_type::dot) {
            return fail("variadic type parameters are not supported: list each parameter of '" + generic + "'", next);
        }
        if (t.lexeme == definition.name) {
            return fail("'" + generic + "' is the generic's own name: its type parameter needs another", t);
        }
        for (const auto& earlier : definition.parameters) {
            if (earlier.name == t.lexeme) { return fail("duplicate type parameter '" + std::string(t.lexeme) + "' in '" + generic + "'", t); }
        }
        if (const std::string_view enclosing = type_parameter_generic(t.lexeme); !enclosing.empty()) {
            return fail("'" + std::string(t.lexeme) + "' is a type parameter of '" + std::string(enclosing) + "': the generic method '" + generic +
                        "' cannot declare it again; give its parameter another name (" + generic + "<U>)", t);
        }
        detail::generic_parameter parameter;
        parameter.name = symbolizer_->intern_with_view(t.lexeme).second;
        parameter.name_id = get_symbol_id(t);
        parameter.location = t.location;
        ++i;
        bool closed = false;
        if (tokens[i].type == token_type::colon) {
            const token& colon = tokens[i];
            int depth = 0;
            for (++i; i < tokens.size(); ++i) {
                const token_type k = tokens[i].type;
                if (depth == 0 && (k == token_type::comma || k == token_type::greater)) { break; }
                if (k == token_type::less) { ++depth; }
                else if (k == token_type::greater) { --depth; }
                else if (k == token_type::right_shift) {
                    if (depth == 1) {   // the bound's own '>' and the list's
                        parameter.bound.emplace_back(token_type::greater, ">", tokens[i].location);
                        closed = true;
                        ++i;
                        break;
                    }
                    depth -= 2;
                    parameter.bound.emplace_back(token_type::greater, ">", tokens[i].location);
                    parameter.bound.emplace_back(token_type::greater, ">", tokens[i].location);
                    continue;
                }
                else if (k != token_type::identifier && k != token_type::colon_colon && k != token_type::comma && !is_type_keyword_token(k)) {
                    return fail("expected a class after ':': '" + std::string(parameter.name) + " : Base' bounds " + std::string(parameter.name) + " by a class", tokens[i]);
                }
                parameter.bound.push_back(tokens[i]);
            }
            if (parameter.bound.empty() || parameter.bound.front().type != token_type::identifier) {
                return fail("expected a class after ':': '" + std::string(parameter.name) + " : Base' bounds " + std::string(parameter.name) + " by a class",
                            parameter.bound.empty() ? colon : parameter.bound.front());
            }
            if (parameter.bound.size() == 1 && parameter.bound.front().lexeme == parameter.name) {
                return fail("'" + std::string(parameter.name) + "' is bounded by itself in '" + generic + "': a bound names the class " + std::string(parameter.name) +
                            " must be or derive from (" + std::string(parameter.name) + " : Base)", parameter.bound.front());
            }
        }
        definition.parameters.push_back(std::move(parameter));
        if (closed) { list_end = i; return true; }
        if (i < tokens.size() && tokens[i].type == token_type::comma) { ++i; continue; }
        if (i < tokens.size() && tokens[i].type == token_type::greater) { list_end = i + 1; return true; }
        return fail("expected ',' or '>' after type parameter '" + std::string(definition.parameters.back().name) + "'", tokens[i < tokens.size() ? i : tokens.size() - 1]);
    }
}

// From the end of the type parameters to past the body's closing brace
bool parser::generic_extent(detail::generic_kind kind, size_t list_end, size_t& end) {
    const std::vector<token>& tokens = *stream_;
    const char* const expected = kind == detail::generic_kind::class_type ? "expected '{' before class body" : "expected '{' before function body";
    size_t i = list_end;
    size_t depth = 0;
    for (; i < tokens.size(); ++i) {   // the head: a parameter list, a base list, a trailing return type
        const token_type k = tokens[i].type;
        if (k == token_type::left_paren || k == token_type::left_bracket) { ++depth; }
        else if (k == token_type::right_paren || k == token_type::right_bracket) { if (depth > 0) { --depth; } }
        else if (depth == 0 && k == token_type::left_brace) { break; }
        else if (k == token_type::eof || (depth == 0 && (k == token_type::semicolon || k == token_type::right_brace))) {
            report_error(expected, tokens[i]);
            return false;
        }
    }
    for (depth = 0; i < tokens.size(); ++i) {
        const token_type k = tokens[i].type;
        if (k == token_type::left_brace) { ++depth; }
        else if (k == token_type::right_brace) {
            if (--depth == 0) { end = i + 1; return true; }
        }
    }
    report_error(kind == detail::generic_kind::class_type ? "expected '}' after class body" : "expected '}' after block", tokens.back());
    return false;
}

// A constructor and an operator are no generics, as in this version a lambda is not: Box<T>(T x) and operator+<T>(T x) in a
// class say so, and so does a generic class's constructor spelled with the class's own parameters (Pair<K, V>(...))
bool parser::refuse_generic_member_head(std::string_view class_name) {
    if (pushed_back_token_) { return false; }
    const std::vector<token>& tokens = *stream_;
    size_t at = attributes_end(current_);
    while (at < tokens.size() && (tokens[at].type == token_type::static_keyword || tokens[at].type == token_type::override_keyword ||
                                  tokens[at].type == token_type::coroutine_keyword)) { ++at; }
    const auto listed = [&](size_t open) {   // the type parameters at `open` and a parameter list after them
        const size_t close = open < tokens.size() && tokens[open].type == token_type::less ? type_parameters_end(open) : SIZE_MAX;
        return close != SIZE_MAX && close < tokens.size() && tokens[close].type == token_type::left_paren ? close : SIZE_MAX;
    };
    if (const size_t close = at + 1 < tokens.size() && tokens[at].type == token_type::identifier && tokens[at].lexeme == class_name ? listed(at + 1) : SIZE_MAX;
        close != SIZE_MAX) {
        std::vector<std::string_view> written, declared;   // Pair<K, V>: the class's own parameters, in order
        for (size_t i = at + 2; i < close; i += 2) { written.push_back(tokens[i].lexeme); }
        for (const auto& parameter : generic_type_parameters_) { if (parameter.generic == class_name) { declared.push_back(parameter.name); } }
        const bool own = !declared.empty() && written == declared;
        std::string instance(class_name);
        for (size_t i = 0; i < declared.size(); ++i) { instance += (i ? ", " : "<") + std::string(declared[i]) + (i + 1 == declared.size() ? ">" : ""); }
        report_error(own ? "a constructor is named by its class's bare name: write " + std::string(class_name) + "(...); inside the class, " +
                               std::string(class_name) + " is " + instance
                         : "a constructor takes no type parameters: give the class them (class " + std::string(class_name) +
                               "<T>), or declare a constructor for each type it takes", tokens[at + 1]);
        current_ = close;
        return true;
    }
    size_t name = type_run_end(at);
    if (name != SIZE_MAX && name < tokens.size() && tokens[name].type == token_type::ampersand) { ++name; }
    if (name == SIZE_MAX || name + 1 >= tokens.size() || tokens[name].type != token_type::identifier || tokens[name].lexeme != "operator") { return false; }
    size_t open = name + 2;   // past the operator's own token, or its two: () and []
    if ((tokens[name + 1].type == token_type::left_paren && open < tokens.size() && tokens[open].type == token_type::right_paren) ||
        (tokens[name + 1].type == token_type::left_bracket && open < tokens.size() && tokens[open].type == token_type::right_bracket)) { ++open; }
    if (listed(open) == SIZE_MAX) { return false; }
    std::string spelled = "operator";
    for (size_t i = name + 1; i < open; ++i) { spelled += tokens[i].lexeme; }
    report_error("an operator takes no type parameters: give the class them (class " + std::string(class_name) + "<T>), or declare " + spelled +
                 " for each type it takes", tokens[open]);
    current_ = open;
    return true;
}

// A type parameter's name is reserved in its generic: an instance replaces every bare use of it, so a variable, a parameter, a
// field or a method of that name would not survive (a member read, x.T, is no use of the parameter)
bool parser::reserved_parameter_names(const detail::generic_definition& definition) {
    const std::vector<token>& tokens = definition.tokens;
    for (size_t i = 1; i + 1 < tokens.size(); ++i) {
        if (tokens[i].type != token_type::identifier || (i > definition.name_token && i < definition.list_end)) { continue; }
        const bool parameter = std::any_of(definition.parameters.begin(), definition.parameters.end(),
            [&](const detail::generic_parameter& p) { return p.name == tokens[i].lexeme; });
        if (!parameter) { continue; }
        const token& before = tokens[i - 1];
        const token_type after = tokens[i + 1].type;
        const bool names_type = before.type == token_type::identifier || before.type == token_type::const_keyword ||
                                (is_type_keyword_token(before.type) && before.type != token_type::array_keyword && before.type != token_type::map_keyword &&
                                 before.type != token_type::shared_ptr_keyword && before.type != token_type::weak_ptr_keyword);
        const bool closes_type = before.type == token_type::greater || before.type == token_type::right_shift || before.type == token_type::ampersand;
        const bool ends_declarator = after == token_type::semicolon || after == token_type::equal || after == token_type::comma ||
                                     after == token_type::right_paren || after == token_type::colon;
        const bool opens_declarator = after == token_type::left_paren || after == token_type::left_brace;
        if ((names_type && (ends_declarator || opens_declarator)) || (closes_type && ends_declarator)) {
            report_error("'" + std::string(tokens[i].lexeme) + "' is a type parameter of '" + std::string(definition.name) + "': a declaration cannot reuse its name", tokens[i]);
            return false;
        }
    }
    return true;
}

// A generic's text (detail::generic_instance_tokens: program-scope text, in its namespace or its class) parsed here, in place of
// the stream; null when it reports an error
declaration_ptr parser::parse_generic_text(const std::vector<token>& text, detail::generic_definition* definition) {
    const std::vector<token>* saved_stream = stream_;
    const size_t saved_current = current_;
    const std::optional<token> saved_pushed_back = pushed_back_token_;
    std::vector<generic_use> saved_uses = std::move(generic_uses_);
    const size_t saved_generics = file_generics_.size();
    std::vector<std::string> saved_namespace = std::move(current_namespace_path_);
    std::vector<function_scope> saved_scopes = std::move(function_scope_stack_);
    std::vector<declared_name> saved_block_names = std::move(program_block_names_);
    std::vector<size_t> saved_block_marks = std::move(program_block_marks_);
    const std::string saved_include = std::exchange(included_as_, {});
    const include_names* const saved_around = std::exchange(around_, nullptr);
    std::vector<template_barrier> saved_barriers = std::move(template_barriers_);
    const jump_targets saved_jumps = jumps_;
    const int saved_nesting = nesting_depth_;
    const size_t saved_boundary = slot_lookup_boundary_;
    const default_argument* const saved_default = std::exchange(default_argument_, nullptr);
    const bool saved_flags[] = {in_switch_case_, in_coroutine_, in_constructor_, returns_reference_, coroutine_body_pending_, returns_value_};
    generic_uses_.clear(); current_namespace_path_.clear(); function_scope_stack_.clear(); template_barriers_.clear();
    program_block_names_.clear(); program_block_marks_.clear();
    jumps_ = {}; nesting_depth_ = 0; slot_lookup_boundary_ = 0;
    in_switch_case_ = in_coroutine_ = in_constructor_ = returns_reference_ = coroutine_body_pending_ = returns_value_ = false;
    stream_ = &text; current_ = 0; pushed_back_token_.reset();
    const size_t errors_before = errors_.size();
    std::map<std::string, std::string> saved_answers = std::exchange(class_answers_, {});   // it holds what this text asks
    std::vector<less_site> readings;
    const std::vector<type_parameter_name> saved_parameters = generic_type_parameters_;   // a generic class's stay types in its generic methods
    std::vector<less_site>* const saved_readings = generic_text_readings_;
    if (definition) {
        for (const auto& parameter : definition->parameters) { generic_type_parameters_.push_back({parameter.name, definition->name}); }
        generic_text_readings_ = &readings;
    }
    auto parsed = declaration();
    generic_type_parameters_ = saved_parameters;
    generic_text_readings_ = saved_readings;
    if (definition) { for (const auto& [asked, answer] : class_answers_) { if (!answer.empty()) { definition->class_answers.emplace(asked, answer); } } }
    class_answers_.merge(saved_answers);
    if (definition) {   // each site's reading rides its '<': an instance's parse reads the text as its declaration did
        for (const less_site& site : readings) {
            for (token& t : definition->tokens) {
                if (t.type == token_type::less && t.location.line == site.at.line && t.location.column == site.at.column) { t.less_reading = site.opens ? 2 : 1; }
            }
        }
    }
    if (parsed && errors_.size() == errors_before && !is_at_end()) { report_error("unexpected text after the generic's declaration", peek()); }
    stream_ = saved_stream; current_ = saved_current; pushed_back_token_ = saved_pushed_back;
    generic_uses_ = std::move(saved_uses);
    current_namespace_path_ = std::move(saved_namespace);
    function_scope_stack_ = std::move(saved_scopes);
    program_block_names_ = std::move(saved_block_names);
    program_block_marks_ = std::move(saved_block_marks);
    included_as_ = saved_include;
    around_ = saved_around;
    template_barriers_ = std::move(saved_barriers);
    jumps_ = saved_jumps; nesting_depth_ = saved_nesting; slot_lookup_boundary_ = saved_boundary; default_argument_ = saved_default;
    in_switch_case_ = saved_flags[0]; in_coroutine_ = saved_flags[1]; in_constructor_ = saved_flags[2];
    returns_reference_ = saved_flags[3]; coroutine_body_pending_ = saved_flags[4]; returns_value_ = saved_flags[5];
    paren_close_.erase(&text);
    file_generics_.resize(saved_generics);   // the caller drops the text's parse, and with it every generic the text declares
    if (!parsed) {
        if (errors_.size() == errors_before) { report_error_at(format_error(parsed, *symbolizer_), text.front().location); }
        return nullptr;
    }
    return errors_.size() == errors_before ? std::move(parsed.value()) : nullptr;
}

checked_result<declaration_ptr> parser::generic_declaration(const generic_site& site) {
    const std::vector<token>& tokens = *stream_;
    const token name = tokens[site.name_at];
    const bool is_class = site.kind == detail::generic_kind::class_type;
    if (reject_using_name(name, is_class ? "class" : site.kind == detail::generic_kind::method ? "member" : "function")) {
        return make_error_code(parse_error_code::syntax_error);
    }
    auto definition = std::make_shared<detail::generic_definition>();
    definition->kind = site.kind;
    for (size_t at = site.begin; at + 4 < tokens.size() && tokens[at].type == token_type::left_bracket && tokens[at + 1].type == token_type::left_bracket; at += 5) {
        if (tokens[at + 2].lexeme == "warn_mode") { definition->check_mode = check_mode_attr_warn; }
        else if (tokens[at + 2].lexeme == "strict_mode") { definition->check_mode = check_mode_attr_strict; }
    }
    file_generics_.push_back(definition.get());
    definition->name = symbolizer_->intern_with_view(name.lexeme).second;
    definition->space = std::string(site.space);
    definition->owner = std::string(site.owner);
    definition->visibility = site.visibility;
    definition->location = name.location;
    size_t list_end = type_parameters_end(site.name_at + 1);
    size_t end = 0;
    if (list_end == SIZE_MAX) {
        report_error("expected '>' after the type parameters of '" + std::string(name.lexeme) + "'", tokens[site.name_at + 1]);
        return make_error_code(parse_error_code::syntax_error);
    }
    if (!is_class && tokens[list_end].type != token_type::left_paren) {
        report_error("expected '(' after the type parameters of '" + std::string(name.lexeme) + "'", tokens[list_end]);
        return make_error_code(parse_error_code::syntax_error);
    }
    if (!generic_extent(site.kind, list_end, end)) { return make_error_code(parse_error_code::syntax_error); }
    const auto refuse = [&](const std::string& message, const token& at) {
        report_error(message, at);
        current_ = end;
        return make_error_code(parse_error_code::syntax_error);
    };
    if (site.kind != detail::generic_kind::method && in_block()) { refuse_in_block("generic", name); }
    if (!generic_parameters(*definition, site.name_at + 1, list_end)) {
        current_ = end;
        return make_error_code(parse_error_code::syntax_error);
    }
    for (const auto& parameter : definition->parameters) {   // a bound is a type's text: a parameter there takes no type arguments either
        for (size_t i = 0; i + 1 < parameter.bound.size(); ++i) {
            const token& named = parameter.bound[i];
            if (named.type != token_type::identifier || parameter.bound[i + 1].type != token_type::less || (i > 0 && parameter.bound[i - 1].type == token_type::colon_colon)) { continue; }
            const bool own = std::any_of(definition->parameters.begin(), definition->parameters.end(), [&](const detail::generic_parameter& p) { return p.name == named.lexeme; });
            const std::string_view generic = own ? definition->name : type_parameter_generic(named.lexeme);
            if (!generic.empty()) { return refuse(detail::no_type_arguments_text(named.lexeme, detail::plain_type_kind::type_parameter, generic), named); }
        }
    }
    if (site.kind == detail::generic_kind::method) {
        for (size_t i = site.begin; i < end && tokens[i].type != token_type::left_brace; ++i) {
            if (i >= site.name_at && i < list_end) { continue; }
            if (tokens[i].type == token_type::static_keyword && i < site.name_at) { definition->is_static = true; }
            if (tokens[i].type == token_type::override_keyword) {
                return refuse("generic method '" + std::string(name.lexeme) + "' cannot be marked override: a generic method is not virtual (the receiver's class as the checker knows it picks the instance)", tokens[i]);
            }
        }
    }
    definition->tokens.assign(tokens.begin() + static_cast<std::ptrdiff_t>(site.begin), tokens.begin() + static_cast<std::ptrdiff_t>(end));
    detail::own_token_text(*definition, *symbolizer_);
    definition->name_token = static_cast<uint32_t>(site.name_at - site.begin);
    definition->list_end = static_cast<uint32_t>(list_end - site.begin);
    if (!reserved_parameter_names(*definition)) {
        current_ = end;
        return make_error_code(parse_error_code::syntax_error);
    }
    const declaration_ptr parsed = parse_generic_text(detail::generic_instance_tokens(*definition, {}, definition->name, *symbolizer_), definition.get());
    definition->stamp = detail::generic_stamp(definition->tokens, definition->class_answers);
    current_ = end;
    if (!parsed) { return make_error_code(parse_error_code::syntax_error); }
    detail::collect_unit_imports({parsed}, definition->imports);
    if (is_class) {
        const jai::declaration* d = parsed.get();
        while (d && d->get_type() == node_type::namespace_decl && !static_cast<const namespace_decl*>(d)->declarations.empty()) {
            d = static_cast<const namespace_decl*>(d)->declarations.front().get();
        }
        if (d && d->get_type() == node_type::class_decl) {
            const auto& declared = static_cast<const class_decl&>(*d);
            for (const auto& member : declared.members) {
                if (!member.declaration) { continue; }
                if (member.declaration->get_type() == node_type::variable_decl) {
                    definition->member_variables.push_back(static_cast<const variable_decl&>(*member.declaration).name);
                } else if (member.declaration->get_type() == node_type::function_decl) {
                    definition->member_functions.push_back(static_cast<const function_decl&>(*member.declaration).name);
                } else if (member.declaration->get_type() == node_type::generic_decl) {
                    definition->member_functions.push_back(static_cast<const generic_decl&>(*member.declaration).definition->name);
                }
            }
            for (const std::string_view base : declared.base_classes) { definition->bases.emplace_back(base.substr(0, base.find('<'))); }
        }
    }
    if (!is_class) {
        const jai::declaration* d = parsed.get();
        while (d && d->get_type() == node_type::namespace_decl && !static_cast<const namespace_decl*>(d)->declarations.empty()) {
            d = static_cast<const namespace_decl*>(d)->declarations.front().get();
        }
        if (d && d->get_type() == node_type::class_decl && !static_cast<const class_decl*>(d)->members.empty()) {
            d = static_cast<const class_decl*>(d)->members.front().declaration.get();
        }
        if (!d || d->get_type() != node_type::function_decl) {
            return refuse("generic '" + std::string(name.lexeme) + "' is not a function declaration", name);
        }
        for (const auto& p : static_cast<const function_decl*>(d)->parameters) {
            definition->values.push_back({p.type, p.is_reference, p.default_value != nullptr});
        }
    }
    auto generic = std::make_shared<generic_decl>(name.location, std::move(definition));
    generic->check_mode_attr = generic->definition->check_mode;   // a leading one is the file's, as a plain declaration's is
    return declaration_ptr(std::move(generic));
}

// callee<T1, T2>(args) is callee(T1, T2, args): each type argument a type value (cast_expr::type_value), which a host takes
// as a jai::script_type and the checker folds into the name when the callee is a generic (callee<T1, T2>)
JAI_NOINLINE checked_result<expression_ptr> parser::type_argument_call(expression_ptr callee) {
    if (callee->get_type() == node_type::identifier_expr) {
        const std::string_view name = static_cast<const identifier_expr&>(*callee).name;
        if (const std::string_view generic = type_parameter_generic(name); !generic.empty()) {
            report_error_at(detail::no_type_arguments_text(name, detail::plain_type_kind::type_parameter, generic), callee->location);
            return make_error_code(parse_error_code::syntax_error);
        }
    }
    const token open = advance();   // '<'
    std::vector<type_info_ptr> types;
    std::vector<source_location> places;
    do {
        places.push_back(peek().location);
        JAISCRIPT_TRY_ASSIGN(type_info_ptr type, parse_type());   // never auto or void: type_arguments_ahead admits neither
        types.push_back(std::move(type));
    } while (match(token_type::comma));
    if (types.size() > UINT8_MAX) {
        report_error("a call takes at most 255 type arguments", previous());
        return make_error_code(parse_error_code::syntax_error);
    }
    consume_greater_in_generic("expected '>' after type arguments");
    if (!check(token_type::left_paren)) { return generic_instance_reference(std::move(callee), std::move(types), open); }
    advance();   // '('
    std::vector<expression_ptr> type_values;
    for (size_t i = 0; i < types.size(); ++i) {
        auto value = std::make_shared<cast_expr>(places[i], types[i], false,
            std::make_shared<literal_expr>(places[i], script_value(script_value::ast_literal_tag{}, std::monostate{})));
        value->type_value = true;
        type_values.push_back(std::move(value));
    }
    JAISCRIPT_TRY_ASSIGN(expression_ptr call, finish_call(std::move(callee)));
    auto* c = static_cast<call_expr*>(call.get());
    c->arguments.insert(c->arguments.begin(), std::make_move_iterator(type_values.begin()), std::make_move_iterator(type_values.end()));
    c->type_argument_count = static_cast<uint8_t>(type_values.size());
    return call;
}

// Name<Args>{...}, Name<Args>::member and Name<Args> where a value stands name a generic class's instance as a class's own name
// would; a generic function's instance is no value, which the check says once it knows what the name declares
JAI_NOINLINE checked_result<expression_ptr> parser::generic_instance_reference(expression_ptr callee, std::vector<type_info_ptr> arguments, const token& at) {
    std::string generic;
    bool named = true;
    for (const jai::expression* e = callee.get(); e;) {
        if (e->get_type() == node_type::identifier_expr) {
            generic.insert(0, static_cast<const identifier_expr*>(e)->name);
            break;
        }
        if (e->get_type() != node_type::member_expr || !static_cast<const member_expr*>(e)->is_static) { named = false; break; }
        generic.insert(0, "::" + std::string(static_cast<const member_expr*>(e)->member));
        e = static_cast<const member_expr*>(e)->object.get();
    }
    if (!named) {   // a receiver's generic method: the receiver's class, which picks the instance, is no parse fact
        const auto* m = static_cast<const member_expr*>(callee.get());
        const std::string spelled = type_info::instance_name(m->member, arguments);
        report_error(detail::generic_method_value_text(spelled, m->member, detail::method_value_receiver(m), spelled), at);
        return make_error_code(parse_error_code::syntax_error);
    }
    const bool qualified = callee->get_type() == node_type::member_expr;
    const std::string_view last = qualified ? static_cast<const member_expr*>(callee.get())->member : static_cast<const identifier_expr*>(callee.get())->name;
    const auto [id, view] = symbolizer_->intern_with_view(type_info::instance_name(last, arguments));
    note_generic_use(generic, std::move(arguments), callee->location, !(check(token_type::left_brace) || check(token_type::colon_colon)));
    if (qualified) {
        return expression_ptr(std::make_shared<member_expr>(callee->location, static_cast<const member_expr*>(callee.get())->object, view, id, false, true));
    }
    auto name = std::make_shared<identifier_expr>(callee->location, view, id);
    resolve_name(*name);
    return expression_ptr(std::move(name));
}

checked_result<type_info_ptr> parser::parse_type_text(std::vector<declaration_ptr>& requests) {
    stack_.arm();
    auto type = parse_type();
    if (type && !is_at_end()) {
        report_error("expected a class", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (type && errors_.empty()) { flush_generic_uses(requests); }
    return type;
}

void parser::note_generic_use(std::string_view generic, std::vector<type_info_ptr> arguments, const source_location& at, bool as_value) {
    const std::string_view generic_view = symbolizer_->intern_with_view(generic).second;
    const auto [name_id, name_view] = symbolizer_->intern_with_view(detail::generic_instance_name(generic, arguments));
    generic_uses_.push_back({name_view, name_id, generic_view, std::move(arguments), at, as_value});
}

void parser::flush_generic_uses(std::vector<declaration_ptr>& out) {
    for (auto& use : generic_uses_) {
        if (!requested_instances_.insert(use.name_id).second) { continue; }
        auto request = std::make_shared<generic_instance_decl>(use.at, use.name, use.name_id);
        request->generic = use.generic;
        request->arguments = std::move(use.arguments);
        request->as_value = use.as_value;
        out.push_back(std::move(request));
    }
    generic_uses_.clear();
}

JAI_NOINLINE checked_result<expression_ptr> parser::postfix_rest(expression_ptr expr, size_t chain_start, bool chain_starts_clean) {
    std::vector<size_t> null_links;   // the ?. tokens of this chain
    while (postfix_operator_ahead(expr)) {
        JAISCRIPT_TRY_ASSIGN(expr, postfix_operator(std::move(expr), null_links));
    }
    if (!null_links.empty() && chain_starts_clean && !pushed_back_token_) { return null_chain_rest(chain_start, null_links, expr); }
    return expr;
}

JAI_NOINLINE checked_result<expression_ptr> parser::postfix_operator(expression_ptr expr, std::vector<size_t>& null_links) {
    if (match(token_type::left_paren)) { return finish_call(std::move(expr)); }
    if (match(token_type::left_brace)) { return brace_construction(std::move(expr)); }
    if (match(token_type::dot) || match(token_type::question_dot)) {
        bool is_null_safe = (previous().type == token_type::question_dot);
        if (is_null_safe && !pushed_back_token_) { null_links.push_back(current_ - 1); }
        JAISCRIPT_TRY_ASSIGN(expr, finish_member_access(std::move(expr), false));
        if (is_null_safe) {
            static_cast<member_expr*>(expr.get())->null_safe = true;
        }
        return expr;
    }
    if (match(token_type::arrow)) { return finish_member_access(std::move(expr), true); }
    if (match(token_type::colon_colon)) { return static_member_access(std::move(expr)); }
    if (match(token_type::left_bracket)) { return subscript(std::move(expr)); }
    if (check(token_type::less)) { return type_argument_call(std::move(expr)); }
    advance();
    const token& op = previous();   // postfix increment/decrement
    if (expr->get_type() != node_type::identifier_expr) {
        return desugar_incdec(op, expr, true);
    }
    return std::make_shared<unary_expr>(op.location, op, expr, true);  // true = postfix
}

// Brace initialization: Type{args...}, only after a type name, bare or qualified (shop::Item{}, shop::Shelf<int>{})
JAI_NOINLINE checked_result<expression_ptr> parser::brace_construction(expression_ptr expr) {
    std::string name;
    const jai::expression* head = expr.get();
    while (head->get_type() == node_type::member_expr && static_cast<const member_expr*>(head)->is_static) {
        name.insert(0, "::" + std::string(static_cast<const member_expr*>(head)->member));
        head = static_cast<const member_expr*>(head)->object.get();
    }
    if (head->get_type() == node_type::identifier_expr) {
        name.insert(0, static_cast<const identifier_expr*>(head)->name);
        JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(true));
        auto type_info = store_type_info(type_info::make_object(*symbolizer_, name));
        return std::make_shared<new_expr>(head->location, type_info, std::move(arguments));
    }
    report_error("expected ';' after expression", previous());   // `i++ {`: only a type name takes a brace initializer
    return make_error_code(parse_error_code::syntax_error);
}

// Static member access or namespace member access; keywords are member names too (namespace members). No other token is a
// name: a literal's lexeme dies with the lexer, and a node keeps its name's text
JAI_NOINLINE checked_result<expression_ptr> parser::static_member_access(expression_ptr expr) {
    if (!check(token_type::identifier) && !is_keyword_word(peek().type)) {
        report_error("expected member name after '::'", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    const token name = advance();
    names_past_a_class_ = true;
    if (unit_classes_ && nested_class_named(name.lexeme)) {
        if (const std::string cls = detail::static_path_of(expr.get()); !cls.empty()) {
            if (const std::string member = class_member(cls, name.lexeme); names_a_class(member)) {
                const auto [nested_id, nested] = symbolizer_->intern_with_view(nested_class(member, name));
                return std::make_shared<identifier_expr>(name.location, nested, nested_id);
            }
        }
    }
    return std::make_shared<member_expr>(name.location, expr, name.lexeme, get_symbol_id(name), false, true);
}

JAI_NOINLINE checked_result<expression_ptr> parser::subscript(expression_ptr expr) {
    JAISCRIPT_TRY_ASSIGN(expression_ptr index, expression());
    JAISCRIPT_TRY(expect(token_type::right_bracket, "expected ']' after array index"));
    return subscript_node(std::move(expr), std::move(index), previous().location);
}

// The rewrite's conditional, and the lambda an impure base binds through, are the chain's own: texts name the chain and no trace a frame
// of the lambda
void parser::mark_null_chain(jai::expression* rewritten) {
    if (rewritten->get_type() == node_type::ternary_expr) {
        static_cast<ternary_expr*>(rewritten)->null_chain = ternary_expr::chain_test;
    } else if (rewritten->get_type() == node_type::call_expr) {
        auto* call = static_cast<call_expr*>(rewritten);
        if (!call->callee || call->callee->get_type() != node_type::lambda_expr) { return; }
        auto* lambda = static_cast<lambda_expr*>(call->callee.get());
        lambda->null_chain = true;
        const ast_node* body = lambda->body.get();   // lambda_expression_body: one return of the conditional
        if (body && body->get_type() == node_type::block_stmt) {
            const auto& declarations = static_cast<const block_stmt*>(body)->declarations;
            body = declarations.size() == 1 ? declarations.front().get() : nullptr;
        }
        if (body && body->get_type() == node_type::statement_decl) { body = static_cast<const statement_decl*>(body)->statement.get(); }
        const jai::expression* value = body && body->get_type() == node_type::return_stmt ? static_cast<const return_stmt*>(body)->value.get() : nullptr;
        if (value && value->get_type() == node_type::ternary_expr) {
            const_cast<ternary_expr*>(static_cast<const ternary_expr*>(value))->null_chain = ternary_expr::chain_lambda_test;
        }
    }
}

// a?.b.c: a null before the ?. skips the rest of the chain, which then yields null (JavaScript's and C#'s optional chaining). The
// last ?. a plain link follows (one more than its member and that member's call) is rewritten over the tokens: a base that runs no
// code reads twice, `(null != base) ? base.rest : null`; any other base is evaluated once into an arrow function's parameter,
// `((p) => (null != p) ? p.rest : null)(base)`. Each part parses again, so an earlier ?. in it is rewritten the same way.
checked_result<expression_ptr> parser::null_chain_rest(size_t chain_start, const std::vector<size_t>& links, expression_ptr expr) {
    const std::vector<token>& tokens = *stream_;
    size_t chain_end = current_;
    auto group_end = [&](size_t at) {   // past the balanced group opened at `at`
        size_t depth = 0;
        for (size_t i = at; i < chain_end; ++i) {
            if (tokens[i].type == token_type::left_paren || tokens[i].type == token_type::left_bracket || tokens[i].type == token_type::left_brace) { ++depth; }
            else if (tokens[i].type == token_type::right_paren || tokens[i].type == token_type::right_bracket || tokens[i].type == token_type::right_brace) {
                if (--depth == 0) return i + 1;
            }
        }
        return chain_end;
    };
    auto last_plain_link = [&]() {
        for (size_t k = links.size(); k-- > 0;) {
            size_t at = links[k] + 2;   // past ?. and the member's name
            if (at < chain_end && tokens[at].type == token_type::left_paren) { at = group_end(at); }
            if (at < chain_end && tokens[at].type != token_type::question_dot) { return links[k]; }
        }
        return SIZE_MAX;
    };
    // a postfix ++/-- after the chain's plain links is a store to the chain, as `chain += 1` is: it stays outside the rewrite
    const token_type last = chain_end > chain_start ? tokens[chain_end - 1].type : token_type::eof;
    const bool counted = last == token_type::plus_plus || last == token_type::minus_minus;
    if (counted) { --chain_end; }
    size_t link = last_plain_link();
    if (counted && link == SIZE_MAX) {
        ++chain_end;
        link = last_plain_link();
    }
    const bool store_outside = counted && chain_end < current_;
    if (link == SIZE_MAX) { return expr; }

    bool pure = true;
    for (size_t i = chain_start; i < link && pure; ++i) {
        switch (tokens[i].type) {
            case token_type::left_paren: case token_type::left_brace: case token_type::plus_plus: case token_type::minus_minus:
            case token_type::equal: case token_type::plus_equal: case token_type::minus_equal: case token_type::star_equal:
            case token_type::slash_equal: case token_type::percent_equal: case token_type::ampersand_equal: case token_type::pipe_equal:
            case token_type::caret_equal: case token_type::left_shift_equal: case token_type::right_shift_equal:
            case token_type::question_question_equal: case token_type::new_keyword: case token_type::function_keyword:
            case token_type::fat_arrow: case token_type::yield_keyword: case token_type::throw_keyword: case token_type::cast_keyword:
                pure = false;
                break;
            default:
                break;
        }
    }

    const source_location at = tokens[link].location;
    auto synth = [&](token_type t, std::string_view lexeme) { return token(t, lexeme, at); };
    std::vector<token> rewritten;
    rewritten.reserve((chain_end - chain_start) * 2 + 16);
    rewritten.push_back(synth(token_type::left_paren, "("));
    if (pure) {
        rewritten.push_back(synth(token_type::null_keyword, "null"));
        rewritten.push_back(synth(token_type::bang_equal, "!="));
        rewritten.push_back(synth(token_type::left_paren, "("));
        rewritten.insert(rewritten.end(), tokens.begin() + chain_start, tokens.begin() + link);
        rewritten.push_back(synth(token_type::right_paren, ")"));
        rewritten.push_back(synth(token_type::question, "?"));
        rewritten.insert(rewritten.end(), tokens.begin() + chain_start, tokens.begin() + link);
    } else {
        const auto [held_id, held_name] = hidden_name("chain");
        const token held(token_type::identifier, held_name, held_id, at);
        rewritten.push_back(synth(token_type::left_paren, "("));
        rewritten.push_back(held);
        rewritten.push_back(synth(token_type::right_paren, ")"));
        rewritten.push_back(synth(token_type::fat_arrow, "=>"));
        rewritten.push_back(synth(token_type::null_keyword, "null"));
        rewritten.push_back(synth(token_type::bang_equal, "!="));
        rewritten.push_back(held);
        rewritten.push_back(synth(token_type::question, "?"));
        rewritten.push_back(held);
    }
    rewritten.push_back(synth(token_type::dot, "."));
    rewritten.insert(rewritten.end(), tokens.begin() + link + 1, tokens.begin() + chain_end);
    rewritten.push_back(synth(token_type::colon, ":"));
    rewritten.push_back(synth(token_type::null_keyword, "null"));
    rewritten.push_back(synth(token_type::right_paren, ")"));
    if (!pure) {
        rewritten.push_back(synth(token_type::left_paren, "("));
        rewritten.insert(rewritten.end(), tokens.begin() + chain_start, tokens.begin() + link);
        rewritten.push_back(synth(token_type::right_paren, ")"));
    }
    rewritten.push_back(synth(token_type::eof, ""));

    const std::vector<token>* saved_stream = stream_;
    const size_t saved_current = current_;
    stream_ = &rewritten;
    current_ = 0;
    auto parsed = expression();
    const bool whole = parsed && is_at_end();
    stream_ = saved_stream;
    current_ = saved_current;
    pushed_back_token_.reset();
    paren_close_.erase(&rewritten);
    if (!parsed) { return parsed.error_value(); }
    if (!whole) {
        report_error("unexpected tokens in an optional chain", tokens[link]);
        return make_error_code(parse_error_code::syntax_error);
    }
    mark_null_chain(parsed.value().get());
    if (store_outside) { return desugar_incdec(tokens[chain_end], parsed.value(), true); }
    return parsed.value();
}

// ++x / x++ on a non-identifier target (element, entry, member, nested) IS `x += 1` /
// `x -= 1` through the compound-assignment machinery both backends already share for
// every target kind, typed lane and error text; identifiers keep their dedicated unary
// path. Postfix marks the node so the expression result is the old value.
expression_ptr parser::desugar_incdec(const token& op, const expression_ptr& target, bool postfix) {
    const bool increment = op.type == token_type::plus_plus;
    token compound(increment ? token_type::plus_equal : token_type::minus_equal, increment ? "+=" : "-=", op.location);
    script_value one(script_value::ast_literal_tag{}, static_cast<script_int>(1));
    auto node = std::make_shared<assignment_expr>(op.location, lvalue_target(target), compound,
                                                  std::make_shared<literal_expr>(op.location, one));
    node->postfix_old_result = postfix;
    node->incdec_desugar = true;
    return node;
}

// What a chain of members and elements starts from: (c ? a : b) in (c ? a : b).x[i]
static expression_ptr& chain_base(expression_ptr& chain) {
    expression_ptr* base = &chain;
    while (*base) {
        if ((*base)->get_type() == node_type::binary_expr && static_cast<binary_expr*>(base->get())->op.type == token_type::left_bracket) {
            base = &static_cast<binary_expr*>(base->get())->left;
        } else if (auto* m = (*base)->get_type() == node_type::member_expr ? static_cast<member_expr*>(base->get()) : nullptr; m && !m->is_static && !m->null_safe) {
            base = &m->object;
        } else {
            break;
        }
    }
    return *base;
}

// The C++ lvalues past names, members, elements and cast<T&> as an assignment target: a conditional of lvalues reads its
// arms as references, an assignment yields the reference it stored through, and a prefix ++/-- on a name is that
// assignment (`x += 1` yielding x); anything else stays as written and raises as a non-lvalue
expression_ptr parser::lvalue_target(const expression_ptr& target) {
    if (!detail::lvalue_capable(target.get())) { return target; }
    switch (target->get_type()) {
        case node_type::ternary_expr: {
            auto* c = static_cast<ternary_expr*>(target.get());
            c->then_expression = bound_reference(c->then_expression);
            c->else_expression = bound_reference(c->else_expression);
            return target;
        }
        case node_type::assignment_expr: {
            auto* a = static_cast<assignment_expr*>(target.get());
            a->target = bound_reference(a->target);
            a->yields_reference = true;
            return target;
        }
        case node_type::unary_expr: {
            auto* u = static_cast<unary_expr*>(target.get());
            auto node = std::static_pointer_cast<assignment_expr>(desugar_incdec(u->op, u->operand, false));
            node->target = bound_reference(u->operand);
            node->yields_reference = true;
            return node;
        }
        case node_type::binary_expr:
        case node_type::member_expr: {
            // an element or member of a conditional of lvalues names storage in the arm it picks: (c ? a : b)[i] = v
            expression_ptr whole = target;
            jai::expression* container = chain_base(whole).get();
            if (container->get_type() == node_type::ternary_expr && detail::lvalue_capable(container)) {
                auto* c = static_cast<ternary_expr*>(container);
                c->then_expression = bound_reference(c->then_expression);
                c->else_expression = bound_reference(c->else_expression);
            }
            return target;
        }
        default:
            return target;
    }
}

// Out of the walks below, which recurse through nested conditionals: making the type takes most of a frame
JAI_NOINLINE std::shared_ptr<cast_expr> parser::implicit_reference(const source_location& at, expression_ptr operand) {
    auto cast = std::make_shared<cast_expr>(at, store_type_info(type_info::make_any(*symbolizer_)), true, std::move(operand));
    cast->implicit_ref = true;
    return cast;
}

expression_ptr parser::bound_reference(const expression_ptr& piece) {
    if (piece->get_type() == node_type::cast_expr && static_cast<cast_expr*>(piece.get())->by_reference) { return piece; }
    return implicit_reference(piece->location, lvalue_target(piece));
}

// A conditional whose arms both name storage, where a reference may bind it or a part of it (an argument, a T& declaration,
// default or return, a cast<T&> operand, the receiver of a method that writes its storage), reads its arms as references, so the
// binding names the variable the condition picks (C++), or its member or element; a call is a reference already where it returns T&,
// and `this` becomes one where the conditional's place is taken (type_checker::infer_ternary): a handle parameter takes its handle
expression_ptr parser::bound_conditional(expression_ptr value) {
    const expression_ptr& picked = chain_base(value);
    if (!detail::conditional_may_name_storage(picked.get())) { return value; }
    auto* c = static_cast<ternary_expr*>(picked.get());
    for (expression_ptr* arm : {&c->then_expression, &c->else_expression}) {
        if ((*arm)->get_type() == node_type::ternary_expr) {
            *arm = bound_conditional(*arm);
        } else if ((*arm)->get_type() != node_type::call_expr && (*arm)->get_type() != node_type::this_expr &&
                   ((*arm)->get_type() != node_type::cast_expr || !static_cast<cast_expr*>(arm->get())->by_reference)) {
            // a member may name no storage (an enumerator, a computed property): the arm keeps its value then
            auto cast = implicit_reference((*arm)->location, *arm);
            cast->binding_ref = true;
            *arm = cast;
        }
    }
    return value;
}

// What a reference binds where one surely binds (a T& declaration, a reference return): a conditional's arms as places, and `this`
// as the object it names (C++ *this), a reference to it
expression_ptr parser::reference_binding(expression_ptr value) {
    if (value && value->get_type() == node_type::this_expr && !enclosing_class_.empty()) {
        return detail::this_by_reference(store_type_info(type_info::make_object(*symbolizer_, enclosing_class_)), std::move(value));
    }
    return bound_conditional(std::move(value));
}

checked_result<declaration_ptr> parser::declaration() {
    if (!check_mode_attribute_ahead()) { return declaration_body(); }
    return attributed_declaration();
}

JAI_NOINLINE checked_result<declaration_ptr> parser::attributed_declaration() {
    // a generic keeps its attributes in its tokens: each instance parses them as its own
    if (const size_t name_at = generic_function_head(current_); name_at != SIZE_MAX) {
        JAISCRIPT_TRY_ASSIGN(declaration_ptr generic, generic_declaration({detail::generic_kind::function, current_, name_at, {}, {}}));
        match(token_type::semicolon);
        return generic;
    }
    {
        size_t head = attributes_end(current_);
        if (head < stream_->size() && (*stream_)[head].type == token_type::nocopy_keyword) { ++head; }
        if (head + 2 < stream_->size() && (*stream_)[head].type == token_type::class_keyword && (*stream_)[head + 1].type == token_type::identifier &&
            (*stream_)[head + 2].type == token_type::less && !pushed_back_token_) {
            JAISCRIPT_TRY_ASSIGN(declaration_ptr generic, generic_declaration({detail::generic_kind::class_type, current_, head + 1, {}, {}}));
            match(token_type::semicolon);
            return generic;
        }
    }
    if (nodiscard_attribute_ahead()) {
        const source_location at = peek().location;
        current_ += 5;
        JAISCRIPT_TRY_ASSIGN(declaration_ptr decl, declaration());
        if (!mark_nodiscard(decl, at)) { return make_error_code(parse_error_code::syntax_error); }
        return decl;
    }
    JAISCRIPT_TRY_ASSIGN(uint8_t mode, check_mode_attribute());
    if (is_at_end() || check(token_type::right_brace)) {
        // nothing follows: the attribute covers an empty block
        auto empty = std::make_shared<block_stmt>(previous().location, std::vector<declaration_ptr>{});
        auto wrapped = std::make_shared<statement_decl>(empty->location, empty);
        wrapped->check_mode_attr = mode;
        return wrapped;
    }
    JAISCRIPT_TRY_ASSIGN(declaration_ptr decl, nodiscard_attribute_ahead() ? declaration() : declaration_body());
    if (decl) { decl->check_mode_attr = mode; }
    return decl;
}

checked_result<declaration_ptr> parser::declaration_body() {
    stack_.guard(peek().location);
    switch (peek().type) {   // the statements, which nest, and which no other declaration form below begins with
        case token_type::left_brace:
            if (nesting_depth_ != 0 || !json_map_ahead()) { return statement_declaration(); }
            break;
        case token_type::if_keyword: case token_type::while_keyword: case token_type::for_keyword: case token_type::parallel_for_keyword:
        case token_type::return_keyword: case token_type::break_keyword: case token_type::continue_keyword: case token_type::try_keyword:
        case token_type::switch_keyword: case token_type::fallthrough_keyword:
            return statement_declaration();
        case token_type::static_keyword:   // here, where the token is already switched on: no statement pays a test for it
            return static_local_declaration();
        case token_type::template_text:
            return template_text_declaration();
        default:
            break;
    }
    return declaration_rest();
}

JAI_NOINLINE checked_result<declaration_ptr> parser::statement_declaration() {
    JAISCRIPT_TRY_ASSIGN(auto stmt, statement());
    return std::make_shared<statement_decl>(stmt->location, stmt);
}

JAI_NOINLINE checked_result<declaration_ptr> parser::declaration_rest() {
    if (do_while_ahead()) {
        JAISCRIPT_TRY_ASSIGN(auto stmt, statement());
        return std::make_shared<statement_decl>(stmt->location, stmt);
    }
    if (foreign_word_at_statement()) { return make_error_code(parse_error_code::syntax_error); }
    if (check(token_type::const_keyword)) { return const_declaration(); }
    if (const size_t name_at = generic_function_head(current_); name_at != SIZE_MAX) {
        JAISCRIPT_TRY_ASSIGN(declaration_ptr generic, generic_declaration({detail::generic_kind::function, current_, name_at, {}, {}}));
        match(token_type::semicolon);
        return generic;
    }

    if (match(token_type::nocopy_keyword)) {
        JAISCRIPT_TRY(expect(token_type::class_keyword, "expected 'class' after 'nocopy'"));
        JAISCRIPT_TRY_ASSIGN(auto result, class_declaration(true));
        match(token_type::semicolon);
        return result;
    }
    if (match(token_type::class_keyword)) {
        JAISCRIPT_TRY_ASSIGN(auto result, class_declaration());
        match(token_type::semicolon);  // Consume optional semicolon after class
        return result;
    }
    if (match(token_type::namespace_keyword)) {
        return namespace_declaration();
    }

    if (match(token_type::extern_keyword)) {
        return extern_declaration();
    }
    if (match(token_type::inline_keyword)) {
        return inline_variable_declaration();
    }

    // Check for include/import directives
    if (match(token_type::include_keyword)) {
        JAISCRIPT_TRY_ASSIGN(auto result, include_declaration());
        match(token_type::semicolon);  // Consume optional trailing semicolon
        return result;
    }
    if (match(token_type::import_keyword)) {
        JAISCRIPT_TRY_ASSIGN(auto result, import_declaration());
        match(token_type::semicolon);  // Consume optional trailing semicolon
        return result;
    }

    if (match(token_type::enum_keyword)) {
        JAISCRIPT_TRY_ASSIGN(auto result, enum_declaration());
        match(token_type::semicolon);  // Consume optional semicolon after enum
        return result;
    }

    if (callable_type_ahead()) { return callable_typed_declaration(); }

    if (match(token_type::coroutine_keyword)) {
        const bool was_in_coroutine = in_coroutine_;
        in_coroutine_ = true;
        coroutine_body_pending_ = true;
        auto parsed = bare_coroutine_head() ? bare_coroutine_declaration() : function_declaration();
        in_coroutine_ = was_in_coroutine;
        coroutine_body_pending_ = false;
        JAISCRIPT_TRY_ASSIGN(auto result, std::move(parsed));
        auto* func = static_cast<function_decl*>(result.get());
        func->is_coroutine = true;
        // A suspended fiber's return channel is a value channel: ref returns are
        // function-only (the epilogue would flatten anyway - make it explicit)
        if (func->return_type && func->return_type->base_type == script_value_type::jai_reference_type) {
            report_error("coroutines cannot return references", previous());
            return make_error_code(parse_error_code::syntax_error);
        }
        if (reject_coroutine_reference_parameter(*func)) { return make_error_code(parse_error_code::syntax_error); }
        match(token_type::semicolon);
        return result;
    }

    if (check(token_type::function_keyword) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::star) {
        report_foreign(detail::foreign_word::generator_function, peek());
        return make_error_code(parse_error_code::syntax_error);
    }

    // Check specifically for function keyword to handle function declarations
    // (`function (` falls through to expression parsing — anonymous function expression)
    if (check(token_type::function_keyword) &&
        !(current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::left_paren)) {
        // `function name = expr;` / `function name;` declares a callable-or-null VARIABLE
        // (the parameter's and the namespace path's type); `function name(` stays a function declaration.
        if (current_ + 2 < stream_->size() &&
            (*stream_)[current_ + 1].type == token_type::identifier &&
            ((*stream_)[current_ + 2].type == token_type::equal ||
             (*stream_)[current_ + 2].type == token_type::semicolon)) {
            return variable_declaration();
        }
        JAISCRIPT_TRY_ASSIGN(auto result, function_declaration());
        // After parsing a function, consume optional semicolon but don't require it
        match(token_type::semicolon);
        return result;
    }

    // Check for explicit type keywords that start declarations
    if (match({token_type::auto_keyword, token_type::var_keyword, token_type::int_keyword, token_type::float_keyword,
               token_type::string_keyword, token_type::bool_keyword, token_type::char_keyword, token_type::void_keyword,
               token_type::array_keyword, token_type::map_keyword, token_type::weak_ptr_keyword, token_type::shared_ptr_keyword})) {

        // Check for destructuring: auto [x, y, z] = expr;
        if ((previous().type == token_type::auto_keyword || previous().type == token_type::var_keyword)
            && check(token_type::left_bracket)) {
            return destructuring_declaration();
        }

        // Check if this keyword is followed by :: - if so, it's a namespace access, not a type
        if (check(token_type::colon_colon)) {
            // This is a namespace access expression like string::length(), not a variable declaration
            // Back up and let it fall through to expression parsing
            current_--;
            // Fall through to expression parsing below
        } else {
            // We already consumed the type keyword, so we need to backtrack
            current_--;

            // Look ahead to determine if this is a function or variable declaration
            size_t savedPos = current_;
            JAISCRIPT_TRY(parse_type()); // consume the type

        // Skip optional & for reference types
        if (check(token_type::ampersand)) {
            advance();
        }

        // Check if this is followed by an identifier (variable/function name)
        if (check(token_type::identifier)) {
            advance(); // consume identifier
            if (check(token_type::left_paren) && !paren_group_ends_statement(current_)) {
                // This is a function declaration
                current_ = savedPos;
                return function_declaration();
            }
            // Otherwise it's a variable declaration
            current_ = savedPos;
            return variable_declaration();
        } else if (check(token_type::left_paren) || check(token_type::left_brace)) {
            // This is a constructor expression like array<int>() or array<int>{}
            current_ = savedPos;
            // Fall through to parse as expression
            } else {
                // No identifier after type, so it's a variable declaration
                current_ = savedPos;
                return variable_declaration();
            }
        }
    }

    // Check if this might be a type name followed by an identifier (for custom types)
    // We need to look ahead to see if this is a declaration
    if (check(token_type::identifier)) {
        // Save current position
        size_t savedPos = current_;
        std::string firstIdentifier(peek().lexeme);

        // Look ahead to see if this is "identifier identifier" pattern
        advance(); // consume first identifier

        // ns::Type name ... / ns::Type& name ...: a declaration with a qualified class type, by the same rules as below
        size_t after = current_;
        while (after + 1 < stream_->size() && (*stream_)[after].type == token_type::colon_colon &&
               (*stream_)[after + 1].type == token_type::identifier) {
            after += 2;
        }
        if (after != current_ && after + 1 < stream_->size()) {
            const token_type next = (*stream_)[after].type;
            if (next == token_type::identifier) {
                const bool is_function = (*stream_)[after + 1].type == token_type::left_paren && !paren_group_ends_statement(after + 1);
                current_ = savedPos;
                return is_function ? function_declaration() : variable_declaration();
            }
            if (next == token_type::ampersand && after + 2 < stream_->size() && (*stream_)[after + 1].type == token_type::identifier) {
                const token_type then = (*stream_)[after + 2].type;
                if (then == token_type::left_paren || then == token_type::equal || then == token_type::semicolon) {
                    current_ = savedPos;
                    return then == token_type::left_paren ? function_declaration() : variable_declaration();
                }
            }
        }

        // Stack<int> s; / shop::Stack<int>& r = s; / Stack<int> make() {...}: a generic's instance declares as a plain class
        // name does (a < b > c; is no comparison a program can make: a bool has none with c)
        if (after < stream_->size() && (*stream_)[after].type == token_type::less && !pushed_back_token_ &&
            !(after == current_ && is_registered_template_type(firstIdentifier))) {
            bool split = false;
            const size_t end = type_arguments_end(after, split, true);
            if (end != SIZE_MAX && !split && end + 1 < stream_->size()) {
                const bool reference = (*stream_)[end].type == token_type::ampersand;
                const size_t name_at = end + (reference ? 1 : 0);
                if (name_at + 1 < stream_->size() && (*stream_)[name_at].type == token_type::identifier) {
                    const token_type then = (*stream_)[name_at + 1].type;
                    if (then == token_type::semicolon || then == token_type::equal || then == token_type::left_paren || (then == token_type::left_brace && !reference)) {
                        const bool is_function = then == token_type::left_paren && !paren_group_ends_statement(name_at + 1);
                        current_ = savedPos;
                        return is_function ? function_declaration() : variable_declaration();
                    }
                }
            }
        }

        if (check(token_type::less) && is_registered_template_type(firstIdentifier)) {
            // Point<int> p; / Point<int>& r = q; / Point<int> make() {...}: the same declaration rules as a plain class name;
            // a failed type parse is an expression (Point < x)
            current_ = savedPos;
            const size_t errors_before = errors_.size();
            const std::optional<token> pushed_before = pushed_back_token_;
            const size_t uses_before = generic_uses_.size();
            auto type_result = parse_type();
            if (type_result && type_result.value() && errors_.size() == errors_before && !pushed_back_token_) {
                const bool reference = check(token_type::ampersand);
                const size_t name_at = current_ + (reference ? 1 : 0);
                if (name_at + 1 < stream_->size() && (*stream_)[name_at].type == token_type::identifier) {
                    const token_type then = (*stream_)[name_at + 1].type;
                    const bool is_function = then == token_type::left_paren && !paren_group_ends_statement(name_at + 1);
                    if (!reference || then == token_type::left_paren || then == token_type::equal || then == token_type::semicolon) {
                        current_ = savedPos;
                        return is_function ? function_declaration() : variable_declaration();
                    }
                }
            }
            current_ = savedPos;
            errors_.resize(errors_before);
            pushed_back_token_ = pushed_before;
            generic_uses_.resize(uses_before);
        } else if (check(token_type::identifier)) {
            // Pattern: identifier identifier - a declaration. A '(' after the second
            // identifier makes it a class-typed free function (C++ return-type-first,
            // same as the namespace path); otherwise a variable: Point p; / Point mk() {...}
            advance(); // consume second identifier
            const bool is_function = check(token_type::left_paren) && !paren_group_ends_statement(current_);
            current_ = savedPos;
            if (is_function) {
                return function_declaration();
            }
            return variable_declaration();
        } else if (check(token_type::ampersand) &&
                   current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::identifier &&
                   current_ + 2 < stream_->size() &&
                   ((*stream_)[current_ + 2].type == token_type::left_paren ||
                    (*stream_)[current_ + 2].type == token_type::equal ||
                    (*stream_)[current_ + 2].type == token_type::semicolon)) {
            // Pattern: ClassName& name( - a class-typed reference-return free function
            // (Box& get() { ... }); ClassName& name = / ClassName& name; - a class-typed
            // reference variable (Base& b = derived;). Declaration wins like the
            // identifier-identifier form above (C++: whatever can be a declaration is one);
            // a bitwise-and expression spells it (Box) & get().
            const bool is_function = (*stream_)[current_ + 2].type == token_type::left_paren;
            current_ = savedPos;
            if (is_function) {
                return function_declaration();
            }
            return variable_declaration();
        } else {
            // Not a simple declaration pattern, restore and parse as expression
            current_ = savedPos;
            // Fall through to parse as expression
        }
    }

    // a '{' that starts a statement opens a block, as in C++, except a map literal spelled with keys at a unit's top level: the
    // unit's value (a data file include reads as its value, execute's result)
    if (check(token_type::left_brace)) {
        if (nesting_depth_ == 0 && json_map_ahead()) {
            JAISCRIPT_TRY_ASSIGN(auto expr, expression());
            if (!is_at_end()) {
                JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after expression"));
            }
            return std::make_shared<expression_decl>(expr->location, expr);
        }
        JAISCRIPT_TRY_ASSIGN(auto stmt, statement());
        return std::make_shared<statement_decl>(stmt->location, stmt);
    }

    // Check for other statements that can appear at top level
    if (check(token_type::if_keyword) || check(token_type::while_keyword) || check(token_type::for_keyword) ||
        check(token_type::parallel_for_keyword) ||
        check(token_type::return_keyword) || check(token_type::break_keyword) || check(token_type::continue_keyword) ||
        check(token_type::try_keyword) || check(token_type::switch_keyword) || check(token_type::fallthrough_keyword)) {
        // We need to wrap the statement in a declaration since parse() returns declarations
        JAISCRIPT_TRY_ASSIGN(auto stmt, statement());
        // Create a statement_decl to wrap statements at the top level
        return std::make_shared<statement_decl>(stmt->location, stmt);
    }

    // Otherwise it's a top-level expression statement
    JAISCRIPT_TRY_ASSIGN(auto expr, expression());

    // Allow semicolon to be optional at end of file for single expressions
    if (!is_at_end()) {
        JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after expression"));
    }

    // Create an expression_decl for top-level expressions
    return std::make_shared<expression_decl>(expr->location, expr);
}

// Helper method implementations
JAI_NOINLINE checked_result<expression_ptr> parser::finish_call(expression_ptr callee) {
    std::vector<expression_ptr> arguments;
    bool first_string_literal = false;

    if (!check(token_type::right_paren)) {
        // Reserve capacity for common case of 2-4 arguments
        arguments.reserve(4);
        do {
            JAISCRIPT_TRY_ASSIGN(auto arg, expression());
            if (arguments.empty()) { first_string_literal = arg->get_type() == node_type::literal_expr && static_cast<const literal_expr&>(*arg).value.is_string(); }
            arguments.push_back(bound_conditional(std::move(arg)));
        } while (match(token_type::comma));
    }

    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after arguments"));
    if (auto* method = callee->get_type() == node_type::member_expr ? static_cast<member_expr*>(callee.get()) : nullptr; method && !method->is_static && writes_receiver_storage(method->member)) {
        method->object = bound_conditional(std::move(method->object));   // it writes the variable the condition picks
    }
    auto call = std::make_shared<call_expr>(previous().location, callee, std::move(arguments));
    call->first_string_literal = first_string_literal;
    return call;
}

JAI_NOINLINE checked_result<expression_ptr> parser::finish_member_access(expression_ptr object, bool is_arrow) {
    if (conversion_operator_head(current_)) {
        const token head = advance();
        const std::string_view name = detail::conversion_method_name(conversion_operator_kind(advance().type));
        auto [name_id, name_view] = symbolizer_->intern_with_view(std::string(name));
        return std::make_shared<member_expr>(head.location, object, name_view, name_id, is_arrow);
    }
    if (is_keyword_word(peek().type)) {
        token name = advance();
        return std::make_shared<member_expr>(name.location, object, name.lexeme, get_symbol_id(name), is_arrow);
    }
    JAISCRIPT_TRY_ASSIGN(token name, consume_name("expected member name", "member"));
    uint64_t member_id = get_symbol_id(name);
    return std::make_shared<member_expr>(name.location, object, name.lexeme, member_id, is_arrow);
}

// An operator is given its operand's value, never the variable: a const T& to what a copy leaves equal in every way is that value, as a T is
static void take_operands_by_value(std::vector<parameter>& operands) {
    for (parameter& p : operands) {
        if (!p.is_reference || !p.is_const || !p.type) { continue; }
        switch (p.type->base_type) {
            case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type: case script_value_type::jai_char_type:
            case script_value_type::jai_string_type: case script_value_type::jai_shared_ptr_type: p.is_reference = false; break;
            default: break;
        }
    }
}

checked_result<std::vector<parameter>> parser::parse_parameter_list(lambda_expr* owner) {
    std::vector<parameter> params;

    if (std::exchange(postfix_marker_ahead_, false) && check(token_type::int_keyword) && current_ + 1 < stream_->size() &&
        (*stream_)[current_ + 1].type == token_type::right_paren) {
        advance();
        parameter marker(store_type_info(type_info::make_int(*symbolizer_)), std::string(detail::k_postfix_marker_name));
        marker.symbol_id = symbolizer_->intern(marker.name);
        params.push_back(std::move(marker));
        return params;
    }

    if (!check(token_type::right_paren)) {
        do {
            const bool is_const = match(token_type::const_keyword);
            if (is_const && check(token_type::const_keyword)) {
                report_error("'const' appears once in a declaration", peek());
                return make_error_code(parse_error_code::syntax_error);
            }

            type_info_ptr type = nullptr;
            std::string name;
            bool is_reference = false;
            bool untyped = false;

            // Check for :name syntax (shorthand for auto: name)
            if (match(token_type::colon)) {
                // :name means auto type
                type = nullptr; // nullptr means auto
                JAISCRIPT_TRY_ASSIGN(token name_tok, consume_name("expected parameter name after ':'", "parameter"));
                name = name_tok.lexeme;
            }
            // Check for type: name syntax
            else if (check(token_type::identifier) || check(token_type::auto_keyword) || check(token_type::var_keyword) ||
                     check(token_type::function_keyword) || check(token_type::int_keyword) || check(token_type::float_keyword) ||
                     check(token_type::string_keyword) || check(token_type::bool_keyword) || check(token_type::char_keyword) ||
                     check(token_type::void_keyword) || check(token_type::array_keyword) || check(token_type::map_keyword) ||
                     check(token_type::weak_ptr_keyword) || check(token_type::shared_ptr_keyword) || callable_type_ahead()) {

                JAISCRIPT_TRY_ASSIGN(type, parse_type());

                if (match(token_type::colon)) {
                    // type: name syntax
                    JAISCRIPT_TRY_ASSIGN(token name_tok, consume_name("expected parameter name after ':'", "parameter"));
                    name = name_tok.lexeme;
                } else if (check(token_type::ampersand) || check(token_type::identifier)) {
                    // Traditional type name syntax
                    // Check for reference
                    is_reference = match(token_type::ampersand);
                    JAISCRIPT_TRY_ASSIGN(token name_tok, consume_name("expected parameter name", "parameter"));
                    name = name_tok.lexeme;
                } else if (check(token_type::comma) || check(token_type::right_paren) || check(token_type::equal)) {
                    // No identifier after type: the type was the name of an untyped parameter, a var (foo(x), foo(x = 3); the '='
                    // is consumed by the shared default parse below)
                    if (type && type->base_type == script_value_type::jai_object_type && !type->type_name.empty() &&
                        type->type_name.find("::") == std::string::npos) {
                        name = type->type_name;
                        type = store_type_info(type_info::make_any(*symbolizer_));
                        untyped = true;
                    } else {
                        report_expected_name("expected parameter name", "parameter");
    return make_error_code(parse_error_code::syntax_error);
                    }
                } else {
                    report_expected_name("expected parameter name", "parameter");
    return make_error_code(parse_error_code::syntax_error);
                }
            }
            // No type specified, error
            else {
                report_error("expected parameter type or ':' for auto parameter", peek());
    return make_error_code(parse_error_code::syntax_error);
            }

            parameter param(type, name, is_reference, is_const);
            param.symbol_id = symbolizer_->intern(name);
            param.untyped = untyped;

            params.push_back(std::move(param));
            if (match(token_type::equal)) {
                const default_argument parsing(*this, params, owner);
                JAISCRIPT_TRY_ASSIGN(expression_ptr value, expression());
                params.back().default_value = is_reference ? reference_binding(std::move(value)) : std::move(value);
            }
        } while (match(token_type::comma));
    }

    bool seen_default = false;
    for (const auto& p : params) {
        if (p.default_value) {
            seen_default = true;
        } else if (seen_default) {
            report_error("parameter without default value cannot follow parameter with default value", peek());
            return make_error_code(parse_error_code::syntax_error);
        }
    }

    return params;
}

// Lambda expression parsing
checked_result<expression_ptr> parser::lambda_expression() {
    auto lambda = std::make_shared<lambda_expr>(peek().location);
    JAISCRIPT_TRY(lambda_captures(*lambda));
    JAISCRIPT_TRY(lambda_signature(*lambda));
    const token body_open = peek();
    lambda_expr& made = *lambda;
    auto result = finish_lambda_body(std::move(lambda), false);
    if (result) { note_saved_source(made, body_open); }
    return result;
}

void parser::note_saved_source(lambda_expr& lambda, const token& body_open) {
    const token& body_close = previous();
    if (lambda.default_capture != lambda_expr::capture_default::none || splice_depth_ != 0 || !template_barriers_.empty() ||
        body_open.type != token_type::left_brace || body_close.type != token_type::right_brace || body_close.offset <= body_open.offset ||
        body_close.offset >= source_.size() || source_[body_open.offset] != '{' || source_[body_close.offset] != '}') {
        return;
    }
    for (const auto& capture : lambda.captures) {
        if (capture.by_reference || capture.name == "this") { return; }
    }
    lambda.saved_source = symbolizer_->intern_with_view(source_.substr(body_open.offset, body_close.offset + 1 - body_open.offset)).second;
}

JAI_NOINLINE checked_result<void> parser::lambda_captures(lambda_expr& lambda) {
    JAISCRIPT_TRY(expect(token_type::left_bracket, "expected '[' for lambda"));
    JAISCRIPT_TRY_ASSIGN(auto capture_result, parse_capture_list());
    lambda.captures = std::move(capture_result.first);
    lambda.default_capture = capture_result.second;
    for (auto& cap : lambda.captures) {
        if (cap.symbol_id == UINT64_MAX && symbolizer_) cap.symbol_id = symbolizer_->intern(cap.name);
        if (cap.symbol_id != UINT64_MAX && !cap.initializer && !template_barriers_.empty() && template_hides(cap.symbol_id)) {
            report_error("a lambda in a template captures '" + std::string(cap.name) + "', which the template does not see", previous());
        }
        if (!cap.initializer) { read_local_enum(cap, false); }
        if (cap.symbol_id != UINT64_MAX && !cap.initializer && names_static_local(cap.symbol_id)) {
            report_error("'" + std::string(cap.name) + "' is a static local: a lambda reaches it without capturing it; drop it from the capture list", previous());
        }
        if (cap.symbol_id == UINT64_MAX || cap.initializer) { continue; }   // an init-capture names no outer variable
        if (default_argument_) { check_default_argument_name(cap.symbol_id); }
        name_binding taken;
        cap.outer_slot = lookup_slot(cap.symbol_id, &taken);
        cap.past_block = taken.past_block;
    }
    return expect(token_type::right_bracket, "expected ']' after capture list");
}

// Anonymous function expression: `function (params) {...}` closes over its scope as JavaScript does, by reference -
// a desugar to a [&] lambda
checked_result<expression_ptr> parser::anonymous_function_expression() {
    auto lambda = std::make_shared<lambda_expr>(previous().location);
    lambda->default_capture = lambda_expr::capture_default::by_reference;
    return finish_lambda_after_captures(std::move(lambda));
}

// Shared tail for [] lambdas and anonymous function expressions: parameters,
// optional trailing return, scope/slot bookkeeping, body
checked_result<expression_ptr> parser::finish_lambda_after_captures(std::shared_ptr<lambda_expr> lambda) {
    JAISCRIPT_TRY(lambda_signature(*lambda));
    return finish_lambda_body(std::move(lambda), false);
}

// The parameters and the optional trailing return type
JAI_NOINLINE checked_result<void> parser::lambda_signature(lambda_expr& lambda) {
    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' for lambda parameters"));
    JAISCRIPT_TRY_ASSIGN(lambda.parameters, parse_parameter_list(&lambda));
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after parameters"));
    if (const_method_suffix()) { return make_error_code(parse_error_code::syntax_error); }

    if (match(token_type::arrow)) {
        // -> { means auto return type (nullptr)
        if (check(token_type::left_brace)) {
            lambda.return_type = nullptr;
        } else {
            JAISCRIPT_TRY_ASSIGN(lambda.return_type, parse_type());
            lambda.return_type = wrap_reference_return_type(lambda.return_type);
        }
    }
    return {};
}

bool parser::arrow_function_ahead() const {
    const std::vector<token>& tokens = *stream_;
    if (pushed_back_token_) return false;
    if (check(token_type::identifier)) {
        return current_ + 1 < tokens.size() && tokens[current_ + 1].type == token_type::fat_arrow;
    }
    if (!check(token_type::left_paren)) return false;
    const uint32_t close = paren_close(current_);
    return close != k_paren_unclosed && close + 1 < tokens.size() && tokens[close + 1].type == token_type::fat_arrow;
}

// A ';', '{', '}' or the end before a group closes leaves it and every group open around it unclosed; a group already closed is
// stepped over whole, so a stream's parentheses are walked once
uint32_t parser::paren_close(size_t open) const {
    const std::vector<token>& tokens = *stream_;
    std::vector<uint32_t>& close = paren_close_[stream_];
    if (close.size() != tokens.size()) { close.assign(tokens.size(), k_paren_unknown); }
    if (close[open] != k_paren_unknown) { return close[open]; }
    std::vector<size_t> opened{open};
    for (size_t i = open + 1; i < tokens.size() && !opened.empty(); ++i) {
        const token_type t = tokens[i].type;
        if (t == token_type::left_paren) {
            if (close[i] == k_paren_unknown) {
                opened.push_back(i);
            } else if (close[i] == k_paren_unclosed) {
                break;
            } else {
                i = close[i];
            }
        } else if (t == token_type::right_paren) {
            close[opened.back()] = static_cast<uint32_t>(i);
            opened.pop_back();
        } else if (t == token_type::semicolon || t == token_type::left_brace || t == token_type::right_brace || t == token_type::eof) {
            break;
        }
    }
    for (size_t at : opened) { close[at] = k_paren_unclosed; }
    return close[open];
}

// (params) => expr / (params) => { body } / name => expr: the JavaScript and C# arrow function, a function expression that
// closes over its scope by reference like function(...) does
checked_result<expression_ptr> parser::arrow_function_expression() {
    auto lambda = std::make_shared<lambda_expr>(peek().location);
    lambda->default_capture = lambda_expr::capture_default::by_reference;
    if (check(token_type::identifier)) {
        token name = advance();
        parameter param(store_type_info(type_info::make_any(*symbolizer_)), std::string(name.lexeme));
        param.symbol_id = get_symbol_id(name);
        param.untyped = true;
        lambda->parameters.push_back(std::move(param));
    } else {
        JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' for arrow function parameters"));
        JAISCRIPT_TRY_ASSIGN(lambda->parameters, parse_parameter_list(lambda.get()));
        JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after arrow function parameters"));
    }
    JAISCRIPT_TRY(expect(token_type::fat_arrow, "expected '=>' after arrow function parameters"));
    return finish_lambda_body(std::move(lambda), true);
}

checked_result<expression_ptr> parser::finish_lambda_body(std::shared_ptr<lambda_expr> lambda, bool expression_body) {
    jump_scope jumps_of_body(jumps_, {});
    // Enter function scope for slot-based local variable tracking
    enter_function_scope(lambda.get());

    // Named captures live in the closure environment, not this function's frame.
    // Installing their names also makes an init-capture shadow its enclosing name.
    for (const auto& capture : lambda->captures) {
        if (capture.symbol_id != UINT64_MAX) {
            function_scope_stack_.back().symbol_to_slot[capture.symbol_id] = SIZE_MAX;
        }
    }

    // Assign slots to parameters (they get slots 0, 1, 2, ...)
    for (auto& param : lambda->parameters) {
        if (param.symbol_id != UINT64_MAX) {
            param.slot_index = allocate_slot(param.symbol_id);
        }
    }

    // Parse body (never a coroutine body: `yield` inside a lambda is the ordinary parse error)
    struct coroutine_scope { bool& flag; bool saved; ~coroutine_scope() { flag = saved; } } body_scope{in_coroutine_, in_coroutine_};
    in_coroutine_ = false;
    coroutine_scope ctor_scope{in_constructor_, in_constructor_};
    in_constructor_ = false;
    returns_scope returned(*this, lambda->return_type.get());
    if (expression_body && !check(token_type::left_brace)) { return lambda_expression_body(std::move(lambda)); }
    if (check(token_type::identifier) && peek().lexeme == "mutable") {
        report_foreign(detail::foreign_word::mutable_lambda, peek());
        advance();   // the body still parses, so the one error is this one
    }
    if (!match(token_type::left_brace)) {
        exit_function_scope();  // Clean up on error
        report_error("expected '{' for lambda body", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    auto body_stmt = block_statement();
    if (!body_stmt) {
        exit_function_scope();   // a failed body leaves no scope naming the lambda that dies with this return
        return body_stmt.error_value();
    }
    lambda->body = std::dynamic_pointer_cast<block_stmt>(body_stmt.value());

    // Exit function scope and record total slot count
    lambda->local_count = exit_function_scope();

    return lambda;
}

// An arrow function's one expression, its value returned; finish_lambda_body has entered the function scope
JAI_NOINLINE checked_result<expression_ptr> parser::lambda_expression_body(std::shared_ptr<lambda_expr> lambda) {
    const source_location at = peek().location;
    const size_t around = includes_;
    auto value = expression();
    if (!value) {
        exit_function_scope();
        return value.error_value();
    }
    std::vector<declaration_ptr> body;
    if (std::exchange(includes_, around) != around) { name_variables(body, outer_variables(0), at); }
    auto ret = std::make_shared<return_stmt>(at, returns_reference_ ? reference_binding(value.value()) : value.value());
    discard_returned_call(*ret);
    body.push_back(std::make_shared<statement_decl>(at, ret));
    lambda->body = std::make_shared<block_stmt>(at, std::move(body));
    lambda->local_count = exit_function_scope();
    return lambda;
}

checked_result<std::pair<std::vector<lambda_expr::capture>, lambda_expr::capture_default>> parser::parse_capture_list() {
    std::vector<lambda_expr::capture> captures;
    lambda_expr::capture_default default_mode = lambda_expr::capture_default::none;

    // Helper lambda to parse a capture variable name (identifier or 'this')
    // Returns interned string_view to ensure permanent storage
    auto parse_capture_name = [this]() -> checked_result<std::string_view> {
        if (check(token_type::this_keyword)) {
            advance();  // consume 'this'
			check_instance_capture(previous());
            // "this" is pre-interned in symbolizer
            return symbolizer_->get_string(symbolizer_->get_this_id());
        } else {
            JAISCRIPT_TRY_ASSIGN(token name_tok, consume(token_type::identifier, "expected capture variable name or 'this'"));
            // Token lexeme already points to symbolizer storage for identifiers
            return name_tok.lexeme;
        }
    };

    // One named entry: `name`, `&name`, or the init-capture `name = expression` (evaluated at creation in the
    // enclosing scope into the lambda's own name; a reference capture takes no initializer)
    auto push_capture = [&](std::string_view name, bool byRef) -> checked_result<void> {
        lambda_expr::capture cap(name, byRef);
        if (check(token_type::equal)) {
            if (byRef || name == symbolizer_->get_string(symbolizer_->get_this_id())) {
                report_error(byRef ? "a reference capture takes no initializer" : "'this' takes no initializer", peek());
                return make_error_code(parse_error_code::syntax_error);
            }
            advance();   // consume '='
            JAISCRIPT_TRY_ASSIGN(cap.initializer, expression());
        }
        captures.push_back(std::move(cap));
        return {};
    };

    if (!check(token_type::right_bracket)) {
        // Check for default capture first
        if (check(token_type::equal)) {
            // [=...] - capture all by value (with possible exceptions)
            advance(); // consume '='
            default_mode = lambda_expr::capture_default::by_value;

            // Check for exceptions after comma
            if (match(token_type::comma)) {
                do {
                    bool byRef = match(token_type::ampersand);
                    JAISCRIPT_TRY_ASSIGN(std::string_view name, parse_capture_name());
                    JAISCRIPT_TRY(push_capture(name, byRef));
                } while (match(token_type::comma));
            }
        } else if (check(token_type::ampersand)) {
            // Could be [&...] or [&variable]
            advance(); // consume '&'

            if (check(token_type::comma) || check(token_type::right_bracket)) {
                // [&...] - capture all by reference (with possible exceptions)
                default_mode = lambda_expr::capture_default::by_reference;

                // Check for exceptions after comma
                if (match(token_type::comma)) {
                    do {
                        bool byRef = false; // Explicit variables after [&,] are by value unless prefixed with &
                        if (match(token_type::ampersand)) {
                            byRef = true;
                        }
                        JAISCRIPT_TRY_ASSIGN(std::string_view name, parse_capture_name());
                        JAISCRIPT_TRY(push_capture(name, byRef));
                    } while (match(token_type::comma));
                }
            } else {
                // [&variable] - specific variable by reference
                JAISCRIPT_TRY_ASSIGN(std::string_view name, parse_capture_name());
                JAISCRIPT_TRY(push_capture(name, true));

                // Continue parsing other captures
                while (match(token_type::comma)) {
                    bool byRef = match(token_type::ampersand);
                    JAISCRIPT_TRY_ASSIGN(std::string_view varName, parse_capture_name());
                    JAISCRIPT_TRY(push_capture(varName, byRef));
                }
            }
        } else {
            // Regular explicit captures: [x, y, &z, this, w = e]
            do {
                bool byRef = match(token_type::ampersand);
                JAISCRIPT_TRY_ASSIGN(std::string_view name, parse_capture_name());
                JAISCRIPT_TRY(push_capture(name, byRef));
            } while (match(token_type::comma));
        }
    }

    return std::make_pair(captures, default_mode);
}

// statement parsing implementations
checked_result<statement_ptr> parser::statement() {
    if (!check_mode_attribute_ahead()) { return statement_body(); }
    return attributed_statement();
}

JAI_NOINLINE checked_result<statement_ptr> parser::attributed_statement() {
    JAISCRIPT_TRY_ASSIGN(uint8_t mode, check_mode_attribute());
    if (is_at_end() || check(token_type::right_brace)) {
        auto empty = std::make_shared<block_stmt>(previous().location, std::vector<declaration_ptr>{});
        empty->check_mode_attr = mode;
        return empty;
    }
    JAISCRIPT_TRY_ASSIGN(statement_ptr stmt, statement_body());
    if (stmt) { stmt->check_mode_attr = mode; }
    return stmt;
}

checked_result<statement_ptr> parser::statement_body() {
    stack_.guard(peek().location);   // if (...) if (...) recurses here without passing through declaration()
    switch (peek().type) {
        case token_type::left_brace:
            advance();
            if (json_map_ahead(0)) { return block_map_error(); }
            return block_statement();
        case token_type::identifier:
            if (do_while_ahead()) {
                advance();
                return do_while_statement();
            }
            if (foreign_word_at_statement()) { return make_error_code(parse_error_code::syntax_error); }
            break;
        case token_type::if_keyword: advance(); return if_statement();
        case token_type::while_keyword: advance(); return while_statement();
        case token_type::for_keyword: advance(); return for_statement();
        case token_type::parallel_for_keyword: advance(); return parallel_for_statement();
        case token_type::return_keyword: advance(); return return_statement();
        case token_type::break_keyword: advance(); return break_statement();
        case token_type::continue_keyword: advance(); return continue_statement();
        case token_type::try_keyword: advance(); return try_statement();
        case token_type::switch_keyword: advance(); return switch_statement();
        case token_type::import_keyword: advance(); return import_statement();
        case token_type::include_keyword: if (literal_include_ahead()) { return include_statement(); } break;
        case token_type::class_keyword: case token_type::nocopy_keyword: case token_type::namespace_keyword: return refused_statement();
        case token_type::fallthrough_keyword: advance(); return fallthrough_statement();
        default:
            break;
    }
    return expression_statement();
}

JAI_NOINLINE checked_result<statement_ptr> parser::block_map_error() {
    report_error("a statement that starts with '{' is a block: write a map literal there in parentheses, ({...})", previous());
    return make_error_code(parse_error_code::syntax_error);
}

// `if (changed) import "m.jai";`: the declaration as a one-statement block
JAI_NOINLINE checked_result<statement_ptr> parser::import_statement() {
    const source_location at = previous().location;
    JAISCRIPT_TRY_ASSIGN(declaration_ptr imported, import_declaration());
    match(token_type::semicolon);
    return statement_ptr(std::make_shared<block_stmt>(at, std::vector<declaration_ptr>{std::move(imported)}));
}

// `if (debug) include "extra.jai";`: the file as a block of its own. A computed path is an expression, whose file runs where it is reached
JAI_NOINLINE checked_result<statement_ptr> parser::include_statement() {
    const source_location at = peek().location;
    block_scope_guard block(*this);
    std::vector<declaration_ptr> declarations;
    const size_t around = includes_;
    JAISCRIPT_TRY(block_declaration(declarations));
    includes_ = around;
    return name_outer_variables(std::make_shared<block_stmt>(at, std::move(declarations)));
}

bool parser::literal_include_ahead() const {
    const auto kind = [&](size_t ahead) { return current_ + ahead < stream_->size() ? (*stream_)[current_ + ahead].type : token_type::eof; };
    if (kind(1) != token_type::left_paren) { return true; }
    return kind(2) == token_type::string_literal && kind(3) == token_type::right_paren && kind(4) == token_type::semicolon;
}

// A class or a namespace as the one statement of an if, a loop or a case: refused as one in braces is
JAI_NOINLINE checked_result<statement_ptr> parser::refused_statement() {
    const source_location at = peek().location;
    block_scope_guard block(*this);
    JAISCRIPT_TRY_ASSIGN(declaration_ptr refused, declaration());
    return statement_ptr(std::make_shared<block_stmt>(at, std::vector<declaration_ptr>{std::move(refused)}));
}

// The statement of a branch, a loop or a case. One that includes a file is a block of its own, as every such statement is in C++: the file's names
// end with it, and a loop's next turn declares them again
checked_result<statement_ptr> parser::substatement() {
    block_scope_guard block(*this);
    const size_t around = includes_;
    auto body = statement();
    if (!body || std::exchange(includes_, around) == around || body.value()->get_type() == node_type::block_stmt) { return body; }
    const source_location at = body.value()->location;
    if (in_function_scope()) { function_scope_stack_.back().block_marks.back().includes = true; }
    return name_outer_variables(std::make_shared<block_stmt>(at, std::vector<declaration_ptr>{std::make_shared<statement_decl>(at, std::move(body.value()))}));
}

JAI_NOINLINE checked_result<statement_ptr> parser::fallthrough_statement() {
    if (!in_switch_case_) {
        report_error("'fallthrough' can only be used inside a switch case", previous());
        return make_error_code(parse_error_code::syntax_error);
    }
    auto fallthrough = std::make_shared<fallthrough_stmt>(previous().location);
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after 'fallthrough'"));
    return fallthrough;
}

// A case body holds statements, as in C++: a declaration there names the braces it needs, once, and the switch parses on
JAI_NOINLINE checked_result<statement_ptr> parser::case_body_statement() {
    const size_t start = current_;
    const size_t errors_before = errors_.size();
    const std::optional<token> pushed_before = pushed_back_token_;
    const token at = peek();
    auto stmt = substatement();
    if (stmt) { return stmt; }
    current_ = start;
    errors_.resize(errors_before);
    pushed_back_token_ = pushed_before;
    auto decl = declaration();
    if (decl && decl.value() && decl.value()->get_type() != node_type::statement_decl && errors_.size() == errors_before) {
        report_error("a declaration in a case body needs the body in braces: case value: { ... }", at);
        return statement_ptr(std::make_shared<block_stmt>(at.location, std::vector<declaration_ptr>{}));
    }
    current_ = start;
    errors_.resize(errors_before);
    pushed_back_token_ = pushed_before;
    return statement();
}

checked_result<statement_ptr> parser::block_statement() {
    stack_.guard(peek().location);
    const token& leftBrace = previous();
    std::vector<declaration_ptr> declarations;

    // Locals declared in this block stop resolving by name once it closes
    block_scope_guard block_scope(*this);
    nesting_guard nesting(nesting_depth_);

    const size_t around = includes_;
    while (!check(token_type::right_brace) && !is_at_end()) { JAISCRIPT_TRY(block_declaration(declarations)); }
    includes_ = around;

    JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after block"));

    return name_outer_variables(std::make_shared<block_stmt>(leftBrace.location, std::move(declarations)));
}

checked_result<void> parser::block_declaration(std::vector<declaration_ptr>& out) {
    const size_t before = includes_;
    const size_t declared = in_function_scope() ? function_scope_stack_.back().shadow_undo.size() : 0;
    JAISCRIPT_TRY_ASSIGN(declaration_ptr decl, declaration());
    if (splice_include(decl, out)) { return {}; }
    if (decl && decl->get_type() == node_type::include_decl) { ++includes_; }
    if (includes_ != before && in_function_scope()) { name_block_variables(out, declared, decl->location); }
    out.push_back(std::move(decl));
    return {};
}

// The variables of the function with a slot, as they were visible before the declarations from undo_from on, in the order declared
parser::variable_slots parser::outer_variables(size_t undo_from) const {
    const auto& scope = function_scope_stack_.back();
    auto visible = scope.symbol_to_slot;
    for (size_t i = scope.shadow_undo.size(); i-- > undo_from;) {
        const auto [symbol_id, slot] = scope.shadow_undo[i];
        if (slot == function_scope::k_unnamed) { visible.erase(symbol_id); } else { visible[symbol_id] = slot; }
    }
    variable_slots result;
    for (const auto& [symbol_id, slot] : visible) { if (slot != SIZE_MAX) { result.emplace_back(symbol_id, slot); } }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return result;
}

// `auto& n = n;` for each: an included file runs in the environment of its block, where no slot is seen
void parser::name_variables(std::vector<declaration_ptr>& out, const variable_slots& variables, const source_location& at) {
    for (const auto& [symbol_id, slot] : variables) {
        const std::string_view name = symbolizer_->get_string(symbol_id);
        if (name == "_" || name.starts_with('\x01')) { continue; }
        auto outside = std::make_shared<identifier_expr>(at, name, symbol_id);
        outside->binding.slot_index = slot;
        out.push_back(std::make_shared<variable_decl>(at, reference_to(nullptr), name, symbol_id, std::move(outside)));
    }
}

// Ahead of a statement that includes a file: the variables the block has declared so far, and the parameters in the function's body
void parser::name_block_variables(std::vector<declaration_ptr>& out, size_t declared, const source_location& at) {
    auto& scope = function_scope_stack_.back();
    auto& mark = scope.block_marks.back();
    variable_slots own;
    if (!mark.includes) {
        scope.includes = mark.includes = true;
        mark.named = mark.shadowed;
        if (scope.block_marks.size() == 1) { own = outer_variables(mark.shadowed); }
    }
    for (; mark.named < declared; ++mark.named) {
        const auto variable = scope.symbol_to_slot.find(scope.shadow_undo[mark.named].first);
        if (variable != scope.symbol_to_slot.end()) { own.push_back(*variable); }
    }
    name_variables(out, own, at);
}

// `{ include(p); print(n); }` with an n of the function outside it is `{ auto& n = n; { include(p); print(n); } }`: the file sees n, and n
// behind the include, read by name, is the file's variable where the file declares one. Where the block itself stands behind an include, n has
// its name already, the one or the other
statement_ptr parser::name_outer_variables(std::shared_ptr<block_stmt> block) {
    if (!in_function_scope()) { return block; }
    const auto& scope = function_scope_stack_.back();
    const auto& marks = scope.block_marks;
    if (marks.size() == 1 || !marks.back().includes) { return block; }
    variable_slots outer = outer_variables(marks.back().shadowed);
    std::erase_if(outer, [&](const auto& variable) { return behind_include(scope, variable.first, marks.size() - 1); });
    std::vector<declaration_ptr> declarations;
    name_variables(declarations, outer, block->location);
    if (declarations.empty()) { return block; }
    declarations.push_back(std::make_shared<statement_decl>(block->location, block));
    return std::make_shared<block_stmt>(block->location, std::move(declarations));
}

// The text of a file an include runs in a block: what stands around the include is declared ahead of it, and it is the code of the class there
void parser::stand_at_include() {
    splice_spelled_.assign(1, included_as_);
    for (const include_names::name& seen : around_->seen) {
        if (seen.kind == include_names::kind_t::namespace_member) { continue; }
        const uint64_t type = seen.kind == include_names::kind_t::enumeration ? symbolizer_->intern(seen.of) : 0;
        program_block_names_.push_back({symbolizer_->intern(seen.spelled), seen.kind == include_names::kind_t::variable, type, &seen});
    }
    begin_block_scope();
    if (around_->enclosing_class.empty()) { return; }
    enclosing_class_ = symbolizer_->intern_with_view(around_->enclosing_class).second;
    program_nests_ = detail::engine_access::namespace_class_known(*engine_, *namespace_queries_.insert("::").first);
    if (!unit_classes_ && (program_nests_ || around_->object != include_names::barrier::none)) { unit_classes_ = std::make_shared<detail::program_class_map>(); }
}

// A use of a name a block at program scope declares, or the code around the include that runs this text does
void parser::check_block_name(const declared_name& name) {
    using barrier = include_names::barrier;
    switch (name.around ? name.around->held_out : barrier::none) {
        case barrier::named_function: refuse_enclosing_local(name.around->of, name.symbol_id); return;
        case barrier::capture_list: refuse_uncaptured_local(name.symbol_id); return;
        case barrier::default_capture: refuse_late_capture(name.around->spelled, previous()); return;
        case barrier::none: break;
    }
    if (!name.variable) { return; }
    for (const auto& scope : function_scope_stack_) {
        if (refuse_enclosing_local(scope, name.symbol_id)) { return; }
    }
}

// A use of the object whose code the include that runs this text stands in: this, super, or a member by its bare name
void parser::check_object_around(const token& at, std::string_view member) {
    if (!around_ || around_->static_code) { return; }
    if (around_->object == include_names::barrier::capture_list) {
        report_error("lambda capture list does not capture 'this'" + (member.empty() ? std::string() : " for member '" + std::string(member) + "'") + "; use [this], [=] or [&]", at);
    } else if (around_->object == include_names::barrier::default_capture) {
        refuse_late_capture("this", at);
    }
}

void parser::refuse_late_capture(std::string_view name, const token& at) {
    const std::string held(name);
    report_error("the lambda that includes this file does not capture '" + held + "': it is made before the file is read, and [&], [=] and => take what its own code names; name '" +
                 held + "' in its capture list or its body", at);
}

std::string detail::block_declaration_text(std::string_view a_kind, std::string_view a_name, std::string_view a_included) {
    const std::string kind(a_kind);
    std::string result = kind + " '" + std::string(a_name) + "' is declared inside a block or a function body: a " + kind +
                         (kind == "namespace" ? " is declared at program scope or in a namespace" : " is declared at program scope, in a namespace or in a class");
    if (!a_included.empty()) { result += "; import '" + std::string(a_included) + "' instead of including it there"; }
    return result;
}

void parser::refuse_in_block(std::string_view kind, const token& name) {
    report_error(detail::block_declaration_text(kind, name.lexeme, splice_spelled_.empty() ? std::string_view{} : splice_spelled_.back()), name);
}

// A file this parse reads into the program (an include in a block or a function body, a template): its bytes from the engine's loader, noted
// with the stamp of those bytes. False = it cannot be opened, or it never read whole (unsettled_file_ names it then).
bool parser::load_spliced(const std::string& resolved_path, std::string& content) {
    detail::loaded_source loaded = detail::engine_access::load_source(*engine_, resolved_path, detail::source_mode::binary);
    if (loaded.status == detail::loaded_source::state::unsettled && unsettled_file_.empty()) { unsettled_file_ = resolved_path; }
    if (loaded.status != detail::loaded_source::state::loaded) return false;
    spliced_files_.push_back({resolved_path, loaded.stamp.mtime, loaded.stamp.size, detail::jaibite_identity_of(loaded.text)});
    content = std::move(loaded.text);
    return true;
}

// A literal include in a block or a function body is textual at parse time, as C++'s is: the included file's declarations are
// parsed here, in this scope, so the function's parameters and locals are theirs and theirs are the function's, and the
// checker and both backends see one text. A computed path stays a runtime include (it runs in the environment of
// its block, where name_block_variables names the frame's variables for it), an unresolved or unreadable path is left to the runtime include's own error, and a function
// without an include pays nothing.
bool parser::splice_include(const declaration_ptr& decl, std::vector<declaration_ptr>& out) {
    if (!decl || decl->get_type() != node_type::include_decl || !in_block() || !engine_) return false;
    auto* inc = static_cast<include_decl*>(decl.get());
    std::string path = inc->path;
    if (inc->path_expr) {
        if (inc->path_expr->get_type() != node_type::literal_expr) return false;
        const auto* lit = static_cast<const literal_expr*>(inc->path_expr.get());
        if (lit->value.raw_storage_index() != script_value::TYPEID_STRING) return false;
        path = std::string(lit->value.unchecked_as_string());
    }
    if (!engine_->is_enabled(permissions::filesystem)) return false;
    auto resolved = resolve_include_path(path, engine_, decl->location.filename);
    if (!resolved) return false;
    if (splice_depth_ >= 32 || std::find(splice_active_.begin(), splice_active_.end(), resolved.value()) != splice_active_.end()) {
        report_error_at("include '" + path + "' includes itself or nests too deep", decl->location);
        return true;
    }
    std::string content;
    if (!load_spliced(resolved.value(), content)) {
        if (unsettled_file_ != resolved.value()) return false;
        report_error_at(detail::unsettled_source_text(resolved.value()), decl->location);
        return true;
    }
    lexer lex(content, symbolizer_, resolved.value());
    const std::vector<token> lexed = lex.tokenize();
    std::vector<token> qualified;
    const std::vector<token>& own = qualify_namespace_classes(lexed, qualified) ? qualified : lexed;
    std::vector<token> used;   // the included file's own using declarations apply to its own text only
    const std::vector<token>& tokens = apply_using_declarations(own, used) ? used : own;
    const std::vector<token>* saved_stream = stream_;
    const size_t saved_current = current_;
    const std::optional<token> saved_pushed_back = pushed_back_token_;
    stream_ = &tokens; current_ = 0; pushed_back_token_.reset();
    ++splice_depth_; splice_active_.push_back(resolved.value()); splice_spelled_.push_back(path);
    while (!is_at_end()) {
        const size_t errors_before = errors_.size();
        auto d = block_declaration(out);
        if (!d) {
            if (errors_.size() == errors_before && d.error() != std::error_code()) { report_error(format_error(d, *symbolizer_), peek()); }
            synchronize();
        }
    }
    splice_spelled_.pop_back();
    splice_active_.pop_back(); --splice_depth_;
    stream_ = saved_stream; current_ = saved_current; pushed_back_token_ = saved_pushed_back;
    paren_close_.erase(&tokens);
    return true;
}

checked_result<statement_ptr> parser::expression_statement() {
    JAISCRIPT_TRY_ASSIGN(expression_ptr expr, expression());
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after expression"));
    return std::make_shared<expression_stmt>(expr->location, expr);
}

// `if (a = b)`: the assignment is the condition itself; `if ((a = b))` has parentheses of its own and is left unmarked
void parser::mark_bare_condition(const expression_ptr& condition, size_t first_token) {
    note_read_for_truth(condition);
    if (!condition || condition->get_type() != node_type::assignment_expr) return;
    auto* assign = static_cast<assignment_expr*>(condition.get());
    if (assign->op.type != token_type::equal || assign->incdec_desugar) return;
    if ((*stream_)[first_token].type == token_type::left_paren) {
        size_t depth = 0;
        size_t at = first_token;
        for (; at < current_; ++at) {
            const token_type k = (*stream_)[at].type;
            if (k == token_type::left_paren) { ++depth; }
            else if (k == token_type::right_paren && --depth == 0) { break; }
        }
        if (at + 1 == current_) return;
    }
    assign->bare_condition = true;
}

// A ';' before the ')' that closes an if's parentheses: C++17's `if (init; condition)`
bool parser::init_statement_ahead() const {
    size_t depth = 0;
    for (size_t at = current_; at < stream_->size(); ++at) {
        switch ((*stream_)[at].type) {
            case token_type::left_paren: case token_type::left_bracket: case token_type::left_brace: ++depth; break;
            case token_type::right_paren: case token_type::right_bracket: case token_type::right_brace:
                if (depth == 0) { return false; }
                --depth;
                break;
            case token_type::semicolon:
                if (depth == 0) { return true; }
                break;
            default: break;
        }
    }
    return false;
}

// One declarator and no ';' (a for's init, a condition's declaration); null when an expression is ahead. In a condition a type
// declares only where a name follows it (`int(x)` is an expression there), and after a class name's '&' only where '=' follows
// the name (`a & b` is an expression); the initializer is the condition
JAI_NOINLINE checked_result<declaration_ptr> parser::unterminated_declaration(bool condition) {
    const token const_at = peek();
    const bool is_const = match(token_type::const_keyword);
    const bool keyword_type = check(token_type::auto_keyword) || check(token_type::var_keyword) ||
                              check(token_type::int_keyword) || check(token_type::float_keyword) ||
                              check(token_type::string_keyword) || check(token_type::bool_keyword) ||
                              check(token_type::char_keyword) || check(token_type::array_keyword) ||
                              check(token_type::map_keyword) || check(token_type::shared_ptr_keyword) ||
                              check(token_type::weak_ptr_keyword) || callable_type_ahead();
    bool declares = keyword_type && !condition;
    if (!declares && (keyword_type || check(token_type::identifier))) {
        const size_t type_start = current_;
        const size_t errors_before = errors_.size();
        const std::optional<token> pushed_before = pushed_back_token_;
        const size_t uses_before = generic_uses_.size();
        auto type_probe = parse_type();
        if (type_probe && errors_.size() == errors_before) {
            const bool binary_and = match(token_type::ampersand) && condition && !keyword_type;
            declares = check(token_type::identifier) &&
                       (!binary_and || (current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::equal));
        }
        current_ = type_start;
        errors_.resize(errors_before);
        pushed_back_token_ = pushed_before;
        generic_uses_.resize(uses_before);
    }
    // const i = 0: const alone is const auto
    const bool bare_const = is_const && check(token_type::identifier) && current_ + 1 < stream_->size() &&
                            (*stream_)[current_ + 1].type == token_type::equal;
    if (!declares && !bare_const) {
        if (is_const) {
            report_foreign(detail::foreign_word::const_misplaced, const_at);
            return make_error_code(parse_error_code::syntax_error);
        }
        return declaration_ptr();
    }
    type_info_ptr type;
    if (!bare_const) {
        JAISCRIPT_TRY_ASSIGN(type_info_ptr spelled_type, parse_type());
        type = std::move(spelled_type);
    }
    if (match(token_type::ampersand)) { type = reference_to(type); }
    JAISCRIPT_TRY_ASSIGN(token name, consume_name("expected variable name", "variable"));

    expression_ptr initializer = nullptr;
    const bool spelled_initializer = match(token_type::equal);
    if (spelled_initializer) {
        JAISCRIPT_TRY_ASSIGN(initializer, expression());
    } else if (condition) {
        report_error("a condition's declaration needs an initializer: if (auto " + std::string(name.lexeme) + " = e)", name);
        return make_error_code(parse_error_code::syntax_error);
    } else {
        initializer = default_initializer(type, name.location);
    }

    auto declared = std::make_shared<variable_decl>(name.location, type, name.lexeme, get_symbol_id(name), initializer);
    declared->default_initialized = is_const && !spelled_initializer;
    if (declared->name_id != UINT64_MAX) {
        declared->slot_index = allocate_slot(declared->name_id);
    }
    if (is_const && !finish_const(declared, const_at, false)) { return make_error_code(parse_error_code::syntax_error); }
    return declaration_ptr(declared);
}

// What stands between an if's or a while's parentheses: an expression, or one declaration whose variable is the condition
// (C++17 `if (auto d = e)`); an if may lead with an init statement (`if (init; condition)`). The declarations are returned in
// order, and the statement that owns them wraps itself in their block
checked_result<expression_ptr> parser::condition_clause(std::vector<declaration_ptr>& declarations, bool init_allowed) {
    if (init_allowed && init_statement_ahead()) {
        if (!check(token_type::semicolon)) {
            JAISCRIPT_TRY_ASSIGN(declaration_ptr init, unterminated_declaration(false));
            if (!init) {
                JAISCRIPT_TRY_ASSIGN(expression_ptr expr, expression());
                init = std::make_shared<statement_decl>(expr->location, std::make_shared<expression_stmt>(expr->location, expr));
            }
            declarations.push_back(std::move(init));
        }
        JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after the init statement of an if"));
    }
    const size_t condition_start = current_;
    JAISCRIPT_TRY_ASSIGN(declaration_ptr declared, unterminated_declaration(true));
    if (declared) {
        const auto* variable = static_cast<const variable_decl*>(declared.get());
        expression_ptr value = hidden_identifier(variable->name_id, variable->name, variable->location);
        declarations.push_back(std::move(declared));
        return value;
    }
    JAISCRIPT_TRY_ASSIGN(expression_ptr condition, expression());
    mark_bare_condition(condition, condition_start);
    return condition;
}

checked_result<statement_ptr> parser::if_statement() {
    const token& ifToken = previous();

    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'if'"));
    block_scope_guard condition_scope(*this);   // a name the condition declares lives to the end of the else
    std::vector<declaration_ptr> declarations;
    JAISCRIPT_TRY_ASSIGN(expression_ptr condition, condition_clause(declarations, /*init_allowed=*/true));
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after if condition"));

    JAISCRIPT_TRY_ASSIGN(statement_ptr then_statement, substatement());
    statement_ptr else_statement = nullptr;

    if (match(token_type::else_keyword)) {
        JAISCRIPT_TRY_ASSIGN(else_statement, substatement());
    }

    statement_ptr test = std::make_shared<if_stmt>(ifToken.location, condition, then_statement, else_statement);
    if (declarations.empty()) { return test; }
    declarations.push_back(std::make_shared<statement_decl>(ifToken.location, std::move(test)));
    return std::make_shared<block_stmt>(ifToken.location, std::move(declarations));
}

checked_result<statement_ptr> parser::while_statement() {
    const token& whileToken = previous();
    jump_scope loop(jumps_, {jumps_.breakable + 1, jumps_.continuable + 1, jumps_.parallel_body});

    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'while'"));
    block_scope_guard turn_scope(*this);   // a name the condition declares is made again for each turn
    std::vector<declaration_ptr> declarations;
    JAISCRIPT_TRY_ASSIGN(expression_ptr condition, condition_clause(declarations, /*init_allowed=*/false));
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after while condition"));

    JAISCRIPT_TRY_ASSIGN(statement_ptr body, substatement());

    if (declarations.empty()) { return std::make_shared<while_stmt>(whileToken.location, condition, body); }
    // while (T x = e) body: for (;;) { T x = e; if (!x) break; body }
    const source_location& at = whileToken.location;
    token bang(token_type::bang, "!", at);
    statement_ptr leave = std::make_shared<if_stmt>(at, std::make_shared<unary_expr>(at, bang, condition), std::make_shared<break_stmt>(at));
    declarations.push_back(std::make_shared<statement_decl>(at, std::move(leave)));
    declarations.push_back(std::make_shared<statement_decl>(body->location, body));
    return std::make_shared<for_stmt>(at, nullptr, nullptr, nullptr, std::make_shared<block_stmt>(at, std::move(declarations)));
}

// parallel_for (auto& x : arr) { body } — range-for SYNTAX, but the body is parsed as a
// ONE-PARAMETER FUNCTION BODY (fresh function scope: loop variable = slot 0, own
// local_count): workers execute it as a synthesized function, so an enclosing frame's
// slots must never be stamped on body identifiers (slot_lookup_boundary_). Enclosing
// names in the body resolve by symbol through the worker environment at runtime: the region
// barrier provisions captured reads there, globals from the environment chain and the
// enclosing frame's locals from the slots recorded in frame_captures.
checked_result<statement_ptr> parser::parallel_for_statement() {
    jump_scope loop(jumps_, {0, 1, true});
    token forToken = previous();

    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'parallel_for'"));

    bool is_const = match(token_type::const_keyword);
    JAISCRIPT_TRY_ASSIGN(type_info_ptr element_type, parse_type());
    const bool is_reference = match(token_type::ampersand);
    if (!check(token_type::identifier)) {
        report_error("expected loop variable name in parallel_for", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    token varName = advance();
    // auto& mutates the owned element in place (the loop's output channel);
    // plain auto gets a worker-local COPY - zero side effects, still legal
    // Zip: `, decl` repeats declare further loop variables over further arrays (same length)
    std::vector<parameter> extra_params;
    std::vector<expression_ptr> extra_containers;
    expression_ptr container;
    if (match(token_type::equal)) {
        JAISCRIPT_TRY_ASSIGN(container, counted_parallel_range(element_type, is_reference, is_const, varName));
    } else {
        while (match(token_type::comma)) {
            bool extra_const = match(token_type::const_keyword);
            JAISCRIPT_TRY_ASSIGN(type_info_ptr extra_type, parse_type());
            const bool extra_ref = match(token_type::ampersand);
            if (!check(token_type::identifier)) {
                report_error("expected loop variable name in parallel_for", peek());
                return make_error_code(parse_error_code::syntax_error);
            }
            token extraName = advance();
            parameter extra(extra_type, std::string(extraName.lexeme), extra_ref, extra_const);
            extra.symbol_id = get_symbol_id(extraName);
            extra_params.push_back(std::move(extra));
        }
        JAISCRIPT_TRY(expect(token_type::colon, "expected ':' after parallel_for loop variable"));

        // The containers evaluate in the ENCLOSING scope on the calling thread
        JAISCRIPT_TRY_ASSIGN(container, expression());
        while (match(token_type::comma)) {
            JAISCRIPT_TRY_ASSIGN(expression_ptr extra_container, expression());
            extra_containers.push_back(std::move(extra_container));
        }
        if (extra_containers.size() != extra_params.size()) {
            report_error("parallel_for zip: one array per loop variable (" + std::to_string(1 + extra_params.size()) +
                         " variables, " + std::to_string(1 + extra_containers.size()) + " arrays)", peek());
            return make_error_code(parse_error_code::syntax_error);
        }
    }
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after parallel_for range"));

    parameter loop_param(element_type, std::string(varName.lexeme), is_reference, is_const);
    loop_param.symbol_id = get_symbol_id(varName);

    enter_function_scope();
    const size_t saved_boundary = slot_lookup_boundary_;
    slot_lookup_boundary_ = function_scope_stack_.size() - 1;
    parallel_frame_captures_.emplace_back();
    if (loop_param.symbol_id != UINT64_MAX) {
        loop_param.slot_index = allocate_slot(loop_param.symbol_id);
    }
    for (auto& extra : extra_params) {   // slots 1..m-1, before the body's locals
        if (extra.symbol_id != UINT64_MAX) { extra.slot_index = allocate_slot(extra.symbol_id); }
    }
    std::vector<std::pair<uint64_t, size_t>> frame_captures;
    auto restore_scope = [&]() {
        slot_lookup_boundary_ = saved_boundary;
        frame_captures = std::move(parallel_frame_captures_.back());
        parallel_frame_captures_.pop_back();
        return exit_function_scope();
    };
    if (!match(token_type::left_brace)) {
        restore_scope();
        report_error("expected '{' for parallel_for body", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    auto body_result = block_statement();
    if (!body_result) {
        restore_scope();
        return body_result;
    }
    auto node = std::make_shared<parallel_for_stmt>(forToken.location, std::move(loop_param),
                                                    std::move(container), body_result.value());
    node->extra_params = std::move(extra_params);
    node->extra_containers = std::move(extra_containers);
    node->local_count = restore_scope();
    node->frame_captures = std::move(frame_captures);
    return node;
}

// A step the serial loop would evaluate to the same value every time: names, literals and operators, no call or store
static bool loop_invariant_step(const jai::expression* e) {
    if (!e) { return true; }
    switch (e->get_type()) {
        case node_type::call_expr: case node_type::assignment_expr: case node_type::lambda_expr: case node_type::new_expr:
        case node_type::yield_expr: case node_type::throw_expr: case node_type::import_expr: case node_type::include_expr:
            return false;
        case node_type::unary_expr: {
            const token_type op = static_cast<const unary_expr*>(e)->op.type;
            if (op == token_type::plus_plus || op == token_type::minus_minus) { return false; }
            break;
        }
        default:
            break;
    }
    bool result = true;
    detail::for_each_child_expression(e, [&](const jai::expression* child) { result = result && loop_invariant_step(child); });
    return result;
}

// parallel_for (int i = a; i < b; i++): one int variable stepped by a fixed amount toward a bound, so it visits each index of
// one arithmetic sequence once. The range is that sequence: __jai_parallel_range(a, b, k, comparison, step kind) evaluates
// a, b and k once, in order, before the region (detail::parallel_counted_range); the region iterates it as an index array
checked_result<expression_ptr> parser::counted_parallel_range(const type_info_ptr& element_type, bool is_reference, bool is_const, const token& variable) {
    auto refuse = [&](const char* text) -> checked_result<expression_ptr> {
        report_error(text, peek());
        return make_error_code(parse_error_code::syntax_error);
    };
    const bool int_variable = !is_reference && !is_const &&   // a null type is auto
                              (!element_type || (element_type->base_type == script_value_type::jai_int_type && !element_type->is_byte_element()));
    if (!int_variable) { return refuse("parallel_for: a counted loop declares one int variable (int i = a or auto i = a)"); }
    const source_location at = variable.location;
    JAISCRIPT_TRY_ASSIGN(expression_ptr start, expression());
    if (!match(token_type::semicolon)) { return refuse("parallel_for: a counted loop declares one int variable (int i = a or auto i = a)"); }
    auto names_variable = [&]() { return check(token_type::identifier) && peek().lexeme == variable.lexeme; };
    const char* compares = "parallel_for: a counted loop compares its variable with a bound (i < b, i <= b, i > b or i >= b)";
    if (!names_variable()) { return refuse(compares); }
    advance();
    script_int comparison = 0;
    if (match(token_type::less)) { comparison = 0; }
    else if (match(token_type::less_equal)) { comparison = 1; }
    else if (match(token_type::greater)) { comparison = 2; }
    else if (match(token_type::greater_equal)) { comparison = 3; }
    else { return refuse(compares); }
    JAISCRIPT_TRY_ASSIGN(expression_ptr bound, operator_expression(k_shift_precedence));
    if (!match(token_type::semicolon)) { return refuse(compares); }
    const char* steps = "parallel_for: a counted loop must step its variable by a fixed amount toward a bound (write i++, i--, i += k or i -= k)";
    script_int step_kind = 0;   // 1 ++, -1 --, 2 +=, -2 -=
    expression_ptr step;
    if (match(token_type::plus_plus) || match(token_type::minus_minus)) {
        step_kind = previous().type == token_type::plus_plus ? 1 : -1;
        if (!names_variable()) { return refuse(steps); }
        advance();
    } else if (names_variable()) {
        advance();
        if (match(token_type::plus_plus) || match(token_type::minus_minus)) {
            step_kind = previous().type == token_type::plus_plus ? 1 : -1;
        } else if (match(token_type::plus_equal) || match(token_type::minus_equal)) {
            step_kind = previous().type == token_type::plus_equal ? 2 : -2;
            JAISCRIPT_TRY_ASSIGN(step, expression());
            if (!loop_invariant_step(step.get())) { return refuse(steps); }
        } else {
            return refuse(steps);
        }
    } else {
        return refuse(steps);
    }
    if (!check(token_type::right_paren)) { return refuse(steps); }
    // a constant step's direction is known here: zero, or away from the bound, never ends the serial loop
    std::optional<script_int> constant = 1;
    if (step) {
        constant.reset();
        const jai::expression* e = step.get();
        bool negated = false;
        if (e->get_type() == node_type::unary_expr && static_cast<const unary_expr*>(e)->op.type == token_type::minus) {
            negated = true;
            e = static_cast<const unary_expr*>(e)->operand.get();
        }
        if (e && e->get_type() == node_type::literal_expr && static_cast<const literal_expr*>(e)->value.is_int()) {
            const script_int v = static_cast<const literal_expr*>(e)->value.unchecked_as_int();
            constant = negated ? (v == 0 ? 0 : (v > 0 ? -1 : 1)) : (v == 0 ? 0 : (v > 0 ? 1 : -1));
        }
    }
    if (constant) {
        if (*constant == 0) { return refuse("parallel_for: a counted loop's step must not be zero"); }
        if ((comparison <= 1) != (*constant * step_kind > 0)) {
            return refuse("parallel_for: a counted loop must step toward its bound (i < b and i <= b count up, i > b and i >= b count down)");
        }
    }
    if (!step) {
        step = std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, script_int(1)));
    }
    auto [range_id, range_view] = symbolizer_->intern_with_view(parallel_for_stmt::k_counted_range);
    auto callee = std::make_shared<identifier_expr>(at, range_view, range_id);
    bind_name(*callee);
    std::vector<expression_ptr> arguments;
    arguments.push_back(std::move(start));
    arguments.push_back(std::move(bound));
    arguments.push_back(std::move(step));
    arguments.push_back(std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, comparison)));
    arguments.push_back(std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, step_kind)));
    return expression_ptr(std::make_shared<call_expr>(at, callee, std::move(arguments)));
}

checked_result<statement_ptr> parser::for_statement() {
    jump_scope loop(jumps_, {jumps_.breakable + 1, jumps_.continuable + 1, jumps_.parallel_body});
    token forToken = previous();

    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'for'"));

    // Save position for potential backtracking
    size_t savedPosition = current_;

    // Try to parse as range-based for loop first
    // This will be: [const] type [&] identifier : expression
    bool is_const = match(token_type::const_keyword);
    bool is_reference = false;
    type_info_ptr element_type = nullptr;
    // for (const x : xs) and for (const [k, v] : m): const alone is const auto, as in a declaration (const x = e;)
    const bool bare_const = is_const && (check(token_type::left_bracket) ||
        (check(token_type::identifier) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::colon));
    if (is_const && (check(token_type::colon) || check(token_type::ampersand))) {
        report_error("a range-for's const variable needs a name: for (const x : xs)", peek());
        return make_error_code(parse_error_code::syntax_error);
    }

    // Check if we have a type followed by optional & and identifier : pattern (every type spelling: array<int>,
    // map<string, int>, shared_ptr<C>, weak_ptr<C> start with keywords)
    if (bare_const || is_type_keyword_token(peek().type) || check(token_type::identifier)) {

        if (!bare_const) {
            // Parse the type
            auto element_type_result = parse_type();
            if (!element_type_result) {
                // Failed to parse type, restore position and try traditional for
                current_ = savedPosition;
                goto traditional_for;
            }
            element_type = std::move(element_type_result.value());

            // Check for reference after type
            if (match(token_type::ampersand)) {
                is_reference = true;
            }
        }

        // for (auto [k, v] : m): the entry's key and value by name, C++17's structured binding. The loop walks a hidden entry
        // variable and the names are declarations reading its halves: by value both are the iteration's copies, with auto& the
        // value is a reference to the map's entry (detail::stamp_map_entry_bindings marks the shape for both backends). Any other
        // count of names unpacks an array element as auto [a, b, c] = element; does
        const token_type spelled = (*stream_)[savedPosition + (is_const ? 1 : 0)].type;
        if (check(token_type::left_bracket) && (bare_const || spelled == token_type::auto_keyword || spelled == token_type::var_keyword)) {
            const token bracket = advance();
            std::vector<token> names;
            do {
                JAISCRIPT_TRY_ASSIGN(token name, consume_name("expected a name in the structured binding", "variable"));
                names.push_back(name);
            } while (match(token_type::comma));
            JAISCRIPT_TRY(expect(token_type::right_bracket, "expected ']' after the structured binding's names"));
            const bool by_position = names.size() != 2;
            if (by_position && is_reference) {
                report_error("a structured binding of " + std::to_string(names.size()) +
                             " names copies an array element's values: for (auto [a, b, c] : rows); a map entry binds two names", bracket);
                return make_error_code(parse_error_code::syntax_error);
            }
            JAISCRIPT_TRY(expect(token_type::colon, "expected ':' after the structured binding"));
            JAISCRIPT_TRY_ASSIGN(expression_ptr container, expression());
            JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after range expression"));

            block_scope_guard loop_var_scope(*this);
            const auto [pair_id, pair_name] = hidden_name("entry");
            const size_t pair_slot = in_function_scope() ? allocate_slot(pair_id) : SIZE_MAX;
            std::vector<declaration_ptr> bindings;
            if (by_position) {
                auto destructure = std::make_shared<destructuring_decl>(bracket.location, hidden_identifier(pair_id, pair_name, bracket.location));
                for (const token& name : names) {
                    auto [name_id, name_view] = symbolizer_->intern_with_view(name.lexeme);
                    destructure->names.push_back({name_view, name_id});
                    destructure->slot_indices.push_back(allocate_slot(name_id));
                }
                destructure->is_const = is_const;
                destructure->is_var = spelled == token_type::var_keyword;
                bindings.push_back(std::move(destructure));
            }
            const char* halves[2] = {"first", "second"};
            for (size_t i = 0; i < 2 && !by_position; ++i) {
                // by reference both names are references: an array element's two elements, an object's members, a map entry's value
                // and a reference to a copy of its key (a map key is read-only, as std::map's const Key is)
                const type_info_ptr binding_type = is_reference ? reference_to(element_type) : element_type;
                auto [half_id, half_view] = symbolizer_->intern_with_view(halves[i]);
                auto half = std::make_shared<member_expr>(names[i].location, hidden_identifier(pair_id, pair_name, names[i].location), half_view, half_id, false);
                auto binding = std::make_shared<variable_decl>(names[i].location, binding_type, names[i].lexeme,
                                                               get_symbol_id(names[i]), half);
                binding->is_const = is_const;
                binding->slot_index = allocate_slot(binding->name_id);
                bindings.push_back(std::move(binding));
            }
            JAISCRIPT_TRY_ASSIGN(statement_ptr body, substatement());
            bindings.push_back(std::make_shared<statement_decl>(body->location, body));
            auto block = std::make_shared<block_stmt>(body->location, std::move(bindings));
            auto result = std::make_shared<range_for_stmt>(forToken.location, element_type, pair_name, pair_id, is_reference, is_const, container, block);
            result->variable_slot_index = pair_slot;
            detail::stamp_map_entry_bindings(*result, symbolizer_);
            return result;
        }

        // Must have an identifier
        if (check(token_type::identifier)) {
            token varName = advance();

            // Check for colon - this indicates range-based for
            if (match(token_type::colon)) {
                // This is a range-based for loop!
                // Parse the container in the OUTER scope (it must not see the
                // loop variable's slot).
                JAISCRIPT_TRY_ASSIGN(expression_ptr container, expression());
                JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after range expression"));

                // Allocate the loop variable's slot BEFORE parsing the body so
                // that references to it inside the body resolve to this slot.
                // The loop variable's name stops resolving after the loop closes.
                block_scope_guard loop_var_scope(*this);
                uint64_t var_id = get_symbol_id(varName);
                size_t var_slot = SIZE_MAX;
                if (var_id != UINT64_MAX) {
                    var_slot = allocate_slot(var_id);
                }

                JAISCRIPT_TRY_ASSIGN(statement_ptr body, substatement());

                auto result = std::make_shared<range_for_stmt>(
                    forToken.location, element_type, varName.lexeme, var_id,
                    is_reference, is_const, container, body
                );
                result->variable_slot_index = var_slot;

                return result;
            }
        }
    }

    // Not a range-based for loop, restore position and parse as traditional for
    current_ = savedPosition;

traditional_for:
    // Init — the loop variable's slot stops resolving after the loop closes
    block_scope_guard loop_var_scope(*this);
    declaration_ptr init = nullptr;
    if (!match(token_type::semicolon)) {
        JAISCRIPT_TRY_ASSIGN(init, unterminated_declaration(false));
        if (!init) {
            JAISCRIPT_TRY_ASSIGN(expression_ptr expr, expression());
            init = std::make_shared<expression_decl>(expr->location, std::move(expr));
        }
    }

    // Consume semicolon after init
    if (init) {
        if (!match(token_type::semicolon)) [[unlikely]] {
            if (init->get_type() == node_type::expression_decl) { return expected_token("expected ';' after for loop initializer"); }
            return declaration_end_missing("expected ';' after for loop initializer", detail::foreign_word::for_multiple_declarators);
        }
    }

    // Condition
    expression_ptr condition = nullptr;
    if (!check(token_type::semicolon)) {
        const size_t condition_start = current_;
        JAISCRIPT_TRY_ASSIGN(condition, expression());
        mark_bare_condition(condition, condition_start);
    }
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after for loop condition"));

    // Update
    expression_ptr update = nullptr;
    if (!check(token_type::right_paren)) {
        JAISCRIPT_TRY_ASSIGN(update, expression());
    }
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after for loop clauses"));

    JAISCRIPT_TRY_ASSIGN(statement_ptr body, substatement());

    return std::make_shared<for_stmt>(forToken.location, init, condition, update, body);
}

checked_result<statement_ptr> parser::return_statement() {
    const token& returnToken = previous();

    expression_ptr value = nullptr;
    if (!check(token_type::semicolon)) {
        if (in_constructor_) {
            report_error("a constructor cannot return a value (a bare 'return;' ends it early and the call yields the instance)", returnToken);
            return make_error_code(parse_error_code::syntax_error);
        }
        JAISCRIPT_TRY_ASSIGN(value, expression());
        if (returns_reference_ && !in_coroutine_) { value = reference_binding(std::move(value)); }
    }

    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after return value"));

    auto ret = std::make_shared<return_stmt>(returnToken.location, value);
    discard_returned_call(*ret);
    return ret;
}

// A body that declares no value to return returns a call that returns nothing as C++ does (`return f();` in a void function)
void parser::discard_returned_call(return_stmt& a_return) const {
    if (!a_return.value || returns_value_ || in_coroutine_) { return; }
    a_return.value_discarded = true;
    mark_result_discarded(a_return.value.get());
}

parser::returns_scope::returns_scope(parser& a_parser, const type_info* declared) : p(a_parser), reference(a_parser.returns_reference_), value(a_parser.returns_value_) {
    p.returns_reference_ = declared && declared->base_type == script_value_type::jai_reference_type;
    p.returns_value_ = declares_a_value(declared);
}

// A declared result that is a value: not void or auto (a deduced body returns whatever its returns give); var declares one
bool parser::declares_a_value(const type_info* a_type) {
    if (!a_type) { return false; }
    if (a_type->base_type == script_value_type::jai_null_type && a_type->type_name == "void") { return false; }
    return a_type->type_name != "auto";
}

checked_result<statement_ptr> parser::break_statement() {
    token breakToken = previous();
    if (jumps_.breakable == 0) {
        report_error(jumps_.parallel_body ? "'break' is not allowed in a parallel_for body: iterations are independent; use 'continue' for the next element"
                                          : "'break' outside a loop or switch", breakToken);
    }
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after 'break'"));
    return std::make_shared<break_stmt>(breakToken.location);
}

checked_result<statement_ptr> parser::continue_statement() {
    token continueToken = previous();
    if (jumps_.continuable == 0) {
        report_error("'continue' outside a loop", continueToken);
    }
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after 'continue'"));
    return std::make_shared<continue_stmt>(continueToken.location);
}

checked_result<statement_ptr> parser::try_statement() {
    token tryToken = previous();

    // Parse try block
    JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' after 'try'"));
    JAISCRIPT_TRY_ASSIGN(statement_ptr try_block, block_statement());

    // Must have catch block
    JAISCRIPT_TRY(expect(token_type::catch_keyword, "expected 'catch' after try block"));

    // Optional catch variable: a block-scoped local of the catch body (slot in a
    // function frame, scope env at top level), exactly the range-for variable's shape
    std::string catch_var;
    uint64_t catch_var_id = UINT64_MAX;
    size_t catch_slot = SIZE_MAX;
    block_scope_guard catch_var_scope(*this);
    // `(Type name)`: a typed clause; `(name)`, `(var name)`, `(auto name)` and no parentheses catch everything
    const auto typed_clause = [this]() {
        if (!check(token_type::left_paren) || current_ + 2 >= stream_->size()) { return false; }
        const token& first = (*stream_)[current_ + 1];
        const token& second = (*stream_)[current_ + 2];
        if (first.type == token_type::var_keyword || first.type == token_type::auto_keyword) { return false; }
        return !(first.type == token_type::identifier && second.type == token_type::right_paren);
    };
    if (!typed_clause()) {
        if (match(token_type::left_paren)) {
            if (!match(token_type::var_keyword)) { (void)match(token_type::auto_keyword); }
            JAISCRIPT_TRY_ASSIGN(token var_name, consume(token_type::identifier, "expected variable name in catch"));
            catch_var = var_name.lexeme;
            JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after catch variable"));
            catch_var_id = get_symbol_id(var_name);
            if (catch_var_id != UINT64_MAX) {
                catch_slot = allocate_slot(catch_var_id);
            }
        }

        // Parse catch block
        JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' after 'catch'"));
        JAISCRIPT_TRY_ASSIGN(statement_ptr catch_block, block_statement());
        if (check(token_type::catch_keyword)) {
            report_error("a catch with no type catches everything: it is the last handler of its try", peek());
            return make_error_code(parse_error_code::syntax_error);
        }

        auto result = std::make_shared<try_stmt>(tryToken.location, try_block, catch_block, catch_var);
        result->catch_var_id = catch_var_id;
        result->catch_slot_index = catch_slot;
        return result;
    }

    // Typed clauses are one handler over a hidden variable: each clause is a test of what was caught, tried in order, whose
    // body declares the clause's variable as that value; with no clause for it the error is thrown on (`throw;`)
    const token catch_token = previous();
    // plain locals: the lambdas below name them (a structured binding is not capturable everywhere)
    const auto caught = hidden_name("catch");
    const uint64_t caught_id = caught.first;
    const std::string_view caught_name = caught.second;
    if (in_function_scope()) { catch_slot = allocate_slot(caught_id); }
    const auto takes = hidden_name("catch_takes");
    const uint64_t takes_id = takes.first;
    const std::string_view takes_name = takes.second;
    const auto value = hidden_name("catch_value");
    const uint64_t value_id = value.first;
    const std::string_view value_name = value.second;
    struct clause {
        source_location at;
        expression_ptr test;      // null: the handler that catches everything
        statement_ptr body;
    };
    std::vector<clause> clauses;
    bool first = true;
    while (first || match(token_type::catch_keyword)) {
        first = false;
        const token clause_token = previous();
        if (!clauses.empty() && !clauses.back().test) {
            report_error("a catch with no type catches everything: it is the last handler of its try", clause_token);
            return make_error_code(parse_error_code::syntax_error);
        }
        clause parsed;
        parsed.at = clause_token.location;
        block_scope_guard clause_scope(*this);
        declaration_ptr variable;
        const auto value_of_caught = [&](const source_location& at) {
            std::vector<expression_ptr> arguments{hidden_identifier(caught_id, caught_name, at)};
            return std::make_shared<call_expr>(at, std::make_shared<identifier_expr>(at, value_name, value_id), std::move(arguments));
        };
        // `var& name = <caught>`: the handler's name for the caught value where the clause keeps it dynamic
        const auto name_of_caught = [&](const token& name) {
            auto declared = std::make_shared<variable_decl>(name.location, reference_to(store_type_info(type_info::make_any(*symbolizer_))), name.lexeme, get_symbol_id(name),
                                                            hidden_identifier(caught_id, caught_name, name.location));
            if (declared->name_id != UINT64_MAX) { declared->slot_index = allocate_slot(declared->name_id); }
            return declared;
        };
        if (typed_clause()) {
            advance();
            const bool is_const = match(token_type::const_keyword);
            const token const_at = previous();
            type_info_ptr type;
            std::string type_name;
            if (check(token_type::identifier) && peek().lexeme == "error" && current_ + 1 < stream_->size() &&
                ((*stream_)[current_ + 1].type == token_type::identifier || (*stream_)[current_ + 1].type == token_type::ampersand)) {
                advance();
                type_name = "error";
            } else {
                JAISCRIPT_TRY_ASSIGN(type, parse_type());
                if (!type) {
                    report_error("expected a type in the catch clause: catch (Type name)", peek());
                    return make_error_code(parse_error_code::syntax_error);
                }
                type_name = type->canonical_name();
            }
            (void)match(token_type::ampersand);   // the variable is the thrown value either way
            JAISCRIPT_TRY_ASSIGN(token var_name, consume(token_type::identifier, "expected variable name in catch"));
            JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after catch variable"));
            std::vector<expression_ptr> arguments{hidden_identifier(caught_id, caught_name, var_name.location),
                                                  std::make_shared<literal_expr>(var_name.location, script_value(script_value::ast_literal_tag{}, type_name))};
            parsed.test = std::make_shared<call_expr>(var_name.location, std::make_shared<identifier_expr>(var_name.location, takes_name, takes_id), std::move(arguments));
            std::shared_ptr<variable_decl> declared;
            if (type) {
                declared = std::make_shared<variable_decl>(var_name.location, type, var_name.lexeme, get_symbol_id(var_name), value_of_caught(var_name.location));
                if (declared->name_id != UINT64_MAX) { declared->slot_index = allocate_slot(declared->name_id); }
            } else {
                declared = name_of_caught(var_name);
            }
            if (is_const && !finish_const(declared, const_at, false)) { return make_error_code(parse_error_code::syntax_error); }
            variable = declared;
        } else if (match(token_type::left_paren)) {
            if (!match(token_type::var_keyword)) { (void)match(token_type::auto_keyword); }
            JAISCRIPT_TRY_ASSIGN(token var_name, consume(token_type::identifier, "expected variable name in catch"));
            JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after catch variable"));
            variable = name_of_caught(var_name);
        }
        JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' after 'catch'"));
        const source_location body_at = previous().location;
        JAISCRIPT_TRY_ASSIGN(statement_ptr handler, block_statement());
        if (variable) {
            std::vector<declaration_ptr> scoped{variable, std::make_shared<statement_decl>(body_at, handler)};
            parsed.body = std::make_shared<block_stmt>(body_at, std::move(scoped));
        } else {
            parsed.body = handler;
        }
        clauses.push_back(std::move(parsed));
    }

    statement_ptr chain;
    std::vector<std::string> clause_types;
    if (clauses.back().test) {
        for (const clause& typed : clauses) {
            const auto* test = static_cast<const call_expr*>(typed.test.get());
            clause_types.push_back(static_cast<const literal_expr*>(test->arguments[1].get())->value.to_string());
        }
        std::vector<declaration_ptr> rethrow{std::make_shared<statement_decl>(catch_token.location,
            std::make_shared<expression_stmt>(catch_token.location, std::make_shared<throw_expr>(catch_token.location, nullptr)))};
        chain = std::make_shared<block_stmt>(catch_token.location, std::move(rethrow));
    } else {
        chain = clauses.back().body;
        clauses.pop_back();
    }
    for (size_t i = clauses.size(); i-- > 0;) {
        chain = std::make_shared<if_stmt>(clauses[i].at, clauses[i].test, clauses[i].body, chain);
    }
    std::vector<declaration_ptr> handler_body{std::make_shared<statement_decl>(catch_token.location, chain)};
    auto result = std::make_shared<try_stmt>(tryToken.location, try_block, std::make_shared<block_stmt>(catch_token.location, std::move(handler_body)),
                                             std::string(caught_name));
    result->catch_var_id = caught_id;
    result->catch_slot_index = catch_slot;
    result->clause_types = std::move(clause_types);
    return result;
}

// declaration parsing implementations
checked_result<declaration_ptr> parser::class_declaration(bool nocopy, std::string_view space, std::string_view around) {
    stack_.guard(peek().location);
    if (check(token_type::identifier) && reject_using_name(peek(), "class")) { return make_error_code(parse_error_code::syntax_error); }
    JAISCRIPT_TRY_ASSIGN(token className, consume(token_type::identifier, "expected class name"));
    if (check(token_type::semicolon)) {   // C++'s forward declaration: a class is visible everywhere in its program
        report_error("Hey, silly, this is a scripting language, you don't need to forward declare '" + std::string(className.lexeme) +
                     "': a class is visible everywhere in its program", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    if (check(token_type::less) && !pushed_back_token_) {   // class Name<T, ...>: a generic class
        return generic_declaration({detail::generic_kind::class_type, current_ - 2 - (nocopy ? 1 : 0), current_ - 1, space, {}});
    }
    if (around.empty() && in_block()) { refuse_in_block("class", className); }
    if (check(token_type::identifier) && peek().lexeme == "extends") {
        report_foreign(detail::foreign_word::extends_base, peek());
        return make_error_code(parse_error_code::syntax_error);
    }

    std::vector<std::string_view> base_classes;
    if (match(token_type::colon)) {
        names_past_a_class_ = true;
        do {
            const auto access_word = [&] {
                return check(token_type::public_keyword) || check(token_type::private_keyword) || check(token_type::protected_keyword) ||
                       (check(token_type::identifier) && peek().lexeme == "virtual" && current_ + 1 < stream_->size() &&
                        ((*stream_)[current_ + 1].type == token_type::identifier || (*stream_)[current_ + 1].type == token_type::public_keyword));
            };
            if (access_word()) {   // the class reads on without it, so what follows reports only errors of its own
                report_foreign(detail::foreign_word::base_access, peek());
                while (access_word()) { advance(); }
            }
            if (check(token_type::identifier) && !pushed_back_token_) {   // Base<Args>: a template's or a generic's instance, by its one name
                size_t after = current_ + 1;
                while (after + 1 < stream_->size() && (*stream_)[after].type == token_type::colon_colon && (*stream_)[after + 1].type == token_type::identifier) { after += 2; }
                bool split = false;
                if (after < stream_->size() && (*stream_)[after].type == token_type::less && type_arguments_end(after, split, true) != SIZE_MAX) {
                    JAISCRIPT_TRY_ASSIGN(type_info_ptr base, named_type());
                    base_classes.emplace_back(symbolizer_->intern_with_view(base->type_name).second);
                    continue;
                }
            }
            JAISCRIPT_TRY_ASSIGN(token base_class_tok, consume(token_type::identifier, "expected base class name"));
            if (!check(token_type::colon_colon) && !unit_classes_) {
                // Token lexeme already points to symbolizer storage (identifiers are interned during lexing)
                base_classes.emplace_back(base_class_tok.lexeme);
                continue;
            }
            // a qualified base (ns::Base, binary::writer): the class registered under that spelling
            std::string qualified = class_named(base_class_tok);
            while (check(token_type::colon_colon) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::identifier) {
                advance();
                qualified = class_named(advance(), qualified);
            }
            base_classes.emplace_back(symbolizer_->intern_with_view(qualified).second);
        } while (match(token_type::comma));
    }

    JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' before class body"));
    const size_t class_open_index = current_ - 1;

    // a class a namespace or a class declares is named ns::Name (C++); its constructors and destructor carry that name
    const std::string_view qualifier = around.empty() ? space : around;
    auto [class_name_id, class_name_view] = qualifier.empty() ? symbolizer_->intern_with_view(className.lexeme)
                                                              : symbolizer_->intern_with_view(std::string(qualifier) + "::" + std::string(className.lexeme));
    auto classDecl = std::make_shared<class_decl>(className.location, class_name_view, class_name_id);
    struct enclosing_class_restore { std::string_view& slot; std::string_view saved; ~enclosing_class_restore() { slot = saved; } } enclosing_scope{enclosing_class_, enclosing_class_};
    enclosing_class_ = class_name_view;
    classDecl->base_classes = std::move(base_classes);
    classDecl->nocopy = nocopy;
    classDecl->nested = !around.empty();

    // Parse class members
    class_decl::member_visibility visibility = class_decl::Public;
    const bool class_entry_in_coroutine = in_coroutine_;
    nesting_guard nesting(nesting_depth_);

    while (!check(token_type::right_brace) && !is_at_end()) {
        if (check(token_type::import_keyword)) {   // an import is a statement that takes no scope: never a member
            report_error("import is a statement, not a member: it is not allowed directly in a class or a namespace body", peek());
            return make_error_code(parse_error_code::syntax_error);
        }
        // Error-recovery `continue`s below can leave in_coroutine_ armed; every member
        // starts from the class-entry state
        in_coroutine_ = class_entry_in_coroutine;
        coroutine_body_pending_ = false;

        // Check for visibility specifiers
        if (match(token_type::public_keyword)) {
            auto colon_result = consume(token_type::colon, "expected ':' after 'public'");
            if (!colon_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            visibility = class_decl::Public;
            continue;
        }
        if (match(token_type::private_keyword)) {
            auto colon_result = consume(token_type::colon, "expected ':' after 'private'");
            if (!colon_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            visibility = class_decl::Private;
            continue;
        }
        if (match(token_type::protected_keyword)) {
            auto colon_result = consume(token_type::colon, "expected ':' after 'protected'");
            if (!colon_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            visibility = class_decl::Protected;
            continue;
        }

        if (check(token_type::class_keyword) || check(token_type::nocopy_keyword) || check(token_type::enum_keyword)) {   // Q::Z, declared ahead of Q
            const bool nested_nocopy = match(token_type::nocopy_keyword);
            const bool is_enum = !nested_nocopy && match(token_type::enum_keyword);
            if (!is_enum && !consume(token_type::class_keyword, "expected 'class' after 'nocopy'")) {
                synchronize_class_member(class_open_index);
                continue;
            }
            const token nested_name = peek();
            const bool generic = !is_enum && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::less;
            if (generic || !generic_type_parameters_.empty()) {
                report_error(std::string(is_enum ? "enum '" : generic ? "generic class '" : "class '") + std::string(nested_name.lexeme) + "' cannot be declared in " +
                             (generic ? "class '" : "generic class '") + std::string(className.lexeme) + "': declare it beside '" + std::string(className.lexeme) + "'", nested_name);
                synchronize_class_member(class_open_index);
                continue;
            }
            auto nested = is_enum ? enum_declaration(class_name_view) : class_declaration(nested_nocopy, space, class_name_view);
            if (!nested) {
                synchronize_class_member(class_open_index);
                continue;
            }
            classDecl->nested_types.push_back({nested_name.lexeme, nested_name.location, visibility});
            nested_names_.insert(std::string(nested_name.lexeme));
            (is_enum ? nested_enums_ : nested_classes_).push_back(std::move(nested.value()));
            match(token_type::semicolon);
            continue;
        }

        if (foreign_word_at_statement()) {
            synchronize_class_member(class_open_index);
            continue;
        }
        if (refuse_generic_member_head(className.lexeme)) {
            synchronize_class_member(class_open_index);
            continue;
        }
        if (const size_t name_at = generic_function_head(current_, true); name_at != SIZE_MAX) {   // T name<T>(...): a generic method
            auto generic = generic_declaration({detail::generic_kind::method, current_, name_at, space, class_name_view, static_cast<uint8_t>(visibility)});
            if (!generic) {
                synchronize_class_member(class_open_index);
                continue;
            }
            classDecl->members.push_back({visibility, std::move(generic.value())});
            continue;
        }

        source_location nodiscard_at{};
        const bool member_nodiscard = nodiscard_attribute_ahead();
        if (member_nodiscard) {
            nodiscard_at = peek().location;
            current_ += 5;
        }

        // const T NAME = e; (also static const / const static): a class-level constant
        bool member_const = false;
        bool const_static = false;
        const token const_at = peek();
        if (check(token_type::static_keyword) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::const_keyword) {
            advance();
            const_static = true;
        }
        if (match(token_type::const_keyword)) {
            member_const = true;
            if (match(token_type::static_keyword)) { const_static = true; }
            if (untyped_member_declaration_ahead()) {   // const NAME = e;: const auto
                token name = advance();
                expression_ptr init;
                if (match(token_type::equal)) {
                    auto init_result = expression();
                    if (!init_result) {
                        synchronize_class_member(class_open_index);
                        continue;
                    }
                    init = std::move(init_result.value());
                }
                if (!match(token_type::semicolon)) [[unlikely]] {
                    declaration_end_missing("expected ';' after field declaration");
                    synchronize_class_member(class_open_index);
                    continue;
                }
                auto var_decl = std::make_shared<variable_decl>(name.location, type_info_ptr{}, name.lexeme, get_symbol_id(name), init);
                var_decl->default_initialized = !init;
                var_decl->is_static = true;
                if (!finish_const(var_decl, const_at, true) || (member_nodiscard && !mark_nodiscard(var_decl, nodiscard_at, class_name_view))) {
                    synchronize_class_member(class_open_index);
                    continue;
                }
                classDecl->members.push_back({visibility, var_decl});
                continue;
            }
        } else if (const_static) {
            current_--;
            const_static = false;
        }

        // Coroutine methods: `coroutine` prefixes every method spelling, in any order with
        // static/override (`static coroutine` reads as `coroutine static`); the whole run
        // is consumed here so each branch below sees the plain head. Ctors/dtors/fields
        // reject at the tail.
        bool member_is_coroutine = false;
        bool leading_static = const_static;
        bool leading_override = false;
        if (coroutine_modifier_run()) {
            in_coroutine_ = true;
            coroutine_body_pending_ = true;
            for (;;) {
                if (!callable_type_ahead() && match(token_type::coroutine_keyword)) { member_is_coroutine = true; }
                else if (match(token_type::static_keyword)) { leading_static = true; }
                else if (match(token_type::override_keyword)) { leading_override = true; }
                else { break; }
            }
        }

        // explicit (C++): a constructor or a conversion operator that never converts implicitly
        bool member_explicit = false;
        if (check(token_type::identifier) && peek().lexeme == "explicit") {
            const bool ctor_head = current_ + 2 < stream_->size() && (*stream_)[current_ + 1].type == token_type::identifier &&
                                   (*stream_)[current_ + 1].lexeme == className.lexeme && (*stream_)[current_ + 2].type == token_type::left_paren;
            if (!ctor_head && !conversion_operator_head(current_ + 1)) {
                report_error(explicit_misplaced_text(current_ + 1), peek());
                synchronize_class_member(class_open_index);
                continue;
            }
            advance();
            member_explicit = true;
        }

        // Parse member declaration
        declaration_ptr member;

        // ClassName( is a constructor; ClassName name is a member of the class's type (the general member path)
        if (check(token_type::identifier) && peek().lexeme == className.lexeme &&
            current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::left_paren) {
            advance(); // consume class name
            auto body_result = parse_function_body(class_name_view, class_name_id, nullptr, /*allow_ctor_initializers=*/true);
            if (!body_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            static_cast<function_decl&>(*body_result.value()).is_explicit = member_explicit;
            member = std::move(body_result.value());
        } else if (conversion_operator_head(current_) || (check(token_type::static_keyword) && conversion_operator_head(current_ + 1))) {
            // operator int() is int to_int(), stored under the method's name and shown as declared
            if (match(token_type::static_keyword)) { leading_static = true; }
            const token head = advance();
            const uint8_t kind = conversion_operator_kind(advance().type);
            if (leading_static) {
                report_error(std::string(detail::conversion_operator_text(kind)) + "() converts the object it is called on: it cannot be static", head);
                synchronize_class_member(class_open_index);
                continue;
            }
            auto [method_name_id, method_name_view] = symbolizer_->intern_with_view(std::string(detail::conversion_method_name(kind)));
            auto body_result = parse_function_body(method_name_view, method_name_id, conversion_operator_type(kind));
            if (!body_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            auto& func = static_cast<function_decl&>(*body_result.value());
            func.location = head.location;
            func.conversion_spelling = kind;
            func.is_explicit = member_explicit;
            func.is_override = leading_override;
            if (!func.parameters.empty()) {
                report_error(std::string(detail::conversion_operator_text(kind)) + "() takes no parameters: it converts the object it is called on", head);
                synchronize_class_member(class_open_index);
                continue;
            }
            member = std::move(body_result.value());
        } else if (match(token_type::tilde)) {
            auto destructor_name_result = consume(token_type::identifier, "expected class name after '~'");
            if (!destructor_name_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            std::string dtor_name_str = "~" + std::string(class_name_view);
            auto [dtor_name_id, dtor_name_view] = symbolizer_->intern_with_view(dtor_name_str);
            auto body_result = parse_function_body(dtor_name_view, dtor_name_id, nullptr);
            if (!body_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            member = std::move(body_result.value());
        } else if (check(token_type::function_keyword) &&
                   current_ + 2 < stream_->size() &&
                   ((*stream_)[current_ + 1].type == token_type::identifier || is_declarable_keyword_name((*stream_)[current_ + 1].type)) &&
                   (*stream_)[current_ + 1].lexeme != "operator" &&
                   ((*stream_)[current_ + 2].type == token_type::equal ||
                    (*stream_)[current_ + 2].type == token_type::semicolon)) {
            // `function name = expr;` / `function name;` is a callable-or-null FIELD (the top level's type);
            // `function operator=` stays an operator method.
            advance(); // consume 'function'
            token name = advance();
            expression_ptr init = nullptr;
            if (match(token_type::equal)) {
                auto init_result = expression();
                if (!init_result) {
                    synchronize_class_member(class_open_index);
                    continue;
                }
                init = std::move(init_result.value());
            }
            if (!match(token_type::semicolon)) [[unlikely]] {
                declaration_end_missing("expected ';' after field declaration");
                synchronize_class_member(class_open_index);
                continue;
            }
            auto var_decl = std::make_shared<variable_decl>(name.location, store_type_info(type_info::make_callable(*symbolizer_)), name.lexeme, get_symbol_id(name), init);
            var_decl->function_spelling = true;
            member = var_decl;
        } else if ((!callable_type_ahead() && match(token_type::function_keyword)) || (member_is_coroutine && bare_coroutine_head())) {
            // Method declaration with 'function' keyword: function name(...) or function operator=(...);
            // the bare coroutine head (coroutine name(...) / coroutine operator+(...)) lands here too
            bool is_static = leading_static;
            bool is_override = leading_override;

            // Check for static/override modifiers after function keyword
            while (check(token_type::static_keyword) || check(token_type::override_keyword)) {
                if (match(token_type::static_keyword)) is_static = true;
                if (match(token_type::override_keyword)) is_override = true;
            }

            std::string method_name;
            source_location method_location = peek().location;

            // Check for operator overload: function operator= or function operator+
            if (check(token_type::identifier) && peek().lexeme == "operator") {
                advance(); // consume 'operator'
                auto op_name = parse_operator_method_symbol();
                if (!op_name) {
                    synchronize_class_member(class_open_index);
                    continue;
                }
                method_name = std::move(*op_name);
            } else if (check(token_type::identifier) || keyword_member_name_at(*stream_, current_)) {
                // Regular method name
                token name_tok = advance();
                method_name = std::string(name_tok.lexeme);
            } else {
                report_error("expected method name or 'operator' after 'function'", peek());
                synchronize_class_member(class_open_index);
                continue;
            }

            // Intern method name and parse function body
            auto [method_name_id, method_name_view] = symbolizer_->intern_with_view(method_name);
            auto body_result = parse_function_body(method_name_view, method_name_id, nullptr);
            if (!body_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            auto func = std::dynamic_pointer_cast<function_decl>(body_result.value());
            if (func) {
                func->is_static = is_static;
                func->is_override = is_override;
            }
            member = std::move(body_result.value());
        } else {
            // Regular member (variable or function)
            bool is_static = leading_static || match(token_type::static_keyword);
            bool is_override = leading_override || match(token_type::override_keyword);
            const bool function_spelling = check(token_type::function_keyword) && !callable_type_ahead();

            auto type_result = parse_type();
            if (!type_result) {
                synchronize_class_member(class_open_index);
                continue;
            }
            type_info_ptr type = std::move(type_result.value());
            if (reference_method_head()) {
                type = wrap_reference_return_type(std::move(type));   // float& px() { ... }
            } else if (!function_spelling && check(token_type::ampersand)) {   // H& r; names storage it does not hold
                report_error(reference_storage_text(type, "a field"), peek());
                synchronize_class_member(class_open_index);
                continue;
            }
            const type_info_ptr method_return_type = function_spelling ? nullptr : type;

            if (check(token_type::identifier) && reject_using_name(peek(), "member")) {
                synchronize_class_member(class_open_index);
                continue;
            }
            if (check(token_type::identifier) || keyword_member_name_at(*stream_, current_)) {
                token name = advance();
                std::string method_name(name.lexeme);

                // Check for operator overload: function operator=(Type arg) or function operator+(...)
                bool takes_operands = false;
                if (method_name == "operator") {
                    auto op_name = parse_operator_method_symbol();
                    if (!op_name) {
                        synchronize_class_member(class_open_index);
                        continue;
                    }
                    method_name = std::move(*op_name);
                    takes_operands = method_name != "()";
                }

                if (match(token_type::left_paren)) {
                    // Function - we need to parse parameters and check for override before body
                    current_--; // Back up to before '('

                    // Intern method name FIRST to get permanent storage for string_view
                    auto [method_name_id, method_name_view] = symbolizer_->intern_with_view(method_name);

                    // Create function declaration with interned name
                    auto func = std::make_shared<function_decl>(name.location, method_name_view);
                    func->name_id = method_name_id;
                    func->is_static = is_static;
                    func->is_override = is_override; // Set from earlier check

                    // Parse parameters
                    auto open_paren_result = consume(token_type::left_paren, "expected '(' after function name");
                    if (!open_paren_result) {
                        synchronize_class_member(class_open_index);
                        continue;
                    }

                    auto params_result = parse_parameter_list();
                    if (!params_result) {
                        synchronize_class_member(class_open_index);
                        continue;
                    }
                    func->parameters = std::move(params_result.value());
                    if (takes_operands) { take_operands_by_value(func->parameters); }

                    auto close_paren_result = consume(token_type::right_paren, "expected ')' after parameters");
                    if (!close_paren_result) {
                        synchronize_class_member(class_open_index);
                        continue;
                    }
                    if (const_method_suffix()) {
                        synchronize_class_member(class_open_index);
                        continue;
                    }

                    // Handle trailing return type
                    if (match(token_type::arrow)) {
                        if (check(token_type::left_brace)) {
                            // -> { adds no information: keep the leading type
                            func->return_type = method_return_type;
                        } else {
                            auto return_type_result = parse_type();
                            if (!return_type_result) {
                                synchronize_class_member(class_open_index);
                                continue;
                            }
                            func->return_type = wrap_reference_return_type(std::move(return_type_result.value()));
                            if (method_return_type && func->return_type && func->return_type->id != method_return_type->id) {
                                report_error("conflicting return types '" + method_return_type->type_name + "' and '" +
                                             func->return_type->type_name + "' (leading and trailing '->' types must match)", previous());
                                synchronize_class_member(class_open_index);
                                continue;
                            }
                        }
                    } else {
                        func->return_type = method_return_type;
                    }

                    // Check for override keyword after parameters (alternative position)
                    if (match(token_type::override_keyword)) {
                        func->is_override = true;
                    }

                    // Validate: static methods cannot use override keyword
                    if (func->is_static && func->is_override) {
                        report_error("static methods cannot use 'override' keyword - they are not virtual", name);
                        synchronize_class_member(class_open_index);
                        continue;
                    }

                    // Parse constructor initialization list if present
                    if (check(token_type::colon)) {
                        // Initializer lists are constructor-only; on methods
                        // silently parsing and ignoring them would be a trap
                        report_error("constructor initializer lists (': super(...)' / ': this(...)') are only allowed on constructors", peek());
                        synchronize_class_member(class_open_index);
                        continue;
                    }

                    // R name(params) = 0;: a pure method; super::name() yields its R x; value, any other call that reaches it raises
                    if (match(token_type::equal)) {
                        if (!match(token_type::integer_literal) || previous().int_value != 0) {
                            report_error("expected '0' after '=': a pure method is declared R name(params) = 0;", previous());
                            synchronize_class_member(class_open_index);
                            continue;
                        }
                        const token zero = previous();
                        if (func->is_static) {
                            report_error("a static method cannot be pure (= 0): it is not virtual", name);
                            synchronize_class_member(class_open_index);
                            continue;
                        }
                        if (!consume(token_type::semicolon, "expected ';' after '= 0'")) {
                            synchronize_class_member(class_open_index);
                            continue;
                        }
                        func->is_pure = true;
                        enter_function_scope(nullptr, func->name);
                        for (auto& param : func->parameters) {
                            if (param.symbol_id == UINT64_MAX) { param.symbol_id = symbolizer_->intern(param.name); }
                            param.slot_index = allocate_slot(param.symbol_id);
                        }
                        script_value text(script_value::ast_literal_tag{}, detail::pure_method_call_text(class_name_view, func->name));
                        auto raise = std::make_shared<throw_expr>(zero.location, std::make_shared<literal_expr>(zero.location, text));
                        std::vector<declaration_ptr> body;
                        body.push_back(std::make_shared<statement_decl>(zero.location, std::make_shared<expression_stmt>(zero.location, raise)));
                        func->body = std::make_shared<block_stmt>(zero.location, std::move(body));
                        func->local_count = exit_function_scope();
                        func->pure_default = default_initializer(func->return_type, zero.location);
                        member = func;
                    } else {
                        // Now parse the body
                        if (!match(token_type::left_brace)) {
                            report_error("expected '{' before function body", peek());
                            synchronize_class_member(class_open_index);
                            continue;
                        }

                        returns_scope returned(*this, func->return_type.get());

                        // Enter function scope for slot-based local variable tracking
                        enter_function_scope(nullptr, func->name);

                        // Assign slots to parameters
                        for (auto& param : func->parameters) {
                            if (param.symbol_id == UINT64_MAX) {
                                param.symbol_id = symbolizer_->intern(param.name);
                            }
                            param.slot_index = allocate_slot(param.symbol_id);
                        }

                        auto body_result = block_statement();
                        if (!body_result) {
                            exit_function_scope();  // Clean up on error
                            synchronize_class_member(class_open_index);
                            continue;
                        }
                        func->body = std::dynamic_pointer_cast<block_stmt>(body_result.value());
                        func->local_count = exit_function_scope();

                        member = func;
                    }
                } else {
                    // Variable
                    expression_ptr init = nullptr;
                    if (match(token_type::equal)) {
                        auto init_result = expression();
                        if (!init_result) {
                            synchronize_class_member(class_open_index);
                            continue;
                        }
                        init = std::move(init_result.value());
                    }

                    if (!match(token_type::semicolon)) [[unlikely]] {
                        declaration_end_missing("expected ';' after field declaration");
                        synchronize_class_member(class_open_index);
                        continue;
                    }

                    const bool spelled_init = init != nullptr;
                    if (!init) { init = default_initializer(type, name.location); }
                    auto var_decl = std::make_shared<variable_decl>(name.location, type, name.lexeme, get_symbol_id(name), init);
                    var_decl->is_static = is_static;
                    var_decl->default_initialized = !spelled_init;   // a class constant needs its initializer (finish_const)
                    var_decl->function_spelling = function_spelling;
                    member = var_decl;
                }
            } else {
                report_expected_name("expected member name", "member");
                synchronize_class_member(class_open_index);
                continue;
            }
        }

        in_coroutine_ = class_entry_in_coroutine;
        if (member_is_coroutine) {
            auto* func_member = member && member->get_type() == node_type::function_decl
                ? static_cast<function_decl*>(member.get()) : nullptr;
            if (!func_member) {
                report_error("'coroutine' in a class body must be followed by a method", peek());
                synchronize_class_member(class_open_index);
                continue;
            }
            if (func_member->name == class_name_view ||
                (func_member->name.size() > 1 && func_member->name[0] == '~')) {
                report_error("constructors and destructors cannot be coroutines", peek());
                synchronize_class_member(class_open_index);
                continue;
            }
            if (func_member->return_type && func_member->return_type->base_type == script_value_type::jai_reference_type) {
                report_error("coroutines cannot return references", peek());
                synchronize_class_member(class_open_index);
                continue;
            }
            if (reject_coroutine_reference_parameter(*func_member)) {
                synchronize_class_member(class_open_index);
                continue;
            }
            func_member->is_coroutine = true;
        }
        if (member_const) {
            if (!finish_const(member, const_at, true)) {
                synchronize_class_member(class_open_index);
                continue;
            }
            static_cast<variable_decl*>(member.get())->is_static = true;
        }
        if (member_nodiscard && !mark_nodiscard(member, nodiscard_at, class_name_view)) {
            synchronize_class_member(class_open_index);
            continue;
        }
        classDecl->members.push_back({visibility, member});
    }

    in_coroutine_ = class_entry_in_coroutine;
    JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after class body"));
    resolve_constructor_initializers(*classDecl);
    refuse_both_conversion_spellings(*classDecl);

    return classDecl;
}

// A class converts to a type through one method: int to_int() or operator int(), never both (C++ would call them ambiguous)
void parser::refuse_both_conversion_spellings(const class_decl& cls) {
    const function_decl* seen[2][5] = {};   // [operator spelled][kind]
    for (const auto& member : cls.members) {
        if (!member.declaration || member.declaration->get_type() != node_type::function_decl) { continue; }
        const auto& fn = static_cast<const function_decl&>(*member.declaration);
        const uint8_t kind = fn.conversion_spelling ? fn.conversion_spelling : detail::conversion_of_method(fn.name);
        if (!kind || fn.is_static || !fn.parameters.empty()) { continue; }
        const bool spelled = fn.conversion_spelling != detail::conversion_none;
        if (!seen[spelled][kind]) { seen[spelled][kind] = &fn; }
        if (seen[!spelled][kind] && seen[spelled][kind] == &fn) {
            report_error_at(conversion_both_spellings_text(cls.name, kind), fn.location);
        }
    }
}

std::string parser::conversion_both_spellings_text(std::string_view class_name, uint8_t kind) {
    return "class '" + std::string(class_name) + "' declares both " + std::string(detail::conversion_method_name(kind)) + "() and " +
           std::string(detail::conversion_operator_text(kind)) + "(): keep one";
}

// `operator int (`: a conversion operator's head, int, float, bool or string
bool parser::conversion_operator_head(size_t at) const {
    return at + 2 < stream_->size() && (*stream_)[at].type == token_type::identifier && (*stream_)[at].lexeme == "operator" &&
           conversion_operator_kind((*stream_)[at + 1].type) != detail::conversion_none && (*stream_)[at + 2].type == token_type::left_paren;
}

uint8_t parser::conversion_operator_kind(token_type type) {
    switch (type) {
        case token_type::int_keyword: return detail::conversion_int;
        case token_type::float_keyword: return detail::conversion_float;
        case token_type::bool_keyword: return detail::conversion_bool;
        case token_type::string_keyword: return detail::conversion_string;
        default: return detail::conversion_none;
    }
}

JAI_NOINLINE type_info_ptr parser::conversion_operator_type(uint8_t kind) {
    switch (kind) {
        case detail::conversion_int: return store_type_info(type_info::make_int(*symbolizer_));
        case detail::conversion_float: return store_type_info(type_info::make_float(*symbolizer_));
        case detail::conversion_bool: return store_type_info(type_info::make_bool(*symbolizer_));
        default: return store_type_info(type_info::make_string(*symbolizer_));
    }
}

// `explicit` before anything but a constructor or a conversion operator; before a to_*() method, the operator that is its explicit form
std::string parser::explicit_misplaced_text(size_t at) const {
    const std::string text = "explicit qualifies a constructor or a conversion operator";
    if (at + 2 < stream_->size() && (*stream_)[at + 2].type == token_type::left_paren && (*stream_)[at + 1].type == token_type::identifier) {
        if (const uint8_t kind = detail::conversion_of_method((*stream_)[at + 1].lexeme); kind != detail::conversion_none) {
            return text + "; " + std::string(detail::conversion_method_name(kind)) + "() converts implicitly: declare explicit " +
                   std::string(detail::conversion_operator_text(kind)) + "()";
        }
    }
    return text;
}

// C++ [class.base.init]: a name in a constructor's initializer list is the class itself (a delegation, as `this`), one of its bases,
// or an instance field the class declares; a name that is none of them stays unresolved for the load to report
void parser::resolve_constructor_initializers(class_decl& cls) {
    using kind_t = constructor_initializer::kind_t;
    for (auto& member : cls.members) {
        if (!member.declaration || member.declaration->get_type() != node_type::function_decl) { continue; }
        auto& ctor = static_cast<function_decl&>(*member.declaration);
        if (ctor.name != cls.name) { continue; }
        for (auto& init : ctor.initializers) {
            if (init.kind != kind_t::unresolved) { continue; }
            const bool brace = !init.arg_captures.empty() && init.arg_captures[0] != 0;
            init.arg_captures.clear();
            if (init.target == cls.name || detail::initializer_names(init.target, cls.name)) {   // a namespace's class is ns::Name: its bare name delegates too
                init.target = "this";
                init.kind = kind_t::delegation;
                continue;
            }
            if (std::any_of(cls.base_classes.begin(), cls.base_classes.end(), [&](std::string_view base) { return detail::initializer_names(init.target, base); })) {
                init.kind = kind_t::base;
                continue;
            }
            for (const auto& other : cls.members) {
                if (!other.declaration || other.declaration->get_type() != node_type::variable_decl) { continue; }
                const auto& field = static_cast<const variable_decl&>(*other.declaration);
                if (field.is_static || field.name != init.target) { continue; }
                init.kind = kind_t::field;
                init.value = field_initializer_value(field, std::move(init.arguments), brace, init.location);
                init.arguments.clear();
                break;
            }
        }
    }
}

// A field's member initializer, name(arguments) or name{arguments}: a class or math value is constructed from them, as the declaration
// `T name(arguments);` constructs it; any other field, a coroutine's handle too, takes its one value as `=` would store it (no
// argument: the type's default); an array also takes a braced list of two or more elements and a (size, value) pair
expression_ptr parser::field_initializer_value(const variable_decl& field, std::vector<expression_ptr> arguments, bool brace, const source_location& at) {
    const type_info_ptr& type = field.type;
    const script_value_type base = type ? type->base_type : script_value_type::jai_any_type;
    const auto null_value = [&] { return expression_ptr(std::make_shared<literal_expr>(at, script_value(script_value::ast_literal_tag{}, std::monostate{}))); };
    switch (base) {
    case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
    case script_value_type::jai_ivec2_type: case script_value_type::jai_ivec3_type:
        return math_constructor_call(base, std::move(arguments), at);
    case script_value_type::jai_object_type:
        if (!type->type_name.empty() && !type->is_coroutine) { return std::make_shared<new_expr>(at, type, std::move(arguments)); }
        break;
    case script_value_type::jai_array_type:
        if (brace && arguments.size() >= 2) { return std::make_shared<array_literal_expr>(at, std::move(arguments)); }
        if (!brace && arguments.size() == 2) {
            auto sized = construction(type, std::move(arguments), false, at);
            return sized ? sized.value() : null_value();
        }
        break;
    default:
        break;
    }
    if (arguments.size() == 1) { return std::move(arguments[0]); }
    if (arguments.empty()) {
        expression_ptr zero = default_initializer(type, at);
        return zero ? zero : null_value();
    }
    report_error_at("field '" + std::string(field.name) + "' declared '" + (type ? type->canonical_name() : std::string("auto")) +
                    "' is initialized by one value, not " + std::to_string(arguments.size()), at);
    return null_value();
}

// The type a function's or a block's own enum declares: its outermost function's name, then its own (f().Kind; C::m().Kind;
// outside every function its file's, {menu.jai}.Kind, or {}.Kind in unnamed text), and from the second enum of that name there its
// place in the source (f().Kind#2)
std::string parser::local_enum_type(const token& name) {
    const std::string& file = name.location.filename;
    std::string type = "{" + (file == "<script>" ? std::string() : file.substr(file.find_last_of("/\\") + 1)) + "}";
    if (!function_scope_stack_.empty() && !function_scope_stack_.front().name.empty()) {
        type.clear();
        if (!enclosing_class_.empty() && !around_) { type = std::string(enclosing_class_) + "::"; }   // a namespace's class is named with it
        else { for (const std::string& part : current_namespace_path_) { type += part + "::"; } }
        type += std::string(function_scope_stack_.front().name) + "()";
    }
    type += "." + std::string(name.lexeme);
    auto& sites = local_enum_sites_[type];
    const std::string at = name.location.to_string();
    const size_t nth = static_cast<size_t>(std::find(sites.begin(), sites.end(), at) - sites.begin());
    if (nth == sites.size()) { sites.push_back(at); }
    return nth == 0 ? type : type + "#" + std::to_string(nth + 1);
}

// enum Name { a, b = 2 } after the keyword, a comma after the last value or not; one a namespace declares is named ns::Name, as
// its classes are. enum_flags Name { a, b } takes no values: a flag's bit is its place in the list
checked_result<declaration_ptr> parser::enum_declaration(std::string_view space) {
    const bool flags = previous().lexeme == "enum_flags";
    const std::string kind = flags ? "enum_flags" : "enum";
    if (check(token_type::identifier) && reject_using_name(peek(), kind.c_str())) { return make_error_code(parse_error_code::syntax_error); }
    if (check(token_type::class_keyword)) {
        report_foreign(detail::foreign_word::enum_class, peek());
        advance();
    }
    JAISCRIPT_TRY_ASSIGN(token name_tok, consume(token_type::identifier, "expected enum name"));
    const bool local = space.empty() && in_block();
    auto [name_id, name_view] = symbolizer_->intern_with_view(local ? local_enum_type(name_tok) : space.empty() ? std::string(name_tok.lexeme) : std::string(space) + "::" + std::string(name_tok.lexeme));
    if (local) { declare_local_name(get_symbol_id(name_tok), name_id); }
    JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' after enum name"));

    auto decl = std::make_shared<enum_decl>(name_tok.location, name_view, name_id);
    decl->is_flags = flags;

    if (!check(token_type::right_brace)) {
        do {
            if (check(token_type::right_brace)) { break; }   // a comma ended the list
            const bool keyword_value = is_declarable_keyword_name(peek().type) && current_ + 1 < stream_->size() &&
                                       ((*stream_)[current_ + 1].type == token_type::comma || (*stream_)[current_ + 1].type == token_type::right_brace ||
                                        (*stream_)[current_ + 1].type == token_type::equal);
            JAISCRIPT_TRY_ASSIGN(token val_tok, keyword_value ? checked_result<token>(advance()) : consume(token_type::identifier, "expected enum value name"));
            auto [val_id, val_view] = symbolizer_->intern_with_view(val_tok.lexeme);
            for (const auto& declared : decl->values) {
                if (declared.second == val_id) {
                    report_error(kind + " '" + std::string(name_view) + "' declares '" + std::string(val_tok.lexeme) + "' twice", val_tok);
                    return make_error_code(parse_error_code::syntax_error);
                }
            }
            decl->values.push_back({val_view, val_id});
            if (flags) {
                if (check(token_type::equal)) {
                    report_error("an enum_flags member takes no value: its bit is its place in the list ('" + std::string(val_tok.lexeme) + "' is bit " +
                                 std::to_string(decl->numbers.size()) + ")", peek());
                    return make_error_code(parse_error_code::syntax_error);
                }
                if (decl->numbers.size() == 63) {
                    report_error("enum_flags '" + std::string(name_view) + "' declares a 64th flag ('" + std::string(val_tok.lexeme) + "'): an enum_flags holds at most 63 (bits 0 to 62)", val_tok);
                    return make_error_code(parse_error_code::syntax_error);
                }
                decl->numbers.push_back(int64_t{1} << decl->numbers.size());
                continue;
            }
            script_int number = 0;
            if (match(token_type::equal)) {
                const token& at = peek();
                JAISCRIPT_TRY_ASSIGN(expression_ptr init, expression());
                std::string why;
                if (!enum_initializer_value(init.get(), *decl, decl->numbers, number, why)) {
                    report_error("enum value '" + std::string(val_tok.lexeme) + "' " + why, at);
                    return make_error_code(parse_error_code::syntax_error);
                }
            } else if (!decl->numbers.empty() && !ints::try_add(decl->numbers.back(), 1, number)) {
                report_error("enum value '" + std::string(val_tok.lexeme) + "' overflows the int range: the value before it is the largest int", val_tok);
                return make_error_code(parse_error_code::syntax_error);
            }
            decl->numbers.push_back(number);
        } while (match(token_type::comma));
    }

    JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after enum values"));
    return decl;
}

checked_result<declaration_ptr> parser::namespace_declaration() {
    stack_.guard(peek().location);
    // Accept identifier or any keyword as namespace name
    // Supports: namespace string {}, namespace mylib {}, namespace my::nested::nspace {}
    std::vector<std::string> namespace_path;
    token written = peek();
    source_location start_loc = written.location;

    // Parse first namespace name
    if (!check(token_type::identifier) && !is_keyword_word(peek().type)) {
        report_error("expected namespace name", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    namespace_path.emplace_back(advance().lexeme);

    // Check for :: (nested namespace syntax like C++17)
    while (match(token_type::colon_colon)) {
        if (!check(token_type::identifier) && !is_keyword_word(peek().type)) {
            report_error("expected namespace name after '::'", peek());
            return make_error_code(parse_error_code::syntax_error);
        }
        namespace_path.emplace_back(advance().lexeme);
    }

    JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' before namespace body"));

    // Build the full namespace name by prepending the current namespace context
    // For nested namespaces: namespace outer { namespace inner {} }
    // When parsing "inner", current_namespace_path_ = ["outer"], so we create "outer::inner"
    std::string full_namespace_name;

    // Prepend current namespace context
    if (!current_namespace_path_.empty()) {
        full_namespace_name = current_namespace_path_[0];
        for (size_t i = 1; i < current_namespace_path_.size(); ++i) {
            full_namespace_name += "::" + current_namespace_path_[i];
        }
        full_namespace_name += "::";
    }

    // Append the new namespace path
    const size_t around = full_namespace_name.size();
    full_namespace_name += namespace_path[0];
    for (size_t i = 1; i < namespace_path.size(); ++i) {
        full_namespace_name += "::" + namespace_path[i];
    }

    // Intern the namespace name at parse time for fast comparisons later
    auto [ns_id, ns_view] = symbolizer_->intern_with_view(full_namespace_name);
    auto namespace_decl_node = std::make_shared<namespace_decl>(start_loc, ns_view, ns_id);
    if (in_block()) {
        written.lexeme = ns_view.substr(around);
        refuse_in_block("namespace", written);
    }

    // Push this namespace onto the context stack for nested namespaces
    for (const auto& part : namespace_path) {
        current_namespace_path_.push_back(part);
    }

    // Parse namespace members (functions, classes, variables)
    nesting_guard nesting(nesting_depth_);
    while (!check(token_type::right_brace) && !is_at_end()) {
        if (check(token_type::import_keyword)) {   // an import is a statement that takes no scope: never a member
            report_error("import is a statement, not a member: it is not allowed directly in a class or a namespace body", peek());
            return make_error_code(parse_error_code::syntax_error);
        }
        if (const size_t name_at = generic_function_head(current_); name_at != SIZE_MAX) {
            auto generic = generic_declaration({detail::generic_kind::function, current_, name_at, full_namespace_name, {}});
            if (!generic) {
                synchronize();
                continue;
            }
            match(token_type::semicolon);
            namespace_decl_node->declarations.push_back(std::move(generic.value()));
            continue;
        }
        source_location nodiscard_at{};
        const bool nodiscard_member = nodiscard_attribute_ahead();
        if (nodiscard_member) {
            nodiscard_at = peek().location;
            current_ += 5;
        }
        // Parse any declaration (class, function, variable)
        declaration_ptr member_decl = nullptr;

        const token member_start = peek();
        const bool inline_member = match(token_type::inline_keyword);
        const bool const_member = match(token_type::const_keyword);
        bool nested_nocopy = !const_member && match(token_type::nocopy_keyword);
        if (nested_nocopy || match(token_type::class_keyword)) {
            if (nested_nocopy) { JAISCRIPT_TRY(expect(token_type::class_keyword, "expected 'class' after 'nocopy'")); }
            auto class_result = class_declaration(nested_nocopy, full_namespace_name);
            if (!class_result) {
                synchronize();
                continue;
            }
            member_decl = std::move(class_result.value());
            place_nested(nested_classes_, namespace_decl_node->declarations);
            match(token_type::semicolon);  // Consume optional semicolon after class
        } else if (!inline_member && !const_member && !callable_type_ahead() && match(token_type::coroutine_keyword)) {
            // a coroutine member: the program-scope spellings (a namespace body is declaration*)
            const bool was_in_coroutine = in_coroutine_;
            in_coroutine_ = true;
            coroutine_body_pending_ = true;
            auto parsed = bare_coroutine_head() ? bare_coroutine_declaration() : function_declaration();
            in_coroutine_ = was_in_coroutine;
            coroutine_body_pending_ = false;
            if (!parsed) {
                synchronize();
                continue;
            }
            auto* func = static_cast<function_decl*>(parsed.value().get());
            func->is_coroutine = true;
            if (func->return_type && func->return_type->base_type == script_value_type::jai_reference_type) {
                report_error("coroutines cannot return references", previous());
                continue;
            }
            if (reject_coroutine_reference_parameter(*func)) { continue; }
            member_decl = std::move(parsed.value());
            match(token_type::semicolon);
        } else if (!inline_member && !const_member && match(token_type::enum_keyword)) {
            auto enum_result = enum_declaration(full_namespace_name);
            if (!enum_result) {
                synchronize();
                continue;
            }
            member_decl = std::move(enum_result.value());
            match(token_type::semicolon);
        } else if (match(token_type::namespace_keyword)) {
            // Nested namespaces
            auto namespace_result = namespace_declaration();
            if (!namespace_result) {
                synchronize();
                continue;
            }
            member_decl = std::move(namespace_result.value());
        } else if (!inline_member && !const_member && check(token_type::static_keyword)) {
            auto static_result = static_local_declaration();   // a namespace body is no function's: it reports where a static goes
            if (!static_result) {
                synchronize();
                continue;
            }
            member_decl = std::move(static_result.value());
        } else if (!inline_member && !const_member && match(token_type::extern_keyword)) {
            auto extern_result = extern_declaration();
            if (!extern_result) {
                synchronize();
                continue;
            }
            member_decl = std::move(extern_result.value());
        } else {
            // Function or variable declaration
            const bool function_spelling = check(token_type::function_keyword) && !callable_type_ahead();
            type_info_ptr type;
            if (!((inline_member || const_member) && untyped_member_declaration_ahead())) {
                auto type_result = parse_type();
                if (!type_result) {
                    synchronize();
                    continue;
                }
                // `var& r = G;` / `Box& get()`: a reference variable or a reference-returning function, as at program scope
                type = wrap_reference_return_type(std::move(type_result.value()));
            }
            const bool reference_member = type && type->base_type == script_value_type::jai_reference_type;

            if (!check(token_type::identifier) && !keyword_member_name_at(*stream_, current_)) {
                if (check(token_type::this_keyword) || check(token_type::super_keyword)) {
                    report_expected_name("expected member name in namespace", "member");
                } else {
                    report_error("expected member name in namespace", peek());
                }
                synchronize();
                continue;
            }

            if (reject_using_name(peek(), "member")) {
                synchronize();
                continue;
            }
            token member_name = advance();

            if (match(token_type::left_paren)) {
                // Function declaration
                auto func = std::make_shared<function_decl>(member_name.location, member_name.lexeme);
                func->name_id = get_symbol_id(member_name);
                func->return_type = function_spelling ? nullptr : type;

                // Parse parameters
                auto params_result = parse_parameter_list();
                if (!params_result) {
                    synchronize();
                    continue;
                }
                func->parameters = std::move(params_result.value());

                auto close_paren_result = consume(token_type::right_paren, "expected ')' after parameters");
                if (!close_paren_result) {
                    synchronize();
                    continue;
                }
                if (const_method_suffix()) {
                    synchronize();
                    continue;
                }

                // Check for override keyword after parameters
                bool is_override = match(token_type::override_keyword);
                func->is_override = is_override;

                // Handle trailing return type
                if (match(token_type::arrow)) {
                    if (!check(token_type::left_brace)) {
                        auto return_type_result = parse_type();
                        if (!return_type_result) {
                            synchronize();
                            continue;
                        }
                        func->return_type = wrap_reference_return_type(std::move(return_type_result.value()));
                        if (!function_spelling && type && func->return_type && func->return_type->id != type->id) {
                            report_error("conflicting return types '" + type->type_name + "' and '" +
                                         func->return_type->type_name + "' (leading and trailing '->' types must match)", previous());
                            synchronize();
                            continue;
                        }
                    }
                }

                // Parse function body
                auto open_brace_result = consume(token_type::left_brace, "expected '{' before function body");
                if (!open_brace_result) {
                    synchronize();
                    continue;
                }
                returns_scope returned(*this, func->return_type.get());

                // Enter function scope for slot-based local variable tracking
                enter_function_scope(nullptr, func->name);

                // Assign slots to parameters
                for (auto& param : func->parameters) {
                    if (param.symbol_id == UINT64_MAX) {
                        param.symbol_id = symbolizer_->intern(param.name);
                    }
                    param.slot_index = allocate_slot(param.symbol_id);
                }

                auto body_result = block_statement();
                if (!body_result) {
                    exit_function_scope();  // Clean up on error
                    synchronize();
                    continue;
                }
                func->body = std::dynamic_pointer_cast<block_stmt>(body_result.value());
                func->local_count = exit_function_scope();

                member_decl = func;
            } else {
                // Variable declaration
                expression_ptr init = nullptr;
                if (match(token_type::equal)) {
                    auto init_result = expression();
                    if (!init_result) {
                        synchronize();
                        continue;
                    }
                    init = std::move(init_result.value());
                }

                if (!match(token_type::semicolon)) [[unlikely]] {
                    declaration_end_missing("expected ';' after variable declaration");
                    synchronize();
                    continue;
                }

                const bool had_init = init != nullptr;
                if (!init && reference_member) { report_error("reference variable '" + std::string(member_name.lexeme) + "' must be initialized: a reference names a variable from its declaration on", member_name); }
                if (!init && !reference_member) { init = default_initializer(type, member_name.location); }
                auto var_decl = std::make_shared<variable_decl>(member_name.location, type, member_name.lexeme, get_symbol_id(member_name), init);
                var_decl->function_spelling = function_spelling;
                var_decl->default_initialized = const_member && !had_init;
                member_decl = var_decl;
            }
        }

        if (inline_member && member_decl) {
            auto* var_decl = member_decl->get_type() == node_type::variable_decl ? static_cast<variable_decl*>(member_decl.get()) : nullptr;
            if (!var_decl || (var_decl->type && var_decl->type->base_type == script_value_type::jai_reference_type)) {
                report_error(var_decl ? "an inline variable cannot be a reference" : "'inline' declares a variable", member_start);
                continue;
            }
            var_decl->is_inline = true;
        }
        if (const_member && member_decl && !finish_const(member_decl, member_start, false)) {
            continue;
        }
        if (nodiscard_member && member_decl && !mark_nodiscard(member_decl, nodiscard_at)) {
            continue;
        }

        if (member_decl) {
            namespace_decl_node->declarations.push_back(member_decl);
        }
    }

    JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after namespace body"));

    // Pop the namespace context (restore to parent namespace or global scope)
    for (size_t i = 0; i < namespace_path.size(); ++i) {
        current_namespace_path_.pop_back();
    }

    return namespace_decl_node;
}

// Consumes the symbol after an 'operator' method name (= + - * / [] < > <= >= == !=).
// Errors are reported here; nullopt tells the caller to synchronize. ONE consumption
// shared by every class-member operator site so their accepted sets can't drift.
std::optional<std::string> parser::parse_operator_method_symbol() {
    if (check(token_type::equal)) { advance(); return std::string("="); }
    if (check(token_type::plus)) { advance(); return std::string("+"); }
    if (check(token_type::minus)) { advance(); return std::string("-"); }
    if (check(token_type::star)) { advance(); return std::string("*"); }
    if (check(token_type::slash)) { advance(); return std::string("/"); }
    if (check(token_type::left_bracket)) {
        advance();
        if (!match(token_type::right_bracket)) {
            report_error("expected ']' after '[' in operator[]", peek());
            return std::nullopt;
        }
        return std::string("[]");
    }
    if (check(token_type::less)) { advance(); return std::string("<"); }
    if (check(token_type::greater)) { advance(); return std::string(">"); }
    if (check(token_type::less_equal)) { advance(); return std::string("<="); }
    if (check(token_type::greater_equal)) { advance(); return std::string(">="); }
    if (check(token_type::equal_equal)) { advance(); return std::string("=="); }
    if (check(token_type::bang_equal)) { advance(); return std::string("!="); }
    // The rest of C++'s overloadable set (&&, ||, the comma, ->, new and delete stay out); unary or
    // binary by the parameter count, like a C++ member operator. ! goes through the one contextual conversion, to_bool()
    if (check(token_type::bang)) {
        report_error("operator! cannot be declared: !v is !to_bool(v); declare bool to_bool()", peek());
        return std::nullopt;
    }
    if (check(token_type::percent)) { advance(); return std::string("%"); }
    if (check(token_type::ampersand)) { advance(); return std::string("&"); }
    if (check(token_type::pipe)) { advance(); return std::string("|"); }
    if (check(token_type::caret)) { advance(); return std::string("^"); }
    if (check(token_type::left_shift)) { advance(); return std::string("<<"); }
    if (check(token_type::right_shift)) { advance(); return std::string(">>"); }
    if (check(token_type::spaceship)) { advance(); return std::string("<=>"); }
    if (check(token_type::tilde)) { advance(); return std::string("~"); }
    // the in-place forms, as C++ declares them: a op= b calls operator op=, ++a operator++() and a++ operator++(int)
    switch (peek().type) {
        case token_type::plus_equal: case token_type::minus_equal: case token_type::star_equal: case token_type::slash_equal:
        case token_type::percent_equal: case token_type::ampersand_equal: case token_type::pipe_equal: case token_type::caret_equal:
        case token_type::left_shift_equal: case token_type::right_shift_equal:
            return std::string(advance().lexeme);
        case token_type::plus_plus: case token_type::minus_minus:
            postfix_marker_ahead_ = true;
            return std::string(advance().lexeme);
        default: break;
    }
    if (check(token_type::left_paren) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::right_paren) {
        advance(); advance();
        return std::string("()");
    }
    report_error("expected operator symbol after 'operator' keyword", peek());
    return std::nullopt;
}

checked_result<declaration_ptr> parser::include_declaration() {
    // include "path" or include <path> or include(expr)

    // Check for function-style syntax: include(expr)
    if (match(token_type::left_paren)) {
        // Parse the expression inside parentheses
        JAISCRIPT_TRY_ASSIGN(expression_ptr path_expr, expression());
        JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after include expression"));
        return std::make_shared<include_decl>(previous().location, path_expr);
    }

    JAISCRIPT_TRY_ASSIGN(std::string path, include_literal_path());
    return std::make_shared<include_decl>(previous().location, path);
}

// include's literal path: "path" or <path>
checked_result<std::string> parser::include_literal_path() {
    if (match(token_type::string_literal)) {
        return previous().string_value;
    }
    if (match(token_type::less)) {
        std::string result;
        while (!check(token_type::greater) && !is_at_end()) {
            result += peek().lexeme;
            advance();
        }
        JAISCRIPT_TRY(expect(token_type::greater, "expected '>' after include path"));
        return result;
    }
    report_error("expected string literal, '<', or '(' after include", peek());
    return make_error_code(parse_error_code::syntax_error);
}

// A construction's arguments after its '(' or '{', through the closer
checked_result<std::vector<expression_ptr>> parser::construction_arguments(bool a_brace, const char* a_closeError) {
    const token_type close = a_brace ? token_type::right_brace : token_type::right_paren;
    std::vector<expression_ptr> result;
    if (!check(close)) {
        result.reserve(4);
        do {
            JAISCRIPT_TRY_ASSIGN(auto arg, expression());
            result.push_back(bound_conditional(std::move(arg)));
        } while (match(token_type::comma));
    }
    JAISCRIPT_TRY(expect(close, a_closeError ? a_closeError : a_brace ? "expected '}' after constructor arguments" : "expected ')' after constructor arguments"));
    return result;
}

// The call form's arguments after `import(`: paths or arrays of paths, then an optional jai::force (a `jai::` name
// in the last position is a directive, so a misspelled one fails the load naming it)
checked_result<expression_ptr> parser::import_call(const source_location& at) {
    auto call = std::make_shared<import_expr>(at);
    std::vector<expression_ptr> args;
    if (!check(token_type::right_paren)) {
        do {
            if (check(token_type::identifier) && peek().lexeme == "jai" && current_ + 2 < stream_->size() &&
                (*stream_)[current_ + 1].type == token_type::colon_colon && (*stream_)[current_ + 2].type == token_type::identifier &&
                current_ + 3 < stream_->size() && (*stream_)[current_ + 3].type == token_type::right_paren) {
                const token first = peek();
                const std::string directive = "jai::" + std::string((*stream_)[current_ + 2].lexeme);
                if (directive != "jai::force") {
                    report_error("unknown import directive '" + directive + "' (the directive is jai::force)", first);
                    return make_error_code(parse_error_code::syntax_error);
                }
                advance();
                advance();
                advance();
                call->force = true;
                break;
            }
            JAISCRIPT_TRY_ASSIGN(expression_ptr arg, expression());
            args.push_back(std::move(arg));
        } while (match(token_type::comma));
    }
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after import paths"));
    if (args.empty()) {
        report_error("import(...) needs at least one path", previous());
        return make_error_code(parse_error_code::syntax_error);
    }
    bool literal = true;
    for (const auto& a : args) {
        literal = literal && a->get_type() == node_type::literal_expr &&
                  static_cast<literal_expr*>(a.get())->value.raw_storage_index() == script_value::TYPEID_STRING;
    }
    if (literal) {
        for (const auto& a : args) { call->paths.push_back(static_cast<literal_expr*>(a.get())->value.unchecked_as_string()); }
    } else {
        call->path_exprs = std::move(args);
    }
    return expression_ptr(call);
}

checked_result<declaration_ptr> parser::import_declaration() {
    // import "path" or import <path> or import(paths...)

    // The call form is an expression whose value a statement discards
    if (match(token_type::left_paren)) {
        const source_location at = previous().location;
        JAISCRIPT_TRY_ASSIGN(expression_ptr call, import_call(at));
        return declaration_ptr(std::make_shared<expression_decl>(at, std::move(call)));
    }

    // Original literal syntax
    std::string path;

    if (match(token_type::string_literal)) {
        // import "path"
        path = previous().string_value;
    } else if (match(token_type::less)) {
        // import <path>
        // Read until we find >
        std::string path_buffer;
        while (!check(token_type::greater) && !is_at_end()) {
            path_buffer += peek().lexeme;
            advance();
        }
        JAISCRIPT_TRY(expect(token_type::greater, "expected '>' after import path"));
        path = path_buffer;
    } else {
        report_error("expected string literal, '<', or '(' after import", peek());
    return make_error_code(parse_error_code::syntax_error);
    }

    return std::make_shared<import_decl>(previous().location, path);
}

checked_result<declaration_ptr> parser::extern_declaration() {
    // extern function name; | extern name; | extern <type> name; where name may be qualified (ns::name, a::b::c)
    source_location loc = previous().location;
    type_info_ptr type;
    bool is_function = false;
    const bool is_const = match(token_type::const_keyword);
    const auto untyped_name_ahead = [this]() {
        size_t at = current_;
        while (at + 1 < stream_->size() && (*stream_)[at].type == token_type::identifier) {
            if ((*stream_)[at + 1].type == token_type::semicolon) { return true; }
            if ((*stream_)[at + 1].type != token_type::colon_colon) { return false; }
            at += 2;
        }
        return false;
    };
    if (!is_const && !callable_type_ahead() && match(token_type::function_keyword)) {
        is_function = true;
    } else if (!untyped_name_ahead()) {
        JAISCRIPT_TRY_ASSIGN(type, parse_type());
    }
    std::string qualified;
    for (const auto& part : current_namespace_path_) { qualified += part + "::"; }
    const auto written_at = static_cast<uint32_t>(qualified.size());
    JAISCRIPT_TRY_ASSIGN(token name, consume(token_type::identifier, "expected name after 'extern'"));
    qualified += name.lexeme;
    while (match(token_type::colon_colon)) {
        JAISCRIPT_TRY_ASSIGN(token part, consume(token_type::identifier, "expected name after '::' in extern declaration"));
        qualified += "::";
        qualified += part.lexeme;
    }
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after extern declaration"));
    auto [name_id, name_view] = symbolizer_->intern_with_view(qualified);
    auto decl = std::make_shared<extern_decl>(loc, type, is_function, name_view, name_id);
    decl->is_const = is_const;
    decl->written_at = written_at;
    return decl;
}

bool parser::untyped_declaration_ahead() const {
    if (!check(token_type::identifier) || current_ + 1 >= stream_->size()) { return false; }
    const token_type next = (*stream_)[current_ + 1].type;
    return next == token_type::semicolon || next == token_type::equal;
}

// a type keyword there reads as the declaration's type (const int = 1; stays an error)
bool parser::untyped_member_declaration_ahead() const {
    return untyped_declaration_ahead() ||
           (!is_type_keyword_token(peek().type) && keyword_member_name_at(*stream_, current_) && (*stream_)[current_ + 1].type != token_type::left_paren);
}

// inline [type] name [= init];: the C++17 inline variable - one variable shared by every unit that declares it
checked_result<declaration_ptr> parser::inline_variable_declaration() {
    const token at = previous();
    if (in_block()) {
        report_error("an inline variable is declared at program scope or in a namespace", at);
        return make_error_code(parse_error_code::syntax_error);
    }
    std::shared_ptr<variable_decl> decl;
    const bool is_const = match(token_type::const_keyword);
    if (untyped_declaration_ahead()) {
        token name = advance();
        expression_ptr init;
        if (match(token_type::equal)) { JAISCRIPT_TRY_ASSIGN(init, expression()); }
        if (!match(token_type::semicolon)) [[unlikely]] { return declaration_end_missing("expected ';' after variable declaration"); }
        decl = std::make_shared<variable_decl>(name.location, type_info_ptr{}, name.lexeme, get_symbol_id(name), init);
        decl->default_initialized = !init;
    } else {
        JAISCRIPT_TRY_ASSIGN(declaration_ptr parsed, variable_declaration());
        decl = std::static_pointer_cast<variable_decl>(parsed);
    }
    if (decl->type && decl->type->base_type == script_value_type::jai_reference_type) {
        report_error("an inline variable cannot be a reference", at);
        return make_error_code(parse_error_code::syntax_error);
    }
    decl->is_inline = true;
    if (is_const && !finish_const(decl, at, false)) { return make_error_code(parse_error_code::syntax_error); }
    return declaration_ptr(decl);
}

// [x, y, z] = expr; after auto, var or a bare const: the '[' is next
checked_result<declaration_ptr> parser::destructuring_declaration() {
    const bool is_var = previous().type == token_type::var_keyword;
    advance();
    auto loc = previous().location;
    auto decl = std::make_shared<destructuring_decl>(loc, nullptr);
    decl->is_var = is_var;
    do {
        JAISCRIPT_TRY_ASSIGN(token name_tok, consume_name("expected variable name in destructuring", "variable"));
        auto [sym_id, sym_view] = symbolizer_->intern_with_view(name_tok.lexeme);
        decl->names.push_back({sym_view, sym_id});
        decl->slot_indices.push_back(allocate_slot(sym_id));
    } while (match(token_type::comma));
    JAISCRIPT_TRY(expect(token_type::right_bracket, "expected ']' after destructuring names"));
    JAISCRIPT_TRY(expect(token_type::equal, "expected '=' after destructuring pattern"));
    JAISCRIPT_TRY_ASSIGN(decl->initializer, expression());
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after destructuring declaration"));
    return declaration_ptr(decl);
}

checked_result<declaration_ptr> parser::const_declaration() {
    const token at = advance();
    if (check(token_type::const_keyword)) {
        report_error("'const' appears once in a declaration", peek());
        return make_error_code(parse_error_code::syntax_error);
    }
    declaration_ptr decl;
    if (check(token_type::left_bracket)) {
        // const [a, b] = e;: const auto [a, b] = e
        JAISCRIPT_TRY_ASSIGN(decl, destructuring_declaration());
    } else if (untyped_declaration_ahead()) {
        // const x = e;: the JavaScript spelling of const auto x = e
        token name = advance();
        expression_ptr init;
        if (match(token_type::equal)) { JAISCRIPT_TRY_ASSIGN(init, expression()); }
        if (!match(token_type::semicolon)) [[unlikely]] { return declaration_end_missing("expected ';' after variable declaration"); }
        auto var = std::make_shared<variable_decl>(name.location, type_info_ptr{}, name.lexeme, get_symbol_id(name), init);
        var->default_initialized = !init;
        if (var->name_id != UINT64_MAX) { var->slot_index = allocate_slot(var->name_id); }
        decl = var;
    } else if (check(token_type::inline_keyword) || check(token_type::extern_keyword) || check(token_type::static_keyword)) {
        report_error("write '" + std::string(peek().lexeme) + " const', not 'const " + std::string(peek().lexeme) + "'", peek());
        return make_error_code(parse_error_code::syntax_error);
    } else {
        JAISCRIPT_TRY_ASSIGN(decl, declaration_body());
    }
    if (!finish_const(decl, at, false)) { return make_error_code(parse_error_code::syntax_error); }
    return decl;
}

// static T name = value; in a function body: one variable every call of the function shares, initialized the first time a call
// reaches it (C++ [stmt.dcl])
JAI_NOINLINE checked_result<declaration_ptr> parser::static_local_declaration() {
    const token at = advance();
    declaration_ptr decl;
    if (!check(token_type::inline_keyword) && !check(token_type::extern_keyword) && !check(token_type::static_keyword)) {
        JAISCRIPT_TRY_ASSIGN(decl, check(token_type::const_keyword) ? const_declaration() : declaration_body());
    }
    auto* variable = decl && decl->get_type() == node_type::variable_decl ? static_cast<variable_decl*>(decl.get()) : nullptr;
    if (!variable || variable->is_inline) {
        report_error("'static' declares a variable: static T name = value;", at);
        return make_error_code(parse_error_code::syntax_error);
    }
    if (function_scope_stack_.empty() || variable->slot_index == SIZE_MAX) {
        report_error("static '" + std::string(variable->name) + "' is declared at program scope: 'static' declares a variable of a function body; a program-scope variable already lives until the engine ends", at);
        return make_error_code(parse_error_code::syntax_error);
    }
    variable->is_static = true;
    function_scope_stack_.back().static_slots.push_back(variable->slot_index);
    return decl;
}

// The name, looked up where a capture list stands, is a static local of a function being parsed
bool parser::names_static_local(uint64_t symbol_id) const {
    for (size_t i = function_scope_stack_.size(); i-- > slot_lookup_boundary_;) {
        const auto found = function_scope_stack_[i].symbol_to_slot.find(symbol_id);
        if (found != function_scope_stack_[i].symbol_to_slot.end()) {
            const auto& statics = function_scope_stack_[i].static_slots;
            return std::find(statics.begin(), statics.end(), found->second) != statics.end();
        }
    }
    return false;
}

// Marks a const declaration and holds it to its initializer; false (an error reported) for anything that is not a variable
bool parser::finish_const(const declaration_ptr& decl, const token& at, bool class_constant) {
    if (!decl) { return false; }
    if (decl->get_type() == node_type::function_decl) {
        report_foreign(detail::foreign_word::const_return, at);
        return false;
    }
    if (decl->get_type() == node_type::destructuring_decl) {
        static_cast<destructuring_decl*>(decl.get())->is_const = true;
        return true;
    }
    if (decl->get_type() != node_type::variable_decl) {
        report_foreign(detail::foreign_word::const_misplaced, at);
        return false;
    }
    auto* var = static_cast<variable_decl*>(decl.get());
    const bool reference = var->type && var->type->base_type == script_value_type::jai_reference_type;
    const bool class_default = var->type && var->type->base_type == script_value_type::jai_object_type && !var->type->type_name.empty();
    const bool missing = reference ? !var->initializer : (var->default_initialized || !var->initializer);
    if (missing && (class_constant || reference || !class_default)) {
        const std::string spelled = var->type ? var->type->canonical_name() : std::string("auto");
        report_error("const '" + std::string(var->name) + "' needs an initializer: const " + spelled + " " + std::string(var->name) + " = value;", at);
        return false;
    }
    var->is_const = true;
    return true;
}

bool parser::const_method_suffix() {
    if (!check(token_type::const_keyword)) { return false; }
    report_foreign(detail::foreign_word::const_method, peek());
    return true;
}

// [[warn_mode]] / [[strict_mode]] at a statement position, optional trailing ';'. none when
// the position holds no attribute (a '[[' there opens a nested array literal as before).
bool parser::check_mode_attribute_ahead() const {
    return current_ + 4 < stream_->size() && check(token_type::left_bracket) &&
           (*stream_)[current_ + 1].type == token_type::left_bracket &&
           (*stream_)[current_ + 2].type == token_type::identifier &&
           (*stream_)[current_ + 3].type == token_type::right_bracket &&
           (*stream_)[current_ + 4].type == token_type::right_bracket;
}

checked_result<uint8_t> parser::check_mode_attribute() {
    if (!check_mode_attribute_ahead()) {
        return check_mode_attr_none;
    }
    const token name = (*stream_)[current_ + 2];
    const uint8_t mode = name.lexeme == "warn_mode" ? check_mode_attr_warn
                       : name.lexeme == "strict_mode" ? check_mode_attr_strict : check_mode_attr_none;
    if (mode == check_mode_attr_none) {
        report_error("unknown attribute '" + std::string(name.lexeme) + "'", name);
        return make_error_code(parse_error_code::syntax_error);
    }
    current_ += 5;
    match(token_type::semicolon);
    return mode;
}

bool parser::nodiscard_attribute_ahead() const {
    return check_mode_attribute_ahead() && (*stream_)[current_ + 2].lexeme == "nodiscard";
}

// [[nodiscard]] marks a function or a method that returns a value; false (an error reported) for anything else
bool parser::mark_nodiscard(const declaration_ptr& decl, const source_location& at, std::string_view class_name) {
    if (decl && decl->get_type() == node_type::generic_decl &&
        static_cast<const generic_decl*>(decl.get())->definition->kind != detail::generic_kind::class_type) {
        return true;   // the attribute is among the generic's tokens: each instance is marked as it parses
    }
    auto* fn = decl && decl->get_type() == node_type::function_decl ? static_cast<function_decl*>(decl.get()) : nullptr;
    if (!fn || (!class_name.empty() && (fn->name == class_name || (fn->name.size() > 1 && fn->name[0] == '~')))) {
        report_error_at("[[nodiscard]] applies to a function or a method", at);
        return false;
    }
    if (fn->return_type && fn->return_type->base_type == script_value_type::jai_null_type && fn->return_type->type_name == "void") {
        report_error_at("[[nodiscard]] function '" + std::string(fn->name) + "' returns void: there is no result to keep", at);
        return false;
    }
    fn->is_nodiscard = true;
    return true;
}

// A coroutine runs on after its call returns, so a reference parameter would outlive the storage it names
bool parser::reject_coroutine_reference_parameter(const function_decl& coroutine) {
    for (const auto& p : coroutine.parameters) {
        if (!p.is_reference) { continue; }
        const std::string spelled = p.type ? p.type->canonical_name() : std::string("auto");
        report_error_at("coroutine '" + std::string(coroutine.name) + "' cannot take '" + p.name + "' by reference: it runs on after the call "
                        "returns, past the argument's lifetime; take it by value (" + spelled + " " + p.name +
                        "), or pass a shared_ptr to share an object", coroutine.location);
        return true;
    }
    return false;
}

// `& name(` / `& operator..` after a member's type: a reference-returning method (a class has no reference fields)
// A reference names storage it does not hold, so no slot is one: a class referent steers to the handles, any other to the value
std::string parser::reference_storage_text(const type_info_ptr& referent, std::string_view slot) {
    const bool object = referent && referent->base_type == script_value_type::jai_object_type && !referent->type_name.empty();
    const std::string name = !referent || referent->base_type == script_value_type::jai_any_type ? std::string("value") : referent->canonical_name();
    if (object) {
        return "A reference cannot be " + std::string(slot) + ": hold a shared_ptr<" + name + "> (owning) or a weak_ptr<" + name + "> (observing)";
    }
    return "A reference cannot be " + std::string(slot) + ": hold the " + name + " itself, or a shared_ptr<T> to the object that owns it";
}

bool parser::reference_method_head() const {
    if (!check(token_type::ampersand) || current_ + 2 >= stream_->size() || (*stream_)[current_ + 1].type != token_type::identifier) {
        return false;
    }
    return (*stream_)[current_ + 1].lexeme == "operator" || (*stream_)[current_ + 2].type == token_type::left_paren;
}

type_info_ptr parser::reference_to(type_info_ptr referent) {
    return store_type_info(type_info::make_reference(*symbolizer_, std::move(referent)));
}

type_info_ptr parser::wrap_reference_return_type(type_info_ptr return_type) {
    return match(token_type::ampersand) ? reference_to(std::move(return_type)) : return_type;
}

// `coroutine name(` / `coroutine operator+(`: no leading type and no `function` keyword.
// `coroutine IDENT (` never parsed (parse_type ate the name), so claiming it changes no
// valid program; `coroutine T name(` and `coroutine function name(` keep their paths.
bool parser::bare_coroutine_head() const {
    if (!check(token_type::identifier)) return false;
    return peek().lexeme == "operator" ||
           (current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::left_paren);
}

bool parser::coroutine_modifier_run() const {
    for (size_t i = current_; i < stream_->size(); ++i) {
        if ((*stream_)[i].type == token_type::coroutine_keyword) return i + 1 >= stream_->size() || (*stream_)[i + 1].type != token_type::less;
        if ((*stream_)[i].type != token_type::static_keyword && (*stream_)[i].type != token_type::override_keyword) return false;
    }
    return false;
}

checked_result<declaration_ptr> parser::bare_coroutine_declaration() {
    const token& name = advance();
    auto [name_id, name_view] = symbolizer_->intern_with_view(name.lexeme);
    return parse_function_body(name_view, name_id, nullptr);
}

// function<R(A...)> name ... / coroutine<Y> name ...: a function when '(' follows the name, else a variable
checked_result<declaration_ptr> parser::callable_typed_declaration() {
    const size_t start = current_;
    JAISCRIPT_TRY(parse_type());
    match(token_type::ampersand);
    const bool is_function = check(token_type::identifier) && current_ + 1 < stream_->size() &&
                             (*stream_)[current_ + 1].type == token_type::left_paren && !paren_group_ends_statement(current_ + 1);
    current_ = start;
    pushed_back_token_.reset();
    if (!is_function) { return variable_declaration(); }
    JAISCRIPT_TRY_ASSIGN(auto result, function_declaration());
    match(token_type::semicolon);
    return result;
}

checked_result<declaration_ptr> parser::function_declaration() {
    type_info_ptr return_type;
    if (callable_type_ahead() || !match(token_type::function_keyword)) { JAISCRIPT_TRY_ASSIGN(return_type, parse_type()); }   // `function f(...)` declares no return type
    return_type = wrap_reference_return_type(return_type);

    if (check(token_type::identifier) && reject_using_name(peek(), "function")) { return make_error_code(parse_error_code::syntax_error); }
    JAISCRIPT_TRY_ASSIGN(token name, consume(token_type::identifier, "expected function name"));
    auto [name_id, name_view] = symbolizer_->intern_with_view(name.lexeme);
    return parse_function_body(name_view, name_id, return_type);
}

checked_result<declaration_ptr> parser::parse_function_body(std::string_view name, uint64_t name_id, type_info_ptr return_type, bool allow_ctor_initializers) {
    jump_scope jumps_of_body(jumps_, {});
    auto func = std::make_shared<function_decl>(previous().location, name, name_id);
    // Only the body a coroutine head armed may yield: a nested function inherits nothing
    struct coroutine_scope { bool& flag; bool saved; ~coroutine_scope() { flag = saved; } } body_scope{in_coroutine_, in_coroutine_};
    in_coroutine_ = coroutine_body_pending_;
    coroutine_body_pending_ = false;
    coroutine_scope ctor_scope{in_constructor_, in_constructor_};
    in_constructor_ = allow_ctor_initializers;

    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after function name"));
    JAISCRIPT_TRY_ASSIGN(func->parameters, parse_parameter_list());
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after parameters"));
    if (const_method_suffix()) { return make_error_code(parse_error_code::syntax_error); }

    // Handle trailing return type
    if (match(token_type::arrow)) {
        // Check if return type is specified or if we go directly to {
        if (check(token_type::left_brace)) {
            // -> { adds no information: keep the leading type when one was given
            func->return_type = return_type;
        } else {
            JAISCRIPT_TRY_ASSIGN(func->return_type, parse_type());
            func->return_type = wrap_reference_return_type(func->return_type);
            // A leading return type and a contradictory trailing one is an error;
            // a matching pair is redundant-legal.
            if (return_type && func->return_type && func->return_type->id != return_type->id) {
                report_error("conflicting return types '" + return_type->type_name + "' and '" +
                             func->return_type->type_name + "' (leading and trailing '->' types must match)", previous());   // the body still parses
            }
        }
    } else {
        // No arrow - if we have a return type from before 'function', use it
        // Otherwise default to auto (nullptr) for inference
        func->return_type = return_type;  // nullptr means auto inference
    }

    // Parse constructor initialization list (: super(args), : this(args))
    if (check(token_type::colon) && !allow_ctor_initializers) {
        // Initializer lists are constructor-only; on free functions, destructors, and
        // function-keyword methods silently ignoring them would be a trap
        report_error("constructor initializer lists (': super(...)' / ': this(...)') are only allowed on constructors", peek());   // the list and the body still parse
    }
    if (match(token_type::colon)) {
        do {
            // Parse initializer target (super or this)
            if (match(token_type::super_keyword)) {
                // Parse super(args)
                JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'super'"));
                std::vector<expression_ptr> args;
                if (!check(token_type::right_paren)) {
                    do {
                        JAISCRIPT_TRY_ASSIGN(auto arg, expression());
                        args.push_back(bound_conditional(std::move(arg)));
                    } while (match(token_type::comma));
                }
                JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after super arguments"));
                func->initializers.emplace_back("super", std::move(args), constructor_initializer::kind_t::base, previous().location);
            } else if (match(token_type::this_keyword)) {
                // Parse this(args)
                JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'this'"));
                std::vector<expression_ptr> args;
                if (!check(token_type::right_paren)) {
                    do {
                        JAISCRIPT_TRY_ASSIGN(auto arg, expression());
                        args.push_back(bound_conditional(std::move(arg)));
                    } while (match(token_type::comma));
                }
                JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after this arguments"));
                func->initializers.emplace_back("this", std::move(args), constructor_initializer::kind_t::delegation, previous().location);
            } else if (check(token_type::identifier)) {
                // name(args) or name{args}: a base, the class itself (a delegation) or a field (C++ [class.base.init]); which one is
                // settled when the class body closes (resolve_constructor_initializers). Base<Args> names an instance
                const token name = peek();
                std::string written;
                bool split = false;
                if (current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::less && !pushed_back_token_ &&
                    type_arguments_end(current_ + 1, split, true) != SIZE_MAX) {
                    JAISCRIPT_TRY_ASSIGN(type_info_ptr base, named_type());
                    written = base->type_name;
                } else {
                    written = class_named(advance());
                    while (check(token_type::colon_colon) && current_ + 1 < stream_->size() && (*stream_)[current_ + 1].type == token_type::identifier) {
                        advance();
                        written = class_named(advance(), written);   // a qualified base, or a namespace's class by its full name
                    }
                }
                const bool brace = check(token_type::left_brace);
                if (!brace) { JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' or '{' after a name in a constructor initializer list")); }
                else { advance(); }
                JAISCRIPT_TRY_ASSIGN(auto args, construction_arguments(brace, brace ? "expected '}' after initializer arguments" : "expected ')' after initializer arguments"));
                func->initializers.emplace_back(std::move(written), std::move(args), constructor_initializer::kind_t::unresolved, name.location);
                func->initializers.back().arg_captures.assign(1, brace ? 1 : 0);   // the bracket, until the name is resolved
            } else {
                report_error("expected 'super', 'this', a base class or a field in constructor initializer list", peek());
    return make_error_code(parse_error_code::syntax_error);
            }
        } while (match(token_type::comma));
    }

    returns_scope returned(*this, func->return_type.get());

    // Enter function scope for slot-based local variable tracking
    const bool nested_function = declare_local_name(name_id);
    enter_function_scope(nullptr, func->name);
    if (nested_function) {
        function_scope_stack_.back().nested_function = name_id;
    }

    // Assign slots to parameters (they get slots 0, 1, 2, ...)
    for (auto& param : func->parameters) {
        if (param.symbol_id != UINT64_MAX) {
            param.slot_index = allocate_slot(param.symbol_id);
        }
    }

    if (!match(token_type::left_brace)) {
        exit_function_scope();  // Clean up on error
        report_error("expected '{' before function body", peek());
    return make_error_code(parse_error_code::syntax_error);
    }
    auto body = block_statement();
    if (!body) {
        exit_function_scope();
        return body.error_value();
    }
    func->body = std::dynamic_pointer_cast<block_stmt>(body.value());

    // Exit function scope and record total slot count
    func->local_count = exit_function_scope();

    return func;
}

expression_ptr parser::default_initializer(const type_info_ptr& type, const source_location& loc) {
    if (!type) return nullptr;
    switch (type->base_type) {
    case script_value_type::jai_int_type: return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_int(0)));
    case script_value_type::jai_float_type: return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_float(0.0)));
    case script_value_type::jai_bool_type: return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_bool(false)));
    case script_value_type::jai_char_type: return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_char(0)));
    case script_value_type::jai_string_type:
    case script_value_type::jai_utf8_string_type: return std::make_shared<literal_expr>(loc, script_value(script_value::ast_literal_tag{}, script_string()));
    case script_value_type::jai_array_type: return std::make_shared<array_literal_expr>(loc, std::vector<expression_ptr>());
    case script_value_type::jai_map_type: return std::make_shared<map_literal_expr>(loc, std::vector<std::pair<expression_ptr, expression_ptr>>());
    case script_value_type::jai_object_type:
        if (type->is_coroutine) return nullptr;   // a handle starts null
        if (!type->type_name.empty()) return std::make_shared<new_expr>(loc, type, std::vector<expression_ptr>());
        return nullptr;
    case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
    case script_value_type::jai_ivec2_type: case script_value_type::jai_ivec3_type:
        return math_constructor_call(type->base_type, {}, loc);
    case script_value_type::jai_profile_section_type: {   // profile::section(): the inert section
        auto [profile_id, profile_view] = symbolizer_->intern_with_view("profile");
        auto profile_ident = std::make_shared<identifier_expr>(loc, profile_view, profile_id);
        bind_name(*profile_ident);
        auto [section_id, section_view] = symbolizer_->intern_with_view("section");
        auto callee = std::make_shared<member_expr>(loc, profile_ident, section_view, section_id, false, true);
        return std::make_shared<call_expr>(loc, callee, std::vector<expression_ptr>());
    }
    default: return nullptr;
    }
}

// math::K(args): the constructor intrinsic a math type's declaration initializes through
expression_ptr parser::math_constructor_call(script_value_type kind, std::vector<expression_ptr> arguments, const source_location& loc) {
    auto [math_id, math_view] = symbolizer_->intern_with_view("math");
    auto math_ident = std::make_shared<identifier_expr>(loc, math_view, math_id);
    bind_name(*math_ident);
    auto [kind_id, kind_view] = symbolizer_->intern_with_view(std::string_view(math_type_name(kind)).substr(6));
    auto callee = std::make_shared<member_expr>(loc, math_ident, kind_view, kind_id, false, true);
    return std::make_shared<call_expr>(loc, callee, std::move(arguments));
}

// array<T>(size) and array<T>(size, value) are std::vector's sized constructors, array::resize over an empty array<T>; array<T>{a, b}
// is its list, array::concat over an empty array<T>. Every other typed construction is a new_expr
checked_result<expression_ptr> parser::construction(const type_info_ptr& type, std::vector<expression_ptr> arguments, bool brace, const source_location& loc) {
    if (!type || type->base_type != script_value_type::jai_array_type || arguments.empty()) {
        return expression_ptr(std::make_shared<new_expr>(loc, type, std::move(arguments)));
    }
    if (!brace && arguments.size() > 2) {
        report_error("array<T>(...) takes a size and an optional value, not " + std::to_string(arguments.size()) + " arguments", previous());
        return make_error_code(parse_error_code::syntax_error);
    }
    auto [array_id, array_view] = symbolizer_->intern_with_view("array");
    auto array_ident = std::make_shared<identifier_expr>(loc, array_view, array_id);
    bind_name(*array_ident);
    auto [function_id, function_view] = symbolizer_->intern_with_view(brace ? "concat" : "resize");
    auto callee = std::make_shared<member_expr>(loc, array_ident, function_view, function_id, false, true);
    std::vector<expression_ptr> call_arguments;
    call_arguments.push_back(std::make_shared<new_expr>(loc, type, std::vector<expression_ptr>()));
    if (brace) {
        call_arguments.push_back(std::make_shared<array_literal_expr>(loc, std::move(arguments)));
    } else {
        for (auto& argument : arguments) { call_arguments.push_back(std::move(argument)); }
    }
    return expression_ptr(std::make_shared<call_expr>(loc, callee, std::move(call_arguments)));
}

checked_result<expression_ptr> parser::initializer_from_arguments(const type_info_ptr& type, std::vector<expression_ptr> arguments, bool brace, const source_location& loc) {
    switch (type ? type->base_type : script_value_type::jai_any_type) {
    case script_value_type::jai_vec2_type: case script_value_type::jai_vec3_type: case script_value_type::jai_vec4_type: case script_value_type::jai_color_type:
    case script_value_type::jai_ivec2_type: case script_value_type::jai_ivec3_type:
        return math_constructor_call(type->base_type, std::move(arguments), loc);
    case script_value_type::jai_object_type:
        if (!type->is_coroutine) { return construction(type, std::move(arguments), brace, loc); }
        [[fallthrough]];   // a coroutine's handle: null, or the one it is given
    case script_value_type::jai_int_type: case script_value_type::jai_float_type: case script_value_type::jai_bool_type:
    case script_value_type::jai_char_type: case script_value_type::jai_string_type: case script_value_type::jai_utf8_string_type:
        // a primitive: () and {} are its zero, one argument is its value
        if (arguments.empty()) return default_initializer(type, loc);
        if (arguments.size() == 1) return std::move(arguments[0]);
        report_error("a '" + type->canonical_name() + "' is initialized by one value, not " + std::to_string(arguments.size()), previous());
        return make_error_code(parse_error_code::syntax_error);
    default:
        return construction(type, std::move(arguments), brace, loc);
    }
}

bool parser::paren_group_ends_statement(size_t lparen) const {
    size_t depth = 0;
    for (size_t i = lparen; i < stream_->size(); ++i) {
        const token_type k = (*stream_)[i].type;
        if (k == token_type::left_paren) { ++depth; }
        else if (k == token_type::right_paren) {
            if (--depth == 0) { return i + 1 < stream_->size() && (*stream_)[i + 1].type == token_type::semicolon; }
        }
        else if (k == token_type::eof) { return false; }
    }
    return false;
}

checked_result<declaration_ptr> parser::variable_declaration() {
    const bool function_spelling = check(token_type::function_keyword) && !callable_type_ahead();
    JAISCRIPT_TRY_ASSIGN(type_info_ptr type, parse_type());

    // Check for reference after type (e.g., int& x or auto& x)
    bool is_reference = false;
    if (match(token_type::ampersand)) {
        is_reference = true;
        type = reference_to(type);
    }

    JAISCRIPT_TRY_ASSIGN(token name, consume_name("expected variable name", "variable"));

    expression_ptr initializer = nullptr;
    if (match(token_type::equal)) {
        JAISCRIPT_TRY_ASSIGN(initializer, expression());
        if (is_reference) { initializer = reference_binding(std::move(initializer)); }
    } else if ((check(token_type::left_brace) || check(token_type::left_paren)) && type && !is_reference) {
        // Type name{args...} / Type name(args...): construction with the declared type (a primitive takes its one value)
        const bool brace = check(token_type::left_brace);
        advance();
        JAISCRIPT_TRY_ASSIGN(auto arguments, construction_arguments(brace, "expected closing bracket after constructor arguments"));
        JAISCRIPT_TRY_ASSIGN(initializer, initializer_from_arguments(type, std::move(arguments), brace, name.location));
    } else if (check(token_type::left_brace)) {
        // Auto type with brace initializer - parse as expression
        JAISCRIPT_TRY_ASSIGN(initializer, expression());
    }
    if (!initializer && is_reference) {
        report_error("reference variable '" + std::string(name.lexeme) + "' must be initialized: a reference names a variable from its declaration on", name);
    }
    const bool default_initialized = !initializer && !is_reference;
    if (default_initialized) {
        initializer = default_initializer(type, name.location);   // T x;: the type's default (a class default-constructs)
    }

    if (!match(token_type::semicolon)) [[unlikely]] { return declaration_end_missing("expected ';' after variable declaration"); }

    auto decl = std::make_shared<variable_decl>(name.location, type, name.lexeme, get_symbol_id(name), initializer);
    decl->function_spelling = function_spelling;
    decl->default_initialized = default_initialized;

    if (decl->name_id != UINT64_MAX) {
        decl->slot_index = allocate_slot(decl->name_id);
    }

    return decl;
}

void parser::consume_greater_in_generic(std::string_view message) {
    // Handle the case where >> is tokenized as RightShift when we need >
    if (check(token_type::right_shift)) {
        // We have >>, but we only want to consume one >
        token rightShift = advance();
        
        // Push back a synthetic > token for the second >
        // This allows the parser to continue as if there were two separate > tokens
        token syntheticGreater(token_type::greater, ">", rightShift.location);
        pushed_back_token_ = syntheticGreater;
        
        // We've consumed one > (implicitly), the other is pushed back
        return;
    }

    // Normal case: just consume a > token (intentionally ignoring result for error recovery)
    (void)consume(token_type::greater, message);
}

bool parser::is_registered_template_type(const std::string& type_name) const {
    return registered_template_types_.find(type_name) != registered_template_types_.end();
}

checked_result<statement_ptr> parser::switch_statement() {
    jump_scope cases(jumps_, {jumps_.breakable + 1, jumps_.continuable, jumps_.parallel_body});
    token switchToken = previous();

    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'switch'"));
    JAISCRIPT_TRY_ASSIGN(expression_ptr condition, expression());
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after switch condition"));

    JAISCRIPT_TRY(expect(token_type::left_brace, "expected '{' after switch condition"));

    auto switchStmt = std::make_shared<switch_stmt>(switchToken.location, condition);
    if (!function_scope_stack_.empty() && detail::switch_subject_temporary(*condition)) { switchStmt->subject_slot = function_scope_stack_.back().next_slot++; }
    bool empty_case_above = false;

    // Parse cases and default
    while (!check(token_type::right_brace) && !is_at_end()) {
        if (match(token_type::case_keyword)) {
            // Parse case
            JAISCRIPT_TRY_ASSIGN(expression_ptr caseValue, expression());
            JAISCRIPT_TRY(expect(token_type::colon, "expected ':' after case value"));

            auto caseStmt = std::make_shared<case_stmt>(previous().location, caseValue);

            // Set context for parsing case body
            bool oldInSwitchCase = in_switch_case_;
            in_switch_case_ = true;
            bool ended_by_break = false;

            // Parse case body until we hit another case, default, or end of switch
            while (!check(token_type::case_keyword) && !check(token_type::default_keyword) &&
                   !check(token_type::right_brace) && !is_at_end()) {

                // Check for fallthrough as the last statement
                if (check(token_type::fallthrough_keyword)) {
                    auto fallthroughStmt = std::make_shared<fallthrough_stmt>(peek().location);
                    advance(); // consume 'fallthrough'
                    auto consume_result = consume(token_type::semicolon, "expected ';' after 'fallthrough'");
                    if (!consume_result) {
                        in_switch_case_ = oldInSwitchCase;
                        return consume_result.error();
                    }
                    caseStmt->body.push_back(fallthroughStmt);
                    caseStmt->has_fallthrough = true;
                    break; // fallthrough must be the last statement in a case
                }

                // Check for break statement (it's allowed but redundant)
                if (check(token_type::break_keyword)) {
                    advance(); // consume 'break'
                    auto consume_result = consume(token_type::semicolon, "expected ';' after 'break'");
                    if (!consume_result) {
                        in_switch_case_ = oldInSwitchCase;
                        return consume_result.error();
                    }
                    // Don't add break to the body since it's implicit
                    ended_by_break = true;
                    break;
                }

                auto stmt_result = case_body_statement();
                if (!stmt_result) {
                    in_switch_case_ = oldInSwitchCase;
                    return stmt_result.error();
                }
                caseStmt->body.push_back(stmt_result.value());
            }

            // Restore context
            in_switch_case_ = oldInSwitchCase;

            // a case with no statements shares the body of the label below it
            empty_case_above = caseStmt->body.empty() && !ended_by_break && (check(token_type::case_keyword) || check(token_type::default_keyword));
            if (empty_case_above) {
                caseStmt->body.push_back(std::make_shared<fallthrough_stmt>(caseStmt->location));
                caseStmt->has_fallthrough = true;
            }

            switchStmt->cases.push_back(caseStmt);

        } else if (match(token_type::default_keyword)) {
            // Parse default
            if (switchStmt->default_case) {
                report_error("multiple default labels in switch statement", previous());
    return make_error_code(parse_error_code::syntax_error);
            }

            JAISCRIPT_TRY(expect(token_type::colon, "expected ':' after 'default'"));

            auto defaultStmt = std::make_shared<default_stmt>(previous().location);

            // Set context for parsing default body
            bool oldInSwitchCase = in_switch_case_;
            in_switch_case_ = true;

            bool default_ended_by_break = false;
            while (!check(token_type::case_keyword) && !check(token_type::default_keyword) &&
                   !check(token_type::right_brace) && !is_at_end()) {

                // Check for break statement (allowed but redundant)
                if (check(token_type::break_keyword)) {
                    advance(); // consume 'break'
                    auto consume_result = consume(token_type::semicolon, "expected ';' after 'break'");
                    if (!consume_result) {
                        in_switch_case_ = oldInSwitchCase;
                        return consume_result.error();
                    }
                    default_ended_by_break = true;
                    break;
                }

                auto stmt_result = case_body_statement();
                if (!stmt_result) {
                    in_switch_case_ = oldInSwitchCase;
                    return stmt_result.error();
                }
                defaultStmt->body.push_back(stmt_result.value());
            }

            // Restore context
            in_switch_case_ = oldInSwitchCase;

            // default's body runs after every case's, so it shares one only as the last label
            if (((defaultStmt->body.empty() && !default_ended_by_break) || empty_case_above) && check(token_type::case_keyword)) {
                report_error("a label that shares a body with 'default' needs 'default' as the last label of the switch", peek());
                return make_error_code(parse_error_code::syntax_error);
            }
            empty_case_above = false;
            switchStmt->default_case = defaultStmt;
            switchStmt->default_at = switchStmt->cases.size();

        } else {
            report_error("expected 'case' or 'default' in switch statement", peek());
    return make_error_code(parse_error_code::syntax_error);
        }
    }

    JAISCRIPT_TRY(expect(token_type::right_brace, "expected '}' after switch body"));

    return switchStmt;
}

std::pair<uint64_t, std::string_view> parser::hidden_name(std::string_view stem) {
    std::string name(stem);
    name += '#';
    return symbolizer_->intern_with_view(name);
}

expression_ptr parser::hidden_identifier(uint64_t id, std::string_view name, const source_location& loc) {
    auto ident = std::make_shared<identifier_expr>(loc, name, id);
    bind_name(*ident);
    return ident;
}

bool parser::do_while_ahead() const {
    return check(token_type::identifier) && peek().lexeme == "do" && current_ + 1 < stream_->size() &&
           (*stream_)[current_ + 1].type == token_type::left_brace;
}

checked_result<statement_ptr> parser::do_while_statement() {
    const token do_token = previous();
    block_scope_guard loop_scope(*this);
    const auto [flag_id, flag_name] = hidden_name("do");
    script_value first_pass(script_value::ast_literal_tag{}, true);
    auto flag = std::make_shared<variable_decl>(do_token.location, store_type_info(type_info::make_bool(*symbolizer_)), flag_name, flag_id,
                                                std::make_shared<literal_expr>(do_token.location, first_pass));
    if (in_function_scope()) { flag->slot_index = allocate_slot(flag_id); }

    jump_scope loop(jumps_, {jumps_.breakable + 1, jumps_.continuable + 1, jumps_.parallel_body});
    JAISCRIPT_TRY_ASSIGN(statement_ptr body, statement());
    JAISCRIPT_TRY_ASSIGN(token while_token, consume(token_type::while_keyword, "expected 'while' after the body of 'do'"));
    JAISCRIPT_TRY(expect(token_type::left_paren, "expected '(' after 'while'"));
    const size_t condition_start = current_;
    JAISCRIPT_TRY_ASSIGN(expression_ptr condition, expression());
    mark_bare_condition(condition, condition_start);
    JAISCRIPT_TRY(expect(token_type::right_paren, "expected ')' after while condition"));
    JAISCRIPT_TRY(expect(token_type::semicolon, "expected ';' after do-while condition"));

    token or_op(token_type::pipe_pipe, "||", while_token.location);
    auto test = std::make_shared<binary_expr>(while_token.location, hidden_identifier(flag_id, flag_name, while_token.location), or_op, condition);
    token assign(token_type::equal, "=", while_token.location);
    script_value later_pass(script_value::ast_literal_tag{}, false);
    auto update = std::make_shared<assignment_expr>(while_token.location, hidden_identifier(flag_id, flag_name, while_token.location), assign,
                                                    std::make_shared<literal_expr>(while_token.location, later_pass));
    return std::make_shared<for_stmt>(do_token.location, flag, test, update, body);
}

JAI_NOINLINE error_propagator parser::declaration_end_missing(std::string_view expected, detail::foreign_word w) {
    if (!check(token_type::comma)) { return expected_token(expected); }
    stop_at_foreign(w, peek());
    return {make_error_code(parse_error_code::syntax_error), {}};
}

void parser::report_foreign(detail::foreign_word w, const token& at) {
    report_error(std::string(detail::foreign_word_text(w)), at);
}

void parser::stop_at_foreign(detail::foreign_word w, const token& at) {
    report_foreign(w, at);
    foreign_stop_ = errors_.size();
    current_ = stream_->size() - 1;
    pushed_back_token_.reset();
}

// The name is the script's own when this unit declares it
bool parser::unit_declares_type_name(std::string_view name) const {
    for (size_t i = 0; i + 1 < stream_->size(); ++i) {
        const token_type k = (*stream_)[i].type;
        if ((k == token_type::class_keyword || k == token_type::enum_keyword || k == token_type::namespace_keyword) &&
            (*stream_)[i + 1].type == token_type::identifier && (*stream_)[i + 1].lexeme == name) {
            return true;
        }
    }
    return false;
}

std::optional<detail::foreign_word> parser::foreign_type_word(std::string_view name) const {
    const std::optional<detail::foreign_word> word = name == "unsigned" ? detail::foreign_word::unsigned_type
                                                   : name == "long" ? detail::foreign_word::long_type
                                                   : name == "short" ? detail::foreign_word::short_type
                                                   : std::optional<detail::foreign_word>{};
    return word && !unit_declares_type_name(name) ? word : std::nullopt;
}

bool parser::std_qualifier_ahead() const {
    return check(token_type::identifier) && peek().lexeme == "std" && current_ + 1 < stream_->size() &&
           (*stream_)[current_ + 1].type == token_type::colon_colon && !unit_declares_type_name("std");
}

bool parser::foreign_word_at_statement() {
    const token& t = peek();
    if (t.type != token_type::identifier || current_ + 1 >= stream_->size()) return false;
    const token& next = (*stream_)[current_ + 1];
    const bool declaration_follows = next.type == token_type::identifier || is_type_keyword_token(next.type) || next.type == token_type::const_keyword ||
                                     next.type == token_type::static_keyword;
    const token_type after_next = current_ + 2 < stream_->size() ? (*stream_)[current_ + 2].type : token_type::eof;
    std::optional<detail::foreign_word> stop;
    if (t.lexeme == "struct" && next.type == token_type::identifier &&
        (after_next == token_type::left_brace || after_next == token_type::colon || after_next == token_type::semicolon)) {
        stop = detail::foreign_word::struct_declaration;
    } else if (t.lexeme == "typedef" && declaration_follows) {
        stop = detail::foreign_word::typedef_declaration;
    } else if (declaration_follows && next.type != token_type::static_keyword) {
        stop = foreign_type_word(t.lexeme);
    } else if (next.type == token_type::star && after_next == token_type::identifier && current_ + 3 < stream_->size()) {
        // T* p; (T a class this unit declares), T* p = e; T* f(...) { }: x * y; stays the expression it is
        const token_type then = (*stream_)[current_ + 3].type;
        if ((then == token_type::semicolon && unit_declares_type_name(t.lexeme)) || then == token_type::equal ||
            (then == token_type::left_paren && !paren_group_ends_statement(current_ + 3))) {
            stop = detail::foreign_word::pointer_type;
        }
    }
    if (stop) {
        stop_at_foreign(*stop, t);
        return true;
    }
    if (t.lexeme == "template" && next.type == token_type::less) {
        report_foreign(detail::foreign_word::template_prefix, t);
        return true;
    }
    if (t.lexeme == "constexpr" && declaration_follows) {
        report_foreign(detail::foreign_word::constexpr_declaration, t);
        return true;
    }
    if (t.lexeme == "mutable" && declaration_follows) {
        report_foreign(detail::foreign_word::mutable_field, t);
        return true;
    }
    if (t.lexeme == "delete" && (next.type == token_type::identifier || next.type == token_type::this_keyword || next.type == token_type::left_bracket)) {
        report_foreign(detail::foreign_word::delete_statement, t);
        return true;
    }
    if (t.lexeme == "goto" && next.type == token_type::identifier && current_ + 2 < stream_->size() &&
        (*stream_)[current_ + 2].type == token_type::semicolon) {
        report_foreign(detail::foreign_word::goto_statement, t);
        return true;
    }
    if (t.lexeme == "virtual" && (next.type == token_type::identifier || is_type_keyword_token(next.type) || next.type == token_type::static_keyword)) {
        report_foreign(detail::foreign_word::virtual_method, t);
        return true;
    }
    return false;
}

uint64_t parser::get_symbol_id(const token& tok) const {
    // If lexer already interned this token (identifiers), use that
    if (tok.symbol_id != 0) {
        return tok.symbol_id;
    }
    // Otherwise intern now (for keywords used as identifiers, etc.)
    return symbolizer_->intern(tok.lexeme);
}

} // namespace jai
