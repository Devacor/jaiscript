#pragma once

#ifndef __JAISCRIPT_DETAIL_NAMESPACE_SCOPE_HPP__
#define __JAISCRIPT_DETAIL_NAMESPACE_SCOPE_HPP__

// A namespace is a scope (C++): its script-declared variables and functions are the cells of one environment
// per namespace, parented on the enclosing namespace's (else the global environment), so `ns::x = v` and every bare x
// that names the member write the same cell. The code a unit declares in the namespace reads bare names through that unit's
// view of it (namespace_view): lexical lookup, as of the unit. Shared VERBATIM by the vm and the interpreter: the scope, the
// views, the qualified path of a static member chain and the store target of `ns::x = v`.
// Host-registered entries (script_namespace_data::variables) stay values the host owns: readable
// through `ns::name`, never assigned from script.

#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/declared_names.hpp>
#include <jaiscript/detail/enum_value.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <memory>
#include <optional>
#include <string>

namespace jai::detail {

	// A class a namespace declares is named ns::Name (C++); the namespace lists it under its bare name, the one its blocks read
	inline void register_namespace_class(engine& eng, script_namespace_data& ns, const class_decl& decl) {
		if (decl.nested) { return; }   // a member of its class
		auto def = engine_access::get_class_definition(eng, std::string(decl.name));
		if (!def) { return; }
		const size_t cut = class_qualifier_cut(decl.name);
		ns.classes[engine_access::get_symbolizer(eng)->intern(cut == std::string_view::npos ? decl.name : decl.name.substr(cut + 2))] = std::move(def);
	}

	// "a::b" nests in "a" (C++17's nested namespace definition), so its scope is parented on a's and a bare name its code reads
	// finds b's members, then a's, then the globals
	inline const std::shared_ptr<environment>& namespace_scope(engine& eng, script_namespace_data& ns, uint64_t namespace_id) {
		if (!ns.scope) {
			string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
			const std::string name(symbols.get_string(namespace_id));
			std::shared_ptr<environment> parent = engine_access::get_global_environment(eng);
			if (const size_t cut = name.rfind("::"); cut != std::string::npos) {
				ns.enclosing = symbols.intern(std::string_view(name).substr(0, cut));
				auto& enclosing = engine_access::script_namespaces(eng)[ns.enclosing];
				if (!enclosing) { enclosing = std::make_shared<script_namespace_data>(); }
				parent = namespace_scope(eng, *enclosing, ns.enclosing);
			}
			ns.scope = std::make_shared<environment>(std::move(parent), &symbols);
			ns.scope->mark_namespace_scope();
		}
		return ns.scope;
	}

	// The members `unit` declares in the namespace named `space`: each block of it in the unit's running text, nested blocks included,
	// and each extern of the unit that names one
	inline std::vector<uint64_t> unit_namespace_members(engine& eng, std::string_view space, unit_stamp unit) {
		string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
		std::vector<uint64_t> result;
		const auto note_extern = [&](const extern_decl& decl) {
			const size_t cut = decl.name.rfind("::");
			if (cut != std::string_view::npos && decl.name.substr(0, cut) == space) { result.push_back(symbols.intern(decl.name.substr(cut + 2))); }
		};
		std::vector<const declaration*> pending;
		for (const auto* declarations : engine_access::running_declarations_of(eng, unit)) {
			for (const auto& d : *declarations) {
				if (d && d->get_type() == node_type::namespace_decl) { pending.push_back(d.get()); }
				if (d && d->get_type() == node_type::extern_decl) { note_extern(static_cast<const extern_decl&>(*d)); }
			}
		}
		while (!pending.empty()) {
			const auto* block = static_cast<const namespace_decl*>(pending.back());
			pending.pop_back();
			const bool own = block->name == space;
			for (const auto& d : block->declarations) {
				if (!d) { continue; }
				switch (d->get_type()) {
					case node_type::namespace_decl: pending.push_back(d.get()); break;
					case node_type::function_decl:
						if (own && static_cast<const function_decl&>(*d).instance_stamp == 0) { result.push_back(symbols.intern(static_cast<const function_decl&>(*d).name)); }
						break;
					case node_type::variable_decl: if (own) { result.push_back(symbols.intern(static_cast<const variable_decl&>(*d).name)); } break;
					case node_type::extern_decl: note_extern(static_cast<const extern_decl&>(*d)); break;
					case node_type::enum_decl:
						if (own) {
							const std::string_view name = static_cast<const enum_decl&>(*d).name;
							const size_t cut = name.rfind("::");
							result.push_back(symbols.intern(cut == std::string_view::npos ? name : name.substr(cut + 2)));
						}
						break;
					default: break;
				}
			}
		}
		return result;
	}

	// The namespace's host entries the view reads: each unless the view holds a member of its name; one the unit waits for (its extern,
	// its own declaration further down) is the entry until a declaration of the name runs
	inline void fill_view_host_entries(environment& view, environment& scope, const script_namespace_data& ns) {
		for (const auto& [id, value] : ns.variables) {
			const script_value* cell = scope.get_own_value_ptr(id);
			if (cell && view.get_own_value_ptr(id) == cell) { continue; }
			view.define(id, value);
		}
	}

	// A block that declares something of its own: the blocks of a generic's instances stand ahead of the unit's text
	inline bool opens_namespace_view(const namespace_decl& block) {
		for (const auto& d : block.declarations) {
			if (!d || d->get_type() == node_type::generic_instance_decl) { continue; }
			if (d->get_type() == node_type::function_decl && static_cast<const function_decl&>(*d).instance_stamp != 0) { continue; }
			if (d->get_type() == node_type::class_decl && static_cast<const class_decl&>(*d).instance_stamp != 0) { continue; }
			return true;
		}
		return false;
	}

	// The environment the code a unit declares in a namespace stands in (its functions, the lambdas and coroutines they make, its
	// classes' methods, constructors and initializers): C++ lexical lookup, as of the unit. It holds the namespace's members as they
	// stand when the unit first opens the namespace (or a namespace nested in it), the unit's own members (one whose declaration has
	// not run ends a lookup, finding nothing) and the host entries no member it holds hides, each the scope's own cell; it is parented
	// on the unit's view of the enclosing namespace, else the global environment. A member a unit loaded later declares stays out of
	// it until this unit runs again; an earlier run's late arrival (a waiting instance, a restored coroutine) takes the latest run's view.
	inline std::shared_ptr<environment> namespace_view(engine& eng, uint64_t namespace_id, unit_stamp unit, bool opening = false) {
		auto& own = engine_access::script_namespaces(eng)[namespace_id];
		if (!own) { own = std::make_shared<script_namespace_data>(); }
		const std::shared_ptr<script_namespace_data> ns = own;
		const std::shared_ptr<environment> scope = namespace_scope(eng, *ns, namespace_id);
		if (const auto held = ns->views.find(unit.id); held != ns->views.end() && held->second.seq >= unit.seq) {
			if (opening && !held->second.opened && held->second.seq == unit.seq) {   // made early by an instance: the members there are now
				held->second.opened = true;
				if (ns->enclosing) { namespace_view(eng, ns->enclosing, unit, true); }
				held->second.env->alias_own_cells(*scope);
			}
			return held->second.env;
		}
		std::shared_ptr<environment> parent = ns->enclosing ? namespace_view(eng, ns->enclosing, unit, opening) : engine_access::get_global_environment(eng);
		string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
		auto view = std::make_shared<environment>(std::move(parent), &symbols);
		view->view_namespace(scope, namespace_id);
		view->alias_own_cells(*scope);
		for (const uint64_t member : unit_namespace_members(eng, symbols.get_string(namespace_id), unit)) {
			if (!scope->get_own_value_ptr(member)) { view->alias(member, nullptr); }
		}
		fill_view_host_entries(*view, *scope, *ns);
		ns->views[unit.id] = {unit.seq, view, opening};
		return view;
	}

	// The environment a closure stands in: a namespace's top-level code runs in the namespace's scope, and a closure it makes closes over
	// the running unit's view, as every other closure written in the namespace does
	inline std::shared_ptr<environment> closure_scope_of(engine& eng, const std::shared_ptr<environment>& env, unit_stamp unit) {
		if (!env || !env->parent_raw() || !env->is_program_scope() || env->viewed_scope()) { return env; }
		for (const auto& [id, ns] : engine_access::script_namespaces(eng)) {
			if (ns && ns->scope == env) { return namespace_view(eng, id, unit); }
		}
		return env;
	}

	// A declaration `unit` ran made or replaced the member's cell: that unit's view reads it from now on, as does each view that waited
	// for its own declaration of the name
	inline void note_namespace_member(engine& eng, script_namespace_data& ns, uint64_t namespace_id, uint64_t member_id, unit_stamp unit) {
		script_value* cell = namespace_scope(eng, ns, namespace_id)->get_own_value_ptr(member_id);
		if (!cell) { return; }
		if (auto* const backend = engine_access::get_execution_backend(eng)) { backend->note_program_binding(member_id); }   // a call the name's function was inlined at asks again
		namespace_view(eng, namespace_id, unit)->alias(member_id, cell);
		for (auto& [id, view] : ns.views) {
			if (view.env->waits_for(member_id)) { view.env->alias(member_id, cell); }
		}
	}

	// After a host registration in the namespace: each view of it reads the host entries as they stand
	inline void refill_namespace_views(engine& eng, uint64_t namespace_id) {
		auto& spaces = engine_access::script_namespaces(eng);
		const auto found = spaces.find(namespace_id);
		if (found == spaces.end() || !found->second || !found->second->scope) { return; }
		for (auto& [id, view] : found->second->views) { fill_view_host_entries(*view.env, *found->second->scope, *found->second); }
	}

	inline bool foldable_const(const script_value& v) noexcept {
		constexpr uint32_t k_folds = (1u << script_value::TYPEID_INT) | (1u << script_value::TYPEID_FLOAT) | (1u << script_value::TYPEID_BOOL) | (1u << script_value::TYPEID_CHAR);
		return (k_folds >> v.raw_storage_index()) & 1u;
	}
	// What a const (its cell; null for none) holds that compiled code takes as a constant (vm_compiler::held_const), an enum its value table; else null
	inline script_value held_by_const(const script_value* cell) {
		const script_value* const held = cell ? &cell->deref() : nullptr;
		return held && (foldable_const(*held) || (held->is_map() && held->as_map().enum_values())) ? *held : script_value{std::monostate{}, nullptr};
	}
	// The const's declaration ran again (now: its cell, null once it is no const): another value than `was` drops the code that took it
	inline void note_const_moved(engine& eng, uint64_t name, const script_value& was, const script_value* now) {
		const script_value* const held = now ? &now->deref() : nullptr;
		if (!was.is_null() && !(held && held->raw_storage_index() == was.raw_storage_index() && held->type_info_raw() == was.type_info_raw() && *held == was)) {
			engine_access::note_names_moved(eng, {name});
		}
	}

	// An enum a namespace declares is the type ns::Name (C++), and its value table is the namespace's const member Name: ns::Name
	// reads it, the namespace's code reads it bare, and nothing stores to it
	inline void declare_namespace_enum(engine& eng, script_namespace_data& ns, uint64_t namespace_id, const enum_decl& decl, unit_stamp unit) {
		const size_t cut = decl.name.rfind("::");
		const uint64_t member = engine_access::get_symbolizer(eng)->intern(cut == std::string_view::npos ? decl.name : decl.name.substr(cut + 2));
		const std::shared_ptr<environment>& scope = namespace_scope(eng, ns, namespace_id);
		const script_value before = held_by_const(scope->get_own_value_ptr(member));
		scope->define(member, enum_value_table(decl, &eng));
		note_const_moved(eng, decl.name_id, before, scope->get_own_value_ptr(member));
		engine_access::mark_const_cell(eng, scope->get_own_value_ptr(member), true);
		ns.enums.insert(member);
		note_namespace_member(eng, ns, namespace_id, member, unit);
	}

	// The cell of the value table of the enum `qualified` names (ns::Name); null when no namespace declares that enum. Reads only:
	// no name is interned on this path.
	inline const script_value* namespace_enum_cell(engine& eng, std::string_view qualified, const string_symbolizer& symbols) {
		const size_t cut = qualified.rfind("::");
		if (cut == std::string_view::npos) { return nullptr; }
		const auto space = symbols.find(qualified.substr(0, cut));
		const auto member = symbols.find(qualified.substr(cut + 2));
		if (!space || !member) { return nullptr; }
		auto& spaces = engine_access::script_namespaces(eng);
		const auto ns = spaces.find(*space);
		if (ns == spaces.end() || !ns->second || !ns->second->scope || !ns->second->enums.count(*member)) { return nullptr; }
		const script_value* cell = ns->second->scope->get_own_value_ptr(*member);
		return cell && cell->deref().is_map() ? cell : nullptr;
	}

	// The cell of the value table `E::v` reads where the code stands: the nearest cell of E in the chain that holds an enum's table. C++
	// looks the name before :: up among namespaces and types only, so a variable, a parameter or a capture of the name is passed over
	inline const script_value* scoped_enum_cell(environment& scope, uint64_t name_id) {
		const auto table = [](const script_value* cell) { return cell && cell->deref().is_map() && cell->deref().as_map().enum_values(); };
		if (const script_value* first = scope.get_value_ptr(name_id); table(first)) { return first; }
		for (environment* e = &scope; e; e = e->parent_raw()) {
			if (const script_value* cell = e->get_own_value_ptr(name_id); table(cell)) { return cell; }
		}
		return nullptr;
	}

	// "a::b" for the object of `a::b::x`; empty when the chain is not identifiers joined by ::
	inline std::string static_path_of(const expression* object) {
		if (object->get_type() == node_type::identifier_expr) {
			return std::string(static_cast<const identifier_expr*>(object)->name);
		}
		if (object->get_type() == node_type::member_expr) {
			const auto* m = static_cast<const member_expr*>(object);
			if (m->is_static) {
				std::string head = static_path_of(m->object.get());
				return head.empty() ? head : head + "::" + std::string(m->member);
			}
		}
		return {};
	}

	struct namespace_store_target {
		script_value* cell = nullptr;   // the scope's own cell; null names a host-registered entry
		bool missing = false;           // the path names a namespace that has no such member
		bool function = false;          // the member is a function the namespace declares: no lvalue
	};

	// math::pi, math::tau and the library's other numbers, which no script can write: null for any other read, and once a script has declared
	// the name (math:: is open: `namespace math { float phi = 1.618; }`), so code compiled over the value rests on the name
	inline const script_value* math_constant(engine& eng, const member_expr& read) {
		if (!read.is_static || read.null_safe || !read.object || read.object->get_type() != node_type::identifier_expr || static_cast<const identifier_expr&>(*read.object).name != "math") { return nullptr; }
		const string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
		const auto space_id = symbols.find("math"), id = symbols.find(read.member);
		if (!space_id || !id || engine_access::declared_names(eng).script_declares(*id)) { return nullptr; }
		const auto& spaces = engine_access::script_namespaces(eng);
		const auto space = spaces.find(*space_id);
		if (space == spaces.end() || !space->second) { return nullptr; }
		const auto entry = space->second->variables.find(*id);
		return entry != space->second->variables.end() && entry->second.is_float() ? &entry->second : nullptr;
	}

	// `path::member` as a namespace member for a store: the scope's cell, a host entry (cell null), a namespace without the
	// member (missing: the read's undefined-name text), or nothing (the path names no namespace: the class ladder decides).
	// Reads only: no name is interned on this path.
	inline std::optional<namespace_store_target> resolve_namespace_store(engine& eng, const member_expr* member, const string_symbolizer& symbols) {
		const std::string path = static_path_of(member->object.get());
		if (path.empty()) {
			return std::nullopt;
		}
		const auto path_id = symbols.find(path);
		if (!path_id) {
			return std::nullopt;
		}
		auto& spaces = engine_access::script_namespaces(eng);
		auto ns_it = spaces.find(*path_id);
		if (ns_it == spaces.end() || !ns_it->second) {
			return std::nullopt;
		}
		script_namespace_data& ns = *ns_it->second;
		const bool function = ns.functions.count(member->member_id) != 0;
		if (ns.scope) {
			if (script_value* cell = ns.scope->get_own_value_ptr(member->member_id)) {
				return namespace_store_target{cell, false, function};
			}
		}
		if (ns.variables.count(member->member_id) != 0) {
			return namespace_store_target{};
		}
		return namespace_store_target{nullptr, true};
	}

	// `path::member` naming nothing that an extern declares: the extern's own text (environment::undefined_text), else nullopt
	JAI_NOINLINE inline std::optional<error_propagator> qualified_extern_missing(const environment& env, std::string_view path, std::string_view member,
	                                                                           const string_symbolizer& symbols) {
		const auto id = symbols.find(std::string(path) + "::" + std::string(member));
		if (!id) { return std::nullopt; }
		const std::string_view text = env.undefined_text(*id, {});
		if (text.empty()) { return std::nullopt; }
		return error_propagator{make_error_code(runtime_error_code::undefined_variable), text, *id, 0};
	}

	JAI_NOINLINE inline std::optional<error_propagator> qualified_extern_missing(const environment& env, const member_expr* member, const string_symbolizer& symbols) {
		const std::string path = static_path_of(member->object.get());
		if (path.empty()) { return std::nullopt; }
		return qualified_extern_missing(env, path, member->member, symbols);
	}

	// `ns::x = v` where ns declares no x: the text a read of ns::x raises
	JAI_NOINLINE inline error_propagator namespace_member_missing(const environment& env, const member_expr* member, string_symbolizer& symbols) {
		if (auto declared = qualified_extern_missing(env, member, symbols)) { return *declared; }
		if (symbols.frozen()) {
			return error_propagator{make_error_code(runtime_error_code::undefined_variable), "Undefined variable", 0, 0};
		}
		return error_propagator{make_error_code(runtime_error_code::undefined_variable), "Undefined variable '{0}'",
			symbols.intern(static_path_of(member->object.get()) + "::" + std::string(member->member)), 0};
	}

	// A program-scope or namespace declaration around the store that makes or writes its cell (both backends): its const mark, and where that
	// moves for code that ran, those units judged again (engine::change_const). A cell written in place is judged before the store; a new one
	// that an extern names, which the extern's unit reads from now on, after it, and a refusal takes it back: the declaration declares nothing
	struct declared_constness {
		engine& eng;
		environment& scope;
		uint64_t id;
		bool is_const;
		const script_value* read = nullptr;   // the cell the name reads before the declaration
		const script_value* held = nullptr;   // the one the declaration writes in place: its unit's, a namespace's whichever unit made it
		bool was_const = false;
		script_value before{std::monostate{}, nullptr};

		declared_constness(engine& a_eng, environment& a_scope, uint64_t a_id, bool a_const) : eng(a_eng), scope(a_scope), id(a_id), is_const(a_const) {
			if (!scope.is_program_scope() || engine_access::parallel_region_active(eng)) { return; }
			read = scope.get_own_value_ptr(id);
			held = !read || scope.parent_raw() ? read : scope.in_place_cell(id);
			was_const = engine_access::const_cell(eng, held ? held : read);
			if (was_const) { before = held_by_const(held ? held : read); }
		}
		checked_result<void> before_store() const {
			if (!held || was_const == is_const) { return {}; }
			return engine_access::change_const(eng, id, engine_access::get_symbolizer(eng)->get_string(id), held, is_const);
		}
		checked_result<void> after_store() const {
			if (!scope.is_program_scope()) { return {}; }
			const script_value* cell = scope.get_env_var_ptr(id);
			engine_access::mark_const_cell(eng, cell, is_const);
			note_const_moved(eng, id, before, is_const ? cell : nullptr);
			if (held || was_const == is_const || !awaited()) { return {}; }
			auto judged = engine_access::change_const(eng, id, engine_access::get_symbolizer(eng)->get_string(id), cell, is_const);
			if (!judged) {
				engine_access::mark_const_cell(eng, cell, false);
				scope.undeclare_variable(id);
			}
			return judged;
		}

	private:
		bool awaited() const {
			if (scope.extern_named(id)) { return true; }
			if (!scope.parent_raw()) { return false; }
			const string_symbolizer& symbols = *engine_access::get_symbolizer(eng);
			for (const auto& [space, ns] : engine_access::script_namespaces(eng)) {
				if (!ns || ns->scope.get() != &scope) { continue; }
				const auto qualified = symbols.find(std::string(symbols.get_string(space)) + "::" + std::string(symbols.get_string(id)));
				return qualified && scope.extern_named(*qualified);
			}
			return false;
		}
	};

} // namespace jai::detail

#endif
