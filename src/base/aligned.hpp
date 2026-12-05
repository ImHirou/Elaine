// SPDX-License-Identifier: GPL-3.0-or-later
// Aligned blocks of memory. What aligned_new gave goes back through aligned_delete and nothing
// else: on Windows the C runtime's free() does not take them (there is no aligned_alloc there,
// only a pair of its own). Apart from base/platform.hpp because ByteBuf and the rings need it and
// are included everywhere: this file brings in nothing.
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
#else
inline void* aligned_new(usize align, usize bytes) { return std::aligned_alloc(align, bytes); }
inline void aligned_delete(void* p) { std::free(p); }
#endif

}  // namespace base
