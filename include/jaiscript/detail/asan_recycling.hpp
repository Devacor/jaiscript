// What an AddressSanitizer build needs of the library's recyclers. A free list hands a block out
// again at the next mint, where no shadow byte can tell a stale pointer from the new owner's: under ASAN it frees to the
// allocator instead, whose quarantine holds the block. A buffer that is kept poisons the part nothing may read.
// Every other build gets two macros that expand to nothing and no declaration.

#ifndef __JAISCRIPT_DETAIL_ASAN_RECYCLING_HPP__
#define __JAISCRIPT_DETAIL_ASAN_RECYCLING_HPP__

#if defined(__SANITIZE_ADDRESS__)
#define JAISCRIPT_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define JAISCRIPT_ASAN 1
#endif
#endif

#ifdef JAISCRIPT_ASAN
#include <sanitizer/asan_interface.h>
// in a recycler's own test: `!JAI_ASAN_FREES_RECYCLED_BLOCKS && room` parks a block only where no sanitizer watches
#define JAI_ASAN_FREES_RECYCLED_BLOCKS true
#define JAI_ASAN_POISON_DEAD(a_first, a_bytes) ASAN_POISON_MEMORY_REGION((a_first), (a_bytes))
#define JAI_ASAN_UNPOISON_LIVE(a_first, a_bytes) ASAN_UNPOISON_MEMORY_REGION((a_first), (a_bytes))
#else
#define JAI_ASAN_FREES_RECYCLED_BLOCKS false
#define JAI_ASAN_POISON_DEAD(a_first, a_bytes) ((void)0)
#define JAI_ASAN_UNPOISON_LIVE(a_first, a_bytes) ((void)0)
#endif

#endif // __JAISCRIPT_DETAIL_ASAN_RECYCLING_HPP__
