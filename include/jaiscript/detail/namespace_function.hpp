#pragma once

#ifndef __JAISCRIPT_DETAIL_NAMESPACE_FUNCTION_HPP__
#define __JAISCRIPT_DETAIL_NAMESPACE_FUNCTION_HPP__

// A namespace function's name is a cell of its namespace's scope (C++ [basic.lookup.unqual]: a body finds its namespace's
// members by their bare names, the enclosing namespaces' next, the globals last). The cell holds what a program-scope declaration
// of the same declarations holds: one declaration's function, or the overload set of several, each a function over its unit's view
// of the namespace (namespace_view; a coroutine's declaration mints its handle over it). A call no declaration takes falls to a
// static method of a class sharing the namespace's name, else the overload miss. Shared VERBATIM by the vm and the interpreter.

#include <jaiscript/core/coroutine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/overload_resolution.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/namespace_scope.hpp>
#include <memory>
#include <vector>

namespace jai::detail {

	// The static method of a class sharing the namespace's name that a call of its member no declaration takes runs instead, or null
	inline const script_value* namespace_static_fallback(engine& eng, const namespace_member& home) {
		if (auto class_var = engine_access::get_global_environment(eng)->get(home.class_var); class_var && class_var.value().is_object()) {
			auto holder = class_var.value().get_object_holder();
			if (holder && holder->type_name() == "class_definition") {
				const script_value* static_method = static_cast<class_definition*>(holder->host_object().get())->find_static_method_in_chain(home.member);
				if (static_method && static_method->is_function()) { return static_method; }
			}
		}
		return nullptr;
	}

	// A call of a namespace's member no declaration takes: the static method namespace_static_fallback finds, else the overload miss
	JAI_NOINLINE inline checked_result<script_value> namespace_call_miss(engine& eng, const namespace_member& home, const std::vector<script_value>& args) {
		if (const script_value* static_method = namespace_static_fallback(eng, home)) {
			const script_value held = *static_method;
			const script_function& func = held.as_function();
			return engine_access::active_run_pins(eng) ? call_function_value(func, args) : func(args);
		}
		return overload_miss(make_error_code(runtime_error_code::not_a_function), home.member, args.data(), args.size(), &eng);
	}

	// One declaration of a namespace as the function a program-scope declaration of it mints, over its unit's view of the namespace
	inline std::shared_ptr<script_defined_function> namespace_declaration_function(const std::shared_ptr<function_decl>& decl, const std::shared_ptr<environment>& env,
	                                                                                 const namespace_member& home) {
		auto fn = std::make_shared<script_defined_function>(decl->name, shared_parameters_for(decl.get()), decl->return_type, decl->body, env, decl->local_count);
		fn->unit = decl->unit;
		fn->declared = true;
		fn->line = decl->location.line;
		fn->context = decl->context;
		fn->generic_stamp = decl->instance_stamp;
		fn->decl = decl;
		fn->home = home;
		return fn;
	}

	inline script_value namespace_declaration_value(engine& eng, const std::shared_ptr<function_decl>& decl, const std::shared_ptr<script_defined_function>& fn,
	                                                const std::shared_ptr<environment>& env, const namespace_member& home) {
		if (decl->is_coroutine) {   // its call mints a handle over the view
			return script_value::make_function(coroutine_mint{&eng, engine_access::symbolize(eng, "coroutine"), decl, env, home}, &eng);
		}
		script_callable payload;
		payload.kind = script_callable::kind_type::function;
		payload.fn = fn;
		return script_value::make_function(script_function(script_callable_thunk{&eng, std::move(payload)}), &eng);
	}

	// The name's cell takes the namespace's declarations of it as they stand, each minted over its unit's view
	inline void mint_namespace_function(engine& eng, script_namespace_data& ns, uint64_t namespace_id, uint64_t member_id) {
		const auto held = ns.functions.find(member_id);
		if (held == ns.functions.end() || held->second.empty()) { return; }
		const std::vector<std::shared_ptr<function_decl>>& overloads = held->second;
		const namespace_member home{namespace_id, member_id, engine_access::get_symbolizer(eng)->get_class_var_id_with_view(namespace_id).first};
		script_value value(std::monostate{}, &eng);
		if (overloads.size() == 1) {
			const std::shared_ptr<environment> env = namespace_view(eng, namespace_id, overloads[0]->unit);
			value = namespace_declaration_value(eng, overloads[0], namespace_declaration_function(overloads[0], env, home), env, home);
		} else {
			auto set = std::make_shared<function_overload_set>();
			set->name_id = member_id;
			set->home = home;
			for (const auto& decl : overloads) {
				const std::shared_ptr<environment> env = namespace_view(eng, namespace_id, decl->unit);
				set->members.push_back(namespace_declaration_function(decl, env, home));   // a coroutine's: the parameters a call is scored against
				set->values.push_back(namespace_declaration_value(eng, decl, set->members.back(), env, home));
			}
			script_callable payload;
			payload.kind = script_callable::kind_type::overload_set;
			payload.more().overloads = std::move(set);
			value = script_value::make_function(script_function(script_callable_thunk{&eng, std::move(payload)}), &eng);
		}
		namespace_scope(eng, ns, namespace_id)->define(member_id, std::move(value));
		for (const auto& decl : overloads) { note_namespace_member(eng, ns, namespace_id, member_id, decl->unit); }
	}

	// A function the namespace admitted: its name's cell takes the overload set as it stands
	inline void publish_namespace_function(engine& eng, script_namespace_data& ns, uint64_t namespace_id, uint64_t member_id) {
		mint_namespace_function(eng, ns, namespace_id, member_id);
		engine_access::bump_definition_epoch(eng);
	}

	// The cell of the value table of the enum a path names, ns::E or a class's Q::E; null where it names none
	inline checked_result<const script_value*> qualified_enum_cell(engine& eng, const std::string& path, string_symbolizer& symbols, const class_definition* ctx) {
		const script_value* cell = namespace_enum_cell(eng, path, symbols);
		const size_t cut = path.rfind("::");
		if (const auto cls = cell ? nullptr : engine_access::get_class_definition(eng, path.substr(0, cut))) {
			if (const auto named = nested_type_named(eng, *cls, symbols.intern(path.substr(cut + 2)), std::string_view(path).substr(cut + 2), ctx)) {
				if (!*named) { return named->error_value(); }
				cell = engine_access::get_global_environment(eng)->get_value_ptr(named->value());
				if (cell && !cell->deref().is_map()) { cell = nullptr; }   // a class
			}
		}
		return cell;
	}

} // namespace jai::detail

#endif
