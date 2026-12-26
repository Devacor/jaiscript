#pragma once

#include <atomic>
#include <cstdint>

namespace jai::detail {

// A plain 32-bit word that parallel lanes share, an instruction among them: std::atomic_ref, or the compiler's builtins where the library has none (libc++: Android NDK, Apple)

inline void shared_word_release(uint32_t& a_word, uint32_t a_value) noexcept {
#if defined(__cpp_lib_atomic_ref)
	std::atomic_ref<uint32_t>(a_word).store(a_value, std::memory_order_release);
#else
	__atomic_store_n(&a_word, a_value, __ATOMIC_RELEASE);
#endif
}

}
