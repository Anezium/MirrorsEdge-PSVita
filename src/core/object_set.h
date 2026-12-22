#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace amr {
struct Object;

// A set of objects in the order of their insertion, by address. It never reads
// an object, so it can be asked about one that has been freed. A level is tens
// of thousands of objects: one flat table takes the place of a node each.
class ObjectSet {
public:
    using value_type = Object*;
    using const_iterator = std::vector<Object*>::const_iterator;

    ObjectSet() = default;
    ObjectSet(std::initializer_list<Object*> objects) : ObjectSet(objects.begin(), objects.end()) {}
    template <class It> ObjectSet(It first, It last) {
        for (; first != last; ++first) insert(*first);
    }

    // True when it was not in the set.
    bool insert(Object* o) {
        if ((list_.size() + 1) * 2 > slots_.size()) grow((list_.size() + 1) * 2);
        const size_t at = find(o);
        if (slots_[at]) return false;
        list_.push_back(o);
        slots_[at] = uint32_t(list_.size());
        return true;
    }
    size_t count(const Object* o) const { return slots_.empty() ? 0 : slots_[find(o)] != 0; }

    const_iterator begin() const { return list_.begin(); }
    const_iterator end() const { return list_.end(); }
    size_t size() const { return list_.size(); }
    bool empty() const { return list_.empty(); }
    void reserve(size_t n) {
        list_.reserve(n);
        if (n * 2 > slots_.size()) grow(n * 2);
    }
    void clear() {
        list_.clear();
        slots_.clear();
    }

private:
    size_t find(const Object* o) const {
        const size_t mask = slots_.size() - 1;
        const auto key = uint32_t(reinterpret_cast<uintptr_t>(o) >> 3);
        size_t at = (key * 0x9e3779b1u) >> shift_;
        while (slots_[at] && list_[slots_[at] - 1] != o) at = (at + 1) & mask;
        return at;
    }
    void grow(size_t wanted) {
        size_t size = 16;
        shift_ = 28;
        while (size < wanted) {
            size *= 2;
            --shift_;
        }
        slots_.assign(size, 0);
        for (size_t i = 0; i < list_.size(); ++i) slots_[find(list_[i])] = uint32_t(i + 1);
    }

    std::vector<Object*> list_;
    std::vector<uint32_t> slots_;  // position in list_ plus one, 0: free
    unsigned shift_ = 28;
};

// Takes the objects of a set out of a table that has objects as keys. Reads
// the table, not the set: a level is much longer than what is kept about it.
template <class Table> void erase_keys(Table& table, const ObjectSet& removed) {
    for (auto it = table.begin(); it != table.end();)
        if (removed.count(it->first)) it = table.erase(it);
        else ++it;
}

}  // namespace amr
