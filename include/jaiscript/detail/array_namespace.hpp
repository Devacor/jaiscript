#pragma once
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/element_access.hpp>

namespace jai::detail {
	// A transform whose container argument is a declared container reference over an untyped container: the receiver its method takes
	// (untyped_referent_receiver: the elements the method touches held, a storing transform's container under the declared type), a method
	// that calls back per element run as its untyped instantiation (execution_backend::untyped_transform); the copy a storing transform
	// returns keeps the container's own type
	inline bool untyped_transform_argument(const script_value& a_argument) {
		return a_argument.raw_storage_index() == script_value::TYPEID_REFERENCE && &a_argument.deref_elements() == &a_argument;
	}
	JAI_NOINLINE inline checked_result<script_value> untyped_namespace_transform(bool a_map, uint64_t a_member, std::string_view a_name, const script_value& a_argument,
	                                                                           const std::vector<script_value>& a_arguments, engine* a_engine) {
		const type_info& declared = untyped_referent_declared(a_argument);
		script_value input = untyped_referent_receiver(a_argument, a_name, a_engine, [] { return true; });
		auto result = engine_access::calling_backend(*a_engine)->untyped_transform(a_map, a_member, declared, input, a_arguments);
		if (input.type_info_raw() == &declared && result && (result.value().is_array() || result.value().is_map())) { result.value().set_type_info(a_argument.deref().get_type_info()); }
		return result;
	}

	inline void register_array_namespace(engine& a_engine) {
		const uint64_t space_id = engine_access::symbolize(a_engine, "array");
		auto& ns = engine_access::script_namespaces(a_engine)[space_id];
		if (!ns) { ns = std::make_shared<script_namespace_data>(); }
		struct Transform { const char* name; uint8_t minimum; uint8_t maximum; };
		for (const auto transform : {Transform{"append", 2, 2}, Transform{"concat", 2, 2}, Transform{"slice", 1, 3},
			Transform{"filter", 2, 2}, Transform{"map", 2, 2}, Transform{"sort", 1, 2}, Transform{"reverse", 1, 1},
			Transform{"resize", 2, 3}, Transform{"fill", 2, 2}}) {
			const uint64_t member = engine_access::symbolize(a_engine, transform.name);
			ns->signatures[member] = {transform.minimum, transform.maximum, {script_value_type::jai_array_type}, script_value_type::jai_array_type, std::string_view(transform.name) != "map", {}, true, true};
			engine_access::set_namespace_entry(a_engine, space_id, member, script_value::make_function([engine = &a_engine, member, transform](const std::vector<script_value>& a_args) -> checked_result<script_value> {
				if (a_args.size() < transform.minimum || a_args.size() > transform.maximum) {
					return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "Incorrect argument count for array namespace transform");
				}
				if (!a_args[0].is_array()) { return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), "array namespace transforms require an array"); }
				std::vector<script_value> arguments;
				arguments.reserve(a_args.size() - 1);
				for (size_t i = 1; i < a_args.size(); ++i) { arguments.push_back(a_args[i].deref()); }
				if (untyped_transform_argument(a_args[0])) [[unlikely]] { return untyped_namespace_transform(false, member, transform.name, a_args[0], arguments, engine); }
				script_value input = a_args[0].deref();
				return engine_access::calling_backend(*engine)->array_transform(member, input, arguments);
			}, &a_engine));
		}
	}

	// map::filter(m, predicate) returns the kept entries as a new map, m.filter(predicate) keeps them in m; map::merge(m, other)
	// returns both as a new map, m.merge(other) puts other's entries into m
	inline void register_map_namespace(engine& a_engine) {
		const uint64_t space_id = engine_access::symbolize(a_engine, "map");
		auto& ns = engine_access::script_namespaces(a_engine)[space_id];
		if (!ns) { ns = std::make_shared<script_namespace_data>(); }
		for (const char* name : {"filter", "merge"}) {
			const uint64_t member = engine_access::symbolize(a_engine, name);
			ns->signatures[member] = {2, 2, {script_value_type::jai_map_type}, script_value_type::jai_map_type, true, {}, true, true};
			engine_access::set_namespace_entry(a_engine, space_id, member, script_value::make_function([engine = &a_engine, member, name](const std::vector<script_value>& a_args) -> checked_result<script_value> {
				if (a_args.size() != 2) {
					return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "Incorrect argument count for map namespace transform");
				}
				if (!a_args[0].is_map()) { return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), "map namespace transforms require a map"); }
				std::vector<script_value> arguments{a_args[1].deref()};
				if (untyped_transform_argument(a_args[0])) [[unlikely]] { return untyped_namespace_transform(true, member, name, a_args[0], arguments, engine); }
				script_value input = a_args[0].deref();
				return engine_access::calling_backend(*engine)->map_transform(member, input, arguments);
			}, &a_engine));
		}
	}
}
