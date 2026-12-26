#pragma once

#ifndef __JAISCRIPT_DETAIL_NAMESPACE_MEMBER_HPP__
#define __JAISCRIPT_DETAIL_NAMESPACE_MEMBER_HPP__

#include <cstdint>

namespace jai::detail {

	// A namespace function's place (detail/namespace_function.hpp): its namespace, its name, and the class variable of a class sharing
	// the namespace's name, whose static method takes a call no declaration of the name takes; space 0 for every other function
	struct namespace_member {
		uint64_t space = 0;
		uint64_t member = 0;
		uint64_t class_var = 0;
	};

} // namespace jai::detail

#endif
