#ifndef THIRD_PARTY_BLINK_RENDERER_PLATFORM_WTF_ALLOCATOR_ALLOCATOR_H_
#define THIRD_PARTY_BLINK_RENDERER_PLATFORM_WTF_ALLOCATOR_ALLOCATOR_H_
/* CodeOS Blink-port shim (no POSIX, no PartitionAlloc).
 * Preserves common WTF macros so ported Blink headers can compile. */
#include <stddef.h>
#include <new>

#define DISALLOW_NEW() \
 public: \
  using IsDisallowNewMarker [[maybe_unused]] = int; \
  void* operator new(size_t, void* location) { return location; } \
 private: \
  void* operator new(size_t) = delete; \
 public: \
  static void _disallow_new_semicolon_() {}

#define STATIC_ONLY(Type) \
  Type() = delete; \
  Type(const Type&) = delete; \
  Type& operator=(const Type&) = delete; \
  void* operator new(size_t) = delete; \
  void* operator new(size_t, void*) = delete

#define USING_FAST_MALLOC(Type) \
 public: \
  void* operator new(size_t size) { return ::operator new(size); } \
  void operator delete(void* p) { ::operator delete(p); } \
  void* operator new[](size_t size) { return ::operator new[](size); } \
  void operator delete[](void* p) { ::operator delete[](p); } \
  void* operator new(size_t, void* location) { return location; } \
 private: \
  static void _using_fast_malloc_semicolon_() {}

#endif
