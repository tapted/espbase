#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <type_traits>
#include <utility>

// Zero-allocation singly-linked intrusive list with C++20/26 forward_range support and
// re-entrant removal-safe iteration (`for_each`).
//
// Usage:
//   class Item : public IntrusiveNode<Item> { ... };
//   IntrusiveList<Item> list;
//   list.push_back(item);
//   list.for_each([](Item& it) { ... });  // Safe even if callback removes/destroys items.
//
// Use an optional Tag type when a class participates in multiple lists simultaneously:
//   class Item : public IntrusiveNode<Item, TagA>, public IntrusiveNode<Item, TagB> {};
//   IntrusiveList<Item, TagA> list_a;
//   IntrusiveList<Item, TagB> list_b;

template <typename T, typename Tag = void>
class IntrusiveList;

template <typename T, typename Tag = void>
class IntrusiveNode {
 public:
  constexpr IntrusiveNode() noexcept = default;
  ~IntrusiveNode() = default;

  // Copying or moving a node would duplicate or corrupt intrusive list links.
  IntrusiveNode(const IntrusiveNode&) = delete;
  IntrusiveNode& operator=(const IntrusiveNode&) = delete;
  IntrusiveNode(IntrusiveNode&&) = delete;
  IntrusiveNode& operator=(IntrusiveNode&&) = delete;

 private:
  friend class IntrusiveList<T, Tag>;
  T* next_ = nullptr;
};

template <typename T, typename Tag>
class IntrusiveList {
 public:
  template <bool IsConst>
  class IteratorImpl {
   public:
    using iterator_concept = std::forward_iterator_tag;
    using iterator_category = std::forward_iterator_tag;
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using pointer = std::conditional_t<IsConst, const T*, T*>;
    using reference = std::conditional_t<IsConst, const T&, T&>;

    constexpr IteratorImpl() noexcept = default;
    constexpr IteratorImpl(const IteratorImpl&) noexcept = default;
    constexpr IteratorImpl& operator=(const IteratorImpl&) noexcept = default;
    explicit constexpr IteratorImpl(pointer ptr) noexcept : current_(ptr) {}

    template <bool OtherConst>
      requires(IsConst && !OtherConst)
    constexpr IteratorImpl(const IteratorImpl<OtherConst>& other) noexcept
        : current_(other.current_) {}

    constexpr reference operator*() const noexcept { return *current_; }
    constexpr pointer operator->() const noexcept { return current_; }

    constexpr IteratorImpl& operator++() noexcept {
      if (current_) current_ = IntrusiveList::next_of(current_);
      return *this;
    }

    constexpr IteratorImpl operator++(int) noexcept {
      IteratorImpl tmp = *this;
      ++(*this);
      return tmp;
    }

    friend constexpr bool operator==(const IteratorImpl&, const IteratorImpl&) noexcept = default;

   private:
    friend class IteratorImpl<true>;
    pointer current_ = nullptr;
  };

  using value_type = T;
  using size_type = size_t;
  using difference_type = std::ptrdiff_t;
  using iterator = IteratorImpl<false>;
  using const_iterator = IteratorImpl<true>;

  constexpr IntrusiveList() noexcept = default;

  IntrusiveList(const IntrusiveList&) = delete;
  IntrusiveList& operator=(const IntrusiveList&) = delete;

  constexpr IntrusiveList(IntrusiveList&& other) noexcept
      : head_(std::exchange(other.head_, nullptr)),
        tail_(std::exchange(other.tail_, nullptr)),
        size_(std::exchange(other.size_, 0)) {}

  IntrusiveList& operator=(IntrusiveList&& other) noexcept {
    if (this != &other) {
      clear();
      head_ = std::exchange(other.head_, nullptr);
      tail_ = std::exchange(other.tail_, nullptr);
      size_ = std::exchange(other.size_, 0);
    }
    return *this;
  }

  // O(1) front insertion. Caller must ensure `item` is not already in a list with this Tag.
  void push_front(T& item) noexcept {
    next_of(&item) = head_;
    head_ = &item;
    if (!tail_) tail_ = &item;
    ++size_;
  }

  void push_front(T* item) noexcept {
    if (item) push_front(*item);
  }

  // O(1) tail insertion. Caller must ensure `item` is not already in a list with this Tag.
  void push_back(T& item) noexcept {
    next_of(&item) = nullptr;
    if (!head_) {
      head_ = tail_ = &item;
    } else {
      next_of(tail_) = &item;
      tail_ = &item;
    }
    ++size_;
  }

  void push_back(T* item) noexcept {
    if (item) push_back(*item);
  }

  // O(1) front removal. Returns nullptr if empty. Safe during active for_each().
  T* pop_front() noexcept {
    if (!head_) return nullptr;
    T* item = head_;
    T* next = next_of(item);
    advance_cursors(item, next);
    head_ = next;
    if (!head_) tail_ = nullptr;
    next_of(item) = nullptr;
    --size_;
    return item;
  }

  // O(N) unlink. Returns true if `item` was found and removed. Safe during active for_each().
  bool remove(T& item) noexcept {
    if (!head_) return false;
    T* target = &item;
    if (head_ == target) {
      T* next = next_of(target);
      advance_cursors(target, next);
      head_ = next;
      if (tail_ == target) tail_ = nullptr;
      next_of(target) = nullptr;
      --size_;
      return true;
    }
    for (T* prev = head_; next_of(prev) != nullptr; prev = next_of(prev)) {
      if (next_of(prev) == target) {
        T* next = next_of(target);
        advance_cursors(target, next);
        next_of(prev) = next;
        if (tail_ == target) tail_ = prev;
        next_of(target) = nullptr;
        --size_;
        return true;
      }
    }
    return false;
  }

  bool remove(T* item) noexcept { return item ? remove(*item) : false; }

  // O(N) membership check.
  bool contains(const T& item) const noexcept {
    for (const T* curr = head_; curr != nullptr; curr = next_of(curr)) {
      if (curr == &item) return true;
    }
    return false;
  }

  bool contains(const T* item) const noexcept { return item ? contains(*item) : false; }

  // Unlinks all nodes (clearing their internal next pointers). Safe during active for_each().
  void clear() noexcept {
    for (Cursor* c = active_cursors_; c != nullptr; c = c->prev) {
      c->next = nullptr;
    }
    T* curr = head_;
    while (curr != nullptr) {
      T* next = next_of(curr);
      next_of(curr) = nullptr;
      curr = next;
    }
    head_ = nullptr;
    tail_ = nullptr;
    size_ = 0;
  }

  // Visits each element in order. Safe if `fn` removes/destroys the current element or any
  // other element, calls clear(), inserts new elements, or invokes for_each() re-entrantly.
  // If `fn` returns bool, returning false stops iteration early.
  template <std::invocable<T&> Fn>
  void for_each(Fn&& fn) {
    Cursor cursor{head_, active_cursors_};
    active_cursors_ = &cursor;
    struct PopGuard {
      Cursor*& head;
      Cursor* prev;
      ~PopGuard() noexcept { head = prev; }
    } guard{active_cursors_, cursor.prev};

    while (cursor.next != nullptr) {
      T* curr = cursor.next;
      cursor.next = next_of(curr);
      if constexpr (std::same_as<std::invoke_result_t<Fn&, T&>, bool>) {
        if (!std::invoke(fn, *curr)) break;
      } else {
        std::invoke(fn, *curr);
      }
    }
  }

  // Element access (deducing this preserves deep constness).
  template <typename Self>
  constexpr auto&& front(this Self&& self) noexcept {
    using Ref = std::conditional_t<std::is_const_v<std::remove_reference_t<Self>>, const T&, T&>;
    return static_cast<Ref>(*self.head_);
  }

  template <typename Self>
  constexpr auto&& back(this Self&& self) noexcept {
    using Ref = std::conditional_t<std::is_const_v<std::remove_reference_t<Self>>, const T&, T&>;
    return static_cast<Ref>(*self.tail_);
  }

  constexpr iterator begin() noexcept { return iterator(head_); }
  constexpr iterator end() noexcept { return iterator(nullptr); }
  constexpr const_iterator begin() const noexcept { return const_iterator(head_); }
  constexpr const_iterator end() const noexcept { return const_iterator(nullptr); }
  constexpr const_iterator cbegin() const noexcept { return const_iterator(head_); }
  constexpr const_iterator cend() const noexcept { return const_iterator(nullptr); }

  [[nodiscard]] constexpr size_t size() const noexcept { return size_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return head_ == nullptr; }

 private:
  struct Cursor {
    T* next = nullptr;
    Cursor* prev = nullptr;
  };

  static constexpr T*& next_of(T* node) noexcept {
    static_assert(std::derived_from<T, IntrusiveNode<T, Tag>>,
                  "IntrusiveList<T, Tag> requires T to inherit from IntrusiveNode<T, Tag>");
    return static_cast<IntrusiveNode<T, Tag>*>(node)->next_;
  }

  static constexpr const T* next_of(const T* node) noexcept {
    static_assert(std::derived_from<T, IntrusiveNode<T, Tag>>,
                  "IntrusiveList<T, Tag> requires T to inherit from IntrusiveNode<T, Tag>");
    return static_cast<const IntrusiveNode<T, Tag>*>(node)->next_;
  }

  void advance_cursors(T* removed, T* replacement) noexcept {
    for (Cursor* c = active_cursors_; c != nullptr; c = c->prev) {
      if (c->next == removed) {
        c->next = replacement;
      }
    }
  }

  T* head_ = nullptr;
  T* tail_ = nullptr;
  size_t size_ = 0;
  Cursor* active_cursors_ = nullptr;
};
