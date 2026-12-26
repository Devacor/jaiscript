// Cross-engine deep clone: engine::clone()
// Produces a completely independent target engine with remapped symbolizer, type_info arena,
// AST caches (with remapped checker stamps and aggregate lowering), script classes, namespaces,
// environments, closures, and deep-copied mutable state (preserving sharing and cycles).

#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/coroutine.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/core/script_class.hpp>
#include <jaiscript/core/script_map.hpp>
#include <jaiscript/detail/ast_serializer.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/namespace_scope.hpp>
#include <jaiscript/detail/sandbox_state.hpp>
#include <jaiscript/detail/type_checker.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace jai {

std::shared_ptr<engine> engine::clone(const std::function<void(engine&)>& host_initializer) const {
    if (parallel_region_active_) {
        throw runtime_error("engine::clone() cannot be called inside a parallel region");
    }

    // 1. Fresh target engine with matching configuration + host bindings (fresh engine* in closures!)
    auto target = engine::make();
    clone_setup_target(*target, host_initializer);

    // 2. Sync symbolizer, remap type_info arena + enums, clone AST caches & checker stamps
    detail::clone_context ctx;
    clone_remap_types_and_asts(*target, ctx);

    string_symbolizer* src_syms = const_cast<engine*>(this)->get_symbolizer();
    string_symbolizer* dst_syms = target->get_symbolizer();

    auto remap_sym = [&](uint64_t sid) -> uint64_t {
        if (sid == UINT64_MAX) { return UINT64_MAX; }
        if (sid < ctx.sym_map.size()) { return ctx.sym_map[sid]; }
        return dst_syms->intern(src_syms->get_string(sid));
    };
    auto remap_sv = [&](std::string_view sv) -> std::string_view {
        if (sv.empty()) { return {}; }
        return dst_syms->intern_with_view(sv).second;
    };
    struct stamp_remap_ctx {
        const engine* src;
        engine* dst;
        detail::clone_context* ctx;
    };
    stamp_remap_ctx sctx{this, target.get(), &ctx};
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
    auto remap_type = [&](const type_info* src) -> type_info* {
        return clone_remap_type(*target, ctx, src);
    };

    auto remap_function_decl_mut = [&](const std::shared_ptr<function_decl>& orig) -> std::shared_ptr<function_decl> {
        if (!orig) { return nullptr; }
        auto it = ctx.ast_shared_map.find(orig.get());
        if (it != ctx.ast_shared_map.end()) {
            return std::static_pointer_cast<function_decl>(it->second);
        }
        std::vector<declaration_ptr> one = {orig};
        std::vector<const ast_node*> origs;
        std::vector<ast_node*> copies;
        const auto bytes = detail::ast_writer(*src_syms, true, orig->location.filename)
                               .recording(origs)
                               .serialize(one, 0);
        detail::ast_reader reader(bytes.data(), bytes.size(), target.get(), nullptr, orig->location.filename);
        reader.trusted();
        reader.recording(copies);
        uint64_t fp = 0;
        auto decls = reader.deserialize(fp);
        if (!decls.empty() && decls[0]->get_type() == node_type::function_decl) {
            detail::copy_checker_stamps_remapped(origs, copies, stamp_remap);
            auto res = std::static_pointer_cast<function_decl>(decls[0]);
            ctx.ast_shared_map.emplace(orig.get(), res);
            if (orig->body && res->body) { ctx.ast_shared_map.emplace(orig->body.get(), res->body); }
            return res;
        }
        return nullptr;
    };

    auto remap_block_stmt = [&](const std::shared_ptr<block_stmt>& orig, size_t local_count) -> std::shared_ptr<block_stmt> {
        if (!orig) { return nullptr; }
        auto it = ctx.ast_shared_map.find(orig.get());
        if (it != ctx.ast_shared_map.end()) {
            return std::static_pointer_cast<block_stmt>(it->second);
        }
        auto dummy_fn = std::make_shared<function_decl>(orig->location, std::string_view("__clone_block"),
                                                        src_syms->intern("__clone_block"));
        dummy_fn->body = orig;
        dummy_fn->local_count = local_count;
        std::vector<declaration_ptr> one = {dummy_fn};
        std::vector<const ast_node*> origs;
        std::vector<ast_node*> copies;
        const auto bytes = detail::ast_writer(*src_syms, true, orig->location.filename)
                               .recording(origs)
                               .serialize(one, 0);
        detail::ast_reader reader(bytes.data(), bytes.size(), target.get(), nullptr, orig->location.filename);
        reader.trusted();
        reader.recording(copies);
        uint64_t fp = 0;
        auto decls = reader.deserialize(fp);
        if (!decls.empty() && decls[0]->get_type() == node_type::function_decl) {
            detail::copy_checker_stamps_remapped(origs, copies, stamp_remap);
            auto res = static_cast<function_decl*>(decls[0].get())->body;
            if (res) { ctx.ast_shared_map.emplace(orig.get(), res); }
            return res;
        }
        return nullptr;
    };

    auto remap_expr = [&](const expression_ptr& orig) -> expression_ptr {
        if (!orig) { return nullptr; }
        auto it = ctx.ast_shared_map.find(orig.get());
        if (it != ctx.ast_shared_map.end()) {
            return std::static_pointer_cast<expression>(it->second);
        }
        auto dummy_var = std::make_shared<variable_decl>(orig->location, nullptr, std::string_view("__clone_expr"),
                                                         src_syms->intern("__clone_expr"), orig);
        std::vector<declaration_ptr> one = {dummy_var};
        std::vector<const ast_node*> origs;
        std::vector<ast_node*> copies;
        const auto bytes = detail::ast_writer(*src_syms, true, orig->location.filename)
                               .recording(origs)
                               .serialize(one, 0);
        detail::ast_reader reader(bytes.data(), bytes.size(), target.get(), nullptr, orig->location.filename);
        reader.trusted();
        reader.recording(copies);
        uint64_t fp = 0;
        auto decls = reader.deserialize(fp);
        if (!decls.empty() && decls[0]->get_type() == node_type::variable_decl) {
            detail::copy_checker_stamps_remapped(origs, copies, stamp_remap);
            auto res = static_cast<variable_decl*>(decls[0].get())->initializer;
            if (res) { ctx.ast_shared_map.emplace(orig.get(), res); }
            return res;
        }
        return nullptr;
    };

    dst_syms->numbers_from(0, src_syms->executions());   // the runs that made the source's cells and functions are earlier than any of the clone's

    std::unordered_map<const class_definition*, std::shared_ptr<class_definition>> class_map;   // filled in step 4

    // 3. Map environments (global + namespaces + closure envs) and script namespaces
    auto src_global_env = get_global_environment();
    auto dst_global_env = target->get_global_environment();
    std::unordered_map<const environment*, std::shared_ptr<environment>> env_map;
    env_map.emplace(src_global_env.get(), dst_global_env);

    auto& src_namespaces = const_cast<engine*>(this)->script_namespaces();
    auto& dst_namespaces = target->script_namespaces();
    std::unordered_map<const script_namespace_data*, std::shared_ptr<script_namespace_data>> ns_map;

    for (const auto& [src_ns_id, src_ns] : src_namespaces) {
        if (!src_ns) { continue; }
        const uint64_t dst_ns_id = remap_sym(src_ns_id);
        auto& dst_ns = dst_namespaces[dst_ns_id];
        if (!dst_ns) { dst_ns = std::make_shared<script_namespace_data>(); }
        ns_map.emplace(src_ns.get(), dst_ns);
        dst_ns->enclosing = src_ns->enclosing ? remap_sym(src_ns->enclosing) : 0;
        for (uint64_t eid : src_ns->enums) { dst_ns->enums.insert(remap_sym(eid)); }
        for (const auto& [fid, fvec] : src_ns->functions) {
            auto& dst_vec = dst_ns->functions[remap_sym(fid)];
            for (const auto& fdecl : fvec) {
                if (auto cf = remap_function_decl_mut(fdecl)) { dst_vec.push_back(std::move(cf)); }
            }
        }
    }

    std::function<std::shared_ptr<environment>(const std::shared_ptr<environment>&)> remap_env =
        [&](const std::shared_ptr<environment>& src_env) -> std::shared_ptr<environment> {
            if (!src_env) { return nullptr; }
            auto it = env_map.find(src_env.get());
            if (it != env_map.end()) { return it->second; }
            auto parent = remap_env(src_env->get_parent());
            const auto statics = src_env->is_static_method_env() ? class_map.find(src_env->get_class_definition().get()) : class_map.end();
            auto dst_env = src_env->is_method_env() ? std::make_shared<environment>(parent, dst_syms, script_value::make_null(target.get()))   // its object comes with its cells
                         : statics != class_map.end() ? std::make_shared<environment>(parent, dst_syms, statics->second)
                                                      : std::make_shared<environment>(parent, dst_syms);
            if (const auto access = class_map.find(src_env->get_access_context()); access != class_map.end()) { dst_env->set_access_context(access->second.get()); }
            dst_env->bind_engine(target.get());
            dst_env->namespace_scope_ = src_env->namespace_scope_;
            if (src_env->kept_names_) {
                dst_env->kept_names_ = std::make_unique<detail::env_id_set<>>();
                src_env->kept_names_->for_each([&](uint64_t id, bool) { dst_env->kept_names_->insert(remap_sym(id)); });
            }
            env_map.emplace(src_env.get(), dst_env);
            return dst_env;
        };

    for (const auto& [src_ns_id, src_ns] : src_namespaces) {
        if (!src_ns) { continue; }
        auto& dst_ns = ns_map[src_ns.get()];
        if (src_ns->scope) {
            if (dst_ns->scope) {
                env_map.emplace(src_ns->scope.get(), dst_ns->scope);
            } else {
                dst_ns->scope = remap_env(src_ns->scope);
            }
        }
        for (const auto& [u, vw] : src_ns->views) {
            script_namespace_data::unit_view dvw;
            dvw.seq = vw.seq;
            dvw.opened = vw.opened;
            dvw.env = remap_env(vw.env);
            dst_ns->views.emplace(u, std::move(dvw));
        }
    }

    // 4. Clone script_class_definitions & build src_class_definition* -> target_class_definition* map
    for (const auto& [name, src_cls] : clone_host_classes()) {
        if (auto dst_cls = target->get_class_definition(name)) {
            class_map.emplace(src_cls.get(), dst_cls);
        }
    }

    std::vector<std::pair<const script_class_definition*, std::shared_ptr<script_class_definition>>> script_class_pairs;
    for (const auto& [name, src_sc] : clone_script_classes()) {
        if (!src_sc) { continue; }
        const uint64_t tid = dst_syms->intern(name);
        auto dst_sc = std::make_shared<script_class_definition>(name, tid, target.get());
        dst_sc->set_type_info(remap_type(src_sc->get_type_info().get()));
        if (src_sc->handle_type()) { dst_sc->set_handle_type(remap_type(src_sc->handle_type())); }
        dst_sc->set_unit(src_sc->unit());
        dst_sc->set_generic_stamp(src_sc->generic_stamp());
        dst_sc->set_nested_types(src_sc->nested_types());
        dst_sc->set_namespace_scope(remap_env(src_sc->namespace_scope()));
        dst_sc->abstract_text_ = src_sc->abstract_text_;
        dst_sc->structural_key_ = src_sc->structural_key_;
        dst_sc->key_member_count_ = src_sc->key_member_count_;
        dst_sc->key_base_count_ = src_sc->key_base_count_;
        dst_sc->extended_ever_ = src_sc->extended_ever_;
        dst_sc->final_ = src_sc->final_;
        dst_sc->coroutine_methods_ = src_sc->coroutine_methods_;
        dst_sc->has_property_getters_ = src_sc->has_property_getters_;
        dst_sc->script_slot_hooks_ = src_sc->script_slot_hooks_;

        class_map.emplace(src_sc.get(), dst_sc);
        script_class_pairs.emplace_back(src_sc.get(), dst_sc);
        target->clone_register_script_class(name, tid, dst_sc);
    }

    for (const auto& [src_sc, dst_sc] : script_class_pairs) {
        for (const auto& p : src_sc->parent_classes_) {
            if (!p) { continue; }
            auto pit = class_map.find(p.get());
            if (pit != class_map.end()) { (void)dst_sc->add_parent(pit->second); }
        }
        if (src_sc->cpp_base_class_) {
            auto bit = class_map.find(src_sc->cpp_base_class_.get());
            if (bit != class_map.end()) { dst_sc->cpp_base_class_ = bit->second; }
        }
        for (const auto& listed : src_sc->ever_derived_) {
            if (auto derived = class_map.find(listed.lock().get()); derived != class_map.end()) { dst_sc->add_derived_class(derived->second); }
        }
        dst_sc->declare_implicit_default_constructor();
    }

    for (const auto& [src_ns_id, src_ns] : src_namespaces) {
        if (!src_ns) { continue; }
        auto& dst_ns = ns_map[src_ns.get()];
        for (const auto& [cid, sdef] : src_ns->classes) {
            if (!sdef) { continue; }
            auto cit = class_map.find(sdef.get());
            if (cit != class_map.end()) { dst_ns->classes[remap_sym(cid)] = cit->second; }
        }
    }

    // 5. Iterative work-stack cross-engine value cloner (zero recursion over script graphs!)
    std::unordered_map<const script_array*, strong_ptr<script_array>> cloned_arrays;
    std::unordered_map<const script_map*, strong_ptr<script_map>> cloned_maps;
    std::unordered_map<const class_instance*, strong_ptr<class_instance>> cloned_instances;
    std::unordered_map<const script_value::object_holder*, strong_ptr<script_value::object_holder>> cloned_host_objects;
    std::unordered_map<const script_defined_function*, std::shared_ptr<script_defined_function>> cloned_fns;
    std::unordered_map<const script_value::reference_holder*, script_value> cloned_refs;
    std::unordered_set<const environment*> populated_envs;
    std::vector<std::pair<class_definition*, strong_ptr<class_instance>>> extra_instances;

    // C4: Map source host-function nodes -> corresponding host-function values on target
    std::unordered_map<const script_function_node*, script_value> host_fn_map;
    auto index_host_fn_pair = [&](const script_value& src_v, const script_value& dst_v) {
        if (src_v.raw_storage_index() != script_value::TYPEID_FUNCTION ||
            dst_v.raw_storage_index() != script_value::TYPEID_FUNCTION) { return; }
        const script_function& sfn = src_v.unchecked_as_function();
        if (sfn.target<script_callable_thunk>() || sfn.target<script_method_dispatch>() ||
            sfn.target<script_static_method_dispatch>() || sfn.target<bound_method_fn>()) { return; }
        if (const auto* node_ptr = src_v.storage_.get_if<script_value::TYPEID_FUNCTION>(); node_ptr && *node_ptr) {
            host_fn_map.emplace(node_ptr->get(), dst_v);
        }
    };
    auto index_host_env = [&](const environment* senv, const environment* denv) {
        if (!senv || !denv) { return; }
        senv->local_ids_.for_each([&](uint64_t src_nid, bool) {
            auto* sc = senv->flat_lookup_.find(src_nid);
            if (!sc || !*sc) { return; }
            const uint64_t dst_nid = remap_sym(src_nid);
            if (const script_value* dc = const_cast<environment*>(denv)->get_own_value_ptr(dst_nid)) {
                index_host_fn_pair(**sc, *dc);
            }
        });
    };
    index_host_env(src_global_env.get(), dst_global_env.get());
    for (const auto& [src_ns_ptr, dst_ns] : ns_map) {
        if (!src_ns_ptr || !dst_ns) { continue; }
        index_host_env(src_ns_ptr->scope.get(), dst_ns->scope.get());
        for (const auto& [src_vid, src_val] : src_ns_ptr->variables.map_) {
            auto dit = dst_ns->variables.map_.find(remap_sym(src_vid));
            if (dit != dst_ns->variables.map_.end()) {
                index_host_fn_pair(src_val, dit->second);
            }
        }
    }

    // C2: Deferred weak_ptr fixups resolved after all strong objects in the graph have been cloned
    struct weak_fixup {
        enum class kind_t : uint8_t { env_cell, instance_slot, array_elem, map_entry, ref_cell, raw_cell, static_field, pair_slot };
        kind_t kind = kind_t::raw_cell;
        const class_instance* src_inst = nullptr;
        const script_value::object_holder* src_host = nullptr;
        type_info* stamp = nullptr;
        environment* dst_env = nullptr;
        uint64_t dst_id = 0;
        strong_ptr<class_instance> dst_inst;
        uint32_t dst_slot = 0;
        strong_ptr<script_array> dst_arr;
        size_t index = 0;
        size_t index2 = 0;
        script_value* dst_cell = nullptr;
        class_definition* dst_cls = nullptr;
        std::shared_ptr<void> dst_pair;
        bool pair_second = false;
    };
    std::vector<weak_fixup> weak_fixups;

    auto make_weak_value = [&](weaker_ptr<script_value::object_holder> w, type_info* stamp) -> script_value {
        script_value res(std::monostate{}, target.get());
        res.storage_ = std::move(w);
        if (stamp) { res.set_type_info(type_info_ptr(stamp)); }
        return res;
    };

    auto inspect_weak_target = [&](const script_value& raw_v, const class_instance*& out_inst,
                                   const script_value::object_holder*& out_host, type_info*& out_stamp) -> bool {
        const script_value* vp = &raw_v;
        while (vp->raw_storage_index() == script_value::TYPEID_REFERENCE) {
            if (vp->holds_place()) {
                if (vp->place_record()->is_element() || vp->place_record()->object_gone()) { vp->mint_place(); }
                else { vp = vp->place_referent(); continue; }
            }
            const auto* rh_ptr = vp->storage_.get_if<script_value::TYPEID_REFERENCE>();
            if (rh_ptr && *rh_ptr && (*rh_ptr)->plain_cell()) { return false; }
            vp = &vp->deref();
        }
        if (vp->raw_storage_index() != script_value::TYPEID_WEAK_PTR) { return false; }
        const auto* wp = vp->storage_.get_if<script_value::TYPEID_WEAK_PTR>();
        if (!wp) { return false; }
        auto locked = wp->lock();
        if (!locked) { return false; }
        out_stamp = remap_type(vp->stamp());
        if (locked->is_instance()) {
            out_inst = locked->unchecked_instance();
            out_host = nullptr;
        } else {
            out_inst = nullptr;
            out_host = locked.get();
        }
        return true;
    };

    struct clone_array_task {
        strong_ptr<script_array> src;
        strong_ptr<script_array> dst;
    };
    struct clone_instance_task {
        strong_ptr<class_instance> src;
        const class_definition* src_cls = nullptr;
        strong_ptr<class_instance> dst;
        class_definition* dst_cls = nullptr;
    };
    struct clone_pair_task {
        const script_value* src_first = nullptr;
        const script_value* src_second = nullptr;
        std::shared_ptr<void> dst_pair;
    };
    struct clone_fn_task {
        std::shared_ptr<script_defined_function> src;
        std::shared_ptr<script_defined_function> dst;
    };
    struct clone_ref_task {
        strong_ptr<script_value::reference_holder> src;
        script_value* dst_cell = nullptr;
    };
    struct clone_env_task {
        const environment* src = nullptr;
        environment* dst = nullptr;
    };
    struct clone_map_entry {
        script_value key;
        script_value val;
        const class_instance* weak_src_inst = nullptr;
        const script_value::object_holder* weak_src_host = nullptr;
        type_info* weak_stamp = nullptr;
    };
    struct clone_map_task {
        strong_ptr<script_map> dst;
        bool enum_values = false;
        std::vector<clone_map_entry> entries;
    };

    std::vector<clone_array_task> array_tasks;
    std::vector<clone_instance_task> instance_tasks;
    std::vector<clone_pair_task> pair_tasks;
    std::vector<clone_fn_task> fn_tasks;
    std::vector<clone_ref_task> ref_tasks;
    std::vector<clone_env_task> env_tasks;
    std::vector<clone_map_task> map_tasks;

    const uint64_t src_cd_tid = clone_class_definition_type_id();
    const uint64_t dst_cd_tid = target->clone_class_definition_type_id();

    auto queue_env_cells = [&](const environment* src_env, environment* dst_env) {
        if (!src_env || !dst_env || !populated_envs.insert(src_env).second) { return; }
        env_tasks.push_back({src_env, dst_env});
    };

    // a scope a function closes over or was declared in, with the scopes round it that a name of its body may stand in
    auto remap_body_scope = [&](const std::shared_ptr<environment>& src_env) {
        for (auto scope = src_env; scope && !scope->is_program_scope(); scope = scope->get_parent()) { queue_env_cells(scope.get(), remap_env(scope).get()); }
        return remap_env(src_env);
    };

    auto clone_script_fn_shell = [&](const std::shared_ptr<script_defined_function>& src_fn) -> std::shared_ptr<script_defined_function> {
        if (!src_fn) { return nullptr; }
        auto existing = cloned_fns.find(src_fn.get());
        if (existing != cloned_fns.end()) { return existing->second; }

        std::shared_ptr<const std::vector<parameter>> dst_params;
        if (src_fn->shared_parameters) {
            auto params = std::make_shared<std::vector<parameter>>(*src_fn->shared_parameters);
            for (auto& p : *params) {
                p.type = remap_type(p.type.get());
                p.default_value = remap_expr(p.default_value);
            }
            dst_params = std::move(params);
        } else {
            dst_params = std::make_shared<const std::vector<parameter>>();
        }
        auto dst_fn = std::make_shared<script_defined_function>(
            remap_sv(src_fn->name), std::move(dst_params), remap_type(src_fn->return_type.get()),
            remap_block_stmt(src_fn->body, src_fn->local_count), nullptr, src_fn->local_count);
        cloned_fns.emplace(src_fn.get(), dst_fn);
        dst_fn->has_reference_parameters = src_fn->has_reference_parameters;
        dst_fn->alias_candidate = src_fn->alias_candidate;
        dst_fn->unit = src_fn->unit;
        dst_fn->captures_this = src_fn->captures_this;
        dst_fn->declared = src_fn->declared;
        dst_fn->line = src_fn->line;
        dst_fn->context = src_fn->context;
        dst_fn->saved_source = remap_sv(src_fn->saved_source);
        dst_fn->generic_stamp = src_fn->generic_stamp;
        if (src_fn->decl) { dst_fn->decl = stamp_remap.remap_decl(stamp_remap.ctx, src_fn->decl); }
        if (src_fn->home.space != 0) {
            dst_fn->home.space = remap_sym(src_fn->home.space);
            dst_fn->home.member = remap_sym(src_fn->home.member);
            dst_fn->home.class_var = src_fn->home.class_var ? remap_sym(src_fn->home.class_var) : 0;
        }
        if (src_fn->access_class) {
            auto cit = class_map.find(src_fn->access_class);
            if (cit != class_map.end()) { dst_fn->access_class = cit->second.get(); }
        }
        if (src_fn->closure_env) {
            dst_fn->closure_env = remap_env(src_fn->closure_env);
        }
        if (auto dscope = src_fn->declaring_scope.lock()) {
            auto mapped = remap_body_scope(dscope);
            dst_fn->declaring_scope = mapped;
            dst_fn->declaring_scope_raw = mapped.get();
        } else { dst_fn->declaring_scope_raw = src_fn->declaring_scope_raw; }   // its scope ended: still none of the program's functions
        fn_tasks.push_back({src_fn, dst_fn});
        return dst_fn;
    };

    const auto held_scope = [](const script_value& value) -> const environment* {
        if (value.raw_storage_index() != script_value::TYPEID_FUNCTION) { return nullptr; }
        const script_function& declared = value.unchecked_as_function();
        if (const auto* thunk = declared.target<script_callable_thunk>()) { return thunk->payload.scope_hold().get(); }
        const auto* mint = declared.target<coroutine_mint>();
        return mint ? mint->closure.get() : nullptr;
    };

    auto clone_shell_impl = [&](auto& self, const script_value& raw_v) -> script_value {
        const script_value* vp = &raw_v;
        while (vp->raw_storage_index() == script_value::TYPEID_REFERENCE) {
            if (vp->holds_place()) {
                if (vp->place_record()->is_element() || vp->place_record()->object_gone()) {
                    vp->mint_place();
                } else {
                    vp = vp->place_referent();
                    continue;
                }
            }
            const auto* rh_ptr = vp->storage_.get_if<script_value::TYPEID_REFERENCE>();
            if (rh_ptr && *rh_ptr && (*rh_ptr)->plain_cell()) { break; }
            vp = &vp->deref();
        }
        const script_value& v = *vp;
        type_info* mapped_stamp = remap_type(v.stamp());
        auto apply_stamp = [&](script_value res) -> script_value {
            if (mapped_stamp && res.stamp() != mapped_stamp) {
                res.set_type_info(type_info_ptr(mapped_stamp));
            }
            return res;
        };

        switch (v.raw_storage_index()) {
            case script_value::TYPEID_NULL:
                return apply_stamp(script_value::make_null(target.get()));
            case script_value::TYPEID_INVALID:
                return script_value::make_invalid(target.get());
            case script_value::TYPEID_INT:
                return apply_stamp(script_value(v.unchecked_as_int(), target.get()));
            case script_value::TYPEID_FLOAT:
                return apply_stamp(script_value(v.unchecked_as_float(), target.get()));
            case script_value::TYPEID_BOOL:
                return apply_stamp(script_value(v.unchecked_as_bool(), target.get()));
            case script_value::TYPEID_CHAR:
                return apply_stamp(script_value(v.unchecked_as_char(), target.get()));
            case script_value::TYPEID_STRING:
                return apply_stamp(script_value(std::string(v.unchecked_as_string()), target.get()));
            case script_value::TYPEID_UTF8_STRING:
                return apply_stamp(script_value::make_utf8(v.unchecked_get_utf8_storage()->bytes, target.get()));
            case script_value::TYPEID_VEC2:
            case script_value::TYPEID_IVEC2:
            case script_value::TYPEID_VEC3:
            case script_value::TYPEID_IVEC3:
            case script_value::TYPEID_VEC4:
            case script_value::TYPEID_COLOR:
                return apply_stamp(script_value::make_vec(v.type(), v.unchecked_vec_node().words, target.get()));
            case script_value::TYPEID_ARRAY: {
                auto src_arr = v.unchecked_get_array_storage();
                auto existing = cloned_arrays.find(src_arr.get());
                const type_info_ptr elem_type = mapped_stamp && !mapped_stamp->type_params.empty()
                                                    ? mapped_stamp->type_params[0]
                                                    : nullptr;
                if (existing != cloned_arrays.end()) {
                    script_value res = script_value::make_array(elem_type, target.get());
                    res.unchecked_get_array_storage() = existing->second;
                    return apply_stamp(std::move(res));
                }
                script_value res = script_value::make_array(elem_type, target.get(), src_arr->size());
                auto dst_arr = res.unchecked_get_array_storage();
                cloned_arrays.emplace(src_arr.get(), dst_arr);
                if (!src_arr->inline_ &&
                    (src_arr->kind_ == script_array::kind_t::i64 ||
                     src_arr->kind_ == script_array::kind_t::f64 ||
                     src_arr->kind_ == script_array::kind_t::b8 ||
                     src_arr->kind_ == script_array::kind_t::c8 ||
                     src_arr->kind_ == script_array::kind_t::u8 ||
                     src_arr->kind_ == script_array::kind_t::i8 ||
                     script_array::is_vec_kind(src_arr->kind_))) {
                    dst_arr->assign_buffer(*src_arr);
                } else {
                    array_tasks.push_back({src_arr, dst_arr});
                }
                return apply_stamp(std::move(res));
            }
            case script_value::TYPEID_MAP: {
                auto src_map = v.unchecked_get_map_storage();
                const type_info_ptr kt = mapped_stamp && mapped_stamp->type_params.size() >= 1 ? mapped_stamp->type_params[0] : nullptr;
                const type_info_ptr vt = mapped_stamp && mapped_stamp->type_params.size() >= 2 ? mapped_stamp->type_params[1] : nullptr;
                auto existing = cloned_maps.find(src_map.get());
                if (existing != cloned_maps.end()) {
                    script_value res = script_value::make_map(kt, vt, target.get());
                    res.unchecked_get_map_storage() = existing->second;
                    return apply_stamp(std::move(res));
                }
                script_value res = script_value::make_map(kt, vt, target.get());
                auto dst_map = res.unchecked_get_map_storage();
                cloned_maps.emplace(src_map.get(), dst_map);
                dst_map->reserve(src_map->size());
                clone_map_task mt;
                mt.dst = dst_map;
                mt.enum_values = src_map->enum_values();
                mt.entries.reserve(src_map->size());
                src_map->for_each_unordered([&](const script_map::value_type& kv) {
                    mt.entries.push_back({kv.first, kv.second});
                });
                map_tasks.push_back(std::move(mt));
                return apply_stamp(std::move(res));
            }
            case script_value::TYPEID_OBJECT: {
                auto holder = v.get_object_holder();
                if (!holder) { return apply_stamp(script_value::make_null(target.get())); }
                if (holder->type_id() == src_cd_tid) {
                    auto* src_cd = static_cast<class_definition*>(holder->host_object().get());
                    auto cit = class_map.find(src_cd);
                    if (cit != class_map.end()) {
                        return script_value::make_object(
                            "class_definition",
                            dst_cd_tid,
                            detail::object_ref(std::static_pointer_cast<void>(cit->second)),
                            target.get());
                    }
                    return script_value::make_null(target.get());
                }
                if (holder->is_coroutine_handle()) {
                    throw runtime_error("engine::clone(): cannot clone a live coroutine handle across engines");
                }
                if (sandbox_is_scope_holder(holder.get())) {
                    throw runtime_error("engine::clone(): cannot clone a snapshot_scope across engines");
                }
                if (holder->is_instance()) {
                    class_instance* src_inst = holder->unchecked_instance();
                    const bool is_inline_view = src_inst->flat_fields_.embedded();
                    class_definition* src_cls = src_inst->class_def_;
                    auto cit = class_map.find(src_cls);
                    if (cit == class_map.end() || !cit->second) {
                        throw runtime_error("engine::clone(): class '" +
                                            (src_cls ? src_cls->get_name() : std::string("<unknown>")) +
                                            "' is not registered in target engine");
                    }
                    class_definition* dst_cls = cit->second.get();
                    if (!is_inline_view) {
                        auto existing = cloned_instances.find(src_inst);
                        if (existing != cloned_instances.end()) {
                            return apply_stamp(script_value::make_class_object(*dst_cls, existing->second, target.get()));
                        }
                    }
                    // C1: allocate via dst_cls->allocate_instance() so destructor owner pin & birth_order are wired!
                    // C6: defer live-registry insertion until after cloning so reflect::instances preserves prototype order.
                    auto dst_inst = dst_cls->allocate_instance();
                    dst_inst->set_class_definition(dst_cls);
                    dst_inst->restore_sandbox_flags(src_inst->script_layer_retired(), src_inst->is_seeded_from_plan(),
                                                    src_inst->is_destructor_armed(), src_inst->is_late_destructor(),
                                                    src_inst->constructed_levels_raw());
                    if (!is_inline_view) {
                        cloned_instances.emplace(src_inst, dst_inst);
                    } else {
                        extra_instances.emplace_back(dst_cls, dst_inst);
                    }
                    instance_tasks.push_back({detail::strong_from_object<class_instance>(src_inst), src_cls, dst_inst, dst_cls});
                    return apply_stamp(script_value::make_class_object(*dst_cls, dst_inst, target.get()));
                } else {
                    if (auto existing = cloned_host_objects.find(holder.get()); existing != cloned_host_objects.end()) {
                        return script_value::from_object_holder(existing->second, type_info_ptr(mapped_stamp));
                    }
                    auto src_cls = holder->type_id() != UINT64_MAX ? get_class_definition(holder->type_id()) : nullptr;
                    if (!src_cls && !holder->type_name().empty()) {
                        src_cls = get_class_definition(std::string(holder->type_name()));
                    }
                    auto dst_cls = src_cls ? target->get_class_definition(src_cls->get_name()) : nullptr;
                    if (!dst_cls) {
                        throw runtime_error("engine::clone(): host class '" + std::string(holder->type_name()) +
                                            "' is not registered in target engine (register it in host_initializer / on_clone)");
                    }
                    const void* raw_obj = holder->object();
                    if (!raw_obj) {
                        return apply_stamp(script_value::make_null(target.get()));
                    }
                    std::shared_ptr<void> cloned_obj;
                    if (dst_cls->get_name() == "pair") {
                        const script_value* pfirst = nullptr;
                        const script_value* psecond = nullptr;
                        bool pkey_first = false;
                        if (detail::script_pair_extract(raw_obj, pfirst, psecond, pkey_first)) {
                            cloned_obj = detail::script_pair_create_empty(target.get(), pkey_first);
                            pair_tasks.push_back({pfirst, psecond, cloned_obj});
                        }
                    } else if (dst_cls->has_engine_clone_function()) {
                        cloned_obj = dst_cls->clone_object_for_engine(raw_obj, target.get());
                        if (!cloned_obj) {
                            throw runtime_error("engine::clone(): the engine_clone_function of host class '" + dst_cls->get_name() +
                                                "' returned no object");
                        }
                    } else if (dst_cls->is_clone_by_copy() && dst_cls->has_copy_function()) {
                        cloned_obj = dst_cls->copy_object(raw_obj);
                    } else {
                        throw runtime_error("engine::clone(): host object of type '" + dst_cls->get_name() +
                                            "' has no engine_clone_function registered");
                    }
                    script_value res = script_value::make_cpp_object(
                        dst_cls->get_name(), dst_cls->get_type_id(), std::move(cloned_obj), target.get());
                    if (auto dst_h = res.get_object_holder()) {
                        cloned_host_objects.emplace(holder.get(), dst_h);
                    }
                    return apply_stamp(std::move(res));
                }
            }
            case script_value::TYPEID_WEAK_PTR: {
                // C2: return an empty weak_ptr carrying the mapped stamp; live targets get patched after cloning.
                if (const auto* wp = v.storage_.get_if<script_value::TYPEID_WEAK_PTR>()) {
                    if (auto locked = wp->lock()) {
                        if (locked->is_instance()) {
                            if (auto it = cloned_instances.find(locked->unchecked_instance()); it != cloned_instances.end()) {
                                auto h = detail::strong_from_object<script_value::object_holder>(
                                    static_cast<script_value::object_holder*>(it->second.get()));
                                return make_weak_value(weaker_ptr<script_value::object_holder>(h), mapped_stamp);
                            }
                        } else if (auto it = cloned_host_objects.find(locked.get()); it != cloned_host_objects.end()) {
                            return make_weak_value(weaker_ptr<script_value::object_holder>(it->second), mapped_stamp);
                        }
                    }
                }
                return make_weak_value(weaker_ptr<script_value::object_holder>{}, mapped_stamp);
            }
            case script_value::TYPEID_CPP_BOUND: {
                // C2: decode C++-bound primitive into a detached value on the target engine.
                script_value decoded = v.bound_decoded_temp();
                switch (decoded.raw_storage_index()) {
                    case script_value::TYPEID_INT: return apply_stamp(script_value(decoded.unchecked_as_int(), target.get()));
                    case script_value::TYPEID_FLOAT: return apply_stamp(script_value(decoded.unchecked_as_float(), target.get()));
                    case script_value::TYPEID_BOOL: return apply_stamp(script_value(decoded.unchecked_as_bool(), target.get()));
                    case script_value::TYPEID_CHAR: return apply_stamp(script_value(decoded.unchecked_as_char(), target.get()));
                    case script_value::TYPEID_STRING: return apply_stamp(script_value(std::string(decoded.unchecked_as_string()), target.get()));
                    default: return apply_stamp(script_value::make_null(target.get()));
                }
            }
            case script_value::TYPEID_FUNCTION: {
                const script_function& fn = v.unchecked_as_function();
                if (const auto* thunk = fn.target<script_callable_thunk>()) {
                    script_callable payload;
                    payload.kind = thunk->payload.kind;
                    payload.ended_scope_cell = thunk->payload.ended_scope_cell;
                    if (thunk->payload.kind == script_callable::kind_type::function) {
                        payload.fn = clone_script_fn_shell(thunk->payload.fn);
                    } else if (thunk->payload.kind == script_callable::kind_type::overload_set && thunk->payload.overloads()) {
                        auto dst_set = std::make_shared<function_overload_set>();
                        dst_set->name_id = remap_sym(thunk->payload.overloads()->name_id);
                        dst_set->home.space = thunk->payload.overloads()->home.space ? remap_sym(thunk->payload.overloads()->home.space) : 0;
                        dst_set->home.member = thunk->payload.overloads()->home.member ? remap_sym(thunk->payload.overloads()->home.member) : 0;
                        dst_set->home.class_var = thunk->payload.overloads()->home.class_var ? remap_sym(thunk->payload.overloads()->home.class_var) : 0;
                        for (const auto& member : thunk->payload.overloads()->members) { dst_set->members.push_back(clone_script_fn_shell(member)); }
                        const environment* const declared_in = dst_set->members.empty() ? nullptr : dst_set->members.back()->declaring_scope_raw;
                        for (const script_value& overload : thunk->payload.overloads()->values) {
                            script_value cloned = self(self, overload);
                            const environment* const holds = held_scope(cloned);
                            dst_set->values.push_back(holds && holds == declared_in ? environment::ended_scope_value(cloned) : std::move(cloned));   // the set holds it for them
                        }
                        payload.more().overloads = std::move(dst_set);
                    } else if (thunk->payload.kind == script_callable::kind_type::bound_method) {
                        if (thunk->payload.this_obj()) { payload.more().this_obj = self(self, *thunk->payload.this_obj()); }
                        if (thunk->payload.bound_dispatch()) { payload.more().bound_dispatch = self(self, *thunk->payload.bound_dispatch()); }
                    } else {
                        if (thunk->payload.ast()) { payload.more().ast = remap_function_decl_mut(thunk->payload.ast()); }
                        if (thunk->payload.cls()) {
                            auto cit = class_map.find(thunk->payload.cls().get());
                            if (cit != class_map.end()) { payload.more().cls = cit->second; }
                        }
                        if (thunk->payload.definition_env()) { payload.more().definition_env = remap_env(thunk->payload.definition_env()); }
                        if (thunk->payload.this_obj()) { payload.more().this_obj = self(self, *thunk->payload.this_obj()); }
                    }
                    if (const auto* declared = payload.declared_function(); declared && !payload.ended_scope_cell) {
                        if (auto declared_in = declared->declaring_scope.lock()) { payload.more().scope_hold = std::move(declared_in); }
                    }
                    return apply_stamp(script_value::make_function(script_callable_thunk{target.get(), std::move(payload)}, target.get()));
                }
                if (const auto* smd = fn.target<script_method_dispatch>()) {
                    auto cit = class_map.find(smd->cls.get());
                    if (cit != class_map.end()) {
                        return apply_stamp(script_value::make_function(
                            script_method_dispatch{target.get(), cit->second, remap_sym(smd->name_id),
                                                   remap_env(smd->definition_env)},
                            target.get()));
                    }
                }
                if (const auto* ssmd = fn.target<script_static_method_dispatch>()) {
                    auto cit = class_map.find(ssmd->cls.get());
                    if (cit != class_map.end()) {
                        return apply_stamp(script_value::make_function(
                            script_static_method_dispatch{target.get(), cit->second, remap_sym(ssmd->name_id),
                                                          remap_env(ssmd->definition_env), remap_function_decl_mut(ssmd->fallback)},
                            target.get()));
                    }
                }
                if (const auto* mint = fn.target<coroutine_mint>()) {
                    auto declaration = remap_function_decl_mut(mint->declaration);
                    if (declaration) { declaration->unit = mint->declaration->unit; }
                    detail::namespace_member home;
                    home.space = mint->home.space ? remap_sym(mint->home.space) : 0;
                    home.member = mint->home.member ? remap_sym(mint->home.member) : 0;
                    home.class_var = mint->home.class_var ? remap_sym(mint->home.class_var) : 0;
                    remap_body_scope(mint->closure ? mint->closure : mint->ended_scope.lock());
                    const auto code_class = class_map.find(mint->code_class.get());
                    return apply_stamp(script_value::make_function(
                        coroutine_mint{target.get(), remap_sym(mint->type_id), std::move(declaration), remap_env(mint->closure), home, remap_env(mint->ended_scope.lock()),
                                       self(self, mint->object), code_class != class_map.end() ? code_class->second : nullptr},
                        target.get()));
                }
                if (const auto* bm = fn.target<bound_method_fn>()) {
                    return apply_stamp(script_value::make_function(
                        bound_method_fn{self(self, bm->this_obj), self(self, bm->method)}, target.get()));
                }
                if (const auto* node_ptr = v.storage_.get_if<script_value::TYPEID_FUNCTION>(); node_ptr && *node_ptr) {
                    if (auto hit = host_fn_map.find(node_ptr->get()); hit != host_fn_map.end()) {
                        return apply_stamp(hit->second);
                    }
                }
                return apply_stamp(script_value::make_null(target.get()));
            }
            case script_value::TYPEID_REFERENCE: {
                const auto* rh_ptr = v.storage_.get_if<script_value::TYPEID_REFERENCE>();
                if (!rh_ptr || !*rh_ptr) { return apply_stamp(script_value::make_null(target.get())); }
                const auto& rh = *rh_ptr;
                auto existing = cloned_refs.find(rh.get());
                if (existing != cloned_refs.end()) {
                    return existing->second;
                }
                script_value boxed = script_value::make_cell_reference(script_value::make_null(target.get()), target.get());
                if (mapped_stamp) { boxed.set_type_info(type_info_ptr(mapped_stamp)); }
                boxed.get_reference_holder()->const_view = rh->const_view;
                cloned_refs.emplace(rh.get(), boxed);
                const auto* dst_rh_ptr = boxed.storage_.get_if<script_value::TYPEID_REFERENCE>();
                if (dst_rh_ptr && *dst_rh_ptr) {
                    ref_tasks.push_back({rh, (*dst_rh_ptr)->cell()});
                }
                return boxed;
            }
            default:
                return apply_stamp(script_value::make_null(target.get()));
        }
    };
    auto clone_shell = [&](const script_value& raw_v) -> script_value {
        return clone_shell_impl(clone_shell_impl, raw_v);
    };

    auto drain_clone_work = [&]() {
        std::vector<clone_map_task> ready_maps;
        while (!array_tasks.empty() || !instance_tasks.empty() || !pair_tasks.empty() ||
               !fn_tasks.empty() || !ref_tasks.empty() || !env_tasks.empty() || !map_tasks.empty()) {
            while (!array_tasks.empty() || !instance_tasks.empty() || !pair_tasks.empty() ||
                   !fn_tasks.empty() || !ref_tasks.empty() || !env_tasks.empty()) {
                if (!instance_tasks.empty()) {
                    clone_instance_task t = std::move(instance_tasks.back());
                    instance_tasks.pop_back();
                    for (uint32_t s = 0; s < static_cast<uint32_t>(t.src->flat_fields_.size()); ++s) {
                        if (script_value* cell = t.src->flat_fields_.present_cell(s)) {
                            uint32_t dst_slot = s;
                            if (t.src_cls && s < t.src_cls->slot_to_field_.size()) {
                                const uint64_t dfid = remap_sym(t.src_cls->slot_to_field_[s]);
                                const uint32_t mapped = t.dst_cls->field_slot(dfid);
                                if (mapped != class_definition::k_no_field_slot) { dst_slot = mapped; }
                            }
                            const class_instance* wi = nullptr;
                            const script_value::object_holder* wh = nullptr;
                            type_info* ws = nullptr;
                            if (inspect_weak_target(*cell, wi, wh, ws)) {
                                weak_fixup wf;
                                wf.kind = weak_fixup::kind_t::instance_slot;
                                wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws;
                                wf.dst_inst = t.dst; wf.dst_slot = dst_slot;
                                weak_fixups.push_back(std::move(wf));
                            }
                            t.dst->field_slot_write(dst_slot, clone_shell(*cell));
                        }
                    }
                    if (t.src->extras_ && t.src->extras_->native) {
                        t.dst->extras().native = clone_shell(*t.src->extras_->native);
                    }
                } else if (!pair_tasks.empty()) {
                    clone_pair_task t = std::move(pair_tasks.back());
                    pair_tasks.pop_back();
                    if (t.src_first && t.dst_pair) {
                        const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                        if (inspect_weak_target(*t.src_first, wi, wh, ws)) {
                            weak_fixup wf; wf.kind = weak_fixup::kind_t::pair_slot;
                            wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_pair = t.dst_pair; wf.pair_second = false;
                            weak_fixups.push_back(std::move(wf));
                        }
                        if (script_value* slot = detail::script_pair_slot(t.dst_pair.get(), false)) {
                            *slot = clone_shell(*t.src_first);
                        }
                    }
                    if (t.src_second && t.dst_pair) {
                        const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                        if (inspect_weak_target(*t.src_second, wi, wh, ws)) {
                            weak_fixup wf; wf.kind = weak_fixup::kind_t::pair_slot;
                            wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_pair = t.dst_pair; wf.pair_second = true;
                            weak_fixups.push_back(std::move(wf));
                        }
                        if (script_value* slot = detail::script_pair_slot(t.dst_pair.get(), true)) {
                            *slot = clone_shell(*t.src_second);
                        }
                    }
                } else if (!array_tasks.empty()) {
                    clone_array_task t = std::move(array_tasks.back());
                    array_tasks.pop_back();
                    if (t.src->inline_) {
                        const class_definition* src_cls = t.src->inline_class();
                        const size_t n = t.src->inline_count();
                        const uint32_t stride = t.src->inl_stride_;
                        auto cit = src_cls ? class_map.find(src_cls) : class_map.end();
                        class_definition* dst_cls = (cit != class_map.end() && cit->second) ? cit->second.get() : nullptr;
                        if (dst_cls && stride > 0) {
                            for (size_t i = 0; i < n; ++i) {
                                auto dst_inst = dst_cls->allocate_instance();
                                dst_inst->set_class_definition(dst_cls);
                                extra_instances.emplace_back(dst_cls, dst_inst);
                                const size_t base = i * stride;
                                for (uint32_t s = 0; s < stride && base + s < t.src->values_.size(); ++s) {
                                    uint32_t dst_slot = s;
                                    if (s < src_cls->slot_to_field_.size()) {
                                        const uint64_t dfid = remap_sym(src_cls->slot_to_field_[s]);
                                        const uint32_t mapped = dst_cls->field_slot(dfid);
                                        if (mapped != class_definition::k_no_field_slot) { dst_slot = mapped; }
                                    }
                                    const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                                    if (inspect_weak_target(t.src->values_[base + s], wi, wh, ws)) {
                                        weak_fixup wf; wf.kind = weak_fixup::kind_t::instance_slot;
                                        wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_inst = dst_inst; wf.dst_slot = dst_slot;
                                        weak_fixups.push_back(std::move(wf));
                                    }
                                    dst_inst->field_slot_write(dst_slot, clone_shell(t.src->values_[base + s]));
                                }
                                t.dst->push(script_value::make_class_object(*dst_cls, std::move(dst_inst), target.get()));
                            }
                        }
                    } else {
                        const size_t n = t.src->size();
                        for (size_t i = 0; i < n; ++i) {
                            script_value elem = t.src->get(i, const_cast<engine*>(this));
                            const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                            if (inspect_weak_target(elem, wi, wh, ws)) {
                                weak_fixup wf; wf.kind = weak_fixup::kind_t::array_elem;
                                wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_arr = t.dst; wf.index = i;
                                weak_fixups.push_back(std::move(wf));
                            }
                            t.dst->push(clone_shell(elem));
                        }
                    }
                } else if (!fn_tasks.empty()) {
                    clone_fn_task t = std::move(fn_tasks.back());
                    fn_tasks.pop_back();
                    remap_body_scope(t.src->closure_env);
                    if (t.src->converted()) {
                        std::shared_ptr<environment> cap_parent = t.dst->closure_env ? t.dst->closure_env : dst_global_env;
                        if (t.src->captures_this && !t.src->captured_this.is_null()) {
                            auto method_env = std::make_shared<environment>(std::move(cap_parent), dst_syms, clone_shell(t.src->captured_this));
                            method_env->bind_engine(target.get());
                            method_env->set_access_context(t.dst->access_class);
                            cap_parent = std::move(method_env);
                            t.dst->captures_this = false;
                            t.dst->captured_this = script_value(std::monostate{}, static_cast<engine*>(nullptr));
                        }
                        auto cap_env = std::make_shared<environment>(std::move(cap_parent), dst_syms);
                        cap_env->bind_engine(target.get());
                        if (!t.src->captures_this) { cap_env->set_access_context(t.dst->access_class); }
                        if (t.src->captures_storage.ids) {
                            const size_t n = (std::min)(t.src->captures_storage.size(), t.src->captures_storage.ids->size());
                            for (size_t i = 0; i < n; ++i) {
                                const uint64_t cid = remap_sym((*t.src->captures_storage.ids)[i]);
                                const script_value& src_cell = t.src->captures_storage.at(i);
                                const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                                if (inspect_weak_target(src_cell, wi, wh, ws)) {
                                    weak_fixup wf; wf.kind = weak_fixup::kind_t::env_cell;
                                    wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_env = cap_env.get(); wf.dst_id = cid;
                                    weak_fixups.push_back(std::move(wf));
                                }
                                cap_env->define(cid, clone_shell(src_cell));
                            }
                        }
                        t.dst->closure_env = std::move(cap_env);
                    } else if (t.src->captures_this && !t.src->captured_this.is_null()) {
                        t.dst->captured_this = clone_shell(t.src->captured_this);
                    }
                } else if (!ref_tasks.empty()) {
                    clone_ref_task t = std::move(ref_tasks.back());
                    ref_tasks.pop_back();
                    if (t.src && t.dst_cell && t.src->cell()) {
                        const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                        if (inspect_weak_target(*t.src->cell(), wi, wh, ws)) {
                            weak_fixup wf; wf.kind = weak_fixup::kind_t::raw_cell;
                            wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_cell = t.dst_cell;
                            weak_fixups.push_back(std::move(wf));
                        }
                        *t.dst_cell = clone_shell(*t.src->cell());
                    }
                } else if (!env_tasks.empty()) {
                    clone_env_task t = std::move(env_tasks.back());
                    env_tasks.pop_back();
                    const environment* src_env = t.src;
                    environment* dst_env = t.dst;
                    if (src_env->is_method_env()) { dst_env->rebind_method_this(clone_shell(src_env->get_this_object())); }
                    const bool is_global = (src_env == src_global_env.get());
                    struct env_entry { uint64_t name; const script_value* cell; script_value** shadowed; };   // shadowed: where the copy of a cell a later unit's declaration shadows goes
                    std::vector<env_entry> entries;
                    entries.reserve(src_env->local_ids_.size());
                    src_env->local_ids_.for_each([&](uint64_t src_nid, bool) {
                        if (auto* cell_ptr = src_env->flat_lookup_.find(src_nid)) {
                            entries.push_back({src_nid, *cell_ptr, nullptr});
                        }
                    });
                    decltype(environment::root_tables::versions) dst_versions;
                    if (src_env->root_ && !src_env->root_->versions.empty()) {
                        for (const auto& [src_nid, earlier] : src_env->root_->versions) {
                            auto& copies = dst_versions[remap_sym(src_nid)] = earlier;
                            for (auto& copy : copies) { entries.push_back({src_nid, std::exchange(copy.cell, nullptr), &copy.cell}); }
                        }
                        std::unordered_map<const script_value*, size_t> place;   // in the order of declaration, which the teardown reverses
                        for (size_t i = 0; i < src_env->storage_size(); ++i) { place.emplace(src_env->cell_at(i), i); }
                        const auto place_of = [&](const env_entry& entry) { const auto at = place.find(entry.cell); return at == place.end() ? SIZE_MAX : at->second; };
                        std::stable_sort(entries.begin(), entries.end(), [&](const env_entry& a, const env_entry& b) { return place_of(a) < place_of(b); });
                    }
                    for (const auto& [src_nid, src_cell, shadowed] : entries) {
                        if (!src_cell) { continue; }
                        if (shadowed) {
                            script_value* dst_cell = *shadowed = &dst_env->local_storage_.push_back(clone_shell(*src_cell));
                            const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                            if (inspect_weak_target(*src_cell, wi, wh, ws)) {
                                weak_fixup wf; wf.kind = weak_fixup::kind_t::raw_cell;
                                wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_cell = dst_cell;
                                weak_fixups.push_back(std::move(wf));
                            }
                            if (clone_is_const_cell(src_cell)) { target->clone_mark_const_cell(dst_cell); }
                            if (clone_is_function_cell(src_cell)) { target->clone_mark_function_cell(dst_cell); }
                            continue;
                        }
                        const uint64_t dst_nid = remap_sym(src_nid);
                        if (is_global) {
                            const std::string_view name = src_syms->get_string(src_nid);
                            const bool is_host_fn = clone_is_host_function(name);
                            const bool is_host_glob = clone_is_host_global(name);
                            if (is_host_fn && src_cell->is_function() && !src_cell->as_function().target<script_callable_thunk>()) {
                                if (dst_env->get_own_value_ptr(dst_nid)) { continue; }
                            }
                            if (is_host_glob && dst_env->get_own_value_ptr(dst_nid) &&
                                (src_cell->is_function() || src_cell->is_cpp_bound_primitive())) {
                                continue;
                            }
                            if (src_cell->is_function() && !src_cell->as_function().target<script_callable_thunk>() &&
                                !src_cell->as_function().target<script_method_dispatch>() &&
                                !src_cell->as_function().target<script_static_method_dispatch>() &&
                                !src_cell->as_function().target<bound_method_fn>()) {
                                if (dst_env->get_own_value_ptr(dst_nid)) { continue; }
                            }
                        }
                        const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                        if (inspect_weak_target(*src_cell, wi, wh, ws)) {
                            weak_fixup wf; wf.kind = weak_fixup::kind_t::env_cell;
                            wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_env = dst_env; wf.dst_id = dst_nid;
                            weak_fixups.push_back(std::move(wf));
                        }
                        script_value cloned_val = clone_shell(*src_cell);
                        if (dst_env->kept_names_ && held_scope(cloned_val) == dst_env) { cloned_val = environment::ended_scope_value(cloned_val); }   // no body runs in the clone
                        script_value* dst_cell = dst_env->get_own_value_ptr(dst_nid);
                        if (dst_cell) {
                            *dst_cell = std::move(cloned_val);
                        } else {
                            dst_env->define(dst_nid, std::move(cloned_val));
                            dst_cell = dst_env->get_own_value_ptr(dst_nid);
                        }
                        if (dst_cell) {
                            if (clone_is_const_cell(src_cell)) { target->clone_mark_const_cell(dst_cell); }
                            if (clone_is_function_cell(src_cell)) { target->clone_mark_function_cell(dst_cell); }
                        }
                    }
                    if (src_env->root_) {
                        auto& dr = dst_env->root_tables_mut();
                        dst_env->count_shared_cells(false);
                        for (const auto& [nid, u] : src_env->root_->unit_of) { dr.unit_of[remap_sym(nid)] = u; }
                        for (const auto& [nid, units] : src_env->root_->inline_cells) { dr.inline_cells[remap_sym(nid)] = units; }
                        dr.versions = std::move(dst_versions);
                        dst_env->count_shared_cells(true);
                        for (const auto& [nid, copies] : dr.versions) { dst_env->note_binding_moved(nid); }
                        for (const auto& [nid, f] : src_env->root_->extern_names) { dr.extern_names[remap_sym(nid)] = f; }
                        if (src_env->root_->viewed_scope) {
                            dr.viewed_scope = remap_env(src_env->root_->viewed_scope);
                            dr.viewed_namespace = src_env->root_->viewed_namespace ? remap_sym(src_env->root_->viewed_namespace) : 0;
                        }
                    }
                }
            }
            if (!map_tasks.empty()) {
                clone_map_task mt = std::move(map_tasks.back());
                map_tasks.pop_back();
                const size_t map_idx = ready_maps.size();
                for (size_t ei = 0; ei < mt.entries.size(); ++ei) {
                    auto& kv = mt.entries[ei];
                    const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
                    if (inspect_weak_target(kv.val, wi, wh, ws)) {
                        kv.weak_src_inst = wi; kv.weak_src_host = wh; kv.weak_stamp = ws;
                    }
                    kv.key = clone_shell(kv.key);
                    kv.val = clone_shell(kv.val);
                }
                ready_maps.push_back(std::move(mt));
                (void)map_idx;
            }
        }
        // Resolve weak_ptr values inside ready_maps before insertion
        for (auto& mt : ready_maps) {
            for (auto& kv : mt.entries) {
                if (kv.weak_src_inst) {
                    if (auto it = cloned_instances.find(kv.weak_src_inst); it != cloned_instances.end()) {
                        auto h = detail::strong_from_object<script_value::object_holder>(
                            static_cast<script_value::object_holder*>(it->second.get()));
                        kv.val = make_weak_value(weaker_ptr<script_value::object_holder>(h), kv.weak_stamp);
                    }
                } else if (kv.weak_src_host) {
                    if (auto it = cloned_host_objects.find(kv.weak_src_host); it != cloned_host_objects.end()) {
                        kv.val = make_weak_value(weaker_ptr<script_value::object_holder>(it->second), kv.weak_stamp);
                    }
                }
            }
        }
        for (size_t i = ready_maps.size(); i-- > 0;) {
            auto& mt = ready_maps[i];
            for (auto& kv : mt.entries) {
                mt.dst->emplace(std::move(kv.key), std::move(kv.val));
            }
            mt.dst->mark_enum_values(mt.enum_values);
        }
    };

    auto resolve_weak_fixups = [&]() {
        for (const auto& wf : weak_fixups) {
            strong_ptr<script_value::object_holder> dst_target;
            if (wf.src_inst) {
                if (auto it = cloned_instances.find(wf.src_inst); it != cloned_instances.end()) {
                    dst_target = detail::strong_from_object<script_value::object_holder>(
                        static_cast<script_value::object_holder*>(it->second.get()));
                }
            } else if (wf.src_host) {
                if (auto it = cloned_host_objects.find(wf.src_host); it != cloned_host_objects.end()) {
                    dst_target = it->second;
                }
            }
            if (!dst_target) { continue; }
            script_value patched = make_weak_value(weaker_ptr<script_value::object_holder>(dst_target), wf.stamp);
            switch (wf.kind) {
                case weak_fixup::kind_t::env_cell:
                    if (wf.dst_env) {
                        if (script_value* cell = wf.dst_env->get_own_value_ptr(wf.dst_id)) { *cell = std::move(patched); }
                    }
                    break;
                case weak_fixup::kind_t::instance_slot:
                    if (wf.dst_inst) { wf.dst_inst->field_slot_write(wf.dst_slot, std::move(patched)); }
                    break;
                case weak_fixup::kind_t::array_elem:
                    if (wf.dst_arr && wf.index < wf.dst_arr->size() && wf.dst_arr->kind_ == script_array::kind_t::hetero) {
                        wf.dst_arr->values_[wf.index] = std::move(patched);
                    }
                    break;
                case weak_fixup::kind_t::raw_cell:
                    if (wf.dst_cell) { *wf.dst_cell = std::move(patched); }
                    break;
                case weak_fixup::kind_t::static_field:
                    if (wf.dst_cls) {
                        auto it = wf.dst_cls->static_field_values_.find(wf.dst_id);
                        if (it != wf.dst_cls->static_field_values_.end()) { it->second = std::move(patched); }
                    }
                    break;
                case weak_fixup::kind_t::pair_slot:
                    if (wf.dst_pair) {
                        if (script_value* slot = detail::script_pair_slot(wf.dst_pair.get(), wf.pair_second)) {
                            *slot = std::move(patched);
                        }
                    }
                    break;
                default:
                    break;
            }
        }
        weak_fixups.clear();
    };

    auto clone_value = [&](const script_value& v) -> script_value {
        script_value res = clone_shell(v);
        drain_clone_work();
        return res;
    };

    // 6a. Install field order, placeholders, declared types, and flat field slots on ALL script classes first
    for (const auto& [src_sc, dst_sc] : script_class_pairs) {
        std::vector<uint64_t> f_order;
        f_order.reserve(src_sc->field_order_.size());
        for (uint64_t fid : src_sc->field_order_) { f_order.push_back(remap_sym(fid)); }
        dst_sc->set_field_order(std::move(f_order));

        dst_sc->bound_field_order_.clear();
        dst_sc->bound_field_order_.reserve(src_sc->bound_field_order_.size());
        for (uint64_t fid : src_sc->bound_field_order_) { dst_sc->bound_field_order_.push_back(remap_sym(fid)); }

        for (const auto& [fid, def_val] : src_sc->field_defaults_) {
            const uint64_t dfid = remap_sym(fid);
            dst_sc->add_field(dst_syms->get_string(dfid), script_value::make_null(target.get()));
        }
        std::unordered_map<uint64_t, type_info_ptr> decl_types;
        for (const auto& [fid, ti] : src_sc->field_declared_types_) {
            decl_types.emplace(remap_sym(fid), remap_type(ti.get()));
        }
        dst_sc->replace_field_declared_types(std::move(decl_types), false);

        std::unordered_set<uint64_t> accessor_ids;
        for (uint64_t aid : src_sc->field_accessor_ids_) { accessor_ids.insert(remap_sym(aid)); }
        dst_sc->set_field_accessor_ids(std::move(accessor_ids));

        for (uint64_t sfid : src_sc->static_fields_) { dst_sc->static_fields_.insert(remap_sym(sfid)); }
        for (uint64_t csid : src_sc->const_statics_) { dst_sc->const_statics_.insert(remap_sym(csid)); }
        for (const auto& [sfid, ti] : src_sc->static_declared_types_) {
            dst_sc->static_declared_types_.emplace(remap_sym(sfid), remap_type(ti.get()));
        }
        std::unordered_map<uint64_t, access_level> nonpub;
        for (const auto& [mid, acc] : src_sc->nonpublic_members_) { nonpub.emplace(remap_sym(mid), acc); }
        dst_sc->set_nonpublic_members(std::move(nonpub));
    }
    for (const auto& [src_sc, dst_sc] : script_class_pairs) {
        dst_sc->ensure_field_slots();
    }

    // 6b. Populate constructors, destructor, methods, and initializers BEFORE cloning any instances or defaults
    // (so every script class has its destructor & rollback hook mask ready before allocate_instance() runs!)
    for (const auto& [src_sc, dst_sc] : script_class_pairs) {
        for (const auto& [fid, init_expr] : src_sc->field_initializer_asts_) {
            dst_sc->add_field_initializer_ast(remap_sym(fid), remap_expr(init_expr));
        }
        for (const auto& ctor_ast : src_sc->constructor_asts_) {
            if (auto cc = remap_function_decl_mut(ctor_ast)) {
                const unit_stamp saved_unit = ctor_ast->unit;
                dst_sc->add_constructor_from_ast(cc);
                cc->unit = saved_unit;
            }
        }
        std::vector<const function_decl*> priv_ctors;
        for (const function_decl* pc : src_sc->private_ctors_) {
            auto it = ctx.ast_raw_map.find(pc);
            if (it != ctx.ast_raw_map.end()) { priv_ctors.push_back(static_cast<const function_decl*>(it->second)); }
        }
        dst_sc->set_private_constructors(std::move(priv_ctors));

        for (const auto& [mid, overloads] : src_sc->method_overloads_) {
            const uint64_t dmid = remap_sym(mid);
            const std::string_view mname = dst_syms->get_string(dmid);
            std::shared_ptr<environment> def_env = dst_global_env;
            auto mit = src_sc->methods_.find(mid);
            if (mit != src_sc->methods_.end() && mit->second.is_function()) {
                if (const auto* smd = mit->second.as_function().target<script_method_dispatch>()) {
                    if (smd->definition_env) { def_env = remap_env(smd->definition_env); }
                }
            }
            for (const auto& fdecl : overloads) {
                if (auto cf = remap_function_decl_mut(fdecl)) {
                    const unit_stamp saved_unit = fdecl->unit;
                    dst_sc->method_asts_[dmid] = cf;
                    dst_sc->add_script_method(mname, cf, def_env);
                    cf->unit = saved_unit;
                }
            }
        }
        if (src_sc->destructor_ast_) {
            if (auto cd = remap_function_decl_mut(src_sc->destructor_ast_)) {
                const unit_stamp saved_unit = src_sc->destructor_ast_->unit;
                std::shared_ptr<environment> def_env = dst_global_env;
                const uint64_t dtor_id = src_sc->destructor_id(*const_cast<engine*>(this));
                auto mit = src_sc->methods_.find(dtor_id);
                if (mit != src_sc->methods_.end() && mit->second.is_function()) {
                    if (const auto* smd = mit->second.as_function().target<script_method_dispatch>()) {
                        if (smd->definition_env) { def_env = remap_env(smd->definition_env); }
                    }
                }
                dst_sc->destructor_ast_ = cd;
                if (!dst_sc->has_method(dst_sc->destructor_id(*target))) {
                    dst_sc->add_destructor_from_ast(cd, def_env);
                }
                cd->unit = saved_unit;
            }
        }
        for (const auto& [mid, meta] : src_sc->method_metadata_) {
            dst_sc->method_metadata_[remap_sym(mid)] = meta;
        }
        for (const auto& [mid, overloads] : src_sc->static_method_overloads_) {
            const uint64_t dmid = remap_sym(mid);
            const std::string_view mname = dst_syms->get_string(dmid);
            std::shared_ptr<environment> def_env = dst_global_env;
            auto mit = src_sc->static_methods_.find(mid);
            if (mit != src_sc->static_methods_.end() && mit->second.is_function()) {
                if (const auto* ssmd = mit->second.as_function().target<script_static_method_dispatch>()) {
                    if (ssmd->definition_env) { def_env = remap_env(ssmd->definition_env); }
                }
            }
            for (const auto& fdecl : overloads) {
                if (auto cf = remap_function_decl_mut(fdecl)) {
                    const unit_stamp saved_unit = fdecl->unit;
                    dst_sc->add_static_script_method(mname, cf, def_env);
                    cf->unit = saved_unit;
                }
            }
        }
        for (const auto& [gid, gvec] : src_sc->generic_method_instances_) {
            const uint64_t dgid = remap_sym(gid);
            for (const auto& ginst : gvec) {
                class_definition::generic_method_instance copy;
                copy.ast = remap_function_decl_mut(ginst.ast);
                if (copy.ast && ginst.ast) { copy.ast->unit = ginst.ast->unit; }
                copy.env = remap_env(ginst.env);
                copy.access = ginst.access;
                if (copy.ast) { dst_sc->hold_generic_method_instance(dgid, std::move(copy)); }
            }
        }
    }

    for (const auto& [src_sc, dst_sc] : script_class_pairs) { detail::restamp_super_calls(*dst_sc); }   // the copied code carries no stamp

    // 6c. Clone field defaults and class static fields (after all destructors/methods are installed)
    for (const auto& [src_sc, dst_sc] : script_class_pairs) {
        for (const auto& [fid, def_val] : src_sc->field_defaults_) {
            const uint64_t dfid = remap_sym(fid);
            dst_sc->add_field(dst_syms->get_string(dfid), clone_value(def_val));
        }
        for (const auto& [sfid, sval] : src_sc->static_field_values_) {
            const uint64_t dsfid = remap_sym(sfid);
            const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
            if (inspect_weak_target(sval, wi, wh, ws)) {
                weak_fixup wf; wf.kind = weak_fixup::kind_t::static_field;
                wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_cls = dst_sc.get(); wf.dst_id = dsfid;
                weak_fixups.push_back(std::move(wf));
            }
            dst_sc->static_field_values_.insert_or_assign(dsfid, clone_shell(sval));
        }
    }

    // 7. Populate global_environment_, namespace scopes, static locals, and closure environments iteratively
    queue_env_cells(src_global_env.get(), dst_global_env.get());
    for (const auto& [src_ns_id, src_ns] : src_namespaces) {
        if (!src_ns || !src_ns->scope) { continue; }
        auto& dst_ns = ns_map[src_ns.get()];
        if (dst_ns && dst_ns->scope) {
            queue_env_cells(src_ns->scope.get(), dst_ns->scope.get());
        }
    }
    for (const auto& [src_cell, dst_cell] : ctx.static_local_cells) {
        if (src_cell && dst_cell && !src_cell->is_null()) {
            const class_instance* wi = nullptr; const script_value::object_holder* wh = nullptr; type_info* ws = nullptr;
            if (inspect_weak_target(*src_cell, wi, wh, ws)) {
                weak_fixup wf; wf.kind = weak_fixup::kind_t::raw_cell;
                wf.src_inst = wi; wf.src_host = wh; wf.stamp = ws; wf.dst_cell = dst_cell;
                weak_fixups.push_back(std::move(wf));
            }
            *dst_cell = clone_shell(*src_cell);
        }
    }
    drain_clone_work();
    resolve_weak_fixups();

    // C6: Register cloned instances in exact source class registry order (preserving reflect::instances & teardown order)
    for (const auto& [src_cls, dst_cls] : class_map) {
        if (!src_cls || !dst_cls) { continue; }
        for (class_instance* cur = src_cls->registry_head(); cur; cur = cur->registry_next()) {
            auto it = cloned_instances.find(cur);
            if (it == cloned_instances.end() || !it->second || it->second->is_registered()) { continue; }
            if (detail::control_block_base* cb = detail::cb_from_object(it->second.get())) {
                if (uint64_t* b = detail::object_block::birth(cb)) {
                    *b = ++target->destructor_instance_births_;
                }
            }
            dst_cls->register_live_instance(it->second.get());
        }
    }
    for (const auto& [dst_cls, dst_inst] : extra_instances) {
        if (dst_cls && dst_inst && !dst_inst->is_registered()) {
            dst_cls->register_live_instance(dst_inst.get());
        }
    }
    for (const auto& [src_inst, dst_inst] : cloned_instances) {
        if (dst_inst && !dst_inst->is_registered()) {
            if (class_definition* dst_cls = dst_inst->get_class_definition()) {
                dst_cls->register_live_instance(dst_inst.get());
            }
        }
    }
    for (const auto& [src_ns_id, src_ns] : src_namespaces) {
        if (!src_ns || !src_ns->scope) { continue; }
        const uint64_t dst_ns_id = remap_sym(src_ns_id);
        auto& dst_ns = ns_map[src_ns.get()];
        if (dst_ns && dst_ns->scope) {
            for (const auto& [u, src_vw] : src_ns->views) {
                auto vit = dst_ns->views.find(u);
                if (!src_vw.env || vit == dst_ns->views.end() || !vit->second.env) { continue; }
                environment* dst_view = vit->second.env.get();
                dst_view->view_namespace(dst_ns->scope, dst_ns_id);
                src_vw.env->local_ids_.for_each([&](uint64_t src_nid, bool) {
                    const uint64_t dst_nid = remap_sym(src_nid);
                    auto* src_cell_ptr = src_vw.env->flat_lookup_.find(src_nid);
                    if (!src_cell_ptr || !*src_cell_ptr) {
                        dst_view->alias(dst_nid, nullptr);
                    } else if (script_value* scoped = dst_ns->scope->get_own_value_ptr(dst_nid)) {
                        dst_view->alias(dst_nid, scoped);
                    } else if (auto hv = dst_ns->variables.map_.find(dst_nid); hv != dst_ns->variables.map_.end()) {
                        dst_view->alias(dst_nid, &hv->second);
                    } else {
                        dst_view->define(dst_nid, clone_value(**src_cell_ptr));
                    }
                });
            }
        }
    }

    clone_finish_target(*target);
    return target;
}

} // namespace jai
