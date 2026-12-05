// SPDX-License-Identifier: GPL-3.0-or-later
// Aligned blocks of memory. What aligned_new gave goes back through aligned_delete and nothing
// else: on Windows the C runtime's free() does not take them (there is no aligned_alloc there,
// only a pair of its own). Apart from base/platform.hpp because ByteBuf and the rings need it and
// are included everywhere: this file brings in nothing.
//
// aligned_realloc is realloc for such a block, for memory whose alignment stopped mattering (a
// chunk's frame, which is a ByteBuf's storage or a block of its own, and only ever copied out):
// the system's realloc where that takes any block, which keeps the bytes and not the alignment.
#pragma once

#include <cstdlib>

#include "base/types.hpp"

#if defined(_WIN32)
#include <malloc.h>
#endif

namespace base {

#if defined(_WIN32)
inline void* aligned_new(usize align, usize bytes) { return _aligned_malloc(bytes, align); }
inline void aligned_delete(void* p) { _aligned_free(p); }
inline void* aligned_realloc(void* p, usize align, usize bytes) { return _aligned_realloc(p, bytes, align); }
#else
inline void* aligned_new(usize align, usize bytes) { return std::aligned_alloc(align, bytes); }
inline void aligned_delete(void* p) { std::free(p); }
inline void* aligned_realloc(void* p, usize, usize bytes) { return std::realloc(p, bytes); }
#endif

}  // namespace base
