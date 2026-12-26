#pragma once

#ifndef __JAISCRIPT_DETAIL_ENUM_FLAGS_HPP__
#define __JAISCRIPT_DETAIL_ENUM_FLAGS_HPP__

// enum_flags values (docs/site/guide/11-kitchen-sink.html "Flags enums"), one body for both backends: a value is an int under its
// type's stamp, and | & ^ between two values of one type and ~ on one give the type, so every result is a value of it

#include <jaiscript/core/value.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <string_view>
#include <vector>

namespace jai::detail {

	// The enum_flags type v is a value of (its stamp, a declared slot's or a var's twin), null for any other value
	JAI_FORCEINLINE const type_info* flags_type_of(const script_value& v) noexcept {
		const type_info* tag = v.type_info_raw();
		return v.raw_storage_index() == script_value::TYPEID_INT && tag && tag->enum_flags ? tag : nullptr;
	}

	// Two ints that are both enums' values: only such a pair has a | & ^ that may give an enum_flags value or refuse (an int beside an enum's
	// value gives an int); an int's stamp answers at its first test
	JAI_FORCEINLINE bool enum_pair(const script_value& left, const script_value& right) noexcept {
		const type_info* lt = left.type_info_raw();
		if (!lt || !lt->is_enum) { return false; }
		const type_info* rt = right.type_info_raw();
		return rt && rt->is_enum;
	}

	// | & ^ over two enums' values: of two values of one enum_flags type the type's value, beside another enum's value (another flags
	// type's or an enum's) the error; two plain enums' values give the int
	JAI_NOINLINE inline checked_result<script_value> enum_bitwise_result(const script_value& left, const script_value& right, script_int bits,
	                                                                      std::string_view mixed_text, engine* eng) {
		const type_info* lt = left.type_info_raw();
		const type_info* rt = right.type_info_raw();
		script_value result(bits, eng);
		if (lt->enum_flags || rt->enum_flags) {
			if (lt->enum_value_type != rt->enum_value_type) {
				return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), mixed_text, lt->enum_value_type->id, rt->enum_value_type->id);
			}
			result.set_type_info(lt->enum_value_type);
		}
		return result;
	}

	// ~x on an int: its complement; on an enum_flags value the complement within the bits its type declares, a value of the type
	inline script_value complement(const script_value& operand, engine* eng) {
		const script_int bits = operand.unchecked_as_int();
		if (const type_info* flags = flags_type_of(operand)) [[unlikely]] {
			script_value result(static_cast<script_int>(~bits & flags->enum_mask), eng);
			result.set_type_info(flags->enum_value_type);
			return result;
		}
		return script_value(static_cast<script_int>(~bits), eng);
	}

	// The methods an enum_flags value answers: contains(f) one argument, contains_any, contains_all and contains_none one or more,
	// empty() none; every argument a value of the receiver's type, a combination too
	enum class flags_method : uint8_t { none, contains, contains_any, contains_all, contains_none, empty };
	inline flags_method flags_method_of(std::string_view name) noexcept {
		if (name == "contains") { return flags_method::contains; }
		if (name == "contains_any") { return flags_method::contains_any; }
		if (name == "contains_all") { return flags_method::contains_all; }
		if (name == "contains_none") { return flags_method::contains_none; }
		return name == "empty" ? flags_method::empty : flags_method::none;
	}
	inline bool flags_method_arity(flags_method m, size_t argc) noexcept {
		return m == flags_method::empty ? argc == 0 : m == flags_method::contains ? argc == 1 : argc >= 1;
	}
	inline std::string_view flags_arity_text(flags_method m) noexcept {
		switch (m) {
			case flags_method::contains: return "'contains' on '{0}' takes exactly one argument";
			case flags_method::contains_any: return "'contains_any' on '{0}' takes at least one argument";
			case flags_method::contains_all: return "'contains_all' on '{0}' takes at least one argument";
			case flags_method::contains_none: return "'contains_none' on '{0}' takes at least one argument";
			default: return "'empty' on '{0}' takes no arguments";
		}
	}
	inline std::string_view flags_argument_text(flags_method m) noexcept {
		switch (m) {
			case flags_method::contains: return "'contains' takes values of '{0}', not '{1}'";
			case flags_method::contains_any: return "'contains_any' takes values of '{0}', not '{1}'";
			case flags_method::contains_all: return "'contains_all' takes values of '{0}', not '{1}'";
			default: return "'contains_none' takes values of '{0}', not '{1}'";
		}
	}

	// receiver.m(args...) on an enum_flags value: the answer, or the arity's or an argument's error (the checker's texts at load)
	JAI_NOINLINE inline checked_result<script_value> call_flags_method(flags_method m, const script_value& receiver, const script_value* args, size_t argc,
	                                                                    engine* eng) {
		const type_info& type = *receiver.type_info_raw();
		const uint64_t named = type.enum_value_type->id;
		if (!flags_method_arity(m, argc)) {
			return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), flags_arity_text(m), named);
		}
		script_int wanted = 0;
		for (size_t k = 0; k < argc; ++k) {
			const script_value& a = args[k].deref();
			const type_info* at = a.type_info_raw();
			const bool enum_value = a.raw_storage_index() == script_value::TYPEID_INT && at && at->is_enum;
			if (!enum_value || !type.enum_owns(at)) {
				const uint64_t given = enum_value ? at->enum_value_type->id : engine_access::get_symbolizer(*eng)->intern(base_type_spelling(a.type()));
				return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), flags_argument_text(m), named, given);
			}
			wanted |= a.unchecked_as_int();
		}
		const script_int held = receiver.unchecked_as_int();
		switch (m) {
			case flags_method::contains: case flags_method::contains_all: return script_value((held & wanted) == wanted, eng);
			case flags_method::contains_any: return script_value((held & wanted) != 0, eng);
			case flags_method::contains_none: return script_value((held & wanted) == 0, eng);
			default: return script_value(held == 0, eng);
		}
	}

	// A flags method named by a member read, as the function its call takes (the receiver copied: a flags value is a value)
	inline script_value flags_bound_method(flags_method m, const script_value& receiver, engine* eng) {
		script_function bound = [m, recv = receiver, eng](const std::vector<script_value>& args) -> checked_result<script_value> {
			return call_flags_method(m, recv, args.data(), args.size(), eng);
		};
		return script_value::make_function(std::move(bound), eng);
	}

}

#endif // __JAISCRIPT_DETAIL_ENUM_FLAGS_HPP__
