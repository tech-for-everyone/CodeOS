#ifndef BASE_CONTAINERS_SPAN_H_
#define BASE_CONTAINERS_SPAN_H_
/* Minimal span shim for CodeOS Blink port (freestanding, no POSIX).
 * Supports subset used by ported WTF headers. */
#include <stddef.h>
#include <stdint.h>
#include <type_traits>
namespace base {
template <typename T>
class span {
 public:
  using element_type = T;
  using value_type = typename std::remove_cv<T>::type;
  using pointer = T*;
  using reference = T&;
  using iterator = T*;
  using const_iterator = const T*;
  constexpr span() : data_(nullptr), size_(0) {}
  constexpr span(T* data, size_t size) : data_(data), size_(size) {}
  template <typename It>
  constexpr span(It first, It last) : data_(&*first), size_(static_cast<size_t>(last - first)) {}
  template <size_t N>
  constexpr span(T (&arr)[N]) : data_(arr), size_(N) {}
  template <typename U, typename = typename std::enable_if<std::is_convertible<U(*)[], T(*)[]>::value>::type>
  constexpr span(const span<U>& other) : data_(other.data()), size_(other.size()) {}
  constexpr T* data() const { return data_; }
  constexpr size_t size() const { return size_; }
  constexpr size_t size_bytes() const { return size_ * sizeof(T); }
  constexpr bool empty() const { return size_ == 0; }
  constexpr T& operator[](size_t i) const { return data_[i]; }
  constexpr T& front() const { return data_[0]; }
  constexpr T& back() const { return data_[size_ - 1]; }
  constexpr T* begin() const { return data_; }
  constexpr T* end() const { return data_ + size_; }
  constexpr auto rbegin() const { return std::reverse_iterator<T*>(end()); }
  constexpr auto rend() const { return std::reverse_iterator<T*>(begin()); }
  constexpr span first(size_t n) const { return span(data_, n); }
  constexpr span last(size_t n) const { return span(data_ + (size_ - n), n); }
  constexpr span subspan(size_t off, size_t n = static_cast<size_t>(-1)) const {
    return span(data_ + off, n == static_cast<size_t>(-1) ? (size_ - off) : n);
  }
 private:
  T* data_;
  size_t size_;
};
template <typename T>
span(T*, size_t) -> span<T>;
template <typename T, size_t N>
span(T (&)[N]) -> span<T>;
template <typename It>
span(It, It) -> span<typename std::remove_reference<decltype(*std::declval<It>())>::type>;
} // namespace base
#endif
