// SPDX-License-Identifier: GPL-2.0-or-later
// XStation 2026-12-28: a list for one or two entries whose addresses stay valid while entries are added.
// std::deque does the same with a block of 4 KiB per picture: about 8 MiB for the pictures of a scene.
#pragma once
#include <compare>
#include <cstddef>
#include <deque>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace VideoCore {
template <typename T>
class FewStable {
public:
    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = T*;
        using reference = T&;
        iterator() = default;
        explicit iterator(const std::unique_ptr<T>* p) : at{p} {}
        T& operator*() const { return **at; }
        T* operator->() const { return at->get(); }
        iterator& operator++() { ++at; return *this; }
        iterator operator++(int) { const iterator old = *this; ++at; return old; }
        bool operator==(const iterator&) const = default;

    private:
        const std::unique_ptr<T>* at = nullptr;
    };
    template <typename... Args>
    T& emplace_back(Args&&... args) {
        if (items.empty()) items.reserve(1);
        return *items.emplace_back(std::make_unique<T>(std::forward<Args>(args)...));
    }
    T& front() { return *items.front(); }
    [[nodiscard]] std::size_t size() const noexcept { return items.size(); }
    void swap(FewStable& other) noexcept { items.swap(other.items); }
    iterator begin() const { return iterator{items.data()}; }
    iterator end() const { return iterator{items.data() + items.size()}; }

private:
    std::vector<std::unique_ptr<T>> items;
    // The size of the deque it stands in for: the picture keeps its layout.
    [[maybe_unused]] std::byte same_size[sizeof(std::deque<int>) - sizeof(std::vector<int>)]{};
};
static_assert(sizeof(FewStable<int>) == sizeof(std::deque<int>) && alignof(FewStable<int>) == alignof(std::deque<int>));
static_assert(std::forward_iterator<FewStable<int>::iterator>);
} // namespace VideoCore
