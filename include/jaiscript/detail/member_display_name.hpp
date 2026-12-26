#pragma once

#ifndef __JAISCRIPT_DETAIL_MEMBER_DISPLAY_NAME_HPP__
#define __JAISCRIPT_DETAIL_MEMBER_DISPLAY_NAME_HPP__

#include <string>
#include <string_view>

namespace jai::detail {

	// A member as its class lists it and as a text about a call names it: a generic method's instance is declared under its
	// class's name (Pair<string, int>::conv<int>, so no derived class's instance overrides it) and shown bare with its type
	// arguments (conv<int>), as a plain method is; any other member's name as it is. It reads a member's name only: a
	// function's may be a namespaced class's (kit::Crate<int>, its constructor), which function_decl::shown_name tells apart
	inline std::string_view member_display_name(std::string_view name) {
		size_t cut = std::string_view::npos;
		int angles = 0;
		for (size_t i = 0; i + 1 < name.size(); ++i) {
			if (name[i] == '<') { ++angles; }
			else if (name[i] == '>') { --angles; }
			else if (angles == 0 && name[i] == ':' && name[i + 1] == ':') { cut = i + 2; }
		}
		return cut == std::string_view::npos || name.find('<', cut) == std::string_view::npos ? name : name.substr(cut);
	}

	inline bool const_symbol_name(std::string_view name) {
		const char first = name.empty() ? 'a' : name.front();
		return !((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') || first == '_');
	}
	// The method as a text names it: an operator by its C++ spelling (operator+, operator[], operator()), anything else by its name
	inline std::string const_method_display(std::string_view name) {
		return const_symbol_name(name) ? "operator" + std::string(name) : std::string(member_display_name(name));
	}
	// A method a use runs without naming it: an operator, a conversion or a key's hash
	inline bool operator_method_name(std::string_view name) {
		return const_symbol_name(name) || name == "to_int" || name == "to_float" || name == "to_bool" || name == "to_char" || name == "to_string" || name == "hash";
	}

}

#endif
