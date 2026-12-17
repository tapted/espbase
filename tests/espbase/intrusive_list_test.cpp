#include "espbase/intrusive_list.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <ranges>
#include <type_traits>
#include <vector>

namespace {

struct Item : IntrusiveNode<Item> {
  explicit Item(int v) : value(v) {}
  int value;
};

struct TagA {};
struct TagB {};

struct DualItem : IntrusiveNode<DualItem, TagA>, IntrusiveNode<DualItem, TagB> {
  explicit DualItem(int v) : value(v) {}
  int value;
};

// Compile-time checks for C++20/26 concepts, constinit, and non-copyability.
static_assert(std::forward_iterator<IntrusiveList<Item>::iterator>);
static_assert(std::forward_iterator<IntrusiveList<Item>::const_iterator>);
static_assert(std::ranges::forward_range<IntrusiveList<Item>>);
static_assert(std::ranges::forward_range<const IntrusiveList<Item>>);
static_assert(!std::is_copy_constructible_v<IntrusiveNode<Item>>);
static_assert(!std::is_move_constructible_v<IntrusiveNode<Item>>);
static_assert(!std::is_copy_constructible_v<IntrusiveList<Item>>);
static_assert(std::is_move_constructible_v<IntrusiveList<Item>>);
static_assert(sizeof(IntrusiveNode<Item>) == sizeof(void*));

constinit IntrusiveList<Item> g_constinit_list;

std::vector<int> to_vec(const IntrusiveList<Item>& list) {
  std::vector<int> out;
  for (const Item& item : list) {
    out.push_back(item.value);
  }
  return out;
}

TEST(IntrusiveListTest, EmptyAndConstinitState) {
  EXPECT_TRUE(g_constinit_list.empty());
  EXPECT_EQ(g_constinit_list.size(), 0u);
  EXPECT_EQ(g_constinit_list.begin(), g_constinit_list.end());
  EXPECT_EQ(g_constinit_list.pop_front(), nullptr);
}

TEST(IntrusiveListTest, PushBackPushFrontAndFrontBackConstness) {
  IntrusiveList<Item> list;
  Item a(1), b(2), c(3);

  list.push_back(b);
  list.push_front(a);
  list.push_back(&c);
  list.push_back(nullptr);
  list.push_front(nullptr);

  EXPECT_FALSE(list.empty());
  EXPECT_EQ(list.size(), 3u);
  EXPECT_EQ(to_vec(list), (std::vector<int>{1, 2, 3}));

  EXPECT_EQ(&list.front(), &a);
  EXPECT_EQ(&list.back(), &c);
  static_assert(std::same_as<decltype(list.front()), Item&>);
  static_assert(std::same_as<decltype(std::as_const(list).front()), const Item&>);
  static_assert(std::same_as<decltype(std::as_const(list).back()), const Item&>);

  // Works with std::ranges algorithms.
  auto it = std::ranges::find(list, 2, &Item::value);
  ASSERT_NE(it, list.end());
  EXPECT_EQ(&(*it), &b);

  // Non-const iterator converts implicitly to const_iterator.
  IntrusiveList<Item>::const_iterator cit = it;
  EXPECT_EQ(cit->value, 2);
}

TEST(IntrusiveListTest, RemoveHeadMiddleTailAndMissing) {
  IntrusiveList<Item> list;
  Item a(1), b(2), c(3), d(4);

  list.push_back(a);
  list.push_back(b);
  list.push_back(c);

  EXPECT_TRUE(list.contains(b));
  EXPECT_FALSE(list.contains(d));
  EXPECT_FALSE(list.contains(nullptr));
  EXPECT_FALSE(list.remove(d));
  EXPECT_FALSE(list.remove(nullptr));

  // Remove middle
  EXPECT_TRUE(list.remove(b));
  EXPECT_EQ(list.size(), 2u);
  EXPECT_EQ(to_vec(list), (std::vector<int>{1, 3}));
  EXPECT_FALSE(list.contains(b));

  // Remove tail
  EXPECT_TRUE(list.remove(c));
  EXPECT_EQ(list.size(), 1u);
  EXPECT_EQ(&list.front(), &a);
  EXPECT_EQ(&list.back(), &a);

  // Append after tail removal verifies tail_ was updated to `a`.
  list.push_back(d);
  EXPECT_EQ(to_vec(list), (std::vector<int>{1, 4}));
  EXPECT_EQ(&list.back(), &d);

  // Remove head
  EXPECT_TRUE(list.remove(a));
  EXPECT_EQ(list.size(), 1u);
  EXPECT_EQ(&list.front(), &d);
  EXPECT_EQ(&list.back(), &d);

  // Remove last remaining element
  EXPECT_TRUE(list.remove(d));
  EXPECT_TRUE(list.empty());
  EXPECT_EQ(list.size(), 0u);
}

TEST(IntrusiveListTest, PopFrontAndClearReinsert) {
  IntrusiveList<Item> list;
  Item a(10), b(20), c(30);
  list.push_back(a);
  list.push_back(b);
  list.push_back(c);

  EXPECT_EQ(list.pop_front(), &a);
  EXPECT_EQ(list.size(), 2u);
  EXPECT_EQ(to_vec(list), (std::vector<int>{20, 30}));

  list.clear();
  EXPECT_TRUE(list.empty());
  EXPECT_EQ(list.size(), 0u);

  // Nodes cleared cleanly and can be re-inserted in a different order.
  list.push_back(c);
  list.push_back(a);
  EXPECT_EQ(to_vec(list), (std::vector<int>{30, 10}));
}

TEST(IntrusiveListTest, MoveConstructAndMoveAssign) {
  IntrusiveList<Item> src;
  Item a(1), b(2);
  src.push_back(a);
  src.push_back(b);

  IntrusiveList<Item> moved(std::move(src));
  EXPECT_TRUE(src.empty());
  EXPECT_EQ(src.size(), 0u);
  EXPECT_EQ(to_vec(moved), (std::vector<int>{1, 2}));

  IntrusiveList<Item> dst;
  Item x(99);
  dst.push_back(x);
  dst = std::move(moved);
  EXPECT_TRUE(moved.empty());
  EXPECT_EQ(to_vec(dst), (std::vector<int>{1, 2}));
  EXPECT_FALSE(dst.contains(x));
}

TEST(IntrusiveListTest, DualTaggedMembership) {
  IntrusiveList<DualItem, TagA> list_a;
  IntrusiveList<DualItem, TagB> list_b;
  DualItem one(1), two(2);

  list_a.push_back(one);
  list_a.push_back(two);
  list_b.push_front(one);
  list_b.push_front(two);

  EXPECT_EQ(list_a.size(), 2u);
  EXPECT_EQ(list_b.size(), 2u);
  EXPECT_EQ(list_a.front().value, 1);
  EXPECT_EQ(list_b.front().value, 2);

  EXPECT_TRUE(list_a.remove(one));
  EXPECT_EQ(list_a.size(), 1u);
  EXPECT_EQ(list_b.size(), 2u);
  EXPECT_TRUE(list_b.contains(one));
}

TEST(IntrusiveListTest, ForEachSafeOnSelfAndNextRemoval) {
  IntrusiveList<Item> list;
  Item a(1), b(2), c(3), d(4);
  list.push_back(a);
  list.push_back(b);
  list.push_back(c);
  list.push_back(d);

  std::vector<int> visited;
  list.for_each([&](Item& item) {
    visited.push_back(item.value);
    if (item.value == 1) {
      // Remove self AND the next element (`b`).
      list.remove(a);
      list.remove(b);
    } else if (item.value == 3) {
      // Remove self.
      list.remove(c);
    }
  });

  EXPECT_EQ(visited, (std::vector<int>{1, 3, 4}));
  EXPECT_EQ(to_vec(list), (std::vector<int>{4}));
}

TEST(IntrusiveListTest, ForEachSafeOnNestedReentrantRemovalAndClear) {
  IntrusiveList<Item> list;
  Item a(1), b(2), c(3);
  list.push_back(a);
  list.push_back(b);
  list.push_back(c);

  std::vector<int> outer;
  std::vector<int> inner;
  list.for_each([&](Item& item) {
    outer.push_back(item.value);
    if (item.value == 1) {
      list.for_each([&](Item& sub) {
        inner.push_back(sub.value);
        if (sub.value == 2) {
          list.remove(b);
        }
      });
    }
  });

  EXPECT_EQ(inner, (std::vector<int>{1, 2, 3}));
  // `b` was removed by the inner pass, so outer advances cleanly to `c`.
  EXPECT_EQ(outer, (std::vector<int>{1, 3}));

  // Clearing inside for_each terminates iteration cleanly.
  int count = 0;
  list.for_each([&](Item&) {
    ++count;
    list.clear();
  });
  EXPECT_EQ(count, 1);
  EXPECT_TRUE(list.empty());
}

TEST(IntrusiveListTest, ForEachEarlyBreakWithBoolReturn) {
  IntrusiveList<Item> list;
  Item a(1), b(2), c(3);
  list.push_back(a);
  list.push_back(b);
  list.push_back(c);

  std::vector<int> visited;
  list.for_each([&](Item& item) {
    visited.push_back(item.value);
    return item.value < 2;
  });
  EXPECT_EQ(visited, (std::vector<int>{1, 2}));
}

}  // namespace
