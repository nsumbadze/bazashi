// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ResultMemory.h"

#include <utility>

namespace bazashi::db {

bool ResultMemoryBudget::acquire(std::size_t bytes) noexcept {
    std::size_t used = m_used.load(std::memory_order_relaxed);
    do {
        if (used > m_limit || bytes > m_limit - used) {
            return false;
        }
    } while (!m_used.compare_exchange_weak(used, used + bytes, std::memory_order_relaxed));
    return true;
}

void ResultMemoryBudget::release(std::size_t bytes) noexcept {
    m_used.fetch_sub(bytes, std::memory_order_relaxed);
}

ResultMemoryReservation::ResultMemoryReservation(std::shared_ptr<ResultMemoryBudget> budget,
                                                 std::size_t bytes)
    : m_budget(std::move(budget)),
      m_bytes(bytes) {}

ResultMemoryReservation::~ResultMemoryReservation() {
    reset();
}

ResultMemoryReservation::ResultMemoryReservation(ResultMemoryReservation&& other) noexcept
    : m_budget(std::move(other.m_budget)),
      m_bytes(std::exchange(other.m_bytes, 0)) {}

ResultMemoryReservation&
ResultMemoryReservation::operator=(ResultMemoryReservation&& other) noexcept {
    if (this != &other) {
        reset();
        m_budget = std::move(other.m_budget);
        m_bytes = std::exchange(other.m_bytes, 0);
    }
    return *this;
}

std::optional<ResultMemoryReservation>
ResultMemoryReservation::acquire(std::shared_ptr<ResultMemoryBudget> budget, std::size_t bytes) {
    if (!budget || !budget->acquire(bytes)) {
        return std::nullopt;
    }
    return ResultMemoryReservation(std::move(budget), bytes);
}

void ResultMemoryReservation::reset() noexcept {
    if (m_budget) {
        m_budget->release(m_bytes);
        m_budget.reset();
        m_bytes = 0;
    }
}

} // namespace bazashi::db
