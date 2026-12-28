#pragma once

#ifndef __JAISCRIPT_DETAIL_ROLLBACK_RULES_HPP__
#define __JAISCRIPT_DETAIL_ROLLBACK_RULES_HPP__

#include <jaiscript/core/class_definition.hpp>
#include <jaiscript/detail/engine_access.hpp>

#include <memory>
#include <utility>

namespace jai::detail {
	template <class T> std::shared_ptr<void> rollback_copy(const void* a_object) { return std::make_shared<T>(*static_cast<const T*>(a_object)); }
	template <class T> void rollback_restore(void* a_object, void* a_copied) { *static_cast<T*>(a_object) = std::move(*static_cast<T*>(a_copied)); }
	template <class T> size_t rollback_bytes(const void*) { return sizeof(T); }

	// A value whose copy is all of its state
	template <class T> inline constexpr class_definition::rollback_rule k_rollback_by_copy {&rollback_copy<T>, &rollback_restore<T>, nullptr, &rollback_bytes<T>};

	inline void set_rollback_rule(engine& a_engine, const char* a_class, const class_definition::rollback_rule& a_rule) {
		engine_access::get_class_definition(a_engine, a_class)->set_rollback_rule(&a_rule);
	}
}

#endif // __JAISCRIPT_DETAIL_ROLLBACK_RULES_HPP__
