// Part of the engine's closure, which includes it after the engine class: a translation unit that names it first is sent there
#if !defined(__JAISCRIPT_CORE_ENGINE_HPP__)
#include <jaiscript/core/engine.hpp>
#elif !defined(__JAISCRIPT_DETAIL_ENGINE_ACCESS_HPP__)
#define __JAISCRIPT_DETAIL_ENGINE_ACCESS_HPP__

// The library's door to the engine members that are not host API (the public members are what the site documents):
// forced-inline forwarders (by-value class parameters forwarded perfectly), so a call through one compiles to the member call
// itself; plain inline left some out of line where the optimizer's budget runs out.

#include <jaiscript/detail/source_loading.hpp>

namespace jai::detail {

    // Type-erased undo record for named script signal connections made inside an active sandbox
    // (one plain struct + static function pointer: zero std::function, zero overhead on signal_state).
    struct sandbox_signal_undo {
        using undo_fn_t = void (*)(const std::shared_ptr<void>&, const std::string&,
                                   const std::weak_ptr<void>&, const std::shared_ptr<void>&) noexcept;
        using reconnect_fn_t = void (*)(const std::shared_ptr<void>&, const std::string&,
                                        const script_value&, bool) noexcept;
        std::weak_ptr<void> state;
        std::string id;
        std::weak_ptr<void> added;
        std::shared_ptr<void> replaced;
        undo_fn_t undo = nullptr;
        script_function_node* replaced_fn_node = nullptr;
        type_info* replaced_fn_stamp = nullptr;
        bool replaced_is_source = false;
        reconnect_fn_t reconnect_script = nullptr;
    };

    struct engine_access {
        using run_pin = engine::run_pin;
        using host_direct_row = engine::host_direct_row;
        using debug_execution_scope = engine::debug_execution_scope;
        using host_entry_body = engine::host_entry_body;
        using overload_dispatch = engine::overload_dispatch;
        using host_written_overload = engine::host_written_overload;
        using map_key_ids = engine::map_key_ids;
        using construction_access_waiver = engine::construction_access_waiver;
        using load_session = engine::load_session;
        using load_rule = engine::load_rule;
        using load_callout = engine::load_callout;
        using load_field = engine::load_field;
        template<typename F> JAI_FORCEINLINE static script_function guard_function(engine& a_engine, F&& function, const permission_set& required) { return a_engine.guard_function(std::forward<F>(function), required); }
        JAI_FORCEINLINE static script_value execute_include_source(engine& a_engine, const std::string& resolved_path, const loaded_source& content, std::string_view scope, environment& in, std::string_view written, const include_names& around) { return a_engine.execute_include_source(resolved_path, content, scope, in, written, around); }
        JAI_FORCEINLINE static loaded_source read_include_file(engine& a_engine, const std::string& resolved_path) { return a_engine.read_include_file(resolved_path); }
        JAI_FORCEINLINE static loaded_source load_source(engine& a_engine, const std::string& path, source_mode mode) { return a_engine.load_source(path, mode); }
        JAI_FORCEINLINE static bool stamp_source(const engine& a_engine, const std::string& path, uint64_t& mtime, uint64_t& size) { return a_engine.stamp_source(path, mtime, size); }
        JAI_FORCEINLINE static bool stamps_stand(const engine& a_engine, const std::vector<source_stamp>& stamps) { return a_engine.stamps_stand(stamps); }
        JAI_FORCEINLINE static load_collector* load_report_collector(const engine& a_engine) noexcept { return a_engine.load_report_collector(); }
        static void normalize(engine& a_engine, bool on) { a_engine.normalize(on); }
        static bool normalize(const engine& a_engine) { return a_engine.normalize(); }
        static std::string vm_layout(const engine& a_engine) { return a_engine.vm_layout(); }
        static std::string leaf_exits(const engine& a_engine) { return a_engine.leaf_exits(); }
        JAI_FORCEINLINE static checked_result<script_value> sleep_builtin(engine& a_engine, const script_value& seconds) { return a_engine.sleep_builtin(seconds); }
        JAI_FORCEINLINE static bool sleep_callee(const engine& a_engine, const void* function) noexcept { return a_engine.sleep_callee(function); }
        JAI_FORCEINLINE static void add_format_literal(engine& a_engine, std::string_view name, script_function literal, engine::host_direct_invoke invoke, const void* target) { return a_engine.add_format_literal(name, std::move(literal), invoke, target); }
        using format_literal_row = engine::format_literal_row;
        JAI_FORCEINLINE static const engine::format_literal_row* format_literal_for(const engine& a_engine, const void* function) noexcept { return a_engine.format_literal_for(function); }
        JAI_FORCEINLINE static void pin_run(engine& a_engine) noexcept { return a_engine.pin_run(); }
        JAI_FORCEINLINE static void unpin_run(engine& a_engine) noexcept { return a_engine.unpin_run(); }
        JAI_FORCEINLINE static int* active_run_pins(const engine& a_engine) noexcept { return a_engine.active_run_pins(); }
        JAI_FORCEINLINE static void active_run_pins(engine& a_engine, int* pins) noexcept { return a_engine.active_run_pins(pins); }
        JAI_FORCEINLINE static void debug_sync_point(engine& a_engine) { return a_engine.debug_sync_point(); }
        JAI_FORCEINLINE static const debug::controller* constructed_debugger(const engine& a_engine) noexcept { return a_engine.constructed_debugger(); }
        static std::vector<std::string> classes_awaiting_base(const engine& a_engine, std::type_index base) { return a_engine.classes_awaiting_base(base); }
        JAI_FORCEINLINE static detail::run_registry& run_registry(engine& a_engine) { return a_engine.run_registry(); }
        JAI_FORCEINLINE static void swap_run_entry_state(engine& a_engine, detail::run_entry_state& state) noexcept { return a_engine.swap_run_entry_state(state); }
        JAI_FORCEINLINE static uint64_t aggregate_lowered_locals(const engine& a_engine) { return a_engine.aggregate_lowered_locals(); }
        JAI_FORCEINLINE static uint64_t aggregate_lowered_sites(const engine& a_engine) { return a_engine.aggregate_lowered_sites(); }
        JAI_FORCEINLINE static cell_counters cells_counters(const engine& a_engine) { return a_engine.cells_counters(); }
#ifdef JAISCRIPT_VM_COVERAGE
        template<typename Tables> JAI_FORCEINLINE static void vm_coverage_adopt(engine& a_engine, Tables&& tables) { return a_engine.vm_coverage_adopt(std::forward<Tables>(tables)); }
        JAI_FORCEINLINE static std::string vm_coverage_rows(const engine& a_engine) { return a_engine.vm_coverage_rows(); }
#endif
        JAI_FORCEINLINE static void profile_every_poll(engine& a_engine, bool on) { a_engine.profile_every_poll(on); }
        JAI_FORCEINLINE static void profile_interval_ns(engine& a_engine, int64_t nanoseconds) { a_engine.profile_interval_ns(nanoseconds); }
        JAI_FORCEINLINE static uint64_t profile_generation(const engine& a_engine) { return a_engine.profile_generation(); }
        JAI_FORCEINLINE static void profile_worker(engine& a_engine, execution_backend& worker, std::shared_ptr<detail::profile_state>& state, uint64_t& generation,
                                                   const std::vector<detail::profile_frame_key>& path) {
            a_engine.profile_worker(worker, state, generation, path);
        }
        JAI_FORCEINLINE static void profile_region_done(engine& a_engine, int64_t region_ns, int64_t join_ns, const std::vector<detail::profile_frame_key>& path) {
            a_engine.profile_region_done(region_ns, join_ns, path);
        }
        JAI_FORCEINLINE static const script_value& profile_inert_section(const engine& a_engine) { return a_engine.profile_inert_section(); }
        JAI_FORCEINLINE static void profile_inert_section(engine& a_engine, script_value section) { a_engine.profile_inert_section(std::move(section)); }
        JAI_FORCEINLINE static detail::profile_section_methods& profile_section_methods(const engine& a_engine) { return a_engine.profile_section_methods(); }
        JAI_FORCEINLINE static parallel_mark host_function_mark(const engine& a_engine, const std::string& name) { return a_engine.host_function_mark(name); }
        JAI_FORCEINLINE static bool strict_parallel(const engine& a_engine) noexcept { return a_engine.strict_parallel_; }
        JAI_FORCEINLINE static parallel_mark settled_mark(const engine& a_engine, parallel_mark mark) { return a_engine.settled_mark(mark); }
        JAI_FORCEINLINE static void forget_parallel_admissions(engine& a_engine) { a_engine.forget_parallel_admissions(); }
        JAI_FORCEINLINE static void refuse_in_strict_region(const engine& a_engine, std::string_view callback) { a_engine.refuse_in_strict_region(callback); }
        JAI_FORCEINLINE static bool host_function_registered(const engine& a_engine, const std::string& name) { return a_engine.host_function_registered(name); }
        JAI_FORCEINLINE static std::vector<std::string> host_function_names(const engine& a_engine) { return a_engine.host_function_names(); }
        JAI_FORCEINLINE static void serial_function(engine& a_engine, const std::string& name) { a_engine.serial_function(name); }
        JAI_FORCEINLINE static void serial_namespace(engine& a_engine, const std::string& space) { a_engine.serial_namespace(space); }
        JAI_FORCEINLINE static void library_class(engine& a_engine, const std::string& name) { a_engine.library_class(name); }
        JAI_FORCEINLINE static bool is_library_class(const engine& a_engine, const std::string& name) { return a_engine.is_library_class(name); }
        JAI_FORCEINLINE static bool host_global_registered(const engine& a_engine, const std::string& name) { return a_engine.host_global_registered(name); }
        JAI_FORCEINLINE static uint64_t host_function_writeback(const engine& a_engine, const std::string& name) { return a_engine.host_function_writeback(name); }
        JAI_FORCEINLINE static uint64_t host_written_arguments(const engine& a_engine, const std::vector<host_written_overload>& overloads, const std::vector<script_value_type>& kinds) { return a_engine.host_written_arguments(overloads, kinds); }
        JAI_FORCEINLINE static uint32_t parallel_region_serial(const engine& a_engine) { return a_engine.parallel_region_serial(); }
        JAI_FORCEINLINE static bool host_function_result(const engine& a_engine, const std::string& name, script_value_type& out, const type_info** object = nullptr, size_t arity = SIZE_MAX) { return a_engine.host_function_result(name, out, object, arity); }
        JAI_FORCEINLINE static void register_host_object_result(engine& a_engine, const std::string& name, size_t arity, type_info_ptr ti) { a_engine.register_host_object_result(name, arity, std::move(ti)); }
        JAI_FORCEINLINE static void set_local_only_type(engine& a_engine, type_info* ti) noexcept { a_engine.set_local_only_type(ti); }
        JAI_FORCEINLINE static const type_info* local_only_type(const engine& a_engine) noexcept { return a_engine.local_only_type(); }
        JAI_FORCEINLINE static bool is_rollback_hook_id(const engine& a_engine, uint64_t id) noexcept { return a_engine.is_rollback_hook_id(id); }
        JAI_FORCEINLINE static bool has_rollback_hooks(const engine& a_engine) noexcept { return a_engine.has_rollback_hooks(); }
        JAI_FORCEINLINE static void note_rollback_hook(engine& a_engine, std::string_view name, uint64_t name_id) noexcept { a_engine.note_rollback_hook(name, name_id); }
        JAI_FORCEINLINE static void rollback_hook_ids(const engine& a_engine, uint64_t& destroy_id, uint64_t& create_id, uint64_t& update_id) noexcept { a_engine.rollback_hook_ids(destroy_id, create_id, update_id); }
        JAI_FORCEINLINE static void register_variadic(engine& a_engine, const std::string& name, script_function func, script_value_type result) { a_engine.register_variadic(name, std::move(func), {result, parallel_mark::unmarked, {}}); }
        JAI_FORCEINLINE static std::vector<std::pair<size_t, const std::string*>> constant_argument_indexes(const engine& a_engine, const std::string& callable) { return a_engine.constant_argument_indexes(callable); }
        JAI_FORCEINLINE static bool has_constant_arguments(const engine& a_engine) { return a_engine.has_constant_arguments(); }
        JAI_FORCEINLINE static const std::unordered_map<std::string, std::vector<std::string>>& constant_texts_by_name(const engine& a_engine) { return a_engine.constant_texts_by_name(); }
        JAI_FORCEINLINE static const std::vector<std::shared_ptr<const generic_definition>>* find_generics(const engine& a_engine, const std::string& a_qualified) { return a_engine.find_generics(a_qualified); }
        JAI_FORCEINLINE static bool generic_instance(const engine& a_engine, const std::string& a_name, std::string& a_generic, std::vector<type_info_ptr>& a_arguments) { return a_engine.generic_instance(a_name, a_generic, a_arguments); }
        JAI_FORCEINLINE static std::vector<declaration_ptr> carried_declarations(const engine& a_engine, const std::vector<declaration_ptr>& a_declarations) { return a_engine.carried_declarations(a_declarations); }
        JAI_FORCEINLINE static bool declares_generics(const engine& a_engine) { return a_engine.declares_generics(); }
        JAI_FORCEINLINE static bool names_generic_method(const engine& a_engine, const std::string& a_name) { return a_engine.names_generic_method(a_name); }
        JAI_FORCEINLINE static std::string less_than_answers(engine& a_engine, const std::vector<declaration_ptr>& a_declarations, const std::vector<std::string>& a_queries) { return a_engine.less_than_answers(a_declarations, a_queries); }
        JAI_FORCEINLINE static bool type_argument_method(const engine& a_engine, const std::string& a_name) { return a_engine.type_argument_method(a_name); }
        JAI_FORCEINLINE static check_report check_expanding(engine& a_engine, std::vector<declaration_ptr>& a_declarations, check_options a_options, const std::vector<std::string>* a_extra = nullptr) { return a_engine.check_expanding(a_declarations, std::move(a_options), a_extra); }
        JAI_FORCEINLINE static void register_generics(engine& a_engine, const std::vector<declaration_ptr>& a_declarations, const std::string& a_file) { a_engine.register_generics(a_declarations, a_file); }
        JAI_FORCEINLINE static void forget_generics(engine& a_engine) { a_engine.forget_generics(); }
        JAI_FORCEINLINE static detail::execution_limits& execution_limits(engine& a_engine) noexcept { return a_engine.execution_limits(); }
        JAI_FORCEINLINE static bool in_sandbox(const engine& a_engine) noexcept { return a_engine.in_sandbox(); }
        JAI_FORCEINLINE static bool suppress_script_destructors(const engine& a_engine) noexcept { return a_engine.suppress_script_destructors(); }
        JAI_FORCEINLINE static bool is_script_executing(const engine& a_engine) noexcept { return a_engine.is_script_executing(); }
        JAI_FORCEINLINE static void sandbox_register_signal_undo(engine& a_engine, detail::sandbox_signal_undo undo) { a_engine.sandbox_register_signal_undo(std::move(undo)); }
        JAI_FORCEINLINE static bool sandbox_extract_weak_signal_fn(const script_value& cb, detail::sandbox_signal_undo& undo) noexcept { return engine::sandbox_extract_weak_signal_fn(cb, undo); }
        JAI_FORCEINLINE static void sandbox_note_run_created(engine& a_engine, detail::run_record* run) noexcept { a_engine.sandbox_note_run_created(run); }
        JAI_FORCEINLINE static void sandbox_note_run_destroyed(engine& a_engine, detail::run_record* run) noexcept { a_engine.sandbox_note_run_destroyed(run); }
        JAI_FORCEINLINE static void set_class_clone_function(engine& a_engine, class_definition* cls, std::function<std::shared_ptr<void>(const void*, engine*)> fn) { a_engine.set_class_clone_function(cls, std::move(fn)); }
        JAI_FORCEINLINE static bool has_class_clone_function(const engine& a_engine, const class_definition* cls) noexcept { return a_engine.has_class_clone_function(cls); }
        JAI_FORCEINLINE static std::shared_ptr<void> invoke_class_clone_function(const engine& a_engine, const class_definition* cls, const void* original, engine* target_eng) { return a_engine.invoke_class_clone_function(cls, original, target_eng); }
        JAI_FORCEINLINE static void erase_class_clone_function(engine& a_engine, const class_definition* cls) noexcept { a_engine.erase_class_clone_function(cls); }
        JAI_FORCEINLINE static void sandbox_rollback_checked(engine& a_engine, uint64_t id) { a_engine.sandbox_rollback_checked(id); }
        JAI_FORCEINLINE static uint64_t sandbox_scope_id(const snapshot_scope& s) noexcept { return s.id(); }
        JAI_FORCEINLINE static engine* sandbox_scope_engine(const snapshot_scope& s) noexcept { return s.raw_engine(); }
        JAI_FORCEINLINE static bool sandbox_scope_engine_alive(const snapshot_scope& s) noexcept { return s.engine_alive(); }
        JAI_FORCEINLINE static void sandbox_scope_disarm_local(snapshot_scope& s) noexcept { s.disarm_local(); }
        JAI_FORCEINLINE static size_t hot_reload_field_migrations(const engine& a_engine) { return a_engine.hot_reload_field_migrations(); }
        JAI_FORCEINLINE static void count_hot_reload_field_migration(engine& a_engine) { return a_engine.count_hot_reload_field_migration(); }
        JAI_FORCEINLINE static std::pair<size_t, std::vector<field_migration_report>> hot_reload_record(const engine& a_engine) { return a_engine.hot_reload_record(); }
        JAI_FORCEINLINE static void restore_hot_reload_record(engine& a_engine, std::pair<size_t, std::vector<field_migration_report>>&& a_record) { a_engine.restore_hot_reload_record(std::move(a_record)); }
        JAI_FORCEINLINE static uint64_t trace_leaf_frame_reads(const engine& a_engine) { return a_engine.trace_leaf_frame_reads(); }
        JAI_FORCEINLINE static void count_trace_leaf_frame_reads(engine& a_engine, uint64_t frames) { return a_engine.count_trace_leaf_frame_reads(frames); }
        JAI_FORCEINLINE static void record_field_migration(engine& a_engine, std::string_view class_name, uint64_t field_id, field_migration_outcome outcome, const script_value* before, const script_value* after) { return a_engine.record_field_migration(class_name, field_id, outcome, before, after); }
        JAI_FORCEINLINE static std::mutex& parallel_compile_mutex(engine& a_engine) { return a_engine.parallel_compile_mutex(); }
        JAI_FORCEINLINE static const std::vector<size_t>& last_parallel_chunk_bounds(const engine& a_engine) { return a_engine.last_parallel_chunk_bounds(); }
        JAI_FORCEINLINE static const std::vector<std::pair<uint64_t, detail::parallel_capture_kind>>& last_parallel_captures(const engine& a_engine) { return a_engine.last_parallel_captures(); }
        JAI_FORCEINLINE static detail::parallel_engine_state& parallel_state(engine& a_engine) { return a_engine.parallel_state(); }
        JAI_FORCEINLINE static script_value make_parallel_host_function_copy(engine& a_engine, const std::string& name) { return a_engine.make_parallel_host_function_copy(name); }
        JAI_FORCEINLINE static size_t interned_type_count(const engine& a_engine) { return a_engine.interned_type_count(); }
        JAI_FORCEINLINE static bool host_result_binding(const engine& a_engine, uint64_t symbol, const void* function, script_value_type& out) { return a_engine.host_result_binding(symbol, function, out); }
        JAI_FORCEINLINE static const host_direct_row* host_direct_for(const engine& a_engine, const void* identity) { return a_engine.host_direct_for(identity); }
        JAI_FORCEINLINE static const uint64_t* host_direct_generation(const engine& a_engine) { return a_engine.host_direct_generation(); }
        JAI_FORCEINLINE static std::string current_source_file(const engine& a_engine) { return a_engine.current_source_file(); }
        JAI_FORCEINLINE static std::string root_source_file(const engine& a_engine) { return a_engine.root_source_file(); }
        JAI_FORCEINLINE static void note_host_entry(engine& a_engine) { return a_engine.note_host_entry(); }
        JAI_FORCEINLINE static uint64_t host_entry_generation(const engine& a_engine) noexcept { return a_engine.host_entry_generation(); }
        JAI_FORCEINLINE static bool debug_enter_execution(engine& a_engine) noexcept { return a_engine.debug_enter_execution(); }
        JAI_FORCEINLINE static void debug_leave_execution(engine& a_engine) noexcept { return a_engine.debug_leave_execution(); }
        JAI_FORCEINLINE static bool debug_releases_here(const engine& a_engine) noexcept { return a_engine.debug_releases_here(); }
        JAI_FORCEINLINE static bool unit_rerun(const engine& a_engine, unit_stamp unit) { return a_engine.unit_rerun(unit); }
        JAI_FORCEINLINE static void note_execute_elapsed_use(engine& a_engine) { return a_engine.note_execute_elapsed_use(); }
        template<typename Data> JAI_FORCEINLINE static script_value make_value_object(engine& a_engine, Data&& data) { return a_engine.make_value_object(std::forward<Data>(data)); }
        template<typename Data> JAI_FORCEINLINE static script_value make_handle(engine& a_engine, Data&& data) { return a_engine.make_handle(std::forward<Data>(data)); }
        template<typename V> JAI_FORCEINLINE static script_value marked_shared_handle(engine& a_engine, V&& object) { return a_engine.marked_shared_handle(std::forward<V>(object)); }
        JAI_FORCEINLINE static void prewarm_handle_type(engine& a_engine, const class_definition& def) { return a_engine.prewarm_handle_type(def); }
        JAI_FORCEINLINE static bool owns_value(const engine& a_engine, const script_value& value) noexcept { return a_engine.owns_value(value); }
        JAI_FORCEINLINE static script_value import_value(engine& a_engine, const script_value& value) { return a_engine.import_value(value); }
        JAI_FORCEINLINE static script_value make_empty_weak_ptr(engine& a_engine, type_info_ptr weak_ptr_type) { return a_engine.make_empty_weak_ptr(weak_ptr_type); }
        JAI_FORCEINLINE static std::unordered_set<std::string> get_registered_template_types(const engine& a_engine) { return a_engine.get_registered_template_types(); }
        JAI_FORCEINLINE static bool is_template_type(const engine& a_engine, const std::string& a_base) { return a_engine.is_template_type(a_base); }
        JAI_FORCEINLINE static std::shared_ptr<class_definition> get_class_definition(const engine& a_engine, const std::string& name) { return a_engine.get_class_definition(name); }
        JAI_FORCEINLINE static std::shared_ptr<class_definition> get_class_definition(const engine& a_engine, uint64_t type_id) { return a_engine.get_class_definition(type_id); }
        JAI_FORCEINLINE static class_definition* registered_class(const engine& a_engine, uint64_t type_id) { return a_engine.registered_class(type_id); }
        // null for a null engine: a test of the engine in a conditional expression keeps MSVC from inlining a forwarder whose result has a destructor
        JAI_FORCEINLINE static std::shared_ptr<class_definition> get_class_definition(const engine* a_engine, const std::string& name) { if (a_engine) { return a_engine->get_class_definition(name); } return nullptr; }
        JAI_FORCEINLINE static std::shared_ptr<class_definition> get_class_definition(const engine* a_engine, uint64_t type_id) { if (a_engine) { return a_engine->get_class_definition(type_id); } return nullptr; }
        template<typename T> JAI_FORCEINLINE static std::string get_registered_name(const engine& a_engine) { return a_engine.get_registered_name<T>(); }
        JAI_FORCEINLINE static conversions::conversion_manager get_conversion_manager(engine& a_engine) { return a_engine.get_conversion_manager(); }
        JAI_FORCEINLINE static void add_standard_conversions(engine& a_engine) { return a_engine.add_standard_conversions(); }
        template<typename T> JAI_FORCEINLINE static void add_bound_array_conversion(engine& a_engine) { return a_engine.add_bound_array_conversion<T>(); }
        template<typename K, typename V> JAI_FORCEINLINE static void add_bound_map_conversion(engine& a_engine) { return a_engine.add_bound_map_conversion<K, V>(); }
        JAI_FORCEINLINE static void mark_const_cell(engine& a_engine, const script_value* cell, bool is_const) { return a_engine.mark_const_cell(cell, is_const); }
        JAI_FORCEINLINE static bool const_cell(const engine& a_engine, const script_value* cell) { return a_engine.const_cell(cell); }
        JAI_FORCEINLINE static void mark_function_cell(engine& a_engine, const script_value* cell, bool is_function) { return a_engine.mark_function_cell(cell, is_function); }
        JAI_FORCEINLINE static bool function_cell(const engine& a_engine, const script_value* cell) { return a_engine.function_cell(cell); }
        JAI_FORCEINLINE static const uint64_t* const_epoch_counter(const engine& a_engine) { return a_engine.const_epoch_counter(); }
        JAI_FORCEINLINE static const uint64_t* definition_epoch_counter(const engine& a_engine) { return a_engine.definition_epoch_counter(); }
        JAI_FORCEINLINE static const uint64_t* class_definition_epoch_counter(const engine& a_engine) { return a_engine.class_definition_epoch_counter(); }
        JAI_FORCEINLINE static bool is_const_global(const engine& a_engine, const std::string& name) { return a_engine.is_const_global(name); }
        static script_value debug_evaluate(engine& a_engine, const std::string& text, instance_variables& scope) { return a_engine.debug_evaluate(text, scope); }
        static const instance_variables* debug_evaluation_scope(const engine& a_engine) noexcept { return a_engine.debug_evaluation_scope(); }
        JAI_FORCEINLINE static bool is_type_name(const engine& a_engine, const std::string& name) { return a_engine.is_type_name(name); }
        JAI_FORCEINLINE static std::shared_ptr<environment> get_global_environment(const engine& a_engine) { return a_engine.get_global_environment(); }
        JAI_FORCEINLINE static std::shared_ptr<environment> get_global_environment(const engine* a_engine) { if (a_engine) { return a_engine->get_global_environment(); } return nullptr; }
        JAI_FORCEINLINE static bool explicit_conversions_declared(const engine& a_engine) noexcept { return a_engine.explicit_conversions_declared_; }
        JAI_FORCEINLINE static void note_explicit_conversion(engine& a_engine) noexcept { a_engine.explicit_conversions_declared_ = true; }
        JAI_FORCEINLINE static bool const_writers_possible(const engine& a_engine) noexcept { return a_engine.const_writers_possible_; }
        static bool register_vm(const engine& a_engine) noexcept { return a_engine.register_vm_; }
        static void register_vm(engine& a_engine, bool a_on) { a_engine.register_vm(a_on); }
        // when a register body is translated again over the kinds its loops hold: once it is hot, or (watched) at its second poll, watched from
        // its first. The other names say what when_hot does
        enum class loops : uint8_t { when_hot, never, at_once, nowhere, watched };
        static loops register_loops(const engine& a_engine) noexcept { return static_cast<loops>(a_engine.loop_tier_); }
        static void register_loops(engine& a_engine, loops a_tier) { a_engine.register_loops(static_cast<uint8_t>(a_tier)); }
        // tests' switches over the functions the register form takes in: how many words apart one is left to the callee (0: only where it must be),
        // and by which of the two forms, 1 the leaf words, 2 the copied ones
        static uint32_t register_slot_limit(const engine& a_engine) noexcept { return a_engine.register_slot_limit_; }
        static void register_slot_limit(engine& a_engine, uint32_t a_slots) noexcept { a_engine.register_slot_limit_ = a_slots; }
        // The engine is the last thing its process holds: its end runs what the program sees of one and leaves the memory to the process's own
        static void process_ends(engine& a_engine) noexcept;
        // The buffer a builtin's copy of an array's elements last stood in, empty, for the next one's; null while one has it
        static std::unique_ptr<script_array>& spare_elements(engine& a_engine) noexcept;
        static uint32_t leaf_exit_every(const engine& a_engine) noexcept { return a_engine.leaf_exit_every_; }
        static void leaf_exit_every(engine& a_engine, uint32_t a_words) noexcept { a_engine.leaf_exit_every_ = a_words; }
        static uint8_t inline_forms(const engine& a_engine) noexcept { return a_engine.inline_forms_; }
        static void inline_forms(engine& a_engine, uint8_t a_forms) noexcept { a_engine.inline_forms_ = a_forms; }
        static void note_const_writer(engine& a_engine) { if (!a_engine.const_writers_possible_) { a_engine.note_const_writer(); } }
        static const detail::declared_names& declared_names(const engine& a_engine) noexcept { return a_engine.declared_names(); }
        static void note_names_moved(engine& a_engine, const std::vector<uint64_t>& ids) { a_engine.note_names_moved(ids); }
        JAI_FORCEINLINE static execution_backend* get_execution_backend(const engine& a_engine) { return a_engine.get_execution_backend(); }
        JAI_FORCEINLINE static execution_backend* calling_backend(const engine& a_engine) { return a_engine.calling_backend(); }
        JAI_FORCEINLINE static execution_backend* region_chunk_backend(const engine& a_engine) { return a_engine.region_chunk_backend(); }
        JAI_FORCEINLINE static bool region_defers_output(const engine& a_engine) { return a_engine.region_defers_output(); }
        static void defer_region_output(const engine& a_engine, std::string a_text) { a_engine.defer_region_output(std::move(a_text)); }
        template<typename Args> JAI_FORCEINLINE static std::optional<checked_result<script_value>> parallel_operator_call(const engine& a_engine, const script_value& self, uint64_t id, Args&& args) { return a_engine.parallel_operator_call(self, id, std::forward<Args>(args)); }
        JAI_FORCEINLINE static std::optional<checked_result<script_value>> parallel_operator_call(const engine& a_engine, const script_value& self, uint64_t id, std::initializer_list<script_value> args) { return a_engine.parallel_operator_call(self, id, args); }
        JAI_FORCEINLINE static bool backend_unwinding(const engine& a_engine) { return a_engine.backend_unwinding(); }
        // the library registers its own names inside this scope, and calls no host code there (engine::library_names_open)
        struct library_names {
            bool& open;
            bool was;
            explicit library_names(engine& a_engine, bool a_library = true) : open(a_engine.library_names_open()), was(open) { open = open || a_library; }
            ~library_names() { open = was; }
            library_names(const library_names&) = delete;
            library_names& operator=(const library_names&) = delete;
        };
        [[noreturn]] static void throw_backend_unwind(const engine& a_engine) { a_engine.throw_backend_unwind(); }
        JAI_FORCEINLINE static std::unordered_map<uint64_t, std::shared_ptr<script_namespace_data>>& script_namespaces(engine& a_engine) { return a_engine.script_namespaces(); }
        JAI_FORCEINLINE static void set_namespace_entry(engine& a_engine, uint64_t space_id, uint64_t member_id, script_value value) {
            a_engine.set_namespace_entry(space_id, member_id, std::move(value));
        }
        JAI_FORCEINLINE static bool namespace_class_known(const engine& a_engine, std::string_view a_query) { return a_engine.namespace_class_known(a_query); }
        JAI_FORCEINLINE static std::string class_member(const engine& a_engine, std::string_view a_cls, std::string_view a_name) { return a_engine.class_member(a_cls, a_name); }
        JAI_FORCEINLINE static void pool_program_classes(engine& a_engine, const program_class_map& a_classes, const program_enum_map& a_enums, const std::unordered_set<std::string>& a_names,
                                                         const program_function_map& a_functions = {}, const program_global_map& a_globals = {}) {
            a_engine.pool_program_classes(a_classes, a_enums, a_names, a_functions, a_globals);
        }
        JAI_FORCEINLINE static type_info* note_enum(engine& a_engine, uint64_t name_id, std::string_view name, const std::vector<int64_t>& numbers, const std::vector<std::string>& names, bool flags) { return a_engine.note_enum(name_id, name, numbers, names, flags); }
        JAI_FORCEINLINE static bool is_enum_name(const engine& a_engine, uint64_t name_id) { return a_engine.is_enum_name(name_id); }
        JAI_FORCEINLINE static void declare_host_enum(engine& a_engine, std::type_index type, const host_enum& host) { a_engine.declare_host_enum(type, host); }
        JAI_FORCEINLINE static type_info* host_enum_type(const engine& a_engine, std::type_index type) { return a_engine.host_enum_type(type); }
        JAI_FORCEINLINE static bool is_host_enum_name(const engine& a_engine, uint64_t name_id) { return a_engine.is_host_enum_name(name_id); }
        JAI_FORCEINLINE static string_symbolizer* get_symbolizer(engine& a_engine) { return a_engine.get_symbolizer(); }
        JAI_FORCEINLINE static uint64_t symbolize(const engine& a_engine, std::string_view str) { return a_engine.symbolize(str); }
        JAI_FORCEINLINE static uint64_t park_error_text(const engine& a_engine, std::string_view text) { return a_engine.park_error_text(text); }
        JAI_FORCEINLINE static checked_result<script_value> run_template_unit(engine& a_engine, const std::string& unit, const std::string& source, std::vector<source_stamp>& read, bool& unsettled) { return a_engine.run_template_unit(unit, source, read, unsettled); }
        JAI_FORCEINLINE static bool template_unit_current(engine& a_engine, const std::string& unit, const std::string& source) { return a_engine.template_unit_current(unit, source); }
        JAI_FORCEINLINE static std::shared_ptr<class_definition> get_class_definition_by_type(const engine& a_engine, const std::type_index& type) { return a_engine.get_class_definition_by_type(type); }
        JAI_FORCEINLINE static size_t binding_settle_count(const engine& a_engine) { return a_engine.binding_settle_count(); }
        JAI_FORCEINLINE static std::shared_ptr<conversions::conversion_registry> get_conversion_registry(const engine& a_engine) { return a_engine.get_conversion_registry(); }
        template<typename Registry> JAI_FORCEINLINE static void set_conversion_registry(engine& a_engine, Registry&& registry) { return a_engine.set_conversion_registry(std::forward<Registry>(registry)); }
        JAI_FORCEINLINE static serialization::serialization_registry& get_serialization_registry(engine& a_engine) { return a_engine.get_serialization_registry(); }
        JAI_FORCEINLINE static class_registry& get_class_registry(engine& a_engine) { return a_engine.get_class_registry(); }
        JAI_FORCEINLINE static std::shared_ptr<void> instance_owner(engine& a_engine, const class_decl* a_declaration) { return a_engine.instance_owner(a_declaration); }
        JAI_FORCEINLINE static std::vector<const std::vector<declaration_ptr>*> running_declarations_of(const engine& a_engine, unit_stamp unit) { return a_engine.running_declarations_of(unit); }
        JAI_FORCEINLINE static void note_script_layer(engine& a_engine, const void* cpp_object, const weaker_ptr<class_instance>& owner) { return a_engine.note_script_layer(cpp_object, owner); }
        JAI_FORCEINLINE static void forget_script_layer(engine& a_engine, const void* cpp_object, const weaker_ptr<class_instance>& owner) { return a_engine.forget_script_layer(cpp_object, owner); }
        JAI_FORCEINLINE static bool host_owns_object_of(const engine& a_engine, const class_instance& layer) { return a_engine.host_owns_object_of(layer); }
        JAI_FORCEINLINE static strong_ptr<class_instance> script_layer_of(const engine& a_engine, const void* cpp_object) { return a_engine.script_layer_of(cpp_object); }
        JAI_FORCEINLINE static strong_ptr<class_instance> object_instance_of(const engine& a_engine, const void* cpp_object) { return a_engine.object_instance_of(cpp_object); }
        JAI_FORCEINLINE static const class_instance* object_instance_peek(const engine& a_engine, const void* cpp_object) { return a_engine.object_instance_peek(cpp_object); }
        JAI_FORCEINLINE static script_value parallel_borrow_of(engine& a_engine, const class_instance& source, type_info_ptr tag) { return a_engine.parallel_borrow_of(source, tag); }
        JAI_FORCEINLINE static bool script_layer_save(engine& a_engine, const strong_ptr<class_instance>& layer, std::string& script_class_name, std::string& fields_json) { return a_engine.script_layer_save(layer, script_class_name, fields_json); }
        JAI_FORCEINLINE static std::string script_layer_base_name(engine& a_engine, const std::string& script_class_name) { return a_engine.script_layer_base_name(script_class_name); }
        JAI_FORCEINLINE static strong_ptr<class_instance> extend_loaded(engine& a_engine, const std::string& script_class_name, const std::shared_ptr<void>& cpp_object, const std::string& fields_json) { return a_engine.extend_loaded(script_class_name, cpp_object, fields_json); }
        JAI_FORCEINLINE static bool script_layer_object_owned(const engine& a_engine, const strong_ptr<class_instance>& layer) { return a_engine.script_layer_object_owned(layer); }
        JAI_FORCEINLINE static bool script_class_default_constructible(const engine& a_engine, const class_definition& cls) { return a_engine.script_class_default_constructible(cls); }
        JAI_FORCEINLINE static strong_ptr<class_instance> construct_script_layer_for_load(engine& a_engine, const std::string& script_class_name, std::shared_ptr<void>& cpp_object) { return a_engine.construct_script_layer_for_load(script_class_name, cpp_object); }
        JAI_FORCEINLINE static checked_result<void> hydrate_script_layer(engine& a_engine, const strong_ptr<class_instance>& layer, const std::string& fields_json) { return a_engine.hydrate_script_layer(layer, fields_json); }
        JAI_FORCEINLINE static std::string detach_object(engine& a_engine, const strong_ptr<class_instance>& layer) { return a_engine.detach_object(layer); }
        JAI_FORCEINLINE static checked_result<std::shared_ptr<class_definition>> resolve_script_class(engine& a_engine, const script_value& script_class) { return a_engine.resolve_script_class(script_class); }
        JAI_FORCEINLINE static checked_result<strong_ptr<class_instance>> build_script_layer(engine& a_engine, const std::shared_ptr<class_definition>& script_def, const std::shared_ptr<class_definition>& base_def, const std::shared_ptr<void>& object, bool engine_owned, const strong_ptr<class_instance>& carry_from, const std::string& fields_json) { return a_engine.build_script_layer(script_def, base_def, object, engine_owned, carry_from, fields_json); }
        JAI_FORCEINLINE static uint64_t class_definition_epoch(const engine& a_engine) { return a_engine.class_definition_epoch(); }
        JAI_FORCEINLINE static void bump_class_definition_epoch(engine& a_engine) { return a_engine.bump_class_definition_epoch(); }
        JAI_FORCEINLINE static const uint64_t* layout_generation(const engine& a_engine) noexcept { return a_engine.layout_generation(); }
        JAI_FORCEINLINE static void bump_layout_generation(engine& a_engine) noexcept { return a_engine.bump_layout_generation(); }
        JAI_FORCEINLINE static uint64_t definition_epoch(const engine& a_engine) { return a_engine.definition_epoch(); }
        JAI_FORCEINLINE static void bump_definition_epoch(engine& a_engine) { return a_engine.bump_definition_epoch(); }
        JAI_FORCEINLINE static uint64_t fold_epoch(const engine& a_engine) { return a_engine.fold_epoch(); }
        JAI_FORCEINLINE static void bump_fold_epoch(engine& a_engine) { return a_engine.bump_fold_epoch(); }
        JAI_FORCEINLINE static std::string unit_label(const engine& a_engine, uint32_t unit) { return a_engine.unit_label(unit); }
        JAI_FORCEINLINE static unit_stamp current_unit(const engine& a_engine) { return a_engine.current_unit(); }
        JAI_FORCEINLINE static uint64_t parameter_alias_binds(const engine& a_engine) { return a_engine.parameter_alias_binds(); }
        JAI_FORCEINLINE static void note_parameter_alias_bind(engine& a_engine) { return a_engine.note_parameter_alias_bind(); }
        JAI_FORCEINLINE static detail::release_machine& release_machine(engine& a_engine) { return a_engine.release_machine(); }
        JAI_FORCEINLINE static detail::release_machine* release_machine_here(engine& a_engine) { return a_engine.release_machine_here(); }
        JAI_FORCEINLINE static void release_recursion_limit(engine& a_engine, uint32_t levels) { return a_engine.release_recursion_limit(levels); }
        JAI_FORCEINLINE static uint32_t release_recursion_limit(const engine& a_engine) { return a_engine.release_recursion_limit(); }
        JAI_FORCEINLINE static uint64_t local_alias_binds(const engine& a_engine) { return a_engine.local_alias_binds(); }
        JAI_FORCEINLINE static void note_local_alias_bind(engine& a_engine) { return a_engine.note_local_alias_bind(); }
        JAI_FORCEINLINE static void note_class_shape_change(engine& a_engine) { return a_engine.note_class_shape_change(); }
        JAI_FORCEINLINE static void note_class_defined(engine& a_engine, const std::string& name, const class_decl* declaration) { return a_engine.note_class_defined(name, declaration); }
        JAI_FORCEINLINE static type_info* get_type_info_int(engine& a_engine) { return a_engine.get_type_info_int(); }
        JAI_FORCEINLINE static type_info* get_type_info_float(engine& a_engine) { return a_engine.get_type_info_float(); }
        JAI_FORCEINLINE static type_info* get_type_info_string(engine& a_engine) { return a_engine.get_type_info_string(); }
        JAI_FORCEINLINE static type_info* get_type_info_utf8_string(engine& a_engine) { return a_engine.get_type_info_utf8_string(); }
        JAI_FORCEINLINE static type_info* get_type_info_math(engine& a_engine, script_value_type kind) { return a_engine.get_type_info_math(kind); }
        JAI_FORCEINLINE static type_info* get_type_info_profile_section(engine& a_engine) { return a_engine.get_type_info_profile_section(); }
        JAI_FORCEINLINE static type_info* get_type_info_bool(engine& a_engine) { return a_engine.get_type_info_bool(); }
        JAI_FORCEINLINE static type_info* get_type_info_char(engine& a_engine) { return a_engine.get_type_info_char(); }
        JAI_FORCEINLINE static type_info* get_type_info_uint8(engine& a_engine) { return a_engine.get_type_info_uint8(); }
        JAI_FORCEINLINE static type_info* get_type_info_int8(engine& a_engine) { return a_engine.get_type_info_int8(); }
        JAI_FORCEINLINE static type_info* get_type_info_void(engine& a_engine) { return a_engine.get_type_info_void(); }
        JAI_FORCEINLINE static type_info* get_type_info_invalid(engine& a_engine) { return a_engine.get_type_info_invalid(); }
        JAI_FORCEINLINE static type_info* get_type_info_any(engine& a_engine) { return a_engine.get_type_info_any(); }
        JAI_FORCEINLINE static type_info* get_type_info_array(engine& a_engine, type_info* element_type) { return a_engine.get_type_info_array(element_type); }
        JAI_FORCEINLINE static type_info* get_type_info_map(engine& a_engine, type_info* key_type, type_info* value_type) { return a_engine.get_type_info_map(key_type, value_type); }
        JAI_FORCEINLINE static type_info* get_type_info_weak_ptr(engine& a_engine, type_info* pointee_type) { return a_engine.get_type_info_weak_ptr(pointee_type); }
        JAI_FORCEINLINE static type_info* get_type_info_shared_ptr(engine& a_engine, type_info* pointee_type) { return a_engine.get_type_info_shared_ptr(pointee_type); }
        JAI_FORCEINLINE static type_info* get_type_info_var(engine& a_engine, type_info* type) { return a_engine.get_type_info_var(type); }
        JAI_FORCEINLINE static bool restoring_data(const engine& a_engine) { return a_engine.restoring_data(); }
        JAI_FORCEINLINE static type_info* get_type_info_reference(engine& a_engine, type_info* referenced_type) { return a_engine.get_type_info_reference(referenced_type); }
        JAI_FORCEINLINE static type_info* get_type_info_declared_reference(engine& a_engine, type_info* referenced_type) { return a_engine.get_type_info_declared_reference(referenced_type); }
        JAI_FORCEINLINE static type_info* get_type_info_function(engine& a_engine, type_info* return_type, const std::vector<type_info*>& arg_types) { return a_engine.get_type_info_function(return_type, arg_types); }
        JAI_FORCEINLINE static type_info* get_type_info_untyped_function(engine& a_engine) { return a_engine.get_type_info_untyped_function(); }
        JAI_FORCEINLINE static type_info* get_type_info_coroutine(engine& a_engine, type_info* yield_type) { return a_engine.get_type_info_coroutine(yield_type); }
        JAI_FORCEINLINE static type_info* get_type_info_object(engine& a_engine, const std::string& class_name) { return a_engine.get_type_info_object(class_name); }
        JAI_FORCEINLINE static type_info* get_type_info_object(engine& a_engine, uint64_t type_id) { return a_engine.get_type_info_object(type_id); }
        JAI_FORCEINLINE static type_info* get_type_info(engine& a_engine, const type_info& temp) { return a_engine.get_type_info(temp); }
        JAI_FORCEINLINE static type_info* get_type_info_by_id(engine& a_engine, uint64_t type_id) { return a_engine.get_type_info_by_id(type_id); }
        JAI_FORCEINLINE static type_info* get_type_info_by_name(engine& a_engine, const std::string& canonical_name) { return a_engine.get_type_info_by_name(canonical_name); }
        JAI_FORCEINLINE static type_info* type_named(engine& a_engine, std::string_view canonical_name) { return a_engine.type_named(canonical_name); }
        template<typename T> JAI_FORCEINLINE static type_info* get_type_info_for_cpp_type(engine& a_engine) { return a_engine.get_type_info_for_cpp_type<T>(); }
        JAI_FORCEINLINE static detail::block_pool_set* block_pools_here(engine& a_engine) noexcept { return a_engine.block_pools_here(); }
        JAI_FORCEINLINE static detail::block_pool_set& block_pools(engine& a_engine) noexcept { return a_engine.block_pools(); }
        JAI_FORCEINLINE static bool pools_home_here(const engine& a_engine) noexcept { return a_engine.pools_home_here(); }
        JAI_FORCEINLINE static void enter_on_this_thread(engine& a_engine) { return a_engine.enter_on_this_thread(); }
        JAI_FORCEINLINE static void*& cell_cycle_registry_slot(engine& a_engine) { return a_engine.cell_cycle_registry_slot(); }
        JAI_FORCEINLINE static void set_cell_cycle_registry_teardown(engine& a_engine, void (*teardown)(void*)) { return a_engine.set_cell_cycle_registry_teardown(teardown); }
        JAI_FORCEINLINE static bool parallel_region_active(const engine& a_engine) noexcept { return a_engine.parallel_region_active(); }
        JAI_FORCEINLINE static bool memory_cap_armed(const engine& a_engine) noexcept { return a_engine.memory_cap_armed(); }
        static bool inline_elements(const engine& a_engine) noexcept { return a_engine.inline_elements(); }
        static void inline_elements(engine& a_engine, bool a_on) noexcept { a_engine.inline_elements(a_on); }
        JAI_FORCEINLINE static void note_parallel_region(engine& a_engine, bool active) noexcept { return a_engine.note_parallel_region(active); }
        JAI_FORCEINLINE static std::unique_lock<std::mutex> parallel_instance_registry_lock(engine& a_engine) { return a_engine.parallel_instance_registry_lock(); }
        JAI_FORCEINLINE static bool park_parallel_registration(engine& a_engine, class_instance& instance) { return a_engine.park_parallel_registration(instance); }
        JAI_FORCEINLINE static void recover_parallel_registrations(engine& a_engine) { return a_engine.recover_parallel_registrations(); }
        static checked_result<void> refuse_retype(engine& a_engine, uint64_t id, uint8_t origin, std::string_view shown, const type_info* before, const type_info* after,
                                                  std::string_view after_shown = {}, std::string_view before_shown = {}) {
            return a_engine.refuse_retype(id, origin, shown, before, after, after_shown, before_shown);
        }
        static void note_retyped(engine& a_engine, uint64_t id, uint8_t origin, const type_info* before, const type_info* after) { a_engine.note_retyped(id, origin, before, after); }
        static checked_result<void> change_const(engine& a_engine, uint64_t id, std::string_view shown, const script_value* cell, bool is_const) {
            return a_engine.change_const(id, shown, cell, is_const);
        }
        JAI_FORCEINLINE static void report_script_error(engine& a_engine, const std::string& a_message, std::error_code a_code = {}) { return a_engine.report_script_error(a_message, a_code); }
        JAI_FORCEINLINE static void report_script_warning(engine& a_engine, const std::string& a_message) { return a_engine.report_script_warning(a_message); }
        JAI_FORCEINLINE static void push_external_call_scope(engine& a_engine) { return a_engine.push_external_call_scope(); }
        JAI_FORCEINLINE static void pop_external_call_scope(engine& a_engine) { return a_engine.pop_external_call_scope(); }
        JAI_FORCEINLINE static checked_result<script_value> checked_host_entry(engine& a_engine, host_entry_body run, void* context, bool host_call = true) { return a_engine.checked_host_entry(run, context, host_call); }
        JAI_FORCEINLINE static std::ostream& get_output_stream(engine& a_engine) { return a_engine.get_output_stream(); }
        JAI_FORCEINLINE static void include_paths(engine& a_engine, const std::vector<std::string>& paths) { return a_engine.include_paths(paths); }
        JAI_FORCEINLINE static void clear_include_paths(engine& a_engine) { return a_engine.clear_include_paths(); }
        JAI_FORCEINLINE static std::vector<std::string> get_include_paths(const engine& a_engine) { return a_engine.get_include_paths(); }
        JAI_FORCEINLINE static bool outside_confined_paths(const engine& a_engine, const std::string& canonicalPath) { return a_engine.outside_confined_paths(canonicalPath); }
        JAI_FORCEINLINE static const std::string* remembered_resolution(engine& a_engine, const std::string& key) { return a_engine.remembered_resolution(key); }
        template<typename Misses, typename Candidate, typename Resolved> JAI_FORCEINLINE static void remember_resolution(engine& a_engine, const std::string& key, Misses&& misses, Candidate&& candidate, Resolved&& resolved) { return a_engine.remember_resolution(key, std::forward<Misses>(misses), std::forward<Candidate>(candidate), std::forward<Resolved>(resolved)); }
        JAI_FORCEINLINE static std::string resolution_key(engine& a_engine, const std::string& path, const std::string& from_file) { return a_engine.resolution_key(path, from_file); }
        JAI_FORCEINLINE static const std::unordered_set<uint64_t>& builtin_method_ids(engine& a_engine, int kind) { return a_engine.builtin_method_ids(kind); }
        JAI_FORCEINLINE static engine::import_behavior get_import_behavior(const engine& a_engine) { return a_engine.get_import_behavior(); }
        JAI_FORCEINLINE static bool import_skips(engine& a_engine, const import_site& site) noexcept { return a_engine.import_skips(site); }
        JAI_FORCEINLINE static bool import_skips(engine& a_engine, const import_site& site, const script_value* const* args, size_t count) { return a_engine.import_skips(site, args, count); }
        JAI_FORCEINLINE static checked_result<bool> import_modules(engine& a_engine, import_site& site, const std::vector<std::string>& paths, bool force) { return a_engine.import_modules(site, paths, force); }
        JAI_FORCEINLINE static uint64_t import_stat_count(const engine& a_engine) noexcept { return a_engine.import_stat_count(); }
        JAI_FORCEINLINE static uint64_t source_read_count(const engine& a_engine) noexcept { return a_engine.source_read_count(); }
        JAI_FORCEINLINE static uint64_t check_walk_count(const engine& a_engine) noexcept { return a_engine.check_walk_count(); }
        JAI_FORCEINLINE static uint64_t clock_sample_count(const engine& a_engine) noexcept { return a_engine.clock_sample_count(); }
        JAI_FORCEINLINE static script_value make_caught_error(engine& a_engine, const script_value& thrown, bool by_throw, const source_location* throw_site, const std::vector<stack_frame>& trace, const char* thrown_text = nullptr, error_kind kind = error_kind::other) { return a_engine.make_caught_error(thrown, by_throw, throw_site, trace, thrown_text, kind); }
        JAI_FORCEINLINE static script_value make_caught_error(engine& a_engine, const script_value& thrown, bool by_throw, const source_location* throw_site, std::vector<stack_frame>&& trace, const char* thrown_text = nullptr, error_kind kind = error_kind::other) { return a_engine.make_caught_error(thrown, by_throw, throw_site, std::move(trace), thrown_text, kind); }
        JAI_FORCEINLINE static error_kind exception_kind(const script_exception& a_exception) noexcept { return a_exception.kind_; }
        JAI_FORCEINLINE static void set_exception_kind(script_exception& a_exception, error_kind a_kind) noexcept { a_exception.kind_ = a_kind; }
        JAI_FORCEINLINE static bool is_caught_runtime_error(const engine& a_engine, const script_value& value) noexcept { return a_engine.is_caught_runtime_error(value); }
        JAI_FORCEINLINE static bool catch_clause_takes(const engine& a_engine, const script_value& value, const std::string& type_name) { return a_engine.catch_clause_takes(value, type_name); }
        JAI_FORCEINLINE static bool catch_admits(const engine& a_engine, const std::vector<std::string>& clause_types, const script_value* thrown) { return a_engine.catch_admits(clause_types, thrown); }
        JAI_FORCEINLINE static std::optional<script_value> caught_error_member(engine& a_engine, const script_value& receiver, uint64_t member_id, bool catch_variable = false) { return a_engine.caught_error_member(receiver, member_id, catch_variable); }
        JAI_FORCEINLINE static void end_caught_error(engine& a_engine, const script_value& caught) noexcept { return a_engine.end_caught_error(caught); }
        JAI_FORCEINLINE static void release_suspended_values(engine& a_engine, script_value* values, size_t count) noexcept { return a_engine.release_suspended_values(values, count); }
        JAI_FORCEINLINE static held_value hold_callback(const engine& a_engine, script_value value) { return a_engine.hold_callback(std::move(value)); }
        JAI_FORCEINLINE static bool callbacks_released(const engine& a_engine) noexcept { return a_engine.callbacks_released(); }
        JAI_FORCEINLINE static uint64_t next_destructor_instance_birth(engine& a_engine) noexcept { return a_engine.next_destructor_instance_birth(); }
        static uint64_t first_class_epoch(engine& a_engine) noexcept { return a_engine.first_class_epoch(); }
        JAI_FORCEINLINE static uint64_t next_destructor_instance_birth_after_region(engine& a_engine) noexcept { return a_engine.next_destructor_instance_birth_after_region(); }
        JAI_FORCEINLINE static void register_coroutine(engine& a_engine, coroutine_handle* a_coroutine) noexcept { a_engine.register_coroutine(a_coroutine); }
        JAI_FORCEINLINE static void unregister_coroutine(engine& a_engine, coroutine_handle* a_coroutine) noexcept { a_engine.unregister_coroutine(a_coroutine); }
        JAI_FORCEINLINE static bool suspended_coroutine_where(const engine& a_engine, const std::function<bool(const coroutine_handle&)>& a_picks) { return a_engine.suspended_coroutine_where(a_picks); }
        JAI_FORCEINLINE static script_value execute_import(engine& a_engine, const std::string& resolved_path) { return a_engine.execute_import(resolved_path); }
        JAI_FORCEINLINE static script_value execute_unheld(engine& a_engine, script_source source) { return a_engine.execute_unheld(source); }
        JAI_FORCEINLINE static script_value execute_unheld(engine& a_engine, jai::jaibite& bite) { return a_engine.execute_unheld(bite); }
        JAI_FORCEINLINE static script_value execute_file_unheld(engine& a_engine, const std::string& script_path, const instance_variables& instanceVars) { return a_engine.execute_file_unheld(script_path, instanceVars); }
        JAI_FORCEINLINE static script_value get_variable_unheld(const engine& a_engine, const std::string& name) { return a_engine.get_variable_unheld(name); }
        JAI_FORCEINLINE static detail::parameter_storage* get_current_parameter_storage(const engine& a_engine) { return a_engine.get_current_parameter_storage(); }
        JAI_FORCEINLINE static void set_current_parameter_storage(engine& a_engine, detail::parameter_storage* storage) { return a_engine.set_current_parameter_storage(storage); }
        JAI_FORCEINLINE static std::string reflected_operator_name(std::string_view op) { return engine::reflected_operator_name(op); }
        JAI_FORCEINLINE static uint64_t reflected_operator_id(const engine& a_engine, uint64_t op_id) noexcept { return a_engine.reflected_operator_id(op_id); }
        JAI_FORCEINLINE static bool global_plus_takes(const engine& a_engine, const script_value& left, const script_value& right) { return a_engine.global_plus_takes(left, right); }
        JAI_FORCEINLINE static uint64_t compound_operator_id(const engine& a_engine, uint64_t op_id) noexcept { return a_engine.compound_operator_id(op_id); }
        JAI_FORCEINLINE static const map_key_ids& map_key_operator_ids(const engine& a_engine) noexcept { return a_engine.map_key_operator_ids(); }
        JAI_FORCEINLINE static int cpp_signature_cost(const engine& a_engine, const script_value* args, const std::vector<param_type_info>& signature) { return a_engine.cpp_signature_cost(args, signature); }
        JAI_FORCEINLINE static std::weak_ptr<const void> lifetime_token(const engine& a_engine) noexcept { return a_engine.lifetime_token(); }
        JAI_FORCEINLINE static bool take_construction_access_waiver(engine& a_engine) noexcept { return a_engine.take_construction_access_waiver(); }
        JAI_FORCEINLINE static const std::vector<load_field>& load_field_order(engine& a_engine, const class_definition& cls) { return a_engine.load_field_order(cls); }
        JAI_FORCEINLINE static void defer_post_load(engine& a_engine, const script_value& self, script_int version) { return a_engine.defer_post_load(self, version); }
        JAI_FORCEINLINE static void defer_field_copy(engine& a_engine, const script_value& self, uint64_t field_id, const script_value& shown) { return a_engine.defer_field_copy(self, field_id, shown); }
        JAI_FORCEINLINE static std::string_view typed_load_who(const engine& a_engine) noexcept { return a_engine.typed_load_who(); }
        JAI_FORCEINLINE static void note_program_scope_cell(engine& a_engine, environment* scope, size_t slot) { return a_engine.note_program_scope_cell(scope, slot); }
        JAI_FORCEINLINE static void note_program_binding(engine& a_engine, const environment* scope, uint64_t id) { return a_engine.note_program_binding(scope, id); }
        JAI_FORCEINLINE static void note_static_field(engine& a_engine, class_definition* cls, uint64_t id) { return a_engine.note_static_field(cls, id); }
        JAI_FORCEINLINE static void note_static_local_use(engine& a_engine) noexcept { a_engine.note_static_local_use(); }
        JAI_FORCEINLINE static size_t numbered_texts(const engine& a_engine) noexcept { return a_engine.numbered_texts(); }
        JAI_FORCEINLINE static void note_static_local_site(engine& a_engine, variable_decl& decl, const std::string& place) { a_engine.note_static_local_site(decl, place); }
        JAI_FORCEINLINE static const script_value* static_local_cell(engine& a_engine, const variable_decl& decl) { return a_engine.static_local_cell(decl); }
        JAI_FORCEINLINE static const script_value* static_local_bound(engine& a_engine, const variable_decl& decl) { return a_engine.static_local_bound(decl); }
        JAI_FORCEINLINE static void static_local_initialized(engine& a_engine, const variable_decl& decl, script_value& slot) { a_engine.static_local_initialized(decl, slot); }
        JAI_FORCEINLINE static script_value static_local_loading(engine& a_engine, const variable_decl& decl, script_value* a_value) { return a_engine.static_local_loading(decl, a_value); }
        template<typename T> JAI_FORCEINLINE static param_type_info map_cpp_type_to_param_info() { return engine::map_cpp_type_to_param_info<T>(); }
    };

    std::string readable_cpp_type_name(const std::type_index& type);

    // A host binds a class template one instantiation at a time. For a spelling of a host template it did not bind:
    // "'Box<bool>' is not bound: the host binds Box<int>, Box<float>" (the checker's text and the run time's); empty for any other name
    std::string unbound_instantiation_text(const engine& eng, std::string_view type_name);
    struct error_text {
        std::string_view format;
        uint64_t id;
    };
    // The error of a construction no class answers: the text above for an unbound instantiation, what a generic's instance
    // still waits for (environment::undefined_text), else "No constructor found for class 'X'"
    error_text no_constructor_text(const engine* eng, const type_info& type);
    // `T x(v)`, `T x{v}` and `: x(v)` over an enum T: v itself, where it is a value of T. nullptr: any other arguments, or no enum
    const script_value* enum_initializer(const type_info& type, const std::vector<script_value>& args) noexcept;

} // namespace jai::detail

#endif
