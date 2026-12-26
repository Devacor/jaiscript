#pragma once

#ifndef __JAISCRIPT_DETAIL_CONVERSION_OPERATOR_HPP__
#define __JAISCRIPT_DETAIL_CONVERSION_OPERATOR_HPP__

#include <cstdint>
#include <string>
#include <string_view>

namespace jai::detail {

	// A class's conversion as C++ spells it (operator int()) and as JaiScript stores it (int to_int()): one method under the to_*
	// name, which every conversion path reads; the spelling is kept for what a text shows (function_decl::conversion_spelling)
	inline constexpr uint8_t conversion_none = 0, conversion_int = 1, conversion_float = 2, conversion_bool = 3, conversion_string = 4;

	inline std::string_view conversion_method_name(uint8_t kind) {
		switch (kind) {
			case conversion_int: return "to_int";
			case conversion_float: return "to_float";
			case conversion_bool: return "to_bool";
			case conversion_string: return "to_string";
			default: return {};
		}
	}

	inline std::string_view conversion_operator_text(uint8_t kind) {
		switch (kind) {
			case conversion_int: return "operator int";
			case conversion_float: return "operator float";
			case conversion_bool: return "operator bool";
			case conversion_string: return "operator string";
			default: return {};
		}
	}

	// An implicit use of an explicit conversion (a typed slot, an argument, a return, "x" + v): the run time's text, {0} the class,
	// and the remedy the checker adds to its own
	inline const char* explicit_conversion_text(uint8_t kind) {
		switch (kind) {
			case conversion_int: return "Cannot convert '{0}' implicitly: operator int() is explicit; write cast<int>(x)";
			case conversion_float: return "Cannot convert '{0}' implicitly: operator float() is explicit; write cast<float>(x)";
			case conversion_bool: return "Cannot convert '{0}' implicitly: operator bool() is explicit; write cast<bool>(x)";
			default: return "Cannot convert '{0}' implicitly: operator string() is explicit; write cast<string>(x)";
		}
	}
	inline std::string_view explicit_conversion_remedy(uint8_t kind) {
		std::string_view text = explicit_conversion_text(kind);
		return text.substr(text.find(": ") + 2);
	}
	// An explicit converting constructor an implicit use reached: {0} the source's type, {1} the constructor and its remedy
	inline constexpr const char* explicit_constructor_text = "Cannot convert '{0}' implicitly: {1}";
	inline std::string explicit_constructor_remedy(std::string_view class_name, std::string_view parameter_type) {
		return std::string(class_name) + "(" + std::string(parameter_type) + ") is explicit; write " + std::string(class_name) + "(x)";
	}

	inline uint8_t conversion_of_method(std::string_view name) {
		if (name == "to_int") { return conversion_int; }
		if (name == "to_float") { return conversion_float; }
		if (name == "to_bool") { return conversion_bool; }
		if (name == "to_string") { return conversion_string; }
		return conversion_none;
	}

}

#endif
