#pragma once

#ifndef __JAISCRIPT_DETAIL_STRING_JOIN_HPP__
#define __JAISCRIPT_DETAIL_STRING_JOIN_HPP__

// A string's `+` joins text, as std::string's does: a char beside a string joins as its character, and a class value or handle whose
// class declares to_string() joins as that text. Anything else beside a string is an error with one text, at load where the checker
// knows both types and at run time otherwise. A template string's own `+` (token::joins_text) makes its splice text instead. Shared
// by both backends and the untrusted templates.

#include <jaiscript/core/value.hpp>
#include <jaiscript/core/checked_result.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <optional>

namespace jai::detail {

	// "x" + v, v no string: the refusal, or nullopt when v joins (a char, a utf8_string, an object whose class declares to_string();
	// one declared explicit is refused as C++'s std::string s = "x" + v is). A template string's own + asks for the display text and
	// never comes here (class_registry.cpp)
	std::optional<checked_result<script_value>> string_join_refused(const script_value& l, const script_value& r, engine* eng);

	JAI_NOINLINE inline checked_result<script_value> string_plus_refused(size_t li, size_t ri) {
		static constexpr const char* k_string_left[] = {
			"cannot apply '+' to 'string' and 'null': stringify it with to_string(x) or `${x}`",
			"cannot apply '+' to 'string' and 'int': stringify it with to_string(x) or `${x}`",
			"cannot apply '+' to 'string' and 'float': stringify it with to_string(x) or `${x}`",
			"",
			"",
			"cannot apply '+' to 'string' and 'bool': stringify it with to_string(x) or `${x}`"};
		static constexpr const char* k_string_right[] = {
			"cannot apply '+' to 'null' and 'string': stringify it with to_string(x) or `${x}`",
			"cannot apply '+' to 'int' and 'string': stringify it with to_string(x) or `${x}`",
			"cannot apply '+' to 'float' and 'string': stringify it with to_string(x) or `${x}`",
			"",
			"",
			"cannot apply '+' to 'bool' and 'string': stringify it with to_string(x) or `${x}`"};
		const char* text = li == script_value::TYPEID_STRING ? k_string_left[ri] : k_string_right[li];
		return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), text);
	}

} // namespace jai::detail

#endif
