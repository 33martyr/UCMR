// SPDX-FileCopyrightText: 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>
#include "common/types.h"

namespace VideoCore {

/// A set of address ranges, kept as disjoint intervals [start, end) in a map from start to end.
/// Ranges that touch or overlap are joined into one interval.
///
/// gow3 9 Dec 2026: this was a boost::icl::interval_set. ICL looks intervals up in a std::set
/// with a key that overlaps several elements; libc++ 22 stops at the first equal element it
/// meets in a set with unique keys, which is not the first one, so Subtract left bytes in the
/// set and ForEachInRange skipped intervals. Every lookup here uses one address as the key.
struct RangeSet {
    /// Nodes are edited in place where they can be: only an interval that touches no other one
    /// (Add) or a hole inside one (Subtract) takes a new node.
    /// gow3 22 Dec 2026: returns the interval the range is in now ({0, 0} for an empty range).
    std::pair<VAddr, VAddr> Add(VAddr base_address, size_t size) {
        if (size == 0) {
            return {0, 0};
        }
        const VAddr start = base_address;
        VAddr end = base_address + size;
        auto it = m_ranges.upper_bound(start);
        if (it != m_ranges.begin()) {
            const auto prev = std::prev(it);
            if (prev->second >= start) {
                // joins the interval before it, which grows
                if (prev->second >= end) {
                    return *prev;
                }
                while (it != m_ranges.end() && it->first <= end) {
                    end = std::max(end, it->second);
                    it = m_ranges.erase(it);
                }
                prev->second = end;
                return *prev;
            }
        }
        if (it != m_ranges.end() && it->first <= end) {
            // joins the interval after it, whose node takes the new start
            auto node = m_ranges.extract(it++);
            end = std::max(end, node.mapped());
            while (it != m_ranges.end() && it->first <= end) {
                end = std::max(end, it->second);
                it = m_ranges.erase(it);
            }
            node.key() = start;
            node.mapped() = end;
            m_ranges.insert(it, std::move(node));
            return {start, end};
        }
        m_ranges.emplace_hint(it, start, end);
        return {start, end};
    }

    void Subtract(VAddr base_address, size_t size) {
        if (size == 0) {
            return;
        }
        const VAddr start = base_address;
        const VAddr end = base_address + size;
        auto it = m_ranges.upper_bound(start);
        if (it != m_ranges.begin()) {
            const auto prev = std::prev(it);
            if (prev->second > start) {
                const VAddr prev_end = prev->second;
                if (prev_end > end) {
                    // a hole inside one interval
                    if (prev->first == start) {
                        auto node = m_ranges.extract(prev);
                        node.key() = end;
                        m_ranges.insert(it, std::move(node));
                    } else {
                        prev->second = start;
                        m_ranges.emplace_hint(it, end, prev_end);
                    }
                    return;
                }
                if (prev->first == start) {
                    m_ranges.erase(prev);
                } else {
                    prev->second = start;
                }
            }
        }
        while (it != m_ranges.end() && it->first < end) {
            if (it->second > end) {
                // the last interval loses its start: its node takes the new one
                auto node = m_ranges.extract(it++);
                node.key() = end;
                m_ranges.insert(it, std::move(node));
                return;
            }
            it = m_ranges.erase(it);
        }
    }

    void Clear() {
        m_ranges.clear();
    }

    /// True when every byte of the range is in the set (an empty range always is).
    bool Contains(VAddr base_address, size_t size) const {
        if (size == 0) {
            return true;
        }
        const auto [lo, hi] = Containing(base_address);
        return hi != 0 && base_address + size <= hi;
    }

    /// gow3: the bounds of the interval that holds `address` ({0, 0}: none does).
    std::pair<VAddr, VAddr> Containing(VAddr address) const {
        auto it = m_ranges.upper_bound(address);
        if (it == m_ranges.begin()) {
            return {0, 0};
        }
        --it;
        if (it->second <= address) {
            return {0, 0};
        }
        return {it->first, it->second};
    }

    /// gow3: number of disjoint ranges (statistics).
    size_t Count() const {
        return m_ranges.size();
    }

    /// True when any byte of the range is in the set.
    bool Intersects(VAddr base_address, size_t size) const {
        if (size == 0) {
            return false;
        }
        auto it = m_ranges.upper_bound(base_address);
        if (it != m_ranges.begin() && std::prev(it)->second > base_address) {
            return true;
        }
        return it != m_ranges.end() && it->first < base_address + size;
    }

    template <typename Func>
    void ForEach(Func&& func) const {
        for (const auto& [start, end] : m_ranges) {
            func(start, end);
        }
    }

    /// Calls func(start, end) for each interval part inside the range, in address order.
    template <typename Func>
    void ForEachInRange(VAddr base_addr, size_t size, Func&& func) const {
        if (size == 0) {
            return;
        }
        const VAddr end_address = base_addr + size;
        auto it = m_ranges.upper_bound(base_addr);
        if (it != m_ranges.begin() && std::prev(it)->second > base_addr) {
            --it;
        }
        for (; it != m_ranges.end() && it->first < end_address; ++it) {
            func(std::max(it->first, base_addr), std::min(it->second, end_address));
        }
    }

    /// Calls func(start, size) for each gap of the range that is not in the set.
    template <typename Func>
    void ForEachNotInRange(VAddr base_addr, size_t size, Func&& func) const {
        const VAddr end_addr = base_addr + size;
        ForEachInRange(base_addr, size, [&](VAddr range_addr, VAddr range_end) {
            if (size_t gap_size = range_addr - base_addr; gap_size != 0) {
                func(base_addr, gap_size);
            }
            base_addr = range_end;
        });
        if (base_addr != end_addr) {
            func(base_addr, end_addr - base_addr);
        }
    }

private:
    std::map<VAddr, VAddr> m_ranges; ///< start -> end, disjoint and not touching
};

} // namespace VideoCore
