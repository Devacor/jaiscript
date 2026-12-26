#pragma once

#ifndef __JAISCRIPT_DETAIL_ENUM_VALUE_HPP__
#define __JAISCRIPT_DETAIL_ENUM_VALUE_HPP__

// `E::v` on an enum (C++ scoped access): the enum declaration defines E as a map<string, int> of its values, and both backends
// read the value through it with this kernel

#include <jaiscript/core/value.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace jai::detail {

	// An enum's value table (a map<string,int>) holding each value stamped with its type: what a declaration of the enum, or a host's
	// jai::enum_registrar, defines its name as
	inline script_value enum_table(type_info* type, const std::vector<std::string>& names, const std::vector<int64_t>& numbers, engine* eng) {
		script_value table = script_value::make_map(engine_access::get_type_info_string(*eng), engine_access::get_type_info_int(*eng), eng);
		auto& entries = const_cast<script_map&>(table.as_map());
		for (size_t i = 0; i < names.size(); ++i) {
			script_value number(static_cast<script_int>(numbers[i]), eng);
			number.set_type_info(type);
			entries[script_value(names[i], eng)] = std::move(number);
		}
		entries.mark_enum_values();
		return table;
	}

	// The declaration's run: the enum's name becomes a type, and its value table holds each value stamped with it
	inline script_value enum_value_table(const enum_decl& decl, engine* eng) {
		std::vector<std::string> names;
		names.reserve(decl.values.size());
		for (const auto& value : decl.values) { names.emplace_back(value.first); }
		type_info* type = engine_access::note_enum(*eng, decl.name_id, decl.name, decl.numbers, names, decl.is_flags);
		return enum_table(type, names, decl.numbers, eng);
	}

	// An enum declared again as the other kind (enum <-> enum_flags) is a retype (detail/redeclaration.hpp): its object type, whose kind
	// the code checked against it rests on (expression enum_kind), else null. Both backends ask ahead of the table
	inline type_info* enum_kind_retyped(engine& eng, const enum_decl& decl) {
		type_info* kind = engine_access::get_type_info_object(eng, std::string(decl.name));
		return kind && kind->is_enum && kind->enum_flags != decl.is_flags ? kind : nullptr;
	}
	// The refusal while running code rests on the old kind, in the retype's text ("from enum to enum_flags")
	inline checked_result<void> refuse_enum_kind(engine& eng, const enum_decl& decl, type_info* kind) {
		return engine_access::refuse_retype(eng, decl.name_id, name_binding::origin_enum, decl.name, kind, kind, decl.is_flags ? "enum_flags" : "enum", decl.is_flags ? "enum" : "enum_flags");
	}

	// E::v where no table of E is in reach: a function's own enum read in a lambda or a function it declares, which capture no type
	// (C++). The enum's type holds its names and numbers, so the value is the one its table holds; none when the type is no enum's
	inline std::optional<checked_result<script_value>> enum_type_value(engine& eng, uint64_t enum_id, std::string_view member, uint64_t member_id) {
		const type_info* type = engine_access::is_enum_name(eng, enum_id) ? engine_access::get_type_info_object(eng, enum_id) : nullptr;
		if (!type || !type->is_enum || !type->enum_value_type) { return std::nullopt; }
		for (size_t i = 0; i < type->enum_names.size() && i < type->enum_numbers.size(); ++i) {
			if (type->enum_names[i] != member) { continue; }
			script_value number(static_cast<script_int>(type->enum_numbers[i]), &eng);
			number.set_type_info(type->enum_value_type);
			return checked_result<script_value>(std::move(number));
		}
		return checked_result<script_value>(make_error_code(runtime_error_code::member_not_found), "No value '{1}' in enum '{0}'", enum_id, member_id);
	}

	// An enum slot's default: the first declared value; an enum_flags' none
	inline script_value enum_default_value(const type_info_ptr& type, engine* eng) {
		script_value number(static_cast<script_int>(type->enum_flags || type->enum_numbers.empty() ? 0 : type->enum_numbers.front()), eng);
		number.set_type_info(type->enum_value_type);
		return number;
	}

	inline checked_result<script_value> enum_scoped_value(const script_map& values, uint64_t enum_id, std::string_view member,
	                                                      uint64_t member_id, engine* eng) {
		auto it = values.find(script_value(std::string(member), eng));
		if (it == values.end()) {
			return checked_result<script_value>(make_error_code(runtime_error_code::member_not_found), "No value '{1}' in enum '{0}'",
			                                    enum_id, member_id);
		}
		return it->second;
	}

	// A dot on an enum's own table reads a declared value before a map method of the same name (E.size, E.contains); a call of
	// the name is the method
	inline bool enum_table_declares(const script_value& table, std::string_view member) {
		const script_map& values = table.unchecked_as_map();
		return values.enum_values() && values.find(map_string_key_probe{member}) != values.end();
	}

	// The name a range-for's range is, bare or `::`-qualified (its last name); empty for any other expression, and for a local or a
	// parameter (no enum is one: a reference to an enum's table under the enum's own name is still the map it refers to)
	inline std::string_view range_name(const expression& range) noexcept {
		if (range.get_type() == node_type::identifier_expr) {
			const auto& named = static_cast<const identifier_expr&>(range);
			return named.binding.is_local() ? std::string_view{} : named.name;
		}
		if (range.get_type() == node_type::member_expr && static_cast<const member_expr&>(range).is_static) { return static_cast<const member_expr&>(range).member; }
		return {};
	}

	// The enum a range-for walks: its range is the enum's own name and `value` that enum's value table, or `value` is an enum_flags
	// value (its flags). A table reached any other way (a reference under another name, a parameter, a copy) is walked as the map it is
	inline const type_info* enum_walked(std::string_view range_name, const script_value& value) noexcept {
		if (value.raw_storage_index() == script_value::TYPEID_INT) {
			const type_info* tag = value.type_info_raw();
			return tag && tag->enum_flags ? tag : nullptr;
		}
		if (value.raw_storage_index() != script_value::TYPEID_MAP) { return nullptr; }
		const script_map& table = value.unchecked_as_map();
		if (!table.enum_values() || table.empty()) { return nullptr; }
		const type_info* type = table.begin()->second.type_info_raw();
		if (!type || !type->is_enum) { return nullptr; }
		const std::string_view name = type->type_name;   // ns::Axis is named by its last name, a function's own enum (f().Kind) by all of it
		const size_t scope = name.rfind("::");
		return range_name == name || range_name == enum_decl::written_name(name) || (scope != std::string_view::npos && name.substr(scope + 2) == range_name) ? type : nullptr;
	}

	// What the walk runs over, an array the range-for's own array loop takes: the enum's values in declaration order, each number
	// once (a name that repeats an earlier number adds none), or for a two-name binding every declared name beside its value; over an
	// enum_flags value (`range` an int) only the flags it holds
	inline script_value enum_walk(const type_info& type, bool entries, engine* eng, const script_value& range) {
		const std::vector<int64_t>& numbers = type.enum_numbers;
		const bool held_only = range.raw_storage_index() == script_value::TYPEID_INT;
		script_value walk = script_value::make_array(entries ? nullptr : engine_access::get_type_info_object(*eng, type.id), eng, numbers.size());
		auto& items = walk.as_array();
		for (size_t i = 0; i < numbers.size(); ++i) {
			if (held_only && (range.unchecked_as_int() & numbers[i]) == 0) { continue; }
			script_value number(static_cast<script_int>(numbers[i]), eng);
			number.set_type_info(type.enum_value_type);
			if (entries) {
				script_value entry = script_value::make_array(nullptr, eng, 2);
				entry.as_array().push_back(script_value(type.enum_names[i], eng));
				entry.as_array().push_back(std::move(number));
				items.push_back(std::move(entry));
			} else if (std::find(numbers.begin(), numbers.begin() + i, numbers[i]) == numbers.begin() + i) {
				items.push_back(std::move(number));
			}
		}
		return walk;
	}

	// An enum's value: an int under its enum's stamp (a declared slot's enum_value_type, a var's twin var_type)
	JAI_FORCEINLINE bool stamped_enum(const script_value& value) noexcept {
		const type_info* const tag = value.type_info_raw();
		return tag && tag->is_enum;
	}

	// Arithmetic's int over the int `target` holds, written where it lives under the stamp it has: a compound assignment, ++ and -- leave
	// what `x = x op e` leaves. A var's enum takes it as a plain int under the engine's any. false: a slot declared an enum, where
	// nothing is written: the int is no value of it, and the caller's store through the slot's type raises the assignment's text
	JAI_FORCEINLINE bool land_int_result(script_value& target, script_int result, engine* eng) noexcept {
		const type_info* const tag = target.type_info_raw();
		if (tag && tag->is_enum) [[unlikely]] {
			if (!tag->dynamic_slot) { return false; }
			target.unchecked_land_trivial(script_value::TYPEID_INT, static_cast<int64_t>(result), engine_access::get_type_info_any(*eng));
			return true;
		}
		target.unchecked_set_int_payload(result);
		return true;
	}

}

#endif // __JAISCRIPT_DETAIL_ENUM_VALUE_HPP__
