#pragma once

#ifndef __JAISCRIPT_DETAIL_HOST_ENUM_HPP__
#define __JAISCRIPT_DETAIL_HOST_ENUM_HPP__

// C++ enums a host names to scripts (jai::enum_registrar, core/registrar.hpp): a script enum whose numbers come from C++
// (docs/site/embedding/02-dynamic-binder.html "C++ enums")

#include <jaiscript/jaiscript_fwd.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <typeindex>
#include <vector>

namespace jai::detail {

	// A registered C++ enum: its script name, its values' names and numbers in the listed order, whether it is an enum_flags, and its
	// storage, through which a JAI_PROPERTY of it is read and written. Program-wide, filled at program start
	struct host_enum {
		std::string name;
		std::vector<std::string> names;
		std::vector<int64_t> numbers;
		bool flags = false;
		uint8_t size = 0;
		bool is_signed = false;
	};
	void register_host_enum(std::type_index a_type, host_enum a_enum);
	// null for a C++ enum no registrar names
	const host_enum* find_host_enum(std::type_index a_type) noexcept;
	// bind_registrar's entry: the registration checked, the enum declared in the engine as `enum E {...}` declares it
	void declare_host_enum(engine& a_engine, std::type_index a_type);
	// A C++ archive's text for a registered enum's value: a name, an enum_flags' names joined by | or {}; serialization_error for a text
	// that names no value
	int64_t host_enum_named(std::type_index a_type, std::string_view a_text);

	// A C++ enum crossing into script: a registered enum's value carries its type in the engine, any other enum is its int
	script_value host_enum_value(int64_t a_number, engine* a_engine, std::type_index a_type);
	// A script value crossing into a C++ enum: a registered enum takes its own values only, as a script enum's slot does; any other
	// enum takes an int
	int64_t host_enum_argument(const script_value& a_value, engine* a_engine, std::type_index a_type);

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_HOST_ENUM_HPP__
